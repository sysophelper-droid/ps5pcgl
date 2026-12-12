"""Runtime 0.2.0-ps5steam.4, pad: the fork patches waiting in .local/runtime04/pad (0010 upstream #695 rumble,
0011 [input] stick_deadzone/trigger_deadzone/rumble parser, 0012 the title applying them).

Host only. The generator (src/runtime_prospero.c, capability "deadzone") must write profiles the patched parser
accepts and reads back as written, and the pinned 0.2.0-ps5steam.3 parser must refuse them (so the capability gate
matters). The stick/trigger/rumble numbers asserted by 0012's own C test (tests/test_pw_wine_display.c in the
fork, built and run by docker/runtime/build-title.sh) are checked here against an independent model of the
documented algorithm. Skipped when the patch folder is absent (after integration into third_party/prospero-win
these checks move to tests/test_runtime_prospero.py, see .local/runtime04/pad/INTEGRATION.md)."""
import hashlib
import json
import math
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import tempfile
import unittest
from tests.leak_terms import leak_terms

ROOT=Path(__file__).resolve().parent.parent
PAD=ROOT/'.local/runtime04/pad'
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
SAN=['-fsanitize=address,undefined','-fno-sanitize-recover=undefined']
CAP_RETURN,CAP_EXIT,CAP_STICK,CAP_DUALSENSE,CAP_LIB128,CAP_DEADZONE=1,2,4,8,32,256
PINNED=CAP_RETURN|CAP_EXIT|CAP_STICK|CAP_DUALSENSE|CAP_LIB128
IN_XINPUT,IN_DUALSENSE,IN_KEYBOARD,IN_MIXED=range(4)
PW_OK,PW_ERR_MALFORMED,PW_ERR_UNSUPPORTED=0,-4,-5
E_INPUT=12
PROFILE_FILES=re.compile(r'diff --git a/src/pw_game_profile\.[ch] ')

def parsers(directory,series):
    """The pinned v0.2.0 parsers plus the src/pw_game_profile.{c,h} hunks of each patch in series, in order."""
    out=Path(directory);shutil.copytree(ROOT/'third_party/prospero-win-parsers',out)
    for patch in series:
        parts=re.split(r'(?m)^(?=diff --git )',patch.read_text())
        keep=''.join(p for p in parts if PROFILE_FILES.match(p))
        if keep:subprocess.run(['/usr/bin/patch','-p1','-s','--no-backup-if-mismatch','-d',str(out)],input=keep.encode(),check=True)
    return out/'src'

def build(output,harness,src):
    subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror',*SAN,'-I',str(src),str(harness),
                    *map(str,sorted(Path(src).glob('*.c'))),'-o',str(output)],check=True)

