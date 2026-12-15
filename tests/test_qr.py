import ctypes
import fcntl
import struct
import zlib
import json
import os
from pathlib import Path
import selectors
import ssl
import subprocess
import sys
import tempfile
import unittest
import urllib.request
import urllib.error
from tests.qr_raster import decode_v25_l
ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps

class QRTests(unittest.TestCase):
    def test_issue_qr_decodes_at_1200_bytes_without_expanding_login_limits(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d)
            program = path / 'qr.dylib'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-dynamiclib',
                            ROOT / 'src/qr_code.c', '-o', program], check=True)
            lib = ctypes.CDLL(str(program))
            for fn in (lib.qr_generate_issue, lib.qr_generate_https):
                fn.argtypes = [ctypes.c_char_p, ctypes.c_void_p]
            data = ctypes.create_string_buffer(4 + 117 * 117 + 3)
            base = b'https://github.com/sysophelper-droid/ps5pcgl/issues/new?template=game_report.yml&profile='
            row = b'graphics%3DDXVK%0A'
            payload = (base + row * ((1200 - len(base)) // len(row))).ljust(1200, b'A')
            self.assertEqual(lib.qr_generate_https(payload, data), -1)
            login = b'https://example.invalid/'.ljust(200, b'a')
            self.assertEqual(lib.qr_generate_https(login, data), 0)
            self.assertEqual(lib.qr_generate_https(login + b'a', data), -1)
            self.assertEqual(lib.qr_generate_issue(payload, data), 0)
            size = ctypes.c_uint32.from_buffer(data).value
            self.assertEqual(size, 117)
            # The report renderer has this module size at 1080p and a 4-module quiet zone.
            scale = 6
            width = (size + 8) * scale
            white = b'\xff' * (3 * width)
            padding = b'\xff' * (3 * 4 * scale)
            rows = [padding + b''.join((b'\x00' if cell else b'\xff') * (3 * scale)
                                       for cell in data.raw[4 + y * size:4 + (y + 1) * size]) + padding for y in range(size)]
            ppm = path / 'report.ppm'
            ppm.write_bytes(f'P6\n{width} {width}\n255\n'.encode() + white * (4 * scale)
                            + b''.join(row * scale for row in rows) + white * (4 * scale))
            self.assertEqual(decode_v25_l(ppm.read_bytes(), 0, 0, scale), payload)
            for bad in (payload + b'x', base + b'has space', base + b'#fragment', b'https://evil.invalid/?template=game_report.yml'):
                self.assertEqual(lib.qr_generate_issue(bad, data), -1)
                self.assertEqual(ctypes.c_uint32.from_buffer(data).value, 0)

    def test_local_generator_accepts_only_steam_challenges_and_preserves_output_on_failure(self):
        with tempfile.TemporaryDirectory() as d:
            program=Path(d)/'qr.dylib'
            subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-dynamiclib',str(ROOT/'src/qr_code.c'),'-o',str(program)],check=True)
            lib=ctypes.CDLL(str(program));lib.steam_qr_generate.argtypes=[ctypes.c_char_p,ctypes.c_void_p]
            data=ctypes.create_string_buffer((4+57*57+3)//4*4);self.assertEqual(lib.steam_qr_generate(b'https://s.team/q/1/1234567890123456789',data),0)
            self.assertIn(ctypes.c_uint32.from_buffer(data).value,range(21,58,4));before=data.raw
            for bad in [b'https://evil.invalid/q/1/1',b'http://s.team/q/1/1',b'https://s.team@evil.invalid/q/1/1',b'https://s.team/q/1/0',b'https://s.team/q/1/1?x=1',b'https://s.team/q/1/'+b'1'*21]:
                self.assertEqual(lib.steam_qr_generate(bad,data),-1);self.assertEqual(data.raw,before)

    def test_lan_web_generator_accepts_only_the_network_access_address(self):
        """1.4.5 "Dostęp przez sieć" (docs/LAN_ACCESS.md): http://<IPv4>:<port>/ only; output kept on failure."""
        with tempfile.TemporaryDirectory() as d:
            program=Path(d)/'qr.dylib'
            subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-dynamiclib',str(ROOT/'src/qr_code.c'),'-o',str(program)],check=True)
            lib=ctypes.CDLL(str(program));lib.qr_generate_lan_web.argtypes=[ctypes.c_char_p,ctypes.c_void_p];lib.qr_lan_web_uri_valid.argtypes=[ctypes.c_char_p]
            data=ctypes.create_string_buffer((4+57*57+3)//4*4);self.assertEqual(lib.qr_generate_lan_web(b'http://198.51.100.20:9040/',data),0)
            self.assertIn(ctypes.c_uint32.from_buffer(data).value,range(21,58,4));before=data.raw
            for good in [b'http://203.0.113.1:1/',b'http://255.255.255.255:65535/']:self.assertEqual(lib.qr_lan_web_uri_valid(good),1,good)
            for bad in [b'http://198.51.100.20:9040',b'http://198.51.100.20:9040/x',b'https://198.51.100.20:9040/',b'http://198.51.100.256:9040/',
                        b'http://198.51.100:9040/',b'http://198.51.100.20:0/',b'http://198.51.100.20:65536/',b'http://host:9040/',b'http://198.51.100.20:9040/g/'+b'A'*26]:
                self.assertEqual(lib.qr_generate_lan_web(bad,data),-1,bad);self.assertEqual(data.raw,before)

    def test_c_https_login_qr_frame_decodes_in_vision_expired_frame_hides_it_and_tokens_stay_private(self):
        self.run_client(False)

    def test_c_lifecycle_replacement_busy_cancel_denial_expiry_rate_limit(self):
        self.run_client(True)

    def test_C_UI_QR_success_opens_protected_library_of_authenticated_account(self):self.run_client('shell')
    def test_C_UI_empty_account_is_empty_only_after_ownership_synchronization(self):self.run_client('shell-empty')
    def test_C_UI_failed_catalog_is_not_empty_and_explicit_retry_recovers(self):self.run_client('shell-error')

    def test_c_local_monotonic_expiry_and_bounded_offline_retries(self):
        self.run_client('faults')

    def test_c_cm_identity_session_after_client_restart_and_invalidation(self):
        self.run_client('session')

    def test_c_own_licenses_complete_all_pages_and_refetch(self):self.run_client('licenses')
    def test_c_own_licenses_rejects_mixed_snapshots(self):self.run_client('licenses-mixed')
    def test_c_own_licenses_empty_is_complete_only_after_cache(self):self.run_client('licenses-empty')

    def test_c_catalog_names_types_filters_and_refetch(self):self.run_client('catalog')
    def test_c_catalog_rejects_mixed_snapshots(self):self.run_client('catalog-mixed')
    def test_c_catalog_empty_filter(self):self.run_client('catalog-empty')

    def test_c_large_catalog_transport_paging_artwork_budget_and_memory_failure(self):self.run_client('large')

    def test_c_metadata_cache_restore_transaction_isolation_IO_failure_and_offline_logout(self):self.run_client('cache')

    def test_c_library_error_matrix_bounded_retries_cancellation_and_recovery(self):self.run_client('errors')

    def test_c_playtime_minutes_zero_missing_filters_and_refresh(self):self.run_client('playtime')
    def test_c_playtime_failure_preserves_metadata_without_false_zero(self):self.run_client('playtime-failed')
    def test_c_playtime_rejects_changed_counts_between_pages(self):self.run_client('playtime-mixed')

    def test_c_session_watch_reconnect_invalid_and_return_to_QR(self):self.run_client('reconnect')
    def test_c_session_watch_offline_stops_after_three_retries(self):self.run_client('watch-offline')
    def test_c_session_rate_limit_blocks_immediate_retry(self):self.run_client('watch-rate')

    def test_c_controller_keyboard_filters_complete_catalog_and_clears(self):self.run_client('search')

    def test_c_details_verified_source_cover_and_query_sort_page_row_return(self):self.run_client('details')

    def test_c_sort_full_catalog_preserves_identity_across_page_query_filter_and_refresh(self):self.run_client('sort')

    def test_c_cover_worker_cache_failures_and_stale_replies(self):self.run_client('covers')

    def test_c_full_logout_erases_private_cache_and_old_key(self):self.run_client('logout')
    def test_c_logout_offline_durable_intent_resumes_after_restart(self):self.run_client('logout-offline')
    def test_c_logout_remote_error_is_not_acknowledged_and_can_retry(self):self.run_client('logout-error')
    def test_c_logout_lost_response_retries_a_revoked_key_idempotently(self):self.run_client('logout-lost-response')

    def run_client(self,lifecycle):
        with tempfile.TemporaryDirectory() as d:
            work=Path(d);devices=work/'devices';devices.mkdir(mode=0o700);store=work/'console';store.mkdir(mode=0o700)
            subprocess.run([sys.executable,str(ROOT/'scripts/service.py'),'setup'],capture_output=True,check=True)
            node=subprocess.Popen(['node',str(ROOT/'tests/qr_service_runner.ts'),str(devices)]+(['--large-ownership','--covers'] if lifecycle=='large' else [])+(['--cache-faults'] if lifecycle=='cache' else [])+(['--library-errors'] if lifecycle=='errors' else [])+(['--covers'] if lifecycle in ['covers','details'] else [])+(['--manual-client'] if lifecycle=='session' else [])+(['--reconnect'] if lifecycle=='reconnect' else [])+(['--logout-fail-once'] if lifecycle=='logout-error' else [])+(['--logout-drop-response'] if lifecycle=='logout-lost-response' else [])+(['--session-rate'] if lifecycle=='watch-rate' else [])+(['--mixed-snapshot'] if lifecycle=='licenses-mixed' else [])+(['--empty-ownership'] if lifecycle in ['licenses-empty','catalog-empty','shell-empty'] else [])+(['--mixed-catalog'] if lifecycle=='catalog-mixed' else [])+(['--failed-playtime'] if lifecycle=='playtime-failed' else [])+(['--mixed-playtime'] if lifecycle in ['playtime-mixed','shell-error'] else []),stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
            client=None
            def line(p):
                with selectors.DefaultSelector() as s:
                    s.register(p.stdout,selectors.EVENT_READ)
                    if not s.select(90 if lifecycle=='large' else 10):raise RuntimeError('No test process response')
                raw=p.stdout.readline()
                if not raw:
                    p.wait(timeout=2)
                    raise RuntimeError(f'Test process ended: {p.returncode}; {p.stderr.read()}')
                return json.loads(raw)
            try:
                port=line(node)['port'];source,archive=network_deps.build(host=True)
                # The real protected route rejects a missing credential before starting Steam QR.
                ctx=ssl.create_default_context(cafile=str(ROOT/'config/server-ca.pem'))
                opener=urllib.request.build_opener(urllib.request.ProxyHandler({}),urllib.request.HTTPSHandler(context=ctx))
                with self.assertRaises(urllib.error.HTTPError) as denied:
                    opener.open(urllib.request.Request(f'https://127.0.0.1:{port}/v1/auth/qr?request_id='+ '0'*32+'&attempt_id='+'1'*32,data=b''),timeout=3)
                self.assertEqual(denied.exception.code,403);self.assertEqual(json.loads(denied.exception.read())['data']['code'],'PAIRING_REQUIRED');denied.exception.close()
                node.stdin.write('{"action":"events"}\n');node.stdin.flush();self.assertEqual(line(node),[])
                config={'SERVICE_HOST':'127.0.0.1','TLS_NAME':'127.0.0.1','DNS_PROBE':'localhost','SERVICE_CA':(ROOT/'config/server-ca.pem').read_text(),'SERVICE_PORT':port,'UNTRUSTED_PORT':port,'SLOW_PORT':port,'CONNECT_TIMEOUT_MS':500,'REQUEST_TIMEOUT_MS':2000}
                (work/'network_config.h').write_text('\n'.join('#define PS5PCGL_'+k+' '+(json.dumps(v) if isinstance(v,str) else str(v)) for k,v in config.items())+'\n')
                program=work/'client'
                extra=['-DPS5PCGL_QR_TIMEOUT_MS=1000','-DPS5PCGL_QR_RETRY_BASE_MS=10'] if lifecycle=='faults' else ['-DPS5PCGL_QR_RETRY_BASE_MS=10'] if lifecycle=='watch-offline' else []
                subprocess.run(['/usr/bin/clang',*extra,'-std=c11','-g','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-pthread','-I',str(work),'-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',str(ROOT/'tests/qr_network_harness.c'),*[str(ROOT/'src'/f) for f in ['network_client.c','tls_platform.c','library_index.c','library_merge.c','memory_budget.c','metadata_cache.c','library_search.c','library_sort.c','i18n.c', 'i18n_plural.c','game_details.c','playtime_display.c','cover_image.c','performance.c','net_platform.c','contract.c','contract_json.c','pairing_store.c','settings_platform.c','app_paths.c','qr_code.c','renderer.c','navigation.c','app_shell.c']],str(archive),'-o',str(program)],check=True)
                image=work/'qr.ppm';expired=work/'expired.ppm'
                client=subprocess.Popen([program,store,image,expired]+([lifecycle if isinstance(lifecycle,str) else 'lifecycle'] if lifecycle else []),stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
                if lifecycle=='faults':
                    self.assertEqual(line(client),{'phase':'waiting_offline'})
                    node.stdin.write('{"action":"offline"}\n');node.stdin.flush();self.assertTrue(line(node)['ok'])
                    client.stdin.write('\n');client.stdin.flush()
                    self.assertEqual(line(client),{'local_expiry':True,'bounded_retries':True})
                    stdout,stderr=client.communicate(timeout=5);self.assertEqual(client.returncode,0,stderr)
                    self.assertNotIn('runtime error',stderr);return
                state=line(client);self.assertEqual(state['waiting'],1);self.assertGreaterEqual(state['qr_size'],21)
                if not str(lifecycle).startswith(('licenses','catalog','playtime','covers','search','sort','details','errors','cache','large')):
                    decoded=json.loads(subprocess.run(['swift',ROOT/'tests/qr_decode.swift',image],capture_output=True,text=True,check=True,timeout=45).stdout)
                    self.assertEqual(decoded,['https://s.team/q/1/1234567890123456789'])
                    hidden=json.loads(subprocess.run(['swift',ROOT/'tests/qr_decode.swift',expired],capture_output=True,text=True,check=True,timeout=45).stdout);self.assertEqual(hidden,[])
                node.stdin.write('{"action":"authenticate"}\n');node.stdin.flush();self.assertTrue(line(node)['ok'])
                client.stdin.write('\n');client.stdin.flush()
                if str(lifecycle).startswith('shell'):
                    self.assertEqual(line(client),{'phase':'ownership_loading'})
                    node.stdin.write('{"action":"ownership"}\n');node.stdin.flush();self.assertTrue(line(node)['ok'])
                    client.stdin.write('\n');client.stdin.flush()
                    if lifecycle=='shell-error':
                        self.assertEqual(line(client),{'phase':'library_failed'})
                        node.stdin.write('{"action":"repair-playtime"}\n');node.stdin.flush();self.assertTrue(line(node)['ok'])
                        client.stdin.write('\n');client.stdin.flush()
                    expected={'loading_not_empty':True,'empty_after_complete':True,'no_phantom_rows':True} if lifecycle=='shell-empty' else {'loading_not_empty':True,'failure_not_empty':True,'explicit_retry_recovers':True} if lifecycle=='shell-error' else {'automatic_library':True,'matching_account':True,'private_catalog':True,'back_does_not_reopen':True}
                    self.assertEqual(line(client),expected)
                    stdout,stderr=client.communicate(timeout=5);self.assertEqual(client.returncode,0,stderr);self.assertNotIn('runtime error',stderr);return
                if lifecycle=='large':
                    self.assertEqual(line(client),{'phase':'ownership_loading'})
                    node.stdin.write('{"action":"ownership"}\n');node.stdin.flush();self.assertTrue(line(node)['ok']);client.stdin.write('\n');client.stdin.flush()
                    self.assertEqual(line(client),{'phase':'large_ready'});before=(store/'metadata.bin').read_bytes();client.stdin.write('\n');client.stdin.flush()
                    self.assertEqual(line(client),{'phase':'large_pressure_done'});self.assertEqual((store/'metadata.bin').read_bytes(),before);client.stdin.write('\n');client.stdin.flush()
                    result=line(client);print('TASK30_LARGE '+json.dumps(result,sort_keys=True),flush=True);self.assertTrue(result.pop('large_catalog'));self.assertTrue(result.pop('memory_failure_preserves'));self.assertTrue(result.pop('responsive_during_images'))
                    self.assertEqual(result['apps'],20000);self.assertEqual(result['cover_entries'],12);self.assertLessEqual(result['cover_bytes'],12*180*270*4);self.assertLessEqual(result['managed_peak'],512*1024*1024);self.assertEqual(result['managed_end'],0);self.assertGreater(result['moves'],20)
                    stdout,stderr=client.communicate(timeout=5);self.assertEqual(client.returncode,0,stderr);self.assertNotIn('runtime error',stderr);return
                if lifecycle=='cache':
                    def command(action,**fields):
                        node.stdin.write(json.dumps({'action':action,**fields})+'\n');node.stdin.flush();return line(node)
                    def resume():client.stdin.write('\n');client.stdin.flush()
                    file=store/'metadata.bin'
                    self.assertEqual(line(client),{'phase':'ownership_loading'});self.assertTrue(command('ownership')['ok']);resume()
                    self.assertEqual(line(client),{'phase':'cache_saved'});before=file.read_bytes();self.assertEqual(file.stat().st_mode&0o777,0o600);resume()
                    self.assertEqual(line(client),{'phase':'cache_restored'});self.assertEqual(file.read_bytes(),before);self.assertTrue(command('cache-fault',fault='mixed')['ok']);resume()
                    self.assertEqual(line(client),{'phase':'partial_failed'});self.assertEqual(file.read_bytes(),before);self.assertTrue(command('cache-fault',fault='wait')['ok']);resume()
                    self.assertEqual(line(client),{'phase':'cancelled'});self.assertEqual(file.read_bytes(),before);self.assertTrue(command('cache-fault',fault='none')['ok'])
                    with (store/'metadata.lock').open('rb') as lock:
                        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB);resume()
                        self.assertEqual(line(client),{'phase':'write_failed'});self.assertEqual(file.read_bytes(),before)
                    raw=bytearray(before);raw[56:77]=b'76561198000000002'+b'\0'*4;struct.pack_into('<I',raw,156,zlib.crc32(raw[:156]));file.write_bytes(raw);resume()
                    self.assertEqual(line(client),{'phase':'foreign_cache_rejected'});self.assertFalse(file.exists());resume()
                    self.assertEqual(line(client),{'phase':'logout_ready'});self.assertTrue(file.exists());self.assertTrue(command('offline')['ok']);resume()
                    self.assertEqual(line(client),{'phase':'logout_offline'});self.assertFalse(file.exists());self.assertFalse((store/'metadata.tmp').exists());self.assertTrue((store/'logout.pending').exists());self.assertTrue(command('online')['ok']);resume()
                    self.assertEqual(line(client),{'disk_restore':True,'last_good_preserved':True,'cancel_preserves':True,'owner_isolation':True,'IO_warning':True,'offline_logout_erases':True})
                    stdout,stderr=client.communicate(timeout=5);self.assertEqual(client.returncode,0,stderr);self.assertNotIn('runtime error',stderr);return
                if lifecycle=='errors':
                    def command(action,**fields):
                        node.stdin.write(json.dumps({'action':action,**fields})+'\n');node.stdin.flush();return line(node)
                    def resume():client.stdin.write('\n');client.stdin.flush()
                    self.assertEqual(line(client),{'phase':'ownership_loading'});self.assertTrue(command('ownership')['ok']);resume()
                    cases=['json','truncated','nonce','version','mixed','timeout','SNAPSHOT_EXPIRED','UNSUPPORTED_VERSION','INTERNAL_ERROR','STEAM_UNAVAILABLE','RATE_LIMITED','AUTH_REQUIRED','AUTH_EXPIRED','AUTH_DENIED','PAIRING_REQUIRED']
                    for i,fault in enumerate(cases):
                        self.assertEqual(line(client),{'phase':'fault_ready','case':i})
                        self.assertTrue(command('library-fault',fault=fault)['ok']);resume()
                        self.assertEqual(line(client),{'phase':'fault_checked','case':i})
                        reads=command('library-reads')['reads']
                        if fault in ['STEAM_UNAVAILABLE','RATE_LIMITED']:self.assertEqual(reads,4)
                        self.assertTrue(command('library-fault',fault='none')['ok']);resume()
                    self.assertEqual(line(client),{'phase':'fault_ready','case':15});self.assertTrue(command('library-fault',fault='STEAM_UNAVAILABLE')['ok']);resume()
                    self.assertEqual(line(client),{'phase':'cancel_checked'});self.assertEqual(command('library-reads')['reads'],1)
                    self.assertTrue(command('library-fault',fault='none')['ok']);resume()
                    self.assertEqual(line(client),{'error_classes':True,'bounded_retries':True,'cooldown':True,'back_cancels':True,'no_partial_rows':True,'recovery_without_restart':True})
                    stdout,stderr=client.communicate(timeout=5);self.assertEqual(client.returncode,0,stderr);self.assertNotIn('runtime error',stderr);return
                if str(lifecycle).startswith('logout'):
                    def command(action):
                        node.stdin.write(json.dumps({'action':action})+'\n');node.stdin.flush();return line(node)
                    def resume():client.stdin.write('\n');client.stdin.flush()
                    self.assertEqual(line(client),{'phase':'ownership_loading'});self.assertTrue(command('ownership')['ok']);resume()
                    self.assertEqual(line(client),{'phase':'logout_ready'})
                    if lifecycle=='logout-offline':self.assertTrue(command('offline')['ok'])
                    resume()
                    if lifecycle!='logout':
                        self.assertEqual(line(client),{'phase':'logout_pending_restart'})
                        if lifecycle=='logout-offline':self.assertTrue(command('online')['ok'])
                        resume()
                    self.assertEqual(line(client),{'logout_complete':True,'private_cache_cleared':True,'key_and_intent_removed':True,'restart_signed_out':True})
                    stdout,stderr=client.communicate(timeout=5);self.assertEqual(client.returncode,0,stderr);self.assertNotIn('runtime error',stderr)
                    self.assertEqual(command('logout-state'),{'devices':0,'session':'signed_out'})
                    with self.assertRaises(urllib.error.HTTPError) as denied:
                        opener.open(urllib.request.Request(f'https://127.0.0.1:{port}/v1/catalog?request_id='+'0'*32,headers={'Authorization':'Bearer '+'ab'*32}),timeout=3)
                    self.assertEqual(denied.exception.code,403);denied.exception.close();return
                if str(lifecycle).startswith(('licenses','catalog','playtime','covers','search','sort','details','errors','cache','large')):
                    self.assertEqual(line(client),{'phase':'ownership_loading'})
                    node.stdin.write('{"action":"ownership"}\n');node.stdin.flush();self.assertTrue(line(node)['ok'])
                    client.stdin.write('\n');client.stdin.flush()
                    expected={'mixed_snapshot_rejected':True} if lifecycle in ['licenses-mixed','catalog-mixed'] else {'empty_complete':True} if lifecycle in ['licenses-empty','catalog-empty','shell-empty'] else {'all_70_received':True,'names_types_filters':True,'refetch':True} if lifecycle=='catalog' else {'all_70_received':True,'pagination':True,'refetch':True}
                    if lifecycle=='details':expected={'matching_detail_and_source':True,'cover_finishes_in_details':True,'query_sort_page_row_return':True}
                    if lifecycle=='sort':expected={'four_orders':True,'selection_identity_and_page':True,'zero_missing':True,'query_filter_refresh':True}
                    if lifecycle=='search':expected={'keyboard_apply':True,'zero_results_clear':True,'query_pagination':True,'filter_and_refresh':True,'query_cancel_preserves':True,'logout_clears_query':True}
                    if lifecycle=='covers':expected={'cover_decode':True,'cache_bounded':True,'cache_hit':True,'stale_reply_safe':True,'failure_fallback':True,'owner_clear':True}
                    if lifecycle=='playtime':expected={'zero_vs_missing':True,'minutes_and_filters':True,'refetch':True,'sorted_list_details_display':True}
                    if lifecycle=='playtime-failed':expected={'unavailable_is_null':True,'metadata_preserved':True}
                    if lifecycle=='playtime-mixed':expected={'mixed_counts_rejected':True}
                    self.assertEqual(line(client),expected)
                    stdout,stderr=client.communicate(timeout=5);self.assertEqual(client.returncode,0,stderr);self.assertNotIn('runtime error',stderr);return
                if lifecycle in ['reconnect','watch-offline','watch-rate']:
                    def command(action):
                        node.stdin.write(json.dumps({'action':action})+'\n');node.stdin.flush();self.assertTrue(line(node)['ok'])
                    def resume():client.stdin.write('\n');client.stdin.flush()
                    self.assertEqual(line(client),{'phase':'watch_ready'})
                    command('client-disconnect' if lifecycle=='reconnect' else 'offline' if lifecycle=='watch-offline' else 'session-rate');resume()
                    if lifecycle=='reconnect':
                        self.assertEqual(line(client),{'phase':'watch_paused'})
                        hidden=json.loads(subprocess.run(['swift',ROOT/'tests/qr_decode.swift',image],capture_output=True,text=True,check=True,timeout=45).stdout);self.assertEqual(hidden,[])
                        resume();self.assertEqual(line(client),{'phase':'watch_recovered'});command('client-invalidate');resume()
                        expected={'automatic_recovery':True,'pause_resume':True,'no_reconnect_QR':True,'relogin_after_invalid':True}
                    elif lifecycle=='watch-offline':expected={'session_watch_offline':True,'bounded_retries':True,'no_loop':True}
                    else:expected={'session_rate_limit':True,'cooldown_enforced':True,'no_loop':True}
                    self.assertEqual(line(client),expected)
                    stdout,stderr=client.communicate(timeout=5);self.assertEqual(client.returncode,0,stderr);self.assertNotIn('runtime error',stderr);return
                if lifecycle=='session':
                    self.assertEqual(line(client),{'phase':'cm_connecting'})
                    node.stdin.write('{"action":"client-logon"}\n');node.stdin.flush();self.assertTrue(line(node)['ok'])
                    client.stdin.write('\n');client.stdin.flush()
                    self.assertEqual(line(client),{'phase':'session_restored'})
                    node.stdin.write('{"action":"client-invalidate"}\n');node.stdin.flush();self.assertTrue(line(node)['ok'])
                    client.stdin.write('\n');client.stdin.flush()
                    self.assertEqual(line(client),{'cm_identity':True,'client_restart':True,'invalidated':True})
                    stdout,stderr=client.communicate(timeout=5);self.assertEqual(client.returncode,0,stderr)
                    self.assertNotIn('runtime error',stderr);return
                if lifecycle:
                    def command(action):
                        node.stdin.write(json.dumps({'action':action})+'\n');node.stdin.flush();self.assertTrue(line(node)['ok'])
                    def resume():client.stdin.write('\n');client.stdin.flush()
                    self.assertEqual(line(client),{'phase':'reset'});command('advance');resume()
                    self.assertEqual(line(client),{'phase':'replaced'});command('late');resume()
                    self.assertEqual(line(client),{'phase':'cancelled_busy'});command('advance');resume()
                    self.assertEqual(line(client),{'phase':'waiting_denial'});command('deny');resume()
                    self.assertEqual(line(client),{'phase':'denied'});command('advance');resume()
                    self.assertEqual(line(client),{'phase':'waiting_expiry'});command('expire');resume()
                    self.assertEqual(line(client),{'phase':'expired'});resume()
                self.assertEqual(line(client),{'authenticated':True,'cancelled':True,'qr_cleared':True})
                stdout,stderr=client.communicate(timeout=5);self.assertEqual(client.returncode,0,stderr);self.assertNotIn('runtime error',stderr)
                node.stdin.write('{"action":"events"}\n');node.stdin.flush();events=line(node);log=json.dumps(events)
                self.assertNotIn('https://s.team/',log);self.assertNotIn('76561198000000001',log)
            finally:
                if client and client.poll() is None:client.kill();client.communicate()
                node.terminate();node.communicate(timeout=5)
