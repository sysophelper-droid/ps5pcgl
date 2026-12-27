"""elfldr + Lapy one-shot helper /data grant client (src/lapy_client.c) against a fake elfldr."""
import errno
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

from tests.test_psfwd_tile import ENV,Server,build_services,recv_exact

MAGIC=0x31564c45
REQUEST,PREPARE,PREPARED,RESPONSE=1,2,3,4
OK,TARGET_MISMATCH,UNAVAILABLE,PREPARE_FAILED,APPLY_FAILED=0,4,5,6,7
PID=4242

def msg(kind,status=0,pid=PID,cap=1,magic=MAGIC,version=1,size=24):
    return struct.pack('<IHHIIII',magic,version,size,kind,cap,pid,status)
def unpack(b):return struct.unpack('<IHHIIII',b)

class LapyClientTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.bin=Path(cls.tmp.name)/'services';build_services(cls.bin)
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def setUp(self):
        self.work=Path(tempfile.mkdtemp(dir=self.tmp.name))
        self.helper=self.work/'lapy.elf';self.elf=b'\x7fELF'+os.urandom(150_000);self.helper.write_bytes(self.elf)
    def tearDown(self):shutil.rmtree(self.work,ignore_errors=True)
    def run_bin(self,*args,port=None,extra=None):
        env={**ENV,**(extra or {})}
        if port:env['WPF_PORT_9021']=str(port)
        out=subprocess.run([str(self.bin),*map(str,args)],capture_output=True,env=env,timeout=60)
        self.assertEqual(out.returncode,0,out.stderr.decode(errors='replace'))
        r=json.loads(out.stdout);self.assertEqual(r.get('managed_end',0),0);return r
    def elfldr(self,script):
        seen=[]
        def handler(conn):
            seen.append(recv_exact(conn,len(self.elf)))
            script(conn,seen)
        return Server(handler),seen
    def grant(self,script,host=('0','0','300','0','2000'),extra=None):
        srv,seen=self.elfldr(script)
        r=self.run_bin('grant',self.helper,*host,port=srv.port,extra=extra);srv.close()
        self.assertEqual(srv.errors,[])
        return r,seen

    def test_offline_access_diagnostics(self):
        opts = {'LAPY_TEST_EOF': '1'}
        r = self.run_bin('grant', self.helper, extra=opts)
        self.assertEqual((r['rc'], r['failure_stage'], r['errno'], r['helper_errno']),
                         (-1, 201, errno.ECONNRESET, errno.ECONNRESET))
        self.assertEqual((r['status'], r['prepared'], r['slept']), (0xffffffff, 0, 0))
        missing = self.run_bin('grant', self.work / 'missing.elf', extra=opts)
        self.assertEqual((missing['failure_stage'], missing['errno']), (200, errno.ENOENT))
        existing = self.run_bin('grant', self.helper, '1', '1', '0', '0', '2000', extra=opts)
        self.assertEqual((existing['rc'], existing['failure_stage'], existing['slept']), (0, 0, 0))

    def test_full_exchange_grants_data(self):
        def ok(conn,seen):
            req=unpack(recv_exact(conn,24));seen.append(req)
            conn.sendall(msg(PREPARE))
            prepared=unpack(recv_exact(conn,24));seen.append(prepared)
            conn.sendall(msg(RESPONSE))
        r,seen=self.grant(ok)
        self.assertEqual(seen[0],self.elf)
        self.assertEqual(seen[1],(MAGIC,1,24,REQUEST,1,PID,0))
        self.assertEqual(seen[2],(MAGIC,1,24,PREPARED,1,PID,0))
        self.assertEqual((r['rc'],r['helper_completed'],r['prepared'],r['data_after'],r['elevated_after'],r['status']),(0,1,1,1,1,OK))
        self.assertEqual((r['waited'],r['settled']),(300,150))   # 1.4.5 (O5): 3 usable polls 50 ms apart, not a fixed second
        self.assertEqual(r['slept'],450)

    def test_protocol_failures_map_to_errno(self):
        def respond(reply,after_prepare=None):
            def script(conn,seen):
                recv_exact(conn,24);conn.sendall(reply)
                if after_prepare is not None:recv_exact(conn,24);conn.sendall(after_prepare)
            return script
        cases=[(respond(msg(RESPONSE,TARGET_MISMATCH)),errno.ESRCH,TARGET_MISMATCH,0),
               (respond(msg(RESPONSE,OK)),errno.EPROTO,OK,0),
               (respond(msg(PREPARE,UNAVAILABLE)),errno.ENOENT,UNAVAILABLE,0),
               (respond(msg(PREPARE,magic=1)),errno.EPROTO,0xffffffff,0),
               (respond(msg(PREPARE,pid=1)),errno.EPROTO,0xffffffff,0),
               (respond(msg(PREPARE,cap=2)),errno.EPROTO,0xffffffff,0),
               (respond(msg(PREPARE,version=2)),errno.EPROTO,0xffffffff,0),
               (respond(msg(PREPARE,size=20)),errno.EPROTO,0xffffffff,0),
               (respond(msg(PREPARE),msg(RESPONSE,APPLY_FAILED)),errno.EACCES,APPLY_FAILED,1),
               (respond(msg(PREPARE),msg(PREPARE)),errno.EPROTO,OK,1),
               (lambda conn,seen:None,errno.ECONNRESET,0xffffffff,0)]
        for script,error,status,prepared in cases:
            with self.subTest(error=error,status=status):
                r,_=self.grant(script)
                self.assertEqual((r['rc'],r['helper_errno'],r['errno'],r['status'],r['prepared'],r['data_after']),(-1,error,error,status,prepared,0))
        def short(conn,seen):recv_exact(conn,24);conn.sendall(msg(PREPARE)[:10])
        r,_=self.grant(short);self.assertEqual(r['errno'],errno.ECONNRESET)

    def test_settle_is_a_bounded_poll_ready_early_late_unstable_or_failing(self):
        """1.4.5 (O5, docs/research/PEERS_2026-12-12.md): after the helper the grant settles when /data was usable 3 polls in a row
        (50 ms apart) instead of a fixed 1 s; a grant that flaps restarts the run; the settle never takes longer than the old
        second (and still goes on then, as 1.4.4 did); /data that never appears keeps today's failure."""
        def ok(conn,seen):
            recv_exact(conn,24);conn.sendall(msg(PREPARE));recv_exact(conn,24);conn.sendall(msg(RESPONSE))
        r,_=self.grant(ok,('0','0','0','0','2000'))            # ready at once after the helper
        self.assertEqual((r['rc'],r['waited'],r['settled'],r['slept']),(0,0,150,150))
        r,_=self.grant(ok,('0','0','1200','0','2000'))         # ready late (1.2 s after the helper)
        self.assertEqual((r['rc'],r['waited'],r['settled'],r['slept']),(0,1200,150,1350))
        r,_=self.grant(ok,('0','0','0','0','2000'),{'LAPY_FLAP':'2'})   # not usable twice: the run starts again
        self.assertEqual((r['rc'],r['settled']),(0,250))
        r,_=self.grant(ok,('0','0','0','0','2000'),{'LAPY_FLAP':'1000'})   # never stable: bounded by the old fixed second
        self.assertEqual((r['rc'],r['data_after'],r['settled']),(0,1,1000))
        r,_=self.grant(ok,('0','0','-1','0','500'))            # fails: /data never appears (today's error path)
        self.assertEqual((r['rc'],r['errno'],r['data_after'],r['settled']),(-1,errno.ETIMEDOUT,0,0))

    def test_prepare_failure_is_reported_to_the_helper(self):
        def script(conn,seen):
            recv_exact(conn,24);conn.sendall(msg(PREPARE))
            seen.append(unpack(recv_exact(conn,24)));conn.sendall(msg(RESPONSE,PREPARE_FAILED))
        r,seen=self.grant(script,('0','0','0','1','2000'))
        self.assertEqual(seen[1][3:],(PREPARED,1,PID,PREPARE_FAILED))
        self.assertEqual((r['rc'],r['errno']),(-1,errno.EPERM))
        def lying(conn,seen):
            recv_exact(conn,24);conn.sendall(msg(PREPARE));recv_exact(conn,24);conn.sendall(msg(RESPONSE,OK))
        r,_=self.grant(lying,('0','0','0','1','2000'))
        self.assertEqual((r['rc'],r['errno']),(-1,errno.EPERM))

    def test_existing_grant_wait_and_timeouts(self):
        r=self.run_bin('grant',self.helper,'1','1','0','0','2000')
        self.assertEqual((r['rc'],r['data_before'],r['elevated_before'],r['helper_completed'],r['slept']),(0,1,1,0,0))
        def ok(conn,seen):
            recv_exact(conn,24);conn.sendall(msg(PREPARE));recv_exact(conn,24);conn.sendall(msg(RESPONSE))
        r,_=self.grant(ok,('1','0','500','0','2000'))  # /data shown but not elevated: ask the helper
        self.assertEqual((r['rc'],r['data_before'],r['elevated_before'],r['helper_completed'],r['elevated_after']),(0,1,0,1,1))
        r,_=self.grant(ok,('0','0','-1','0','700'))   # helper says yes, /data never appears
        self.assertEqual((r['rc'],r['errno'],r['helper_completed'],r['data_after'],r['waited']),(-1,errno.ETIMEDOUT,1,0,700))
        r=self.run_bin('grant',self.helper,'0','0','0','0','2000')  # no elfldr listening
        self.assertEqual((r['rc'],r['errno'],r['helper_completed']),(-1,errno.ECONNREFUSED,0))
        r=self.run_bin('grant',self.work/'missing.elf');self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOENT))
        (self.work/'empty.elf').write_bytes(b'');r=self.run_bin('grant',self.work/'empty.elf');self.assertEqual(r['errno'],errno.ENOENT)
        big=self.work/'big.elf'
        with open(big,'wb') as f:f.truncate(4*1024*1024+1)
        r=self.run_bin('grant',big);self.assertEqual((r['rc'],r['errno']),(-1,errno.EFBIG))

    def test_codec_and_elfldr_payload_send(self):
        out=subprocess.run([str(self.bin),'lapy-codec'],capture_output=True,text=True,env=ENV).stdout.split()
        self.assertEqual(bytes.fromhex(out[0]),struct.pack('<IHHIIII',MAGIC,1,24,PREPARE,1,0x01020304,TARGET_MISMATCH))
        self.assertEqual(out[1:],['1']*6)
        got={}
        def loader(conn):
            data=b''
            while True:
                part=conn.recv(65536)
                if not part:break
                data+=part
            got['data']=data;conn.sendall(b'elfldr: ok\n')
        srv=Server(loader)
        r=self.run_bin('elfldr',self.helper,port=srv.port);srv.close()
        self.assertEqual(r['rc'],0);self.assertEqual(got['data'],self.elf)
        r=self.run_bin('elfldr',self.helper);self.assertEqual((r['rc'],r['errno']),(-1,errno.ECONNREFUSED))

if __name__=='__main__':
    unittest.main()
