"""Execute the actual updater, including a failure halfway through commit."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import native_app

OLD='"'+hashlib.sha256(b'old').hexdigest()+'"'
STRUCT='static const struct {const char *path;const char *old_sha256;size_t old_size;const unsigned char *data;size_t size;mode_t mode;} update_files[]='
# The previous package is known by SHA-256 + size; the new one is embedded.
BASIC_HEADER=('static const unsigned char new_data[]={110,101,119};\n'+STRUCT+
              '{{"eboot.bin",'+OLD+',3,new_data,3,0755},{"sce_sys/param.json",'+OLD+',3,new_data,3,0644}};\n')
# Package files new since the four-file packages: absent (old NULL) on the console.
ADDED_HEADER=('static const unsigned char new_data[]={110,101,119};\n'+STRUCT+
              '{{"eboot.bin",'+OLD+',3,new_data,3,0755},{"lapy.elf",NULL,0,new_data,3,0755},{"psfwd/sce_module/libc.prx",NULL,0,new_data,3,0755},'
              '{"psfwd/launcher.elf",NULL,0,new_data,3,0755},{"sce_sys/param.json",'+OLD+',3,new_data,3,0644}};\n')


class UpdateTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory()
        self.work=Path(self.tmp.name)
        self.app=self.work/'homebrew/PPSA99587'
        (self.app/'sce_sys').mkdir(parents=True)
        (self.app/'sce_module').mkdir()
        (self.app/'eboot.bin').write_bytes(b'old')
        (self.app/'sce_sys/param.json').write_bytes(b'old')
        (self.app/'user-note').write_text('keep')
        (self.work/'build_info.h').write_text(
            '#define PS5PCGL_BUILD_ID "0123456789ab"\n#define PS5PCGL_SDK_VERSION "v0.44"\n'
            '#define PS5PCGL_LOG_HOST ""\n#define PS5PCGL_LOG_PORT 9022\n')
        (self.work/'update_data.h').write_text(BASIC_HEADER)
        (self.work/'stub.c').write_text('''
#undef rename
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
int test_rename(const char *from,const char *to) {
 static int count=0;++count;const char *fail=getenv("PS5PCGL_TEST_FAIL_RENAME"),*tamper=getenv("PS5PCGL_TEST_TAMPER_AT");
 if(tamper && count==atoi(tamper)){FILE *f=fopen(getenv("PS5PCGL_TEST_TAMPER_PATH"),"wb");if(f){fputs("odd",f);fclose(f);}}
 if(fail && count==atoi(fail)){errno=EIO;return -1;} return rename(from,to);
}
int sceKernelSendNotificationRequest(int a,void*b,size_t c,int d){(void)a;(void)c;(void)d;fprintf(stderr,"NOTIFY %s\\n",(char*)b+45);return 0;}
#include <string.h>
int sceSystemServiceParamGetInt(int id,int *v){const char *e=getenv("PS5PCGL_TEST_SCE_LANG");if(id!=1)return -1;*v=e?atoi(e):16;return 0;}
''')
        args=['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror',
              '-I',str(self.work),'-I',str(ROOT/'src'),'-DINSTALL_ROOT="'+str(self.work/'homebrew')+'"',
              '-DCONSOLE_LANG_DIRS="'+str(self.work/'private')+'"']
        self.args=args;self.compile()

    def compile(self,header=None):
        if header is not None:(self.work/'update_data.h').write_text(header)
        subprocess.run([*self.args,'-Drename=test_rename','-c',str(ROOT/'console/update_screen.c'),'-o',str(self.work/'update.o')],check=True)
        subprocess.run([*self.args,str(self.work/'update.o'),str(ROOT/'src/diagnostics.c'),str(ROOT/'src/i18n.c'),str(ROOT/'src/i18n_plural.c'),
                        str(self.work/'stub.c'),'-o',str(self.work/'update')],check=True)

    def tearDown(self): self.tmp.cleanup()

    def run_update(self,fail=None,tamper=None):
        env=os.environ.copy()
        if fail: env['PS5PCGL_TEST_FAIL_RENAME']=str(fail)
        if tamper: env['PS5PCGL_TEST_TAMPER_AT'],env['PS5PCGL_TEST_TAMPER_PATH']=str(tamper[0]),str(tamper[1])
        return subprocess.run([self.work/'update'],capture_output=True,text=True,env=env)

    def test_update_retains_previous_files_and_unrelated_data(self):
        run=self.run_update()
        self.assertEqual(run.returncode,0,run.stdout+run.stderr)
        for name in ['eboot.bin','sce_sys/param.json']:
            self.assertEqual((self.app/name).read_bytes(),b'new')
            self.assertEqual((self.app/name).stat().st_mode & 0o777,0o755 if name=='eboot.bin' else 0o644)
        self.assertEqual((self.app/'.ps5steam-old-0123456789ab-0').read_bytes(),b'old')
        self.assertEqual((self.app/'user-note').read_text(),'keep')
        self.assertFalse((self.app/'.ps5steam-update-lock').exists())
        self.assertIn('install.update_ready',run.stdout)
        self.assertIn('NOTIFY PS5 PC Game Launcher: ELF dziala! Build 0123456789ab\nSterowanie DualSense gotowe do testu.\n',run.stderr)

    def test_modified_original_refuses_entire_update(self):
        (self.app/'sce_sys/param.json').write_bytes(b'user modified')
        run=self.run_update()
        self.assertEqual(run.returncode,1)
        self.assertEqual((self.app/'eboot.bin').read_bytes(),b'old')
        self.assertEqual((self.app/'sce_sys/param.json').read_bytes(),b'user modified')
        self.assertFalse(list(self.app.glob('.ps5steam-*')))

    def test_mid_commit_failure_rolls_back_all_files(self):
        run=self.run_update(fail=4)
        self.assertEqual(run.returncode,1)
        self.assertEqual((self.app/'eboot.bin').read_bytes(),b'old')
        self.assertEqual((self.app/'sce_sys/param.json').read_bytes(),b'old')
        self.assertEqual((self.app/'user-note').read_text(),'keep')
        self.assertFalse(list(self.app.glob('.ps5steam-*')))
        self.assertNotIn('install.rollback_failed',run.stdout)

    def test_symlink_refused_without_touching_target(self):
        outside=self.work/'outside';outside.write_bytes(b'old')
        (self.app/'eboot.bin').unlink();(self.app/'eboot.bin').symlink_to(outside)
        self.assertEqual(self.run_update().returncode,1)
        self.assertEqual(outside.read_bytes(),b'old')
        self.assertTrue((self.app/'eboot.bin').is_symlink())

    def test_old_backup_versions_removed_only_after_successful_replacement(self):
        for version in range(5):
            for index in range(4):
                (self.app/f'.ps5steam-old-{version:012x}-{index}').write_bytes(b'older package')
        # Indexes 0-9 are the updater's (ten package files); x is not.
        keep=['.ps5steam-old-user-note','.ps5steam-old-000000000001-x',
              '.ps5steam-old-00000000000X-0','.ps5steam-old-000000000001-0.extra']
        for name in keep:(self.app/name).write_text('unrelated')
        self.assertEqual(self.run_update().returncode,0)
        remaining={p.name for p in self.app.glob('.ps5steam-old-*')}
        self.assertEqual(remaining,set(keep)|{'.ps5steam-old-0123456789ab-0','.ps5steam-old-0123456789ab-1'})
        self.assertEqual((self.app/'user-note').read_text(),'keep')

    def test_failed_commit_keeps_existing_backup_version(self):
        old=self.app/'.ps5steam-old-000000000001-0';old.write_bytes(b'previous backup')
        self.assertEqual(self.run_update(fail=4).returncode,1)
        self.assertEqual(old.read_bytes(),b'previous backup')
        self.assertEqual((self.app/'eboot.bin').read_bytes(),b'old')

    def test_backup_symlink_or_hardlink_is_never_followed_and_keeps_the_verified_update(self):
        outside=self.work/'outside';outside.write_text('unrelated')
        path=self.app/'.ps5steam-old-000000000001-0'
        for kind in ('symlink','hardlink'):
            with self.subTest(kind=kind):
                if kind=='symlink':path.symlink_to(outside)
                else:os.link(outside,path)
                run=self.run_update();self.assertEqual(run.returncode,0,run.stdout)
                self.assertIn('install.prune_failed',run.stdout);self.assertNotIn('install.rollback_failed',run.stdout)
                self.assertEqual(outside.read_text(),'unrelated')
                self.assertNotEqual((self.app/'eboot.bin').read_bytes(),b'old')
                self.assertTrue(path.exists());path.unlink()
                for name in ['eboot.bin','sce_sys/param.json']:(self.app/name).write_bytes(b'old')
                for left in self.app.glob('.ps5steam-old-0123456789ab-*'):left.unlink()

    def test_added_files_get_their_folders_and_no_backup(self):
        self.compile(ADDED_HEADER)
        run=self.run_update();self.assertEqual(run.returncode,0,run.stdout+run.stderr)
        for name in ['eboot.bin','lapy.elf','psfwd/sce_module/libc.prx','psfwd/launcher.elf','sce_sys/param.json']:
            self.assertEqual((self.app/name).read_bytes(),b'new')
            self.assertEqual((self.app/name).stat().st_mode & 0o777,0o644 if name=='sce_sys/param.json' else 0o755)
        self.assertEqual({p.name for p in self.app.glob('.ps5steam-*')},
                         {'.ps5steam-old-0123456789ab-0','.ps5steam-old-0123456789ab-4'})
        events=[json.loads(line) for line in run.stdout.splitlines()]
        self.assertIn(5,[e.get('result') for e in events if e['event']=='install.update_ready'])

    def test_failure_after_adding_files_removes_them_and_created_folders(self):
        self.compile(ADDED_HEADER)
        # Renames: eboot->backup, temp->eboot, temp->lapy, temp->libc, temp->launcher, param->backup (6th fails).
        run=self.run_update(fail=6);self.assertEqual(run.returncode,1)
        self.assertNotIn('install.rollback_failed',run.stdout)
        self.assertEqual((self.app/'eboot.bin').read_bytes(),b'old')
        self.assertEqual((self.app/'sce_sys/param.json').read_bytes(),b'old')
        self.assertFalse((self.app/'lapy.elf').exists());self.assertFalse((self.app/'psfwd').exists())
        self.assertFalse(list(self.app.glob('.ps5steam-*')))
        self.assertEqual((self.app/'user-note').read_text(),'keep')

    def test_identical_manual_copy_of_an_added_file_is_accepted(self):
        (self.app/'psfwd/sce_module').mkdir(parents=True);(self.app/'psfwd/launcher.elf').write_bytes(b'new')
        (self.app/'psfwd/user-file').write_text('keep')
        self.compile(ADDED_HEADER)
        run=self.run_update();self.assertEqual(run.returncode,0,run.stdout)
        self.assertEqual((self.app/'psfwd/launcher.elf').read_bytes(),b'new')
        self.assertEqual((self.app/'.ps5steam-old-0123456789ab-3').read_bytes(),b'new')
        self.assertEqual((self.app/'psfwd/user-file').read_text(),'keep')

    def test_rollback_keeps_folders_that_existed(self):
        (self.app/'psfwd').mkdir();(self.app/'psfwd/user-file').write_text('keep')
        self.compile(ADDED_HEADER)
        self.assertEqual(self.run_update(fail=6).returncode,1)
        self.assertEqual((self.app/'psfwd/user-file').read_text(),'keep')
        self.assertFalse((self.app/'psfwd/sce_module').exists());self.assertFalse((self.app/'psfwd/launcher.elf').exists())

    def test_different_existing_added_file_refuses_the_whole_update(self):
        (self.app/'lapy.elf').write_bytes(b'another helper')
        self.compile(ADDED_HEADER)
        run=self.run_update();self.assertEqual(run.returncode,1)
        self.assertEqual((self.app/'lapy.elf').read_bytes(),b'another helper')
        self.assertEqual((self.app/'eboot.bin').read_bytes(),b'old')
        self.assertFalse((self.app/'psfwd').exists());self.assertFalse(list(self.app.glob('.ps5steam-*')))

    def test_symlinked_parent_folder_is_never_followed(self):
        outside=self.work/'outside';outside.mkdir();(self.app/'psfwd').symlink_to(outside)
        self.compile(ADDED_HEADER)
        self.assertEqual(self.run_update().returncode,1)
        self.assertEqual(list(outside.iterdir()),[])
        self.assertEqual((self.app/'eboot.bin').read_bytes(),b'old')
        self.assertFalse((self.app/'lapy.elf').exists());self.assertFalse(list(self.app.glob('.ps5steam-*')))

    def test_generated_header_deduplicates_and_updates_a_four_file_package(self):
        old,new=self.work/'old',self.work/'new'
        contents={'eboot.bin':b'eboot-2','sce_module/libc.prx':b'shim','sce_sys/icon0.png':b'icon','lapy.elf':b'lapy',
                  'psfwd/eboot.bin':b'forwarder','psfwd/sce_module/libc.prx':b'shim','psfwd/launcher.elf':b'launcher',
                  'steam-online/steam.exe':b'host','steam-online/steam-ceg.exe':b'ceg',
                  'sce_sys/pic0.dds':b'DDS home','sce_sys/pic1.dds':b'DDS home','sce_sys/param.json':b'param'}
        for name,data in contents.items():
            (new/name).parent.mkdir(parents=True,exist_ok=True);(new/name).write_bytes(data)
            if name in native_app.BASE_FILES:
                (old/name).parent.mkdir(parents=True,exist_ok=True);(old/name).write_bytes(b'eboot-1' if name=='eboot.bin' else data)
                (self.app/name).write_bytes((old/name).read_bytes())
        digest=lambda folder:{n:native_app.ps5.sha256(folder/n) for n in contents if (folder/n).exists()}
        plan=native_app.update_plan({'files_sha256':digest(old)},{'files_sha256':digest(new)})
        self.assertEqual([n for n,present in plan if not present],
                         ['lapy.elf','psfwd/eboot.bin','psfwd/sce_module/libc.prx','psfwd/launcher.elf','sce_sys/pic0.dds',
                          'sce_sys/pic1.dds',*native_app.ONLINE_HOSTS])
        embedded=native_app.write_update_data(self.work/'update_data.h',old,new,plan)
        header=(self.work/'update_data.h').read_text()
        # Only the new package, each content once (shim and the background twice in the package): no old bytes.
        self.assertEqual(header.count('static const unsigned char blob_'),10)
        self.assertEqual(embedded,sum(len(v) for v in set(contents.values())))
        self.assertIn(hashlib.sha256(b'eboot-1').hexdigest(),header)
        self.compile()
        run=self.run_update();self.assertEqual(run.returncode,0,run.stdout+run.stderr)
        for name,data in contents.items():self.assertEqual((self.app/name).read_bytes(),data,name)

    def test_update_plan_refuses_unexpected_file_sets(self):
        files=lambda names:{'files_sha256':dict.fromkeys(names,'0'*64)}
        full=files(native_app.PACKAGE_FILES)
        self.assertTrue(all(present for _,present in native_app.update_plan(full,full)))
        self.assertEqual(native_app.PACKAGE_FILES[-1],'sce_sys/param.json')
        for old,new in [(files(native_app.BASE_FILES[:3]),full),(files(native_app.BASE_FILES),files(native_app.BASE_FILES)),
                        (files(native_app.PACKAGE_FILES+['extra']),full),(full,files(native_app.PACKAGE_FILES[1:]))]:
            with self.assertRaisesRegex(RuntimeError,'zestaw'):native_app.update_plan(old,new)

    def test_old_package_digest_covers_sha256_padding_boundaries(self):
        for size in (1,55,56,63,64,65,119,120,8191,8192,8193,100000):
            with self.subTest(size=size):
                old=bytes((i*7+size)%251 for i in range(size))
                header=('static const unsigned char new_data[]={110,101,119};\n'+STRUCT+
                        '{{"eboot.bin","'+hashlib.sha256(old).hexdigest()+'",'+str(size)+',new_data,3,0755}};\n')
                self.compile(header)
                for left in self.app.glob('.ps5steam-*'):left.unlink()
                tampered=bytearray(old);tampered[-1]^=1;(self.app/'eboot.bin').write_bytes(bytes(tampered))
                self.assertEqual(self.run_update().returncode,1)
                self.assertEqual((self.app/'eboot.bin').read_bytes(),bytes(tampered))
                (self.app/'eboot.bin').write_bytes(old)
                run=self.run_update();self.assertEqual(run.returncode,0,run.stdout)
                self.assertEqual((self.app/'eboot.bin').read_bytes(),b'new')

    # O18: a row with data NULL is a file this package did not change - checked against its digest and kept.
    KEPT_HEADER=('static const unsigned char new_data[]={110,101,119};\n'+STRUCT+
                 '{{"eboot.bin",'+OLD+',3,new_data,3,0755},{"lapy.elf",'+OLD+',3,NULL,3,0755},'
                 '{"sce_sys/param.json",'+OLD+',3,new_data,3,0644}};\n')

    def kept_lapy(self,data=b'old',mode=0o755):
        (self.app/'lapy.elf').write_bytes(data);os.chmod(self.app/'lapy.elf',mode)

    def test_unchanged_file_is_kept_without_backup_or_rewrite(self):
        self.kept_lapy();before=os.stat(self.app/'lapy.elf')
        self.compile(self.KEPT_HEADER)
        run=self.run_update();self.assertEqual(run.returncode,0,run.stdout+run.stderr)
        self.assertEqual((self.app/'eboot.bin').read_bytes(),b'new');self.assertEqual((self.app/'sce_sys/param.json').read_bytes(),b'new')
        after=os.stat(self.app/'lapy.elf')
        self.assertEqual((self.app/'lapy.elf').read_bytes(),b'old')
        self.assertEqual((before.st_ino,before.st_mtime_ns,before.st_mode),(after.st_ino,after.st_mtime_ns,after.st_mode))
        self.assertEqual({p.name for p in self.app.glob('.ps5steam-*')},{'.ps5steam-old-0123456789ab-0','.ps5steam-old-0123456789ab-2'})
        ready=[json.loads(l) for l in run.stdout.splitlines() if '"install.update_ready"' in l]
        self.assertEqual([(e['result'],e['error']) for e in ready],[(3,1)])   # all files counted; one kept

    def test_release_144_to_145_keeps_all_three_0644_assets(self):
        # These entries have identical bytes and mode 0644 in both release ZIPs.
        assets=('sce_sys/icon0.png','sce_sys/pic0.dds','sce_sys/pic1.dds')
        new=self.work/'new';(new/'sce_sys').mkdir(parents=True)
        digests={};before={}
        for name in assets:
            data=name.encode()
            path=self.app/name
            path.write_bytes(data);path.chmod(0o644)
            (new/name).write_bytes(data)
            digests[name]=hashlib.sha256(data).hexdigest()
            before[name]=path.stat()
        plan=[(name,True) for name in assets]
        header=self.work/'update_data.h'
        self.assertEqual(native_app.write_update_data(header,self.app,new,plan,digests),0)
        self.compile()
        run=self.run_update()
        self.assertEqual(run.returncode,0,run.stdout+run.stderr)
        self.assertFalse(list(self.app.glob('.ps5steam-*')))
        for name in assets:
            path=self.app/name;after=path.stat()
            self.assertEqual(path.read_bytes(),(new/name).read_bytes(),name)
            self.assertEqual((after.st_ino,after.st_mtime_ns,after.st_mode),
                             (before[name].st_ino,before[name].st_mtime_ns,before[name].st_mode),name)
            path.chmod(0o755)
        # An asset left at 0755 by an older native update (which wrote every file 0755) is kept as well.
        run=self.run_update()
        self.assertEqual(run.returncode,0,run.stdout+run.stderr)
        for name in assets: self.assertEqual((self.app/name).stat().st_mode & 0o7777,0o755,name)
        # Any other mode is not what a rewrite or an older update made: nothing changes.
        (self.app/assets[0]).chmod(0o666)
        self.assertEqual(self.run_update().returncode,1)
        self.assertFalse(list(self.app.glob('.ps5steam-*')))
        for name in assets: (self.app/name).chmod(0o644)

        # A full update rewrites even unchanged assets, restoring the same mode.
        native_app.write_update_data(header,self.app,new,plan)
        self.compile()
        run=self.run_update()
        self.assertEqual(run.returncode,0,run.stdout+run.stderr)
        for name in assets:
            path=self.app/name
            self.assertEqual(path.stat().st_mode & 0o7777,0o644,name)
            self.assertEqual(path.read_bytes(),(new/name).read_bytes(),name)

    def test_changed_kept_file_refuses_the_whole_update(self):
        self.kept_lapy(b'odd')
        self.compile(self.KEPT_HEADER)
        self.assertEqual(self.run_update().returncode,1)
        for name,data in (('eboot.bin',b'old'),('lapy.elf',b'odd'),('sce_sys/param.json',b'old')):self.assertEqual((self.app/name).read_bytes(),data)
        self.assertFalse(list(self.app.glob('.ps5steam-*')))

    def test_kept_file_missing_refuses_the_whole_update(self):
        self.compile(self.KEPT_HEADER)
        self.assertEqual(self.run_update().returncode,1)
        self.assertFalse((self.app/'lapy.elf').exists());self.assertEqual((self.app/'eboot.bin').read_bytes(),b'old')
        self.assertFalse(list(self.app.glob('.ps5steam-*')))

    def test_failure_with_kept_file_rolls_back_and_leaves_it(self):
        self.kept_lapy();before=os.stat(self.app/'lapy.elf')
        self.compile(self.KEPT_HEADER)
        # Renames: eboot->backup, temp->eboot, param->backup, temp->param (4th fails); lapy.elf is never renamed.
        run=self.run_update(fail=4);self.assertEqual(run.returncode,1)
        self.assertNotIn('install.rollback_failed',run.stdout)
        for name in ('eboot.bin','lapy.elf','sce_sys/param.json'):self.assertEqual((self.app/name).read_bytes(),b'old')
        after=os.stat(self.app/'lapy.elf');self.assertEqual((before.st_ino,before.st_mtime_ns),(after.st_ino,after.st_mtime_ns))
        self.assertFalse(list(self.app.glob('.ps5steam-*')))

    def test_kept_row_without_digest_or_with_other_size_is_refused(self):
        for row in ('{"lapy.elf",NULL,0,NULL,3,0755}','{"lapy.elf",'+OLD+',4,NULL,3,0755}'):
            with self.subTest(row=row):
                self.kept_lapy()
                self.compile('static const unsigned char new_data[]={110,101,119};\n'+STRUCT+'{{"eboot.bin",'+OLD+',3,new_data,3,0755},'+row+'};\n')
                run=self.run_update();self.assertEqual(run.returncode,1)
                self.assertEqual((self.app/'eboot.bin').read_bytes(),b'old');self.assertFalse(list(self.app.glob('.ps5steam-*')))

    def test_kept_file_with_another_mode_or_a_second_link_refuses_the_whole_update(self):
        """1.4.5 review (finding 7): a kept file must be what a rewrite makes it - mode 0755, one link; otherwise nothing changes."""
        for case in ('mode','link'):
            with self.subTest(case=case):
                for left in self.app.glob('.ps5steam-*'):left.unlink()
                self.kept_lapy(mode=0o644 if case=='mode' else 0o755)
                alias=self.work/'alias'
                if alias.exists():alias.unlink()
                if case=='link':os.link(self.app/'lapy.elf',alias)
                self.compile(self.KEPT_HEADER)
                run=self.run_update();self.assertEqual(run.returncode,1,run.stdout)
                for name in ('eboot.bin','lapy.elf','sce_sys/param.json'):self.assertEqual((self.app/name).read_bytes(),b'old')
                self.assertFalse(list(self.app.glob('.ps5steam-*')))
                if case=='link':alias.unlink()

    def test_kept_file_changed_after_the_check_rolls_back_every_published_row(self):
        """1.4.5 review (finding 7): the kept file changes after the first check (here at the last rename): the final check
        catches it and every published file goes back; the kept file is left as found (not ours to restore)."""
        self.kept_lapy();self.compile(self.KEPT_HEADER)
        run=self.run_update(tamper=(4,self.app/'lapy.elf'));self.assertEqual(run.returncode,1,run.stdout)
        self.assertNotIn('install.rollback_failed',run.stdout)
        self.assertEqual((self.app/'eboot.bin').read_bytes(),b'old');self.assertEqual((self.app/'sce_sys/param.json').read_bytes(),b'old')
        self.assertEqual((self.app/'lapy.elf').read_bytes(),b'odd');self.assertFalse(list(self.app.glob('.ps5steam-*')))

    def test_generator_keeps_only_files_the_installed_manifest_names_unchanged(self):
        old,new=self.work/'old',self.work/'new'
        contents={'eboot.bin':(b'eboot-1',b'eboot-2'),'sce_sys/param.json':(b'param',b'param'),'lapy.elf':(b'lapy',b'lapy')}
        for name,(a,b) in contents.items():
            for folder,data in ((old,a),(new,b)):(folder/name).parent.mkdir(parents=True,exist_ok=True);(folder/name).write_bytes(data)
            (self.app/name).write_bytes(a);os.chmod(self.app/name,0o644 if name=='sce_sys/param.json' else 0o755)
        plan=[('eboot.bin',True),('lapy.elf',True),('sce_sys/param.json',True)]
        digests={n:hashlib.sha256(a).hexdigest() for n,(a,_) in contents.items()}
        # Installed manifest names both unchanged files: only eboot.bin is embedded.
        embedded=native_app.write_update_data(self.work/'update_data.h',old,new,plan,digests)
        header=(self.work/'update_data.h').read_text()
        self.assertEqual(embedded,len(b'eboot-2'));self.assertEqual(header.count('static const unsigned char blob_'),1)
        self.assertIn('{"lapy.elf","'+digests['lapy.elf']+'",4,NULL,4,0755}',header)
        self.assertEqual(native_app.kept_files(old,new,plan,digests),['lapy.elf','sce_sys/param.json'])
        self.compile()
        before=os.stat(self.app/'lapy.elf')
        run=self.run_update();self.assertEqual(run.returncode,0,run.stdout+run.stderr)
        for name,(_,b) in contents.items():self.assertEqual((self.app/name).read_bytes(),b,name)
        self.assertEqual(os.stat(self.app/'lapy.elf').st_ino,before.st_ino)
        # No manifest (None), a manifest without the file, or naming another digest: everything embedded as before.
        for installed in (None,{},{'lapy.elf':'0'*64,'sce_sys/param.json':'0'*64},'not a dict'):
            with self.subTest(installed=installed):
                embedded=native_app.write_update_data(self.work/'update_data.h',old,new,plan,installed)
                self.assertEqual(embedded,len(b'eboot-2')+len(b'param')+len(b'lapy'))
                self.assertNotIn(',NULL,',(self.work/'update_data.h').read_text())
                self.assertEqual(native_app.kept_files(old,new,plan,installed),[])


if __name__=='__main__': unittest.main()


class BuildUpdateTests(unittest.TestCase):
    """O18 through `build_update()` (1.4.5 review, finding 8): the trusted baseline (the deployed copy and its manifest, or the
    known-good stand-in of a first update) is what the console is checked against; files are kept only with the deployed
    manifest's well-formed digests and without --full - a stand-in, a malformed digest list or --full embed every file."""
    def setUp(self):
        from unittest import mock
        self.tmp=tempfile.TemporaryDirectory();r=Path(self.tmp.name)
        for name in ['scripts/native_app.py','scripts/ps5.py','scripts/diagnostics.py','console/update_screen.c','src/diagnostics.c',
                     'src/diagnostics.h',*native_app.CONSOLE_LANG_INPUTS]:
            (r/name).parent.mkdir(parents=True,exist_ok=True);(r/name).write_text('x')
        self.old={n:(b'old '+n.encode()) for n in native_app.PACKAGE_FILES};self.new=dict(self.old);self.new['eboot.bin']=b'new eboot'
        self.app=r/'dist'/native_app.TITLE;self.deployed=r/'.toolchain/deployed'/native_app.TITLE
        for folder,files in ((self.app,self.new),(self.deployed/'package',self.old)):
            for n,d in files.items():(folder/n).parent.mkdir(parents=True,exist_ok=True);(folder/n).write_bytes(d)
        digest=lambda files:{n:hashlib.sha256(d).hexdigest() for n,d in files.items()}
        self.old_manifest={'build_id':'0ld000000000','files_sha256':digest(self.old)}
        (r/'dist/native-build-info.json').write_text(json.dumps({'build_id':'new000000000','files_sha256':digest(self.new)}))
        def run(args,**kw):
            out=Path(str(args[args.index('-o')+1]));out.write_bytes(b'ELF');return subprocess.CompletedProcess(args,0)
        self.patches=[mock.patch.object(native_app,'ROOT',r),mock.patch.object(native_app,'APP',self.app),
                      mock.patch.object(native_app,'WORK',r/'build/native'),mock.patch.object(native_app.ps5,'DIST',r/'dist'),
                      mock.patch.object(native_app.ps5,'TOOLS',r/'.toolchain'),mock.patch.object(native_app.ps5,'environment',lambda:(None,{'LLVM_CONFIG':'llvm-config'})),
                      mock.patch.object(native_app.ps5,'run',run),mock.patch.object(native_app.ps5,'verify',lambda p:None),
                      mock.patch.object(native_app.ps5,'payload_clang',lambda config:'prospero-clang'),mock.patch.object(native_app.ps5,'check_payload',lambda p:None)]
        for p in self.patches:p.start()
        self.root=r
    def tearDown(self):
        for p in self.patches:p.stop()
        self.tmp.cleanup()
    def build(self,**kw):
        info=json.loads(native_app.build_update('',**kw).read_text())
        return info,(self.root/'build/native/update/update_data.h').read_text()
    def test_deployed_manifest_keeps_the_unchanged_files(self):
        (self.deployed/'manifest.json').write_text(json.dumps(self.old_manifest))
        info,header=self.build()
        self.assertEqual(info['kept_files'],[n for n in native_app.PACKAGE_FILES if n!='eboot.bin'])
        self.assertEqual(info['embedded_bytes'],len(b'new eboot'));self.assertEqual(header.count(',NULL,'),len(native_app.PACKAGE_FILES)-1)
    def test_full_or_malformed_digests_embed_everything(self):
        bad=dict(self.old_manifest);bad['files_sha256']={**bad['files_sha256'],'lapy.elf':'XYZ'}
        for manifest,kw in ((self.old_manifest,{'full':True}),(bad,{})):
            with self.subTest(full=kw):
                (self.deployed/'manifest.json').write_text(json.dumps(manifest))
                if manifest is bad:   # the baseline check of the copy uses the same digests: keep them true for the copy itself
                    from unittest import mock
                    with mock.patch.object(native_app,'expected_package',lambda:(self.deployed,bad)):
                        info,header=self.build(**kw)
                else:info,header=self.build(**kw)
                self.assertEqual(info['kept_files'],[]);self.assertNotIn(',NULL,',header)
                self.assertEqual(info['embedded_bytes'],sum(len(d) for d in set(self.new.values())))
    def test_known_good_stand_in_embeds_everything(self):
        known=self.root/'dist/known-good/75985242846c';(known/native_app.TITLE).mkdir(parents=True)
        for n,d in self.old.items():(known/native_app.TITLE/n).parent.mkdir(parents=True,exist_ok=True);(known/native_app.TITLE/n).write_bytes(d)
        (known/'verification.json').write_text(json.dumps({'full_screen':True}))
        (known/'native-build-info.json').write_text(json.dumps(self.old_manifest))
        info,header=self.build()
        self.assertTrue((self.deployed/'manifest.json').is_file())   # the stand-in was put in place, as before
        self.assertEqual(info['kept_files'],[]);self.assertNotIn(',NULL,',header)
    def test_cli_flag_reaches_build_update(self):
        from unittest import mock
        with mock.patch.object(native_app,'build_update',side_effect=RuntimeError('stop')) as bu,\
             mock.patch.object(sys,'argv',['native_app.py','update','--full','--host','127.0.0.1']),\
             mock.patch.object(native_app,'build',lambda *a,**k:None),\
             mock.patch.object(native_app.socket,'socket') as route:
            route.return_value.__enter__.return_value.getsockname.return_value=('127.0.0.1',0)
            with self.assertRaisesRegex(RuntimeError,'^stop$'):native_app.main()
        self.assertEqual(bu.call_args.kwargs,{'full':True})


