"""GOG OAuth (src/gog_auth.c, GOG_DESIGN §1, §9): login URL, code from the pasted redirect address, code exchange and
refresh (GET auth.gog.com/token), game client token, userData.json and the GOGS1 record in session_store. The protocol
runs against a local fake TLS auth.gog.com / embed.gog.com (throwaway CA, connections redirected to 127.0.0.1, SNI and
hostname verification keep the real names). The C runs in an ASan/UBSan harness; the managed memory counter returns
to 0 after every op, every block gog_auth.c / gog_json.c release is zero when the harness's independent tracker checks
it (request, response, cJSON nodes, also after a failed parse) and the module never prints anything."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'));sys.path.insert(0,str(ROOT/'tests'))
import network_deps  # noqa: E402
from gog_fake import FakeServer,make_certs,reply,response,trust_source  # noqa: E402

TRACKED=['gog_auth.c','gog_json.c']
SOURCES=['steam_transport.c','steam_wire.c','memory_budget.c','net_platform.c','tls_platform.c',
         'private_store.c','session_store.c','settings_platform.c','contract_json.c']
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
HOSTS=['auth.gog.com','embed.gog.com']
CANCELLED,CERTIFICATE,LIMIT=-2,-3,-7
E_INPUT,E_RESPONSE,E_REJECTED,E_THROTTLED,E_SERVER=-70,-71,-72,-73,-74
ST_CODE,ST_REFRESH,ST_USER,ST_GAME=1,2,3,4
CLIENT_ID='46899977096215655'
CLIENT_SECRET='9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9'
REDIRECT='https://embed.gog.com/on_login_success?origin=client'
UA='GOGGalaxyClient/2.0.75.1 (Windows_32bit)'
CODE='Ab-_'+'x9Y8'*31   # 128 chars of [A-Za-z0-9_-]
USER='48628349957132247'
NOW=1793000000
LOGIN_URL=('https://auth.gog.com/auth?client_id=46899977096215655&redirect_uri=https%3A%2F%2Fembed.gog.com%2Fon_login_success'
           '%3Forigin%3Dclient&response_type=code&layout=galaxy')


def token_body(access='acc.ESS-tok_1',refresh='ref.RESH-tok_2',user=USER,**over):
    b={'expires_in':3600,'scope':'','token_type':'bearer','access_token':access,'user_id':user,'refresh_token':refresh,'session_id':'6354900816570477251'}
    b.update(over);return {k:v for k,v in b.items() if v is not Ellipsis}


class GogAuthTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();work=cls.work=Path(cls.tmp.name);source,archive=network_deps.build(host=True)
        cls.certs=work/'certs';cls.certs.mkdir();make_certs(cls.certs,HOSTS)
        trust=work/'trust.c';trust.write_text(trust_source(cls.certs))
        cls.exe=work/'gog_auth_asan'
        flags=['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=undefined',
               '-DSTEAM_TRANSPORT_TEST=1','-DGOG_AUTH_TEST=1','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"']
        # the residue tracker (harness) sees every block gog_auth.c / gog_json.c release, before the real memory_free
        tracked=[]
        for f in TRACKED:
            obj=work/(f+'.o');tracked.append(str(obj))
            subprocess.run([*flags,'-Dmemory_alloc=gog_test_alloc','-Dmemory_calloc=gog_test_calloc','-Dmemory_free=gog_test_free','-c',str(ROOT/'src'/f),'-o',str(obj)],check=True)
        subprocess.run([*flags,str(trust),str(ROOT/'tests/gog_auth_harness.c'),*tracked,*[str(ROOT/'src'/f) for f in SOURCES],str(archive),'-o',str(cls.exe)],check=True)

    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()

    def harness(self,*ops,server=None):
        if server:ops=('connect',str(server.port),*ops)
        r=subprocess.run([str(self.exe),*map(str,ops)],capture_output=True,text=True,env=ENV,timeout=120)
        if server:server.close()
        self.assertEqual(r.returncode,0,r.stdout+r.stderr[-6000:])
        self.assertEqual(r.stderr,'')   # the module never prints (no secrets in any output channel)
        lines=[json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1],{'memory_current':0})
        for line in lines[:-1]:
            if 'mem' in line:self.assertEqual((line['mem'],line['residue']),(0,0),line)
        return [x for x in lines[:-1] if x['op'] not in ('connect','cancel','reset','deadline','now','settoken','setexp')]

    def server(self,*handlers,leaf='leaf'):return FakeServer(self.certs,handlers,leaf)

    def assert_token_request(self,req,grant,extra):
        self.assertEqual((req.method,req.path,req.version),('GET','/token','HTTP/1.1'))
        self.assertEqual((req.headers['host'],req.headers['user-agent'],req.headers['accept'],req.headers['connection']),('auth.gog.com',UA,'application/json','close'))
        self.assertNotIn('authorization',req.headers)
        pairs=dict(req.pairs);self.assertEqual(len(pairs),len(req.pairs))   # no duplicated parameter
        self.assertEqual(pairs,{'client_id':CLIENT_ID,'client_secret':CLIENT_SECRET,'grant_type':grant,**extra})

    # ---- login URL ----
    def test_login_url_exact_and_fits_qr(self):
        out=self.harness('url')[0]
        self.assertEqual(out['url'],LOGIN_URL);self.assertEqual(out['rc'],len(LOGIN_URL));self.assertLessEqual(len(LOGIN_URL),200)
        self.assertEqual((out['small'],out['cleared']),(-1,1))

    # ---- code extraction (§1.5) ----
    def test_code_extract_accepts_redirect_addresses_and_bare_codes(self):
        cases=[(REDIRECT+'&code='+CODE,CODE),
               ('https://www.gog.com/on_login_success?origin=client&code='+CODE,CODE),
               ('  "'+REDIRECT+'&code='+CODE+'"\n',CODE),
               (REDIRECT+'&code='+CODE+'#fragment&code=zzz',CODE),
               (REDIRECT+'&code='+CODE+'&state=1',CODE),
               ('https://embed.gog.com/on_login_success?code='+CODE+'&origin=client',CODE),
               (REDIRECT+'&code='+CODE[:10]+'%2D%5f'+CODE[10:],CODE[:10]+'-_'+CODE[10:]),
               (CODE,CODE),("'"+CODE+"'",CODE),('a'*16,'a'*16),('b'*256,'b'*256)]
        out=self.harness(*[x for t,_ in cases for x in ('extract',t)])
        for (text,code),o in zip(cases,out):self.assertEqual((o['rc'],o['code']),(0,code),text)

    def test_code_extract_refuses_foreign_or_malformed_input(self):
        bad=['https://evil.example/on_login_success?origin=client&code='+CODE,
             'http://embed.gog.com/on_login_success?origin=client&code='+CODE,
             'https://embed.gog.com.evil.example/on_login_success?code='+CODE,
             'https://embed.gog.com/on_login_successX?code='+CODE,
             'https://embed.gog.com/other?code='+CODE,
             REDIRECT+'&code=',REDIRECT+'#code='+CODE,REDIRECT+'&code='+CODE+'&code='+CODE,
             REDIRECT+'&code='+CODE[:20]+'%2',REDIRECT+'&code='+CODE[:20]+'%zz',REDIRECT+'&code='+CODE[:20]+'%2B'+CODE[20:],
             REDIRECT+'&xcode='+CODE,
             'a'*15,'b'*257,CODE[:20]+' '+CODE[20:],CODE+'!','ąę'+CODE,'',' "" ','x'*5000]
        out=self.harness(*[x for t in bad for x in ('extract',t)])
        for text,o in zip(bad,out):self.assertEqual((o['rc'],o['zeroed'],o['code']),(E_INPUT,1,''),text)

    # ---- code exchange ----
    def test_exchange_code_sends_exact_get_and_parses_tokens(self):
        server=self.server(reply(200,token_body()))
        out=self.harness('now',NOW,'exchange',CODE,server=server)[0]
        self.assertEqual(out['rc'],0);self.assertEqual(out['stage'],ST_CODE);self.assertEqual(out['http'],200)
        self.assertEqual(out['token'],{'exp':NOW+3600,'access':'acc.ESS-tok_1','refresh':'ref.RESH-tok_2','user':USER,'name':''})
        self.assert_token_request(server.requests[0],'authorization_code',{'code':CODE,'redirect_uri':REDIRECT})
        self.assertIn(b'redirect_uri=https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient',server.requests[0].raw)
        self.assertEqual(server.sni,['auth.gog.com'])

    def test_exchange_refuses_bad_code_without_request(self):
        out=self.harness('exchange','short','exchange','a'*257,'exchange',CODE[:30]+'%'+CODE[31:])
        for o in out:self.assertEqual((o['rc'],o['untouched'],o['stage']),(E_INPUT,1,0))

    def test_exchange_error_statuses(self):
        cases=[(reply(400,{'error':'invalid_grant','error_description':'x'}),E_REJECTED,0),(reply(401,b''),E_REJECTED,0),(reply(403,b'<html>'),E_REJECTED,0),
               (reply(429,b'',['Retry-After: 7']),E_THROTTLED,7),(reply(429,b''),E_THROTTLED,5),(reply(429,b'',['Retry-After: 9999']),E_THROTTLED,60),
               (reply(500,b'oops'),E_SERVER,0),(reply(503,{}),E_SERVER,0),(reply(404,b'nope'),E_RESPONSE,0),(reply(302,b''),E_RESPONSE,0)]
        for handler,rc,after in cases:
            out=self.harness('exchange',CODE,server=self.server(handler))[0]
            self.assertEqual((out['rc'],out['retry_after'],out['untouched']),(rc,after,1))

    def test_residue_tracker_sees_blocks_and_detects_content(self):
        # the tracker itself: a released non-zero block is counted (so residue 0 elsewhere is a real check)
        out=self.harness('tracker')[0];self.assertEqual(out['seen'],7)
        out=self.harness('exchange',CODE,server=self.server(reply(200,token_body())))[0]
        self.assertEqual(out['rc'],0);self.assertGreater(out['blocks'],10)   # request, response, query, token, cJSON nodes

    def test_truncated_token_answer_leaves_no_secret_in_released_blocks(self):
        # 200 without Content-Length, cut by the closing connection after both tokens and user_id: cJSON already copied them and drops
        # the partial tree on its own error path; every released block must still be zero (review stage 1, item 2).
        full=json.dumps(token_body(access='acc.SECRET-1',refresh='ref.SECRET-2')).encode();cut=full[:full.index(b'"session_id"')]
        self.assertIn(b'ref.SECRET-2',cut)
        out=self.harness('exchange',CODE,server=self.server(reply(200,cut,length=False)))[0]
        self.assertEqual((out['rc'],out['untouched'],out['residue']),(E_RESPONSE,1,0));self.assertGreater(out['blocks'],3)

    def test_exchange_malformed_or_oversized_answers(self):
        bad=[token_body(refresh_token=...),token_body(access_token=...),token_body(user_id=...),token_body(user_id='0123'),token_body(user_id='1'*21),
             token_body(user_id=12345),token_body(token_type='mac'),token_body(expires_in=-5),token_body(expires_in='3600'),token_body(access='a b'),
             token_body(access='a'*2049),token_body(refresh='r'*1025),token_body(refresh='ré')]
        for body in bad:
            out=self.harness('exchange',CODE,server=self.server(reply(200,body)))[0]
            self.assertEqual((out['rc'],out['untouched']),(E_RESPONSE,1),body)
        raw=[b'',b'[]',b'{"access_token":',json.dumps(token_body()).encode()+b'x',json.dumps(token_body(access='ab\\u0000cd')).encode()]
        for body in raw:
            out=self.harness('exchange',CODE,server=self.server(reply(200,body)))[0]
            self.assertEqual((out['rc'],out['untouched']),(E_RESPONSE,1),body)
        big=json.dumps(token_body(scope='s'*70000)).encode()
        out=self.harness('exchange',CODE,server=self.server(reply(200,big)))[0];self.assertEqual((out['rc'],out['untouched']),(LIMIT,1))
        out=self.harness('exchange',CODE,server=self.server(reply(200,big,length=False)))[0];self.assertEqual((out['rc'],out['untouched']),(LIMIT,1))

    def test_exchange_chunked_answer_and_limits(self):
        body=json.dumps(token_body()).encode();half=len(body)//2
        chunked=(b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n'+b'%x\r\n'%half+body[:half]+b'\r\n'+b'%x\r\n'%(len(body)-half)+body[half:]+b'\r\n0\r\n\r\n')
        out=self.harness('exchange',CODE,server=self.server(lambda tls,req:tls.sendall(chunked)))[0];self.assertEqual(out['rc'],0)

    def test_transport_failures(self):
        out=self.harness('cancel','exchange',CODE)[0];self.assertEqual((out['rc'],out['untouched']),(CANCELLED,1))
        server=self.server(reply(200,token_body()),leaf='wrong')
        out=self.harness('exchange',CODE,server=server)[0];self.assertEqual((out['rc'],out['untouched']),(CERTIFICATE,1))

    # ---- refresh ----
    def test_refresh_rotates_refresh_token_and_keeps_username(self):
        server=self.server(reply(200,token_body(access='new.ACCESS',refresh='new.REFRESH',expires_in=1800)))
        out=self.harness('now',NOW,'settoken','old.ACCESS','old.REFRESH',USER,'name=Gracz Ż','refresh',server=server)[0]
        self.assertEqual(out['rc'],0);self.assertEqual(out['stage'],ST_REFRESH)
        self.assertEqual(out['token'],{'exp':NOW+1800,'access':'new.ACCESS','refresh':'new.REFRESH','user':USER,'name':'Gracz Ż'})
        self.assert_token_request(server.requests[0],'refresh_token',{'refresh_token':'old.REFRESH'})

    def test_refresh_failures_leave_token_unchanged(self):
        for handler,rc in [(reply(200,token_body(user='48628349957132248')),E_RESPONSE),(reply(400,{'error':'invalid_grant'}),E_REJECTED),(reply(401,b''),E_REJECTED),(reply(502,b''),E_SERVER)]:
            out=self.harness('settoken','old.ACCESS','old.REFRESH',USER,'refresh',server=self.server(handler))[0]
            self.assertEqual((out['rc'],out['untouched']),(rc,1));self.assertEqual(out['token']['refresh'],'old.REFRESH')
        out=self.harness('settoken','a','-',USER,'refresh','settoken','a','r','0123','refresh','settoken','a','r e',USER,'refresh')
        for o in out:self.assertEqual((o['rc'],o['untouched']),(E_INPUT,1))

    def test_access_stale(self):
        out=self.harness('settoken','a','r',USER,'stale',NOW,300,'setexp',NOW+200,'stale',NOW,300,'setexp',NOW+400,'stale',NOW,300,'settoken','-','r',USER,'setexp',NOW+9999,'stale',NOW,300)
        self.assertEqual([o['value'] for o in out],[1,1,0,1])

    # ---- game client token (Cloud) ----
    def test_game_token_uses_game_client_and_without_new_session(self):
        server=self.server(reply(200,token_body(access='game.ACCESS',refresh=...)))
        out=self.harness('game','acct.REFRESH','51153410217180642','a'*64,server=server)[0]
        self.assertEqual((out['rc'],out['access'],out['user'],out['stage']),(0,'game.ACCESS',USER,ST_GAME))
        req=server.requests[0];self.assertEqual(req.path,'/token')
        self.assertEqual(dict(req.pairs),{'client_id':'51153410217180642','client_secret':'a'*64,'grant_type':'refresh_token','refresh_token':'acct.REFRESH','without_new_session':'1'})
        out=self.harness('game','acct.REFRESH','511534?','a'*64,'game','acct.REFRESH','5115','a&b','game','','5115','abc')
        for o in out:self.assertEqual((o['rc'],o['zeroed']),(E_INPUT,1))
        out=self.harness('game','r','5','s',server=self.server(reply(401,b'')))[0];self.assertEqual((out['rc'],out['zeroed']),(E_REJECTED,1))

    # ---- userData.json ----
    def test_user_data_keeps_only_username_and_checksum(self):
        body={'country':'PL','currencies':[],'selectedCurrency':{'code':'PLN'},'preferredLanguage':{'code':'pl'},'ratingBrand':'PEGI',
              'isLoggedIn':True,'checksum':{'cart':None,'games':'7d1d3e4b0e3c94b8e1f4a5b6c7d8e9f0','wishlist':None,'reviews_votes':None},
              'userId':USER,'username':'Gracz_Ż','galaxyUserId':USER,'email':'secret@example.org','avatar':'https://images.gog.com/x'}
        server=self.server(reply(200,body))
        out=self.harness('user','acc.TOKEN',server=server)[0]
        self.assertEqual((out['rc'],out['name'],out['checksum'],out['stage']),(0,'Gracz_Ż','7d1d3e4b0e3c94b8e1f4a5b6c7d8e9f0',ST_USER))
        self.assertNotIn('secret@example.org',json.dumps(out))
        req=server.requests[0];self.assertEqual((req.method,req.path,req.headers['host'],req.headers['authorization']),('GET','/userData.json','embed.gog.com','Bearer acc.TOKEN'))
        self.assertEqual(server.sni,['embed.gog.com'])
        out=self.harness('user','a',server=self.server(reply(200,{'isLoggedIn':False})))[0];self.assertEqual(out['rc'],E_REJECTED)
        out=self.harness('user','a',server=self.server(reply(200,{'isLoggedIn':True,'username':'a\u0001b','checksum':{'games':'x-y'}})))[0]
        self.assertEqual((out['rc'],out['name'],out['checksum']),(0,'',''))
        out=self.harness('user','a',server=self.server(reply(401,b'')))[0];self.assertEqual(out['rc'],E_REJECTED)
        out=self.harness('user','a b')[0];self.assertEqual(out['rc'],E_INPUT)

    # ---- GOGS1 session record ----
    def test_store_round_trip_encrypted_and_logout_fence(self):
        with tempfile.TemporaryDirectory() as d:
            os.chmod(d,0o700);refresh='REFRESH-'+'q'*900
            out=self.harness('now',NOW,'settoken','ACCESS.never.stored',refresh,USER,'name=Gracz Ż','save',d,'load',d)
            self.assertEqual(out[0]['rc'],0)
            self.assertEqual((out[1]['rc'],out[1]['token']),(0,{'exp':0,'access':'','refresh':refresh,'user':USER,'name':'Gracz Ż'}))
            files=sorted(p.name for p in Path(d).iterdir());self.assertIn('gog-session.bin',files);self.assertIn('gog-session.key',files)
            blob=(Path(d)/'gog-session.bin').read_bytes();self.assertEqual(blob[:8],b'PS5GOG01')
            for secret in (refresh.encode(),USER.encode(),b'ACCESS.never.stored','Gracz'.encode(),b'GOGS1'):self.assertNotIn(secret,blob)
            # tampering is detected
            bad=bytearray(blob);bad[-1]^=1;(Path(d)/'gog-session.bin').write_bytes(bytes(bad))
            out=self.harness('load',d)[0];self.assertEqual((out['rc'],out['zeroed']),(-1,1))
            (Path(d)/'gog-session.bin').write_bytes(blob)
            out=self.harness('beginlogout',d,'load',d,'save',d,'finish',d,'clear',d,'load',d,'finish',d,'load',d)
            self.assertEqual([o['rc'] for o in out],[0,2,-1,-1,0,2,0,1])

    def test_store_refuses_invalid_tokens(self):
        with tempfile.TemporaryDirectory() as d:
            os.chmod(d,0o700)
            out=self.harness('settoken','a','-',USER,'save',d,'settoken','a','r','0','save',d,'settoken','a','r','x1','save',d,'settoken','a','r e',USER,'save',d,
                             'settoken','a','r',USER,'name=a\u0001','save',d,'load',d)
            self.assertEqual([o['rc'] for o in out],[-1,-1,-1,-1,-1,1])

    def test_user_id_validation(self):
        vals=[('1',1),('48628349957132247',1),('9'*20,1),('9'*21,0),('0',0),('012',0),('',0),('12a',0),('-1',0)]
        out=self.harness(*[x for v,_ in vals for x in ('uid',v)])
        self.assertEqual([o['value'] for o in out],[e for _,e in vals])


    def test_gog_modules_never_log(self):
        """Static guard (§8): stage-1 GOG modules have no output channel at all; callers report constant codes only."""
        import re
        for name in ('gog_auth.c','gog_library.c','gog_manifest.c'):
            text=(ROOT/'src'/name).read_text()
            self.assertIn('SPDX-License-Identifier: GPL-3.0-or-later',text.splitlines()[0])
            calls=re.findall(r'\b(printf|fprintf|puts|fputs|perror|syslog|diag_[a-z_]+|klog[a-z_]*)\s*\(',text)
            self.assertEqual(calls,[],name)


if __name__=='__main__':unittest.main()
