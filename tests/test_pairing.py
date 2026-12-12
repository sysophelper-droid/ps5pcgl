import ctypes
import json
import os
from pathlib import Path
import selectors
import subprocess
import sys
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps

class PairingStoreTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory();cls.work=Path(cls.temp.name)
        cls.libfile=cls.work/'pairing.dylib'
        subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-dynamiclib','-I',str(ROOT/'src'),str(ROOT/'src/pairing_store.c'),str(ROOT/'src/settings_platform.c'),'-o',str(cls.libfile)],check=True)
        cls.lib=ctypes.CDLL(str(cls.libfile));cls.lib.pairing_load.argtypes=[ctypes.c_char_p,ctypes.c_char_p,ctypes.c_char_p]
        cls.lib.pairing_save.argtypes=cls.lib.pairing_load.argtypes;cls.lib.pairing_clear.argtypes=[ctypes.c_char_p]
        for name in ['pairing_logout_pending','pairing_logout_begin','pairing_logout_finish']:getattr(cls.lib,name).argtypes=[ctypes.c_char_p]
    @classmethod
    def tearDownClass(cls):cls.temp.cleanup()
    def test_private_credentials_persist_bind_and_clear(self):
        with tempfile.TemporaryDirectory() as d:
            binding=b'a'*64;token=b'b'*64;out=ctypes.create_string_buffer(65);directory=d.encode()
            self.assertEqual(self.lib.pairing_load(directory,binding,out),1)
            self.assertEqual(self.lib.pairing_save(directory,binding,token),0)
            self.assertEqual((Path(d)/'pairing.bin').stat().st_mode&0o777,0o600)
            self.assertEqual(self.lib.pairing_load(directory,binding,out),0);self.assertEqual(out.value,token)
            self.assertEqual(self.lib.pairing_load(directory,b'c'*64,out),-1)
            self.assertEqual(self.lib.pairing_save(directory,binding,b'd'*64),-1)
            self.assertEqual(self.lib.pairing_clear(directory),0);self.assertEqual(self.lib.pairing_load(directory,binding,out),1)
    def test_unsafe_or_corrupt_credentials_fail_without_replacement(self):
        for kind in ['mode','link','hardlink','truncated','extra','binding','directory']:
            with self.subTest(kind=kind),tempfile.TemporaryDirectory() as d:
                p=Path(d)/'pairing.bin';raw=b'PS5PAIR1'+b'a'*64+b'b'*64;p.write_bytes(raw);p.chmod(0o600)
                if kind=='mode':p.chmod(0o644)
                if kind=='link':p.rename(Path(d)/'target');p.symlink_to(Path(d)/'target')
                if kind=='hardlink':os.link(p,Path(d)/'link')
                if kind=='truncated':p.write_bytes(raw[:70])
                if kind=='extra':p.write_bytes(raw+b'X')
                if kind=='binding':p.write_bytes(b'PS5PAIR1'+b'c'*64+b'b'*64)
                if kind=='directory':Path(d).chmod(0o755)
                before=p.read_bytes();out=ctypes.create_string_buffer(b'unchanged',65)
                self.assertEqual(self.lib.pairing_load(d.encode(),b'a'*64,out),-1)
                self.assertEqual(out.value,b'unchanged')
                self.assertEqual(self.lib.pairing_save(d.encode(),b'a'*64,b'd'*64),-1)
                self.assertEqual(p.read_bytes(),before)
                Path(d).chmod(0o700)

    def test_logout_intent_survives_restart_then_erases_key_before_marker(self):
        with tempfile.TemporaryDirectory() as d:
            directory=d.encode();binding=b'a'*64;token=b'b'*64;out=ctypes.create_string_buffer(65)
            self.assertEqual(self.lib.pairing_save(directory,binding,token),0)
            self.assertEqual(self.lib.pairing_logout_pending(directory),0)
            self.assertEqual(self.lib.pairing_logout_begin(directory),0)
            self.assertEqual(self.lib.pairing_logout_pending(directory),1)
            self.assertEqual((Path(d)/'logout.pending').stat().st_mode&0o777,0o600)
            self.assertEqual(self.lib.pairing_load(directory,binding,out),0)
            self.assertEqual(self.lib.pairing_logout_begin(directory),0)
            self.assertEqual(self.lib.pairing_logout_finish(directory),0)
            self.assertEqual(self.lib.pairing_load(directory,binding,out),1)
            self.assertEqual(self.lib.pairing_logout_pending(directory),0)
            self.assertEqual(self.lib.pairing_logout_finish(directory),0)

    def test_logout_crash_after_key_deletion_finishes_without_restoring_credentials(self):
        with tempfile.TemporaryDirectory() as d:
            directory=d.encode();self.assertEqual(self.lib.pairing_logout_begin(directory),0)
            self.assertEqual(self.lib.pairing_logout_pending(directory),1)
            self.assertEqual(self.lib.pairing_logout_finish(directory),0)
            self.assertEqual(self.lib.pairing_logout_pending(directory),0)
            self.assertFalse((Path(d)/'pairing.bin').exists())

    def test_corrupt_intent_blocks_startup_and_explicit_logout_repairs_only_safe_marker(self):
        for kind in ['partial','symlink','mode']:
            with self.subTest(kind=kind),tempfile.TemporaryDirectory() as d:
                p=Path(d)/'logout.pending';p.write_bytes(b'bad');p.chmod(0o600)
                if kind=='symlink':p.rename(Path(d)/'target');p.symlink_to(Path(d)/'target')
                if kind=='mode':p.chmod(0o644)
                self.assertEqual(self.lib.pairing_logout_pending(d.encode()),-1)
                rc=self.lib.pairing_logout_begin(d.encode());self.assertEqual(rc,0 if kind=='partial' else -1)
                if kind=='partial':self.assertEqual(self.lib.pairing_logout_pending(d.encode()),1)

class NativePairingTransportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory();cls.work=Path(cls.temp.name)
        cls.devices=cls.work/'devices';cls.devices.mkdir(mode=0o700)
        cls.store=cls.work/'console';cls.store.mkdir(mode=0o700)
        subprocess.run([sys.executable,str(ROOT/'scripts/service.py'),'setup'],check=True,capture_output=True)
        cls.start_server()
        source,archive=network_deps.build(host=True)
        config={'SERVICE_HOST':'127.0.0.1','TLS_NAME':'127.0.0.1','DNS_PROBE':'localhost','SERVICE_CA':(ROOT/'config/server-ca.pem').read_text(),
            'SERVICE_PORT':cls.port,'UNTRUSTED_PORT':cls.port,'SLOW_PORT':cls.port,'CONNECT_TIMEOUT_MS':500,'REQUEST_TIMEOUT_MS':2000}
        (cls.work/'network_config.h').write_text('\n'.join('#define PS5PCGL_'+k+' '+(json.dumps(v) if isinstance(v,str) else str(v)) for k,v in config.items())+'\n')
        cls.program=cls.work/'client'
        subprocess.run(['/usr/bin/clang','-std=c11','-g','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-pthread',
            '-I',str(cls.work),'-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',str(ROOT/'tests/network_harness.c'),
            *[str(ROOT/'src'/n) for n in ['network_client.c','tls_platform.c','library_index.c','library_merge.c','memory_budget.c','metadata_cache.c','library_search.c','library_sort.c','i18n.c', 'i18n_plural.c','game_details.c','playtime_display.c','cover_image.c','performance.c','net_platform.c','navigation.c','contract.c','contract_json.c','pairing_store.c','settings_platform.c','app_paths.c','qr_code.c']],str(archive),'-o',str(cls.program)],check=True)
    @classmethod
    def start_server(cls,port=0):
        cls.server=subprocess.Popen(['node',str(ROOT/'tests/pairing_service_runner.ts'),str(cls.devices),str(port)],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
        cls.port=json.loads(cls.line())['port']
    @classmethod
    def line(cls):
        with selectors.DefaultSelector() as selector:
            selector.register(cls.server.stdout,selectors.EVENT_READ)
            if not selector.select(5):raise RuntimeError('Test service did not respond')
        return cls.server.stdout.readline()
    @classmethod
    def stop_server(cls):
        cls.server.terminate();cls.server.communicate(timeout=5)
    @classmethod
    def tearDownClass(cls):cls.stop_server();cls.temp.cleanup()
    def run_client(self,mode):
        p=subprocess.run([self.program,str(mode)],capture_output=True,text=True,timeout=10,env={**os.environ,'PS5PCGL_TEST_STORE':str(self.store),'ASAN_OPTIONS':'detect_leaks=0'})
        self.assertEqual(p.returncode,0,p.stderr);self.assertNotIn('runtime error',p.stderr)
        r=json.loads(p.stdout);self.assertFalse(r['busy']);self.assertGreater(r['ticks'],0);return r
    def test_native_client_pairing_restart_authorized_access_and_revocation(self):
        denied=self.run_client(7);self.assertEqual((denied['phase'],denied['pairing']),(5,3))
        start=self.run_client(4);self.assertEqual((start['phase'],start['pairing']),(5,1));self.assertRegex(start['pairing_code'],r'^[1-9][0-9]{5}$')
        self.assertEqual(self.run_client(5)['pairing'],3)
        self.server.stdin.write(json.dumps({'code':start['pairing_code']})+'\n');self.server.stdin.flush();self.assertTrue(json.loads(self.line())['ok'])
        allowed=self.run_client(5);self.assertEqual((allowed['phase'],allowed['pairing']),(5,2))
        port=self.port;self.stop_server();self.start_server(port)
        again=self.run_client(5);self.assertEqual((again['phase'],again['pairing']),(5,2))
        self.assertEqual(self.run_client(7)['pairing'],3)
        revoked=self.run_client(6);self.assertEqual((revoked['phase'],revoked['pairing']),(5,4));self.assertFalse((self.store/'pairing.bin').exists())
        missing=self.run_client(5);self.assertEqual((missing['phase'],missing['pairing']),(5,3))
        repeat_revoke=self.run_client(6);self.assertEqual((repeat_revoke['phase'],repeat_revoke['pairing']),(5,3))
        self.assertEqual(self.run_client(7)['pairing'],3)