# The documented algorithm of 0012 (native/pw_wine_display.c), written again from its description.
def stick(x,y,percent):
    if not percent:return x,y
    percent=min(percent,50);dx,dy=x-128,y-128
    distance=math.isqrt((dx*dx+dy*dy)<<16);zone=percent*128*256//100;full=127*256
    if distance<=zone:return 128,128
    reach=(distance-zone)*full//(full-zone);out=[]
    for a in (dx,dy):
        s=a*reach;s+=-(distance//2) if s<0 else distance//2
        q=abs(s)//distance*(1 if s>=0 else -1)          # C division truncates toward zero
        out.append(max(-128,min(127,q))+128)
    return tuple(out)
def trigger(v,percent):
    if not percent:return v
    zone=min(percent,50)*255//100
    return 0 if v<=zone else ((v-zone)*255+(255-zone)//2)//(255-zone)
def rumble(level,percent):return level if percent>=100 else (level*percent+50)//100

@unittest.skipUnless((PAD/'patches').is_dir(),'no .local/runtime04/pad/patches')
class RuntimePadPatchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();t=Path(cls.tmp.name)
        # Since the integration of 0.2.0-ps5steam.4 the pad series is in third_party (same files): the .3 parser is the
        # fork without it, the .4 parser the fork with it.
        names={p.name for p in (PAD/'patches').glob('*.patch')}
        pinned=sorted((ROOT/'third_party/prospero-win/patches').glob('*.patch'))
        cls.fork=[p for p in pinned if p.name not in names and p.name[:4]<'0015']   # .5 (0015+): tests/test_runtime05_pad.py
        cls.pad=[p for p in pinned if p.name in names] or sorted((PAD/'patches').glob('*.patch'))
        cls.bin=t/'runtime'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror',*SAN,'-DAPP_PATHS_TEST','-DRUNTIME_PROSPERO_TEST',
                        '-I',str(ROOT/'src'),str(ROOT/'tests/runtime_prospero_harness.c'),str(ROOT/'src/runtime_prospero.c'),
                        str(ROOT/'src/app_paths.c'),str(ROOT/'src/memory_budget.c'),'-o',str(cls.bin)],check=True)
        cls.contract04=t/'contract04';build(cls.contract04,PAD/'tests/pad_tuning_contract.c',parsers(t/'p04',cls.fork+cls.pad))
        cls.contract03=t/'contract03';build(cls.contract03,ROOT/'tests/prospero_contract.c',parsers(t/'p03',cls.fork))
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def setUp(self):self.work=Path(tempfile.mkdtemp(dir=self.tmp.name))
    def tearDown(self):shutil.rmtree(self.work,ignore_errors=True)

    def run_json(self,*argv):
        out=subprocess.run([*map(str,argv)],capture_output=True,env=ENV,timeout=120)
        self.assertEqual(out.returncode,0,out.stderr.decode(errors='replace'))
        return json.loads(out.stdout)
    def render(self,caps,**fields):
        spec=dict(appid=220,name='Half-Life 2',install_dir='/data/ps5steam/games/steam-220',executable='hl2.exe',arch=32,graphics=1)
        spec.update(fields);p=self.work/f'spec{random.random()}.txt'
        p.write_bytes(b''.join(k.encode()+b'='+str(v).encode()+b'\n' for k,v in spec.items()))
        out=self.work/f'p{random.random()}.profile'
        r=self.run_json(self.bin,'render',p,caps,out)
        return r['rc'],(out.read_bytes() if r['rc']==0 else None),out

    def test_lock_numbering_and_provenance(self):
        lock=json.loads((PAD/'patches.json').read_text())
        self.assertEqual(lock['runtime_version'],'0.2.0-ps5steam.4')
        self.assertEqual([p['file'] for p in lock['patches']],[p.name for p in self.pad])
        for entry,path in zip(lock['patches'],self.pad):
            with self.subTest(patch=path.name):
                self.assertEqual(hashlib.sha256(path.read_bytes()).hexdigest(),entry['sha256'])
                self.assertTrue(10<=int(path.name[:4])<=13)             # 0006-0009: video
                self.assertTrue(set(entry['capabilities'])<={'deadzone'})
        head=self.pad[0].read_text()
        self.assertIn('From: Jonathan Litten <80136907+jonnylitten@users.noreply.github.com>',head)
        self.assertIn('(cherry picked from commit 14f106e043098c542e0b14707c8483c7fc1c4869)',head)
        self.assertIn('pad->ops.pad_set_vibration_mode(pad->pad_handle,PW_PAD_PS5_VIBRATION_COMPATIBLE);',head)
        for path in self.pad[1:]:
            text=path.read_text()
            self.assertIn('From: sysophelper <sysophelper@gmail.com>',text)
            [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        # No fork file outside the pad's: 0010 the pad module and its test, 0011 the parser, 0012 the title.
        touched=sorted({f for p in self.pad for f in re.findall(r'(?m)^diff --git a/(\S+) ',p.read_text())})
        self.assertEqual(touched,['docs/CONTROLS.md','native/pw_pad_ps5.c','native/pw_pad_ps5.h','native/pw_wine_display.c',
                                  'native/pw_wine_display.h','native/wine64_main.c','src/pw_game_profile.c','src/pw_game_profile.h',
                                  'tests/test_pw_game_profile.c','tests/test_pw_pad_ps5.c','tests/test_pw_wine_display.c'])

    def test_generator_output_reads_back_through_the_patched_parser(self):
        for mode,extra in ((IN_XINPUT,{}),(IN_DUALSENSE,{}),(IN_KEYBOARD,{'mouse_stick':3})):
            for dz,tdz,rb in ((35,20,40),(50,50,0),(1,0,100),(0,0,100),(0,7,99)):
                with self.subTest(mode=mode,deadzone=dz,trigger=tdz,rumble=rb):
                    rc,text,path=self.render(PINNED|CAP_DEADZONE,input_mode=mode,deadzone=dz,trigger_deadzone=tdz,rumble=rb,**extra)
                    self.assertEqual(rc,0)
                    self.assertEqual(b'stick_deadzone = %d\n'%dz in text,bool(dz))
                    self.assertEqual(b'trigger_deadzone = %d\n'%tdz in text,bool(tdz))
                    self.assertEqual(b'rumble = %d\n'%rb in text,rb!=100)
                    r=self.run_json(self.contract04,'profile',path)
                    self.assertEqual(r['status'],PW_OK,text)
                    e=r['own']
                    self.assertEqual((e['stick_deadzone'],e['trigger_deadzone'],e['rumble']),(dz,tdz,rb))
                    old=self.run_json(self.contract03,'profile',path)['status']
                    if dz or tdz or rb!=100:self.assertIn(old,(PW_ERR_UNSUPPORTED,PW_ERR_MALFORMED))  # .3 refuses: the gate
                    else:self.assertEqual(old,PW_OK)
        # Without the capability nothing is written, and both parsers take the profile.
        rc,text,path=self.render(PINNED,deadzone=35,trigger_deadzone=20,rumble=40)
        self.assertEqual(rc,0);self.assertNotIn(b'deadzone',text);self.assertNotIn(b'rumble',text)
        self.assertEqual(self.run_json(self.contract03,'profile',path)['status'],PW_OK)
        self.assertEqual(self.run_json(self.contract04,'profile',path)['own']['rumble'],100)
        for field,value in (('deadzone',51),('trigger_deadzone',51),('rumble',101)):
            self.assertEqual(self.render(PINNED|CAP_DEADZONE,**{field:value})[0],E_INPUT)

    def test_preset_then_profile_as_the_title(self):
        d=self.work/'input';d.mkdir()
        (d/'pad.input').write_text('[input]\nmode = xinput\nstick_deadzone = 10\ntrigger_deadzone = 5\nrumble = 70\n')
        p=self.work/'g.profile'
        p.write_text('[application]\nid = g\nname = G\nexecutable = C:\\g.exe\nworking_directory = C:\\\nprefix = default\n'
                     'runtime = wine-wow64\narchitecture = pe64\ngraphics = dxvk\n[input]\npreset = pad\nrumble = 30\n')
        r=self.run_json(self.contract04,'profile',p,d)
        self.assertEqual((r['status'],r['preset_status']),(PW_OK,PW_OK))
        e=r['effective'];self.assertEqual((e['mode'],e['stick_deadzone'],e['trigger_deadzone'],e['rumble']),(1,10,5,30))
        for bad in ('stick_deadzone = 51','trigger_deadzone = 99','rumble = 101','rumble = -1','rumble = 5%','stick_deadzone =',
                    'rumble = 1\nrumble = 2'):
            with self.subTest(bad=bad):
                f=self.work/'bad.input';f.write_text('[input]\n%s\n'%bad)
                self.assertEqual(self.run_json(self.contract04,'input',f)['status'],PW_ERR_MALFORMED)

    def test_title_numbers_match_the_documented_algorithm(self):
        """Every stick, trigger and rumble value 0012's C test asserts, against the model above."""
        text=self.pad[2].read_text()
        sticks=re.findall(r'stick_is\(tuned_stick\((\d+), (\d+), (\d+)\), (\d+), (\d+)\)',text)
        triggers=re.findall(r'pw_wine_trigger_deadzone\((\d+), (\d+)\) == (\d+)',text)
        rumbles=re.findall(r'pw_wine_rumble_strength\((\d+), (\d+)\) == (\d+)',text)
        self.assertGreaterEqual((len(sticks),len(triggers),len(rumbles)),(15,6,8))
        for x,y,p,ex,ey in sticks:self.assertEqual(stick(int(x),int(y),int(p)),(int(ex),int(ey)),(x,y,p))
        for v,p,e in triggers:self.assertEqual(trigger(int(v),int(p)),int(e),(v,p))
        for v,p,e in rumbles:self.assertEqual(rumble(int(v),int(p)),int(e),(v,p))
        # The loops of that test: monotone, edges reach the edges, for every dead zone 1..50.
        for p in range(1,51):
            xs=[stick(x,128,p)[0] for x in range(256)];self.assertEqual(xs,sorted(xs));self.assertEqual((xs[0],xs[255]),(0,255))
            self.assertEqual(stick(128,255,p),(128,255))
            ts=[trigger(v,p) for v in range(256)];self.assertEqual(ts,sorted(ts));self.assertEqual(ts[255],255)
        # Inside the zone (round) the stick is centred; with 0 nothing changes.
        self.assertEqual(stick(146,146,20),(128,128));self.assertEqual(stick(129,127,0),(129,127))
