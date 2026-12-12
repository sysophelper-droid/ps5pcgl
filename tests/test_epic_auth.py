"""Epic OAuth (src/epic_auth.c): device code (QR) login with the Switch client, exchange to launcherAppClient2,
authorization-code fallback, refresh, verify, kill session and the AES-256-GCM token store. The protocol runs
against a local fake TLS account service (throwaway CA + leaf for account-public-service-prod03.ol.epicgames.com,
injected as test-only trust; connections are redirected to 127.0.0.1 while SNI and hostname verification keep the
real name). The C runs in an ASan/UBSan harness; the managed memory counter must return to 0 after every op."""
import base64
import calendar
import json
import os
from pathlib import Path
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.parse

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps  # noqa: E402

SOURCES=['epic_auth.c','steam_transport.c','steam_wire.c','memory_budget.c','net_platform.c','tls_platform.c',
         'private_store.c','session_store.c','settings_platform.c','contract_json.c']
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
HOST='account-public-service-prod03.ol.epicgames.com'
OK,PENDING,SLOW_DOWN=0,1,2
ERROR,CANCELLED,CERTIFICATE,TIMEOUT,PROTOCOL,LIMIT=-1,-2,-3,-5,-6,-7
E_INPUT,E_RESPONSE,E_REJECTED,E_EXPIRED,E_DENIED,E_THROTTLED,E_CORRECTIVE,E_SERVER=-20,-21,-22,-23,-24,-25,-26,-27
ST_CLIENT,ST_DEVICE,ST_POLL,ST_EXCHANGE,ST_LAUNCHER,ST_REFRESH,ST_VERIFY,ST_LOGOUT,ST_CODE=range(1,10)
LAUNCHER_ID,LAUNCHER_SECRET='34a02cf8f4414e29b15921876da36f9a','daafbccc737745039dffe53d94fc76cf'
SWITCH_ID,SWITCH_SECRET='98f7e42c2e3a4f86a74eb43fbb41ed39','0a2449a2-001a-451e-afec-3e812901c4d7'
BASIC_LAUNCHER='basic '+base64.b64encode((LAUNCHER_ID+':'+LAUNCHER_SECRET).encode()).decode()
BASIC_SWITCH='basic '+base64.b64encode((SWITCH_ID+':'+SWITCH_SECRET).encode()).decode()
UA='UELauncher/11.0.1-14907503+++Portal+Release-Live Windows/10.0.19041.1.256.64bit'
ACC='0123456789abcdef0123456789abcdef'
OTHER='fedcba9876543210fedcba9876543210'
EXP_ISO,REXP_ISO='2026-10-26T14:00:00.000Z','2026-11-25T12:00:00.000Z'
EXP,REXP=calendar.timegm((2026,10,26,14,0,0)),calendar.timegm((2026,11,25,12,0,0))
CODE='a'*8+'0123456789abcdef'+'b'*8
EXCH='9f8e7d6c5b4a39281706f5e4d3c2b1a0'
NOW=1793000000


def iso(ts):return time.strftime('%Y-%m-%dT%H:%M:%S.000Z',time.gmtime(ts))


def token_body(access='eg1~ACCESS.tok-en_1',refresh='eg1~REFRESH.tok_2',account=ACC,client=LAUNCHER_ID,name='Gracz Testowy',**over):
    b={'access_token':access,'expires_in':7200,'expires_at':EXP_ISO,'token_type':'bearer','refresh_token':refresh,'refresh_expires':2592000,
       'refresh_expires_at':REXP_ISO,'account_id':account,'client_id':client,'internal_client':True,'client_service':'launcher',
       'displayName':name,'app':'launcher','in_app_id':account,'device_id':'d'*32}
    b.update(over);return {k:v for k,v in b.items() if v is not Ellipsis}


def error_body(code,status_message='err',numeric=18031,**over):
    b={'errorCode':code,'errorMessage':status_message,'messageVars':[],'numericErrorCode':numeric,'originatingService':'com.epicgames.account.public','intent':'prod'}
    b.update(over);return b


def device_body(**over):
    b={'user_code':'ABCD1234','device_code':'dc_0123-abc.XYZ~','verification_uri':'https://www.epicgames.com/activate',
       'verification_uri_complete':'https://www.epicgames.com/activate?userCode=ABCD1234','prompt':'login','expires_in':600,'interval':1,'client_id':SWITCH_ID}
    b.update(over);return {k:v for k,v in b.items() if v is not Ellipsis}


def response(status=200,body=b'',headers=(),length=True,reason='OK'):
    if isinstance(body,(dict,list)):body=json.dumps(body).encode()
    h=['HTTP/1.1 %d %s'%(status,reason),'Content-Type: application/json']+list(headers)
    if length:h.append('Content-Length: %d'%len(body))
    return ('\r\n'.join(h)+'\r\n\r\n').encode()+body


def reply(status=200,body=b'',headers=(),length=True):
    data=response(status,body,headers,length);return lambda tls,req:tls.sendall(data)


def read_request(tls):
    data=b''
    while b'\r\n\r\n' not in data:
        part=tls.recv(1)
        if not part:raise OSError('EOF')
        data+=part
        if len(data)>65536:raise OSError('request too long')
    head,_,body=data.partition(b'\r\n\r\n');length=0
    for line in head.split(b'\r\n')[1:]:
        k,_,v=line.partition(b':')
        if k.strip().lower()==b'content-length':length=int(v.strip())
    while len(body)<length:
        part=tls.recv(length-len(body))
        if not part:raise OSError('EOF')
        body+=part
    return head,body


