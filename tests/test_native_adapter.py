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
class NativeAdapterTests(unittest.TestCase):
 def run_adapter(self, harness, covers=False, persistent=False):
  with tempfile.TemporaryDirectory() as d:
   work=Path(d);store=work/'store';store.mkdir(mode=0o700);source,archive=network_deps.build(host=True)
   config={'BACKEND_NATIVE':1,'SERVICE_HOST':'127.0.0.1','TLS_NAME':'127.0.0.1','DNS_PROBE':'localhost','SERVICE_CA':'unused','SERVICE_PORT':1,'UNTRUSTED_PORT':1,'SLOW_PORT':1,'CONNECT_TIMEOUT_MS':500,'REQUEST_TIMEOUT_MS':1000,'COVER_DELAY_MS':0}
   (work/'network_config.h').write_text('\n'.join('#define PS5PCGL_'+k+' '+json.dumps(v) for k,v in config.items())+'\n')
   files=['steam_artwork.c','steam_vdf.c','steam_wire.c','network_client.c','steam_transport.c','tls_platform.c','library_index.c','library_merge.c','memory_budget.c','metadata_cache.c','cover_cache.c','private_store.c','library_search.c','library_sort.c','i18n.c', 'i18n_plural.c','game_details.c','playtime_display.c','cover_image.c','performance.c','net_platform.c','contract.c','contract_json.c','pairing_store.c','settings_platform.c','app_paths.c','qr_code.c','cover_choice.c','sgdb_match.c','provider.c','provider_steam.c']
   if persistent:files+=['steam_native.c','steam_session_store.c','session_store.c']
   fake='native_persistence_transport_fake.c' if persistent else 'native_adapter_fake.c'
   program=work/'client'
   subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-DPS5PCGL_MAPPED_BUFFERS=1','-DNETWORK_CLIENT_TEST','-pthread','-I',str(work),'-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',str(ROOT/'tests'/fake),str(ROOT/'tests/sgdb_fake.c'),str(ROOT/'tests'/harness),*[str(ROOT/'src'/f) for f in files],str(archive),'-o',str(program)],check=True)
   r=subprocess.run([program,store]+([ROOT/'tests/fixtures/covers/green.jpg',ROOT/'tests/fixtures/covers/hero-1920x620.jpg'] if covers else []),capture_output=True,text=True,timeout=30,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'});self.assertEqual(r.returncode,0,r.stderr);self.assertEqual(json.loads(r.stdout),{'saved_restart':True,'offline_logout_replay':True,'CM_rejection_cleared':True,'managed_end':0} if persistent else {'RAM_slots':64,'disk_restart_offline':True,'transient_retry':True,'large_covers':True,'custom_covers':True,'logout_cleared':True} if covers else {'native_adapter':True,'RAM_restart':True,'cache':True,'logout':True});self.assertNotIn('runtime error',r.stderr)
   self.assertNotIn('pairing.key',[p.name for p in store.iterdir()])
   if covers:   # sign-outs keep the covers (checked in the harness); after "Wyczyść cache" only the cover choices and the
    # Steam thumbnails of the interrupted "Pobierz wszystkie okładki" that followed it are left
    import re
    self.assertEqual([p.name for p in store.iterdir() if p.suffix in ('.bin','.tmp') and p.name!='cover-choices.bin' and not re.fullmatch(r'cover-(index|\d{3})\.bin',p.name)],[])
    self.assertTrue((store/'cover-choices.bin').is_file())
 def test_UI_adapter_native_flow_cache_reject_cancel_restart_logout_and_relogin(self):
  self.run_adapter('native_adapter_harness.c')
 def test_native_cover_worker_64_RAM_disk_restart_offline_retry_and_logout(self):
  self.run_adapter('native_cover_cache_harness.c',covers=True)
 def test_production_native_session_worker_restore_offline_logout_and_server_rejection(self):
  self.run_adapter('native_persistence_harness.c',persistent=True)
if __name__=='__main__':unittest.main()
