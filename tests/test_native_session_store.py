"""Encrypted local session format and durable logout; synthetic tokens only."""
import ctypes as C
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps
TOKEN=b'synthetic-token-only-never-an-account-credential'

class NativeSessionStoreTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.build=tempfile.TemporaryDirectory();work=Path(cls.build.name);out=work/'session-store.dylib';source,archive=network_deps.build(host=True)
  fault=work/'rename.c';fault.write_text('''
#undef rename
#include <stdio.h>
#include <errno.h>
static int fail;
void store_test_fail_next_rename(void){fail=1;}
int store_test_rename(const char *a,const char *b){if(fail){fail=0;errno=EIO;return -1;}return rename(a,b);}
''')
  subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-dynamiclib','-Drename=store_test_rename','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',*[str(ROOT/'src'/f) for f in ('steam_session_store.c','session_store.c','private_store.c','settings_platform.c','net_platform.c')],str(fault),str(archive),'-o',str(out)],check=True)
  cls.lib=C.CDLL(str(out));cls.lib.steam_session_store_load.argtypes=[C.c_char_p,C.c_void_p];cls.lib.steam_session_store_save.argtypes=[C.c_char_p,C.c_char_p]
  for name in ('begin_logout','clear_credentials','finish_logout'):getattr(cls.lib,'steam_session_store_'+name).argtypes=[C.c_char_p]
 @classmethod
 def tearDownClass(cls):cls.build.cleanup()
 def setUp(self):self.tmp=tempfile.TemporaryDirectory();self.directory=Path(self.tmp.name);self.directory.chmod(0o700);self.path=os.fsencode(self.directory)
 def tearDown(self):self.tmp.cleanup()
 def save(self,token=TOKEN):return self.lib.steam_session_store_save(self.path,token)
 def load(self):
  output=C.create_string_buffer(b'x'*8192,8193);rc=self.lib.steam_session_store_load(self.path,output);return rc,output.value
 def test_persistent_ciphertext_and_Node_AES_GCM_interoperability(self):
  self.assertEqual(self.load(),(1,b''));self.assertEqual(self.save(),0);self.assertEqual(self.load(),(0,TOKEN))
  for file in self.directory.iterdir():
   self.assertNotIn(TOKEN,file.read_bytes());self.assertEqual(file.stat().st_mode&0o777,0o600)
  self.assertFalse(list(self.directory.glob('*.tmp')))
  script="const fs=require('fs'),crypto=require('crypto'),p=process.argv[1],key=fs.readFileSync(p+'/steam-session.key'),r=fs.readFileSync(p+'/steam-session.bin');const d=crypto.createDecipheriv('aes-256-gcm',key,r.subarray(16,28));d.setAAD(r.subarray(0,28));d.setAuthTag(r.subarray(28,44));const text=Buffer.concat([d.update(r.subarray(64)),d.final()]);process.stdout.write(JSON.stringify({valid:text.equals(Buffer.from(process.argv[2]))}));"
  r=subprocess.run(['node','-e',script,str(self.directory),TOKEN.decode()],capture_output=True,text=True,check=True);self.assertEqual(json.loads(r.stdout),{'valid':True})
 def test_rotation_uses_fresh_nonce_and_replaces_only_after_atomic_commit(self):
  self.assertEqual(self.save(),0);before=(self.directory/'steam-session.bin').read_bytes();key=(self.directory/'steam-session.key').read_bytes()
  newer=TOKEN+b'-new';self.assertEqual(self.save(newer),0);after=(self.directory/'steam-session.bin').read_bytes();self.assertNotEqual(before[16:28],after[16:28]);self.assertEqual((self.directory/'steam-session.key').read_bytes(),key);self.assertEqual(self.load(),(0,newer))
  self.lib.store_test_fail_next_rename();self.assertEqual(self.save(TOKEN+b'-failed'),-1);self.assertEqual(self.load(),(0,newer));self.assertFalse(list(self.directory.glob('*.tmp')))
 def test_corrupt_header_nonce_tag_or_ciphertext_never_restores_a_token(self):
  self.assertEqual(self.save(),0);file=self.directory/'steam-session.bin';original=file.read_bytes()
  for position in (0,8,12,16,28,44,64,len(original)-1):
   with self.subTest(position=position):
    data=bytearray(original);data[position]^=1;file.write_bytes(data);self.assertEqual(self.load(),(-1,b''))
  for size in (0,8,63,len(original)-1):file.write_bytes(original[:size]);self.assertEqual(self.load(),(-1,b''))
 def test_wrong_missing_or_corrupt_key_has_no_plaintext_fallback(self):
  self.assertEqual(self.save(),0);key=self.directory/'steam-session.key';key.write_bytes(b'wrong');self.assertEqual(self.load(),(-1,b''));self.assertEqual(self.save(),-1)
  key.write_bytes(b'0'*32);self.assertEqual(self.load(),(-1,b''));key.unlink();self.assertEqual(self.load(),(-1,b''))
 def test_logout_intent_survives_restart_and_blocks_save_until_all_cleanup_finishes(self):
  self.assertEqual(self.save(),0);self.assertEqual(self.lib.steam_session_store_begin_logout(self.path),0);self.assertEqual(self.load(),(2,b''));self.assertEqual(self.save(),-1)
  self.assertEqual(self.lib.steam_session_store_finish_logout(self.path),-1);self.assertEqual(self.load(),(2,b''))
  self.assertEqual(self.lib.steam_session_store_clear_credentials(self.path),0);self.assertEqual(self.load(),(2,b''));self.assertFalse((self.directory/'steam-session.bin').exists());self.assertFalse((self.directory/'steam-session.key').exists())
  self.assertEqual(self.lib.steam_session_store_finish_logout(self.path),0);self.assertEqual(self.load(),(1,b''));self.assertEqual(self.save(),0)
 def test_private_modes_symlinks_and_hardlinks_refuse_without_touching_target(self):
  self.assertEqual(self.save(),0);file=self.directory/'steam-session.bin';original=file.read_bytes();file.chmod(0o644);self.assertEqual(self.load(),(-1,b''));self.assertEqual(self.save(),-1);file.chmod(0o600);file.unlink()
  target=self.directory/'user-file';target.write_bytes(original);target.chmod(0o600)
  for kind in ('symlink','hardlink'):
   with self.subTest(kind=kind):
    if kind=='symlink':file.symlink_to(target)
    else:os.link(target,file)
    self.assertEqual(self.load(),(-1,b''));self.assertEqual(self.save(),-1);self.assertEqual(target.read_bytes(),original);file.unlink()
  self.directory.chmod(0o755);self.assertEqual(self.load(),(-1,b''));self.assertEqual(self.save(),-1)

if __name__=='__main__':unittest.main()
