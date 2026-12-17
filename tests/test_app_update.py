"""App self-update from GitHub releases with rollback (src/app_update.c); release_fetch_* stubbed in the harness."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile
import unittest
import zipfile

ROOT=Path(__file__).resolve().parent.parent
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:abort_on_error=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
SAN=['-fsanitize=address,undefined','-fno-sanitize-recover=undefined']
OWNER_REPO='sysophelper-droid/ps5pcgl'
JOURNAL='PS5PCGL-UPDATE 1\n'

def content_version(v):
    a,b,c=(int(x) for x in v.split('.'));return f'{a:02d}.{b:03d}.{c:03d}'
def param(version,title='PPSA99587'):
    return json.dumps({'titleId':title,'contentVersion':content_version(version),'masterVersion':'01.00'},indent=2).encode()
def app_files(version,extra=None):
    files={'eboot.bin':b'eboot-'+version.encode()*1000,'sce_sys/param.json':param(version),'sce_sys/icon0.png':b'icon'+version.encode(),
           'sce_module/libc.prx':b'libc-'+version.encode(),'psfwd/eboot.bin':b'fwd-'+version.encode(),'lapy.elf':b'lapy'}
    files.update(extra or {});return {k:v for k,v in files.items() if v is not None}
def write_tree(root,files):
    for rel,data in files.items():
        p=root/rel;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(data)
def read_tree(root):
    return {p.relative_to(root).as_posix():p.read_bytes() for p in sorted(root.rglob('*')) if p.is_file() and not p.is_symlink()}

class AppUpdateTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.bin=Path(cls.tmp.name)/'app_update'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror',*SAN,'-DAPP_PATHS_TEST','-DAPP_UPDATE_TEST',
                        '-I',str(ROOT/'src'),str(ROOT/'tests/app_update_harness.c'),str(ROOT/'src/app_update.c'),
                        str(ROOT/'src/runtime_prospero.c'),str(ROOT/'src/app_paths.c'),str(ROOT/'src/memory_budget.c'),
                        '-o',str(cls.bin)],check=True)
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def setUp(self):
        self.work=Path(tempfile.mkdtemp(dir=self.tmp.name))
        self.app=self.work/'homebrew'/'PPSA99587';self.upd=self.work/'data'/'update';self.assets=self.work/'assets'
        self.assets.mkdir();(self.work/'data').mkdir()
    def tearDown(self):shutil.rmtree(self.work,ignore_errors=True)

    def run_raw(self,*args,env=None):
        return subprocess.run([str(self.bin),*map(str,args)],capture_output=True,text=True,env={**ENV,**(env or {})},timeout=120)
    def run_json(self,*args,env=None):
        out=self.run_raw(*args,env=env);self.assertEqual(out.returncode,0,out.stderr)
        return json.loads(out.stdout.strip().splitlines()[-1])
    def make_zip(self,version,files=None,links=None,name=None):
        files=files if files is not None else app_files(version,{'pw.bin':b'host-'+version.encode()})
        target=self.assets/(name or f'PPSA99587-{version}.zip')
        with zipfile.ZipFile(target,'w',zipfile.ZIP_DEFLATED) as z:
            for rel,data in sorted(files.items()):
                info=zipfile.ZipInfo(f'PPSA99587/{rel}',(2026,1,1,0,0,0))
                info.external_attr=(0o755 if rel.endswith(('.bin','.elf')) else 0o644)<<16;info.compress_type=zipfile.ZIP_DEFLATED;z.writestr(info,data)
            for rel,dest in (links or {}).items():
                info=zipfile.ZipInfo(f'PPSA99587/{rel}',(2026,1,1,0,0,0));info.external_attr=(stat.S_IFLNK|0o777)<<16;z.writestr(info,dest)
        return target,files
    def release(self,version,digest=True,prerelease=False,draft=False,body='',asset=None,size=None,state='uploaded',zip_path=None):
        zp=zip_path or self.assets/f'PPSA99587-{version}.zip'
        data=zp.read_bytes() if zp.exists() else b'x'
        a={'name':asset or f'PPSA99587-{version}.zip','size':size if size is not None else len(data),'state':state,
           'browser_download_url':f'https://github.com/{OWNER_REPO}/releases/download/v{version}/PPSA99587-{version}.zip'}
        if digest is True:a['digest']='sha256:'+hashlib.sha256(data).hexdigest()
        elif digest:a['digest']=digest
        return {'tag_name':f'v{version}','draft':draft,'prerelease':prerelease,'body':body,'assets':[a,{'name':'notes.txt','size':1}]}
    def api(self,releases,name='api.json'):
        p=self.work/name;p.write_text(json.dumps(releases));return p
    def select(self,releases,channel=0,baseline='1.3.0'):
        return self.run_json('select',self.api(releases),channel,baseline)
    def installed(self,version='1.3.0',extra=None):
        files=app_files(version,{'old_only.txt':b'old',**(extra or {})});write_tree(self.app,files);return files

    # ---- versions and release selection ------------------------------------------------------------------------------
    def test_versions(self):
        for text,packed in [('1.3.0',1003000),('0.0.1',1),('99.999.999',99999999),('1.10.0',1010000)]:
            self.assertEqual(self.run_json('version',text),{'rc':0,'packed':packed,'text':text})
        for bad in ['01.3.0','1.3','1.3.0-rc1','v1.3.0','100.0.0','1.1000.0','1..0','','1.3.0 ','1.03.0']:
            self.assertEqual(self.run_json('version',bad)['rc'],-1,bad)
        self.assertEqual(self.run_json('content','01.003.001')['packed'],1003001)
        for bad in ['1.3.1','01.03.001','01.003.0011','01.003.001x','001.003.001']:
            self.assertEqual(self.run_json('content',bad)['rc'],-1,bad)
    def test_select_skips_drafts_and_prereleases_off_the_test_channel(self):
        rel=[self.release('1.5.0',draft=True),self.release('1.4.0',prerelease=True),self.release('1.3.1'),self.release('1.2.0'),
             {'tag_name':'latest','draft':False,'prerelease':False,'assets':[]},{'tag_name':'v1.9','assets':[]},
             {'tag_name':'v01.9.0','assets':[]},self.release('runtime-0.2.0',asset='x'),'garbage',42]
        r=self.select(rel)
        self.assertEqual((r['rc'],r['version'],r['tag'],r['asset'],r['prerelease']),(0,'1.3.1','v1.3.1','PPSA99587-1.3.1.zip',0))
        self.assertEqual(r['path'],f'/{OWNER_REPO}/releases/download/v1.3.1/PPSA99587-1.3.1.zip')
        self.assertEqual(r['current'],'1.3.0')
        t=self.select(rel,channel=1)
        self.assertEqual((t['rc'],t['version'],t['prerelease']),(0,'1.4.0',1))
        self.assertEqual(self.select(rel,baseline='1.3.1')['rc'],1)
        self.assertEqual(self.select(rel,channel=1,baseline='1.4.0')['rc'],1)   # the draft 1.5.0 is never offered
        self.assertEqual(self.select([])['rc'],1)
        self.assertEqual(self.select(rel,channel=2)['rc'],-1)
    def test_digest_rules(self):
        upper=self.release('1.3.1',digest='sha256:'+'AB'*32)
        self.assertEqual(self.select([upper])['sha256'],'ab'*32)
        # the newest without a digest is refused; an older valid one is still offered
        r=self.select([self.release('1.3.2',digest=False),self.release('1.3.1')])
        self.assertEqual((r['rc'],r['version']),(0,'1.3.1'))
        self.assertEqual(self.select([self.release('1.3.2',digest=False)])['rc'],-7)
        for bad in ['sha256:'+'a'*63,'sha256:'+'g'*64,'sha512:'+'a'*64,'a'*64,'sha256:'+'a'*65]:
            self.assertEqual(self.select([self.release('1.3.1',digest=bad)])['rc'],-7,bad)
        self.assertEqual(self.select([self.release('1.3.1',asset='PPSA99587-1.3.2.zip')])['rc'],-8)
        self.assertEqual(self.select([self.release('1.3.1',state='starter')])['rc'],-8)
        self.assertEqual(self.select([self.release('1.3.1',size=0)])['rc'],-8)
        self.assertEqual(self.select([self.release('1.3.1',size=600*1024*1024)])['rc'],-6)
    def test_release_json_strictness(self):
        ok=self.release('1.3.1')
        for drop in ['draft','prerelease']:
            r=dict(ok);del r[drop];self.assertEqual(self.select([r])['rc'],1,drop)
        r=dict(ok);r['draft']='false';self.assertEqual(self.select([r])['rc'],1)
        a=dict(ok['assets'][0]);del a['state'];self.assertEqual(self.select([{**ok,'assets':[a]}])['rc'],-8)
        a=dict(ok['assets'][0]);a['state']='Uploaded';self.assertEqual(self.select([{**ok,'assets':[a]}])['rc'],-8)
        text=json.dumps([ok])
        for key,dup in [('"tag_name": "v1.3.1"','"tag_name": "v1.3.1", "tag_name": "v9.0.0"'),('"draft": false','"draft": false, "draft": true'),
                        ('"state": "uploaded"','"state": "uploaded", "state": "starter"'),
                        ('"digest": "sha256:','"digest": "sha256:'+'0'*64+'", "digest": "sha256:')]:
            self.assertIn(key,text);p=self.work/'dup.json';p.write_text(text.replace(key,dup,1))
            self.assertEqual(self.run_json('select',p,0,'1.3.0')['rc'],-5,key)
        nested={**ok,'author':{'tag_name':'x','draft':True}}   # same names inside another object: not a duplicate
        self.assertEqual(self.select([nested])['rc'],0)
        bidi='a\u202eb\u2066c\u200fd\u200ee\u2069f\u202ag'
        self.assertEqual(self.select([self.release('1.3.1',body=bidi)])['notes'],'abcdefg')
        # every Bidi_Control (U+061C, U+200E/F, U+202A-E, U+2066-9) and the C1 controls U+0080-U+009F are dropped; U+00A0 and later stay
        every='x'+''.join(chr(c) for c in [0x61c,0x200e,0x200f,*range(0x202a,0x202f),*range(0x2066,0x206a),*range(0x80,0xa0)])+'y\u00a0\u061bz'
        self.assertEqual(self.select([self.release('1.3.1',body=every)])['notes'],'xy\u00a0\u061bz')
    def test_garbage_and_huge_answers(self):
        for text in ['not json','{"tag_name":"v9.0.0"}','[{"tag_name":"v9.0.0",','',' ']:
            p=self.work/'g.json';p.write_text(text)
            self.assertEqual(self.run_json('select',p,0,'1.0.0')['rc'],-5,text)
        big=self.release('1.3.1',body='x'*(3*1024*1024))
        p=self.api([big],'big.json')
        self.assertEqual(self.run_json('select',p,0,'1.0.0')['rc'],-6)
        r=self.run_json('check',self.app,self.upd,p,0,200,0,1000)
        self.assertEqual(r['rc'],-6)
    def test_notes_are_plain_bounded_text(self):
        body='## Changes\r\n<p>Fixed <b>tiles</b></p>\r\n<script>x</script>- \u0007bell\ttab\r\n2 < 3 and żółć 🎮\n\n'
        r=self.select([self.release('1.3.1',body=body)])
        self.assertEqual(r['notes'],'## Changes\nFixed tiles\nx- bell tab\n2 < 3 and żółć 🎮')
        self.assertEqual(r['notes_truncated'],0)
        long=self.select([self.release('1.3.1',body='ż'*5000)])
        self.assertEqual(long['notes_truncated'],1)
        raw=long['notes'].encode()
        self.assertLess(len(raw),2048);self.assertEqual(raw.decode(),'ż'*(len(raw)//2))
        self.assertEqual(self.select([self.release('1.3.1',body=None)])['notes'],'')

    # ---- check cache and rate limit -------------------------------------------------------------------------------------
    def test_check_is_cached_and_rate_limited(self):
        self.installed('1.3.0');self.make_zip('1.3.1')
        p=self.api([self.release('1.3.1')])
        out=self.run_raw('check',self.app,self.upd,p,0,200,0,1000,1001,5000)
        self.assertEqual(out.stdout.split('\n')[0].split(),['0','0','0']);self.assertEqual(json.loads(out.stdout.splitlines()[1])['gets'],1)
        out=self.run_raw('check',self.app,self.upd,p,0,200,1,1000,1030,1100)   # forced: a result younger than 60 s is reused
        self.assertEqual(json.loads(out.stdout.splitlines()[1])['gets'],2)
        out=self.run_raw('check',self.app,self.upd,p,0,403,1,1000,1100,1800,2000)
        self.assertEqual(out.stdout.split('\n')[0].split(),['-4','-4','-4','-4']);self.assertEqual(json.loads(out.stdout.splitlines()[1])['gets'],2)
        # the block survives a restart: a new process asks nothing until check.next (2000+900)
        self.assertEqual(int((self.upd/'check.next').read_text()),2900)
        r=self.run_json('check',self.app,self.upd,p,0,200,1,2100);self.assertEqual((r['rc'],r['gets']),(-4,0))
        r=self.run_json('check',self.app,self.upd,p,0,200,0,3000);self.assertEqual((r['rc'],r['gets']),(0,1))
        for bad in [str(10**12),'garbage','-5']:   # absurd, damaged or past: ignored
            (self.upd/'check.next').write_text(bad+'\n')
            r=self.run_json('check',self.app,self.upd,p,0,200,0,3000);self.assertEqual((r['rc'],r['gets']),(0,1),bad)
        (self.upd/'check.next').unlink()
        self.assertEqual(self.run_json('check',self.app,self.upd,p,0,429,0,1)['rc'],-4)
        self.assertEqual(int((self.upd/'check.next').read_text()),901)
        (self.upd/'check.next').unlink()
        self.assertEqual(self.run_json('check',self.app,self.upd,p,0,404,0,1)['rc'],-3)
        # no network: not cached; automatic checks wait 60 s, a forced one asks at once
        out=self.run_raw('check',self.app,self.upd,'-',0,200,0,1,2,30,61)
        self.assertEqual(out.stdout.split('\n')[0].split(),['-2','-2','-2','-2']);self.assertEqual(json.loads(out.stdout.splitlines()[1])['gets'],2)
        out=self.run_raw('check',self.app,self.upd,'-',0,200,1,1,2)
        self.assertEqual(json.loads(out.stdout.splitlines()[1])['gets'],2)
        # the folder already holds 1.3.1 (installed, not yet restarted): up to date
        write_tree(self.app,{'sce_sys/param.json':param('1.3.1')})
        r=self.run_json('check',self.app,self.upd,p,0,200,0,1)
        self.assertEqual((r['rc'],r['current']),(1,'1.3.1'))

    # ---- install ----------------------------------------------------------------------------------------------------
    def install(self,*extra,channel=0,releases=None,env=None):
        p=self.api(releases or [self.release('1.3.1')])
        return self.run_json('install',self.app,self.upd,p,self.assets,channel,*extra,env=env)
    def test_install_swaps_the_folder_and_keeps_a_backup(self):
        old=self.installed('1.3.0');_,new=self.make_zip('1.3.1')
        (self.app/'eboot.bin').chmod(0o755)
        r=self.install()
        self.assertEqual((r['check'],r['rc'],r['downloads'],r['unzips']),(0,0,1,1),r)
        self.assertEqual(r['path'],f'/{OWNER_REPO}/releases/download/v1.3.1/PPSA99587-1.3.1.zip')
        self.assertTrue(r['mask']&(1<<2) and r['mask']&(1<<6),r['mask'])
        self.assertEqual(read_tree(self.app),{**new,'old_only.txt':b'old'})
        self.assertEqual(read_tree(self.upd/'prev'),old)
        self.assertEqual((self.upd/'prev.added').read_text(),'pw.bin\n')
        self.assertEqual(stat.S_IMODE((self.app/'eboot.bin').stat().st_mode),0o755)
        self.assertEqual(stat.S_IMODE((self.app/'sce_sys/param.json').stat().st_mode),0o644)
        self.assertEqual(sorted(p.name for p in self.upd.iterdir()),['prev','prev.added','prev.lst'])
        self.assertEqual(self.run_json('prev',self.app,self.upd),{'rc':0,'version':'1.3.0','installed':1003001})
        self.assertEqual(self.run_json('resume',self.app,self.upd)['rc'],0)
        # nothing newer now
        self.assertEqual(self.install()['check'],1)
    def test_unchanged_files_keep_their_inode_and_have_an_independent_backup(self):
        extra={'assets/keep.png':b'same','assets/fix.png':b'mode','other.elf':b'exe','assets/change.png':b'AAAA'}
        old=self.installed(extra=extra)
        _,new=self.make_zip('1.3.1',app_files('1.3.1',{**extra,'assets/change.png':b'BBBB'}))
        keep=['assets/keep.png','lapy.elf']
        (self.app/'lapy.elf').chmod(0o755)
        (self.app/'other.elf').chmod(0o644)
        (self.app/'assets/fix.png').chmod(0o755)
        (self.app/'assets/keep.png').chmod(0o644)
        before={name:(self.app/name).stat().st_ino for name in old}
        self.assertEqual(self.install()['rc'],0)
        self.assertEqual(read_tree(self.app),{**old,**new})
        self.assertEqual(read_tree(self.upd/'prev'),old)
        for name in keep:
            self.assertEqual((self.app/name).stat().st_ino,before[name])
            self.assertNotEqual((self.upd/'prev'/name).stat().st_ino,before[name])
        for name,mode in [('other.elf',0o755),('assets/fix.png',0o644),('assets/change.png',0o644)]:
            st=(self.app/name).stat()
            self.assertNotEqual(st.st_ino,before[name])
            self.assertEqual(stat.S_IMODE(st.st_mode),mode)
        self.assertEqual(self.run_json('rollback',self.app,self.upd)['rc'],0)
        self.assertEqual(read_tree(self.app),old)
        for name in keep:self.assertEqual((self.app/name).stat().st_ino,before[name])

    def test_resume_rechecks_live_files_kept_during_backup(self):
        old=self.installed();self.make_zip('1.3.1')
        api=self.api([self.release('1.3.1')])
        exe=self.app/'lapy.elf';exe.chmod(0o755)
        for n in range(1,30):
            shutil.rmtree(self.upd,ignore_errors=True)
            out=self.run_raw('install',self.app,self.upd,api,self.assets,0,n)
            self.assertEqual(out.returncode,77,out.stderr)
            if 'state=2' in (self.upd/'journal').read_text():break
        else:self.fail('did not reach SWAP')
        self.assertFalse((self.upd/'staging/PPSA99587/lapy.elf').exists())
        self.assertEqual((self.upd/'prev.tmp/lapy.elf').read_bytes(),old['lapy.elf'])
        exe.write_bytes(b'xxxx')
        self.assertEqual(self.run_json('resume',self.app,self.upd)['rc'],3)
        self.assertEqual(read_tree(self.app),old)
        self.assertFalse((self.upd/'journal').exists())

    def test_prerelease_needs_the_test_channel(self):
        self.installed('1.3.0');self.make_zip('1.3.1')
        rel=[self.release('1.3.1',prerelease=True)]
        self.assertEqual(self.install(releases=rel)['check'],1)
        r=self.install(channel=1,releases=rel);self.assertEqual(r['rc'],0,r)
    def test_prerelease_test_asset_name(self):
        # prereleases are published as PPSA99587-X.Y.Z-test.zip (a catalogue bot follows the stable name); stable keeps the plain name
        T='PPSA99587-1.3.1-test.zip';pp,_=self.make_zip('1.3.1')
        tp,test_files=self.make_zip('1.3.1',app_files('1.3.1',{'pw.bin':b'host-test-build'}),name=T)   # other bytes: other digest
        self.assertNotEqual(hashlib.sha256(tp.read_bytes()).hexdigest(),hashlib.sha256(pp.read_bytes()).hexdigest())
        both=self.release('1.3.1',prerelease=True,asset=T,zip_path=tp)
        both['assets'].insert(0,self.release('1.3.1',zip_path=pp)['assets'][0])
        r=self.select([both],channel=1)
        self.assertEqual((r['rc'],r['asset'],r['prerelease']),(0,T,1),r)   # -test preferred even when the plain one is there too
        self.assertEqual(r['path'],f'/{OWNER_REPO}/releases/download/v1.3.1/{T}')
        self.assertEqual(r['sha256'],hashlib.sha256(tp.read_bytes()).hexdigest())
        old=self.select([self.release('1.3.1',prerelease=True)],channel=1)   # releases before 1.4.0: plain name still works
        self.assertEqual((old['rc'],old['asset'],old['prerelease']),(0,'PPSA99587-1.3.1.zip',1),old)
        stable_test=self.release('1.3.1',asset=T,zip_path=tp)                 # a stable release never takes -test
        self.assertEqual(self.select([stable_test])['rc'],-8)
        self.assertEqual(self.select([stable_test],channel=1)['rc'],-8)
        r=self.select([stable_test,self.release('1.3.0')],baseline='1.2.0')   # an older stable one is still offered
        self.assertEqual((r['rc'],r['version']),(0,'1.3.0'))
        self.assertEqual(self.select([both])['rc'],1)                         # the stable channel never sees prereleases
        # a broken -test asset is not replaced by the plain one
        bad=self.release('1.3.1',prerelease=True,asset=T,zip_path=tp,digest=False);bad['assets'].insert(0,self.release('1.3.1',zip_path=pp)['assets'][0])
        self.assertEqual(self.select([bad],channel=1)['rc'],-7)
        # install: the -test asset of a prerelease downloads under its own name
        self.installed('1.3.0');r=self.install(channel=1,releases=[both])
        self.assertEqual((r['rc'],r['downloads']),(0,1),r)
        self.assertEqual(r['path'],f'/{OWNER_REPO}/releases/download/v1.3.1/{T}')
        self.assertEqual((self.app/'pw.bin').read_bytes(),b'host-test-build')   # the -test asset's content was installed
    def test_install_info_test_asset_needs_prerelease(self):
        self.installed('1.3.0');T='PPSA99587-1.3.1-test.zip';self.make_zip('1.3.1',name=T)
        r=self.run_json('install_info',self.app,self.upd,self.assets,'1.3.1',env={'APP_UPDATE_INFO_ASSET':T})
        self.assertEqual((r['rc'],r['downloads']),(-1,0))
        shutil.copy(self.assets/T,self.assets/'PPSA99587-1.3.1-beta.zip')   # no other suffix, even for a prerelease
        r=self.run_json('install_info',self.app,self.upd,self.assets,'1.3.1',env={'APP_UPDATE_INFO_ASSET':'PPSA99587-1.3.1-beta.zip','APP_UPDATE_INFO_PRE':'1'})
        self.assertEqual((r['rc'],r['downloads']),(-1,0))
        r=self.run_json('install_info',self.app,self.upd,self.assets,'1.3.1',env={'APP_UPDATE_INFO_ASSET':T,'APP_UPDATE_INFO_PRE':'1'})
        self.assertEqual((r['rc'],r['downloads']),(0,1),r)
    def assert_refused(self,r,code,old):
        self.assertEqual(r['rc'],code,r)
        self.assertEqual(read_tree(self.app),old)
        self.assertFalse((self.upd/'journal').exists());self.assertFalse((self.upd/'staging').exists())
        self.assertFalse((self.upd/'prev').exists())
    def test_refuses_lower_or_equal_content_version_and_wrong_title(self):
        old=self.installed('1.3.0')
        self.make_zip('1.3.1',app_files('1.3.1',{'sce_sys/param.json':param('1.3.0')}))
        self.assert_refused(self.install(),-13,old)
        self.make_zip('1.3.1',app_files('1.3.1',{'sce_sys/param.json':param('1.2.9')}))
        self.assert_refused(self.install(),-13,old)
        self.make_zip('1.3.1',app_files('1.3.1',{'sce_sys/param.json':param('1.3.2')}))   # not the tag's version
        self.assert_refused(self.install(),-13,old)
        self.make_zip('1.3.1',app_files('1.3.1',{'sce_sys/param.json':param('1.3.1','PPSA99995')}))
        self.assert_refused(self.install(),-12,old)
        self.make_zip('1.3.1',app_files('1.3.1',{'eboot.bin':None}))
        self.assert_refused(self.install(),-11,old)
        self.make_zip('1.3.1',app_files('1.3.1',{'sce_sys/param.json':b'{"titleId":'}))
        self.assert_refused(self.install(),-11,old)
        self.make_zip('1.3.1',app_files('1.3.1'))
        self.assert_refused(self.install(env={'APP_UPDATE_STUB_LINK':'sce_module/evil.prx'}),-11,old)
        self.make_zip('1.3.1',{'readme.txt':b'x'})
        self.assert_refused(self.install(),-11,old)
        # a zip without the PPSA99587/ folder at the top
        target=self.assets/'PPSA99587-1.3.1.zip'
        with zipfile.ZipFile(target,'w') as z:
            for k,v in app_files('1.3.1').items():z.writestr(k,v)
        self.assert_refused(self.install(),-11,old)
        # the asset is not what the API digest says
        self.make_zip('1.3.1');rel=self.release('1.3.1',digest='sha256:'+'0'*64)
        self.assert_refused(self.install(releases=[rel]),-7,old)
    def test_install_arguments_and_limits(self):
        old=self.installed('1.3.0');self.make_zip('1.3.1')
        self.assertEqual(self.run_json('install_info',self.app,self.upd,self.assets,'1.3.1','0'*63)['rc'],-1)
        self.assertEqual(self.run_json('install_info',self.app,self.upd,self.assets,'1.3.1','A'*64)['rc'],-1)
        for path in ['/other/repo/releases/download/v1.3.1/PPSA99587-1.3.1.zip',f'/{OWNER_REPO}/releases/download/v1.3.1/PPSA99587-1.3.2.zip',
                     f'/{OWNER_REPO}/releases/download/v1.3.1/../x/PPSA99587-1.3.1.zip']:
            r=self.run_json('install_info',self.app,self.upd,self.assets,'1.3.1',hashlib.sha256((self.assets/'PPSA99587-1.3.1.zip').read_bytes()).hexdigest(),path)
            self.assertEqual((r['rc'],r['downloads']),(-1,0),path)
        self.make_zip('1.2.0')
        self.assertEqual(self.run_json('install_info',self.app,self.upd,self.assets,'1.2.0')['rc'],-13)
        r=self.install(-1,0)   # nothing free above the reserve
        self.assertEqual((r['rc'],r['downloads']),(-14,0))
        r=self.install(-1,-1,1)   # cancelled
        self.assertEqual(r['rc'],-19)
        self.assertEqual(read_tree(self.app),old)
        self.upd.mkdir(exist_ok=True);(self.upd/'journal').write_text('garbage')
        self.assertEqual(self.install()['rc'],-21)
        self.assertEqual(self.run_json('resume',self.app,self.upd)['rc'],2)   # nothing staged: discarded
        self.assertEqual(read_tree(self.app),old)
        self.upd.mkdir(exist_ok=True);(self.upd/'journal').write_text('garbage')
        (self.upd/'journal').unlink()
        self.assertEqual(self.install()['rc'],0)
    def test_download_is_reused_when_its_digest_matches(self):
        self.installed('1.3.0');zp,_=self.make_zip('1.3.1')
        (self.upd/'download').mkdir(parents=True);shutil.copy(zp,self.upd/'download'/zp.name)
        r=self.install();self.assertEqual((r['rc'],r['downloads']),(0,0))
    def test_leftovers_without_journal_are_cleaned_at_start(self):
        old=self.installed('1.3.0')
        write_tree(self.upd,{'staging/PPSA99587/eboot.bin':b'x','prev.tmp/eboot.bin':b'y','remove.lst':b'eboot.bin\n'})
        (self.app/'.ps5pcgl-update-probe').write_bytes(b'1')
        self.assertEqual(self.run_json('resume',self.app,self.upd)['rc'],0)
        self.assertEqual(sorted(p.name for p in self.upd.iterdir()),[])
        self.assertEqual(read_tree(self.app),old)
        self.assertEqual(self.run_json('resume',self.work/'none',self.work/'none-work')['rc'],0)

    def test_resume_cleanup_is_not_a_failure_and_failures_are_counted_per_start(self):
        # 2026-12-13 review (defect B): leftovers that cannot be removed after a complete swap (journal state 3) are CLEANUP (4),
        # never a failure; a real failure counts consecutive starts with the same result, a good start clears it.
        old=self.installed('1.3.0')
        write_tree(self.upd,{'journal':(JOURNAL+'op=1\nstate=3\n').encode(),'staging/x/f':b'1'})
        (self.upd/'staging/x').chmod(0o500)
        try:
            r=self.run_json('resume',self.app,self.upd)
        finally:
            (self.upd/'staging/x').chmod(0o700)
        self.assertEqual((r['rc'],r['failures'],r['folder']),(4,0,1003000))
        self.assertEqual(read_tree(self.app),old)
        self.assertEqual(self.run_json('resume',self.app,self.upd)['rc'],1)   # cleaned now: state 3 finished
        shutil.rmtree(self.app);(self.work/'real').mkdir();(self.app).symlink_to(self.work/'real')   # app folder is a link: fails
        (self.upd/'journal').write_text(JOURNAL+'op=1\nstate=2\n')
        a=self.run_json('resume',self.app,self.upd);b=self.run_json('resume',self.app,self.upd)
        self.assertEqual((a['rc'],a['failures'],b['rc'],b['failures']),(-15,1,-15,2))
        self.app.unlink();write_tree(self.app,old);(self.upd/'journal').unlink()
        self.assertEqual(self.run_json('resume',self.app,self.upd)['failures'],0)
        self.assertFalse((self.upd/'resume.failed').exists())
        # the count cannot be stored (resume.failed is a folder): -1, the caller never blocks on it
        shutil.rmtree(self.app);(self.app).symlink_to(self.work/'real');(self.upd/'journal').write_text(JOURNAL+'op=1\nstate=2\n')
        (self.upd/'resume.failed').mkdir()
        r=self.run_json('resume',self.app,self.upd);self.assertEqual((r['rc'],r['failures']),(-15,-1))

    # ---- power cut at every step ------------------------------------------------------------------------------------
    def crash_loop(self,run,old,new,after=None):
        outcomes=[];n=1
        while True:
            out=run(n)
            if out.returncode==0:break
            self.assertEqual(out.returncode,77,out.stderr)
            r=self.run_json('resume',self.app,self.upd)['rc']
            tree=read_tree(self.app)
            self.assertIn(tree,(old,new),f'checkpoint {n}: half-updated folder')
            self.assertEqual(r,1 if tree==new else 2 if tree==old else -1,f'checkpoint {n}')
            self.assertFalse((self.upd/'journal').exists())
            self.assertEqual(self.run_json('resume',self.app,self.upd)['rc'],0)
            outcomes.append(r)
            if after:after(n,r)
            n+=1;self.assertLess(n,200)
        return outcomes,n
    def test_interrupted_install_is_finished_or_discarded(self):
        old=self.installed('1.3.0');_,files=self.make_zip('1.3.1');new={**files,'old_only.txt':b'old'}
        exe=self.app/'lapy.elf';exe.chmod(0o755);inode=exe.stat().st_ino
        p=self.api([self.release('1.3.1')])
        def run(n):
            write_tree(self.app,old)
            for extra in set(read_tree(self.app))-set(old):(self.app/extra).unlink()
            shutil.rmtree(self.upd,ignore_errors=True)
            return self.run_raw('install',self.app,self.upd,p,self.assets,0,n)
        def after(n,r):
            self.assertEqual(exe.stat().st_ino,inode,f'checkpoint {n}')
            if r==1:self.assertEqual(read_tree(self.upd/'prev'),old,f'checkpoint {n}')
        outcomes,n=self.crash_loop(run,old,new,after)
        self.assertIn(2,outcomes);self.assertIn(1,outcomes);self.assertGreater(n,8)
        self.assertEqual(read_tree(self.app),new)
    def test_rollback_and_interrupted_rollback(self):
        old=self.installed('1.3.0');_,files=self.make_zip('1.3.1');new={**files,'old_only.txt':b'old'}
        self.assertEqual(self.run_json('rollback',self.app,self.upd)['rc'],-20)
        self.assertEqual(self.run_json('prev',self.app,self.upd)['rc'],1)
        self.assertEqual(self.install()['rc'],0)
        r=self.run_json('rollback',self.app,self.upd)
        self.assertEqual(r['rc'],0,r);self.assertTrue(r['mask']&(1<<10))
        self.assertEqual(read_tree(self.app),old)            # pw.bin (added by 1.3.1) removed
        self.assertEqual(read_tree(self.upd/'prev'),new)
        self.assertEqual(self.run_json('prev',self.app,self.upd)['version'],'1.3.1')
        self.assertEqual(self.run_json('rollback',self.app,self.upd)['rc'],0)   # and back again
        self.assertEqual(read_tree(self.app),new);self.assertEqual(read_tree(self.upd/'prev'),old)
        snapshot=self.work/'snap';shutil.copytree(self.upd,snapshot)
        def run(n):
            shutil.rmtree(self.app);write_tree(self.app,new)
            shutil.rmtree(self.upd);shutil.copytree(snapshot,self.upd)
            return self.run_raw('rollback',self.app,self.upd,n)
        outcomes,n=self.crash_loop(run,new,old)
        self.assertIn(1,outcomes);self.assertIn(2,outcomes)
        self.assertEqual(read_tree(self.app),old)
    def test_failed_swap_is_restored_from_the_backup(self):
        old=self.installed('1.3.0');self.make_zip('1.3.1')
        # a folder where a new file must go: the rename fails, the folder is restored and the journal closed
        (self.app/'pw.bin').mkdir();(self.app/'pw.bin'/'x').write_bytes(b'')
        old['pw.bin/x']=b''
        r=self.install();self.assertEqual(r['rc'],-15,r)
        self.assertEqual(read_tree(self.app),old)
        self.assertFalse((self.upd/'journal').exists())

    def test_missing_backup_file_keeps_restore_pending_until_repaired(self):
        old=self.installed();self.make_zip('1.3.1')
        self.assertEqual(self.install()['rc'],0)
        current=read_tree(self.app)
        journal=self.upd/'journal'
        journal.write_text(JOURNAL+'op=1\nstate=4\n')
        backup=self.upd/'prev/eboot.bin'
        backup.unlink()
        self.assertEqual(self.run_json('resume',self.app,self.upd)['rc'],-15)
        self.assertIn('state=4',journal.read_text())
        self.assertEqual(read_tree(self.app),current)
        backup.write_bytes(old['eboot.bin'])
        self.assertEqual(self.run_json('resume',self.app,self.upd)['rc'],3)
        self.assertFalse(journal.exists())
        self.assertEqual((self.app/'eboot.bin').read_bytes(),old['eboot.bin'])

    def test_interrupted_restore_never_rolls_forward(self):
        old=self.installed('1.3.0');self.make_zip('1.3.1')
        (self.app/'pw.bin').mkdir();(self.app/'pw.bin'/'x').write_bytes(b'');old['pw.bin/x']=b''
        p=self.api([self.release('1.3.1')]);outcomes=set();n=1
        while True:
            shutil.rmtree(self.app);write_tree(self.app,old);shutil.rmtree(self.upd,ignore_errors=True)
            out=self.run_raw('install',self.app,self.upd,p,self.assets,0,n)
            if out.returncode==0:
                self.assertEqual(json.loads(out.stdout)['rc'],-15);break
            self.assertEqual(out.returncode,77,out.stderr)
            j=(self.upd/'journal').read_text() if (self.upd/'journal').exists() else ''
            r=self.run_json('resume',self.app,self.upd)['rc']
            self.assertEqual(read_tree(self.app),old,f'checkpoint {n} ({j!r})')
            self.assertIn(r,(0,2,3),f'checkpoint {n}');outcomes.add(r)
            if 'state=4' in j:self.assertEqual(r,3,f'checkpoint {n}')
            self.assertFalse((self.upd/'journal').exists())
            self.assertEqual(self.run_json('resume',self.app,self.upd)['rc'],0)
            self.assertEqual(sorted(x.name for x in self.upd.iterdir() if x.name not in ('prev','prev.added','prev.lst','download')),[])
            n+=1;self.assertLess(n,200)
        self.assertIn(3,outcomes);self.assertIn(2,outcomes)
    def test_unreadable_journal_mid_swap_is_finished(self):
        old=self.installed('1.3.0');_,files=self.make_zip('1.3.1');new={**files,'old_only.txt':b'old'}
        p=self.api([self.release('1.3.1')]);hit=0
        for n in range(1,200):
            shutil.rmtree(self.app);write_tree(self.app,old);shutil.rmtree(self.upd,ignore_errors=True)
            out=self.run_raw('install',self.app,self.upd,p,self.assets,0,n)
            if out.returncode==0:break
            j=(self.upd/'journal').read_text() if (self.upd/'journal').exists() else ''
            if 'state=2' not in j:continue
            (self.upd/'journal').write_text('PS5PCGL-UPDATE 1\nop=9\n')   # damaged
            r=self.run_json('resume',self.app,self.upd)['rc']
            tree=read_tree(self.app)
            self.assertIn((r,tree),[(1,new),(2,old)],f'checkpoint {n}')   # finished, or discarded before any app file changed
            hit+=r==1
            self.assertFalse((self.upd/'journal').exists())
        self.assertGreater(hit,0)
    def test_stale_downloads_are_removed(self):
        self.installed('1.3.0');self.make_zip('1.3.1')
        write_tree(self.upd/'download',{'PPSA99587-1.2.0.zip':b'x','PPSA99587-1.2.0.zip.part':b'y'})
        self.assertEqual(self.install(-1,-1,1)['rc'],-19)   # cancelled after the download
        self.assertEqual(sorted(x.name for x in (self.upd/'download').iterdir()),['PPSA99587-1.3.1.zip'])

    def test_staged_file_changed_before_activation_is_never_rolled_forward(self):
        old=self.installed('1.3.0');_,files=self.make_zip('1.3.1')
        p=self.api([self.release('1.3.1')])
        for n in range(1,200):   # stop in state 2 before any rename, tamper with a staged file, resume
            shutil.rmtree(self.app);write_tree(self.app,old);shutil.rmtree(self.upd,ignore_errors=True)
            out=self.run_raw('install',self.app,self.upd,p,self.assets,0,n)
            self.assertNotEqual(out.returncode,0)
            if 'state=2' in ((self.upd/'journal').read_text() if (self.upd/'journal').exists() else ''):break
        (self.upd/'staging/PPSA99587/eboot.bin').write_bytes(b'evil')
        self.assertEqual(self.run_json('resume',self.app,self.upd)['rc'],3)
        self.assertEqual(read_tree(self.app),old);self.assertFalse((self.upd/'journal').exists())
        lines=(self.upd/'prev.lst').read_text().splitlines()
        self.assertEqual(sorted(l.split(' ',2)[2] for l in lines),sorted(old))
        for l in lines:
            h,size,name=l.split(' ',2);self.assertEqual((h,int(size)),(hashlib.sha256(old[name]).hexdigest(),len(old[name])))
    def test_rollback_refuses_a_damaged_backup_and_normalizes_modes(self):
        old=self.installed('1.3.0');self.make_zip('1.3.1')
        self.assertEqual(self.install()['rc'],0)
        (self.upd/'prev/lapy.elf').write_bytes(b'damaged')
        self.assertEqual(self.run_json('rollback',self.app,self.upd)['rc'],-20)
        (self.upd/'prev/lapy.elf').write_bytes(old['lapy.elf']);(self.upd/'prev/lapy.elf').chmod(0o600);(self.upd/'prev/sce_sys/icon0.png').chmod(0o755)
        self.assertEqual(self.run_json('rollback',self.app,self.upd)['rc'],0)
        self.assertEqual(read_tree(self.app),old)
        self.assertEqual(stat.S_IMODE((self.app/'lapy.elf').stat().st_mode),0o755)
        self.assertEqual(stat.S_IMODE((self.app/'sce_sys/icon0.png').stat().st_mode),0o644)
    def test_links_in_the_work_root_or_app_folder_are_refused(self):
        old=self.installed('1.3.0');self.make_zip('1.3.1')
        outside=self.work/'outside';outside.mkdir()
        # a linked work root
        os.symlink(outside,self.upd)
        self.assertEqual(self.install()['rc'],-15);self.assertEqual(list(outside.iterdir()),[])
        self.upd.unlink()
        # a linked folder inside the app folder: the new file is not written through it
        shutil.rmtree(self.app/'sce_module');os.symlink(outside,self.app/'sce_module')
        self.assertEqual(self.install()['rc'],-15)
        self.assertEqual(list(outside.iterdir()),[]);self.assertFalse((self.upd/'journal').exists())
        (self.app/'sce_module').unlink();write_tree(self.app,old)
        # a linked staging folder left behind is removed, never followed
        self.upd.mkdir(exist_ok=True);(outside/'keep').write_bytes(b'k');os.symlink(outside,self.upd/'staging')
        (self.upd/'download').mkdir(exist_ok=True);os.symlink(outside,self.upd/'download'/'PPSA99587-1.0.0.zip')
        self.assertEqual(self.install()['rc'],0)
        self.assertEqual(sorted(x.name for x in outside.iterdir()),['keep'])
        self.assertEqual(stat.S_IMODE(self.upd.stat().st_mode),0o700)
    def test_cached_zip_must_be_a_regular_file_of_the_asset_size(self):
        self.installed('1.3.0');zp,_=self.make_zip('1.3.1')
        (self.upd/'download').mkdir(parents=True)
        os.mkfifo(self.upd/'download'/zp.name)   # never blocks, never hashed
        r=self.install();self.assertEqual((r['rc'],r['downloads']),(0,1))
    def test_space_counts_the_unpacked_total(self):
        self.installed('1.3.0');_,files=self.make_zip('1.3.1',app_files('1.3.1',{'pw.bin':b'\0'*(3<<20)}))
        r=self.install(-1,2)   # 2 MiB above the reserve: the zip fits, its 3 MiB content does not
        self.assertEqual((r['rc'],r['downloads'],r['unzips']),(-14,1,0))
        r=self.install(-1,5);self.assertEqual((r['rc'],r['downloads']),(0,0))   # the verified zip is reused

if __name__=='__main__':unittest.main()