class Request:
    def __init__(self,head,body):
        lines=head.decode().split('\r\n');self.method,self.target,_=lines[0].split(' ');self.body=body.decode()
        self.path,_,self.query=self.target.partition('?');self.headers={}
        for line in lines[1:]:
            k,_,v=line.partition(':');self.headers[k.strip().lower()]=v.strip()
        self.raw=head+b'\r\n\r\n'+body

    def form(self):return dict(urllib.parse.parse_qsl(self.body,keep_blank_values=True,strict_parsing=True))


class FakeEpic:
    """Sequential TLS connections on 127.0.0.1; each uses the next handler(tls, request) and is then closed."""
    def __init__(self,certs,handlers,leaf='leaf'):
        self.sock=socket.socket();self.sock.bind(('127.0.0.1',0));self.sock.listen(8);self.sock.settimeout(0.2)
        self.port=self.sock.getsockname()[1];self.requests=[];self.sni=[];self.errors=[];self.handlers=list(handlers);self.stop=False;self.accepted=0
        self.ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);self.ctx.load_cert_chain(certs/(leaf+'.pem'),certs/(leaf+'.key'))
        self.ctx.sni_callback=lambda s,name,c:self.sni.append(name)
        self.thread=threading.Thread(target=self.run,daemon=True);self.thread.start()

    def run(self):
        while self.handlers and not self.stop:
            try:conn,_=self.sock.accept()
            except socket.timeout:continue
            except OSError:return
            self.accepted+=1;handler=self.handlers.pop(0)
            try:
                conn.settimeout(5)
                with conn,self.ctx.wrap_socket(conn,server_side=True) as tls:
                    head,body=read_request(tls);req=Request(head,body);self.requests.append(req);handler(tls,req)
            except (OSError,ssl.SSLError):pass
            except Exception as e:self.errors.append(e)

    def close(self):
        self.stop=True;self.thread.join(8);self.sock.close();assert not self.thread.is_alive();assert not self.errors,self.errors


def make_certs(work):
    openssl=shutil.which('openssl') or '/usr/bin/openssl'
    def run(*a):subprocess.run([openssl,*a],check=True,capture_output=True,cwd=work)
    run('ecparam','-name','prime256v1','-genkey','-noout','-out','ca.key')
    (work/'ca.ext').write_text('basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n')
    run('req','-new','-key','ca.key','-subj','/CN=PS5Steam Epic test CA','-out','ca.csr')
    run('x509','-req','-in','ca.csr','-signkey','ca.key','-days','30','-sha256','-extfile','ca.ext','-out','ca.pem')
    for name,sans in [('leaf','DNS:'+HOST),('wrong','DNS:www.example.org,DNS:epicgames.com')]:
        run('ecparam','-name','prime256v1','-genkey','-noout','-out',name+'.key')
        (work/(name+'.ext')).write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName='+sans+'\n')
        run('req','-new','-key',name+'.key','-subj','/CN='+sans.split(',')[0][4:],'-out',name+'.csr')
        run('x509','-req','-in',name+'.csr','-CA','ca.pem','-CAkey','ca.key','-set_serial',str(2000+len(name)),'-days','30','-sha256','-extfile',name+'.ext','-out',name+'.pem')


class EpicAuthTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();work=cls.work=Path(cls.tmp.name);source,archive=network_deps.build(host=True)
        cls.certs=work/'certs';cls.certs.mkdir();make_certs(cls.certs)
        trust=work/'trust.c'  # throwaway test CA only, compiled into this temporary harness
        trust.write_text('#include <stddef.h>\nstatic const unsigned char pem[]='+json.dumps((cls.certs/'ca.pem').read_text())+';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        cls.exe=work/'epic_auth_asan'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=undefined',
                        '-DSTEAM_TRANSPORT_TEST=1','-DEPIC_AUTH_TEST=1','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(trust),str(ROOT/'tests/epic_auth_harness.c'),*[str(ROOT/'src'/f) for f in SOURCES],str(archive),'-o',str(cls.exe)],check=True)

    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()

    def harness(self,*ops,server=None,port=None,raw=False):
        if server or port:ops=('connect',str(server.port if server else port),*ops)
        r=subprocess.run([str(self.exe),*map(str,ops)],capture_output=True,text=True,env=ENV,timeout=120)
        if server:server.close()
        self.assertEqual(r.returncode,0,r.stdout+r.stderr[-6000:])
        self.assertEqual(r.stderr,'')  # the module never prints (no secrets in any output channel)
        lines=[json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1],{'memory_current':0})
        for line in lines[:-1]:
            if 'mem' in line:self.assertEqual((line['mem'],line['residue']),(0,0),line)  # released response buffers fully wiped
        out=[x for x in lines[:-1] if x['op'] not in ('connect','cancel','reset','cancelafter','nullcancel','deadline','second','now','settoken',
                                                     'setdevice','deviceexpire','setrexp','setexp')]
        return out

    def server(self,*handlers,leaf='leaf'):return FakeEpic(self.certs,handlers,leaf)

    def closed_port(self):
        s=socket.socket();s.bind(('127.0.0.1',0));port=s.getsockname()[1];s.close();return port

    def launcher(self,access='eg1~OLD',refresh='eg1~OLDREFRESH',account=ACC,name=None):
        ops=['settoken','tok',access,refresh,account,0]
        return ops+(['name='+name] if name else [])

    def switch(self,access='sw~ACCESS',account=ACC):return ['settoken','sw',access,'-',account,1]

    def assert_common(self,req,method,path,auth):
        self.assertEqual((req.method,req.path),(method,path))
        self.assertEqual((req.headers['host'],req.headers['user-agent'],req.headers['accept'],req.headers['connection'],req.headers['authorization']),
                         (HOST,UA,'application/json','close',auth))

    # ---- device code flow ----
    def test_device_flow_end_to_end_with_pending_slow_down_and_launcher_exchange(self):
        server=self.server(reply(200,{'access_token':'cc~CLIENT','expires_in':14400,'token_type':'bearer','client_id':SWITCH_ID}),
                           reply(200,device_body()),
                           reply(400,error_body('errors.com.epicgames.account.oauth.authorization_pending')),
                           reply(400,{'error':'authorization_pending','error_description':'x'}),
                           reply(400,error_body('errors.com.epicgames.account.oauth.slow_down')),
                           reply(200,token_body(access='sw~ACCESS',refresh='sw~REFRESH',client=SWITCH_ID)),
                           reply(200,{'expiresInSeconds':300,'code':EXCH,'creatingClientId':SWITCH_ID}),
                           reply(200,token_body()),
                           reply(204,b''))
        out=self.harness('now',NOW,'second',10,'start','wait','tolauncher',server=server)
        start,wait,conv=out
        self.assertEqual((start['rc'],start['stage'],start['http']),(OK,ST_DEVICE,200))
        self.assertEqual((start['device_code'],start['user_code'],start['uri'],start['expires_in'],start['interval'],start['window']),
                         ('dc_0123-abc.XYZ~','ABCD1234','https://www.epicgames.com/activate',600,1,6000))
        self.assertEqual(start['qr'],'https://www.epicgames.com/activate?userCode=ABCD1234')
        self.assertEqual((wait['rc'],wait['interval'],wait['stage']),(OK,6,ST_POLL))
        self.assertGreaterEqual(wait['elapsed'],10+10+60)
        self.assertEqual(wait['token'],{'client':1,'exp':EXP,'rexp':REXP,'access':'sw~ACCESS','refresh':'sw~REFRESH','account':ACC,'name':'Gracz Testowy'})
        self.assertEqual((conv['rc'],conv['sw_wiped'],conv['stage']),(OK,1,ST_LAUNCHER))
        self.assertEqual(conv['token'],{'client':0,'exp':EXP,'rexp':REXP,'access':'eg1~ACCESS.tok-en_1','refresh':'eg1~REFRESH.tok_2','account':ACC,'name':'Gracz Testowy'})
        r=server.requests;self.assertEqual(len(r),9);self.assertEqual(server.sni,[HOST]*9)
        self.assert_common(r[0],'POST','/account/api/oauth/token',BASIC_SWITCH)
        self.assertEqual((r[0].headers['content-type'],r[0].form()),('application/x-www-form-urlencoded',{'grant_type':'client_credentials'}))
        self.assert_common(r[1],'POST','/account/api/oauth/deviceAuthorization','bearer cc~CLIENT')
        self.assertEqual((r[1].query,r[1].form()),('prompt=login',{'prompt':'login'}))
        for q in r[2:6]:
            self.assert_common(q,'POST','/account/api/oauth/token',BASIC_SWITCH)
            self.assertEqual(q.form(),{'grant_type':'device_code','device_code':'dc_0123-abc.XYZ~'})
        self.assertIn(b'device_code=dc_0123-abc.XYZ~',r[2].raw)
        self.assert_common(r[6],'GET','/account/api/oauth/exchange','bearer sw~ACCESS');self.assertEqual(r[6].body,'')
        self.assert_common(r[7],'POST','/account/api/oauth/token',BASIC_LAUNCHER)
        self.assertEqual(r[7].form(),{'grant_type':'exchange_code','exchange_code':EXCH,'token_type':'eg1'})
        self.assert_common(r[8],'DELETE','/account/api/oauth/sessions/kill/sw~ACCESS','bearer sw~ACCESS')

    def test_start_rejects_invalid_device_authorizations(self):
        cc=lambda:reply(200,{'access_token':'cc~CLIENT'})
        bad=[device_body(device_code=Ellipsis),device_body(device_code='has space'),device_body(device_code='x'*257),device_body(user_code=Ellipsis),
             device_body(user_code='AB-CD'),device_body(user_code='A'*33),device_body(verification_uri='http://www.epicgames.com/activate'),
             device_body(verification_uri='https://www.epicgames.com.evil.org/activate'),device_body(verification_uri='https://evil.org/?x=epicgames.com'),
             device_body(verification_uri='https://u@www.epicgames.com/activate'),device_body(verification_uri='https://www.epicgames.com:444/activate'),
             device_body(verification_uri='https://www.epicgames.com/a b'),device_body(expires_in=0),device_body(expires_in=3601),device_body(expires_in='600'),
             device_body(expires_in=Ellipsis),device_body(interval=0),device_body(interval=61),device_body(interval=1.5),[],'nope']
        handlers=[h for b in bad for h in (cc(),reply(200,b if not isinstance(b,str) else b.encode()))]
        out=self.harness(*['start']*len(bad),server=self.server(*handlers))
        self.assertEqual([(o['rc'],o['stage'],o['wiped']) for o in out],[(E_RESPONSE,ST_DEVICE,1)]*len(bad))

    def test_start_defaults_and_qr_fallback(self):
        server=self.server(reply(200,{'access_token':'cc~CLIENT'}),reply(200,device_body(interval=Ellipsis,verification_uri_complete='https://evil.example/activate')),
                           reply(200,{'access_token':'cc~CLIENT'}),reply(200,device_body(verification_uri_complete=Ellipsis,verification_uri='https://epicgames.com/activate',user_code='QW3RTY')))
        a,b=self.harness('second',10,'start','start',server=server)
        self.assertEqual((a['rc'],a['interval'],a['complete'],a['qr']),(OK,5,'','https://www.epicgames.com/activate?userCode=ABCD1234'))
        self.assertEqual((b['rc'],b['qr']),(OK,'https://epicgames.com/activate?userCode=QW3RTY'))

    def test_qr_url_validation_and_capacity(self):
        out=self.harness('setdevice','https://www.epicgames.com/activate','https://www.epicgames.com/activate?userCode=ABCDEFGH','ABCDEFGH','qr',
                         'setdevice','https://www.epicgames.com/activate?x=1','-','ABCD','qr',
                         'setdevice','https://www.epicgames.com/activate','-','AB CD','qr',
                         'setdevice','ftp://www.epicgames.com/activate','-','ABCD','qr',
                         'setdevice','https://www.epicgames.com/'+'a'*490,'-','ABCDEFGHIJKL','qr')
        self.assertEqual([(o['small'],o['rc'],o['url']) for o in out],
                         [(-1,52,'https://www.epicgames.com/activate?userCode=ABCDEFGH'),(-1,-1,''),(-1,-1,''),(-1,-1,''),(-1,-1,'')])
        self.assertTrue(all(o['cleared'] for o in out))

    def test_client_credentials_failures_stop_before_device_authorization(self):
        server=self.server(reply(401,error_body('errors.com.epicgames.account.invalid_client_credentials',numeric=1015)),reply(503,b'down'),
                           reply(200,{'access_token':'has space'}),reply(200,b'{"access_token":"cc"} trailing'))
        out=self.harness('start','start','start','start',server=server)
        self.assertEqual([(o['rc'],o['stage'],o['http'],o['numeric']) for o in out],
                         [(E_REJECTED,ST_CLIENT,401,1015),(E_SERVER,ST_CLIENT,503,0),(E_RESPONSE,ST_CLIENT,200,0),(E_RESPONSE,ST_CLIENT,200,0)])
        self.assertEqual(len(server.requests),4)

    def device_ops(self,interval=1):
        return [reply(200,{'access_token':'cc~CLIENT'}),reply(200,device_body(interval=interval))]

    def test_poll_maps_every_server_answer(self):
        answers=[(400,error_body('errors.com.epicgames.account.oauth.authorization_pending'),(),PENDING,1),
                 (400,{'error':'slow_down'},(),SLOW_DOWN,6),
                 (400,error_body('errors.com.epicgames.account.oauth.slow_down'),(),SLOW_DOWN,11),
                 (429,error_body('errors.com.epicgames.common.throttled',messageVars=['30']),(),SLOW_DOWN,30),
                 (429,error_body('errors.com.epicgames.common.throttled'),('Retry-After: 45',),SLOW_DOWN,45),
                 (400,error_body('errors.com.epicgames.account.oauth.slow_down'),(),SLOW_DOWN,50),
                 (400,error_body('errors.com.epicgames.account.oauth.slow_down'),(),SLOW_DOWN,55),
                 (400,error_body('errors.com.epicgames.account.oauth.slow_down'),(),SLOW_DOWN,60),
                 (400,error_body('errors.com.epicgames.account.oauth.slow_down'),(),SLOW_DOWN,60),
                 (400,{'error':'expired_token'},(),E_EXPIRED,60),
                 (400,error_body('errors.com.epicgames.account.oauth.device_code_expired'),(),E_EXPIRED,60),
                 (404,error_body('errors.com.epicgames.account.oauth.device_code_not_found'),(),E_EXPIRED,60),
                 (400,error_body('errors.com.epicgames.account.oauth.access_denied'),(),E_DENIED,60),
                 (400,{'error':'access_denied'},(),E_DENIED,60),
                 (400,error_body('errors.com.epicgames.account.invalid_grant'),(),E_REJECTED,60),
                 (500,b'',(),E_SERVER,60),(302,b'',(),E_RESPONSE,60),
                 (200,token_body(account=Ellipsis,client=SWITCH_ID),(),E_RESPONSE,60),
                 (200,token_body(client=LAUNCHER_ID),(),E_RESPONSE,60),
                 (200,token_body(token_type='mac',client=SWITCH_ID),(),E_RESPONSE,60),
                 (200,token_body(expires_at='tomorrow',client=SWITCH_ID),(),E_RESPONSE,60),
                 (200,token_body(account='0123456789ABCDEF0123456789ABCDEF',client=SWITCH_ID),(),E_RESPONSE,60),
                 (200,token_body(refresh=Ellipsis,refresh_expires=Ellipsis,refresh_expires_at=Ellipsis,expires_at=Ellipsis,name=Ellipsis,client=Ellipsis),(),OK,60)]
        server=self.server(*self.device_ops(),*[reply(s,b,h) for s,b,h,_,_ in answers])
        out=self.harness('now',NOW,'second',10,'start',*['poll']*len(answers),server=server)
        polls=out[1:]
        self.assertEqual([(o['rc'],o['interval']) for o in polls],[(rc,iv) for _,_,_,rc,iv in answers])
        self.assertEqual([o['retry_after'] for o in polls[3:5]],[30,45])
        self.assertEqual(polls[14]['numeric'],18031)
        self.assertEqual(polls[-1]['token'],{'client':1,'exp':NOW+7200,'rexp':0,'access':'eg1~ACCESS.tok-en_1','refresh':'','account':ACC,'name':''})
        self.assertTrue(all(o['token']['access']=='' for o in polls[:-1]))

    def test_local_expiry_never_polls(self):
        server=self.server(*self.device_ops())
        out=self.harness('second',10,'start','deviceexpire','poll','wait',server=server)
        self.assertEqual([(o['rc'],o['stage']) for o in out[1:]],[(E_EXPIRED,ST_POLL)]*2);self.assertEqual(len(server.requests),2)
        self.assertEqual(self.harness('poll',port=self.closed_port())[0]['rc'],E_INPUT)  # no device code at all

    def test_wait_tolerates_three_transient_failures(self):
        server=self.server(*self.device_ops(),reply(502,b''),lambda t,r:None,reply(200,b'garbage'),reply(200,token_body(client=SWITCH_ID)))
        o=self.harness('second',10,'start','wait',server=server)[1]
        self.assertEqual((o['rc'],o['token']['account']),(OK,ACC));self.assertEqual(len(server.requests),6)

    def test_wait_gives_up_after_four_transient_failures_and_on_terminal_errors(self):
        server=self.server(*self.device_ops(),*[reply(500,b'')]*4,*self.device_ops(),reply(400,{'error':'authorization_pending'}),reply(400,{'error':'access_denied'}))
        out=self.harness('second',10,'start','wait','start','wait',server=server)
        self.assertEqual([o['rc'] for o in out],[OK,E_SERVER,OK,E_DENIED]);self.assertEqual(len(server.requests),10)

    def test_wait_reaches_device_expiry(self):
        server=self.server(reply(200,{'access_token':'cc'}),reply(200,device_body(expires_in=3,interval=1)),*[reply(400,{'error':'authorization_pending'})]*3)
        o=self.harness('second',20,'start','wait',server=server)[1]
        self.assertEqual(o['rc'],E_EXPIRED);self.assertGreaterEqual(o['elapsed'],55);self.assertLess(o['elapsed'],2000)
        self.assertLessEqual(len(server.requests),2+4)

    def test_wait_honours_cancel_and_call_deadline(self):
        pend=lambda:reply(400,{'error':'authorization_pending'})
        server=self.server(*self.device_ops(interval=30),pend(),*self.device_ops(interval=30),pend())
        out=self.harness('second',100,'start','cancelafter',300,'wait','reset','start','deadline',400,'wait',server=server)
        self.assertEqual([o['rc'] for o in out],[OK,CANCELLED,OK,TIMEOUT])
        self.assertLess(out[1]['elapsed'],1500);self.assertLess(out[3]['elapsed'],1500)
        stall=lambda t,r:time.sleep(3)
        server=self.server(*self.device_ops(),stall)
        out=self.harness('second',10,'start','cancelafter',200,'poll',server=server)
        self.assertEqual(out[1]['rc'],CANCELLED);self.assertLess(out[1]['elapsed'],2000)

    # ---- exchange / launcher ----
    def test_exchange_code_validation(self):
        server=self.server(reply(200,{'code':EXCH}),reply(200,{'code':'bad code'}),reply(200,{'code':'x'*129}),reply(200,{'expiresInSeconds':300}),
                           reply(401,error_body('errors.com.epicgames.authentication.token_verification_failed',numeric=1014)))
        out=self.harness(*self.launcher(),*['exchange','tok']*5,server=server)
        self.assertEqual([(o['rc'],o['code'],o['zeroed'],o['stage']) for o in out],
                         [(OK,EXCH,1,ST_EXCHANGE),(E_RESPONSE,'',1,ST_EXCHANGE),(E_RESPONSE,'',1,ST_EXCHANGE),(E_RESPONSE,'',1,ST_EXCHANGE),(E_REJECTED,'',1,ST_EXCHANGE)])
        self.assertEqual(out[4]['numeric'],1014);self.assertEqual(server.requests[0].headers['authorization'],'bearer eg1~OLD')
        self.assertEqual(self.harness('settoken','tok','-','-','-',0,'exchange','tok',port=self.closed_port())[0]['rc'],E_INPUT)

    def test_device_to_launcher_rejects_foreign_account_and_keeps_switch_token(self):
        server=self.server(reply(200,{'code':EXCH}),reply(200,token_body(account=OTHER)),
                           reply(200,{'code':EXCH}),reply(400,error_body('errors.com.epicgames.account.oauth.exchange_code_not_found')),
                           reply(200,{'code':EXCH}),reply(200,token_body()),reply(500,b''))
        out=self.harness(*self.switch(),'tolauncher','tolauncher','tolauncher',server=server)
        self.assertEqual([(o['rc'],o['sw_wiped']) for o in out],[(E_RESPONSE,0),(E_REJECTED,0),(OK,1)])
        self.assertEqual(out[0]['token']['access'],'');self.assertEqual(out[2]['token']['account'],ACC)
        self.assertEqual((out[2]['stage'],out[2]['http']),(ST_LAUNCHER,200))  # failed kill of the Switch session is best effort
        self.assertEqual([r.method for r in server.requests],['GET','POST','GET','POST','GET','POST','DELETE'])
        out=self.harness(*self.launcher(),'settoken','sw','sw~A','-','-',1,'tolauncher','settoken','sw','sw~A','-',ACC,0,'tolauncher',port=self.closed_port())
        self.assertEqual([o['rc'] for o in out],[E_INPUT,E_INPUT])

    def test_exchange_login_requires_refresh_token_and_account(self):
        server=self.server(reply(200,token_body(refresh=Ellipsis)),reply(200,token_body(account=Ellipsis)),reply(200,token_body(client=SWITCH_ID)),
                           reply(200,token_body(name='a\u0001b')),reply(200,token_body(name='x'*129)),reply(200,token_body(name='Zoë 名前')))
        out=self.harness(*['exlogin',EXCH]*6,server=server)
        self.assertEqual([o['rc'] for o in out],[E_RESPONSE]*3+[OK]*3)
        self.assertEqual([o['token']['name'] for o in out[3:]],['','','Zoë 名前'])
        out=self.harness('exlogin','bad code','exlogin','','exlogin','x'*129,port=self.closed_port())
        self.assertEqual([o['rc'] for o in out],[E_INPUT]*3)

    def test_real_size_launcher_token_is_accepted_and_stored(self):
        """Console 2026-10-26: the eg1 launcher access token was 4355 B (limit was 4096) -> E_RESPONSE after a good QR login."""
        big='eg1~'+'A'*4351;huge='eg1~'+'B'*8189
        server=self.server(reply(200,token_body(access=big,refresh='eg1~'+'R'*1061)),reply(200,token_body(access=huge)))
        out=self.harness(*['exlogin',EXCH]*2,server=server)
        self.assertEqual([o['rc'] for o in out],[OK,E_RESPONSE])

    # ---- authorization code fallback ----
    def test_code_normalization(self):
        cases=[(CODE,0,CODE),(CODE.upper(),0,CODE),('  "'+CODE+'"\r\n',0,CODE),(CODE[:-1],-1,''),(CODE+'0',-1,''),(CODE[:-1]+'g',-1,''),
               (CODE[:16]+' '+CODE[16:31],-1,''),('',-1,''),('x'*300,-1,'')]
        out=self.harness(*[x for c,_,_ in cases for x in ('normalize',c)])
        self.assertEqual([(o['rc'],o['code'],o['zeroed']) for o in out],[(rc,code,1) for _,rc,code in cases])

    def test_code_login_request_and_corrective_action(self):
        cont='https://www.epicgames.com/id/login/corrective?code=abc'
        server=self.server(reply(200,token_body()),
                           reply(400,error_body('errors.com.epicgames.oauth.corrective_action_required',correctiveAction='PRIVACY_POLICY_ACCEPTANCE',continuationUrl=cont,continuation='x')),
                           reply(400,error_body('errors.com.epicgames.oauth.corrective_action_required',continuationUrl='https://evil.example/x')),
                           reply(400,error_body('errors.com.epicgames.account.oauth.authorization_code_not_found',numeric=18059)))
        out=self.harness('now',NOW,*['codelogin',' '+CODE.upper()+' ']*4,server=server)
        self.assertEqual([(o['rc'],o['stage'],o['continuation']) for o in out],[(OK,ST_CODE,''),(E_CORRECTIVE,ST_CODE,cont),(E_CORRECTIVE,ST_CODE,''),(E_REJECTED,ST_CODE,'')])
        self.assertEqual(out[0]['token']['refresh'],'eg1~REFRESH.tok_2');self.assertEqual(out[3]['numeric'],18059)
        self.assert_common(server.requests[0],'POST','/account/api/oauth/token',BASIC_LAUNCHER)
        self.assertEqual(server.requests[0].form(),{'grant_type':'authorization_code','code':CODE,'token_type':'eg1'})
        self.assertEqual(self.harness('codelogin','not-a-code',port=self.closed_port())[0]['rc'],E_INPUT)

    def test_code_url_points_at_launcher_client_redirect(self):
        url=self.harness('codeurl')[0]['url']
        p=urllib.parse.urlparse(url);q=urllib.parse.parse_qs(p.query)
        self.assertEqual((p.scheme,p.netloc,p.path),('https','www.epicgames.com','/id/login'))
        self.assertEqual(q['redirectUrl'],['https://www.epicgames.com/id/api/redirect?clientId=%s&responseType=code'%LAUNCHER_ID])

    # ---- refresh / verify / logout ----
    def test_refresh_replaces_token_only_on_success(self):
        server=self.server(reply(200,token_body(access='eg1~NEW',refresh='eg1~NEWR',name=Ellipsis)),
                           reply(200,token_body(account=OTHER)),
                           reply(400,error_body('errors.com.epicgames.account.auth_token.invalid_refresh_token',numeric=18036)),
                           reply(429,error_body('errors.com.epicgames.common.throttled',messageVars=['999'])),
                           reply(503,b'',('Retry-After: 7',)))
        out=self.harness('now',NOW,*self.launcher(name='Stary'),'refresh','refresh','refresh','refresh','refresh',server=server)
        self.assertEqual([(o['rc'],o['stage']) for o in out],[(OK,ST_REFRESH),(E_RESPONSE,ST_REFRESH),(E_REJECTED,ST_REFRESH),(E_THROTTLED,ST_REFRESH),(E_SERVER,ST_REFRESH)])
        self.assertEqual(out[0]['token'],{'client':0,'exp':EXP,'rexp':REXP,'access':'eg1~NEW','refresh':'eg1~NEWR','account':ACC,'name':'Stary'})
        self.assertTrue(all(o['token']['access']=='eg1~NEW' for o in out[1:]))
        self.assertEqual((out[2]['numeric'],out[3]['retry_after']),(18036,60))
        self.assertEqual(server.requests[0].form(),{'grant_type':'refresh_token','refresh_token':'eg1~OLDREFRESH','token_type':'eg1'})
        self.assertEqual(server.requests[0].headers['authorization'],BASIC_LAUNCHER)
        out=self.harness('settoken','tok','a','-',ACC,0,'refresh','settoken','tok','a','r',ACC,1,'refresh','settoken','tok','a','r','XYZ',0,'refresh',port=self.closed_port())
        self.assertEqual([o['rc'] for o in out],[E_INPUT]*3)

    def test_refresh_adopts_account_when_unknown(self):
        server=self.server(reply(200,token_body()))
        o=self.harness('settoken','tok','-','eg1~R','-',0,'refresh',server=server)[0]
        self.assertEqual((o['rc'],o['token']['account']),(OK,ACC))

    def test_verify(self):
        v=lambda **o:{**{'token':'eg1~OLD','session_id':'s'*32,'token_type':'bearer','client_id':LAUNCHER_ID,'internal_client':True,'client_service':'launcher',
                         'account_id':ACC,'expires_in':3600,'expires_at':'2026-10-26T15:00:00.000Z','auth_method':'exchange_code','display_name':'Nowy','app':'launcher'},**o}
        v=lambda f=v,**o:{k:x for k,x in f(**o).items() if x is not Ellipsis}
        server=self.server(reply(200,v()),reply(200,v(account_id=OTHER)),reply(200,v(client_id=SWITCH_ID)),reply(200,v(expires_at='x')),
                           reply(401,error_body('errors.com.epicgames.authentication.token_verification_failed',numeric=1014)),reply(200,b'[]'),
                           reply(200,v(display_name=Ellipsis)))
        out=self.harness(*self.launcher(name='Stary'),*['verify','tok']*7,server=server)
        self.assertEqual([(o['rc'],o['stage']) for o in out],[(OK,ST_VERIFY),(E_RESPONSE,ST_VERIFY),(E_RESPONSE,ST_VERIFY),(E_RESPONSE,ST_VERIFY),(E_REJECTED,ST_VERIFY),(E_RESPONSE,ST_VERIFY),(OK,ST_VERIFY)])
        self.assertEqual((out[0]['token']['exp'],out[0]['token']['name'],out[6]['token']['name']),(calendar.timegm((2026,10,26,15,0,0)),'Nowy','Nowy'))
        self.assert_common(server.requests[0],'GET','/account/api/oauth/verify','bearer eg1~OLD')

    def test_logout_kills_session_and_treats_gone_as_success(self):
        token='eg1~a.b_c-d/e+f=g'
        server=self.server(reply(204,b'',length=False),reply(200,b''),reply(401,error_body('errors.com.epicgames.authentication.token_verification_failed')),
                           reply(404,b''),reply(500,b''),reply(403,error_body('errors.com.epicgames.common.missing_permission')))
        out=self.harness(*self.launcher(access=token),*['logout','tok']*6,server=server)
        self.assertEqual([(o['rc'],o['stage']) for o in out],[(OK,ST_LOGOUT)]*4+[(E_SERVER,ST_LOGOUT),(E_REJECTED,ST_LOGOUT)])
        self.assert_common(server.requests[0],'DELETE','/account/api/oauth/sessions/kill/eg1~a.b_c-d%2Fe%2Bf%3Dg','bearer '+token)
        self.assertEqual(self.harness('settoken','tok','-','r',ACC,0,'logout','tok',port=self.closed_port())[0]['rc'],E_INPUT)

    # ---- transport ----
    def test_transport_framings_limits_and_certificates(self):
        body=json.dumps({'code':EXCH}).encode();chunks=b''.join(b'%x\r\n%s\r\n'%(len(body[i:i+7]),body[i:i+7]) for i in range(0,len(body),7))+b'0\r\n\r\n'
        big=b'{"code":"'+b'a'*(64*1024)+b'"}'
        server=self.server(reply(200,chunks,['Transfer-Encoding: chunked'],length=False),reply(200,body,length=False),reply(200,big),reply(200,big,length=False),
                           lambda t,r:t.sendall(b'NOTHTTP\r\n\r\n'),reply(200,body,['Content-Length: 3']),reply(200,body+b'\0'),reply(200,b'{"code":"%s"} x'%EXCH.encode()))
        out=self.harness(*self.launcher(),*['exchange','tok']*8,server=server)
        self.assertEqual([o['rc'] for o in out],[OK,OK,LIMIT,LIMIT,PROTOCOL,PROTOCOL,E_RESPONSE,E_RESPONSE])
        server=self.server(lambda t,r:None,leaf='wrong')
        self.assertEqual(self.harness(*self.launcher(),'exchange','tok',server=server)[0]['rc'],CERTIFICATE);self.assertEqual(server.requests,[])
        out=self.harness(*self.launcher(),'cancel','exchange','tok','refresh','reset','deadline',1,'verify','tok',port=self.closed_port())
        self.assertEqual([o['rc'] for o in out],[CANCELLED,CANCELLED,TIMEOUT])
        server=self.server(reply(200,{'code':EXCH}))
        self.assertEqual(self.harness(*self.launcher(),'nullcancel','exchange','tok',server=server)[0]['rc'],OK)

    # ---- hardening regressions ----
    def test_partial_bodies_are_wiped_on_error_paths(self):
        secret=b'{"code":"SECRETSECRETSECRETSECRET'
        def truncated(t,r):t.sendall(response(200,b'',['Content-Length: 500'],length=False)+secret)
        def chunk_cut(t,r):t.sendall(response(200,b'',['Transfer-Encoding: chunked'],length=False)+b'%x\r\n%sXX'%(len(secret),secret))
        server=self.server(truncated,chunk_cut,reply(200,b'{"code":"'+b'S'*(70*1024)+b'"}',length=False))
        out=self.harness(*self.launcher(),*['exchange','tok']*3,server=server)
        self.assertEqual([o['rc'] for o in out[:2]],[ERROR,PROTOCOL]);self.assertEqual(out[2]['rc'],LIMIT)
        self.assertTrue(all(o['residue']==0 for o in out))

    def test_nul_escape_in_json_is_rejected(self):
        server=self.server(reply(200,b'{"code":"9f8e7d6c\\u00005b4a39281706f5e4d3c2b1a0"}'),
                           reply(200,json.dumps(token_body(access='eg1~A\u0000B')).encode()),
                           reply(200,json.dumps(token_body(refresh='eg1~R\u0000tail')).encode()))
        out=self.harness(*self.launcher(),'exchange','tok','exlogin',EXCH,'exlogin',EXCH,server=server)
        self.assertEqual([o['rc'] for o in out],[E_RESPONSE]*3);self.assertEqual(out[1]['token']['access'],'eg1~OLD')  # failed login leaves the token untouched

    def test_throttle_ignores_negative_message_vars(self):
        server=self.server(reply(429,error_body('errors.com.epicgames.common.throttled',messageVars=['-5'])),
                           reply(429,error_body('errors.com.epicgames.common.throttled',messageVars=['12abc'])),
                           reply(429,error_body('errors.com.epicgames.common.throttled'),('Retry-After: -3',)),
                           reply(429,error_body('errors.com.epicgames.common.throttled'),('Retry-After: 99999999999999999999999',)))
        out=self.harness(*self.launcher(),*['refresh']*4,server=server)
        self.assertEqual([(o['rc'],o['retry_after']) for o in out],[(E_THROTTLED,5),(E_THROTTLED,5),(E_THROTTLED,5),(E_THROTTLED,60)])

    def test_device_to_launcher_refuses_aliased_tokens(self):
        o=self.harness(*self.switch(),'tolauncherself',port=self.closed_port())[0]
        self.assertEqual((o['rc'],o['token']['access']),(E_INPUT,'sw~ACCESS'))

    def test_staleness_helpers_saturate(self):
        big,small=str(2**63-1),str(-2**63)
        out=self.harness(*self.launcher(),'setexp',NOW,'setrexp',NOW,'stale',big,1,'stale',small,-1,'stale',1,big,'usable',big,big,'usable',small,small)
        self.assertEqual([o['value'] for o in out],[1,0,1,0,1])

    # ---- token store ----
    def store(self):
        d=Path(tempfile.mkdtemp(dir=self.work));os.chmod(d,0o700);return d

    def test_store_round_trip_encrypts_and_logs_out(self):
        d=self.store();refresh='eg1~'+'R'*3000
        out=self.harness('load',d,*self.launcher(access='eg1~ACCESS-NOT-STORED',refresh=refresh,name='Zoë'),'setrexp',REXP,'save',d,'load',d,
                         'beginlogout',d,'load',d,'save',d,'clear',d,'load',d,'finish',d,'load',d)
        self.assertEqual([(o['op'],o['rc']) for o in out],[('load',1),('save',0),('load',0),('beginlogout',0),('load',2),('save',-1),('clear',0),('load',2),('finish',0),('load',1)])
        self.assertEqual(out[2]['token'],{'client':0,'exp':0,'rexp':REXP,'access':'','refresh':refresh,'account':ACC,'name':'Zoë'})
        self.assertTrue(out[0]['zeroed'] and out[4]['zeroed'])
        self.assertEqual(sorted(p.name for p in d.iterdir()),['epic-session.lock'])

    def test_store_file_is_private_and_opaque(self):
        d=self.store();self.harness(*self.launcher(refresh='eg1~SECRETREFRESH',name='Widoczny'),'save',d)
        f=d/'epic-session.bin';data=f.read_bytes()
        self.assertEqual((os.stat(f).st_mode&0o777,os.stat(d/'epic-session.key').st_mode&0o777),(0o600,0o600))
        self.assertEqual(data[:8],b'PS5EPIC1');self.assertEqual(data[44:64],bytes(20))
        for secret in (b'SECRETREFRESH',ACC.encode(),b'Widoczny',b'eg1~OLD'):self.assertNotIn(secret,data)
        self.assertEqual(len(data),64+16+32+len('Widoczny')+len('eg1~SECRETREFRESH'))
        for i in (0,9,12,20,30,50,64,len(data)-1):
            v=bytearray(data);v[i]^=1;f.write_bytes(bytes(v))
            o=self.harness('load',d)[0];self.assertEqual((o['rc'],o['zeroed']),(-1,1),i)
        for v in (data[:-1],data+b'\0',b''):
            f.write_bytes(v);self.assertEqual(self.harness('load',d)[0]['rc'],-1)
        f.write_bytes(data);self.assertEqual(self.harness('load',d)[0]['token']['refresh'],'eg1~SECRETREFRESH')
        (d/'epic-session.key').write_bytes(os.urandom(32));self.assertEqual(self.harness('load',d)[0]['rc'],-1)
        os.chmod(d,0o755);self.assertEqual(self.harness('load',d)[0]['rc'],-1);os.chmod(d,0o700)

    def test_store_rejects_unsuitable_tokens(self):
        d=self.store()
        out=self.harness(*self.switch(),'settoken','tok','a','r',ACC,1,'save',d,'settoken','tok','a','-',ACC,0,'save',d,'settoken','tok','a','r','XYZ',0,'save',d,
                         'settoken','tok','a','r w',ACC,0,'save',d,*self.launcher(),'setrexp',-5,'save',d,'save','relative/dir')
        self.assertEqual([o['rc'] for o in out],[-1]*6);self.assertFalse((d/'epic-session.bin').exists())

    # ---- pure helpers ----
    def test_time_parser(self):
        cases=[('1970-01-01T00:00:00Z',0),('2026-10-26T14:00:00.000Z',EXP),('2024-02-29T23:59:59.123456Z',calendar.timegm((2024,2,29,23,59,59))),
               ('2023-02-29T00:00:00Z',-1),('2026-13-01T00:00:00Z',-1),('2026-10-26 14:00:00Z',-1),('2026-10-26T14:00:00',-1),('2026-10-26T14:00:00+01:00',-1),
               ('2026-10-26T14:00:00.Z',-1),('2026-10-26T14:00:00.0000000000Z',-1),('1969-12-31T23:59:59Z',-1),('',-1),('2026-10-26T24:00:00Z',-1),
               ('2100-02-29T00:00:00Z',-1),('2000-02-29T00:00:00Z',calendar.timegm((2000,2,29,0,0,0)))]
        out=self.harness(*[x for s,_ in cases for x in ('time',s)])
        self.assertEqual([o['value'] for o in out],[v for _,v in cases])

    def test_staleness_helpers(self):
        out=self.harness('stale',NOW,0,*self.launcher(),'stale',NOW,0,'setexp',NOW+100,'stale',NOW,60,'stale',NOW,100,'usable',NOW,0,'setrexp',NOW+50,'usable',NOW,10,
                         'usable',NOW,50,'settoken','tok','a','-',ACC,0,'usable',NOW,0)
        self.assertEqual([o['value'] for o in out],[1,1,0,1,1,1,0,0])

    def test_source_has_no_logging_paths(self):
        src=(ROOT/'src/epic_auth.c').read_text()
        for word in ('printf(','fprintf','puts(','diag_','syslog'):
            self.assertNotIn(word,src.replace('snprintf(',''))


if __name__=='__main__':unittest.main()
