import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parent.parent

class SettingsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build=tempfile.TemporaryDirectory();work=Path(cls.build.name)
        common=['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-I',str(ROOT/'src')]
        obj=work/'store.o';cls.program=work/'settings'
        subprocess.run(common+['-DSETTINGS_TEST','-Dwrite=store_test_write','-Dfsync=store_test_fsync',
            '-Drename=store_test_rename','-Dfstatfs=store_test_fstatfs','-c',str(ROOT/'src/settings_store.c'),'-o',str(obj)],check=True)
        platform=work/'platform.o'
        subprocess.run(common+['-Dfstatfs=store_test_fstatfs','-c',str(ROOT/'src/settings_platform.c'),'-o',str(platform)],check=True)
        subprocess.run(common+[str(ROOT/'tests/settings_harness.c'),str(obj),str(platform),'-o',str(cls.program)],check=True)

    @classmethod
    def tearDownClass(cls):cls.build.cleanup()
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.data=Path(self.temp.name)/'data'
    def tearDown(self):self.temp.cleanup()
    def run_store(self,action='load',tile=0,env=None,expected=0):
        result=subprocess.run([self.program,self.data,action,str(tile)],capture_output=True,text=True,
                              env={**os.environ,**(env or {})},timeout=5)
        self.assertEqual(result.returncode,expected,result.stderr+result.stdout)
        return json.loads(result.stdout) if result.stdout else None
    def test_download_server_preference_accepts_only_hostnames(self):
        self.assertEqual(self.run_store("cdn"), {"valid": 1})
    def test_private_directory_and_restart_persistence(self):
        first=self.run_store();self.assertEqual(first['state'],0);self.assertGreater(first['free_mib'],0)
        self.assertEqual(self.data.stat().st_mode&0o777,0o700)
        saved=self.run_store('save',3);self.assertEqual(saved['tile'],3);self.assertEqual(saved['generation'],1)
        self.assertEqual((self.data/'settings.bin').stat().st_mode&0o777,0o600)
        loaded=self.run_store();self.assertEqual((loaded['state'],loaded['tile'],loaded['generation']),(1,3,1))
    def test_interrupted_partial_file_is_discarded_after_restart(self):
        self.run_store('save',3);original=(self.data/'settings.bin').read_bytes()
        self.assertEqual(self.run_store('interrupt',1)['state'],4)
        self.assertEqual((self.data/'settings.tmp').stat().st_size,17)
        self.assertEqual((self.data/'settings.bin').read_bytes(),original)
        loaded=self.run_store();self.assertEqual(loaded['tile'],3);self.assertFalse((self.data/'settings.tmp').exists())
    def test_real_process_death_at_every_commit_boundary(self):
        for stage in ['write','1','2','3','4','5','6','7']:
            with self.subTest(stage=stage),tempfile.TemporaryDirectory() as directory:
                self.data=Path(directory)/'data';self.run_store('save',1)
                self.run_store('save',2,{'SETTINGS_CRASH':stage},expected=77)
                loaded=self.run_store()
                self.assertEqual(loaded['tile'],2 if stage in ['6','7'] else 1)
                self.assertEqual(loaded['generation'],2 if stage in ['6','7'] else 1)
    def test_write_fsync_and_rename_failures_preserve_committed_record(self):
        self.run_store('save',1);original=(self.data/'settings.bin').read_bytes()
        for fault in ['write','fsync','rename']:
            with self.subTest(fault=fault):
                self.run_store('save',2,{'SETTINGS_FAIL':fault},expected=1)
                self.assertEqual((self.data/'settings.bin').read_bytes(),original)
                self.assertEqual(self.run_store()['tile'],1)
        self.assertEqual(self.run_store('save',2,{'SETTINGS_FAIL':'short'})['tile'],2)
    def test_corrupt_main_recovers_backup_and_can_save(self):
        self.run_store('save',1);self.run_store('save',3)
        (self.data/'settings.bin').write_bytes(b'broken')
        recovered=self.run_store();self.assertEqual((recovered['state'],recovered['tile']),(2,1))
        self.assertEqual(self.run_store('save',4)['tile'],4)
        self.assertEqual(self.run_store()['tile'],4)
    def test_invalid_or_future_data_never_silently_overwritten(self):
        self.run_store('save',1)
        original=(self.data/'settings.bin').read_bytes()
        for data in [b'',b'x'*4096,original[:-1],original[:20]+b'\x04'+original[21:],original[:8]+b'\x02\0\0\0'+original[12:]]:
            with self.subTest(size=len(data)):
                (self.data/'settings.bin').write_bytes(data)
                self.run_store('load',expected=1);self.run_store('save',2,expected=1)
                self.assertEqual((self.data/'settings.bin').read_bytes(),data)
    def test_links_and_foreign_permissions_are_refused(self):
        self.run_store('save',1)
        outside=Path(self.temp.name)/'outside';outside.write_bytes(b'outside')
        for name in ['settings.bin','settings.tmp','settings.lock']:
            with self.subTest(name=name):
                file=self.data/name;old=file.read_bytes() if file.exists() else None
                file.unlink(missing_ok=True);file.symlink_to(outside)
                self.run_store('save',2,expected=1);self.assertEqual(outside.read_bytes(),b'outside')
                file.unlink()
                if old is not None:file.write_bytes(old);file.chmod(0o600)
        (self.data/'settings.bin').chmod(0o644)
        self.run_store('save',2,expected=1)
    def test_directory_symlink_is_refused(self):
        outside=Path(self.temp.name)/'outside';outside.mkdir(mode=0o700)
        self.data.symlink_to(outside,target_is_directory=True)
        self.run_store(expected=1);self.assertEqual(list(outside.iterdir()),[])
    def test_multiple_hard_links_are_refused(self):
        self.run_store('save',1)
        outside=Path(self.temp.name)/'linked-settings'
        os.link(self.data/'settings.bin',outside)
        original=outside.read_bytes()
        self.run_store('save',2,expected=1)
        self.assertEqual(outside.read_bytes(),original)
    def test_second_writer_is_refused_and_dead_process_releases_lock(self):
        self.run_store('save',1)
        process=subprocess.Popen([self.program,self.data,'hold'],stdout=subprocess.PIPE,text=True)
        try:
            self.assertEqual(process.stdout.readline().strip(),'locked')
            self.run_store('save',2,expected=1)
        finally:process.kill();process.wait(timeout=5);process.stdout.close()
        self.assertEqual(self.run_store('save',2)['tile'],2)
    def test_full_filesystem_refuses_save_without_touching_data(self):
        self.run_store('save',1);original=(self.data/'settings.bin').read_bytes()
        self.run_store('save',2,{'SETTINGS_FAIL':'space'},expected=1)
        self.assertEqual((self.data/'settings.bin').read_bytes(),original)
        loaded=self.run_store(env={'SETTINGS_FAIL':'space'})
        self.assertEqual((loaded['tile'],loaded['free_mib']),(1,0))
