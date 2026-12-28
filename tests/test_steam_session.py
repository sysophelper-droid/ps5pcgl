"""Native QR/CM state machine, credentials stay in memory at every boundary."""
import base64
import ctypes as C
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import unittest
from tests.test_steam_catalog import v,b,Stats
ROOT=Path(__file__).resolve().parent.parent
ACCOUNT=76561198000000001
class Status(C.Structure):_fields_=[('state',C.c_int),('result',C.c_int),('poll_ms',C.c_uint),('expires',C.c_uint64),('owner',C.c_char*21),('challenge',C.c_char*256),('persona',C.c_char*129)]
def token(owner=ACCOUNT,aud=None,exp=None,extra=''):
 claims=json.dumps({'sub':str(owner),'aud':['client'] if aud is None else aud,'exp':time.time()+3600 if exp is None else exp},separators=(',',':')).encode()+extra.encode()
 return 'e30.'+base64.urlsafe_b64encode(claims).decode().rstrip('=')+'.c2ln'
def fixed(f,n):return bytes([f*8+1])+struct.pack('<Q',n)
class NativeSessionTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory();out=Path(cls.tmp.name)/'session.dylib'
  subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-dynamiclib','-DSTEAM_PRESENCE_BIND_TEST','-I',str(ROOT/'src'),'-I',str(ROOT/'.toolchain/mbedtls-3.6.7/include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',*[str(ROOT/p) for p in ['tests/steam_session_fake.c','src/steam_native.c','src/steam_presence.c','src/steam_session_store.c','src/session_store.c','src/private_store.c','src/settings_platform.c','src/steam_artwork.c','src/steam_vdf.c','src/steam_wire.c','src/memory_budget.c','src/qr_code.c','src/contract_json.c']],str(ROOT/'.toolchain/tls/host/libmbedtls.a'),'-o',str(out)],check=True)
  cls.lib=C.CDLL(str(out));l=cls.lib;l.fake_create.restype=C.c_void_p;l.fake_enqueue.argtypes=[C.c_uint,C.c_uint,C.c_void_p,C.c_size_t,C.c_char_p,C.c_void_p,C.c_size_t,C.c_int,C.c_int,C.c_uint64];l.fake_clock.argtypes=[C.c_uint64];l.fake_license_count.argtypes=[C.c_void_p];l.fake_license_count.restype=C.c_size_t;l.fake_secret_present.argtypes=[C.c_void_p];l.steam_native_status.argtypes=[C.c_void_p,C.POINTER(Status)];l.steam_native_token_identity.argtypes=[C.c_char_p,C.POINTER(C.c_uint64)]
  for name in ['begin','poll','cancel','logout','destroy','reconnect','renew','interrupt','restore','finish_logout','storage_state']:getattr(l,'steam_native_'+name).argtypes=[C.c_void_p]
  l.fake_foreign_count.argtypes=[C.c_void_p];l.fake_list.argtypes=[C.c_void_p,C.c_char_p,C.c_size_t]
  l.steam_native_set_store.argtypes=[C.c_void_p,C.c_char_p];l.steam_session_store_load.argtypes=[C.c_char_p,C.c_void_p]
 @classmethod
 def tearDownClass(cls):cls.lib.fake_reset();cls.tmp.cleanup()
 def setUp(self):self.lib.fake_reset();self.s=self.lib.fake_create();self.assertTrue(self.s)
 def tearDown(self):
  self.lib.steam_native_destroy(self.s);self.lib.fake_reset();stats=Stats();self.lib.memory_stats(C.byref(stats));self.assertEqual(stats.current,0)
 def status(self):out=Status();self.lib.steam_native_status(self.s,C.byref(out));return out
 def step(self,op,kind,body=b'',reply=b'',result=1,rc=0,id=0,method=None):self.lib.fake_enqueue(op,kind,body,len(body),method.encode() if method else None,reply,len(reply),result,rc,id)
 def begin(self,uri='https://s.team/q/1/1234567890123456789'):
  self.step(0,9804,b(3,b(1,'PS5 PC Game Launcher')+v(2,1)+v(3,20)+v(4,1)),v(1,123)+b(2,uri)+b(3,b'private-request')+bytes([37])+struct.pack('<f',1),method='Authentication.BeginAuthSessionViaQR#1');return self.lib.steam_native_begin(self.s)
 def poll_reply(self,reply=b'',result=1,rc=0):self.step(0,9804,v(1,123)+b(2,b'private-request'),reply,result=result,rc=rc,method='Authentication.PollAuthSessionStatus#1')
 def logon(self,credential=None,result=1,id=ACCOUNT,send_rc=0):
  credential=credential or token();self.step(1,5514,v(1,65580)+b(6,'english')+v(7,20)+v(8,1)+b(11,v(1,0x11111111))+b(96,'PS5 PC Game Launcher')+v(102,1)+b(108,credential),rc=send_rc)
  if not send_rc:self.step(2,751,reply=v(1,result)+v(3,30),id=id)
 def authenticated(self):
  t=token();self.assertEqual(self.begin(),0);self.poll_reply(b(3,t));self.logon(t);self.lib.fake_clock(2000);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3);return t
 def configure_store(self):
  temporary=tempfile.TemporaryDirectory();self.addCleanup(temporary.cleanup);directory=Path(temporary.name);directory.chmod(0o700);self.assertEqual(self.lib.steam_native_set_store(self.s,os.fsencode(directory)),0);return directory
 def stored(self,directory):
  out=C.create_string_buffer(8193);rc=self.lib.steam_session_store_load(os.fsencode(directory),out);return rc,out.value
 def test_begin_honors_poll_interval_and_cancel_wipes_private_request(self):
  self.assertEqual(self.begin(),0);self.assertEqual((self.status().state,self.status().poll_ms),(1,1000));self.assertGreater(self.status().expires,time.time());self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.lib.fake_remaining(),0);self.assertEqual(self.lib.fake_secret_present(self.s),1);self.lib.steam_native_cancel(self.s);self.assertEqual(self.status().state,5);self.assertEqual(self.lib.fake_secret_present(self.s),0);self.assertFalse(self.status().challenge)
 def test_rejects_non_steam_qr_before_publishing(self):
  self.assertEqual(self.begin('https://evil.invalid/q/1/1'),-6);self.assertEqual(self.status().state,9)
 def test_denial_and_expiry_are_distinct_and_remove_challenge(self):
  self.assertEqual(self.begin(),0);self.poll_reply(result=9);self.lib.fake_clock(2000);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,4);self.assertFalse(self.status().challenge);self.assertEqual(self.lib.fake_secret_present(self.s),0)
  self.assertEqual(self.begin(),0);self.lib.fake_clock(122001);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,6);self.assertEqual(self.lib.fake_secret_present(self.s),0)
 def test_authenticated_logon_checks_expected_identity_and_logout_clears_RAM(self):
  self.authenticated();self.assertEqual(self.status().owner.decode(),str(ACCOUNT));self.assertFalse(self.status().challenge);self.step(1,706);self.assertEqual(self.lib.steam_native_logout(self.s),0);self.assertEqual(self.status().state,0);self.assertEqual(self.lib.fake_secret_present(self.s),0);self.assertFalse(self.status().owner);self.assertEqual(self.lib.fake_remaining(),0)
 def test_wrong_cm_identity_invalidates_token(self):
  t=token();self.assertEqual(self.begin(),0);self.poll_reply(b(3,t));self.logon(t,id=ACCOUNT+1);self.lib.fake_clock(2000);self.assertLess(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,8);self.assertEqual(self.lib.fake_secret_present(self.s),0)
 def test_own_and_family_licenses_are_separate_expired_skipped_and_deduplicated(self):
  self.authenticated();own=ACCOUNT&0xffffffff
  license=lambda id,owner=own,flags=0:v(1,id)+v(12,owner)+v(7,flags)+v(17,9)
  self.step(2,780,reply=v(1,1)+b(2,license(0))+b(2,license(10))+b(2,license(10))+b(2,license(20,own+1))+b(2,license(30,flags=8)));self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.lib.fake_license_count(self.s),2)
  self.assertEqual(self.lib.fake_foreign_count(self.s),1)
 def test_tokens_are_per_owner_and_replacement_is_atomic(self):
  self.authenticated();own=ACCOUNT&0xffffffff;l=self.lib
  def lic(owner,key,flags=0):return b(2,v(1,10)+v(12,owner)+v(7,flags)+v(17,key))
  def push(body):
   body=v(1,1)+body;return l.fake_list(self.s,body,len(body))
  for rows in [(lic(own,1),lic(own+1,2),lic(own+2,3)),(lic(own+1,2),lic(own+2,3),lic(own,1))]:
   self.assertEqual(push(b''.join(rows)+rows[0]+lic(own+3,4,8)+lic(0,5)),0)
   self.assertEqual((l.fake_license_count(self.s),l.fake_foreign_count(self.s)),(1,2))
  for bad in [lic(own,1)+lic(own,2),lic(own+1,1)[:-1],b(2,v(1,1)+v(7,1<<32)+v(12,own)),b(2,v(12,own)+v(12,own+1))]:
   self.assertEqual(push(bad),-6);self.assertEqual((l.fake_license_count(self.s),l.fake_foreign_count(self.s)),(1,2))
  for bad in [lic(own+1,2)+lic(own+1,3)+lic(own+1,2),lic(own+(1<<32),8),b(2,v(12,own+1)),
              b(2,v(1,1<<32)+v(12,own+1)),b(2,v(1,1)+v(7,1<<32)+v(12,own+1)),
              b(2,v(1,1)+v(12,own+1)+v(17,1)+v(17,2)),b(2,v(1,1)+v(12,own+1)+bytes([56,128]))]:
   self.assertEqual(push(bad+lic(own+2,9)+lic(own,1)),0)
   self.assertEqual((l.fake_license_count(self.s),l.fake_foreign_count(self.s)),(1,1))
  self.assertEqual(push(lic(own,1)),0);self.assertEqual(l.fake_foreign_count(self.s),0)
  self.assertEqual(push(lic(own+1,2)),0);l.steam_native_interrupt(self.s)
  self.assertEqual((l.fake_license_count(self.s),l.fake_foreign_count(self.s)),(0,0))
 def test_family_capacity_cannot_displace_last_personal_license(self):
  self.authenticated();own=ACCOUNT&0xffffffff;l=self.lib
  for n,members in [(20001,5),(100001,5),(6,6)]:
   rows=v(1,1)+b''.join(b(2,v(1,i+1)+v(12,own+1+i%members)) for i in range(n))+b(2,v(1,9)+v(12,own))
   self.assertEqual(l.fake_list(self.s,rows,len(rows)),0);self.assertEqual(l.fake_license_count(self.s),1)
   self.assertEqual(l.fake_foreign_count(self.s),n if n==20001 else 0)
  l.steam_native_cancel(self.s);self.assertEqual(l.fake_foreign_count(self.s),0)
 def test_family_presence_handoff_bound_to_player_resends_and_clears(self):
  l=self.lib;l.steam_native_games_played.argtypes=[C.c_void_p,C.c_uint32];l.steam_native_log_off.argtypes=[C.c_void_p]
  l.steam_presence_request_take.argtypes=[C.c_char_p,C.c_uint64,C.c_void_p];l.steam_presence_take_blocked.argtypes=[C.c_char_p]
  d=self.configure_store();t=self.authenticated();own=ACCOUNT&0xffffffff
  for player in [own+4,own]:
   l.steam_native_destroy(self.s);p=d/'presence.req'
   p.write_bytes(struct.pack('<8sIIQQII',b'PSPRES2',220,0,1800000000,1800000000,player,own+3))
   self.assertEqual(l.steam_presence_request_take(os.fsencode(d),1800000000,C.create_string_buffer(48)),0);self.assertFalse(p.exists())
   self.s=l.fake_create();l.steam_native_set_store(self.s,os.fsencode(d));self.logon(t);self.assertEqual(l.steam_native_restore(self.s),0)
   if player!=own:
    self.assertLess(l.steam_native_games_played(self.s,220),0);continue
   game=b(1,fixed(2,220)+v(12,own+3))
   self.step(1,5410,game);self.assertEqual(l.steam_native_games_played(self.s,220),0)
   l.steam_native_interrupt(self.s);l.fake_clock(15000);self.logon(t);self.step(1,5410,game);self.assertEqual(l.steam_native_poll(self.s),0)
   self.step(2,9600,reply=v(2,1));self.assertEqual(l.steam_native_poll(self.s),0)
   self.step(1,5410);self.assertEqual(l.steam_native_games_played(self.s,0),0);self.step(1,706);l.steam_native_log_off(self.s)
   self.assertEqual(l.steam_presence_take_blocked(os.fsencode(d)),1);self.assertEqual(l.steam_presence_take_blocked(os.fsencode(d)),0)
   l.steam_native_destroy(self.s);self.s=l.fake_create();l.steam_native_set_store(self.s,os.fsencode(d))
   self.logon(t);self.assertEqual(l.steam_native_restore(self.s),0)
   self.step(1,5410,b(1,fixed(2,220)));self.assertEqual(l.steam_native_games_played(self.s,220),0)
   p.write_bytes(b'pending');self.step(1,706);l.steam_native_logout(self.s);self.assertFalse(p.exists())
  self.assertEqual(l.fake_remaining(),0)
 def test_network_disconnect_reconnects_without_new_qr_and_reuses_only_RAM_token(self):
  t=self.authenticated();self.step(2,0,rc=-1);self.assertEqual(self.lib.steam_native_poll(self.s),-1);self.assertEqual(self.status().state,7);self.assertFalse(self.status().challenge);self.lib.fake_clock(7000);self.logon(t);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3);self.assertEqual(self.lib.fake_remaining(),0)
 def test_invalid_token_from_server_clears_credential_and_identity(self):
  self.authenticated();self.step(2,757,reply=v(1,5));self.assertEqual(self.lib.steam_native_poll(self.s),-6);self.assertEqual(self.status().state,8);self.assertFalse(self.status().owner);self.assertEqual(self.lib.fake_secret_present(self.s),0)
 def test_expired_session_response_is_terminal_and_wipes_RAM_instead_of_retrying(self):
  self.authenticated();self.step(2,757,reply=v(1,27));self.assertEqual(self.lib.steam_native_poll(self.s),-6);self.assertEqual(self.status().state,8);self.assertEqual(self.lib.fake_secret_present(self.s),0);self.assertFalse(self.status().owner)
 def test_games_played_reports_session_resends_after_reconnect_and_never_offline(self):
  """Plan 2026-10-27 item 8 (docs/PLAYTIME.md): CMsgClientGamesPlayed over EMsg 5410, game_id fixed64 = AppID."""
  l=self.lib;l.steam_native_games_played.argtypes=[C.c_void_p,C.c_uint32];l.steam_native_playing_blocked.argtypes=[C.c_void_p]
  self.assertLess(l.steam_native_games_played(self.s,220),0)                    # signed out: nothing sent
  t=self.authenticated();game=b(1,fixed(2,220))
  self.step(1,5410,game);self.assertEqual(l.steam_native_games_played(self.s,220),0);self.assertEqual(l.fake_remaining(),0)
  self.assertLess(l.steam_native_games_played(self.s,1<<28),0)                  # not a Steam AppID: refused before the wire
  self.step(2,9600,reply=v(2,1)+v(3,220));self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(l.steam_native_playing_blocked(self.s),1)
  # A reconnect plays the same game again on the new CM session.
  l.steam_native_interrupt(self.s);self.assertLess(l.steam_native_games_played(self.s,220),0)   # reconnecting (offline): no report
  self.authenticated_again(t,game)
  self.step(1,5410);self.assertEqual(l.steam_native_games_played(self.s,0),0);self.assertEqual(l.steam_native_playing_blocked(self.s),0)   # empty list: stopped
  l.steam_native_interrupt(self.s);l.fake_clock(30000);self.logon(t);self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3)
  self.assertEqual(l.fake_remaining(),0)                                         # nothing played: no 5410 after this logon
 def test_presence_payload_restores_reports_and_logs_off_keeping_the_saved_session(self):
  """Presence payload (docs/PLAYTIME.md section 2): saved session -> logon -> 5410 -> reconnect re-reports -> 5410 empty + 706; the store stays."""
  l=self.lib;l.steam_native_games_played.argtypes=[C.c_void_p,C.c_uint32];l.steam_native_playing_app.argtypes=[C.c_void_p];l.steam_native_playing_app.restype=C.c_uint32;l.steam_native_log_off.argtypes=[C.c_void_p]
  directory=self.configure_store();t=self.authenticated();self.lib.steam_native_destroy(self.s);self.s=self.lib.fake_create();l.steam_native_set_store(self.s,os.fsencode(directory))
  self.assertEqual(l.steam_native_playing_app(self.s),0)
  self.logon(t);self.assertEqual(l.steam_native_restore(self.s),0);self.assertEqual(self.status().state,3)
  game=b(1,fixed(2,220));self.step(1,5410,game);self.assertEqual(l.steam_native_games_played(self.s,220),0);self.assertEqual(l.steam_native_playing_app(self.s),220)
  l.steam_native_interrupt(self.s);self.assertEqual(l.steam_native_playing_app(self.s),0)              # reconnecting: not reported
  l.fake_clock(9000);self.logon(t);self.step(1,5410,game);self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(l.steam_native_playing_app(self.s),220)
  self.step(1,5410);self.assertEqual(l.steam_native_games_played(self.s,0),0);self.step(1,706);l.steam_native_log_off(self.s)
  self.assertEqual(self.status().state,0);self.assertEqual(l.fake_secret_present(self.s),0);self.assertEqual(l.fake_remaining(),0)
  self.assertEqual(self.stored(directory),(0,t.encode()))                                             # not a sign-out
  l.steam_native_log_off(self.s);self.assertEqual(l.fake_remaining(),0)                                  # offline: nothing sent
 def authenticated_again(self,t,game):
  self.lib.fake_clock(9000);self.logon(t)
  # The offline call above forgot the game (no queue): a reconnect after it sends nothing; play again explicitly.
  self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3);self.assertEqual(self.lib.fake_remaining(),0)
  self.step(1,5410,game);self.assertEqual(self.lib.steam_native_games_played(self.s,220),0)
  self.lib.steam_native_interrupt(self.s);self.lib.fake_clock(16000);self.logon(t);self.step(1,5410,game)
  self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3);self.assertEqual(self.lib.fake_remaining(),0)
 def test_account_info_persona_is_kept_in_RAM_validated_and_wiped_on_cancel_and_logout(self):
  """B1: ClientAccountInfo (EMsg 768) persona_name (field 1) -> status.persona; never breaks the CM session."""
  l=self.lib;t=self.authenticated();self.assertEqual(self.status().persona,b'')
  name='Gracz Łódź'.encode()
  self.step(2,768,reply=b(1,name)+b(2,'PL'));self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(self.status().persona,name)
  self.step(2,768,reply=b(1,'Drugi'));self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(self.status().persona,b'Drugi')   # sent twice: the last wins
  for bad in [b'x'*129,b'a\x01b',b'\xc3(',b'\xed\xa0\x80',b'\xc2\x85',b'']:   # too long, C0, bad UTF-8, surrogate, C1, empty
   self.step(2,768,reply=b(1,'Dobra'));self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(self.status().persona,b'Dobra')
   self.step(2,768,reply=b(1,bad));self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3);self.assertEqual(self.status().persona,b'')
  self.step(2,768,reply=b(1,'x'*128));self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(self.status().persona,b'x'*128)   # 128 bytes: kept
  self.step(2,768,reply=v(2,1));self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(self.status().persona,b'');self.assertEqual(self.status().state,3)   # no field 1
  self.step(2,768,reply=b'\x0a\x05ab');self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3)   # truncated message: ignored, session kept
  self.step(2,768,reply=b(1,name));self.assertEqual(l.steam_native_poll(self.s),0)
  l.steam_native_interrupt(self.s);self.assertEqual(self.status().state,7);self.assertEqual(self.status().persona,name)   # offline: kept
  l.fake_clock(7000);self.logon(t);self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3);self.assertEqual(self.status().persona,name)
  self.step(1,706);self.assertEqual(l.steam_native_logout(self.s),0);self.assertEqual(self.status().persona,b'')
  self.assertEqual(l.fake_remaining(),0)
 def test_account_info_persona_is_wiped_on_cancel_and_on_a_refused_token(self):
  l=self.lib;self.authenticated();self.step(2,768,reply=b(1,'Gracz'));self.assertEqual(l.steam_native_poll(self.s),0);self.assertEqual(self.status().persona,b'Gracz')
  l.steam_native_cancel(self.s);self.assertEqual(self.status().persona,b'')
  self.lib.fake_reset();self.authenticated();self.step(2,768,reply=b(1,'Gracz'));self.step(2,757,reply=v(1,5))
  self.assertEqual(l.steam_native_poll(self.s),-6);self.assertEqual(self.status().state,8);self.assertEqual(self.status().persona,b'');self.assertEqual(l.fake_remaining(),0)
 def test_transport_interruption_never_reuses_partial_connection(self):
  t=self.authenticated();self.lib.steam_native_interrupt(self.s);self.assertEqual(self.status().state,7);self.lib.fake_clock(7000);self.logon(t);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3)
 def test_approved_QR_with_failed_CM_logon_reconnects_instead_of_hanging_in_state_2(self):
  t=token();self.assertEqual(self.begin(),0);self.poll_reply(b(3,t));self.logon(t,send_rc=-1);self.lib.fake_clock(2000)
  self.assertEqual(self.lib.steam_native_poll(self.s),-1);self.assertEqual(self.status().state,7);self.assertEqual(self.lib.fake_secret_present(self.s),1)
  self.lib.fake_clock(7000);self.logon(t);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3);self.assertEqual(self.status().owner.decode(),str(ACCOUNT));self.assertEqual(self.lib.fake_remaining(),0)
 def test_renewal_reply_holding_replacement_token_is_wiped_on_every_outcome(self):
  t=self.authenticated();replacement=token(exp=time.time()+7200)
  self.step(0,151,b(1,t)+fixed(2,ACCOUNT)+v(3,1),b(2,replacement),method='Authentication.GenerateAccessTokenForApp#1');self.assertEqual(self.lib.steam_native_renew(self.s),0);self.assertEqual(self.lib.fake_forgotten(),1)
  self.step(0,151,b(1,replacement)+fixed(2,ACCOUNT)+v(3,1),b(2,token(ACCOUNT+1)),method='Authentication.GenerateAccessTokenForApp#1');self.assertEqual(self.lib.steam_native_renew(self.s),-6);self.assertEqual(self.lib.fake_forgotten(),2)
 def test_unwritable_session_store_still_allows_QR_login_in_memory(self):
  directory=self.configure_store();directory.chmod(0o500);self.addCleanup(directory.chmod,0o700)
  t=token();self.assertEqual(self.begin(),0);self.assertEqual(self.status().state,1);self.assertEqual(self.lib.steam_native_storage_state(self.s),4)
  self.poll_reply(b(3,t));self.logon(t);self.lib.fake_clock(2000);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3)
 def test_reconnect_keeps_the_saved_session_and_slows_to_one_retry_a_minute(self):
  # 2026-10-26 (offline play): a valid token is never given up for lack of network; 5/10/20 s, then every 60 s.
  t=self.authenticated();self.lib.steam_native_interrupt(self.s)
  for now in [7000,12000,22000]:
   self.lib.fake_clock(now);self.logon(t,send_rc=-1);self.assertEqual(self.lib.steam_native_poll(self.s),-1);self.assertEqual(self.status().state,7)
  self.lib.fake_clock(42000);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,7)   # waits 60 s
  self.lib.fake_clock(82000);self.logon(t,send_rc=-1);self.assertEqual(self.lib.steam_native_poll(self.s),-1);self.assertEqual(self.status().state,7)
  self.lib.fake_clock(142000);self.logon(t);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3)
  self.assertEqual(self.lib.fake_remaining(),0)
 def test_refresh_rotation_preserves_account_and_rejects_different_owner(self):
  t=self.authenticated();replacement=token(exp=time.time()+7200)
  self.step(0,151,b(1,t)+fixed(2,ACCOUNT)+v(3,1),b(2,replacement),method='Authentication.GenerateAccessTokenForApp#1');self.assertEqual(self.lib.steam_native_renew(self.s),0)
  self.step(0,151,b(1,replacement)+fixed(2,ACCOUNT)+v(3,1),b(2,token(ACCOUNT+1)),method='Authentication.GenerateAccessTokenForApp#1');self.assertEqual(self.lib.steam_native_renew(self.s),-6);self.assertEqual(self.status().state,3)
  self.lib.steam_native_interrupt(self.s);self.lib.fake_clock(7000);self.logon(replacement);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3)
 def test_token_claim_validation_rejects_wrong_audience_expired_other_steam_type_and_trailing_data(self):
  for t in [token(aud=['web']),token(exp=1),token(owner=ACCOUNT+(1<<52)),token(extra='garbage'),'not-a-token']:
   id=C.c_uint64(123);self.assertEqual(self.lib.steam_native_token_identity(t.encode(),C.byref(id)),-1);self.assertEqual(id.value,123)
 def test_verified_CM_session_persists_and_restores_only_after_same_owner_logon(self):
  directory=self.configure_store();t=self.authenticated();self.assertEqual(self.lib.steam_native_storage_state(self.s),2);self.assertEqual(self.stored(directory),(0,t.encode()))
  for file in directory.iterdir():self.assertNotIn(t.encode(),file.read_bytes())
  self.lib.steam_native_destroy(self.s);self.s=self.lib.fake_create();self.assertEqual(self.lib.steam_native_set_store(self.s,os.fsencode(directory)),0)
  self.assertEqual(self.status().state,0);self.logon(t);self.assertEqual(self.lib.steam_native_restore(self.s),0);self.assertEqual(self.status().state,3);self.assertFalse(self.status().challenge);self.assertEqual(self.status().owner.decode(),str(ACCOUNT));self.assertEqual(self.lib.fake_remaining(),0)
  self.step(1,706);self.assertEqual(self.lib.steam_native_logout(self.s),0);self.assertEqual(self.stored(directory),(2,b''));self.assertEqual(self.lib.steam_native_finish_logout(self.s),0);self.assertEqual(self.stored(directory),(1,b''))
 def test_network_error_during_saved_restore_retains_record_and_recovers_without_QR(self):
  directory=self.configure_store();t=self.authenticated();before=(directory/'steam-session.bin').read_bytes();self.lib.steam_native_destroy(self.s);self.s=self.lib.fake_create();self.lib.steam_native_set_store(self.s,os.fsencode(directory))
  self.logon(t,send_rc=-1);self.assertEqual(self.lib.steam_native_restore(self.s),-1);self.assertEqual(self.status().state,7);self.assertEqual(self.status().owner.decode(),str(ACCOUNT));self.assertEqual((directory/'steam-session.bin').read_bytes(),before)
  self.lib.fake_clock(7000);self.logon(t);self.assertEqual(self.lib.steam_native_poll(self.s),0);self.assertEqual(self.status().state,3);self.assertEqual(self.stored(directory),(0,t.encode()))
 def test_saved_token_CM_identity_mismatch_deletes_credential_and_leaves_logout_barrier(self):
  directory=self.configure_store();t=self.authenticated();self.lib.steam_native_destroy(self.s);self.s=self.lib.fake_create();self.lib.steam_native_set_store(self.s,os.fsencode(directory))
  self.logon(t,id=ACCOUNT+1);self.assertEqual(self.lib.steam_native_restore(self.s),-6);self.assertEqual(self.status().state,8);self.assertFalse(self.lib.fake_secret_present(self.s));self.assertEqual(self.stored(directory),(2,b''));self.assertFalse((directory/'steam-session.bin').exists());self.assertFalse((directory/'steam-session.key').exists())
 def test_verified_rotation_updates_ciphertext_and_wrong_owner_preserves_saved_session(self):
  directory=self.configure_store();t=self.authenticated();replacement=token(exp=time.time()+7200)
  self.step(0,151,b(1,t)+fixed(2,ACCOUNT)+v(3,1),b(2,replacement),method='Authentication.GenerateAccessTokenForApp#1');self.assertEqual(self.lib.steam_native_renew(self.s),0);self.assertEqual(self.stored(directory),(0,replacement.encode()))
  self.step(0,151,b(1,replacement)+fixed(2,ACCOUNT)+v(3,1),b(2,token(ACCOUNT+1)),method='Authentication.GenerateAccessTokenForApp#1');self.assertEqual(self.lib.steam_native_renew(self.s),-6);self.assertEqual(self.stored(directory),(0,replacement.encode()))
if __name__=='__main__':unittest.main()
