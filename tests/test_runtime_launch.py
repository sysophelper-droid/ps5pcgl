"""Game launch sequencing, journal and session-log outcome (src/runtime_launch.c)."""
import errno
import json
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parent.parent
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
QUEUED,ALREADY=0x80940010,0x80940018
UUID=re.compile(r'^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$')
S='5c1d0f6e-1111-4222-8333-444455556666'
OUT=dict(unknown=0,clean=1,crash=2,no_frame=3,close_timeout=4,start_failed=5,no_log=6)

def report(profile='steam-220',time=1700000010,build='644e32e'):
    return f'PW_REPORT/1 build={build} profile={profile} cycle=0 pid=77 time={time}\n'
def rec(n,text):return f'REC seq={n} t=12.000000001 {text}\n'
LOGS={
 'clean':report()+rec(1,'PW_WINE64 args argc=4 mode=game profile=steam-220 cycle=0 refused=0')+rec(2,'PW_WINE64 loading done by=frame spinner_steps=3')+
         rec(3,'PW_WINE64 alive tick=5 sink_calls=10 frames_put=300 shown=299 x=1')+rec(4,'PW_WINE64 close requested by=combo')+
         rec(5,'PW_WINE64 exit sink_calls=12')+rec(6,'PW_WINE64 session_end reason=wine-exit'),
 'crash':report()+rec(1,'PW_WINE64 loading done by=frame spinner_steps=1')+'PW_WINE64 fault signal=0x000000000000000b addr=0x0 rip=0x1\n'+
         rec(2,'PW_WINE64 fault_top rank=1 count=3 page=0x1 pc=0x2 kind=1'),
 'fault_top_only':report()+rec(1,'PW_WINE64 loading done by=frame spinner_steps=1')+rec(2,'PW_WINE64 fault_top rank=1 count=3 page=0x1 pc=0x2 kind=1')+
         rec(3,'PW_WINE64 session_end reason=wine-exit'),
 'vulkan_only':report()+rec(1,'PW_WINE64 alive tick=41160 sink_calls=44663 frames_put=1 shown=0 rejected=0 last=1920x1080 inputs=34 vk_shown=36 vk_busy=0 vk_flips=40482 vk_queued=0')+
         rec(2,'PW_WINE64 exit sink_calls=12')+rec(3,'PW_WINE64 session_end reason=wine-exit'),
 'vulkan_none':report()+rec(1,'PW_WINE64 alive tick=5 sink_calls=1 frames_put=0 shown=0 vk_shown=0 vk_flips=0')+rec(2,'PW_WINE64 exit sink_calls=1')+
         rec(3,'PW_WINE64 session_end reason=wine-exit'),
 'no_frame':report()+rec(1,'PW_WINE64 loading done by=no-memory spinner_steps=0')+rec(2,'PW_WINE64 exit sink_calls=1')+rec(3,'PW_WINE64 session_end reason=wine-exit'),
 'alive_only':report().replace('\n','\r\n')+rec(1,'PW_WINE64 alive tick=5 sink_calls=10 frames_put=3 shown=2').replace('\n','\r\n')+
         rec(2,'PW_WINE64 session_end reason=wine64-exit').replace('\n','\r\n'),
 'timeout':report()+rec(1,'PW_WINE64 loading done by=frame spinner_steps=1')+rec(2,'PW_WINE64 close timeout: leaving the game')+
         rec(3,'PW_WINE64 session_end reason=close-timeout'),
 'start_failed':report()+rec(1,'PW_WINE64 runtime not at /app0/win')+rec(2,'PW_WINE64 done status=-8 stage=3')+rec(3,'PW_WINE64 session_end reason=start-failed'),
 'done_failed':report()+rec(1,'PW_WINE64 done status=-5 stage=2'),
 'done_ok_cut':report()+rec(1,'PW_WINE64 done status=0 stage=9')+rec(2,'PW_WINE64 loading done by=frame spinner_steps=0'),
 'unknown':report()+rec(1,'PW_WINE64 loading done by=frame spinner_steps=1')+'REC seq=2 t=1.0 PW_WINE64 al',
 'long_line':report()+rec(1,'x'*5000+' PW_WINE64 fault signal=0x1')+rec(2,'PW_WINE64 exit sink_calls=1'),
 'weird_reason':report()+rec(1,'PW_WINE64 session_end reason=Wine$Exit')+rec(2,'PW_WINE64 exit sink_calls=1'),
}

class RuntimeLaunchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.bin=Path(cls.tmp.name)/'launch'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined','-DAPP_PATHS_TEST','-I',str(ROOT/'src'),str(ROOT/'tests/runtime_launch_harness.c'),
                        str(ROOT/'src/runtime_launch.c'),str(ROOT/'src/runtime_prospero.c'),str(ROOT/'src/app_paths.c'),
                        str(ROOT/'src/memory_budget.c'),'-o',str(cls.bin)],check=True)
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def setUp(self):
        self.work=Path(tempfile.mkdtemp(dir=self.tmp.name));self.private=self.work/'private';self.private.mkdir(mode=0o700)
    def tearDown(self):shutil.rmtree(self.work,ignore_errors=True)
    def h(self,*args):
        out=subprocess.run([str(self.bin),*map(str,args)],capture_output=True,env=ENV,timeout=60)
        self.assertEqual(out.returncode,0,out.stderr.decode(errors='replace'))
        return json.loads(out.stdout)
    def start(self,appid=220,origin=0,*opts):
        r=self.h('start',self.private,appid,origin,*opts)
        self.assertEqual(r['managed_end'],0)
        return r

    def test_argv_words_and_title_rules(self):
        r=self.h('argv',220,0,S)
        self.assertEqual(r,{'n':3,'words':['profile=steam-220',f'session={S}','return=PPSA99587'],'terminated':1})
        r=self.h('argv',268435455,1,S)   # largest Steam game id (game_id.h: provider in the top 4 bits)
        self.assertEqual(r['words'],['profile=steam-268435455',f'session={S}','exit=1'])
        # Section H: the profile name is the game id stem of any provider (epic-<n>); an id of no provider is refused.
        self.assertEqual(self.h('argv',(1<<28)|7,0,S)['words'][0],'profile=epic-7')
        self.assertEqual(self.h('argv',4294967295,1,S)['n'],-1)
        self.assertEqual(self.h('argv',220,0,S,'PPSA00001')['words'][2],'return=PPSA00001')
        for args in [(0,0,S),(220,2,S),(220,0,'x'),(220,0,S.upper()),(220,0,S,'ppsa99587'),(220,0,S[:-1]+'g')]:
            self.assertEqual(self.h('argv',*args)['n'],-1,args)
        out=subprocess.run([str(self.bin),'titles','PPSA99995','CUSA00001','ppsa99995','PPSA9999','PPSA999950','PP1A99995',''],
                           capture_output=True,text=True,env=ENV).stdout.split()
        self.assertEqual(out,['1','1','0','0','0','0','0'])

    def test_loadexec_journals_before_exec_and_every_return_is_failure(self):
        folder='/data/ps5pcgamelauncher-runtime/pw-0.2.0-ps5steam.36'
        # 2026-12-13: a tile start (origin 1) comes back to the app too in the in-title model; the journal keeps origin tile.
        for origin,word,code in [(0,'return=PPSA99587',0x80020001),(1,'return=PPSA99587',0)]:
            r=self.start((2<<28)|7,origin,'--dir='+folder,'--no-user','--exec='+str(code))
            self.assertEqual((r['rc'],r['method'],r['accepted'],r['queued'],r['before_exec']),(-1,4,0,0,1))
            self.assertEqual(r['calls'],[{'fn':'load_exec','title':'/app0/pw.bin',
                              'argv':['profile=gog-7','session='+r['session'],word,'runtime='+folder]}])
            j=r['journal']
            self.assertEqual((j['state'],j['method'],j['outcome'],j['ended_at']),(2,4,OUT['start_failed'],1700000000))
            self.assertEqual((r['exec_code'],r['stored_code']),(code,code))
            data=json.loads((self.private/'launch'/(r['session']+'.json')).read_text())
            self.assertEqual((data['method'],data['codes']),('loadexec',[0,0,0,code]))
        r=self.start(220,0,'--dir='+folder,'--no-exec')
        self.assertEqual((r['errno'],r['calls'],r['journal']['outcome']),(errno.ENOSYS,[],OUT['start_failed']))

    def test_loadexec_replacement_recovered_from_return_argv_zero(self):
        folder='/data/ps5pcgamelauncher-runtime/'+'a'*64
        subprocess.run([self.bin,'start',self.private,'220','0','--dir='+folder,'--replace'],check=True,env=ENV)
        j=json.loads(next((self.private/'launch').glob('*.json')).read_text())
        self.assertEqual((j['method'],j['state']),('loadexec','launched'))
        self.write_logs(self.work/'pw/logs',{0:LOGS['clean']},'1')
        r=self.h('recover',self.private,self.work/'pw',1700000300,'from=prospero-win','session='+j['session'],'exit=0','reason=wine-exit')
        self.assertEqual((r['journal']['method'],r['journal']['outcome'],r['managed_end']),(4,OUT['clean'],0))

    def test_loadexec_rejects_bad_directories_before_journaling(self):
        root='/data/ps5pcgamelauncher-runtime/'
        for path in ['', '/data/other/pw-1',root,root+'..',root+'a/b',root+'a b',root+'x'*65,root+'pw-1+2']:
            r=self.start(220,0,'--dir='+path)
            self.assertEqual((r['rc'],r['errno'],r['calls']),(-1,errno.EINVAL,[]))
        self.assertFalse((self.private/'launch').exists())

    def test_lncutil_launch_journal_and_parameters(self):
        r=self.start()
        self.assertEqual((r['rc'],r['accepted'],r['queued'],r['method'],r['codes']),(0,1,0,1,[0,0,0]))
        self.assertRegex(r['session'],UUID)
        self.assertEqual([c['fn'] for c in r['calls']],['lnc_initialize','lnc_launch'])
        call=r['calls'][1]
        self.assertEqual(call['title'],'PPSA99995')
        self.assertEqual(call['argv'],['profile=steam-220',f"session={r['session']}",'return=PPSA99587'])
        self.assertEqual((call['size'],call['user'],call['options'],call['crash'],call['check'],call['raw_check']),(32,7,0,0,0,0))
        j=r['journal']
        self.assertEqual((r['journal_rc'],j['state'],j['method'],j['appid'],j['origin'],j['started_at'],j['sha']),(0,1,1,220,0,1700000000,'ab'))
        data=json.loads((self.private/'launch'/f"{r['session']}.json").read_text())
        self.assertEqual(data['format'],'ps5pcgl-launch/1');self.assertEqual(data['state'],'launched');self.assertEqual(data['origin'],'library')
        self.assertEqual(oct((self.private/'launch').stat().st_mode&0o777),'0o700')
        self.assertEqual(oct((self.private/'launch'/f"{r['session']}.json").stat().st_mode&0o777),'0o600')

    def test_fallback_order_and_queued_semantics(self):
        r=self.start(220,0,f'--init={ALREADY}')
        self.assertEqual((r['method'],[c['fn'] for c in r['calls']]),(1,['lnc_initialize','lnc_launch']))
        r=self.start(220,0,'--init=0x80020003')
        self.assertEqual((r['method'],r['codes'][0]),(2,0x80020003))
        sys_call=r['calls'][-1];self.assertEqual((sys_call['fn'],sys_call['check'],sys_call['raw_check'],sys_call['size']),('system_launch',1,1,32))
        r=self.start(220,0,f'--lnc={QUEUED}')
        self.assertEqual((r['accepted'],r['queued'],r['method']),(1,1,1))
        r=self.start(220,1,'--lnc=0x80020001','--system=0x80020002',f'--psfwd=3:{QUEUED:x}:{QUEUED:x}')
        self.assertEqual((r['rc'],r['method'],r['queued'],r['codes']),(0,3,1,[0x80020001,0x80020002,QUEUED]))
        self.assertEqual(r['calls'][-1]['argv'],['profile=steam-220',f"session={r['session']}",'exit=1'])
        self.assertEqual(r['journal']['origin'],1)
        r=self.start(220,0,'--lnc=0x80020001','--system=0x80020002','--psfwd=0:0:0')
        self.assertEqual((r['method'],r['queued']),(3,0))
        r=self.start(220,0,'--lnc=0x80020001','--system=0x80020002','--psfwd=3:80940010:80020005')
        self.assertEqual((r['rc'],r['errno'],r['accepted']),(-1,errno.EPERM,0))
        j=r['journal'];self.assertEqual((j['state'],j['outcome'],j['method'],j['ended_at']),(2,OUT['start_failed'],0,1700000000))
        r=self.start(220,0,'--no-lnc','--no-system','--psfwd=2:0:0')
        self.assertEqual((r['rc'],r['accepted']),(-1,0))
        r=self.start(220,0,'--user-code=0x80960001','--psfwd=0:0:0')
        self.assertEqual((r['method'],r['user_code'],[c['fn'] for c in r['calls']]),(3,0x80960001,['psfwd_launch']))
        r=self.start(220,0,'--user-code=0x80960001','--psfwd-silent')
        self.assertEqual((r['rc'],r['errno'],r['codes'][2]),(-1,errno.ESRCH,0xffffffff))
        r=self.start(220,0,'--user=-1','--no-psfwd')
        self.assertEqual((r['rc'],r['calls']),(-1,[]))
        r=self.start(220,0,'--random-fail');self.assertRegex(r['session'],UUID)

    def test_invalid_requests_touch_nothing(self):
        for args in [(0,0),(220,2),(220,0,'--title=ps5'),(220,0,'--return=X')]:
            r=self.start(*args)
            self.assertEqual((r['rc'],r['errno'],r['calls']),(-1,errno.EINVAL,[]),args)
        self.assertFalse((self.private/'launch').exists())
        shutil.rmtree(self.private);self.private.write_bytes(b'not a directory')
        r=self.start()
        self.assertEqual((r['rc'],r['calls']),(-1,[]))

    def test_app_and_return_arguments(self):
        # 2026-12-13: <key>:<local id> of every provider (Home tiles of Epic, GOG and local games); a Steam id keeps the
        # provider bits clear, so 2^28 and above is no game id.
        cases=[(['--launch','steam:220','--exit-after-game'],(1,220,1)),(['','--launch=steam:268435455'],(1,268435455,0)),
               (['--launch','steam:268435456'],(-1,0,0)),(['--launch','epic:5','--exit-after-game'],(1,(1<<28)|5,1)),
               (['--launch','local:3'],(1,(3<<28)|3,0)),(['--launch','xbox:1'],(-1,0,0)),(['--launch','gog:'],(-1,0,0)),
               (['--exit-after-game'],(0,0,0)),([],(0,0,0)),(['--launch'],(-1,0,0)),(['--launch','steam:0'],(-1,0,0)),
               (['--launch','steam:01'],(-1,0,0)),(['--launch','steam:4294967296'],(-1,0,0)),(['--launch','gog:1'],(1,(2<<28)|1,0)),
               (['--launch','steam:22a'],(-1,0,0)),(['--rom','x','--launch','steam:7'],(1,7,0))]
        for words,expected in cases:
            r=self.h('appargs',*words);self.assertEqual((r['rc'],r['appid'],r['exit']),expected,words)
        r=self.h('returnargs','from=prospero-win',f'session={S}','exit=0')
        self.assertEqual((r['rc'],r['session'],r['has_exit'],r['exit']),(1,S,1,0))
        r=self.h('returnargs','from=prospero-win','session=bad','exit=unknown')
        self.assertEqual((r['rc'],r['session'],r['has_exit']),(1,'',0))
        r=self.h('returnargs','from=prospero-win','exit=-1073741819')
        self.assertEqual((r['has_exit'],r['exit']),(1,-1073741819))
        r=self.h('returnargs',f'session={S}','exit=0');self.assertEqual((r['rc'],r['session'],r['has_exit']),(0,'',0))
        r=self.h('returnargs','from=prospero-win','exit=1x');self.assertEqual(r['has_exit'],0)
        # Fork 0106: a game a Home tile started comes back with home=1 only to close the app; without from= it means nothing.
        r=self.h('returnargs','from=prospero-win',f'session={S}','exit=unknown','reason=wine-exit','home=1')
        self.assertEqual((r['rc'],r['session'],r['home']),(1,S,1))
        r=self.h('returnargs','home=1');self.assertEqual((r['rc'],r['home']),(0,0))

    def classify(self,text,appid=220,not_before=1700000000):
        p=self.work/'log';p.write_bytes(text.encode() if isinstance(text,str) else text)
        r=self.h('classify',p,appid,not_before);self.assertEqual((r['rc'],r['managed_end']),(0,0));return r['report']
    def test_online_failure_requires_a_complete_title_record(self):
        for stage in range(14):
            line = 'PW_ONLINE status=2 stage=' + str(stage)
            self.assertEqual(self.classify(LOGS['clean'] + rec(7, line))['name'], 'start-failed')
            for bad in ['STDOUT ' + line, line + ' extra', 'PW_ONLINE status=2 stage=14']:
                self.assertEqual(self.classify(LOGS['clean'] + rec(7, bad))['name'], 'clean')

    def test_online_startup_fault_before_and_after_game_release(self):
        fault = 'PW_WINE64 fault signal=0x000000000000000b addr=0x0 rip=0x0\n'
        text = report()
        for seq,(word,code) in enumerate([('begin=1',220),('channel=0',221),('request=1',222),
                                         ('spawned=1',223),('helper=0',224),('wait=1 ms=137',224)],1):
            text += rec(seq,'PW_ONLINE '+word)
            r = self.classify(text+fault)
            self.assertEqual((r['name'],r['faults'],r['online_failure'],r['online_start_stage']),
                             ('start-failed',1,0,code),r)
        game = text+rec(7,'PW_ONLINE game=1')
        r = self.classify(game+fault)
        self.assertEqual((r['name'],r['online_start_stage']),('crash',0))
        self.assertEqual(self.classify(game+rec(8,'PW_ONLINE end=1')+rec(9,'PW_WINE64 session_end reason=wine-exit'))['name'],'no-frame')
        self.assertEqual(self.classify(report()+rec(1,'STDOUT PW_ONLINE begin=1')+fault)['name'],'crash')

    def test_online_sud_refusal_precedes_steam(self):
        start = report()+rec(1,'PW_ONLINE begin=1')
        r = self.classify(start+rec(2,'PW_ONLINE sud=0'))
        self.assertEqual((r['name'],r['online_failure'],r['online_start_stage']), ('start-failed',0,233))
        for bad in ['sud=00','sud=1','sud=0 more','sud=2']:
            self.assertEqual(self.classify(start+rec(2,'PW_ONLINE '+bad))['online_start_stage'],0)
        for before in [report(),start+rec(2,'PW_ONLINE game=1'),start+rec(2,'PW_ONLINE request=1')]:
            self.assertEqual(self.classify(before+rec(3,'PW_ONLINE sud=0'))['online_start_stage'],0)

    def test_online_helper_status_and_host_codes_do_not_collide(self):
        start = report()+rec(1,'PW_ONLINE begin=1')
        for status,stage in [(3,225),(4,228),(5,230),(6,229),(7,227),(8,232),(9,226)]:
            out=self.classify(start+rec(2,f'PW_ONLINE helper={status}')+rec(3,f'PW_ONLINE status={status} stage=0'))
            self.assertEqual((out['online_failure'],out['online_start_stage']),(1,stage))
        out=self.classify(start+rec(2,'PW_ONLINE channel=13')+rec(3,'PW_ONLINE helper=8')+rec(4,'PW_ONLINE status=8 stage=0'))
        self.assertEqual(out['online_start_stage'],221)
        out=self.classify(start+rec(2,'PW_ONLINE helper=0')+rec(3,'PW_ONLINE wait=5 ms=120000')+rec(4,'PW_ONLINE status=0 stage=0'))
        self.assertEqual(out['online_start_stage'],231)
        out=self.classify(start+rec(2,'PW_ONLINE helper=2')+rec(3,'PW_ONLINE status=2 stage=8'))
        self.assertEqual((out['online_failure'],out['online_start_stage']),(9,0))
        good=rec(2,'PW_ONLINE status=2 stage=8')
        for bad in [good[:-1],good.replace('seq=2','seq='),good.replace('12.000000001','..'),
                    good.replace('stage=8','stage=08'),good.replace('status=2','status=10'),
                    good.replace('stage=8','stage=8\0'),good.replace('PW_ONLINE','WINE PW_ONLINE')]:
            self.assertEqual(self.classify(start+bad)['online_failure'],0,bad)

    def test_session_log_classification(self):
        expect={'clean':'clean','crash':'crash','fault_top_only':'clean','no_frame':'no-frame','alive_only':'clean','timeout':'close-timeout',
                'start_failed':'start-failed','done_failed':'start-failed','done_ok_cut':'unknown','unknown':'unknown',
                'long_line':'no-frame','weird_reason':'no-frame','vulkan_only':'clean','vulkan_none':'no-frame'}
        for name,outcome in expect.items():
            with self.subTest(log=name):
                r=self.classify(LOGS[name]);self.assertEqual((r['found'],r['name']),(1,outcome),r)
        r=self.classify(LOGS['clean']);self.assertEqual((r['frames'],r['content'],r['reason'],r['time']),(299,1,'wine-exit',1700000010))
        self.assertEqual(self.classify(LOGS['weird_reason'])['reason'],'?ine??xit')
        # 1.4.5 (docs/DENUVO.md): Wine 1290 closed the game through the ordinary exit after a refused SUD registration: a crash,
        # never a clean session, even after frames (session_reason.c names it "sud-refused")
        line='wine-ps5: sud: a thread could not be registered (errno 12), the game is closed (exit code 93)'
        refused=LOGS['clean'].replace(rec(4,'PW_WINE64 close requested by=combo'),rec(4,'WINESERVER '+line))
        r=self.classify(refused);self.assertEqual((r['found'],r['name'],r['content']),(1,'crash',1),r)
        # only Wine's own record, whole: the text in a game's output, elsewhere in a line or changed stays a clean session
        for other in [rec(4,'STDOUT '+line),rec(4,'WINE '+line),rec(4,'WINESERVER x '+line),rec(4,'WINESERVER '+line+' extra'),
                      line+'\n',rec(4,'WINESERVER '+line.replace('errno 12','errno 12345')),rec(4,'WINESERVER '+line.replace('93','94'))]:
            with self.subTest(other=other):
                r=self.classify(LOGS['clean'].replace(rec(4,'PW_WINE64 close requested by=combo'),other))
                self.assertEqual(r['name'],'clean',r)
        # Vulkan presentation (DXVK/VKD3D/Zink on RADV) never goes through the sink: shown=0, vk_flips counts the frames.
        r=self.classify(LOGS['vulkan_only']);self.assertEqual((r['frames'],r['content']),(40482,1))
        self.assertEqual(self.classify(LOGS['clean'],appid=221)['found'],0)
        self.assertEqual(self.classify(LOGS['clean'],not_before=1700000016)['found'],0)
        self.assertEqual(self.classify(LOGS['clean'],not_before=1700000014)['found'],1)
        self.assertEqual(self.classify(LOGS['clean'],not_before=1699999000)['found'],0)
        self.assertEqual(self.classify(LOGS['clean'],not_before=0)['found'],1)
        for junk in [b'',b'PW_REPORT/1',b'PW_REPORT/1 build=x profile=steam-220 time=abc\n',b'\x00\xff'*1000,
                     report(profile='steam-2200').encode(),report(profile='steam-22').encode()]:
            self.assertEqual(self.classify(junk)['found'],0,junk[:40])

    def test_launcher_exit_marker_distinguishes_a_drawn_launcher_from_a_normal_exit(self):
        clean = LOGS['clean']
        marker = 'WINE wine-ps5: hand-off to Z:/Bin/Real.exe: this program ends and the title starts it\n'
        log = self.classify(clean + marker)
        self.assertEqual((log['name'], log['launcher_exit']), ('clean', 1))
        self.assertEqual(self.classify(clean)['launcher_exit'], 0)
        refused = "WINE wine-ps5: hand-off to Z:/Bin/Real.exe: file can't be written (2)\n"
        self.assertEqual(self.classify(clean + refused)['launcher_exit'], 0)
        self.assertEqual(self.classify(clean + marker.replace(' starts it', ' starts'))['launcher_exit'], 0)

    def test_runtime_05_dualsense_summary_and_input_switch_lines(self):
        """docs/RUNTIME_05.md section 0: "PW_WINE64 dualsense summary ..." -> use mask (1 read, 2 wrote, 4 motors, 8 light bar,
        16 trigger effects, 32 touch, 64 motion) + unknown; "PW_WINE64 input switch count=<u>" -> switches. No line: nothing;
        a damaged line counts as absent; the outcome is unaffected."""
        clean=LOGS['clean']
        def summary(**f):
            d=dict(reads=1200,writes=40,touch=0,motion=3,effects='0x21',light=1,motors=0,unknown=2);d.update(f)
            return 'PW_WINE64 dualsense summary '+' '.join(f'{k}={v}' for k,v in d.items() if v is not None)
        r=self.classify(clean);self.assertEqual((r['ds'],r['switch']),([0,0,0],[0,0]))
        r=self.classify(clean+rec(7,summary())+rec(8,'PW_WINE64 input switch mode=keyboard')+rec(9,'PW_WINE64 input switch count=3'))
        self.assertEqual((r['ds'],r['switch'],r['name']),([1,1|2|8|16|64,2],[1,3],'clean'))
        r=self.classify(clean+rec(7,summary(reads=0,writes=0,motion=0,effects='0x0',light=0,motors=1,touch=5,unknown=0)))
        self.assertEqual(r['ds'],[1,4|32,0])
        r=self.classify(clean+rec(7,summary(effects='0X3FFFFFFF',unknown=18446744073709551615)))   # 20 digits: damaged
        self.assertEqual(r['ds'],[0,0,0])
        r=self.classify(clean+rec(7,summary(effects='0X3FFFFFFF',unknown=1234567890123456789)))
        self.assertEqual(r['ds'],[1,1|2|8|16|64,1234567890123456789])
        r=self.classify(clean+rec(7,'PW_WINE64 input switch count=0')+rec(8,'PW_WINE64 input switch unavailable=dualsense'))
        self.assertEqual(r['switch'],[1,0])
        r=self.classify(clean+rec(7,'PW_WINE64 input switch unavailable=dualsense'));self.assertEqual(r['switch'],[0,0])
        damaged=[summary(reads=None),summary(light=2),summary(motors='x'),summary(effects='21'),summary(effects='0x'),summary(effects='0xg1'),
                 summary(effects='0x123456789'),summary(unknown=''),summary(reads='-1'),'PW_WINE64 dualsense summary',
                 'PW_WINE64 dualsense summary reads=1',summary()[:60]]
        for line in damaged:
            with self.subTest(line=line):
                r=self.classify(clean+rec(7,line));self.assertEqual((r['ds'],r['name']),([0,0,0],'clean'))
        for line in ['PW_WINE64 input switch count=','PW_WINE64 input switch count=x','PW_WINE64 input switch count=-1',
                     'PW_WINE64 input switch count=1x','PW_WINE64 input switch count='+'9'*20,'PW_WINE64 input switch count']:
            with self.subTest(line=line):
                self.assertEqual(self.classify(clean+rec(7,line))['switch'],[0,0])
        # The last well-formed line wins; a damaged one later does not erase it; a line cut at the end of the file.
        r=self.classify(clean+rec(7,summary(unknown=1))+rec(8,summary(unknown=5))+rec(9,summary(light=7)))
        self.assertEqual(r['ds'][2],5)
        r=self.classify(clean+'REC seq=7 t=1.0 PW_WINE64 input switch count=4')
        self.assertEqual(r['switch'],[1,4])
        random.seed(5)
        for _ in range(5):   # random text around the keys: never a crash (ASan/UBSan harness)
            junk=''.join(rec(7,''.join(random.choice('PW_INE64 dualsensummaryinputswitchcount=0x9fF ') for _ in range(random.randint(1,120))))+
                         'PW_WINE64 dualsense summary '+''.join(random.choice('reads=0x1 unknown') for _ in range(random.randint(0,60)))+'\n'
                         for _ in range(200))
            self.assertEqual(self.classify(clean+junk)['found'],1)

    def test_runtime_06_effects_mask(self):
        """docs/RUNTIME_06.md section 0: runtime .6 writes effects= as exactly 16 hex digits (bit = effect code, so 0x05 and 0x25
        apart); .5's 1-8 digits (bit = code & 31) still parse. Both give the same use mask; 9-15 or 17+ digits are damaged."""
        clean=LOGS['clean']
        def summary(effects):
            return ('PW_WINE64 dualsense summary reads=1 writes=2 touch=0 motion=0 effects='+effects+' light=1 motors=1 unknown=0')
        r=self.classify(clean+rec(7,summary('0x0000002000000020')))
        self.assertEqual((r['ds'],r['fx']),([1,1|2|4|8|16,0],[(1<<0x25)|(1<<0x05),1]))
        r=self.classify(clean+rec(7,summary('0x0000000000000000')))
        self.assertEqual((r['ds'],r['fx']),([1,1|2|4|8,0],[0,1]))
        r=self.classify(clean+rec(7,summary('0xFFFFFFFFFFFFFFFE')))
        self.assertEqual((r['ds'][1]&16,r['fx']),(16,[2**64-2,1]))
        r=self.classify(clean+rec(7,summary('0x20')))   # runtime .5 (God of War, session-7)
        self.assertEqual((r['ds'],r['fx']),([1,1|2|4|8|16,0],[0x20,0]))
        for bad in ['0x123456789','0x000000000000002','0x00000000000000200','0x000000000000002g']:
            with self.subTest(effects=bad):
                r=self.classify(clean+rec(7,summary(bad)));self.assertEqual((r['ds'],r['fx']),([0,0,0],[0,0]))

    def write_logs(self,logs,entries,next_value):
        logs.mkdir(parents=True,exist_ok=True)
        for index,text in entries.items():(logs/f'session-{index}.log').write_bytes(text if isinstance(text,bytes) else text.encode())
        if next_value is not None:(logs/'next.txt').write_text(next_value)
    def test_session_search_newest_first(self):
        logs=self.work/'pw/logs'
        self.write_logs(logs,{0:LOGS['crash'],1:report('launcher'),2:LOGS['clean'],3:report('steam-220',1690000000)+rec(1,'x'),
                              4:LOGS['timeout'],5:report('steam-9')},'3\n')
        r=self.h('find',logs,220,1700000000)
        self.assertEqual((r['rc'],r['report']['found'],r['report']['index'],r['report']['name']),(0,1,2,'clean'))
        (logs/'next.txt').write_text('1')
        self.assertEqual(self.h('find',logs,220,1700000000)['report']['index'],0)
        (logs/'next.txt').unlink()
        self.assertEqual(self.h('find',logs,220,1700000000)['report']['index'],4)
        (logs/'next.txt').write_text('garbage')
        self.assertEqual(self.h('find',logs,220,1700000000)['report']['index'],4)
        self.assertEqual(self.h('find',logs,221,1700000000)['report']['found'],0)
        self.assertEqual(self.h('find',self.work/'missing',220,0)['report']['found'],0)
        (logs/'session-6.log').write_bytes(LOGS['clean'].encode()+b'x'*(4*1024*1024))
        (logs/'next.txt').write_text('7')
        r=self.h('find',logs,220,1700000000)['report'];self.assertEqual((r['index'],r['found'],r['name']),(6,1,'unknown'))
        self.assertEqual(self.h('find',logs,220,1700000000)['managed_end'],0)

    def test_recover_resolves_pending_session_once(self):
        r=self.start()
        session=r['session'];pw=self.work/'pw'
        self.write_logs(pw/'logs',{0:LOGS['clean'].replace('time=1700000010','time=1700000003')},'1')
        rec_=self.h('recover',self.private,pw,1700000500)
        self.assertEqual((rec_['rc'],rec_['journal']['session'],rec_['journal']['state'],rec_['journal']['outcome'],rec_['journal']['ended_at']),
                         (0,session,3,OUT['clean'],1700000500))
        self.assertEqual(rec_['managed_end'],0)
        self.assertEqual(self.h('recover',self.private,pw,1700000600)['rc'],1)
        # Return path with an explicit session; no log at all -> no-log.
        r2=self.h('start',self.private,300,0,'--now=1700001000')
        rec_=self.h('recover',self.private,self.work/'nolog',1700001100,'from=prospero-win',f"session={r2['session']}",'exit=0')
        self.assertEqual((rec_['journal']['appid'],rec_['journal']['outcome']),(300,OUT['no_log']))
        # Unknown log outcome falls back to the runtime's exit code.
        r3=self.h('start',self.private,400,0,'--now=1700002000')
        self.write_logs(pw/'logs',{1:report('steam-400',1700002001)+rec(1,'PW_WINE64 loading done by=frame spinner_steps=0')},'2')
        rec_=self.h('recover',self.private,pw,1700002100,'from=prospero-win',f"session={r3['session']}",'exit=3')
        self.assertEqual(rec_['journal']['outcome'],OUT['crash'])
        self.assertEqual(self.h('recover',self.private,pw,1700003000)['rc'],1)

    def test_journal_prune_and_validation(self):
        r=self.h('journal',self.private,40)
        self.assertEqual((r['written'],r['pruned'],r['pending'],r['managed_end']),(40,0,1,0))
        names=sorted(p.name[:8] for p in (self.private/'launch').iterdir())
        self.assertEqual(names,[f'{i:08x}' for i in range(26,41)])
        (self.work/'p2').mkdir(mode=0o700);r=self.h('journal',self.work/'p2',3);self.assertEqual((r['pending'],r['pending_appid']),(0,3))
        launch=self.private/'launch';sid='00000099-0000-4000-8000-000000000000'
        good=json.loads((launch/'00000028-0000-4000-8000-000000000000.json').read_text())
        bad=[{**good,'format':'x'},{**good,'appid':0},{**good,'state':'running'},{**good,'codes':[1,2]},{**good,'codes':[1,2,3,4]},
             {**good,'origin':'home'},{**good,'outcome':'bad'},{**good,'session':'x'},{**good,'appid':-1},{**good,'codes':[1,2,4294967296]}]
        for doc in bad+[good]:
            (launch/f'{sid}.json').write_text(json.dumps(doc))
            self.assertEqual(self.h('journal-read',self.private,sid)['rc'],-1,doc)
        (launch/f'{sid}.json').write_text(json.dumps(good)+' '*5000)
        self.assertEqual(self.h('journal-read',self.private,sid)['rc'],-1)
        (launch/f'{sid}.json').write_text(json.dumps({**good,'session':sid}))
        self.assertEqual(self.h('journal-read',self.private,sid)['rc'],0)
        # Item 67: journals written before the rename (old format name) are still read.
        (launch/f'{sid}.json').write_text(json.dumps({**good,'session':sid,'format':'ps5steam-launch/1'}))
        self.assertEqual(self.h('journal-read',self.private,sid)['rc'],0)
        self.assertEqual(self.h('journal-read',self.private,'../x')['rc'],-1)
        self.assertEqual(self.h('journal-read',self.private,'00000098-0000-4000-8000-000000000000')['rc'],1)

if __name__=='__main__':
    unittest.main()
