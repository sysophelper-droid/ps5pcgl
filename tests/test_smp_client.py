"""ShadowMountPlus local API client (src/smp_client.c) against a fake HTTP server."""
import errno
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import unittest

from tests.test_psfwd_tile import ENV,Server,build_services

ROOT=Path(__file__).resolve().parent.parent
TITLE='PPSA99231'
HOME='/data/homebrew'
ROW=dict(title_id=TITLE,path=f'{HOME}/{TITLE}',managed=True,installed=True,source_available=True,source_type='folder',mounted=True,runtime_path=f'{HOME}/{TITLE}')
TOMBSTONE=dict(title_id=TITLE,path=f'{HOME}/{TITLE}',managed=False,installed=False,source_available=False,source_type='folder',mounted=False,runtime_path=f'{HOME}/{TITLE}')
ST=dict(REGISTERED=0,PENDING=1,SCAN_DEFERRED=2,UNCERTAIN=3,COLLISION=4,QUERY=5,TITLE=6,REFUSED=7,DONE=8)
STATE=dict(UNAVAILABLE=0,ABSENT=1,PENDING=2,READY=3,COLLISION=4)

def read_request(conn):
    data=b''
    while b'\r\n\r\n' not in data:
        part=conn.recv(4096)
        if not part:raise EOFError
        data+=part
    head,_,body=data.partition(b'\r\n\r\n')
    lines=head.decode().split('\r\n');headers={k.strip().lower():v.strip() for k,_,v in (l.partition(':') for l in lines[1:])}
    while len(body)<int(headers['content-length']):body+=conn.recv(4096)
    return lines[0],headers,body

class SmpClientTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.bin=Path(cls.tmp.name)/'services';build_services(cls.bin)
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def setUp(self):self.work=Path(tempfile.mkdtemp(dir=self.tmp.name))
    def tearDown(self):shutil.rmtree(self.work,ignore_errors=True)
    def run_bin(self,*args,port=None):
        env=dict(ENV)
        if port:env['WPF_PORT_10101']=str(port)
        out=subprocess.run([str(self.bin),*map(str,args),f'--homebrew={HOME}'],capture_output=True,env=env,timeout=60)
        self.assertEqual(out.returncode,0,out.stderr.decode(errors='replace'))
        r=json.loads(out.stdout);self.assertEqual(r['managed_end'],0);return r
    def api(self,replies,log):
        """Serve one request per entry of replies: (status line, headers, body) or a callable."""
        def handler(conn):
            line,headers,body=read_request(conn);log.append((line,headers,body))
            reply=replies[len(log)-1]
            if callable(reply):reply(conn);return
            payload=reply if isinstance(reply,bytes) else json.dumps(reply).encode()
            conn.sendall(b'HTTP/1.1 200 OK\r\nContent-Length: %d\r\nContent-Type: application/json\r\n\r\n'%len(payload)+payload)
        return Server(handler,len(replies))
    def parse(self,doc,title=TITLE):
        p=self.work/'games.json';p.write_bytes(doc if isinstance(doc,bytes) else json.dumps(doc).encode())
        return self.run_bin('smp-parse',p,title,HOME)

    def test_registration_state_semantics(self):
        cases=[([],'ABSENT'),([ROW],'READY'),([{**ROW,'installed':False}],'PENDING'),([{**ROW,'source_available':False}],'PENDING'),
               ([{**ROW,'source_type':'pkg'}],'PENDING'),([{**ROW,'path':'/user/app/x'}],'COLLISION'),([{**ROW,'managed':False}],'COLLISION'),
               ([TOMBSTONE],'ABSENT'),([TOMBSTONE,ROW],'READY'),([ROW,TOMBSTONE],'READY'),([ROW,{**ROW}],'COLLISION'),
               ([{**ROW,'title_id':'PPSA99232'}],'ABSENT'),([{**TOMBSTONE,'mounted':True}],'COLLISION')]
        for games,state in cases:
            with self.subTest(games=games,state=state):
                r=self.parse({'status':0,'games':games});self.assertEqual((r['rc'],r['state']),(0,STATE[state]))
        for doc in [{'status':1,'games':[]},{'games':[]},{'status':0},{'status':0,'games':{}},{'status':0,'games':[{**ROW,'title_id':'bad'}]},
                    {'status':0,'games':[{k:v for k,v in ROW.items() if k!='path'}]},{'status':0,'games':[{**ROW,'managed':'yes'}]},
                    {'status':0,'games':[{**ROW,'installed':None}]},{'status':0,'games':[{**ROW,'source_type':''}]},b'{"status":0,"games":[',b'']:
            with self.subTest(doc=doc):
                self.assertEqual(self.parse(doc)['rc'],-1)
        self.assertEqual(self.parse({'status':0,'games':[]},title='bad')['rc'],-1)

    def test_register_flow_never_submits_twice(self):
        log=[];srv=self.api([{'status':0,'games':[]},{'status':0},{'status':0}],log)
        r=self.run_bin('smp','register',TITLE,port=srv.port);srv.close()
        self.assertEqual((r['rc'],r['ok'],r['stage']),(0,1,ST['REGISTERED']))
        self.assertEqual([l[0] for l in log],['POST /api/v1/games HTTP/1.1','POST /api/v1/manual/add HTTP/1.1','POST /api/v1/scan HTTP/1.1'])
        line,headers,body=log[1]
        self.assertEqual(json.loads(body),{'path':f'{HOME}/{TITLE}'})
        self.assertEqual((headers['content-type'],headers['host'],headers['connection']),('application/json','127.0.0.1:10101','close'))
        self.assertEqual(log[0][2],b'{}')
        for games,stage in [([ROW],'REGISTERED'),([{**ROW,'installed':False}],'PENDING')]:
            log=[];srv=self.api([{'status':0,'games':games}],log)
            r=self.run_bin('smp','register',TITLE,port=srv.port);srv.close()
            self.assertEqual((r['rc'],r['stage'],len(log)),(0,ST[stage],1))
        log=[];srv=self.api([{'status':0,'games':[{**ROW,'path':'/user/app/PPSA99231'}]}],log)
        r=self.run_bin('smp','register',TITLE,port=srv.port);srv.close()
        self.assertEqual((r['rc'],r['errno'],r['stage']),(-1,errno.EEXIST,ST['COLLISION']))
        log=[];srv=self.api([{'status':0,'games':[]},{'status':16}],log)
        r=self.run_bin('smp','register',TITLE,port=srv.port);srv.close()
        self.assertEqual((r['rc'],r['stage'],r['code']),(-1,ST['REFUSED'],16))
        log=[];srv=self.api([{'status':0,'games':[]},{'status':0},{'status':5}],log)
        r=self.run_bin('smp','register',TITLE,port=srv.port);srv.close()
        self.assertEqual((r['rc'],r['ok'],r['stage']),(0,1,ST['SCAN_DEFERRED']))
        def silent(conn):pass
        log=[];srv=self.api([{'status':0,'games':[]},silent],log)
        r=self.run_bin('smp','register',TITLE,port=srv.port);srv.close()
        self.assertEqual((r['rc'],r['errno'],r['stage']),(-1,errno.ETIMEDOUT,ST['UNCERTAIN']))
        r=self.run_bin('smp','register',TITLE)
        self.assertEqual((r['rc'],r['stage']),(-1,ST['QUERY']))
        for title in ['PPSA00001','PPSA99587','bad','CUSA99231']:
            r=self.run_bin('smp','register',title);self.assertEqual((r['rc'],r['stage'],r['errno']),(-1,ST['TITLE'],errno.EINVAL),title)
        log=[];srv=self.api([{'status':0,'games':[]},{'status':0},{'status':0}],log)
        r=self.run_bin('smp','register','PPSA99995',port=srv.port);srv.close();self.assertEqual(r['rc'],0)

    def test_remove_and_uninstall_bodies(self):
        log=[];srv=self.api([{'status':0},{'status':0}],log)
        a=self.run_bin('smp','remove',TITLE,port=srv.port);b=self.run_bin('smp','uninstall',TITLE,port=srv.port);srv.close()
        self.assertEqual((a['rc'],a['stage'],b['rc'],b['stage']),(0,ST['DONE'],0,ST['DONE']))
        self.assertEqual([(l[0].split()[1],json.loads(l[2])) for l in log],[('/api/v1/manual/remove',{'path':f'{HOME}/{TITLE}'}),('/api/v1/games/uninstall',{'title_id':TITLE})])
        log=[];srv=self.api([{'status':2}],log)
        r=self.run_bin('smp','uninstall',TITLE,port=srv.port);srv.close()
        self.assertEqual((r['rc'],r['code'],r['ok']),(-1,2,0))

    def test_http_framing(self):
        def send(raw):
            def handler(conn):conn.sendall(raw)
            return handler
        ok=b'{"status":0,"games":[]}'
        framings=[(b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\n{"sta\r\n12;ext=1\r\ntus":0,"games":[]}\r\n0\r\n\r\n',0,ok),
                  (b'HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n'+ok,0,ok),
                  (b'HTTP/1.0 503 Busy\r\ncontent-length: 12\r\n\r\n{"status":16}',0,b'{"status":16'),
                  (b'HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\n'+ok,-1,None),
                  (b'HTTP/2 200 OK\r\n\r\n'+ok,-1,None),(b'garbage',-1,None),(b'HTTP/1.1 200 OK\r\nContent-Length: x\r\n\r\n',-1,None),
                  (b'HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n',-1,None),
                  (b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nZZ\r\n',-1,None),
                  (b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nab',-1,None),
                  (b'HTTP/1.1 200 OK\r\nContent-Length: 2000000\r\n\r\n',-1,None)]
        for raw,rc,body in framings:
            with self.subTest(raw=raw[:40]):
                log=[];srv=self.api([send(raw)],log)
                r=self.run_bin('smp-post','/api/v1/games','{}',port=srv.port);srv.close()
                self.assertEqual(r['rc'],rc,r)
                if body is not None:self.assertEqual(bytes.fromhex(r['body_hex']),body)
        big=b'HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n'+b' '*(1024*1024+5000)
        log=[];srv=self.api([send(big)],log)
        r=self.run_bin('smp-post','/api/v1/games','{}',port=srv.port);srv.close()
        self.assertEqual((r['rc'],r['errno']),(-1,errno.EFBIG))
        for route in ['api','/api/v1/games?x=1','/api v1','/'+'a'*200]:
            self.assertEqual(self.run_bin('smp-post',route,'{}')['errno'],errno.EINVAL,route)
        self.assertEqual(self.run_bin('smp-post','/api/v1/games','{}')['errno'],errno.ECONNREFUSED)

if __name__=='__main__':
    unittest.main()
