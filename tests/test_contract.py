import copy
import http.server
import json
import os
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
from contract import ContractViolation, ENUMS, LIMITS, decode, encode, envelope, fixture
from contract_http import route
from steam_adapter import AdapterError, FixtureSteamAdapter
import contract_codegen
import network_deps
import service


class ContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory();cls.work=Path(cls.temp.name);cls.program=cls.work/'contract'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror',
            '-fsanitize=address,undefined','-fno-omit-frame-pointer','-I',str(ROOT/'src'),
            str(ROOT/'src/contract.c'),str(ROOT/'src/contract_json.c'),str(ROOT/'tests/contract_harness.c'),
            '-o',str(cls.program)],check=True)

    @classmethod
    def tearDownClass(cls):cls.temp.cleanup()

    def client(self,payload,request_id=None):
        args=[self.program]+([request_id] if request_id is not None else [])
        result=subprocess.run(args,input=payload,capture_output=True,timeout=5,
                              env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:abort_on_error=1'})
        self.assertEqual(result.returncode,0,result.stderr.decode(errors='replace'))
        return json.loads(result.stdout)

    def reject(self,payload):
        with self.assertRaises(ContractViolation):decode(payload)
        self.assertNotEqual(self.client(payload)['rc'],0)

    def test_licenses_pages_reject_inconsistent_bounds_duplicates_and_private_fields(self):
        original=json.loads((ROOT/'contract/fixtures/licenses.json').read_text())
        for key,value in [('appids',[2,1]),('appids',[1,1]),('appids',[0]),('offset',49),('next_cursor',None),('account_steam_id','18446744073709551616'),('refresh_token','private')]:
            v=copy.deepcopy(original);v['data'][key]=value
            self.reject(json.dumps(v).encode())

    def test_generated_constants_match_schema_configuration(self):contract_codegen.check()

    def test_all_golden_messages_pass_both_validators(self):
        for path in sorted((ROOT/'contract/fixtures').glob('*.json')):
            with self.subTest(path=path.name):
                payload=path.read_bytes();value=decode(payload);result=self.client(payload)
                self.assertEqual(result['rc'],0);self.assertEqual(result['fixture'],1)
                self.assertEqual(result['kind'],['library_page','auth','error','licenses_page','catalog_page','playtime_page'].index(value['kind']))
                if value['kind']=='library_page':
                    self.assertEqual(result['steam_id'],value['data']['account_steam_id'])
                    for original,parsed in zip(value['data']['games'],result['games']):
                        self.assertEqual(bytes.fromhex(parsed['name_hex']).decode(),original['name'])
                        self.assertEqual(parsed['appid'],original['appid'])
                        self.assertEqual(parsed['has_playtime'],original['playtime_minutes'] is not None)
                        self.assertEqual(parsed['minutes'],original['playtime_minutes'] or 0)
                        self.assertEqual(parsed['has_last'],original['last_played_at'] is not None)
                        self.assertEqual(parsed['last'],original['last_played_at'] or 0)
                        self.assertEqual(parsed['app_type'],ENUMS['app_types'].index(original['app_type']))
                        self.assertEqual(parsed['entitlement'],ENUMS['entitlements'].index(original['entitlement']))
                elif value['kind']=='auth':
                    self.assertEqual(result['auth_state'],ENUMS['auth_states'].index(value['data']['state']))
                    self.assertEqual(result['steam_id'],value['data']['steam_id'] or '')
                elif value['kind'] in ['catalog_page','playtime_page']:
                    self.assertEqual(result['steam_id'],value['data']['account_steam_id'])
                    self.assertEqual(result['appids'],[a['appid'] for a in value['data']['apps']])
                    for original,parsed in zip(value['data']['apps'],result['apps']):
                        self.assertEqual(bytes.fromhex(parsed['name_hex']).decode(),original['name'] or '')
                        self.assertEqual(parsed['source_type'],original['source_type'] or '')
                        self.assertEqual(parsed['app_type'],['game','dlc','tool','demo','other','unknown'].index(original['app_type']))
                        if value['kind']=='playtime_page':
                            self.assertEqual(parsed['has_playtime'],original['playtime_minutes'] is not None)
                            self.assertEqual(parsed['minutes'],original['playtime_minutes'] or 0)
                elif value['kind']=='licenses_page':
                    self.assertEqual(result['appids'],value['data']['appids'])
                    self.assertEqual(result['steam_id'],value['data']['account_steam_id'])
                else:self.assertEqual(result['error'],value['data']['code'])

    def test_catalog_names_types_counts_and_missing_metadata_fail_closed(self):
        original=json.loads((ROOT/'contract/fixtures/catalog.json').read_text())
        changes=[lambda d:d['apps'].reverse(),lambda d:d['apps'][0].update(appid=2),
                 lambda d:d.update(counts=[7,0,0,0,0,0]),lambda d:d.update(missing_names=0),
                 lambda d:d['apps'][0].update(name='ą'*129),lambda d:d['apps'][0].update(source_type='Game'),
                 lambda d:d['apps'][0].update(app_type='secret'),lambda d:d['apps'][0].update(refresh_token='private')]
        for change in changes:
            v=copy.deepcopy(original);change(v['data']);self.reject(json.dumps(v).encode())

    def test_playtime_zero_missing_status_and_counts_are_validated(self):
        original=json.loads((ROOT/'contract/fixtures/playtime.json').read_text())
        for change in [lambda d:d['apps'][0].update(playtime_minutes=-1),lambda d:d['apps'][0].update(playtime_minutes=4294967296),
                       lambda d:d.update(playtime_counts=[7,0,0]),lambda d:d.update(playtime_counts=[4,5,3]),
                       lambda d:d.update(playtime_status='unavailable'),lambda d:d.update(playtime_synced_at=None)]:
            v=copy.deepcopy(original);change(v['data']);self.reject(json.dumps(v).encode())
        v=copy.deepcopy(original);v['data'].update(playtime_status='unavailable',playtime_synced_at=None,playtime_counts=[0,0,7])
        for app in v['data']['apps']:app['playtime_minutes']=None
        self.assertEqual(self.client(encode(v))['rc'],0)

    def test_steamid_is_exact_text_and_null_time_is_not_zero(self):
        value=fixture('library','0'*32);value['data']['account_steam_id']='18446744073709551615'
        result=self.client(encode(value));self.assertEqual(result['steam_id'],'18446744073709551615')
        self.assertEqual((result['games'][0]['has_playtime'],result['games'][0]['minutes']),(1,0))
        self.assertEqual((result['games'][1]['has_playtime'],result['games'][1]['minutes']),(0,0))
        for bad in [76561198000000001,'18446744073709551616','076561198000000001','1e20','']:
            value['data']['account_steam_id']=bad
            self.reject(json.dumps(value).encode())

    def test_schema_version_fields_enums_and_ranges_fail_closed(self):
        base=fixture('library','0'*32)
        mutations=[(['api_version'],2),(['data','games',0,'appid'],0),(['data','games',0,'appid'],4294967296),
            (['data','games',0,'playtime_minutes'],-1),(['data','games',0,'playtime_minutes'],1.5),
            (['data','games',0,'app_type'],'executable'),(['data','games',0,'cover_key'],'../secret'),
            (['data','games',0,'name'],' '*4),(['data','games',0,'name'],'Ż'*129),
            (['data','total_count'],20001),(['data','games',0,'refresh_token'],'must-never-appear'),
            (['data','games',0,'last_played_at'],253402300800)]
        for keys,bad in mutations:
            with self.subTest(keys=keys):
                value=copy.deepcopy(base);at=value
                for key in keys[:-1]:at=at[key]
                at[keys[-1]]=bad;self.reject(json.dumps(value).encode())
        value=copy.deepcopy(base);del value['data']['games'][0]['playtime_minutes'];self.reject(json.dumps(value).encode())

    def test_duplicate_fields_malformed_utf8_numbers_and_trailing_bytes(self):
        payload=encode(fixture('library','0'*32))
        for bad in [payload[:-1],payload+b'false',b'\xef\xbb\xbf'+payload,
                    payload.replace(b'"api_version":1',b'"api_version":1,"api_version":1'),
                    payload.replace(b'"api_version":1',b'"api_version":01'),
                    payload.replace(b'"api_version":1',b'"api_version":NaN'),
                    payload.replace(b'1001',b'1001.'),
                    payload.replace(b'1001',b'1e999'),
                    payload.replace(b'Za',b'\xffZa',1),
                    payload.replace(b'Za',b'Za\\u0000',1),
                    payload.replace(b'Za',b'Za\\uD800',1),
                    payload.replace(b'Za',b'Za\\u007F',1)]:
            with self.subTest(prefix=bad[:40]):self.reject(bad)

    def test_page_depth_body_and_name_bounds(self):
        value=fixture('library','0'*32);original=value['data']['games'][0]
        value['data']['games']=[{**original,'appid':i+1,'name':'Ż'*128} for i in range(32)]
        value['data']['total_count']=32
        self.assertEqual(self.client(encode(value))['count'],32)
        value['data']['games'].append({**original,'appid':33});value['data']['total_count']=33
        self.reject(json.dumps(value).encode())
        self.reject(b'['*17+b'0'+b']'*17)
        self.reject(b' '*65537)
        value=fixture('library','0'*32);value['data']['games'][1]['appid']=1001;self.reject(json.dumps(value).encode())
        value=fixture('library','0'*32);value['data']['games'].reverse();self.reject(json.dumps(value).encode())
        value['data']['games']=[];value['data']['next_cursor']='1'*32;self.reject(json.dumps(value).encode())

    def test_request_id_binding(self):
        payload=encode(fixture('library','0'*32))
        self.assertEqual(self.client(payload,'0'*32)['rc'],0)
        self.assertNotEqual(self.client(payload,'1'*32)['rc'],0)

    def test_fixture_route_cannot_expose_a_real_adapter(self):
        class PrivateAdapter:
            source='steam'
            def library_page(self,*args):raise AssertionError('Private adapter must not be called')
        status,payload=route('/v1/fixtures/library?request_id='+'0'*32,PrivateAdapter())
        self.assertEqual(status,403);self.assertEqual(decode(payload)['data']['code'],'PAIRING_REQUIRED')

    def test_invalid_adapter_data_produces_a_sanitized_error(self):
        adapter=FixtureSteamAdapter();adapter.library['games'][0]['refresh_token']='synthetic-secret'
        status,payload=route('/v1/fixtures/library?request_id='+'0'*32,adapter)
        self.assertEqual(status,500);self.assertEqual(decode(payload)['data']['code'],'INTERNAL_ERROR')
        self.assertNotIn(b'synthetic-secret',payload)

    def test_auth_field_relationships_and_retry_limits(self):
        for state in ENUMS['auth_states']:
            value=fixture('auth-'+state,'0'*32)
            value['data']['challenge_uri']='https://example.invalid/extra' if value['data']['challenge_uri'] is None else None
            self.reject(json.dumps(value).encode())
        value=fixture('auth-waiting_for_confirmation','0'*32);value['data']['poll_after_ms']=0;self.reject(json.dumps(value).encode())
        value['data']['poll_after_ms']=1000;value['data']['challenge_uri']='http://example.invalid';self.reject(json.dumps(value).encode())
        value={'api_version':1,'request_id':'0'*32,'source':'fixture','kind':'error','data':{'code':'RATE_LIMITED','retry_after_ms':None}}
        self.reject(json.dumps(value).encode())

    def test_adapter_pagination_empty_library_and_no_silent_truncation(self):
        game=fixture('library','0'*32)['data']['games'][0]
        games=[{**game,'appid':i+1} for i in range(2001)]
        adapter=FixtureSteamAdapter(games);seen=[];cursor=None
        while True:
            page=adapter.library_page(32,cursor)
            self.assertEqual(self.client(encode(envelope('library_page',page,'0'*32)))['rc'],0)
            seen.extend(g['appid'] for g in page['games']);cursor=page['next_cursor']
            if cursor is None:break
        self.assertEqual(seen,list(range(1,2002)))
        with self.assertRaises(AdapterError):adapter.library_page(32,'f'*32)
        with self.assertRaises(AdapterError):adapter.library_page(33)
        empty=FixtureSteamAdapter([]).library_page(32)
        self.assertEqual(self.client(encode(envelope('library_page',empty,'0'*32)))['count'],0)
        adapter.library['games']=[game]*20001
        with self.assertRaises(AdapterError):adapter.library_page(32)

    def test_cancel_expiry_and_stale_auth_attempt_cannot_authenticate(self):
        adapter=FixtureSteamAdapter();a=adapter.start_auth()['attempt_id'];b=adapter.start_auth()['attempt_id']
        self.assertNotEqual(a,b)
        with self.assertRaises(AdapterError):adapter.advance_auth(a,'connecting')
        adapter.cancel_auth(b)
        with self.assertRaises(AdapterError):adapter.advance_auth(b,'authenticated')
        self.assertEqual(adapter.poll_auth(b)['state'],'cancelled')
        c=adapter.start_auth()['attempt_id'];adapter.advance_auth(c,'expired')
        with self.assertRaises(AdapterError):adapter.advance_auth(c,'connecting')
        d=adapter.start_auth()['attempt_id'];adapter.advance_auth(d,'connecting');state=adapter.advance_auth(d,'authenticated')
        self.assertEqual(state['steam_id'],'76561198000000001');self.assertIsNone(state['attempt_id'])


class ContractTransportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory();cls.work=Path(cls.temp.name);cls.events=[]
        subprocess.run([sys.executable,str(ROOT/'scripts/service.py'),'setup'],check=True,capture_output=True)
        cls.adapter=FixtureSteamAdapter();handler=service.handler_type(lambda event,**fields:cls.events.append((event,fields)),cls.adapter)
        cls.server=http.server.ThreadingHTTPServer(('127.0.0.1',0),handler);cls.server.daemon_threads=True;cls.server.kind='trusted'
        context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(ROOT/'.local/service/server.pem',ROOT/'.local/service/server.key')
        cls.server.socket=context.wrap_socket(cls.server.socket,server_side=True)
        cls.thread=threading.Thread(target=cls.server.serve_forever,daemon=True);cls.thread.start()
        cls.port=cls.server.server_address[1];cls.context=ssl.create_default_context(cafile=str(ROOT/'config/server-ca.pem'))
        source,archive=network_deps.build(host=True)
        config={'SERVICE_HOST':'127.0.0.1','TLS_NAME':'127.0.0.1','DNS_PROBE':'localhost','SERVICE_CA':(ROOT/'config/server-ca.pem').read_text(),
            'SERVICE_PORT':cls.port,'UNTRUSTED_PORT':cls.port,'SLOW_PORT':cls.port,'CONNECT_TIMEOUT_MS':500,'REQUEST_TIMEOUT_MS':1200}
        (cls.work/'network_config.h').write_text('\n'.join('#define PS5PCGL_'+k+' '+(json.dumps(v) if isinstance(v,str) else str(v)) for k,v in config.items())+'\n')
        cls.program=cls.work/'network'
        subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-pthread',
            '-I',str(cls.work),'-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',
            str(ROOT/'tests/network_harness.c'),*[str(ROOT/'src'/n) for n in ['network_client.c','tls_platform.c','library_index.c','library_merge.c','memory_budget.c','metadata_cache.c','library_search.c','library_sort.c','i18n.c', 'i18n_plural.c','game_details.c','playtime_display.c','cover_image.c','performance.c','net_platform.c','navigation.c','contract.c','contract_json.c','pairing_store.c','settings_platform.c','app_paths.c','qr_code.c']],str(archive),'-o',str(cls.program)],check=True)

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown();cls.server.server_close();cls.thread.join(timeout=2);cls.temp.cleanup()

    def fetch(self,path):
        try:
            response=urllib.request.urlopen(f'https://127.0.0.1:{self.port}'+path,context=self.context)
        except urllib.error.HTTPError as e:response=e
        with response:
            return response.status,decode(response.read()),response.headers

    def test_real_c_client_to_production_https_handler(self):
        result=subprocess.run([self.program,'3'],check=True,capture_output=True,text=True,timeout=10)
        data=json.loads(result.stdout)
        self.assertEqual(data['phase'],5,data);self.assertEqual(data['contract_ok'],1)
        self.assertEqual((data['contract_items'],data['zero'],data['unknown']),(6,2,1))

    def test_service_http_contract_status_content_type_and_request_binding(self):
        status,value,headers=self.fetch('/v1/fixtures/library?request_id='+'a'*32+'&limit=2')
        self.assertEqual(status,200);self.assertEqual(value['request_id'],'a'*32)
        self.assertEqual(headers['Content-Type'],'application/json; charset=utf-8')
        self.assertEqual(headers['Cache-Control'],'no-store');self.assertEqual(len(value['data']['games']),2)
        next_cursor=value['data']['next_cursor'];self.assertIsNotNone(next_cursor)
        status,page,_=self.fetch('/v1/fixtures/library?request_id='+'b'*32+'&limit=2&cursor='+next_cursor)
        self.assertEqual(page['data']['games'][0]['appid'],1003)
        for path,code,status in [('/v2/fixtures/library?request_id='+'a'*32,'UNSUPPORTED_VERSION',426),
            ('/v1/fixtures/library?request_id='+'a'*32+'&limit=0','INVALID_REQUEST',400),
            ('/v1/fixtures/library?request_id='+'a'*32+'&cursor='+'f'*32,'INVALID_CURSOR',400),
            ('/v1/fixtures/library?request_id='+'a'*32+'&request_id='+'b'*32,'INVALID_REQUEST',400),
            ('/v1/library?request_id='+'a'*32,'INVALID_REQUEST',400)]:
            with self.subTest(path=path):
                actual,value,_=self.fetch(path);self.assertEqual(actual,status);self.assertEqual(value['data']['code'],code)
        for state in ENUMS['auth_states']:
            status,value,_=self.fetch('/v1/fixtures/auth?request_id='+'c'*32+'&state='+state)
            self.assertEqual(status,200);self.assertEqual(value['data']['state'],state)

    def test_logs_contain_only_fixed_events_counts_and_status(self):
        self.fetch('/v1/fixtures/auth?request_id='+'d'*32+'&state=waiting_for_confirmation')
        text=json.dumps(self.events)
        self.assertNotIn('76561198000000001',text);self.assertNotIn('example.invalid',text)
        self.assertNotIn('d'*32,text);self.assertNotIn('refresh_token',text)