class ReleaseZipTests(unittest.TestCase):
    """`native_app.py release` (docs/NIGHT_PLAN_2026-12-13.md decisions): exactly PACKAGE_FILES + PPSA99587/pw.bin of the private runtime
    (dist/release/runtime-<PS5PCGL_PRIVATE_RUNTIME_VERSION>/pw.bin, checked against its release.json); links and a missing or other
    pw.bin stop before any build; modes 0755 for .bin/.elf/.prx/.sprx, 0644 otherwise; the .sha256 line covers the zip."""
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.dist=Path(self.tmp.name)/'dist'
        app=self.dist/native_app.TITLE
        for name in native_app.PACKAGE_FILES:
            (app/name).parent.mkdir(parents=True,exist_ok=True);(app/name).write_bytes(name.encode())
        (app/'sce_sys/icon0.png').write_bytes(native_app.REPO_ICON.read_bytes())   # the build renders the repository's icon
        (app/'stray.txt').write_text('not in the package')
        self.saved=(native_app.ps5.DIST,native_app.build,native_app.runtime_asset_check);native_app.ps5.DIST=self.dist
        self.builds=[];native_app.build=lambda **kw:self.builds.append(kw) or {'build_id':'abc'}
        self.asset_checks=[];native_app.runtime_asset_check=lambda:self.asset_checks.append(1)   # no network in tests
        self.version=native_app.private_runtime_version();self.folder=self.dist/'release'/f'runtime-{self.version}'
    def tearDown(self):
        native_app.ps5.DIST,native_app.build,native_app.runtime_asset_check=self.saved;self.tmp.cleanup()
    def publish(self,data=b'HOST'*100,digest=None,version=None):
        self.folder.mkdir(parents=True,exist_ok=True);(self.folder/'pw.bin').write_bytes(data)
        (self.folder/'release.json').write_text(json.dumps({'version':version or self.version,'pw_bin_sha256':digest or hashlib.sha256(data).hexdigest()}))
    def stops(self,text):
        with self.assertRaises(SystemExit) as e:native_app.release_zip()
        self.assertIn(text,str(e.exception));self.assertEqual(self.builds,[])
    def test_missing_host_stops_before_the_build(self):
        self.stops('runtime_build.py publish')
    def test_other_host_or_runtime_version_stops(self):
        self.publish(digest='0'*64);self.stops('release.json')
        self.publish(version='0.2.0-ps5steam.1');self.stops('release.json')
    def test_linked_host_stops(self):
        other=Path(self.tmp.name)/'pw.bin';other.write_bytes(b'HOST');self.publish()
        (self.folder/'pw.bin').unlink();(self.folder/'pw.bin').symlink_to(other);self.stops('dowiazaniami')
    def test_linked_runtime_folder_stops(self):
        real=Path(self.tmp.name)/'elsewhere';self.folder=real;self.publish()
        (self.dist/'release').mkdir(parents=True,exist_ok=True)
        (self.dist/'release'/f'runtime-{self.version}').symlink_to(real);self.stops('dowiazaniami')
    def test_packs_the_checked_copy(self):
        import zipfile
        self.publish(data=b'GOOD'*10);target=native_app.release_zip()
        with zipfile.ZipFile(target) as z:self.assertEqual(z.read(f'{native_app.TITLE}/pw.bin'),b'GOOD'*10)
    def test_linked_package_file_stops_before_the_build(self):
        self.publish();app=self.dist/native_app.TITLE;(app/'lapy.elf').unlink();(app/'lapy.elf').symlink_to(app/'eboot.bin')
        self.stops('dowiazanie')   # build() never ran: nothing written through the link
    def test_linked_package_folder_stops_before_the_build(self):
        self.publish();app=self.dist/native_app.TITLE;real=Path(self.tmp.name)/'mod';(app/'sce_module').rename(real)
        (app/'sce_module').symlink_to(real);self.stops('dowiazanie')
    def test_link_made_by_the_build_stops_after_it(self):
        self.publish();app=self.dist/native_app.TITLE
        def linking_build(**kw):
            self.builds.append(kw);(app/'lapy.elf').unlink();(app/'lapy.elf').symlink_to(app/'eboot.bin');return {'build_id':'abc'}
        native_app.build=linking_build
        with self.assertRaises(SystemExit) as e:native_app.release_zip()
        self.assertIn('dowiazanie',str(e.exception));self.assertEqual(len(self.builds),1)
    def test_exact_files_modes_host_and_checksum_of_the_zip(self):
        import zipfile
        self.publish();(self.dist/native_app.TITLE/'pw.bin').write_bytes(b'stale')   # an old copy in the folder never ships
        target=native_app.release_zip()
        with zipfile.ZipFile(target) as z:
            names=sorted(z.namelist())
            self.assertEqual(names,sorted(f'{native_app.TITLE}/{n}' for n in [*native_app.PACKAGE_FILES,'pw.bin']))
            self.assertEqual(z.read(f'{native_app.TITLE}/pw.bin'),b'HOST'*100)
            for n in names:
                mode=z.getinfo(n).external_attr>>16
                self.assertEqual(mode,0o755 if n.endswith(('.bin','.elf','.prx','.sprx')) else 0o644,n)
        line=(target.parent/(target.name+'.sha256')).read_text()
        self.assertEqual(line,f'{hashlib.sha256(target.read_bytes()).hexdigest()}  {target.name}\n')
        self.assertEqual(self.builds,[{'gpu':True,'release':True}])
    def test_prerelease_zip_is_named_test(self):
        # prereleases: PPSA99587-X.Y.Z-test.zip, so the catalogue bot (stable name with the version changed) never takes them
        self.publish();version=(ROOT/'VERSION').read_text().strip()
        target=native_app.release_zip(prerelease=True)
        self.assertEqual(target.name,f'{native_app.TITLE}-{version}-test.zip')
        line=(target.parent/(target.name+'.sha256')).read_text()
        self.assertEqual(line,f'{hashlib.sha256(target.read_bytes()).hexdigest()}  {target.name}\n')
        self.assertFalse((target.parent/f'{native_app.TITLE}-{version}.zip').exists())
        self.assertEqual(native_app.release_zip().name,f'{native_app.TITLE}-{version}.zip')   # default unchanged
    def test_runtime_asset_check_runs_for_stable_and_prerelease(self):
        # review 2 (runtime .37): the release always checks the pinned runtime assets on GitHub first
        self.publish();native_app.release_zip();native_app.release_zip(prerelease=True)
        self.assertEqual(len(self.asset_checks),2);self.assertEqual(len(self.builds),2)
    def test_failed_runtime_asset_check_stops_before_the_build(self):
        self.publish()
        def refused():raise SystemExit('Zasoby runtime\'u niedostepne')
        native_app.runtime_asset_check=refused
        for pre in (False,True):
            with self.assertRaises(SystemExit) as e:native_app.release_zip(prerelease=pre)
            self.assertIn('Zasoby',str(e.exception))
        self.assertEqual(self.builds,[]);self.assertEqual(list((self.dist/'release').glob('*.zip')),[])
    def test_skip_runtime_asset_check_only_when_asked(self):
        self.publish();native_app.release_zip(skip_runtime_asset_check=True)
        self.assertEqual(self.asset_checks,[]);self.assertEqual(len(self.builds),1)
    def test_runtime_asset_check_runs_the_checker_and_needs_exit_0(self):
        from unittest import mock
        check=self.saved[2]
        for code in (1,2):
            with mock.patch.object(native_app.subprocess,'run',return_value=subprocess.CompletedProcess([],code)) as run:
                with self.assertRaises(SystemExit) as e:check()
            self.assertIn(f'kod {code}',str(e.exception))
            self.assertEqual(run.call_args.args[0],[sys.executable,str(ROOT/'scripts/release_check_runtime_assets.py')])
        with mock.patch.object(native_app.subprocess,'run',return_value=subprocess.CompletedProcess([],0)):
            self.assertIsNone(check())
    def test_cli_flag_reaches_release_zip(self):
        from unittest import mock
        for argv,skip,pre in ((['release'],False,False),(['release','--prerelease'],False,True),
                              (['release','--skip-runtime-asset-check'],True,False),
                              (['release','--prerelease','--skip-runtime-asset-check'],True,True)):
            with mock.patch.object(native_app,'release_zip') as rz,mock.patch.object(sys,'argv',['native_app.py',*argv]):
                native_app.main()
            rz.assert_called_once_with(prerelease=pre,skip_runtime_asset_check=skip)
    def test_built_icon_other_than_the_repository_one_stops(self):
        self.publish();app=self.dist/native_app.TITLE
        def other_icon(**kw):
            self.builds.append(kw);(app/'sce_sys/icon0.png').write_bytes(b'\x89PNG other');return {'build_id':'abc'}
        native_app.build=other_icon
        with self.assertRaises(SystemExit) as e:native_app.release_zip()
        self.assertIn('packaging/sce_sys/icon0.png',str(e.exception))
        self.assertFalse((self.dist/'release'/f'{native_app.TITLE}-{(ROOT/"VERSION").read_text().strip()}.zip').exists())


