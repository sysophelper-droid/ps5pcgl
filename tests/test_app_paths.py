"""Private-root selection and /download0 -> /data migration (src/app_paths.c)."""
import errno
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parent.parent
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:abort_on_error=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}

def dirent(fileno,name,dtype=8,pad=0):
    raw=name.encode();reclen=(8+len(raw)+1+3)//4*4+pad
    return struct.pack('<IHBB',fileno,reclen,dtype,len(raw))+raw+b'\0'*(reclen-8-len(raw))

class AppPathsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.bin=Path(cls.tmp.name)/'app_paths'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined','-DAPP_PATHS_TEST','-I',str(ROOT/'src'),
                        str(ROOT/'tests/app_paths_harness.c'),str(ROOT/'src/app_paths.c'),str(ROOT/'src/memory_budget.c'),
                        '-o',str(cls.bin)],check=True)
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def setUp(self):
        self.work=Path(tempfile.mkdtemp(dir=self.tmp.name))
    def tearDown(self):
        for p in self.work.rglob('*'):
            try: p.chmod(0o700) if p.is_dir() and not p.is_symlink() else None
            except OSError: pass
        self.work.chmod(0o700);shutil.rmtree(self.work,ignore_errors=True)
    def run_json(self,*args):
        out=subprocess.run([str(self.bin),*map(str,args)],capture_output=True,text=True,env=ENV,timeout=60)
        self.assertEqual(out.returncode,0,out.stderr)
        return json.loads(out.stdout)
    def legacy_tree(self,name='legacy'):
        legacy=self.work/name;legacy.mkdir(mode=0o700)
        files={'settings.bin':os.urandom(32),'steam-session.bin':os.urandom(400),'steam-session.key':os.urandom(32),
               'metadata.bin':os.urandom(1_200_000),'cover-000.bin':os.urandom(194_496),'pairing.bin':b''}
        for n,data in files.items():
            (legacy/n).write_bytes(data);(legacy/n).chmod(0o600)
        (legacy/'profiles').mkdir(mode=0o700)
        (legacy/'profiles'/'steam-220.bin').write_bytes(b'profile');(legacy/'profiles'/'steam-220.bin').chmod(0o600)
        files['profiles/steam-220.bin']=b'profile'
        for n in ['settings.lock','metadata.tmp']:
            (legacy/n).write_bytes(b'x')
        return legacy,files
    def assert_copied(self,data,files):
        self.assertEqual(stat.S_IMODE(data.stat().st_mode),0o700)
        for n,content in files.items():
            p=data/n
            self.assertEqual(p.read_bytes(),content,n)
            self.assertEqual(stat.S_IMODE(p.stat().st_mode),0o600,n)
        self.assertFalse((data/'settings.lock').exists());self.assertFalse((data/'metadata.tmp').exists())
        marker=(data/'app-root.bin').read_bytes()
        self.assertEqual(len(marker),64);self.assertEqual(marker[:8],b'PS5ROOT1')
        self.assertFalse(any(p.name in ('.mig-part',) for p in data.rglob('*')))
        self.assertFalse(Path(str(data)+'.migrating').exists())

    def test_paths_layout_and_rejected_arguments(self):
        w=self.work
        paths=self.run_json('build',w/'d0',w/'data',w/'homebrew',w/'pw',0)
        self.assertEqual(paths['private'],str(w/'d0'))
        self.assertEqual(paths['game_profile'],str(w/'d0/profiles/steam-220.bin'))
        self.assertEqual(paths['template'],str(w/'data-runtime/runtime/template/0.2.0-ps5steam1'))
        self.assertEqual(paths['game'],'/mnt/usb0/ps5pcgamelauncher/games/steam-220')
        self.assertEqual(paths['games'],'/mnt/usb0/ps5pcgamelauncher/games')
        self.assertEqual(paths['runtime_private'],str(w/'data-runtime/pw-0.2.0-ps5steam.34'))
        self.assertEqual(paths['runtime_app'],str(w/'homebrew/PPSA99995'))
        self.assertEqual(paths['pw_profile'],str(w/'pw/profiles/steam-220.profile'))
        self.assertEqual(paths['pw_list'],str(w/'pw/profiles/profiles.lst'))
        self.assertEqual(paths['pw_prefix'],str(w/'pw/prefixes/steam-220'))
        self.assertEqual(paths['pw_logs'],str(w/'pw/logs'))
        self.assertEqual(paths['local'],str(w/'d0/local'))
        # runtime .19 (docs/RUNTIME_INTEGRATION_19.md): shared with the runtime title under the prospero-win root
        self.assertEqual((paths['pw_base'],paths['pw_redist'],paths['pw_state']),(str(w/'pw/base'),str(w/'pw/redist/windows'),str(w/'pw/state')))
        granted=self.run_json('build',w/'d0',w/'data',w/'homebrew',w/'pw',1)
        self.assertEqual(granted['private'],str(w/'data'))
        self.assertEqual(granted['launch'],str(w/'data/launch'))
        self.assertEqual(self.run_json('build-errors'),{'ok':1})

    def pw_start(self,fail=0,legacy=False):
        r=self.run_json('pw',self.work/'legacy',self.work/'data',self.work/'pw',fail,*(['legacy'] if legacy else []))
        self.assertEqual(r['managed_end'],0)
        return r

    def pw_tree(self):
        old,new=self.work/'pw',self.work/'data/prospero'
        for part in ('profiles','prefixes','input','logs'):(old/part).mkdir(parents=True)
        for stem in ('steam-220','epic-2','gog-3','local-268435455'):
            (old/'profiles'/(stem+'.profile')).write_bytes(b'old')
            prefix=old/'prefixes'/stem
            (prefix/'drive_c/users').mkdir(parents=True)
            (prefix/'drive_c/users/save').write_bytes(b'progress')
        (old/'input/ps5steam-wasd.input').write_bytes(b'preset')
        return old,new

    def test_pw_moves_only_our_pairs_once_and_keeps_foreign_data(self):
        old,new=self.pw_tree()
        for stem in ['steam-0','steam-0220','custom-123','epic-268435456','local-2.extra','gog-2x']:
            (old/'profiles'/(stem+'.profile')).write_bytes(b'foreign')
            (old/'prefixes'/stem).mkdir()
        (old/'prefixes/steam-777').mkdir()  # no matching profile
        for path in ('input/custom.input','input/ps5steam-x.input.bak','profiles/profiles.lst','logs/session-0.log'):
            (old/path).write_bytes(b'foreign')
        moved={'steam-220','epic-2','gog-3','local-268435455'}
        before={p:p.stat().st_ino for p in old.rglob('*')}
        r=self.pw_start()
        self.assertEqual((r['rc'],r['prefix']),(1,str(new/'prefixes/steam-220')))
        for stem in ('steam-220','epic-2','gog-3','local-268435455'):
            for path in ('profiles/'+stem+'.profile','prefixes/'+stem):
                self.assertEqual((new/path).stat().st_ino,before[old/path])
                self.assertFalse((old/path).exists())
            self.assertEqual((new/'prefixes'/stem/'drive_c/users/save').read_bytes(),b'progress')
        self.assertEqual((new/'input/ps5steam-wasd.input').read_bytes(),b'preset')
        for p,ino in before.items():
            if moved.intersection(p.relative_to(old).parts) or p.stem in moved or p.name=='ps5steam-wasd.input':continue
            self.assertEqual(p.stat().st_ino,ino)
        self.assertFalse((new/'profiles/profiles.lst').exists())
        self.assertFalse((new/'logs').exists())
        (old/'profiles/steam-777.profile').write_bytes(b'later')
        self.assertEqual(self.pw_start()['rc'],1)
        self.assertTrue((old/'profiles/steam-777.profile').exists())
        self.assertEqual(self.pw_start(legacy=True)['blocked'],-1)

    def test_pw_crash_after_prefix_before_profile_and_last_marker(self):
        old,new=self.pw_tree()
        for i in range(1,11):
            r=self.pw_start(fail=2 if i<10 else 1)
            self.assertEqual((r['rc'],r['errno'],r['blocked']),(-1,errno.EIO,-1))
            self.assertTrue((new/'migration.pending').is_file())
            self.assertEqual(self.pw_start(legacy=True)['errno'],errno.EBUSY)
            self.assertFalse((new/'migration.done').exists())
            for stem in ('steam-220','epic-2','gog-3','local-268435455'):
                copies=[f.read_bytes() for root in (old,new) if (f:=root/'prefixes'/stem/'drive_c/users/save').exists()]
                self.assertEqual(copies,[b'progress'])
        self.assertEqual(self.pw_start()['rc'],1)
        self.assertFalse((new/'migration.pending').exists())
        self.assertTrue((new/'migration.done').is_file())
        self.assertEqual(self.pw_start()['rc'],1)

    def test_pw_collision_link_and_unfinished_reset_block_before_first_move(self):
        old,new=self.pw_tree()
        dst=new/'prefixes/steam-220';dst.mkdir(parents=True)
        self.assertEqual(self.pw_start()['errno'],errno.EEXIST)
        self.assertTrue((old/'prefixes/steam-220/drive_c/users/save').exists())
        dst.rmdir()
        for link in (old/'profiles/steam-1.profile',old/'prefixes/steam-220.reset-old',new/'prefixes/steam-220'):
            link.symlink_to(old/'logs')
            self.assertEqual(self.pw_start()['rc'],-1)
            self.assertEqual(len(list((old/'prefixes').glob('*/drive_c/users/save'))),4)
            self.assertFalse((new/'migration.pending').exists())
            link.unlink()
        (old/'prefixes').rename(old/'real')
        (old/'prefixes').symlink_to(old/'real')
        self.assertEqual(self.pw_start()['rc'],-1)
        self.assertTrue((old/'real/steam-220/drive_c/users/save').exists())

    def test_pw_changed_source_or_corrupt_progress_is_never_guessed(self):
        old,new=self.pw_tree()
        self.assertEqual(self.pw_start(fail=1)['rc'],-1)
        (old/'prefixes/steam-220').rename(old/'kept')
        (old/'prefixes/steam-220').mkdir()
        self.assertEqual(self.pw_start()['rc'],-1)
        (new/'migration.pending').write_bytes(b'bad')
        self.assertEqual(self.pw_start()['rc'],-1)
        self.assertEqual((old/'kept/drive_c/users/save').read_bytes(),b'progress')

    def test_fresh_console_creates_marked_data_root(self):
        r=self.run_json('migrate',self.work/'missing',self.work/'data')
        self.assertEqual((r['rc'],r['result'],r['files'],r['managed_end']),(0,3,0,0))
        self.assertTrue((self.work/'data/app-root.bin').is_file())
        again=self.run_json('migrate',self.work/'missing',self.work/'data')
        self.assertEqual((again['rc'],again['result']),(0,1))

    def test_migration_copies_verifies_and_removes_legacy(self):
        legacy,files=self.legacy_tree()
        r=self.run_json('migrate',legacy,self.work/'data')
        self.assertEqual((r['rc'],r['result'],r['managed_end']),(0,2,0),r)
        self.assertEqual(r['files'],len(files));self.assertEqual(r['directories'],1)
        self.assertEqual(r['skipped'],2)  # lock + tmp
        self.assertEqual(r['bytes'],sum(len(v) for v in files.values()))
        self.assert_copied(self.work/'data',files)
        self.assertFalse(legacy.exists());self.assertEqual(r['cleanup_pending'],0)

    def test_unknown_entries_are_never_copied_or_deleted_and_cleanup_is_retried(self):
        legacy,files=self.legacy_tree()
        (legacy/'Bad Name').write_bytes(b'foreign')
        os.symlink('/etc/hosts',legacy/'link')
        r=self.run_json('migrate',legacy,self.work/'data')
        self.assertEqual((r['rc'],r['result'],r['cleanup_pending']),(0,2,1),r)
        self.assertFalse((self.work/'data/Bad Name').exists());self.assertFalse((self.work/'data/link').exists())
        self.assertTrue((legacy/'Bad Name').exists());self.assertTrue((legacy/'link').is_symlink())
        self.assertEqual(sorted(p.name for p in legacy.iterdir()),['Bad Name','link'])
        self.assertTrue((self.work/'data/legacy-cleanup.pending').exists())
        r=self.run_json('migrate',legacy,self.work/'data')
        self.assertEqual((r['result'],r['cleanup_pending']),(1,1))
        (legacy/'Bad Name').unlink();(legacy/'link').unlink()
        r=self.run_json('migrate',legacy,self.work/'data')
        self.assertEqual((r['result'],r['cleanup_pending']),(1,0))
        self.assertFalse(legacy.exists());self.assertFalse((self.work/'data/legacy-cleanup.pending').exists())

    def test_player_local_games_folder_is_never_copied_or_deleted(self):
        # Review (local games): <legacy>/local holds the player's game folders - over the migration limits and with lowercase
        # names alike; the migration neither fails on them (EFBIG/ELOOP) nor copies or removes them.
        legacy,files=self.legacy_tree()
        game=legacy/'local'/'celeste';deep=game.joinpath(*['d%d'%i for i in range(8)]);deep.mkdir(parents=True)
        (deep/'celeste.exe').write_bytes(b'MZ')
        for i in range(5000): (game/('f%d.dat'%i)).write_bytes(b'')
        (legacy/'local'/'Hollow Knight').mkdir();(legacy/'local'/'Hollow Knight'/'hollow_knight.exe').write_bytes(b'MZ')
        r=self.run_json('migrate',legacy,self.work/'data')
        self.assertEqual((r['rc'],r['result'],r['cleanup_pending']),(0,2,1),r)
        self.assertEqual(r['files'],len(files))
        self.assert_copied(self.work/'data',files)
        self.assertFalse((self.work/'data/local').exists())
        self.assertEqual([p.name for p in legacy.iterdir()],['local'])
        self.assertTrue((deep/'celeste.exe').is_file());self.assertTrue((legacy/'local/Hollow Knight/hollow_knight.exe').is_file())
        self.assertEqual(len(list(game.glob('f*.dat'))),5000)

    def test_every_interruption_point_keeps_legacy_and_resumes(self):
        base,files=self.legacy_tree('original')
        snapshot={p.relative_to(base):p.read_bytes() for p in base.rglob('*') if p.is_file()}
        k=1;reused_seen=False
        while True:
            legacy=self.work/f'legacy{k}';data=self.work/f'data{k}'
            shutil.copytree(base,legacy)
            r=self.run_json('migrate',legacy,data,k,errno.EIO)
            if r['rc']==0:
                self.assertGreater(k,5);break
            self.assertEqual(r['errno'],errno.EIO);self.assertEqual(r['managed_end'],0)
            self.assertFalse(data.exists(),k)
            now={p.relative_to(legacy):p.read_bytes() for p in legacy.rglob('*') if p.is_file()}
            self.assertEqual(now,snapshot,k)
            done=self.run_json('migrate',legacy,data)
            self.assertEqual((done['rc'],done['result']),(0,2),(k,done))
            reused_seen|=done['reused']>0
            self.assert_copied(data,files)
            k+=1
            self.assertLess(k,200)
        self.assertTrue(reused_seen)

    def test_space_limits_and_conflicts(self):
        legacy,_=self.legacy_tree()
        r=self.run_json('migrate',legacy,self.work/'data',0,0,1024)
        self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOSPC))
        self.assertFalse((self.work/'data').exists());self.assertFalse((self.work/'data.migrating').exists())
        (self.work/'afile').write_bytes(b'x')
        r=self.run_json('migrate',legacy,self.work/'afile')
        self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOTDIR))
        big=legacy/'metadata.bin'
        with open(big,'r+b') as f:f.truncate(1024*1024*1024+1)
        r=self.run_json('migrate',legacy,self.work/'data2')
        self.assertEqual((r['rc'],r['errno']),(-1,errno.EFBIG))
        r=self.run_json('migrate','relative',self.work/'data3')
        self.assertEqual((r['rc'],r['errno']),(-1,errno.EINVAL))
        r=self.run_json('migrate',legacy,legacy)
        self.assertEqual(r['rc'],-1)

    def occupied_root(self,name):
        """/data/ps5steam populated before the first granted start (runtime template zip over FTP)."""
        data=self.work/name;tpl=data/'runtime/template/0.2.0'
        tpl.mkdir(parents=True);(tpl/'template.json').write_bytes(b'{}');(tpl/'system.reg').write_bytes(b'REGEDIT4\n')
        data.chmod(0o755)
        return data
    def test_existing_unmarked_data_root_is_adopted(self):
        # Verifier fix: an unmarked /data/ps5steam used to fail with EEXIST on every start (permanent degraded mode).
        legacy,files=self.legacy_tree();data=self.occupied_root('data')
        r=self.run_json('migrate',legacy,data)
        self.assertEqual((r['rc'],r['result'],r['managed_end']),(0,2,0),r)
        self.assert_copied(data,files)
        self.assertEqual((data/'runtime/template/0.2.0/system.reg').read_bytes(),b'REGEDIT4\n')
        self.assertFalse(legacy.exists())
        again=self.run_json('migrate',legacy,data)
        self.assertEqual((again['rc'],again['result']),(0,1))
        fresh=self.occupied_root('fresh')
        r=self.run_json('migrate',self.work/'missing',fresh)
        self.assertEqual((r['rc'],r['result']),(0,3),r)
        self.assertTrue((fresh/'app-root.bin').is_file());self.assertEqual(stat.S_IMODE(fresh.stat().st_mode),0o700)
        self.assertTrue((fresh/'runtime/template/0.2.0/template.json').is_file())
        legacy2,_=self.legacy_tree('legacy2');taken=self.occupied_root('taken')
        r=self.run_json('init',1,legacy2,taken)
        self.assertEqual((r['result'],r['root'],r['kind']),(2,str(taken),1),r)
    def test_adopted_root_survives_every_interruption(self):
        base,files=self.legacy_tree('original')
        k=1
        while True:
            legacy=self.work/f'legacy{k}';shutil.copytree(base,legacy);data=self.occupied_root(f'data{k}')
            r=self.run_json('migrate',legacy,data,k,errno.EIO)
            if r['rc']==0:
                self.assertGreater(k,5);break
            self.assertEqual((r['errno'],r['managed_end']),(errno.EIO,0))
            # The legacy store keeps every file; only a durable marker (the last
            # step: a crash right after it) makes the adopted root complete.
            self.assertTrue((legacy/'steam-session.key').exists(),k)
            marked=(data/'app-root.bin').exists()
            done=self.run_json('migrate',legacy,data)
            self.assertEqual((done['rc'],done['result']),(0,1 if marked else 2),(k,done))
            self.assert_copied(data,files)
            self.assertTrue((data/'runtime/template/0.2.0/system.reg').is_file())
            k+=1
            self.assertLess(k,200)

    def test_unreadable_legacy_store_gives_fresh_root(self):
        legacy,_=self.legacy_tree();legacy.chmod(0)
        r=self.run_json('migrate',legacy,self.work/'data')
        legacy.chmod(0o700)
        self.assertEqual((r['rc'],r['result'],r['legacy_unreadable'],r['files']),(0,3,1,0),r)
        self.assertTrue((legacy/'steam-session.key').exists())

    def test_init_selects_root_and_degrades_without_losing_data(self):
        legacy,files=self.legacy_tree()
        r=self.run_json('init',0,legacy,self.work/'data')
        self.assertEqual((r['result'],r['root'],r['kind']),(0,str(legacy),0))
        r=self.run_json('init',1,legacy,self.work/'data')
        self.assertEqual((r['result'],r['root'],r['kind']),(2,str(self.work/'data'),1))
        legacy2,_=self.legacy_tree('legacy2');(self.work/'taken').write_bytes(b'not a folder')
        r=self.run_json('init',1,legacy2,self.work/'taken')
        self.assertEqual((r['result'],r['root'],r['kind'],r['error']),(4,str(legacy2),0,errno.ENOTDIR))
        self.assertTrue((legacy2/'steam-session.bin').exists())
        r=self.run_json('init',1,legacy2,self.work/'data3',3,errno.ENOSPC)
        self.assertEqual((r['result'],r['error']),(4,errno.ENOSPC))

    def test_start_without_grant_after_migration_is_reported_and_its_store_removed_later(self):
        # Wave 4: a start without /data after the migration silently used an empty legacy root; the tokens a new
        # sign-in wrote there were never removed.
        legacy,files=self.legacy_tree()
        r=self.run_json('init',1,legacy,self.work/'data')
        self.assertEqual(r['result'],2);self.assertFalse(legacy.exists())
        self.assertTrue(Path(str(legacy)+'.moved').is_file())
        r=self.run_json('init',0,legacy,self.work/'data')
        self.assertEqual((r['result'],r['root'],r['kind']),(5,str(legacy),0))
        legacy.mkdir(mode=0o700);(legacy/'steam-session.bin').write_bytes(b'new token');(legacy/'settings.bin').write_bytes(b's')
        r=self.run_json('init',1,legacy,self.work/'data')
        self.assertEqual((r['result'],r['kind'],r['cleanup_pending']),(1,1,0))
        self.assertFalse(legacy.exists(),'the second set of credentials must not stay in the legacy store')
        self.assertEqual((self.work/'data'/'steam-session.bin').read_bytes(),files['steam-session.bin'])
        # A console that never migrated is unchanged.
        legacy2,_=self.legacy_tree('legacy2')
        self.assertEqual(self.run_json('init',0,legacy2,self.work/'data2')['result'],0)

    def test_free_space_app0_and_mkdirs(self):
        r=self.run_json('free',self.work/'not/yet/created')
        self.assertEqual(r['rc'],0);self.assertGreater(r['bytes'],0)
        (self.work/'f').write_bytes(b'x')
        self.assertEqual(self.run_json('free',self.work/'f/below')['rc'],-1)
        r=self.run_json('app0',self.work)
        self.assertEqual((r['rc'],r['path']),(0,str(self.work)))
        self.assertEqual(self.run_json('app0',self.work/'none')['rc'],-1)
        r=self.run_json('mkdirs',self.work/'a/b/c')
        self.assertEqual(r['rc'],0);self.assertTrue((self.work/'a/b/c').is_dir())
        self.assertEqual(stat.S_IMODE((self.work/'a/b/c').stat().st_mode),0o700)
        # Verifier fix: folders for the runtime title get 0777 regardless of the umask (022 here).
        (self.work/'shared').mkdir(mode=0o755)
        old=os.umask(0o022)
        try:r=self.run_json('mkdirs',self.work/'shared/pw/profiles','777')
        finally:os.umask(old)
        self.assertEqual(r['rc'],0)
        self.assertEqual(stat.S_IMODE((self.work/'shared/pw').stat().st_mode),0o777)
        self.assertEqual(stat.S_IMODE((self.work/'shared/pw/profiles').stat().st_mode),0o777)
        self.assertEqual(stat.S_IMODE((self.work/'shared').stat().st_mode),0o755)  # existing: untouched
        r=self.run_json('mkdirs',self.work/'f/x')
        self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOTDIR))
    def test_native_dirent_records_and_listing(self):
        buf=dirent(5,'.',4)+dirent(6,'..',4)+dirent(0,'deleted')+dirent(7,'settings.bin')+dirent(8,'x'*255,8,4)+dirent(9,'',8)
        r=self.run_json('dirents',buf.hex())
        self.assertEqual(r['count'],4);self.assertEqual(r['names'][:3],['.','..','settings.bin']);self.assertEqual(r['names'][3],'x'*255)
        for bad in [buf+b'\1\0\0\0',dirent(1,'a')[:-1]+b'',struct.pack('<IHBB',1,4,8,0),struct.pack('<IHBB',1,12,8,9)+b'abcd',
                    struct.pack('<IHBB',1,64,8,1)+b'a'*8]:
            self.assertEqual(self.run_json('dirents',bad.hex())['count'],-1,bad.hex())
        self.assertEqual(self.run_json('dirents',(struct.pack('<IHBB',1,12,8,2)+b'a\0bc').hex())['count'],0)
        for n in ['b','a','c']:(self.work/n).write_bytes(b'')
        r=self.run_json('list',self.work)
        self.assertEqual((r['rc'],r['errno'],r['managed_end']),(0,0,0));self.assertEqual(sorted(r['names']),['.','..','a','b','c'])
        self.assertEqual(self.run_json('list',self.work/'none'),{'rc':-1,'errno':errno.ENOENT})

if __name__=='__main__':
    unittest.main()
