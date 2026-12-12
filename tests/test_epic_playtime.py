"""Epic Games playtime (src/epic_playtime.c, docs/PLAYTIME.md): /all and artifact parsers, the PUT body, the session
queue (begin/end/flush with a scripted fake transport, no network), the process-wide table (publish, apply, persistence,
account binding) and the epic_library playtime hook. ASan/UBSan harness; the managed memory counter must return to 0."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parent.parent
SOURCES=['epic_playtime.c','memory_budget.c','private_store.c','settings_platform.c','net_platform.c','contract_json.c']
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
ACC='0123456789abcdef0123456789abcdef'
OTHER='fedcba9876543210fedcba9876543210'
TOKEN='eg1~eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiJ4In0.c2lnbmF0dXJl'
SESSION='0f1e2d3c-4b5a-4697-8877-665544332211'
SESSION2='1f1e2d3c-4b5a-4697-8877-665544332211'
E1,E2,E3=0x10000001,0x10000002,0x10000003
GET,PUT=1,3
E_ARG,E_AUTH,E_RESP,E_SERVER,E_STORE,E_NO_TRANSPORT=-60,-61,-62,-63,-64,-65
NOW=1_800_000_000


class EpicPlaytimeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.exe=Path(cls.tmp.name)/'epic_playtime_asan'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=undefined',
                        '-DEPIC_PLAYTIME_TEST=1','-I',str(ROOT/'src'),str(ROOT/'tests/epic_playtime_harness.c'),*[str(ROOT/'src'/f) for f in SOURCES],
                        '-o',str(cls.exe)],check=True)

    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()

    def setUp(self):
        t=tempfile.TemporaryDirectory();self.addCleanup(t.cleanup);self.dir=Path(t.name)/'root';self.dir.mkdir(mode=0o700);self.dir.chmod(0o700)
        self.files=Path(t.name)

    def file(self,name,data):
        p=self.files/name;p.write_bytes(data if isinstance(data,bytes) else json.dumps(data).encode());return str(p)

    def run_ops(self,*ops):
        r=subprocess.run([str(self.exe),'dir',str(self.dir),*map(str,ops)],capture_output=True,text=True,env=ENV,timeout=120)
        self.assertEqual(r.returncode,0,r.stdout[-3000:]+r.stderr[-6000:])
        lines=[json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1],{'memory_current':0});return lines[1:-1]

    def only(self,lines,op):return [x for x in lines if x['op']==op]

    # ---------------------------------------------------------------- parsers
    def test_parse_all_accepts_records_and_rejects_malformed_answers(self):
        good=[{'accountId':ACC,'artifactId':'Fortnite','totalTime':68363},{'accountId':ACC,'artifactId':'Sugar','totalTime':0},{'artifactId':'Mint.x_y-z','totalTime':4294967295}]
        out=self.run_ops('parseall',self.file('a.json',good),ACC)
        self.assertEqual([(x['artifact'],x['seconds']) for x in self.only(out,'record')],[('Fortnite',68363),('Sugar',0),('Mint.x_y-z',4294967295)])
        self.assertEqual(self.only(out,'parseall')[0]['rc'],3)
        self.assertEqual(self.only(self.run_ops('parseall',self.file('e.json',[]),ACC),'parseall')[0]['rc'],0)
        bad=[[{'accountId':OTHER,'artifactId':'A','totalTime':1}],             # another account
             [{'artifactId':'A','totalTime':1},{'artifactId':'A','totalTime':2}],  # duplicate
             [{'artifactId':'A','totalTime':-1}],[{'artifactId':'A','totalTime':1.5}],[{'artifactId':'A','totalTime':4294967296}],
             [{'artifactId':'A b','totalTime':1}],[{'artifactId':'','totalTime':1}],[{'artifactId':'A'}],[{'totalTime':1}],[1],{'artifactId':'A','totalTime':1}]
        for i,doc in enumerate(bad):
            out=self.run_ops('parseall',self.file('b%d.json'%i,doc),ACC)
            self.assertEqual(self.only(out,'parseall')[0]['rc'],E_RESP,doc);self.assertFalse(self.only(out,'record'),doc)   # never a partial map
        for raw in [b'[] x',b'[{"artifactId":"A","totalTime":1}]\x00',b'',b'[']:
            self.assertEqual(self.only(self.run_ops('parseall',self.file('r.json',raw),ACC),'parseall')[0]['rc'],E_RESP,raw)

    def test_parse_one_matches_artifact(self):
        doc={'accountId':ACC,'artifactId':'Fortnite','totalTime':86164}
        self.assertEqual(self.only(self.run_ops('parseone',self.file('o.json',doc),ACC,'Fortnite'),'parseone')[0],{'op':'parseone','rc':0,'seconds':86164})
        self.assertEqual(self.only(self.run_ops('parseone',self.file('o.json',doc),ACC,'Other'),'parseone')[0]['rc'],E_RESP)
        self.assertEqual(self.only(self.run_ops('parseone',self.file('o.json',doc),OTHER,'Fortnite'),'parseone')[0]['rc'],E_RESP)

    def test_iso_time_and_put_body(self):
        out=self.run_ops('iso','1692982296','iso','0','body','5058da6a-4ee8-4370-967f-4bff47a77114','Fortnite','1692982296','1692987236',
                         'body','5058da6a-4ee8-4370-967f-4bff47a77114','Fortnite','10','10','body','short','Fortnite','1','2','body','5058da6a-4ee8-4370-967f-4bff47a77114','a"b','1','2')
        iso=self.only(out,'iso');self.assertEqual(iso[0]['text'],'2023-08-25T16:51:36.000Z');self.assertEqual(iso[1]['text'],'1970-01-01T00:00:00.000Z')
        body=self.only(out,'body');self.assertEqual(json.loads(body[0]['text']),{'machineId':'5058da6a-4ee8-4370-967f-4bff47a77114','artifactId':'Fortnite',
            'startTime':'2023-08-25T16:51:36.000Z','endTime':'2023-08-25T18:13:56.000Z','startSegment':True,'endSegment':True})
        self.assertEqual([b['rc'] for b in body[1:]],[-1,-1,-1])

    # ---------------------------------------------------------------- queue + flush
    def closed_session(self,account=ACC,session=SESSION,game=E1,app='Fortnite',start=NOW-3600,end=NOW-600):
        return ('begin',game,app,account,session,start-5,'end',session,game,start,end,NOW)

    def test_session_is_reported_with_put_and_total_read_back(self):
        one=self.file('one.json',{'accountId':ACC,'artifactId':'Fortnite','totalTime':7200})
        out=self.run_ops(*self.closed_session(),'info',NOW,'transport','respond',204,'-','respond',200,one,'flush',TOKEN,ACC,NOW,'info',NOW,'lookup',E1,'revision',
                         'apply','%d,%d,5'%(E1,E2))
        self.assertEqual(self.only(out,'begin')[0]['rc'],0);self.assertEqual(self.only(out,'end')[0]['rc'],0)
        self.assertEqual(self.only(out,'info')[0],{'op':'info','rc':0,'open':0,'closed':1})
        req=self.only(out,'request');self.assertEqual(len(req),2)
        self.assertEqual((req[0]['method'],req[0]['host'],req[0]['path'],req[0]['type']),(PUT,'library-service.live.use1a.on.epicgames.com','/library/api/public/playtime/account/'+ACC,'application/json'))
        self.assertEqual(req[0]['auth'],'bearer '+TOKEN)
        body=json.loads(req[0]['body']);self.assertEqual(body['artifactId'],'Fortnite');self.assertEqual((body['startSegment'],body['endSegment']),(True,True))
        self.assertRegex(body['machineId'],r'^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$')
        self.assertEqual((body['startTime'],body['endTime']),('2027-01-15T07:00:00.000Z','2027-01-15T07:50:00.000Z'))
        self.assertEqual((req[1]['method'],req[1]['path']),(GET,'/library/api/public/playtime/account/%s/artifact/Fortnite'%ACC))
        self.assertEqual(self.only(out,'flush')[0],{'op':'flush','rc':0,'sent':1,'rejected':0,'kept':0,'updated':1,'status':204})
        self.assertEqual(self.only(out,'info')[1],{'op':'info','rc':0,'open':0,'closed':0})
        self.assertEqual(self.only(out,'lookup')[0],{'op':'lookup','known':1,'seconds':7200});self.assertEqual(self.only(out,'revision')[0]['value'],1)
        # Epic ids get the table's value or "no data"; a Steam id (5) is left alone.
        self.assertEqual(self.only(out,'apply')[0]['apps'],[[E1,1,120],[E2,0,0],[5,1,999]])

    def test_offline_and_server_errors_keep_the_session_auth_stops_rejection_drops(self):
        out=self.run_ops(*self.closed_session(),'flush',TOKEN,ACC,NOW,'transport','rcnext',-1,'flush',TOKEN,ACC,NOW,'respond',503,'-','flush',TOKEN,ACC,NOW,
                         'respond',401,'-','flush',TOKEN,ACC,NOW,'info',NOW,'respond',400,'-','flush',TOKEN,ACC,NOW,'info',NOW)
        f=self.only(out,'flush')
        self.assertEqual(f[0]['rc'],E_NO_TRANSPORT)                       # no transport configured: nothing sent, nothing lost
        self.assertEqual((f[1]['rc'],f[1]['kept']),(-1,1))                # transport error: kept
        self.assertEqual((f[2]['rc'],f[2]['kept']),(E_SERVER,1))
        self.assertEqual((f[3]['rc'],f[3]['kept']),(E_AUTH,1))
        self.assertEqual(self.only(out,'info')[0]['closed'],1)
        self.assertEqual((f[4]['rc'],f[4]['rejected'],f[4]['sent']),(0,1,0))
        self.assertEqual(self.only(out,'info')[1]['closed'],0)
        self.assertEqual(len(self.only(out,'request')),4)

    def test_attempts_limit_drops_a_session_that_never_goes_through(self):
        ops=[*self.closed_session(),'transport']
        for _ in range(10):ops+=['respond',500,'-','flush',TOKEN,ACC,NOW]
        out=self.run_ops(*ops,'info',NOW);self.assertEqual(self.only(out,'info')[0]['closed'],0)

    def test_other_accounts_sessions_wait_and_unknown_account_goes_with_any(self):
        one=self.file('one.json',{'artifactId':'Sugar','totalTime':60})
        out=self.run_ops(*self.closed_session(account=OTHER),*self.closed_session(account='-',session=SESSION2,game=E2,app='Sugar'),'transport','respond',204,'-','respond',200,one,
                         'flush',TOKEN,ACC,NOW,'info',NOW)
        self.assertEqual([json.loads(r['body'])['artifactId'] for r in self.only(out,'request') if r['method']==PUT],['Sugar'])
        self.assertEqual(self.only(out,'info')[0]['closed'],1)

    def test_end_without_valid_times_removes_the_entry(self):
        for start,end in [(0,0),(NOW,NOW),(NOW,NOW-1),(NOW-90000,NOW)]:
            out=self.run_ops('begin',E1,'Fortnite',ACC,SESSION,NOW-10,'end',SESSION,E1,start,end,NOW,'info',NOW)
            self.assertEqual(self.only(out,'end')[0]['rc'],1);self.assertEqual(self.only(out,'info')[0],{'op':'info','rc':0,'open':0,'closed':0})
        out=self.run_ops('begin',E1,'Fortnite',ACC,SESSION,NOW,'end',SESSION2,E1,NOW,NOW+60,NOW,'end',SESSION,E2,NOW,NOW+60,NOW,'info',NOW)
        self.assertEqual([x['rc'] for x in self.only(out,'end')],[1,1]);self.assertEqual(self.only(out,'info')[0]['open'],1)

    def test_queue_limits_age_and_validation(self):
        ops=[]
        for i in range(70):ops+=['begin',E1,'Fortnite',ACC,'%08x-0000-4000-8000-000000000000'%i,NOW+i]
        out=self.run_ops(*ops,'info',NOW);self.assertEqual(self.only(out,'info')[0]['open'],64)
        # A launch never closed goes after two days; a closed session after 30 days.
        (self.dir/'epic-playtime-queue.bin').unlink()
        out=self.run_ops('begin',E1,'Fortnite',ACC,SESSION,NOW-3*86400,*self.closed_session(session=SESSION2,start=NOW-40*86400,end=NOW-40*86400+60)[0:6],
                         'end',SESSION2,E1,NOW-40*86400,NOW-40*86400+60,NOW-40*86400+70,'info',NOW)
        self.assertEqual(self.only(out,'info')[0],{'op':'info','rc':0,'open':0,'closed':0})
        bad=self.run_ops('begin',5,'Fortnite',ACC,SESSION,NOW,'begin',E1,'a b',ACC,SESSION,NOW,'begin',E1,'A','XYZ',SESSION,NOW,'begin',E1,'A',ACC,'not a uuid',NOW)
        self.assertEqual([x['rc'] for x in self.only(bad,'begin')],[-1,-1,-1,-1])

    def test_damaged_queue_file_is_replaced(self):
        (self.dir/'epic-playtime-queue.bin').write_bytes(b'EPQ1garbage');(self.dir/'epic-playtime-queue.bin').chmod(0o600)
        out=self.run_ops('info',NOW,*self.closed_session(),'info',NOW)
        self.assertEqual(self.only(out,'info')[0]['closed'],0);self.assertEqual(self.only(out,'info')[1]['closed'],1)

    # ---------------------------------------------------------------- table
    def test_table_persists_per_account_and_forget(self):
        out=self.run_ops('publish',ACC,'%d:600,%d:59,7:100'%(E2,E1),'apply','%d,%d,%d'%(E1,E2,E3))
        self.assertEqual(self.only(out,'apply')[0]['apps'],[[E1,1,0],[E2,1,10],[E3,0,0]])   # 59 s -> known 0 min; absent -> no data
        out=self.run_ops('apply','%d,%d'%(E1,E2))                                           # a new process: loaded from the file
        self.assertEqual(self.only(out,'apply')[0]['apps'],[[E1,1,0],[E2,1,10]])
        out=self.run_ops('forget',ACC,'apply','%d'%E2,'forget',OTHER,'apply','%d'%E2)
        self.assertEqual([a['apps'] for a in self.only(out,'apply')],[[[E2,1,10]],[[E2,0,0]]])
        self.assertFalse((self.dir/'epic-playtime.bin').exists())
        (self.dir/'epic-playtime.bin').write_bytes(b'EPT1'+bytes(60));(self.dir/'epic-playtime.bin').chmod(0o600)
        out=self.run_ops('load','apply','%d'%E2);self.assertEqual(self.only(out,'load')[0]['rc'],-1);self.assertEqual(self.only(out,'apply')[0]['apps'],[[E2,0,0]])

    def test_session_update_ignores_another_accounts_table(self):
        one=self.file('one.json',{'artifactId':'Fortnite','totalTime':7200})
        out=self.run_ops('publish',OTHER,'%d:60'%E1,*self.closed_session(),'transport','respond',204,'-','respond',200,one,'flush',TOKEN,ACC,NOW,'lookup',E1,'revision')
        self.assertEqual(self.only(out,'lookup')[0]['seconds'],60);self.assertEqual(self.only(out,'revision')[0]['value'],0)

    # ---------------------------------------------------------------- library hook
    def test_library_hook_flushes_reads_all_and_publishes_by_game_id(self):
        allj=self.file('all.json',[{'accountId':ACC,'artifactId':'Fortnite','totalTime':3600},{'accountId':ACC,'artifactId':'NotOwned','totalTime':5},
                                   {'accountId':ACC,'artifactId':'Sugar','totalTime':0}])
        one=self.file('one.json',{'artifactId':'Fortnite','totalTime':3600})
        out=self.run_ops(*self.closed_session(),'lib','Sugar:%d,Fortnite:%d,Mint:%d'%(E2,E1,E3),'transport','respond',204,'-','respond',200,one,'respond',200,allj,
                         'hookfetch',TOKEN,ACC,'hookids','apply','%d,%d,%d'%(E1,E2,E3),'info',NOW)
        self.assertEqual([(r['method'],r['path'].rsplit('/',1)[-1]) for r in self.only(out,'request')],[(PUT,ACC),(GET,'Fortnite'),(GET,'all')])
        self.assertEqual(self.only(out,'apply')[0]['apps'],[[E1,1,60],[E2,1,0],[E3,0,0]])
        self.assertEqual(self.only(out,'info')[0]['closed'],0)
        out=self.run_ops('apply','%d,%d'%(E1,E2));self.assertEqual(self.only(out,'apply')[0]['apps'],[[E1,1,60],[E2,1,0]])

    def test_library_hook_failure_keeps_own_table_drops_another_accounts(self):
        out=self.run_ops('publish',ACC,'%d:120'%E1,'lib','Fortnite:%d'%E1,'transport','respond',500,'-','hookfetch',TOKEN,ACC,'hookids','apply','%d'%E1)
        self.assertEqual(self.only(out,'apply')[0]['apps'],[[E1,1,2]])
        out=self.run_ops('publish',OTHER,'%d:120'%E1,'lib','Fortnite:%d'%E1,'transport','respond',500,'-','hookfetch',TOKEN,ACC,'hookids','apply','%d'%E1)
        self.assertEqual(self.only(out,'apply')[0]['apps'],[[E1,0,0]])
        # The library changed between the two phases: nothing is published.
        allj=self.file('all.json',[{'artifactId':'Fortnite','totalTime':3600}])
        out=self.run_ops('lib','Fortnite:%d'%E1,'transport','respond',200,allj,'hookfetch',TOKEN,ACC,'lib','Fortnite:%d,Sugar:%d'%(E1,E2),'hookids','apply','%d'%E1)
        self.assertEqual(self.only(out,'apply')[0]['apps'],[[E1,0,0]])

    def test_after_session_reports_change(self):
        one=self.file('one.json',{'artifactId':'Fortnite','totalTime':120})
        out=self.run_ops(*self.closed_session(),'transport','respond',204,'-','respond',200,one,'after',TOKEN,ACC,'after',TOKEN,ACC)
        self.assertEqual([x['rc'] for x in self.only(out,'after')],[1,0])

    def test_no_secret_reaches_stdout_except_fake_requests(self):
        out=subprocess.run([str(self.exe),'dir',str(self.dir),*map(str,(*self.closed_session(),'info',NOW))],capture_output=True,text=True,env=ENV).stdout+''
        self.assertNotIn(ACC,out);self.assertNotIn('Fortnite',out)


if __name__=='__main__':
    unittest.main()