class RepositoryMetadataTests(unittest.TestCase):
    def test_explicit_and_fallback_network_configuration(self):
        from unittest import mock
        with tempfile.TemporaryDirectory() as work, mock.patch.object(native_app, 'ROOT', Path(work)), mock.patch('builtins.print') as output:
            self.assertEqual(native_app.network_configuration(True), 'builtin-release')
            output.assert_not_called()
            self.assertEqual(native_app.network_configuration(False), 'builtin-fallback')
            output.assert_called_once()
            self.assertIn('built-in', output.call_args.args[0])
            (Path(work) / 'config').mkdir()
            for name in ('server-ca.pem', 'network.json'):
                (Path(work) / 'config' / name).touch()
                self.assertEqual(native_app.network_configuration(False), 'local')
            output.assert_called_once()

    """Catalogues (ProsperoStore, docs/RELEASE.md) read contentVersion and the icon from the repository at the release tag:
    packaging/sce_sys/param.json carries VERSION's contentVersion, packaging/sce_sys/icon0.png is render_icon's output."""
    def test_committed_content_version_is_the_version(self):
        version=(ROOT/'VERSION').read_text().strip()
        param=json.loads((ROOT/'packaging/sce_sys/param.json').read_text())
        self.assertEqual(param['contentVersion'],native_app.ps5.content_version(version),
                         'VERSION changed: set packaging/sce_sys/param.json contentVersion (docs/VERSIONING.md)')
        native_app.repo_metadata_check()
    def test_build_still_writes_content_version_from_version(self):
        with tempfile.TemporaryDirectory() as d:
            target=Path(d)/'param.json';native_app.write_param(target,'2.7.15')
            built=json.loads(target.read_text());repo=json.loads((ROOT/'packaging/sce_sys/param.json').read_text())
        self.assertEqual(built['contentVersion'],'02.007.015')
        self.assertEqual({k:v for k,v in built.items() if k!='contentVersion'},{k:v for k,v in repo.items() if k!='contentVersion'})
    def test_committed_icon_is_a_512_png_under_2_mib(self):
        data=native_app.REPO_ICON.read_bytes()
        self.assertEqual(data[:8],b'\x89PNG\r\n\x1a\n');self.assertLessEqual(len(data),2*1024*1024)
        self.assertEqual(data[12:16],b'IHDR');self.assertEqual((int.from_bytes(data[16:20],'big'),int.from_bytes(data[20:24],'big')),(512,512))
    @unittest.skipUnless((ROOT/'.toolchain/render-python/bin/python').exists(),'render-python venv (scripts/ps5.py render_python) missing')
    def test_committed_icon_is_what_render_icon_draws(self):
        with tempfile.TemporaryDirectory() as d:
            target=Path(d)/'icon0.png';native_app.render_icon(target);fresh=target.read_bytes()
        self.assertEqual(fresh,native_app.REPO_ICON.read_bytes(),'ICON_SCRIPT changed: write its output to packaging/sce_sys/icon0.png')
