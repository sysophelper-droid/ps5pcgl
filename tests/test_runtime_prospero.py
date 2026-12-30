"""prospero-win generator, runtime check and prefix copy (src/runtime_prospero.c).

Every generated profile, preset and profiles.lst is fed through the pinned
prospero-win v0.2.0 parsers (third_party/prospero-win-parsers) so a strict
runtime refusal is caught on the host."""
import errno
import hashlib
import json
import os
from pathlib import Path
import random
import re
import shutil
import stat
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parent.parent
# A local candidate can have package pins before the app's two headers move at publish.
FORK=json.loads((ROOT/'third_party/prospero-win/UPSTREAM.json').read_text())['fork']
VERSION=FORK['runtime_version']
if (VERSION=='0.2.0-ps5pcgl.47' and not (ROOT/'dist/release'/('runtime-'+VERSION)/'release.json').exists()
        and '#define RUNTIME_PIN_VERSION "0.2.0-ps5pcgl.46"' in (ROOT/'src/runtime_pin_data.h').read_text()):
    VERSION=FORK['previous_runtime_versions'][-1]
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
SAN=['-fsanitize=address,undefined','-fno-sanitize-recover=undefined']
CAP_RETURN,CAP_EXIT,CAP_STICK,CAP_DUALSENSE,CAP_MENU,CAP_LIB128,CAP_VKD3D=1,2,4,8,16,32,64
MANIFEST_FLAGS={'stall_hint','hud_xl','pad_switch','steam_online','debug_registers'}
CAP_WINE_DEBUG=512   # [debug] winedebug: the title's own key since v0.2.0 (implied by runtime version 0.2.0 / 0.2.0-*)
GFX_AUTO,GFX_GDI,GFX_DXVK,GFX_OPENGL,GFX_D3D12,GFX_WINED3D=range(6)
CAP_CHILD_PROCESSES,CAP_WINE_D3D_CONFIG=1<<29,1<<30   # runtime .23 (night 2026-11-16/17: C39, B27)
IN_XINPUT,IN_DUALSENSE,IN_KEYBOARD,IN_MIXED=range(4)
E=dict(ARGUMENT=1,APPID=2,NAME=3,INSTALL_DIR=4,EXECUTABLE=5,WORKING_DIR=6,PATH_LONG=7,ARGUMENTS=8,DLL=9,ARCH=10,
       GRAPHICS=11,INPUT=12,KEY=13,PRESET=14,UNSUPPORTED=15,DISPLAY=16,TOO_LARGE=17,ENV=18)
PW_OK,PW_ERR_MALFORMED,PW_ERR_UNSUPPORTED,PW_ERR_LIMIT=0,-4,-5,-7
BUTTONS=['cross','circle','square','triangle','l1','r1','l2','r2','l3','r3','up','down','left','right','options','create','touchpad']
KEYS=['a','z','0','9','f1','f9','f10','f24','space','enter','escape','tab','backspace','shift','ctrl','alt','pause','pageup',
      'pagedown','end','home','left','up','right','down','insert','delete','semicolon','equals','comma','minus','period','slash',
      'backquote','lbracket','backslash','rbracket','quote','vk:0x5b','vk:0xa0','mouse_left','mouse_right','mouse_middle','none']
BAD_KEYS=['A','F1','f0','f25','f100','vk:0x00','vk:0x5B','vk:5b','pgup','mouse','space ','','x y']

def manifest(files,version='0.2.0-ps5steam1',caps=None,sizes=True):
    doc={'version':version,'files':[{'path':p,'sha256':hashlib.sha256(d).hexdigest(),'exec':e,**({'size':len(d)} if sizes else {})}
                                    for p,(d,e) in files.items()]}
    if caps is not None: doc['capabilities']=caps
    return json.dumps(doc,indent=1)

def fork_parsers(directory,last=None,name='fork-parsers'):
    """The pinned v0.2.0 parsers plus our fork's title-side parser changes (src/pw_game_profile.{c,h} hunks of
    third_party/prospero-win/patches, e.g. 0003: stick keys and mode = dualsense). last = highest patch number taken
    (14: the parser of runtime 0.2.0-ps5steam.4). Returns the source folder."""
    out=Path(directory)/name;shutil.copytree(ROOT/'third_party/prospero-win-parsers',out)
    for patch in sorted((ROOT/'third_party/prospero-win/patches').glob('*.patch')):
        if last is not None and int(patch.name[:4])>last: continue
        parts=re.split(r'(?m)^(?=diff --git )',patch.read_text())
        # 0056: pw_game_profile.h includes the overlay's word list (src/pw_overlay_text.h, header only); 0058: the stall
        # overlay's keys and their rule (src/pw_stall_text.h, header only); 0059: [url]'s keys (src/pw_url_text.h); 0074 (runtime
        # .23, B27): the WINE_D3D_CONFIG grammar (src/pw_wine_d3d_config.h, header only)
        keep=''.join(p for p in parts if re.match(r'diff --git a/src/(pw_game_profile\.[ch]|pw_overlay_text\.h|pw_stall_text\.h|pw_url_text\.h|pw_wine_d3d_config\.h) ',p))
        if keep:subprocess.run(['/usr/bin/patch','-p1','-s','--no-backup-if-mismatch','-d',str(out)],input=keep.encode(),check=True)
    return out/'src'

def build_contract(output,parsers,sanitize=True):
    subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror',*(SAN if sanitize else []),'-I',str(parsers),
                    str(ROOT/'tests/prospero_contract.c'),*map(str,sorted(Path(parsers).glob('*.c'))),'-o',str(output)],check=True)

class RuntimeProsperoTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();t=Path(cls.tmp.name)
        cls.bin=t/'runtime';cls.contract=t/'contract'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror',*SAN,'-DAPP_PATHS_TEST','-DRUNTIME_PROSPERO_TEST',
                        '-I',str(ROOT/'src'),str(ROOT/'tests/runtime_prospero_harness.c'),str(ROOT/'src/runtime_prospero.c'),
                        str(ROOT/'src/app_paths.c'),str(ROOT/'src/memory_budget.c'),'-o',str(cls.bin)],check=True)
        build_contract(cls.contract,ROOT/'third_party/prospero-win-parsers/src')
        cls.fork_contract=t/'fork-contract';build_contract(cls.fork_contract,fork_parsers(t))
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def setUp(self):self.work=Path(tempfile.mkdtemp(dir=self.tmp.name))
    def tearDown(self):shutil.rmtree(self.work,ignore_errors=True)
    def test_prefix_steamclient_registry_key(self):
        """gbe steamclient mode without its loader process: HKCU\\Software\\Valve\\Steam\\ActiveProcess in user.reg
        names gbe's steamclient for Valve's steam_api; the rest of the registry stays byte for byte."""
        prefix=Path(self.tmp.name)/'prefix-sc';prefix.mkdir(exist_ok=True);reg=prefix/'user.reg'
        head='WINE REGISTRY Version 2\n;; All keys relative to \\\\User\\\\S-1-5-21-0-0-0-1000\n\n#arch=win64\n\n'
        other='[Software\\\\Wine] 1700000000\n#time=1d\n"Version"="win10"\n\n'
        stale='[software\\\\valve\\\\steam\\\\activeprocess] 1600000000\n"pid"=dword:00001234\n"SteamClientDll"="C:\\\\old.dll"\n\n'
        tail='[Software\\\\Valve\\\\Steam\\\\ActiveProcessX] 1\n"keep"="1"\n'
        reg.write_text(head+other+stale+tail)
        a='Z:\\data\\ps5steam\\games\\steam-310560\\.ps5steam-steamclient\\steamclient.dll';b=a.replace('steamclient.dll','steamclient64.dll')
        r=self.h('steamclient',prefix,a,b,'0x20')
        self.assertEqual((r['rc'],r['managed_end']),(0,0))
        text=reg.read_text()
        self.assertTrue(text.startswith(head+other))
        self.assertIn(tail,text)
        self.assertNotIn('old.dll',text);self.assertNotIn('00001234',text)
        self.assertEqual(text.lower().count('[software\\\\valve\\\\steam\\\\activeprocess]'),1)
        block=text[text.index('[Software\\\\Valve\\\\Steam\\\\ActiveProcess] '):]
        self.assertIn('"pid"=dword:00000020\n',block)
        self.assertIn('"ActiveUser"=dword:771f810d\n',block)
        self.assertIn('"SteamClientDll"="Z:\\\\data\\\\ps5steam\\\\games\\\\steam-310560\\\\.ps5steam-steamclient\\\\steamclient.dll"\n',block)
        self.assertIn('steamclient64.dll"\n"Universe"="Public"\n',block)
        self.assertEqual(stat.S_IMODE(reg.stat().st_mode),0o666)
        # Again: the key is replaced, not added twice; removal leaves the rest as it was.
        self.assertIn(self.h('steamclient',prefix,a,b,'0x20')['rc'],(0,1))   # 1: same text (same second)
        self.assertEqual(reg.read_text().lower().count('activeprocess]'),1)
        self.assertEqual(self.h('steamclient',prefix)['rc'],0)
        self.assertEqual(reg.read_text(),head+other+tail)
        self.assertEqual(self.h('steamclient',prefix)['rc'],1)      # nothing to remove
        # Refused: non-ASCII path, a quote is escaped, no user.reg, not a Wine registry.
        self.assertEqual((self.h('steamclient',prefix,'Z:\\gra\u0142.dll',b,'32')['errno']),errno.EINVAL)
        self.assertEqual(self.h('steamclient',prefix,'Z:\\a"b.dll',b,'32')['rc'],0)
        self.assertIn('"SteamClientDll"="Z:\\\\a\\"b.dll"',reg.read_text())
        self.assertEqual(self.h('steamclient',Path(self.tmp.name)/'none',a,b,'32')['errno'],errno.ENOENT)
        fresh=Path(self.tmp.name)/'prefix-fresh';fresh.mkdir(exist_ok=True)
        self.assertEqual(self.h('steamclient',fresh)['rc'],1)            # nothing to remove, nothing created
        self.assertFalse((fresh/'user.reg').exists())
        self.assertEqual(self.h('steamclient',fresh,a,b,'0x20')['rc'],0)  # Wine never ran: header + key
        self.assertTrue((fresh/'user.reg').read_text().startswith('WINE REGISTRY Version 2\n'))
        self.assertIn('"pid"=dword:00000020',(fresh/'user.reg').read_text())
        reg.write_text('REGEDIT4\n');self.assertEqual(self.h('steamclient',prefix,a,b,'32')['errno'],errno.EINVAL)

    def h(self,*args):
        out=subprocess.run([str(self.bin),*map(str,args)],capture_output=True,env=ENV,timeout=120)
        self.assertEqual(out.returncode,0,out.stderr.decode(errors='replace'))
        return json.loads(out.stdout)
    def parse(self,kind,path,*extra):
        out=subprocess.run([str(self.contract),kind,str(path),*map(str,extra)],capture_output=True,env=ENV,timeout=60)
        self.assertEqual(out.returncode,0,out.stderr.decode(errors='replace'))
        return json.loads(out.stdout.decode('utf-8','replace'))
    def spec(self,**fields):
        base=dict(appid=220,name='Half-Life 2',install_dir='/data/ps5steam/games/steam-220',executable='hl2.exe',arch=32,graphics=GFX_DXVK)
        base.update(fields)
        p=self.work/f'spec{random.random()}.txt'
        with open(p,'wb') as f:
            for k,v in base.items():
                f.write(k.encode()+b'='+(v if isinstance(v,bytes) else str(v).encode())+b'\n')
        return p
    def render(self,caps=0,**fields):
        out=self.work/f'p{random.random()}.profile'
        r=self.h('render',self.spec(**fields),caps,out)
        self.assertEqual(r['managed_end'],0)
        return r['rc'],(out.read_bytes() if r['rc']==0 else None),out
    def presets_dir(self,caps=0):
        d=self.work/'input';d.mkdir(exist_ok=True)
        for i in range(4):
            r=self.h('preset',i,caps,d/'tmp.input')
            if r['rc']==0:(d/'tmp.input').rename(d/(r['name']+'.input'))
        return d
    def contract_ok(self,path,presets=None):
        r=self.parse('profile',path,*( [presets] if presets else []))
        self.assertEqual(r['status'],PW_OK,path.read_text(errors='replace'))
        self.assertEqual(r['launch_mode'],2);self.assertEqual(r['launch_refused'],0)
        self.assertGreaterEqual(r['argument_words'],0);self.assertEqual(r['hostdir_status'],0)
        return r

    # ---- generator vs the runtime's own parser ------------------------------------
    def test_vkd3d_present_wait_line_only_on_a_runtime_16(self):
        """Runtime .16 (fork 0051): VKD3D_DISABLE_EXTENSIONS=VK_KHR_present_wait (Horizon Zero Dawn) is written only with
        the vkd3d_env capability (an older parser refuses VKD3D_), as one of the five env lines; never twice."""
        cap=self.h('capbits','vkd3d_env')['bits'][0]
        line=b'env = VKD3D_DISABLE_EXTENSIONS=VK_KHR_present_wait,VK_EXT_descriptor_buffer\n'
        rc,text,_=self.render(0,vkd3d_no_present_wait=1);self.assertEqual(rc,0);self.assertNotIn(b'VKD3D_',text)
        rc,text,_=self.render(cap,vkd3d_no_present_wait=1);self.assertEqual(rc,0);self.assertIn(b'[debug]\n',text);self.assertIn(line,text)
        rc,text,_=self.render(cap,vkd3d_no_present_wait=0);self.assertEqual(rc,0);self.assertNotIn(b'VKD3D_',text)
        self.assertEqual(self.render(cap,vkd3d_no_present_wait=2)[0]!=0,True)
        # A profile's own VKD3D_ line: refused without the capability (an older parser refuses it), kept with it and
        # never doubled by the HZD line.
        self.assertNotEqual(self.render(0,env='VKD3D_CONFIG=no_upload_hvv')[0],0)
        rc,text,_=self.render(cap,env='VKD3D_DISABLE_EXTENSIONS=VK_EXT_mesh_shader',vkd3d_no_present_wait=1);self.assertEqual(rc,0)
        self.assertIn(b'env = VKD3D_DISABLE_EXTENSIONS=VK_EXT_mesh_shader\n',text);self.assertNotIn(line,text)

    def test_profiles_for_every_mode_parse_in_pinned_runtime(self):
        presets=self.presets_dir()
        cases=[(GFX_AUTO,64,IN_XINPUT,'auto',''),(GFX_GDI,32,IN_KEYBOARD,'gdi',''),(GFX_DXVK,32,IN_MIXED,'dxvk','d3d8,d3d9,d3d10core,d3d11,dxgi=n'),
               (GFX_OPENGL,32,IN_XINPUT,'opengl','opengl32=n'),(GFX_D3D12,64,IN_XINPUT,'d3d12','d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b')]
        for gfx,arch,mode,label,effective in cases:
            with self.subTest(label=label):
                caps=CAP_VKD3D if gfx==GFX_D3D12 else 0
                rc,text,path=self.render(caps,graphics=gfx,arch=arch,input_mode=mode,executable='bin/win32/Game.EXE',
                                         arguments='-novid -w 1920 "-name x"',working_dir='bin',
                                         **({'preset':'ps5steam-arrows','button.r2':'mouse_left'} if mode==IN_MIXED else {}))
                self.assertEqual(rc,0)
                r=self.contract_ok(path,presets)
                self.assertEqual(r['id'],'steam-220');self.assertEqual(r['prefix'],'steam-220');self.assertEqual(r['runtime'],'wine-wow64')
                self.assertEqual(r['executable'],'Z:\\data\\ps5steam\\games\\steam-220\\bin\\win32\\Game.EXE')
                self.assertEqual(r['working_directory'],'Z:\\data\\ps5steam\\games\\steam-220\\bin')
                self.assertEqual(r['hostdir'],'/data/ps5steam/games/steam-220/bin')
                self.assertEqual(r['architecture'],1 if arch==32 else 2)
                self.assertEqual(r['graphics'],{'auto':0,'gdi':1,'dxvk':2,'opengl':4,'d3d12':2}[label])
                self.assertEqual(r['effective_dll'],effective)
                self.assertEqual(r['argument_words'],4)
                self.assertEqual((r['width'],r['height'],r['show_fps']),(1920,1080,0))
                self.assertEqual(r['input']['mode'],0 if mode==IN_KEYBOARD else 1)
                if mode==IN_MIXED:
                    self.assertEqual(r['preset_status'],0)
                    self.assertEqual(r['input']['bindings'][7],[0x200,3,0])     # r2 = mouse_left (profile line)
                    self.assertEqual(r['input']['bindings'][0],[0x4000,2,13])   # cross = enter (from preset)

    def test_display_runtime_and_input_options(self):
        rc,text,path=self.render(desktop='1280x720',scaling=2,view_desktop=1,show_fps=1,cpu=2,thread_scheduling=1,shared_input=1,
                                 fast_clock=1,input_mode=IN_KEYBOARD,mouse_stick=3,mouse_speed=2400,**{'button.cross':'space','button.touchpad':'vk:0x5b','button.l2':'none'})
        self.assertEqual(rc,0)
        r=self.contract_ok(path)
        self.assertEqual((r['width'],r['height'],r['scaling'],r['view'],r['show_fps']),(1280,720,2,1,1))
        self.assertEqual((r['cpu'],r['thread_scheduling'],r['shared_input'],r['fast_clock']),(2,1,1,1))
        self.assertEqual((r['input']['mode'],r['input']['mouse'],r['input']['mouse_speed']),(0,2,2400))
        self.assertEqual(r['input']['bindings'][0],[0x4000,2,0x20]);self.assertEqual(r['input']['bindings'][16],[0x100000,2,0x5b])
        self.assertEqual(r['input']['bindings'][6],[0x100,1,0])
        self.assertIn(b'; PS5 PC Game Launcher: Steam app 220.',text)

    def fork_parse(self,path):
        out=subprocess.run([str(self.fork_contract),'profile',str(path)],capture_output=True,env=ENV,timeout=60)
        self.assertEqual(out.returncode,0,out.stderr.decode(errors='replace'))
        return json.loads(out.stdout.decode('utf-8','replace'))

    def test_four_three_desktops_fit_in_fork(self):
        for w,h in ((1024,768),(1152,864),(1280,960)):
            rc,text,path=self.render(desktop=f'{w}x{h}',scaling=0)
            self.assertEqual(rc,0)
            self.assertIn(f'[display]\ndesktop = {w}x{h}\nscaling = fit\n'.encode(),text)
            parsed=self.fork_parse(path)
            self.assertEqual((parsed['status'],parsed['width'],parsed['height'],parsed['scaling']),(PW_OK,w,h,0))

    def test_profile_game_runtime_options_and_env_parse_in_pinned_and_fork_runtime(self):
        """"Profil gry" -> Opcje runtime: every value the editor offers, five [debug] env lines; the pinned v0.2.0 parser
        and our fork's parser (patched pw_game_profile) both accept the profile and read the same values."""
        env=['DXVK_LOG_LEVEL=none','PW_NATIVE_PROFILE=1','MESA_DEBUG=silent','RADV_PERFTEST=sam,nggc','VK_LOADER_DEBUG=error']
        sizes=['','1280x720','1600x900','1920x1080','2560x1440','3840x2160']
        for i,desktop in enumerate(sizes):
            fields=dict(desktop=desktop,scaling=i%3,view_desktop=i%2,show_fps=(i+1)%2,cpu=i%3,thread_scheduling=i%2,
                        shared_input=(i+1)%2,fast_clock=i%2,arch=32 if i%2 else 64)
            if not desktop: del fields['desktop']
            spec_path=self.spec(**fields)
            with open(spec_path,'ab') as f:
                for e in env[:i]: f.write(b'env='+e.encode()+b'\n')
            out=self.work/f'rt{i}.profile'
            r=self.h('render',spec_path,CAP_RETURN|CAP_EXIT|CAP_STICK|CAP_LIB128|CAP_DUALSENSE,out)
            self.assertEqual((r['rc'],r['managed_end']),(0,0))
            text=out.read_bytes()
            self.assertEqual(text.count(b'\n[debug]\n'),1 if i else 0)
            for parsed in (self.contract_ok(out),self.fork_parse(out)):
                with self.subTest(desktop=desktop,parser=len(parsed)):
                    self.assertEqual(parsed['status'],PW_OK,text)
                    w,h=map(int,(desktop or '1920x1080').split('x'))
                    self.assertEqual((parsed['width'],parsed['height'],parsed['scaling'],parsed['view'],parsed['show_fps']),
                                     (w,h,i%3,i%2,(i+1)%2))
                    self.assertEqual((parsed['cpu'],parsed['thread_scheduling'],parsed['shared_input'],parsed['fast_clock']),
                                     (i%3,i%2,(i+1)%2,i%2))
                    self.assertEqual([e['name']+'='+e['value'] for e in parsed['env']],env[:i])
                    for e in env[:i]:self.assertIn(e,parsed['title_env'])
        # Six lines, a refused or duplicate name, a HUD next to the FPS counter: the generator refuses (RUNTIME_E_ENV).
        for extra,fields in [(env+['ZINK_DEBUG=x'],{'env_count':6}),(['WINEDEBUG=+all'],{}),(['PW_VK_BATCH=0'],{}),
                             (['DXVK_HUD=fps'],{'show_fps':1}),(['PW_X=1','PW_X=2'],{}),(['PW_X=a b'],{})]:
            with self.subTest(env=extra):
                spec_path=self.spec(**fields)
                with open(spec_path,'ab') as f:
                    for e in extra[:5]: f.write(b'env='+e.encode()+b'\n')
                    if 'env_count' in fields: f.write(b'env_count=6\n')
                r=self.h('render',spec_path,0,self.work/'refused.profile');self.assertEqual(r['rc'],E['ENV'])

    def test_wine_debug_is_written_only_for_the_capability_and_both_parsers_take_it(self):
        """"Opcje runtime" -> Log diagnostyczny Wine: [debug] winedebug = <channels> only with RUNTIME_CAP_WINE_DEBUG (else no
        key at all, the title keeps its own WINEDEBUG); the pinned v0.2.0 parser and our fork's read the same channels,
        next to [debug] env lines in the one [debug] section."""
        self.assertEqual(self.h('capbits','wine_debug')['bits'],[CAP_WINE_DEBUG])
        pinned=CAP_RETURN|CAP_EXIT|CAP_STICK|CAP_LIB128|CAP_DUALSENSE
        for channels in ('err+all,+seh,+loaddll,+process','warn+all,+seh,+loaddll,+process,+file,+module','-all','w'*95):
            for env in ([],['PW_NATIVE_PROFILE=1','DXVK_LOG_LEVEL=none']):
                with self.subTest(channels=channels,env=env):
                    spec_path=self.spec(winedebug=channels)
                    with open(spec_path,'ab') as f:
                        for e in env: f.write(b'env='+e.encode()+b'\n')
                    out=self.work/'wd.profile'
                    self.assertEqual(self.h('render',spec_path,pinned|CAP_WINE_DEBUG,out)['rc'],0)
                    text=out.read_bytes()
                    self.assertEqual(text.count(b'\n[debug]\n'),1)
                    self.assertIn(b'\n[debug]\nwinedebug = '+channels.encode()+b'\n',text)
                    for parsed in (self.contract_ok(out),self.fork_parse(out)):
                        self.assertEqual(parsed['status'],PW_OK,text)
                        self.assertEqual(parsed['winedebug'],channels)
                        self.assertEqual([e['name']+'='+e['value'] for e in parsed['env']],env)
                    # Without the capability: no winedebug key, the rest of the profile unchanged.
                    self.assertEqual(self.h('render',spec_path,pinned,out)['rc'],0)
                    without=out.read_bytes()
                    self.assertNotIn(b'winedebug',without)
                    self.assertEqual(without.count(b'\n[debug]\n'),1 if env else 0)
                    self.assertEqual(self.contract_ok(out)['winedebug'],'')
        # Off (empty): nothing written, whatever the runtime declares.
        rc,text,_=self.render(pinned|CAP_WINE_DEBUG);self.assertEqual(rc,0);self.assertNotIn(b'[debug]',text)
        # Outside our charset or over 95 bytes: the generator refuses before the title would (RUNTIME_E_ENV).
        for bad in ('+SEH','err+all;x','+seh, +file','a=b','x.y','+seh:x'):
            with self.subTest(bad=bad):
                rc,_,_=self.render(pinned|CAP_WINE_DEBUG,winedebug=bad);self.assertEqual(rc,E['ENV'])
        self.assertEqual(self.h('wdcheck','w'*95,'w'*96,'','-all','+relay,-d3d','A'),[1,0,0,1,1,0])

    def test_pad_tuning_keys_follow_the_deadzone_capability(self):
        """Runtime 0.2.0-ps5steam.4 ([input] tuning of Playden's "settings-input-tuning" contract): stick_deadzone and
        trigger_deadzone 0..50, rumble 0..100, defaults (0, 0, 100) never written; without the capability nothing."""
        CAP_DEADZONE=256
        rc,text,path=self.render(0,deadzone=30,trigger_deadzone=10,rumble=40)
        self.assertEqual(rc,0);self.assertNotIn(b'deadzone',text);self.assertNotIn(b'rumble',text);self.contract_ok(path)
        rc,text,_=self.render(CAP_DEADZONE,deadzone=30,trigger_deadzone=10,rumble=40);self.assertEqual(rc,0)
        self.assertIn(b'mode = xinput\nstick_deadzone = 30\ntrigger_deadzone = 10\nrumble = 40\n',text)
        rc,text,_=self.render(CAP_DEADZONE);self.assertEqual(rc,0)
        self.assertNotIn(b'deadzone',text);self.assertNotIn(b'rumble',text)      # runtime_spec_init: rumble 100
        rc,text,_=self.render(CAP_DEADZONE,rumble=0);self.assertEqual(rc,0);self.assertIn(b'rumble = 0\n',text)
        rc,text,_=self.render(CAP_DEADZONE,deadzone=50,trigger_deadzone=50,rumble=100);self.assertEqual(rc,0)
        self.assertIn(b'stick_deadzone = 50\ntrigger_deadzone = 50\n',text);self.assertNotIn(b'rumble',text)
        for field,value in (('deadzone',51),('trigger_deadzone',51),('rumble',101)):
            with self.subTest(field=field):
                rc,_,_=self.render(CAP_DEADZONE,**{field:value});self.assertEqual(rc,E['INPUT'])

    def test_runtime_05_keys_follow_their_capabilities_and_the_04_parser_refuses_them(self):
        """docs/RUNTIME_05.md section 0: trigger_rumble / trigger_resistance (0..100) and light_bar = RRGGBB only with
        ds_extras, switch = 1 and switch_preset only with input_switch; defaults never written. The parser of runtime .4
        (fork patches up to 0014) refuses the whole profile with any of them - the reason for the capability gate."""
        CAP_DS_EXTRAS,CAP_DS_SUMMARY,CAP_INPUT_SWITCH=self.h('capbits','ds_extras','ds_summary','input_switch')['bits']
        self.assertEqual((CAP_DS_EXTRAS,CAP_DS_SUMMARY,CAP_INPUT_SWITCH),(4096,8192,16384))
        fields=dict(trigger_rumble=40,trigger_resistance=25,light_bar='ff6000',input_switch=1,switch_preset='ps5steam-arrows')
        base=CAP_RETURN|CAP_EXIT|CAP_STICK|CAP_DUALSENSE|CAP_LIB128|256
        # Without the capabilities: none of the keys, and the .4 parser takes the profile.
        rc,text,path=self.render(base,**fields);self.assertEqual(rc,0)
        for key in (b'trigger_',b'light_bar',b'switch'):self.assertNotIn(key,text)
        self.contract_ok(path)
        old=fork_parsers(self.work,last=14,name='fork-04');old_bin=self.work/'contract-04';build_contract(old_bin,old,sanitize=False)
        def parse04(path):
            out=subprocess.run([str(old_bin),'profile',str(path)],capture_output=True,env=ENV,timeout=60)
            self.assertEqual(out.returncode,0,out.stderr);return json.loads(out.stdout)['status']
        self.assertEqual(parse04(path),PW_OK)
        rc,text,path=self.render(base|CAP_DS_EXTRAS|CAP_INPUT_SWITCH,**fields);self.assertEqual(rc,0)
        self.assertIn(b'mode = xinput\ntrigger_rumble = 40\ntrigger_resistance = 25\nlight_bar = FF6000\nswitch = 1\n'
                      b'switch_preset = ps5steam-arrows\n',text)
        self.assertIn(parse04(path),(PW_ERR_UNSUPPORTED,PW_ERR_MALFORMED))
        for key,value in (('trigger_rumble',40),('trigger_resistance',25),('light_bar','000000'),('input_switch',1)):
            with self.subTest(refused_by_04=key):
                rc,text,path=self.render(base|CAP_DS_EXTRAS|CAP_INPUT_SWITCH,**{key:value});self.assertEqual(rc,0)
                self.assertIn(parse04(path),(PW_ERR_UNSUPPORTED,PW_ERR_MALFORMED),text)
        rc,text,_=self.render(base|CAP_DS_EXTRAS|CAP_INPUT_SWITCH,light_bar='000000');self.assertIn(b'light_bar = 000000\n',text)
        # One capability alone: only its own keys.
        rc,text,_=self.render(base|CAP_DS_EXTRAS,**fields);self.assertEqual(rc,0)
        self.assertIn(b'light_bar = FF6000\n',text);self.assertNotIn(b'switch',text)
        rc,text,_=self.render(base|CAP_INPUT_SWITCH,**fields);self.assertEqual(rc,0)
        self.assertIn(b'switch = 1\nswitch_preset = ps5steam-arrows\n',text);self.assertNotIn(b'trigger_',text);self.assertNotIn(b'light_bar',text)
        # Defaults (0, no colour, switch off): no line; switch off drops its preset too; switch without a preset: one line.
        rc,text,_=self.render(base|CAP_DS_EXTRAS|CAP_INPUT_SWITCH,switch_preset='ps5steam-wasd');self.assertEqual(rc,0)
        for key in (b'trigger_',b'light_bar',b'switch'):self.assertNotIn(key,text)
        rc,text,_=self.render(base|CAP_INPUT_SWITCH,input_switch=1);self.assertEqual(rc,0)
        self.assertIn(b'switch = 1\n',text);self.assertNotIn(b'switch_preset',text)
        # Ranges and names: refused before the title would.
        for key,value,code in (('trigger_rumble',101,'INPUT'),('trigger_resistance',255,'INPUT'),('light_bar','1000000','INPUT'),
                               ('input_switch',2,'INPUT'),('switch_preset','ps5steam-xinput','PRESET'),('switch_preset','arrows','PRESET'),
                               ('light_bar_set',2,'INPUT')):
            with self.subTest(key=key,value=value):
                rc,_,_=self.render(base|CAP_DS_EXTRAS|CAP_INPUT_SWITCH,**{key:value});self.assertEqual(rc,E[code])
        rc,_,_=self.render(CAP_INPUT_SWITCH,input_switch=1,switch_preset='ps5steam-wasd');self.assertEqual(rc,E['UNSUPPORTED'])  # no stick keys
        # A runtime .5 manifest declares them by name.
        d,_=self.runtime_dir(['return','deadzone','ds_extras','ds_summary','input_switch'],version='0.2.0-ps5steam.5')
        self.assertEqual(self.h('check',d,0)['caps'],CAP_RETURN|256|CAP_WINE_DEBUG|CAP_DS_EXTRAS|CAP_DS_SUMMARY|CAP_INPUT_SWITCH)
        # Once the fork carries the .5 parser (patches after 0014 with these keys), it takes the same profile.
        patches=[p for p in (ROOT/'third_party/prospero-win/patches').glob('*.patch') if int(p.name[:4])>14]
        if any(b'trigger_rumble' in p.read_bytes() for p in patches) and any(b'switch_preset' in p.read_bytes() for p in patches):
            rc,text,path=self.render(base|CAP_DS_EXTRAS|CAP_INPUT_SWITCH,**fields)
            self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)

    def test_runtime_06_mouse_bindings_follow_mouse_wheel_and_the_05_parser_refuses_them(self):
        """docs/RUNTIME_06.md section 0 (0021): <button> / <stick key> = mouse_x1, mouse_x2, mouse_wheel_up/_down/_left/_right only with
        the mouse_wheel capability (RUNTIME_E_UNSUPPORTED without it - game_launch leaves them out first). The parser of runtime
        .5 (fork patches up to 0020) refuses the whole profile with any of them; the .6 fork parser takes it."""
        (CAP_MOUSE_WHEEL,)=self.h('capbits','mouse_wheel')['bits'];self.assertEqual(CAP_MOUSE_WHEEL,32768)
        values=['mouse_x1','mouse_x2','mouse_wheel_up','mouse_wheel_down','mouse_wheel_left','mouse_wheel_right']
        good=subprocess.run([str(self.bin),'keys',*values,'mouse_wheel','mouse_x3','Mouse_X1'],capture_output=True,text=True,env=ENV).stdout.split()
        self.assertEqual(good,['1']*6+['0']*3)
        base=CAP_RETURN|CAP_EXIT|CAP_STICK|CAP_DUALSENSE|CAP_LIB128|256|4096|16384   # a .5 runtime: deadzone, ds_extras, input_switch
        old=fork_parsers(self.work,last=20,name='fork-05');old_bin=self.work/'contract-05';build_contract(old_bin,old,sanitize=False)
        def parse05(path):
            out=subprocess.run([str(old_bin),'profile',str(path)],capture_output=True,env=ENV,timeout=60)
            self.assertEqual(out.returncode,0,out.stderr);return json.loads(out.stdout)['status']
        for value in values:
            with self.subTest(value=value):
                rc,_,_=self.render(base,input_mode=IN_KEYBOARD,**{'button.r1':value});self.assertEqual(rc,E['UNSUPPORTED'])
                rc,_,_=self.render(base,input_mode=IN_KEYBOARD,**{'stick.right_stick_up':value});self.assertEqual(rc,E['UNSUPPORTED'])
                rc,text,path=self.render(base|CAP_MOUSE_WHEEL,input_mode=IN_KEYBOARD,**{'button.r1':value})
                self.assertEqual(rc,0);self.assertIn(f'r1 = {value}\n'.encode(),text)
                self.assertIn(parse05(path),(PW_ERR_UNSUPPORTED,PW_ERR_MALFORMED),text)
                self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)
        rc,text,path=self.render(base|CAP_MOUSE_WHEEL,input_mode=IN_MIXED,**{'button.l3':'mouse_wheel_up','stick.right_stick_down':'mouse_wheel_down'})
        self.assertEqual(rc,0);self.assertIn(b'l3 = mouse_wheel_up\n',text);self.assertIn(b'right_stick_down = mouse_wheel_down\n',text)
        self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)
        # The capability alone changes nothing else: an ordinary profile renders byte for byte the same.
        self.assertEqual(self.render(base,input_mode=IN_KEYBOARD,**{'button.r1':'pagedown'})[1],
                         self.render(base|CAP_MOUSE_WHEEL,input_mode=IN_KEYBOARD,**{'button.r1':'pagedown'})[1])
        # A runtime .6 manifest declares it by name.
        d,_=self.runtime_dir(['return','deadzone','ds_extras','ds_summary','input_switch','mouse_wheel'],version='0.2.0-ps5steam.6')
        self.assertTrue(self.h('check',d,0)['caps']&CAP_MOUSE_WHEEL)

    def test_runtime_04_manifest_capabilities(self):
        """0.2.0-ps5steam.4 declares its new features by name; unknown names are ignored (a newer runtime)."""
        bits=self.h('capbits','media','dotnet','vkd3d','deadzone','wine_debug','rumble_hd')['bits']
        self.assertEqual(bits,[1024,2048,64,256,512,0])
        names=['return','exit','stick_keys','dualsense','library128','menu','vkd3d','deadzone','wine_debug','media','dotnet','future_x']
        d,_=self.runtime_dir(names,version='0.2.0-ps5steam.4')
        r=self.h('check',d,0)
        self.assertEqual((r['status'],r['version'],r['caps']),(0,'0.2.0-ps5steam.4',1|2|4|8|32|16|64|256|512|1024|2048))
        shutil.rmtree(d)
        d,_=self.runtime_dir(['return','exit','stick_keys','dualsense','library128'],version='0.2.0-ps5steam.3')
        self.assertEqual(self.h('check',d,0)['caps'],1|2|4|8|32|512)    # the deployed .3: no media, .NET registry, VKD3D, tuning

    def test_prefix_gets_the_active_computer_name_wineboot_would_make(self):
        """Wine's GetComputerName reads ...\\ComputerName\\ActiveComputerName, a volatile key only wineboot makes - and it
        never runs in the title: Minion Masters (IL2CPP) builds a string from the failed call's buffer and reads address 0.
        The key is added once with the ComputerName key's name (else "PS5"); the rest of the hive stays byte for byte."""
        prefix=self.work/'prefix';prefix.mkdir();hive=prefix/'system.reg'
        head='WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n#arch=win64\n\n'
        name='[System\\\\ControlSet001\\\\Control\\\\ComputerName\\\\ComputerName] 1792891693\n#time=1dd\n"ComputerName"="187EB5129B54"\n\n'
        rest='[Software\\\\Wine] 1700000000\n"Version"="win10"\n'
        hive.write_text(head+name+rest)
        r=self.h('computername',prefix);self.assertEqual((r['rc'],r['managed_end']),(0,0))
        added='\n[System\\\\ControlSet001\\\\Control\\\\ComputerName\\\\ActiveComputerName] 1792891693\n"ComputerName"="187EB5129B54"\n'
        self.assertEqual(hive.read_text(),head+name+rest+added)
        self.assertEqual(self.h('computername',prefix)['rc'],1);self.assertEqual(hive.read_text(),head+name+rest+added)
        # No ComputerName key (or a name Wine would not have made): "PS5".
        hive.write_text(head+rest)
        self.assertEqual(self.h('computername',prefix)['rc'],0)
        self.assertTrue(hive.read_text().endswith('ActiveComputerName] 0\n"ComputerName"="PS5"\n'))
        hive.write_text(head+name.replace('187EB5129B54','A-NAME-LONGER-THAN-15')+rest)
        self.assertEqual(self.h('computername',prefix)['rc'],0);self.assertIn('"ComputerName"="PS5"\n',hive.read_text())
        # Refused, nothing written: not a hive, no hive.
        hive.write_text('REGEDIT4\n');self.assertEqual(self.h('computername',prefix)['rc'],-1);self.assertEqual(hive.read_text(),'REGEDIT4\n')
        hive.unlink();r=self.h('computername',prefix);self.assertEqual((r['rc'],r['errno']),(-1,2))

    # ---- night 2026-11-16 (PEERS A20/A21/A22/A24): values of hive keys, processors, LC_ALL, capabilities .21 ----------
    def test_reg_set_replaces_in_place_inserts_appends_and_keeps_the_rest(self):
        """runtime_prefix_reg_set: a value already in its key is replaced where it is (Wine sorts the values when it writes
        the hive: nothing moves on the next start), a missing one goes right after the header and Wine's #time lines, a
        missing key is appended; continuation lines of a replaced hex value go with it; everything else byte for byte;
        the same call again leaves the file untouched (rc 1)."""
        prefix=self.work/'prefix';prefix.mkdir();hive=prefix/'system.reg'
        head='WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n#arch=win64\n\n'
        env='[System\\\\CurrentControlSet\\\\Control\\\\Session Manager\\\\Environment] 1700000000\n#time=1d\n"A"="1"\n"Bin"=hex:01,02,\\\n  03,04\n"Z"="2"\n\n'
        rest='[Software\\\\Wine] 1700000000\n"Version"="win10"\n'
        hive.write_text(head+env+rest)
        K='System\\\\CurrentControlSet\\\\Control\\\\Session Manager\\\\Environment'
        r=self.h('regset',prefix,'system.reg',K,'bin','"x"',K,'New','dword:00000001','Software\\\\Fresh','V','"1"','Software\\\\Fresh','W','"2"')
        self.assertEqual((r['rc'],r['managed_end']),(0,0),r)
        text=hive.read_text()
        self.assertTrue(text.startswith(head+'[System\\\\CurrentControlSet\\\\Control\\\\Session Manager\\\\Environment] 1700000000\n#time=1d\n'
                                        '"New"=dword:00000001\n"A"="1"\n"Bin"="x"\n"Z"="2"\n\n'+rest+'\n[Software\\\\Fresh] '),text)
        self.assertRegex(text,r'\n\[Software\\\\Fresh\] \d+\n"V"="1"\n"W"="2"\n$')
        before=hive.read_text()
        r=self.h('regset',prefix,'system.reg',K,'BIN','"x"',K,'new','dword:00000001','Software\\\\Fresh','V','"1"','Software\\\\Fresh','W','"2"')
        self.assertEqual(r['rc'],1);self.assertEqual(hive.read_text(),before)
        # Wine sorted the key meanwhile: still nothing to do.
        hive.write_text(before.replace('"New"=dword:00000001\n"A"="1"\n','"A"="1"\n"New"=dword:00000001\n'))
        sorted_text=hive.read_text()
        self.assertEqual(self.h('regset',prefix,'system.reg',K,'New','dword:00000001')['rc'],1);self.assertEqual(hive.read_text(),sorted_text)
        # NULL data removes a value; a key alone (name and data '-') is made without values, once.
        r=self.h('regset',prefix,'system.reg',K,'Z','-','Software\\\\Empty\\\\1.0','-','-')
        self.assertEqual(r['rc'],0);text=hive.read_text()
        self.assertNotIn('"Z"="2"',text);self.assertRegex(text,r'\n\[Software\\\\Empty\\\\1\.0\] \d+\n$')
        self.assertEqual(self.h('regset',prefix,'system.reg','Software\\\\Empty\\\\1.0','-','-')['rc'],1)
        # Refused, nothing written: bad hive name, a name with a quote, data with a line break, a key with '[', no system.reg,
        # not a Wine hive.
        text=hive.read_text()
        for args in (('other.reg','K','n','"1"'),('system.reg','K','n"x','"1"'),('system.reg','K','n','"1\n"'),('system.reg','K[','n','"1"'),
                     ('system.reg','K','-','"1"')):
            with self.subTest(args=args):
                r=self.h('regset',prefix,*args);self.assertEqual((r['rc'],r['errno']),(-1,errno.EINVAL),r);self.assertEqual(hive.read_text(),text)
        hive.write_text('REGEDIT4\n');self.assertEqual(self.h('regset',prefix,'system.reg','K','n','"1"')['errno'],errno.EINVAL)
        hive.unlink();self.assertEqual(self.h('regset',prefix,'system.reg','K','n','"1"')['errno'],errno.ENOENT)

    def test_reg_set_makes_the_user_hive_of_a_prefix_wine_never_ran(self):
        """HKCU\\Environment of a new prefix (SteamGameId/SteamAppId, A21): user.reg is made with Wine's header; an existing
        one keeps its TEMP/TMP values."""
        prefix=self.work/'prefix';prefix.mkdir();user=prefix/'user.reg'
        r=self.h('regset',prefix,'user.reg','Environment','SteamGameId','"220"','Environment','SteamAppId','"220"')
        self.assertEqual(r['rc'],0)
        self.assertRegex(user.read_text(),r'^WINE REGISTRY Version 2\n;; All keys relative to \\\\User\\\\S-1-5-21-0-0-0-1000\n\n'
                                          r'\[Environment\] \d+\n"SteamGameId"="220"\n"SteamAppId"="220"\n$')
        user.write_text('WINE REGISTRY Version 2\n\n[Environment] 1\n"TEMP"=str(2):"%USERPROFILE%\\\\AppData\\\\Local\\\\Temp"\n"TMP"="x"\n')
        self.assertEqual(self.h('regset',prefix,'user.reg','Environment','SteamGameId','"220"')['rc'],0)
        self.assertEqual(user.read_text(),'WINE REGISTRY Version 2\n\n[Environment] 1\n"SteamGameId"="220"\n'
                                          '"TEMP"=str(2):"%USERPROFILE%\\\\AppData\\\\Local\\\\Temp"\n"TMP"="x"\n')

    def test_reg_sz_escapes_and_refuses(self):
        r=self.h('regsz','220','C:\\Games\\PES6\\','say "hi"','','zażółć','a\tb')
        self.assertEqual(r['data'],['"220"','"C:\\\\Games\\\\PES6\\\\"','"say \\"hi\\""','""',None,None])

    def test_processor_keys_wineboot_would_make(self):
        """CentralProcessor\\0..n-1 (PC5 pc5_prefix_hardware): name, AMD64 identifier, ~MHz and vendor for every processor
        Wine reports; the console's Zen 2 when CPUID says nothing (this host); a second run changes nothing."""
        prefix=self.work/'prefix';prefix.mkdir();hive=prefix/'system.reg'
        hive.write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        r=self.h('processors',prefix,2,'AMD Zen 2 8-Core Processor',23,71,0,3500);self.assertEqual((r['rc'],r['managed_end']),(0,0))
        text=hive.read_text()
        for n in (0,1):
            self.assertRegex(text,r'\[Hardware\\\\Description\\\\System\\\\CentralProcessor\\\\%d\] \d+\n"~MHz"=dword:00000dac\n'
                                  r'"Identifier"="AMD64 Family 23 Model 71 Stepping 0"\n"ProcessorNameString"="AMD Zen 2 8-Core Processor"\n'
                                  r'"VendorIdentifier"="AuthenticAMD"\n'%n)
        self.assertNotIn('CentralProcessor\\\\2]',text)
        self.assertRegex(text,r'\[Hardware\\\\Description\\\\System\] \d+\n"Identifier"="AT compatible"\n')   # PC5's System key
        self.assertEqual(self.h('processors',prefix,2,'AMD Zen 2 8-Core Processor',23,71,0,3500)['rc'],1)
        if os.uname().machine not in ('x86_64','i386'):
            r=self.h('processors',prefix,1);self.assertEqual((r['name'],r['family'],r['model'],r['mhz']),('AMD Zen 2 8-Core Processor',23,71,3500))
        for bad in (0,65):self.assertEqual(self.h('processors',prefix,bad)['errno'],errno.EINVAL)

    def test_capabilities_of_runtime_21_and_lc_all_gating(self):
        """Runtime .21 (docs/RUNTIME_21.md section 0): chromium_memory = bit 27, game_locale = bit 28. LC_ALL in [debug] env
        only for a runtime declaring game_locale (an older parser refuses the profile); PW_CHROMIUM_MEMORY is a PW_ name any
        parser takes. LC_ALL's value is a locale name."""
        r=self.h('capbits','chromium_memory','game_locale');self.assertEqual(r['bits'],[1<<27,1<<28])
        rc,_,_=self.render(CAP_RETURN,env='LC_ALL=pl_PL.UTF-8');self.assertEqual(rc,E['ENV'])
        rc,text,path=self.render(CAP_RETURN|1<<28,env='LC_ALL=pl_PL.UTF-8');self.assertEqual(rc,0)
        self.assertIn(b'env = LC_ALL=pl_PL.UTF-8\n',text)
        rc,text,path=self.render(CAP_RETURN,env='PW_CHROMIUM_MEMORY=1');self.assertEqual(rc,0);self.contract_ok(path)
        self.assertEqual(self.fork_parse(path)['status'],PW_OK)
        codes=json.loads(subprocess.run([str(self.bin),'envcheck','0','LC_ALL=pl_PL.UTF-8','LC_ALL=en_US.UTF-8','LC_ALL=fil_PH.UTF-8',
                                         'LC_ALL=pl','LC_ALL=pl_PL','LC_ALL=PL_pl.UTF-8','LC_ALL=pl_PL.utf8','LC_ALL=C','LC_ALL=pl_PL.UTF-8x',
                                         'LC_ALLX=pl','LANG=pl_PL.UTF-8'],capture_output=True,env=ENV,check=True).stdout)
        self.assertEqual([c==0 for c in codes],[True,True,True,True,True,False,False,False,False,False,False])
        # The fork's title takes LC_ALL once a fork patch adds it (runtime .21 integration): then the same profile parses.
        if any('"LC_ALL"' in f.read_text(errors='replace') for f in (ROOT/'third_party/prospero-win/patches').glob('*.patch')):
            rc,text,path=self.render(CAP_RETURN|1<<28,env='LC_ALL=pl_PL.UTF-8');self.assertEqual(self.fork_parse(path)['status'],PW_OK)

    def test_capabilities_of_runtime_23_wined3d_graphics_and_wine_d3d_config_gating(self):
        """Runtime .23 (night 2026-11-16/17): child_processes = bit 29, wine_d3d_config = bit 30. RUNTIME_GFX_WINED3D = Wine's own
        Direct3D 8-11 (dll_overrides d3d8,d3d9,d3d10core,d3d11,dxgi=b; ddraw=b merged) with graphics = dxvk (no Zink) - both
        parsers take it. WINE_D3D_CONFIG in [debug] env only for wine_d3d_config (an older title refuses the name); its value
        follows the title's grammar (fork src/pw_wine_d3d_config.h): renderer=vulkan|gl|no3d, VideoMemorySize=256..16384,
        csmt=0|1, ',' between them, each once, at most 3."""
        r=self.h('capbits','child_processes','wine_d3d_config');self.assertEqual(r['bits'],[CAP_CHILD_PROCESSES,CAP_WINE_D3D_CONFIG])
        rc,text,path=self.render(CAP_RETURN,graphics=GFX_WINED3D,arch=32);self.assertEqual(rc,0)
        self.assertIn(b'dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=b\n',text);self.assertIn(b'graphics = dxvk\n',text)
        self.contract_ok(path);self.assertEqual(self.fork_parse(path)['status'],PW_OK)
        rc,text,path=self.render(CAP_RETURN,graphics=GFX_WINED3D,arch=32,ddraw=1);self.assertEqual(rc,0)
        self.assertIn(b'dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=b;ddraw=b\n',text);self.contract_ok(path)
        line='WINE_D3D_CONFIG=renderer=no3d,VideoMemorySize=2048'
        rc,_,_=self.render(CAP_RETURN,env=line);self.assertEqual(rc,E['ENV'])
        rc,text,path=self.render(CAP_RETURN|CAP_WINE_D3D_CONFIG,graphics=GFX_GDI,env=line);self.assertEqual(rc,0)
        self.assertIn(('env = '+line+'\n').encode(),text)
        if any('WINE_D3D_CONFIG' in f.read_text(errors='replace') for f in (ROOT/'third_party/prospero-win/patches').glob('*.patch')):
            self.assertEqual(self.fork_parse(path)['status'],PW_OK)   # the fork's title takes it once the wined3d change is in
        # PW_CHILDREN is a PW_ name any parser takes (the app writes it only with child_processes).
        rc,text,path=self.render(CAP_RETURN,env='PW_CHILDREN=1');self.assertEqual(rc,0);self.contract_ok(path)
        good=['renderer=vulkan','renderer=gl','renderer=no3d','VideoMemorySize=2048','VideoMemorySize=256','VideoMemorySize=16384','csmt=0',
              'csmt=1','renderer=no3d,VideoMemorySize=2048','VideoMemorySize=512,renderer=vulkan','renderer=vulkan,VideoMemorySize=256,csmt=1']
        bad=['renderer=opengl','renderer=','renderer','VideoMemorySize=255','VideoMemorySize=16385','VideoMemorySize=02048','VideoMemorySize=2k',
             'VideoMemorySize=100000','csmt=2','renderer=vulkan,renderer=gl','renderer=vulkan,','renderer=vulkan,,csmt=1',',renderer=vulkan',
             'renderer=vulkan;csmt=1','renderer=Vulkan','shader_backend=glsl','renderer=vulkan,VideoMemorySize=256,csmt=1,csmt=0','a=b']
        codes=json.loads(subprocess.run([str(self.bin),'envcheck','0',*['WINE_D3D_CONFIG='+v for v in good+bad],'WINE_D3D_CONFIGX=renderer=gl',
                                         'WINE_X=1'],capture_output=True,env=ENV,check=True).stdout)
        self.assertEqual(codes[:len(good)],[0]*len(good))
        self.assertEqual(codes[len(good):len(good)+len(bad)],[10]*len(bad))      # PROSPERO_ENV_D3D_CONFIG
        self.assertEqual(codes[-2:],[3,3])                                        # other names: PROSPERO_ENV_FAMILY

    @unittest.skipUnless((ROOT / 'docker/runtime/prefix-cjk.reg').is_file(), 'runtime part of CJK (docker/runtime/prefix-cjk.reg) not merged yet')
    def test_cjk_registry_merges_values_without_replacing_custom_fonts(self):
        prefix = self.work / 'prefix'
        prefix.mkdir()
        hive = prefix / 'system.reg'
        fragment = ROOT / 'docker/runtime/prefix-cjk.reg'
        stamp = prefix / '.ps5steam-reg-cjk'
        key = r'Software\\Microsoft\\Windows NT\\CurrentVersion'
        link = r'NotoSansCJKsc-Regular.otf,Noto Sans CJK SC\0'
        initial = '\n'.join([
            'WINE REGISTRY Version 2', '',
            fr'[{key}\\Fonts] 1', '"An installed font (TrueType)"="installed.ttf"', '',
            fr'[{key}\\FontLink\\SystemLink] 1',
            r'"tahoma"=str(7):"first.ttf,First\0second.ttf,Second\0"',
            fr'"Arial"=str(7):"prior.ttf,Prior\0{link.lower()}"',
            r'"Verdana"=str(7):"\0"',
            r'"Other"=str(7):"other.ttf,Other\0"', '',
            fr'[{key}\\FontSubstitutes] 1', '"Gulim"="Installed Korean Face"', '',
            r'[Software\\Wine] 1', '"Keep"="Custom"', '',
        ])
        hive.write_text(initial)
        result = self.h('cjk-registry', prefix, fragment)
        self.assertEqual((result['rc'], result['managed_end']), (0, 0), result)
        migrated = hive.read_text()
        self.assertIn(fr'"tahoma"=str(7):"first.ttf,First\0second.ttf,Second\0{link}"', migrated)
        self.assertIn(fr'"Arial"=str(7):"prior.ttf,Prior\0{link.lower()}"', migrated)
        self.assertIn(fr'"Verdana"=str(7):"{link}"', migrated)
        self.assertIn(r'"Other"=str(7):"other.ttf,Other\0"', migrated)
        self.assertIn('"An installed font (TrueType)"="installed.ttf"', migrated)
        self.assertIn('"Noto Sans CJK SC (OpenType)"="NotoSansCJKsc-Regular.otf"', migrated)
        self.assertIn('"Gulim"="Installed Korean Face"', migrated)
        self.assertIn('"MS Gothic"="Noto Sans CJK SC"', migrated)
        self.assertIn(fr'[{key}\\FontLink\\SystemLink\\PS5Fallback]', migrated)
        self.assertIn('"Keep"="Custom"', migrated)
        self.assertEqual(self.h('cjk-registry', prefix, fragment)['rc'], 1)
        stamp.unlink()
        self.assertEqual(self.h('cjk-registry', prefix, fragment)['rc'], 0)
        self.assertEqual(hive.read_text(), migrated)

        # A non-list value or a registry symlink is left intact and no success stamp is written.
        stamp.unlink()
        for data in ('hex(7):01,00', r'str(7):"missing-list-terminator"', r'str(7):"literal\\0"'):
            damaged = initial.replace(r'str(7):"first.ttf,First\0second.ttf,Second\0"', data)
            with self.subTest(data=data):
                hive.write_text(damaged)
                self.assertEqual(self.h('cjk-registry', prefix, fragment)['errno'], errno.EINVAL)
                self.assertEqual(hive.read_text(), damaged)
                self.assertFalse(stamp.exists())
        symlink = initial.replace(fr'[{key}\\FontSubstitutes] 1', fr'[{key}\\FontSubstitutes] 1' + '\n#link')
        hive.write_text(symlink)
        self.assertEqual(self.h('cjk-registry', prefix, fragment)['errno'], errno.EINVAL)
        self.assertEqual(hive.read_text(), symlink)
        self.assertFalse(stamp.exists())

    def test_prefix_registry_fragment_is_merged_once_per_fragment(self):
        """prefix-media.reg / prefix-dotnet.reg of the runtime into system.reg of an existing prefix: keys the fragment names
        are replaced (any case), everything else stays byte for byte; the stamp makes a second run a no-op until the
        fragment changes; regedit/UTF-16/foreign text is refused and the hive is not touched."""
        prefix=self.work/'prefix';prefix.mkdir();hive=prefix/'system.reg'
        head='WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n#arch=win64\n\n'
        keep='[Software\\\\Wine] 1700000000\n#time=1d\n"Version"="win10"\n\n'
        stale='[software\\\\classes\\\\clsid\\\\{1f1e273d-12c0-4b3a-8e9b-1933c2498aea}\\\\InprocServer32] 1600000000\n@="C:\\\\old.dll"\n\n'
        tail='[Software\\\\Classes\\\\CLSID\\\\{1F1E273D-12C0-4B3A-8E9B-1933C2498AEA}\\\\InprocServer32\\\\Extra] 1\n"keep"="1"\n'
        hive.write_text(head+keep+stale+tail)
        body=('[Software\\\\Classes\\\\CLSID\\\\{1F1E273D-12C0-4B3A-8E9B-1933C2498AEA}] 1793126645\n#time=1dd6643245ff42c\n@="wg_h264_decoder"\n\n'
              '[Software\\\\Classes\\\\CLSID\\\\{1F1E273D-12C0-4B3A-8E9B-1933C2498AEA}\\\\InprocServer32] 1793126645\n'
              '@="C:\\\\windows\\\\system32\\\\winegstreamer.dll"\n"ThreadingModel"="Both"\n')
        frag=self.work/'prefix-media.reg';frag.write_text('WINE REGISTRY Version 2\n;; fragment\n#arch=win64\n\n'+body)
        r=self.h('registry',prefix,frag,'media');self.assertEqual((r['rc'],r['managed_end']),(0,0))
        text=hive.read_text()
        self.assertEqual(text,head+keep+tail+'\n'+body)
        self.assertNotIn('old.dll',text)
        stamp=(prefix/'.ps5steam-reg-media').read_text()
        self.assertEqual(stamp,hashlib.sha256(body.encode()).hexdigest()+'\n')
        self.assertEqual(stat.S_IMODE(hive.stat().st_mode),0o666)
        # Same fragment: nothing to do (Wine may have rewritten the hive meanwhile; its keys are already there).
        self.assertEqual(self.h('registry',prefix,frag,'media')['rc'],1);self.assertEqual(hive.read_text(),text)
        # A new runtime's fragment: its keys replace the previous ones (no duplicates).
        body2=body.replace('"Both"','"Apartment"');frag.write_text(body2)
        self.assertEqual(self.h('registry',prefix,frag,'media')['rc'],0)
        text2=hive.read_text()
        self.assertEqual(text2,head+keep+tail+'\n'+body2);self.assertEqual(text2.count('wg_h264_decoder'),1)
        # Another stamp (dotnet) is independent of media.
        net=self.work/'prefix-dotnet.reg';net.write_text('[Software\\\\Microsoft\\\\.NETFramework] 1\n"InstallRoot"="C:\\\\windows\\\\Microsoft.NET\\\\Framework64\\\\"\n')
        self.assertEqual(self.h('registry',prefix,net,'dotnet')['rc'],0)
        self.assertTrue(hive.read_text().startswith(text2));self.assertTrue((prefix/'.ps5steam-reg-dotnet').exists())
        # HKLM\\System sections (PC5 1.8.7 ships four Enum\\WINEBUS device keys in its prefix-media.reg) are left out.
        mixed=self.work/'mixed.reg'
        system='[System\\\\ControlSet001\\\\Enum\\\\WINEBUS\\\\VID_845E&PID_0002] 1\n"Service"="winehid"\n\n'
        clsid='[Software\\\\Classes\\\\Media Type\\\\Extensions\\\\.mp4] 1\n"Source Filter"="{x}"\n'
        mixed.write_text(system+clsid)
        self.assertEqual(self.h('registry',prefix,mixed,'media')['rc'],0)
        merged=hive.read_text();self.assertNotIn('WINEBUS',merged);self.assertTrue(merged.endswith('\n'+clsid))
        self.assertNotIn('wg_h264_decoder2',merged)
        only=self.work/'only-system.reg';only.write_text(system)
        self.assertEqual(self.h('registry',prefix,only,'media')['errno'],errno.EINVAL)
        frag.write_text(body2);self.assertEqual(self.h('registry',prefix,frag,'media')['rc'],0)
        before=hive.read_bytes()
        for name,data in {'regedit':b'REGEDIT4\n[HKEY_LOCAL_MACHINE\\X]\n','utf16':b'\xff\xfe['+b'\0x\0]\0','nul':b'[X] 1\n\0',
                          'no_section':b';; only a comment\n','junk_before':b'hello\n[X] 1\n','empty':b'',
                          'bad_header':b'[]\n'}.items():
            with self.subTest(fragment=name):
                bad=self.work/('bad-%s.reg'%name);bad.write_bytes(data)
                self.assertEqual(self.h('registry',prefix,bad,'media')['errno'],errno.EINVAL)
        self.assertEqual(hive.read_bytes(),before)
        self.assertEqual(self.h('registry',prefix,self.work/'missing.reg','media')['errno'],errno.ENOENT)
        self.assertEqual(self.h('registry',self.work/'no-prefix',frag,'media')['errno'],errno.ENOENT)   # no system.reg
        for stamp in ('','Media','a/b','x'*17):
            with self.subTest(stamp=stamp):
                self.assertEqual(self.h('registry',prefix,frag,stamp)['errno'],errno.EINVAL)
        (prefix/'other.reg').write_text('REGEDIT4\n');hive2=self.work/'p2';hive2.mkdir();(hive2/'system.reg').write_text('REGEDIT4\n')
        self.assertEqual(self.h('registry',hive2,frag,'media')['errno'],errno.EINVAL)

    def test_wine_debug_capability_follows_the_runtime_version_or_its_declaration(self):
        # Every 0.2.0 title parses [debug] winedebug (upstream since v0.2.0); another version only when it declares it.
        for version,caps,expected in (('0.2.0',None,CAP_WINE_DEBUG),('0.2.0-ps5steam.3',['return'],CAP_RETURN|CAP_WINE_DEBUG),
                                      ('0.2.0-ps5steam.4',['return','wine_debug'],CAP_RETURN|CAP_WINE_DEBUG),
                                      ('0.2.01',None,0),('0.2.0.1',None,0),('0.3.0',['return'],CAP_RETURN),
                                      ('0.3.0',['wine_debug'],CAP_WINE_DEBUG),('1.0.0-ps5steam.1',None,0)):
            with self.subTest(version=version,caps=caps):
                d,_=self.runtime_dir(caps,version=version)
                r=self.h('check',d,0);self.assertEqual((r['status'],r['caps']),(0,expected))
                shutil.rmtree(d)

    def test_env_rules_of_the_editor_match_the_runtime_parser_exactly(self):
        """prospero_env.h (editor, record and generator) against the vendored parser and the fork's: same verdict for every
        candidate, with and without the FPS counter."""
        candidates=['PW_X=1','DXVK_HUD=fps','GALLIUM_HUD=simple,fps','DXVK_LOG_LEVEL=none','MESA_DEBUG=silent','ZINK_DEBUG=x',
                    'RADV_PERFTEST=sam','VK_ICD_FILENAMES=/a/b.json','PW_VK_DEFER_DESCRIPTORS=0','GALLIUM_DRIVER=zink','PW_VK_BATCH=1',
                    'PW_INPUT_SHARED_FAST=1','PW_QPC_TSC_HZ=1','PW_QPC_TSC_VALIDATED=1','WINEDEBUG=+all','WINE_PS5_SCHED=1','pw_x=1',
                    'PW_x=1','PW-X=1','PW_X=','=1','PW_X','PW_X==','PW_X=a=b','PW_X=a b','PW_X=a;b','PW_X=a*b','PW_X=ą',
                    'PW_X=+-,.=:/_aZ09','PW_'+'A'*44+'=1','PW_'+'A'*45+'=1','PW_X='+'v'*95,'PW_X='+'v'*96,'DXVK=1','VK=1','VK_=1',
                    'MESA_=x','RADV_PERF TEST=1','DXVK_HUD=','GALLIUM_DRIVER=llvmpipe']
        for show_fps in (0,1):
            ours=json.loads(subprocess.run([str(self.bin),'envcheck',str(show_fps),*candidates],capture_output=True,env=ENV,check=True).stdout)
            base=self.render(show_fps=show_fps)[1]
            for entry,code in zip(candidates,ours):
                with self.subTest(entry=entry,show_fps=show_fps):
                    path=self.work/'env.profile';path.write_bytes(base+b'\n[debug]\nenv = '+entry.encode()+b'\n')
                    upstream=self.parse('profile',path)['status'];fork=self.fork_parse(path)['status']
                    self.assertEqual(upstream,fork)
                    self.assertEqual(code==0,upstream==PW_OK,(entry,code,upstream))
                    rc,_,_=self.render(show_fps=show_fps,env=entry);self.assertEqual(rc==0,code==0)
        # Duplicates and the line limit are refused by the parser as well.
        base=self.render()[1]
        for lines,ok in [(['PW_A=1','PW_A=2'],False),(['PW_A=1','PW_B=2'],True),([f'PW_{c}=1' for c in 'ABCDE'],True),
                         ([f'PW_{c}=1' for c in 'ABCDEF'],False)]:
            path=self.work/'envs.profile';path.write_bytes(base+b'\n[debug]\n'+b''.join(b'env = '+l.encode()+b'\n' for l in lines))
            self.assertEqual(self.parse('profile',path)['status']==PW_OK,ok,lines)

    def test_argument_rules_of_the_editor_match_the_generator_and_parser(self):
        candidates=[b'',b'-novid',b'-game hl2 -w 1920',b'"a b" c',b'"unclosed',b'a "b" "c',b'  -trim  ',b'-lang=pl',
                    b'\\xc3\\xb3d\\xc5\\xba',b'a\\x09b',b'a\\x7fb',b'\\xc0\\xaf',b'\\xed\\xa0\\x80',b'x'*512,b' x ',
                    b'+connect 1.2.3.4:27015 -dev']
        ours=json.loads(subprocess.run([str(self.bin),'argcheck',*[c.decode('latin1') for c in candidates]],capture_output=True,env=ENV,check=True).stdout)
        for arg,code in zip(candidates,ours):
            with self.subTest(arguments=arg):
                rc,text,path=self.render(arguments=arg)
                self.assertEqual(code==0,rc==0,(arg,code,rc))
                if rc==0:self.contract_ok(path)
        # Beyond the spec's field (the generator never sees them): too long after trimming, spaces trimmed first.
        self.assertEqual(json.loads(subprocess.run([str(self.bin),'argcheck','x'*513,' '+'x'*512+' '],capture_output=True,env=ENV,check=True).stdout),[1,0])

    def test_capability_gating_matches_the_runtime_schema(self):
        rc,_,_=self.render(0,input_mode=IN_DUALSENSE);self.assertEqual(rc,E['UNSUPPORTED'])
        rc,_,_=self.render(0,graphics=GFX_D3D12);self.assertEqual(rc,E['UNSUPPORTED'])
        rc,_,_=self.render(0,**{'stick.left_stick_up':'w'});self.assertEqual(rc,E['UNSUPPORTED'])
        rc,_,_=self.render(0,preset='ps5steam-wasd');self.assertEqual(rc,E['UNSUPPORTED'])
        rc,text,path=self.render(0,menu=1)
        self.assertEqual(rc,0);self.assertNotIn(b'menu',text);self.contract_ok(path)
        # With our fork's capabilities the lines appear - and upstream v0.2.0 refuses them,
        # which is exactly why the generator is keyed to the installed runtime.
        for caps,fields,line in [(CAP_MENU,{'menu':1},b'menu = true'),(CAP_DUALSENSE,{'input_mode':IN_DUALSENSE},b'mode = dualsense'),
                                 (CAP_STICK,{'stick.left_stick_up':'w','stick.right_stick_left':'mouse_left'},b'left_stick_up = w')]:
            rc,text,path=self.render(caps,**fields)
            self.assertEqual(rc,0);self.assertIn(line,text)
            self.assertIn(self.parse('profile',path)['status'],(PW_ERR_UNSUPPORTED,PW_ERR_MALFORMED))

    def test_dualsense_mode_passes_the_fork_parser(self):
        """Runtime 0.2.0-ps5steam.3 (PC5 0004) declares "dualsense"; the title parser of our fork (patch 0003) reads
        mode = dualsense. The generator output must parse there, with the native DualSense mode."""
        PW_GAME_INPUT_KEYBOARD,PW_GAME_INPUT_XINPUT,PW_GAME_INPUT_DUALSENSE=0,1,2
        for caps,fields,mode in [(CAP_DUALSENSE,{'input_mode':IN_DUALSENSE},PW_GAME_INPUT_DUALSENSE),
                                 (CAP_DUALSENSE|CAP_STICK,{'input_mode':IN_DUALSENSE,'button.options':'escape'},PW_GAME_INPUT_DUALSENSE),
                                 (CAP_STICK,{'input_mode':IN_KEYBOARD,'stick.left_stick_up':'w'},PW_GAME_INPUT_KEYBOARD),
                                 (0,{'input_mode':IN_XINPUT},PW_GAME_INPUT_XINPUT)]:
            with self.subTest(caps=caps,fields=fields):
                rc,text,path=self.render(caps,**fields);self.assertEqual(rc,0)
                out=subprocess.run([str(self.fork_contract),'profile',str(path)],capture_output=True,env=ENV,timeout=60)
                self.assertEqual(out.returncode,0,out.stderr.decode(errors='replace'));r=json.loads(out.stdout)
                self.assertEqual((r['status'],r['input']['mode']),(PW_OK,mode),text)

    def test_pad_modes_are_the_pad_alone_and_mixed_keeps_the_keys(self):
        """K12 (item 54): "Pad Xbox" or "DualSense" chosen on a game whose profile still names a keyboard preset (an old
        DirectDraw game's arrows default, the player's WASD) must give the title the pad alone. pw_game_input_overlay keeps a
        preset's bindings and its stick cursor under the profile's mode, so the generator leaves such a preset line out;
        "Mieszany" keeps it (pad and keys). Checked with the title's own overlay (preset file, then the profile), pinned
        v0.2.0 for xinput and our fork's parser for dualsense."""
        caps=CAP_DUALSENSE|CAP_STICK
        presets=self.presets_dir(caps)
        def effective(path,fork):
            out=subprocess.run([str(self.fork_contract if fork else self.contract),'profile',str(path),str(presets)],capture_output=True,env=ENV,timeout=60)
            self.assertEqual(out.returncode,0,out.stderr.decode(errors='replace'));return json.loads(out.stdout)
        for mode,want in [(IN_XINPUT,1),(IN_DUALSENSE,2)]:
            for preset in ['','ps5steam-xinput','ps5steam-arrows','ps5steam-mouse','ps5steam-wasd']:
                with self.subTest(mode=mode,preset=preset):
                    rc,text,path=self.render(caps,input_mode=mode,preset=preset);self.assertEqual(rc,0)
                    kept=preset=='ps5steam-xinput' and mode==IN_XINPUT
                    self.assertEqual(b'preset = ' in text,kept,text)
                    for fork in ((False,True) if mode==IN_XINPUT else (True,)):
                        r=effective(path,fork)
                        self.assertEqual((r['status'],r['preset_status'],r['input']['mode'],r['input']['mouse']),(PW_OK,PW_OK,want,0),text)
                        self.assertEqual({b[1] for b in r['input']['bindings']},{0},text)   # no key bound: the pad alone
        # Mixed keeps the keyboard preset: pad (xinput) plus the preset's keys and cursor.
        rc,text,path=self.render(caps,input_mode=IN_MIXED,preset='ps5steam-arrows');self.assertEqual(rc,0)
        self.assertIn(b'preset = ps5steam-arrows\n',text)
        r=effective(path,False)
        self.assertEqual((r['status'],r['input']['mode'],r['input']['mouse']),(PW_OK,1,2))
        self.assertEqual(r['input']['bindings'][0],[0x4000,2,13])   # cross = enter
        # Keyboard keeps its preset; explicit button lines in a pad mode are the caller's (runtime: "button lines add keys").
        rc,text,_=self.render(caps,input_mode=IN_KEYBOARD,preset='ps5steam-arrows');self.assertIn(b'preset = ps5steam-arrows\n',text)
        rc,text,_=self.render(caps,input_mode=IN_DUALSENSE,preset='ps5steam-arrows',**{'button.touchpad':'m'})
        self.assertEqual(rc,0);self.assertNotIn(b'preset = ',text);self.assertIn(b'touchpad = m\n',text)
        # A preset the runtime cannot have is still refused, written or not (the editor's mapping never sends one).
        rc,_,_=self.render(0,input_mode=IN_XINPUT,preset='ps5steam-wasd');self.assertEqual(rc,E['UNSUPPORTED'])
        rc,_,_=self.render(caps,input_mode=IN_DUALSENSE,preset='other');self.assertEqual(rc,E['PRESET'])

    def test_profile_install_reports_the_controls_the_title_gets(self):
        """profile.stage 6: RUNTIME_INPUT_* the profile sets, +10 when a keyboard preset was left out (codes only)."""
        pw=self.work/'pw';caps=CAP_DUALSENSE|CAP_STICK
        for mode,preset,code in [(IN_XINPUT,'ps5steam-xinput',0),(IN_XINPUT,'ps5steam-arrows',10),(IN_DUALSENSE,'',1),
                                 (IN_DUALSENSE,'ps5steam-xinput',11),(IN_DUALSENSE,'ps5steam-wasd',11),(IN_KEYBOARD,'ps5steam-arrows',2),
                                 (IN_MIXED,'ps5steam-arrows',3)]:
            with self.subTest(mode=mode,preset=preset):
                r=self.h('install-profile',self.spec(input_mode=mode,preset=preset),caps,pw)
                self.assertEqual((r['rc'],r['managed_end'],r['diag']),(0,0,[[1,0],[6,code]]))
        r=self.h('install-profile',self.spec(input_mode=IN_DUALSENSE),0,pw)   # refused by the generator: no stage 6
        self.assertEqual((r['rc'],r['diag']),(-1,[[2,E['UNSUPPORTED']]]))

    # ---- runtime 0.2.0-ps5steam.19 (docs/RUNTIME_19.md section 0, docs/RUNTIME_INTEGRATION_19.md) ---------------------
    CAPS19=('memory_guard','audio_surround','refresh_120','players4','pad_playstation','overlay','base_layers')
    def caps19(self):
        bits=self.h('capbits',*self.CAPS19)['bits']
        self.assertTrue(all(bits));self.assertEqual(len(set(bits)),len(bits))
        for b in bits:self.assertEqual(b&(b-1),0)
        return dict(zip(self.CAPS19,bits))
    def full19(self):
        return dict(players=3,speakers=8,refresh=120,guard=1,guard_memory=0,guard_stop_after_s=20,guard_no_frame_s=0,
                    **{'guard_mark.0':900,'guard_mark.3':64},guard_state='/data/prospero-win/state/steam-220.state',
                    **{'guard_text.0':'Mało pamięci','guard_text.1':'Zamykam grę: brak pamięci','guard_text.2':'Gra nie odpowiada'},
                    overlay=1,**{'overlay_text.title':'Menu gry','overlay_text.keyboard_hint':'X pisz  [] usuń  /\\ spacja  O wstecz'},
                    base='/data/prospero-win/base/0.2.0-ps5steam.19/windows')
    def test_runtime_19_sections_follow_their_capabilities_and_parse_in_the_fork(self):
        c=self.caps19();allc=0
        for b in c.values():allc|=b
        fields=self.full19()
        rc,text,path=self.render(CAP_RETURN,**fields);self.assertEqual(rc,0)   # nothing of .19 without the capabilities
        for word in (b'players',b'refresh',b'[audio]',b'[guard]',b'[overlay]',b'[prefix]'):self.assertNotIn(word,text)
        self.contract_ok(path)
        rc,text,path=self.render(CAP_RETURN|allc,**fields);self.assertEqual(rc,0)
        for line in (b'refresh = 120\n',b'players = 3\n',b'\n[audio]\nspeakers = 7.1\n',b'\n[guard]\nmemory = off\nresident_warn_mib = 900\n'
                     b'direct_stop_mib = 64\nstop_after_s = 20\nno_frame_s = 0\nstate = /data/prospero-win/state/steam-220.state\n',
                     'warn_text = Mało pamięci\n'.encode(),b'\n[overlay]\nmenu = on\n','text_title = Menu gry\n'.encode(),
                     b'\n[prefix]\nbase = /data/prospero-win/base/0.2.0-ps5steam.19/windows\n'):
            self.assertIn(line,text)
        self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)
        self.assertNotEqual(self.parse('profile',path)['status'],PW_OK)            # the pinned (.18-like) parser refuses them
        for cap,key in (('players4','players'),('audio_surround','speakers'),('refresh_120','refresh'),('memory_guard','guard'),
                        ('overlay','overlay'),('base_layers','base')):
            with self.subTest(cap=cap):
                rc,text,path=self.render(CAP_RETURN|c[cap],**{key:fields[key]});self.assertEqual(rc,0)
                self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)
                rc,other,_=self.render(CAP_RETURN|(allc&~c[cap]),**{key:fields[key]});self.assertEqual(rc,0)
                self.assertEqual(other,self.render(CAP_RETURN)[1])                  # nothing written without its own capability
        rc,text,_=self.render(CAP_RETURN|allc,players=1,speakers=2,refresh=0);self.assertEqual(rc,0)  # defaults: no lines
        self.assertNotIn(b'players',text);self.assertNotIn(b'[audio]',text);self.assertNotIn(b'refresh',text)
        rc,text,path=self.render(CAP_RETURN|allc,refresh=60);self.assertIn(b'refresh = 60\n',text);self.contract_ok(path)  # pinned key
    def test_runtime_19_values_are_checked_like_the_title(self):
        c=self.caps19();allc=0
        for b in c.values():allc|=b
        for key,value in (('players',5),('speakers',4),('refresh',90),('guard',2),('guard_stop_after_s',0),('guard_stop_after_s',601),
                          ('guard_no_frame_s',3601),('guard_state','relative/x.state'),('guard_state','/data/a//b'),('guard_state','/data/../b'),
                          ('guard_state','/data/a/'),('guard_state','/data/a b'),('guard_text.0','bad\x01'),
                          ('overlay_text.exit','\x7f'),('base','/data/./x'),('base','/data/x/..')):
            with self.subTest(key=key,value=value):
                rc,_,_=self.render(CAP_RETURN|allc,**{key:value});self.assertIn(rc,(E['ARGUMENT'],E['INPUT'],E['DISPLAY']))
        rc,_,_=self.render(CAP_RETURN|allc,guard_state='/'+'a'*186);self.assertEqual(rc,0)
        rc,_,_=self.render(CAP_RETURN|allc,base='/data/x',base_count=2);self.assertEqual(rc,E['ARGUMENT'])   # second line "" refused
        p=self.spec(base='/data/x');p.write_bytes(p.read_bytes()+b'base=/data/x\n')
        r=self.h('render',p,CAP_RETURN|allc,self.work/'dup.profile');self.assertEqual(r['rc'],E['ARGUMENT'])     # repeat refused
        many=self.spec();many.write_bytes(many.read_bytes()+b''.join(b'base=/data/l%d\n'%i for i in range(4)))
        out=self.work/'four.profile';r=self.h('render',many,CAP_RETURN|allc,out);self.assertEqual(r['rc'],0)
        self.assertEqual(out.read_bytes().count(b'\nbase = '),4);self.assertEqual(self.fork_parse(out)['status'],PW_OK)
        self.assertEqual(self.h('pathok',188,'/'+'a'*186,'/'+'a'*187),[1,0])
        self.assertEqual(self.h('pathok',188,'/data/prospero-win/state/a.state','/a','/a/.b','/.a','/a/./b','/a/.','a','/a//b','/a/'),[1,1,1,1,0,0,0,0,0])
        self.assertEqual(self.h('thinbase','drive_c/windows/system32/a.dll','drive_c/windows/win.ini','drive_c/windows/system.ini',
                                'drive_c/windows/Fonts/.ps5steam-keep','drive_c/users/x','system.reg','drive_c/windows/Fonts/arial.ttf'),[1,0,0,0,0,0,1])
    def test_playstation_mode_needs_its_capability_and_is_a_pad_mode(self):
        c=self.caps19();IN_PLAYSTATION=4
        rc,_,_=self.render(CAP_RETURN|CAP_DUALSENSE,input_mode=IN_PLAYSTATION);self.assertEqual(rc,E['UNSUPPORTED'])
        rc,text,path=self.render(CAP_RETURN|c['pad_playstation'],input_mode=IN_PLAYSTATION,preset='ps5steam-arrows')
        self.assertEqual(rc,0);self.assertIn(b'mode = playstation\n',text);self.assertNotIn(b'preset =',text)   # the pad alone
        self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)
        rc,_,_=self.render(CAP_RETURN|c['pad_playstation'],input_mode=5);self.assertEqual(rc,E['INPUT'])
    # ---- runtime 0.2.0-ps5steam.37 (docs/RUNTIME_37.md section 0, docs/PERF_OVERLAY.md) -----------------------------------
    def test_runtime_37_hud_and_fps_limit_follow_the_hud_capability(self):
        CAP_HUD=self.h('capbits','hud')['bits'][0];self.assertEqual(CAP_HUD,1<<7)
        fields=dict(hud=1,hud_corner=3,hud_size=1,fps_limit=40,refresh=120)
        rc,text,path=self.render(CAP_RETURN,**fields);self.assertEqual(rc,0)   # an older title refuses both: nothing written
        self.assertNotIn(b'[hud]',text);self.assertNotIn(b'fps_limit',text);self.contract_ok(path)
        rc,text,path=self.render(CAP_RETURN|CAP_HUD,**fields);self.assertEqual(rc,0)
        self.assertIn(b'\n[hud]\nshow = on\ncorner = bottom_right\nsize = 1\n',text);self.assertIn(b'fps_limit = 40\n',text)
        self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)            # the fork's parser (patch 0107) takes them
        self.assertNotEqual(self.parse('profile',path)['status'],PW_OK)        # the pinned parser refuses them
        for corner,name in enumerate((b'top_left',b'top_right',b'bottom_left',b'bottom_right')):
            with self.subTest(corner=corner):
                rc,text,path=self.render(CAP_RETURN|CAP_HUD,hud=1,hud_corner=corner,hud_size=2);self.assertEqual(rc,0)
                self.assertIn(b'corner = '+name+b'\nsize = 2\n',text);self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)
        rc,text,path=self.render(CAP_RETURN|CAP_HUD,hud=1);self.assertEqual(rc,0)   # size 0: the title's (2), no line
        self.assertIn(b'[hud]\nshow = on\ncorner = top_left\n',text);self.assertNotIn(b'size =',text)
        self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)
        rc,text,path=self.render(CAP_RETURN|CAP_HUD,hud=0,fps_limit=0);self.assertEqual(rc,0)   # defaults: no lines
        self.assertNotIn(b'[hud]',text);self.assertNotIn(b'fps_limit',text)
        for fps in (30,60,240):
            rc,text,path=self.render(CAP_RETURN|CAP_HUD,fps_limit=fps);self.assertIn(b'fps_limit = %d\n'%fps,text)
            self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)
        for key,value in (('hud',2),('hud_corner',4),('hud_size',3),('fps_limit',241)):
            with self.subTest(key=key,value=value):
                rc,_,_=self.render(CAP_RETURN|CAP_HUD,**{key:value});self.assertEqual(rc,E['DISPLAY'])
    def test_overlay_adds_menu_to_the_extended_counter(self):
        c=self.caps19()
        rc,text,path=self.render(CAP_RETURN|c['overlay'],overlay=1,env='DXVK_HUD=fps,frametimes,memory,gpuload')
        self.assertEqual(rc,0);self.assertIn(b'env = DXVK_HUD=fps,frametimes,memory,gpuload,menu\n',text)
        r=self.fork_parse(path);self.assertEqual(r['status'],PW_OK,text)
        rc,text,path=self.render(CAP_RETURN|c['overlay'],overlay=1,show_fps=1);self.assertEqual(rc,0)
        r=self.fork_parse(path);self.assertEqual(r['status'],PW_OK,text);self.assertIn('DXVK_HUD=fps,menu',r['title_env'])
        rc,text,_=self.render(CAP_RETURN,overlay=1,env='DXVK_HUD=fps');self.assertIn(b'env = DXVK_HUD=fps\n',text)  # no capability: untouched
        rc,text,path=self.render(CAP_RETURN|c['overlay'],overlay=1,env='DXVK_HUD='+'fps,'*21+'gpuload')   # ",menu" does not fit
        self.assertEqual(rc,0);self.assertNotIn(b'[overlay]',text);self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)
        texts={k:'Słowo %d'%i for i,k in enumerate(self.h('overlaykeys')['keys'])}
        rc,text,path=self.render(CAP_RETURN|c['overlay'],overlay=1,**{'overlay_text.'+k:v for k,v in texts.items()})
        self.assertEqual(rc,0);self.assertEqual(text.count(b'\ntext_'),26);self.assertEqual(self.fork_parse(path)['status'],PW_OK,text)

    THIN={'drive_c/windows/system32/kernel32.dll':b'K'*3000,'drive_c/windows/syswow64/d3d9.dll':b'D'*500,'drive_c/windows/win.ini':b'[w]\n',
          'drive_c/windows/Fonts/arial.ttf':b'F'*100,'drive_c/windows/Fonts/.ps5steam-keep':b'','drive_c/users/prospero/Documents/r.txt':b'hi',
          'system.reg':b'WINE REGISTRY Version 2\n','user.reg':b'u\n','dosdevices/.pw-symlinks':b'c: ../drive_c\n'}
    def thin_template(self,version,files,dirs=('drive_c/windows/temp','drive_c/ProgramData'),thin=True):
        t=self.work/f'thin-{version}-{random.random()}';t.mkdir()
        for p,data in files.items():(t/p).parent.mkdir(parents=True,exist_ok=True);(t/p).write_bytes(data)
        doc=json.loads(manifest({p:(d,False) for p,d in files.items()},version));doc['dirs']=list(dirs)
        if thin:doc['thin']={'format':'ps5pcgl-thin/1','base_root':'drive_c/windows/','stamp':'thin/1:<version>'}
        (t/'template.json').write_text(json.dumps(doc));return t
    def test_thin_prefix_for_new_games_only_and_back_to_thick_without_a_layer(self):
        v='0.2.0-ps5steam.19';t=self.thin_template(v,self.THIN);prefix=self.work/'prefixes/steam-30'
        r=self.h('prefix-layout',t,prefix,v,3)
        self.assertEqual((r['rc'],r['thin'],r['stamp_thin'],r['thin_version'],r['managed_end']),(0,1,1,v,0))
        self.assertEqual((prefix/'drive_c/.ps5steam-template').read_text(),'thin/1:'+v+'\n')
        for p in ('drive_c/windows/win.ini','drive_c/windows/Fonts/.ps5steam-keep','system.reg','drive_c/users/prospero/Documents/r.txt'):
            self.assertTrue((prefix/p).is_file(),p)
        for p in ('drive_c/windows/system32/kernel32.dll','drive_c/windows/syswow64/d3d9.dll','drive_c/windows/Fonts/arial.ttf'):
            self.assertFalse((prefix/p).exists(),p);self.assertTrue((prefix/p).parent.is_dir(),p)     # folders are there, files not
        for d in ('drive_c/windows/temp','drive_c/ProgramData'):
            self.assertTrue((prefix/d).is_dir());self.assertEqual(stat.S_IMODE((prefix/d).stat().st_mode),0o777)
        self.assertEqual(self.h('stamp',prefix)['rc'],1)                              # an older app sees another stamp
        r=self.h('prefix-layout',t,prefix,v,1);self.assertEqual((r['rc'],r['already'],r['thin']),(0,1,1))
        # a new runtime version: own files of drive_c/windows refreshed, the rest kept, still thin
        (prefix/'user.reg').write_bytes(b'game\n');newer=dict(self.THIN);newer['drive_c/windows/win.ini']=b'[w2]\n';newer['drive_c/windows/new/x.dll']=b'X'
        v2='0.2.0-ps5steam.20';t2=self.thin_template(v2,newer)
        r=self.h('prefix-layout',t2,prefix,v2,1);self.assertEqual((r['rc'],r['thin'],r['refreshed'],r['thin_version']),(0,1,1,v2))
        self.assertEqual((prefix/'drive_c/windows/win.ini').read_bytes(),b'[w2]\n');self.assertEqual((prefix/'user.reg').read_bytes(),b'game\n')
        self.assertFalse((prefix/'drive_c/windows/new/x.dll').exists());self.assertTrue((prefix/'drive_c/windows/new').is_dir())
        # no base layer (rollback to a runtime without base_layers): the thin prefix becomes thick
        r=self.h('prefix-layout',t2,prefix,v2,0);self.assertEqual((r['rc'],r['thin'],r['stamp_thin']),(0,0,0))
        self.assertEqual((prefix/'drive_c/windows/system32/kernel32.dll').read_bytes(),newer['drive_c/windows/system32/kernel32.dll'])
        self.assertEqual(self.h('stamp',prefix)['version'],v2);self.assertEqual((prefix/'user.reg').read_bytes(),b'game\n')
        # a thick prefix is never made thin
        r=self.h('prefix-layout',t2,prefix,v2,3);self.assertEqual((r['rc'],r['already'],r['thin']),(0,1,0))
        thick=self.work/'prefixes/steam-40';self.h('prefix-layout',t,thick,v,0)
        r=self.h('prefix-layout',t2,thick,v2,3);self.assertEqual((r['rc'],r['thin'],r['refreshed']),(0,0,1))
        # without THIN_NEW a new prefix is thick; a template without the layout keeps every prefix thick
        r=self.h('prefix-layout',t,self.work/'prefixes/steam-50',v,1);self.assertEqual((r['rc'],r['thin']),(0,0))
        r=self.h('prefix-layout',self.thin_template(v,self.THIN,thin=False),self.work/'prefixes/steam-60',v,3);self.assertEqual((r['rc'],r['thin']),(0,0))
    def test_thin_prefix_survives_an_interruption(self):
        v='0.2.0-ps5steam.19';t=self.thin_template(v,self.THIN)
        for at in range(1,12):
            prefix=self.work/f'prefixes/steam-{70+at}'
            r=self.h('prefix-layout',t,prefix,v,3,at,errno.EIO)
            if r['rc']==0:break
            self.assertFalse(prefix.exists())
            r=self.h('prefix-layout',t,prefix,v,3);self.assertEqual((r['rc'],r['thin']),(0,1),at)
            self.assertTrue((prefix/'drive_c/windows/temp').is_dir())
    def test_base_layer_from_the_template_with_marker_last(self):
        v='0.2.0-ps5steam.19';t=self.thin_template(v,self.THIN);base=self.work/'base'
        r=self.h('base',t,base,v);self.assertEqual((r['rc'],r['total'],r['done'],r['ready'],r['managed_end']),(0,3,3,1,0))
        self.assertEqual((base/v/'windows/system32/kernel32.dll').read_bytes(),self.THIN['drive_c/windows/system32/kernel32.dll'])
        self.assertEqual(stat.S_IMODE((base/v/'windows/Fonts/arial.ttf').stat().st_mode),0o666)
        self.assertEqual(stat.S_IMODE((base/v/'windows/system32').stat().st_mode),0o777)
        self.assertFalse((base/v/'windows/win.ini').exists());self.assertFalse((base/v/'windows/Fonts/.ps5steam-keep').exists())
        digest=hashlib.sha256((t/'template.json').read_bytes()).hexdigest()
        self.assertEqual((base/v/'.ps5pcgl-base').read_text(),'ps5pcgl-base/1 %s 3 3600 %s\n'%(v,digest))   # 1.4.5: bound to template.json
        r=self.h('base',t,base,v);self.assertEqual((r['rc'],r['already']),(0,1))
        # interrupted: no marker, the next run reuses the good files and repairs a damaged one
        v2='0.2.0-ps5steam.20';t2=self.thin_template(v2,self.THIN)
        r=self.h('base',t2,base,v2,2,errno.EIO);self.assertEqual((r['rc'],r['ready']),(-1,0));self.assertFalse((base/v2/'.ps5pcgl-base').exists())
        (base/v2/'windows/system32').mkdir(parents=True,exist_ok=True);(base/v2/'windows/system32/kernel32.dll').write_bytes(b'Z'*3000)
        r=self.h('base',t2,base,v2);self.assertEqual((r['rc'],r['ready']),(0,1))
        self.assertEqual((base/v2/'windows/system32/kernel32.dll').read_bytes(),self.THIN['drive_c/windows/system32/kernel32.dll'])
        r=self.h('base',self.thin_template('0.2.0-ps5steam.21',self.THIN,thin=False),base,'0.2.0-ps5steam.21')
        self.assertEqual((r['rc'],r['errno'],r['ready']),(-1,errno.ENOTSUP,0))
        r=self.h('base',t,self.work/'base2',v,0,0,'1');self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOSPC))
        damaged=t/'drive_c/windows/syswow64/d3d9.dll';damaged.write_bytes(b'Q'*500)
        r=self.h('base',t,self.work/'base3',v);self.assertEqual((r['rc'],r['errno'],r['ready']),(-1,errno.EIO,0))

    def test_base_layer_background_job_shared_with_the_launch(self):
        """O11: the background job prepares the base layer once; a launch meanwhile waits (the job's bytes as its progress) and
        finds it ready (one copy, no race); giving up the wait never stops the job; a failed or stopped job leaves the launch
        today's path (it resumes the good files); one job at a time; a folder that is no runtime is skipped (nothing written)."""
        v='0.2.0-ps5pcgl.39';t=self.thin_template(v,self.THIN)
        def run(scenario,*extra,base=None):
            base=base or self.work/f'base-{scenario}';return base,self.h('base-bg',t,base,v,scenario,*extra)
        base,r=run('concurrent','40')
        self.assertEqual((r['start'],r['busy'],r['rc'],r['waited'],r['already'],r['state'],r['ready'],r['managed_end']),(0,1,0,1,1,2,1,0))
        self.assertGreater(r['wait_calls'],0);self.assertEqual(r['wait_total'],3600)   # the job's bytes shown while waiting
        copies=[d for d in r['diag'] if d[:2]==[0,406]]
        self.assertEqual(copies,[[0,406,3]])                                         # copied once, by the job
        self.assertIn([0,407,1],r['diag']);self.assertIn([0,407,2],r['diag']);self.assertIn([0,408,0],r['diag']);self.assertIn([0,409,0],r['diag'])
        self.assertEqual((base/v/'windows/system32/kernel32.dll').read_bytes(),self.THIN['drive_c/windows/system32/kernel32.dll'])
        # the launch gives up waiting (its cancel): ECANCELED for it, the job still finishes
        base,r=run('cancel-wait','60')
        self.assertEqual((r['busy'],r['rc'],r['errno'],r['waited'],r['state'],r['ready'],r['managed_end']),(1,-1,errno.ECANCELED,1,2,1,0))
        # the job fails (I/O at its 2nd checkpoint): no marker from it, the launch installs (resumes) and succeeds
        base,r=run('fail','0','2',str(errno.EIO))
        self.assertEqual((r['state'],r['job_errno'],r['rc'],r['already'],r['ready'],r['managed_end']),(3,errno.EIO,0,0,1,0))
        self.assertIn([1,407,errno.EIO],r['diag'])
        # teardown stops the job after its current file: cancelled, no marker; the launch resumes the files already there
        base,r=run('stop','50')
        self.assertEqual((r['busy'],r['state'],r['job_errno'],r['rc'],r['already'],r['ready'],r['managed_end']),(1,4,errno.ECANCELED,0,0,1,0))
        self.assertGreaterEqual(r['reused'],1);self.assertIn([0,407,5],r['diag'])
        # one job at a time: a second start while the first runs starts nothing
        base,r=run('twice','20')
        self.assertEqual((r['start'],r['start2'],r['state'],r['ready']),(0,1,2,1))
        self.assertEqual([d for d in r['diag'] if d[:2]==[0,406]],[[0,406,3]])
        # ready already: nothing copied, state READY (stage 3)
        base,r=run('alone',base=base)
        self.assertEqual((r['start'],r['state'],r['ready']),(0,2,1));self.assertEqual(r['diag'],[[0,407,1],[0,407,3]])   # nothing copied
        # not a runtime (or no /data root): skipped before anything is written
        base,r=run('skip',base=self.work/'base-skip')
        self.assertEqual((r['start'],r['state'],r['ready']),(0,5,0));self.assertEqual(r['diag'],[[0,407,4]])
        self.assertFalse((self.work/'base-skip').exists())
        # bad arguments: refused before a thread
        r=self.h('base-bg',t,'relative',v,'alone');self.assertEqual(r['start'],-1)

    def test_base_layer_marker_is_bound_to_the_template_and_written_after_everything(self):
        """1.4.5 review (findings 1, 6): the marker names the template.json digest; a same-version template repaired or replaced
        (another digest) installs the layer again (good files kept, the changed one replaced); a marker of 1.4.4 (no digest) too; the
        background job takes only the pinned digest (EBADMSG, nothing written); a failure at any step before the marker (the folder
        fsyncs included) leaves no marker and the next run completes; after the teardown's stop no job starts."""
        v='0.2.0-ps5pcgl.39';t=self.thin_template(v,self.THIN);base=self.work/'base-bind'
        self.assertEqual(self.h('base',t,base,v)['rc'],0)
        good=hashlib.sha256((t/'template.json').read_bytes()).hexdigest()
        r=self.h('base',t,base,v);self.assertEqual((r['rc'],r['already']),(0,1))
        # a repaired template of the same version with another kernel32.dll: installed again
        files=dict(self.THIN);files['drive_c/windows/system32/kernel32.dll']=b'N'*3000
        t2=self.thin_template(v,files);r=self.h('base',t2,base,v)
        self.assertEqual((r['rc'],r['already'],r['reused']),(0,0,2))
        self.assertEqual((base/v/'windows/system32/kernel32.dll').read_bytes(),b'N'*3000)
        self.assertTrue((base/v/'.ps5pcgl-base').read_text().endswith(hashlib.sha256((t2/'template.json').read_bytes()).hexdigest()+'\n'))
        # an older marker without the digest: not ready for an install (ready for the launch's [prefix] base line as before)
        (base/v/'.ps5pcgl-base').write_text('ps5pcgl-base/1 %s 3 3600\n'%v)
        r=self.h('base',t2,base,v);self.assertEqual((r['rc'],r['already'],r['reused'],r['ready']),(0,0,3,1))
        # the background job with another digest than the pinned one: refused before any copy
        r=self.h('base-bg',t,self.work/'base-pin',v,'alone','0','0','0',good)
        self.assertEqual((r['state'],r['ready']),(2,1))
        r=self.h('base-bg',t,self.work/'base-pin2',v,'alone','0','0','0','0'*64)
        self.assertEqual((r['state'],r['job_errno'],r['ready']),(3,errno.EBADMSG,0));self.assertIn([1,407,errno.EBADMSG],r['diag'])
        self.assertFalse((self.work/'base-pin2'/v/'windows').exists())
        # a failure at every checkpoint before the marker: no marker, then the next run completes
        marker=[]
        for at in range(1,40):
            b=self.work/f'base-fault-{at}';r=self.h('base',t,b,v,at,errno.EIO)
            if r['rc']==0:break
            marker.append((b/v/'.ps5pcgl-base').exists())
            r=self.h('base',t,b,v);self.assertEqual((r['rc'],r['ready']),(0,1),at)
        self.assertGreater(len(marker),4)
        self.assertEqual(marker[:-1],[False]*(len(marker)-1))   # only the check after the marker's own write can leave it
        # the teardown's stop closes the starts
        r=self.h('base-bg',t,self.work/'base-closed',v,'closed');self.assertEqual((r['start'],r['errno']),(-1,errno.ECANCELED))
        self.assertFalse((self.work/'base-closed').exists())

    def test_atomic_write_and_read_never_follow_a_planted_entry(self):
        """1.4.5 review (finding 4): a hard link planted at the temporary name is replaced, never truncated through; a FIFO is
        refused at once (no blocking open), a link too."""
        target=self.work/'cache.bin';other=self.work/'other.txt';other.write_text('keep me')
        os.link(other,self.work/'cache.bin.ps5steam-tmp')
        r=self.h('atomic',target,'fresh','600');self.assertEqual(r['rc'],0)
        self.assertEqual((target.read_text(),other.read_text()),('fresh','keep me'))
        self.assertFalse((self.work/'cache.bin.ps5steam-tmp').exists())
        fifo=self.work/'fifo.bin';os.mkfifo(fifo)
        r=self.h('read',fifo,1024);self.assertEqual((r['rc'],r['errno']),(-1,errno.EINVAL))
        link=self.work/'link.bin';link.symlink_to(other)
        self.assertEqual(self.h('read',link,1024)['rc'],-1)

    def test_base_layer_background_job_is_race_free_under_thread_sanitizer(self):
        """O11: the job's thread and the launch's thread share the slot and its progress - TSan over the waiting scenarios."""
        program=self.work/'runtime-tsan'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=thread','-DAPP_PATHS_TEST','-DRUNTIME_PROSPERO_TEST',
                        '-I',str(ROOT/'src'),str(ROOT/'tests/runtime_prospero_harness.c'),str(ROOT/'src/runtime_prospero.c'),
                        str(ROOT/'src/app_paths.c'),str(ROOT/'src/memory_budget.c'),'-o',str(program)],check=True)
        v='0.2.0-ps5pcgl.39';t=self.thin_template(v,self.THIN)
        for scenario,delay in (('concurrent','40'),('cancel-wait','60'),('stop','50'),('twice','20')):
            with self.subTest(scenario=scenario):
                out=subprocess.run([str(program),'base-bg',str(t),str(self.work/f'tsan-{scenario}'),v,scenario,delay],capture_output=True,
                                   env={**os.environ,'TSAN_OPTIONS':'halt_on_error=1'},timeout=120)
                self.assertEqual(out.returncode,0,out.stderr.decode(errors='replace')[-3000:])
                self.assertEqual(json.loads(out.stdout)['ready'],1)

    def test_wave4_dead_zone_is_written_only_when_the_runtime_declares_it(self):
        # Our pinned fork (third_party/prospero-win/UPSTREAM.json) declares these capabilities; each must be known
        # to the generator and to WP-K's manifest writer. Since 0.2.0-ps5steam.4 the dead zone is one of them
        # (fork 0011/0012), with media (0006-0008) and the components' vkd3d and dotnet.
        upstream=json.loads((ROOT/'third_party/prospero-win/UPSTREAM.json').read_text())
        fork=upstream['fork']['capabilities']
        comps={c for s in upstream.get('components',{}).values() for c in s.get('capabilities',[])}
        self.assertEqual(sorted(fork),sorted({c for p in upstream['fork']['patches'] for c in p['capabilities']}|comps))
        # .40 and .45 flags live outside the full 32-bit mask. Check each independently.
        flags=MANIFEST_FLAGS
        self.assertTrue({'stall_hint','hud_xl','pad_switch'}.issubset(fork))
        if VERSION=='0.2.0-ps5pcgl.45' or '0.2.0-ps5pcgl.45' in upstream['fork']['previous']:
            self.assertTrue(flags.issubset(fork))
        doc=self.work/'flags.json'
        for names in ([],*([flag] for flag in sorted(flags)),fork):
            doc.write_text(manifest({},upstream['fork']['runtime_version'],names))
            parsed=self.h('manifest',doc)
            self.assertEqual(parsed['rc'],0)
            for flag in flags:self.assertEqual(parsed[flag],flag in names)
        r=self.h('capbits',*(c for c in fork if c not in flags))
        self.assertTrue(all(r['bits']),fork);self.assertEqual(r['limit'],128)
        pinned=0
        for b in r['bits']:pinned|=b
        CAP_DEADZONE=self.h('capbits','deadzone')['bits'][0]
        later=0
        for b in self.h('capbits','vkd3d','media','dotnet','ds_extras','ds_summary','input_switch','mouse_wheel','amd_ags','vkd3d_env',
                        *self.CAPS19,'stall_text','url_open','chromium_memory','game_locale',
                        'wine_d3d_config','dxvk3','child_processes','hud')['bits']:later|=b   # .4, .5, .6, .15, .16, .19, .20, .21, .23 and .37 additions
        self.assertEqual(pinned&~(CAP_DUALSENSE|CAP_DEADZONE|later),CAP_RETURN|CAP_EXIT|CAP_STICK|CAP_LIB128)
        manifest_py=(ROOT/'docker/runtime/runtime_manifest.py').read_text()
        for c in fork:self.assertIn('"%s"'%c,manifest_py)
        self.assertEqual(CAP_DEADZONE,256);self.assertTrue(pinned&CAP_DEADZONE)
        for caps in (0,pinned&~CAP_DEADZONE):
            rc,text,path=self.render(caps,input_mode=IN_KEYBOARD,mouse_stick=3,deadzone=35)
            self.assertEqual(rc,0);self.assertNotIn(b'deadzone',text);self.contract_ok(path)
        rc,text,path=self.render(pinned,input_mode=IN_KEYBOARD,mouse_stick=3,deadzone=35)
        self.assertEqual(rc,0)
        self.assertIn(b'stick_deadzone = 35\n',text)
        self.assertIn(self.parse('profile',path)['status'],(PW_ERR_UNSUPPORTED,PW_ERR_MALFORMED))  # v0.2.0 parser refuses the key
        out=subprocess.run([str(self.fork_contract),'profile',str(path)],capture_output=True,env=ENV,timeout=60)
        self.assertEqual(json.loads(out.stdout)['status'],PW_OK,out.stderr)   # the pinned fork's parser (0011) takes it
        rc,text,_=self.render(CAP_DEADZONE,deadzone=0);self.assertEqual(rc,0);self.assertNotIn(b'deadzone',text)
        rc,_,_=self.render(CAP_DEADZONE,deadzone=51);self.assertEqual(rc,E['INPUT'])
        d,_=self.runtime_dir(['return','deadzone'])
        self.assertEqual(self.h('check',d,0)['caps'],CAP_RETURN|CAP_DEADZONE|CAP_WINE_DEBUG)

    def test_builtin_ddraw_is_merged_into_dll_overrides_for_every_graphics_api(self):
        # Kao 2000 ships its own DDRAW.dll; "Wbudowany Wine" forces Wine's (ddraw=b) next to each graphics table.
        cases=[(GFX_AUTO,'auto','ddraw=b','ddraw=b'),(GFX_GDI,'gdi','ddraw=b','ddraw=b'),
               (GFX_DXVK,'dxvk','d3d8,d3d9,d3d10core,d3d11,dxgi=n;ddraw=b','d3d8,d3d9,d3d10core,d3d11,dxgi=n;ddraw=b'),
               (GFX_OPENGL,'opengl','ddraw=b','ddraw=b;opengl32=n'),
               (GFX_D3D12,'d3d12','d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b;ddraw=b','d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b;ddraw=b')]
        for gfx,label,line,effective in cases:
            for ddraw in (0,1):
                with self.subTest(label=label,ddraw=ddraw):
                    rc,text,path=self.render(CAP_VKD3D if gfx==GFX_D3D12 else 0,graphics=gfx,arch=32,ddraw=ddraw)
                    self.assertEqual(rc,0)
                    r=self.contract_ok(path)
                    if ddraw:
                        self.assertIn(('dll_overrides = %s\n'%line).encode(),text)
                        self.assertEqual((r['dll_overrides'],r['effective_dll']),(line,effective))
                    else:
                        self.assertNotIn(b'ddraw',text)
                    self.assertIn(('graphics = %s\n'%('dxvk' if label=='d3d12' else label)).encode(),text)
        # An existing overrides string: other entries kept, every ddraw mention replaced by one ddraw=b.
        for extra,line in [('xinput1_3=n','d3d8,d3d9,d3d10core,d3d11,dxgi=n;xinput1_3=n;ddraw=b'),
                           ('ddraw=n;dinput=n','d3d8,d3d9,d3d10core,d3d11,dxgi=n;dinput=n;ddraw=b'),
                           ('dsound,DDRAW.dll,dinput8=n,b;*ddraw=n','d3d8,d3d9,d3d10core,d3d11,dxgi=n;dsound,dinput8=n,b;ddraw=b'),
                           ('ddrawex=n','d3d8,d3d9,d3d10core,d3d11,dxgi=n;ddrawex=n;ddraw=b')]:
            with self.subTest(extra=extra):
                rc,text,path=self.render(graphics=GFX_DXVK,extra_dll=extra,ddraw=1)
                self.assertEqual(rc,0);self.assertIn(('dll_overrides = %s\n'%line).encode(),text)
                self.assertEqual(self.contract_ok(path)['dll_overrides'],line)
        # The 256-character limit of the schema holds with the extra entry; bad values are refused.
        rc,text,path=self.render(graphics=GFX_AUTO,extra_dll='a'*248,ddraw=1);self.assertEqual(rc,0);self.contract_ok(path)
        self.assertEqual(self.render(graphics=GFX_AUTO,extra_dll='a'*249,ddraw=1)[0],E['DLL'])
        rc,text,path=self.render(graphics=GFX_DXVK,extra_dll='a'*215,ddraw=1);self.assertEqual(rc,0)
        self.assertEqual(len(self.contract_ok(path)['dll_overrides']),256)
        self.assertEqual(self.render(graphics=GFX_DXVK,extra_dll='a'*216,ddraw=1)[0],E['DLL'])
        self.assertEqual(self.render(ddraw=2)[0],E['DLL'])

    def test_dll_override_merge_rules(self):
        cases=[('','ddraw','b',0,'ddraw=b'),('ddraw=n','ddraw','b',0,'ddraw=b'),(';;a=n;;','ddraw','b',0,'a=n;ddraw=b'),
               ('a,ddraw,b=n;c','ddraw','b',0,'a,b=n;c;ddraw=b'),('DDraw.DLL=n,b;ddraw.dll.x=n','ddraw','b',0,'ddraw.dll.x=n;ddraw=b'),
               ('ddraw','ddraw','b',0,'ddraw=b'),('x=n','ddraw','',0,'x=n;ddraw=')]
        for text,dll,order,rc,out in cases:
            with self.subTest(text=text):
                self.assertEqual(self.h('dllset',text,257,dll,order),{'rc':rc,'errno':0,'text':out})
        self.assertEqual(self.h('dllset','abc=n',12,'ddraw','b'),{'rc':-1,'errno':errno.ENAMETOOLONG,'text':'abc=n'})
        self.assertEqual(self.h('dllset','abc=n',14,'ddraw','b')['text'],'abc=n;ddraw=b')
        for dll,order in [('','b'),('a;b','b'),('a=b','b'),('a,b','b'),('ddraw','b;x'),('dd raw','b')]:
            with self.subTest(dll=dll,order=order):
                self.assertEqual(self.h('dllset','x=n',257,dll,order)['errno'],errno.EINVAL)

    def test_names_are_cleaned_and_cut_on_character_boundaries(self):
        rc,_,path=self.render(name=b'Half\\x09Life\\x0a2\\x7f')
        self.assertEqual(self.contract_ok(path)['name'],'Half Life 2')
        rc,_,path=self.render(name=b'   ')
        self.assertEqual(self.contract_ok(path)['name'],'Steam 220')
        long='Zażółć gęślą jaźń '*12
        rc,_,path=self.render(name=long.encode())
        name=self.contract_ok(path)['name']
        self.assertLessEqual(len(name.encode()),96);self.assertTrue(long.startswith(name))
        rc,_,path=self.render(name=b'Bad\\xff\\xc3UTF\\xe2\\x82')
        self.assertEqual(self.contract_ok(path)['name'],'Bad??UTF??')

    def test_malformed_specs_are_refused_with_specific_errors(self):
        cases=[({'appid':0},'APPID'),({'install_dir':'data/x'},'INSTALL_DIR'),({'install_dir':'/data/../x'},'INSTALL_DIR'),
               ({'install_dir':'/data/a:b'},'INSTALL_DIR'),({'executable':''},'EXECUTABLE'),({'executable':'../hl2.exe'},'EXECUTABLE'),
               ({'executable':'bin\\..\\hl2.exe'},'EXECUTABLE'),({'executable':'hl2.bat'},'EXECUTABLE'),({'executable':'C:hl2.exe'},'EXECUTABLE'),
               ({'executable':'a*b.exe'},'EXECUTABLE'),({'executable':'dir./hl2.exe'},'EXECUTABLE'),({'executable':'.exe'},'EXECUTABLE'),
               ({'executable':'bin/'},'EXECUTABLE'),({'executable':b'h\\x01l.exe'},'EXECUTABLE'),({'executable':b'h\\xa9.exe'},'EXECUTABLE'),
               ({'install_dir':b'/data/\\xed\\xa0\\x80'},'INSTALL_DIR'),({'arguments':b'\\xc0\\xaf'},'ARGUMENTS'),
               ({'executable':b'\\xf4\\x90\\x80\\x80.exe'},'EXECUTABLE'),({'working_dir':'../up'},'WORKING_DIR'),
               ({'executable':'d/'*120+'x.exe'},'PATH_LONG'),({'arguments':'-a "unclosed'},'ARGUMENTS'),({'arguments':b'-a\\x09b'},'ARGUMENTS'),
               ({'extra_dll':'d3d9=n b'},'DLL'),({'extra_dll':'x/y=n'},'DLL'),({'graphics':GFX_OPENGL,'extra_dll':'opengl32=b'},'DLL'),
               ({'extra_dll':'a'*240},'DLL'),({'arch':48},'ARCH'),({'graphics':9},'GRAPHICS'),({'input_mode':7},'INPUT'),
               ({'mouse_stick':9},'INPUT'),({'mouse_speed':20001},'INPUT'),({'button.cross':'pgup'},'KEY'),({'stick.left_stick_up':'W'},'KEY'),
               ({'preset':'mine'},'PRESET'),({'desktop':'100x100'},'DISPLAY'),({'desktop':'4000x2000'},'DISPLAY'),({'scaling':3},'DISPLAY'),
               ({'cpu':3},'DISPLAY'),({'unterminated':1},'ARGUMENT')]
        for fields,error in cases:
            with self.subTest(fields=fields):
                rc,_,_=self.render(**fields);self.assertEqual(rc,E[error])
        r=self.h('render-small',self.spec(),40);self.assertEqual((r['rc'],r['empty']),(E['TOO_LARGE'],1))
        # Boundaries that must still pass.
        for fields in [{'arguments':'x'*512},{'mouse_speed':20000},{'desktop':'3840x2160'},{'desktop':'320x200'},
                       {'executable':'d/'*124+'x.exe','install_dir':'/dd'},{'extra_dll':'xinput1_3=n'}]:
            with self.subTest(ok=fields):
                rc,_,path=self.render(**fields);self.assertEqual(rc,0);self.contract_ok(path)

    def test_key_vocabulary_matches_the_runtime(self):
        good=subprocess.run([str(self.bin),'keys',*KEYS],capture_output=True,text=True,env=ENV).stdout.split()
        self.assertEqual(good,['1']*len(KEYS))
        bad=subprocess.run([str(self.bin),'keys',*BAD_KEYS],capture_output=True,text=True,env=ENV).stdout.split()
        self.assertEqual(bad,['0']*(len(BAD_KEYS)-2)+['1','0'])  # '' means unset
        for key in KEYS:
            with self.subTest(key=key):
                rc,_,path=self.render(input_mode=IN_KEYBOARD,**{'button.square':key})
                self.assertEqual(rc,0);self.contract_ok(path)

    def test_randomized_specs_never_produce_a_refused_profile(self):
        rng=random.Random(4711);hostile=b'abcXYZ019 ._-()[]&+\'"\\/:*<>|?\x01\x09\x7f\xc3\xa9'
        safe=b'abcXYZ019 ._-()[]&+\''
        def junk(alphabet,n):return ''.join(f'\\x{b:02x}' for b in bytes(rng.choice(alphabet) for _ in range(rng.randint(0,n)))).encode()
        def pick(good,bad):return rng.choice(good) if rng.random()<0.96 else rng.choice(bad)
        produced=refused=0
        for i in range(150):
            fields={'appid':pick([1,220,4294967295],[0]),'name':junk(hostile,60),
                    'executable':pick([junk(safe.replace(b' ',b''),12)+b'x'],[junk(hostile,20)])+pick([b'.exe',b'.EXE'],[b'',b'.dll']),
                    'working_dir':pick([b'',junk(safe,10)],[junk(hostile,10)]),'arguments':pick([junk(safe,40),b'"a b" c'],[junk(hostile,30)]),
                    'arch':pick([32,64],[16]),'graphics':pick([0,1,2,3,5],[4,6]),'input_mode':pick([0,2,3],[1,4]),'mouse_stick':pick([0,1,2,3],[4]),
                    'mouse_speed':pick([0,1,1200,20000],[20001]),'extra_dll':pick(['','xinput1_3=n','a;b=n,b'],['bad dll']),
                    'preset':pick(['','ps5steam-xinput','ps5steam-mouse','ps5steam-arrows'],['ps5steam-wasd','other']),
                    'menu':rng.randint(0,1),'show_fps':rng.randint(0,1),'desktop':pick(['','800x600','3840x2160'],['1x1'])}
            for b in rng.sample(BUTTONS,3): fields['button.'+b]=pick(KEYS,BAD_KEYS)
            rc,text,path=self.render(0,**fields)
            if rc==0:
                produced+=1;self.contract_ok(path)
            else:refused+=1
        self.assertGreater(produced,40);self.assertGreater(refused,20)

    def test_presets_parse_and_install(self):
        for i in range(4):
            out=self.work/f'preset{i}.input';r=self.h('preset',i,0,out)
            if i==1: self.assertEqual(r['rc'],E['UNSUPPORTED']);continue
            self.assertEqual(r['rc'],0)
            p=self.parse('input',out);self.assertEqual(p['status'],PW_OK,out.read_text())
            self.assertEqual(p['input']['mode'],1 if i==0 else 0)
        r=self.h('preset',1,CAP_STICK,self.work/'wasd.input');self.assertEqual(r['rc'],0)
        self.assertIn('left_stick_up = w',(self.work/'wasd.input').read_text())
        pw=self.work/'pw'
        r=self.h('presets',0,pw);self.assertEqual((r['rc'],r['written'],r['managed_end']),(0,3,0))
        self.assertEqual(sorted(p.name for p in (pw/'input').iterdir()),['ps5steam-arrows.input','ps5steam-mouse.input','ps5steam-xinput.input'])
        self.assertEqual(stat.S_IMODE((pw/'input/ps5steam-mouse.input').stat().st_mode),0o666)
        self.assertEqual(self.h('presets',0,pw)['written'],0)
        self.assertEqual(self.h('presets',CAP_STICK,pw)['written'],1)

    def test_profile_install_is_atomic_and_digest_matches(self):
        pw=self.work/'pw'
        r=self.h('install-profile',self.spec(),0,pw)
        self.assertEqual((r['rc'],r['managed_end']),(0,0))
        data=(pw/'profiles/steam-220.profile').read_bytes()
        self.assertEqual(r['sha256'],hashlib.sha256(data).hexdigest())
        self.assertEqual(stat.S_IMODE((pw/'profiles/steam-220.profile').stat().st_mode),0o666)
        self.assertEqual(self.h('install-profile',self.spec(),0,pw)['rc'],0)
        self.assertEqual([p.name for p in (pw/'profiles').iterdir()],['steam-220.profile'])
        r=self.h('install-profile',self.spec(appid=0),0,pw);self.assertEqual((r['rc'],r['errno']),(-1,errno.EINVAL))
        (pw/'profiles/steam-221.profile').symlink_to('/etc/hosts')
        r=self.h('install-profile',self.spec(appid=221),0,pw);self.assertEqual((r['rc'],r['errno']),(-1,errno.ELOOP))

    # ---- profiles.lst ------------------------------------------------------------------
    def merge(self,existing,limit,ids,scanned='-'):
        src='-'
        if existing is not None:
            src=self.work/f'in{random.random()}.lst';src.write_bytes(existing)
        out=self.work/f'out{random.random()}.lst'
        r=self.h('merge',src,limit,out,scanned,*ids)
        self.assertEqual(r['managed_end'],0)
        return r,(out.read_bytes() if r['rc']==0 else None),out
    def test_index_merge_keeps_foreign_entries_and_respects_limits(self):
        existing=(b'# my games\r\nfoo.profile\r\n  steam-10.profile  \r\n; note\r\nbar_2.profile\r\nBad Name.profile\r\n'
                  b'foo.profile\r\n../x.profile\r\nsteam-abc.profile\r\n\r\n')
        r,text,out=self.merge(existing,32,[220,10,220])
        self.assertEqual((r['rc'],r['foreign'],r['ours'],r['invalid'],r['duplicates']),(0,3,2,2,1),text)
        c=self.parse('catalog',out)
        self.assertEqual(c,{'status':0,'names':['foo.profile','bar_2.profile','steam-abc.profile','steam-220.profile','steam-10.profile']})
        self.assertIn(b'# my games\n',text);self.assertIn(b'; note\n',text);self.assertIn(b'# ps5pcgamelauncher: invalid entry disabled: Bad Name.profile',text)
        r,text,out=self.merge(None,32,[5],'zz.profile,steam-9.profile,Bad,aa.profile,zz.profile')
        self.assertEqual((r['created'],r['foreign'],r['ours']),(1,2,1))
        self.assertEqual(self.parse('catalog',out)['names'],['zz.profile','aa.profile','steam-5.profile'])
        many=b''.join(b'g%d.profile\n'%i for i in range(31))
        r,text,out=self.merge(many,32,[1,2,3])
        self.assertEqual((r['rc'],r['ours'],r['dropped']),(0,1,2))
        c=self.parse('catalog',out);self.assertEqual(c['status'],0);self.assertEqual(c['names'][-1],'steam-1.profile');self.assertEqual(len(c['names']),32)
        r,_,_=self.merge(many+b'g31.profile\n',32,[1]);self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOSPC))
        r,text,out=self.merge(many+b'g31.profile\n',128,list(range(1,200)))
        self.assertEqual((r['rc'],r['ours'],r['dropped']),(0,96,103))
        self.assertEqual(self.parse('catalog',out)['status'],PW_ERR_LIMIT)  # upstream limit 32: needs the library128 fork
        r,_,_=self.merge(b'x.profile\n',32,[0]);self.assertEqual((r['rc'],r['errno']),(-1,errno.EINVAL))
        r,_,_=self.merge(b'x.profile\n',0,[1]);self.assertEqual(r['rc'],-1)
    def test_index_merge_names_epic_profiles_by_stem(self):
        # Section H: our lines are "<game id stem>.profile" of any provider (game_id.h); other names stay foreign.
        epic=(1<<28)|3
        r,text,out=self.merge(b'epic-3.profile\nepic-x.profile\nepicgame.profile\nsteam-5.profile\n',32,[epic,220])
        self.assertEqual((r['rc'],r['foreign'],r['ours']),(0,2,2),text)
        self.assertEqual(self.parse('catalog',out)['names'],['epic-x.profile','epicgame.profile','epic-3.profile','steam-220.profile'])
        r,_,_=self.merge(b'',32,[(15<<28)|1]);self.assertEqual((r['rc'],r['errno']),(-1,errno.EINVAL))   # no provider 15
    def test_index_sync_scans_directory_when_no_index_exists(self):
        pw=self.work/'pw';(pw/'profiles').mkdir(parents=True)
        for n in ['pinball.profile','steam-77.profile','notes.txt','Upper.profile']:(pw/'profiles'/n).write_text('x')
        r=self.h('sync',pw,0,220,77)
        self.assertEqual((r['rc'],r['created'],r['foreign'],r['ours'],r['managed_end']),(0,1,1,2,0))
        self.assertEqual(self.parse('catalog',pw/'profiles/profiles.lst')['names'],['pinball.profile','steam-220.profile','steam-77.profile'])
        r=self.h('sync',pw,0,300)
        self.assertEqual((r['created'],r['foreign'],r['ours']),(0,1,1))
        self.assertEqual(self.parse('catalog',pw/'profiles/profiles.lst')['names'],['pinball.profile','steam-300.profile'])
        # Integration (uninstall of the last Steam game): no appids drops only our lines.
        r=self.h('sync',pw,0)
        self.assertEqual((r['rc'],r['foreign'],r['ours'],r['managed_end']),(0,1,0,0))
        self.assertEqual(self.parse('catalog',pw/'profiles/profiles.lst')['names'],['pinball.profile'])
        (pw/'profiles/profiles.lst').write_bytes(b'x'*70000)
        r=self.h('sync',pw,0,1);self.assertEqual((r['rc'],r['errno']),(-1,errno.EFBIG))

    # ---- runtime folder ------------------------------------------------------------------
    def runtime_dir(self,caps=None,version='0.2.0-ps5steam1',name='ps5steam-runtime.json'):
        d=self.work/'PPSA99995';d.mkdir()
        files={'eboot.bin':(os.urandom(5000),True),'sce_module/libc.prx':(os.urandom(3000),True),
               'win/wine/lib/wine/x86_64-unix/ntdll.prx':(os.urandom(70000),True),'win/wine/share/wine/nls/c_1252.nls':(os.urandom(100),False),
               'lapy.elf':(b'\x7fELF'+os.urandom(64),False),'sce_sys/param.json':(b'{}',False)}
        for p,(data,ex) in files.items():
            (d/p).parent.mkdir(parents=True,exist_ok=True);(d/p).write_bytes(data);(d/p).chmod(0o755 if ex else 0o644)
        (d/name).write_text(manifest(files,version,caps))
        return d,files
    def test_private_package_requires_pinned_version_and_regular_ntdll(self):
        d,files=self.runtime_dir(version=VERSION,name='ps5pcgl-runtime.json')
        doc=d/'ps5pcgl-runtime.json'
        self.assertEqual(self.h('check',d,4)['status'],0)
        doc.write_text(manifest(files,'0.2.0-ps5steam.33'))
        self.assertEqual(self.h('check',d,4)['status'],2)
        r=self.h('check',d,0);self.assertEqual((r['status'],r['version']),(2,'0.2.0-ps5steam.33'))   # not under its family's name
        (d/'ps5steam-runtime.json').write_text(manifest(files,'0.2.0-ps5steam.33'))
        self.assertEqual(self.h('check',d,0)['status'],0);self.assertEqual(self.h('check',d,4)['status'],2)
        (d/'ps5steam-runtime.json').unlink()
        doc.write_text(manifest(files,'0.2.0-ps5steam.37'))          # the never published old name of .37: not the pin
        self.assertEqual(self.h('check',d,4)['status'],2)
        dll=d/'win/wine/lib/wine/x86_64-unix/ntdll.prx'
        doc.write_text(manifest({},VERSION))
        dll.unlink()
        self.assertEqual(self.h('check',d,4)['status'],3)
        dll.symlink_to(d/'eboot.bin')
        self.assertEqual(self.h('check',d,4)['status'],3)

    def test_runtime_check_reads_both_manifest_names(self):
        """docs/REBRAND.md: ps5pcgl-runtime.json from 0.2.0-ps5pcgl.37; a runtime up to 0.2.0-ps5steam.36 (PPSA99995's .33,
        a kept or rolled-back pw-0.2.0-ps5steam.36) has ps5steam-runtime.json - read when the new one is absent; the new name
        wins when both are there; neither manifest is a file of the runtime."""
        d,files=self.runtime_dir(['return'],version='0.2.0-ps5steam.36')
        r=self.h('check',d,1);self.assertEqual((r['status'],r['version'],r['files'],r['bad']),(0,'0.2.0-ps5steam.36',6,0))
        self.assertEqual(self.h('check',d,4)['status'],2)                   # private: .36 is not the current pin
        (d/'ps5pcgl-runtime.json').write_text(manifest(files,VERSION,['return','exit']))
        r=self.h('check',d,1);self.assertEqual((r['status'],r['version'],r['files']),(0,VERSION,6))
        self.assertEqual(r['caps']&(CAP_RETURN|CAP_EXIT),CAP_RETURN|CAP_EXIT)
        self.assertEqual(self.h('check',d,5)['status'],0)
        (d/'ps5pcgl-runtime.json').write_text('{')       # a bad (or retired, runtime_deploy.py) new manifest: the old one counts
        r=self.h('check',d,0);self.assertEqual((r['status'],r['version']),(0,'0.2.0-ps5steam.36'))
        self.assertEqual(self.h('check',d,4)['status'],2)                   # private: still not the pin
        (d/'ps5steam-runtime.json').write_text('{')
        self.assertEqual(self.h('check',d,0)['status'],2)                   # neither counts
        (d/'ps5steam-runtime.json').write_text(manifest(files,'0.2.0-ps5steam.36',['return']))
        both=dict(files);both['ps5steam-runtime.json']=(b'x',False);both['ps5pcgl-runtime.json']=(b'y',False)
        (d/'ps5pcgl-runtime.json').write_text(manifest(both,VERSION))   # listed manifests are skipped
        r=self.h('check',d,1);self.assertEqual((r['status'],r['bad']),(0,0))
        (d/'ps5steam-runtime.json').unlink();(d/'ps5pcgl-runtime.json').unlink()
        self.assertEqual(self.h('check',d,0)['status'],2)                   # RUNTIME_STATUS_MANIFEST: none

    def test_standalone_round_trip_33_37_33_with_a_stale_manifest(self):
        """Codex review 2026-12-14: PPSA99995 gets .33, then a standalone .37 (ps5pcgl-runtime.json beside the old manifest),
        then .33 again - an old deploy leaves the .37 manifest behind (runtime_deploy.py now retires it). runtime_check must
        check the files against the manifest of the runtime that is there: never .33 files against the .37 list."""
        d,a=self.runtime_dir(['return'],version='0.2.0-ps5steam.33')
        b=dict(a);b['win/wine/lib/wine/x86_64-unix/ntdll.prx']=(os.urandom(71000),True);b['eboot.bin']=(os.urandom(5100),True)
        def put(files,version,name,when):
            for rel,(data,ex) in files.items():(d/rel).write_bytes(data);(d/rel).chmod(0o755 if ex else 0o644)
            (d/name).write_text(manifest(files,version,['return','exit']));os.utime(d/name,(when,when))
        r=self.h('check',d,1);self.assertEqual((r['status'],r['version']),(0,'0.2.0-ps5steam.33'))
        put(b,VERSION,'ps5pcgl-runtime.json',2000000000)           # current pin deployed, the .33 manifest stays
        for flags in (0,1):
            r=self.h('check',d,flags);self.assertEqual((r['status'],r['version'],r['bad']),(0,VERSION,0))
        put(a,'0.2.0-ps5steam.33','ps5steam-runtime.json',2000000100)          # rolled back, the pinned manifest stale
        for flags in (0,1):
            r=self.h('check',d,flags);self.assertEqual((r['status'],r['version'],r['bad']),(0,'0.2.0-ps5steam.33',0))
        os.utime(d/'ps5pcgl-runtime.json',(2000000200,2000000200))            # the stale one even newer: its files are not there
        r=self.h('check',d,1);self.assertEqual((r['status'],r['version'],r['bad']),(0,'0.2.0-ps5steam.33',0))
        os.utime(d/'ps5steam-runtime.json',(2000000200,2000000200))           # same second: the new name first, then the files
        r=self.h('check',d,0);self.assertEqual((r['status'],r['version']),(0,'0.2.0-ps5steam.33'))
        (d/'ps5pcgl-runtime.json').write_text('{"retired":"ps5steam-runtime.json"}\n')   # runtime_deploy.py's retirement
        r=self.h('check',d,1);self.assertEqual((r['status'],r['version'],r['bad']),(0,'0.2.0-ps5steam.33',0))
        put(b,VERSION,'ps5pcgl-runtime.json',2000000300)           # current pin again: its manifest, its files
        r=self.h('check',d,5);self.assertEqual((r['status'],r['version'],r['bad']),(0,VERSION,0))
        for rel in ('win/wine/lib/wine/x86_64-unix/ntdll.prx','eboot.bin'):(d/rel).write_bytes(a[rel][0])   # .33 files, newer pinned list
        r=self.h('check',d,0);self.assertEqual((r['status'],r['version']),(0,'0.2.0-ps5steam.33'))   # the one that fits
        self.assertEqual(self.h('check',d,4)['status'],4)                    # private: the pinned ntdll.prx has another size
        (d/'eboot.bin').write_bytes(os.urandom(10))
        r=self.h('check',d,0);self.assertEqual((r['status'],r['version']),(4,VERSION))   # neither fits: the newer

    def test_runtime_check_levels_and_damage(self):
        d,files=self.runtime_dir(['return','exit','stick_keys','future-thing'])
        for flags in (0,1):
            r=self.h('check',d,flags)
            self.assertEqual((r['rc'],r['status'],r['version'],r['files'],r['bad'],r['managed_end']),(0,0,'0.2.0-ps5steam1',6,0,0))
            self.assertEqual(r['caps'],CAP_RETURN|CAP_EXIT|CAP_STICK|CAP_WINE_DEBUG)
        self.assertEqual(r['bytes'],sum(len(v[0]) for v in files.values()))
        ntdll=d/'win/wine/lib/wine/x86_64-unix/ntdll.prx';data=bytearray(ntdll.read_bytes());data[100]^=1;ntdll.write_bytes(data)
        self.assertEqual(self.h('check',d,0)['status'],0)
        r=self.h('check',d,1);self.assertEqual((r['status'],r['bad']),(5,1))
        ntdll.write_bytes(data[:-1]);self.assertEqual(self.h('check',d,0)['status'],4)
        ntdll.unlink();os.symlink('/etc/hosts',ntdll);self.assertEqual(self.h('check',d,0)['status'],3)
        ntdll.unlink();ntdll.write_bytes(files['win/wine/lib/wine/x86_64-unix/ntdll.prx'][0])
        ntdll.chmod(0o644);self.assertEqual(self.h('check',d,0)['status'],6)
        r=self.h('check',d,2);self.assertEqual((r['status'],r['exec_fixed']),(0,1))
        self.assertTrue(ntdll.stat().st_mode&0o100)
        (d/'eboot.bin').unlink();r=self.h('check',d,1);self.assertEqual((r['status'],r['bad']),(3,1))
        self.assertEqual(self.h('check',self.work/'none',0)['status'],1)
        self.assertEqual(self.h('check','relative',0)['rc'],-1)
    def test_runtime_manifest_validation(self):
        d,files=self.runtime_dir()
        good=json.loads((d/'ps5steam-runtime.json').read_text())
        bad=[b'{',b'[]',b'{"version":"1","files":{}}',b'{"version":"","files":[]}',b'{"version":"1 0","files":[]}',
             b'{"files":[]}',b'{"version":"1","files":[],"capabilities":"return"}',b'{"version":"1","files":[],"capabilities":[1]}']
        for path in ['../x','/abs','a//b','a/./b','a/','a\\b','sp ace/ ','a/../b','dosdevices/c:','a*b','a?b','a<b','a|b','a"b','tab\tx','\u00e9t\u00e9']:
            bad.append(json.dumps({'version':'1','files':[{'path':path,'sha256':'0'*64}]}).encode())
        for sha in ['0'*63,'G'*64,'A'*64]:
            bad.append(json.dumps({'version':'1','files':[{'path':'a','sha256':sha}]}).encode())
        bad.append(json.dumps({'version':'1','files':[{'path':'a','sha256':'0'*64,'exec':1}]}).encode())
        bad.append(json.dumps({'version':'1','files':[{'path':'a','sha256':'0'*64,'size':-1}]}).encode())
        bad.append(json.dumps({'version':'1','files':[{'path':'a','sha256':'0'*64,'size':1.5}]}).encode())
        for doc in bad:
            with self.subTest(doc=doc):
                (d/'ps5steam-runtime.json').write_bytes(doc)
                self.assertEqual(self.h('check',d,0)['status'],2)
        # gbe_fork tag of the shared bundle (/data/ps5steam-runtime/runtime/gbe/<tag>): optional, validated
        m=d/'gbe-manifest.json'
        m.write_text(json.dumps({'version':'1','gbe':'release-2026_09_27','files':[]}));self.assertEqual(self.h('manifest',m)['gbe'],'release-2026_09_27')
        m.write_text(json.dumps({'version':'1','files':[]}));self.assertEqual(self.h('manifest',m)['gbe'],'')
        for tag in ['','../x','a/b','x'*40,1]:
            m.write_text(json.dumps({'version':'1','gbe':tag,'files':[]}));self.assertEqual(self.h('manifest',m)['rc'],-1)
        good['extra']={'ignored':[1,2,{'x':None}]};good['files'][0]['note']='forward compatible'
        (d/'ps5steam-runtime.json').write_text(json.dumps(good))
        self.assertEqual(self.h('check',d,1)['status'],0)

    # ---- prefix ------------------------------------------------------------------------------
    def template(self,version,files):
        t=self.work/f'template-{version}';t.mkdir()
        for p,data in files.items():
            (t/p).parent.mkdir(parents=True,exist_ok=True);(t/p).write_bytes(data)
        (t/'template.json').write_text(manifest({p:(d,False) for p,d in files.items()},version))
        return t
    TEMPLATE={'drive_c/windows/system32/kernel32.dll':os.urandom(90000),'drive_c/windows/syswow64/d3d9.dll':os.urandom(5000),
              'drive_c/users/prospero/Documents/readme.txt':b'hi','system.reg':b'REGEDIT4\n','user.reg':b'user\n','userdef.reg':b'def\n',
              'dosdevices/.pw-symlinks':b'c: ../drive_c\nz: /\n','drive_c/empty.bin':b'',
              # Real Wine prefix names (verifier fix: parentheses used to make the whole template.json invalid).
              'drive_c/Program Files (x86)/Internet Explorer/iexplore.exe':b'MZ ie','drive_c/windows/Installer/{a@b,c}~1.txt':b'x'}
    def assert_prefix(self,prefix,files,version):
        for p,data in files.items():
            self.assertEqual((prefix/p).read_bytes(),data,p)
            self.assertEqual(stat.S_IMODE((prefix/p).stat().st_mode),0o666,p)
        self.assertEqual((prefix/'drive_c/.ps5steam-template').read_text(),version+'\n')
        self.assertFalse(any(p.name.endswith('.ps5steam-part') for p in prefix.rglob('*')))
    def test_prefix_copy_stamp_and_refresh_keep_user_data(self):
        t=self.template('0.2.0',self.TEMPLATE);prefix=self.work/'prefixes/steam-220'
        r=self.h('prefix',t,prefix,'0.2.0')
        self.assertEqual((r['rc'],r['total'],r['done'],r['refreshed'],r['already'],r['managed_end']),(0,10,10,0,0,0))
        self.assertEqual(r['bytes_total'],sum(map(len,self.TEMPLATE.values())))
        self.assert_prefix(prefix,self.TEMPLATE,'0.2.0');self.assertFalse((self.work/'prefixes/steam-220.staging').exists())
        self.assertEqual(self.h('stamp',prefix),{'rc':0,'version':'0.2.0'})
        r=self.h('prefix',t,prefix,'0.2.0');self.assertEqual((r['rc'],r['already'],r['done']),(0,1,0))
        (prefix/'user.reg').write_bytes(b'user changed by game\n');(prefix/'drive_c/users/prospero/save.dat').write_bytes(b'save')
        newer=dict(self.TEMPLATE);newer['drive_c/windows/system32/kernel32.dll']=os.urandom(91000);newer['user.reg']=b'new template user\n'
        newer['drive_c/windows/system32/new.dll']=b'new';newer['drive_c/users/prospero/new-default.ini']=b'ini'
        t2=self.template('0.3.0',newer)
        r=self.h('prefix',t2,prefix,'0.3.0')
        self.assertEqual((r['rc'],r['refreshed']),(0,1))
        self.assertEqual(r['done'],6)  # system32 x2 + syswow64 + Installer + dosdevices + the one missing user default
        self.assertEqual((prefix/'drive_c/windows/system32/kernel32.dll').read_bytes(),newer['drive_c/windows/system32/kernel32.dll'])
        self.assertEqual((prefix/'user.reg').read_bytes(),b'user changed by game\n')
        self.assertEqual((prefix/'drive_c/users/prospero/save.dat').read_bytes(),b'save')
        self.assertEqual((prefix/'drive_c/users/prospero/new-default.ini').read_bytes(),b'ini')
        self.assertEqual(self.h('stamp',prefix)['version'],'0.3.0')
    def test_stamp_with_embedded_nul_is_rejected_without_overflow(self):
        # Wave 4: the game-writable C:\\.ps5steam-template used to pass version_ok up to the NUL
        # while memcpy copied all 64 bytes into a 32-byte stamp (ASan stack-buffer-overflow).
        prefix=self.work/'nul';(prefix/'drive_c').mkdir(parents=True)
        (prefix/'drive_c/.ps5steam-template').write_bytes(b'1.0\0'+b'A'*60)
        self.assertEqual(self.h('stamp',prefix),{'rc':1,'version':''})
        (prefix/'drive_c/.ps5steam-template').write_bytes(b'1.0\0\n')
        self.assertEqual(self.h('stamp',prefix)['rc'],1)
        (prefix/'drive_c/.ps5steam-template').write_bytes(b'A'*31+b'\n')
        self.assertEqual(self.h('stamp',prefix),{'rc':0,'version':'A'*31})
    def test_prefix_copy_survives_every_interruption(self):
        t=self.template('0.2.0',self.TEMPLATE);k=1;reused=False
        while True:
            prefix=self.work/f'p{k}/steam-1'
            r=self.h('prefix',t,prefix,'0.2.0',k,errno.EIO)
            if r['rc']==0:break
            self.assertEqual((r['errno'],r['managed_end']),(errno.EIO,0))
            self.assertFalse(prefix.exists(),k)
            done=self.h('prefix',t,prefix,'0.2.0')
            self.assertEqual(done['rc'],0,k);reused|=done['reused']>0
            self.assert_prefix(prefix,self.TEMPLATE,'0.2.0')
            k+=1;self.assertLess(k,100)
        self.assertGreater(k,8);self.assertTrue(reused)
    def test_prefix_refusals(self):
        t=self.template('0.2.0',self.TEMPLATE)
        r=self.h('prefix',t,self.work/'a/steam-1','0.2.0',0,0,1000)
        self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOSPC))
        r=self.h('prefix',t,self.work/'b/steam-1','0.2.0',0,0,'-',3)
        self.assertEqual((r['rc'],r['errno'],r['calls']),(-1,errno.ECANCELED,3))
        r=self.h('prefix',t,self.work/'c/steam-1','0.9.9');self.assertEqual((r['rc'],r['errno']),(-1,errno.EPROTO))
        r=self.h('prefix',t,self.work/'d/steam-1','bad version');self.assertEqual((r['rc'],r['errno']),(-1,errno.EINVAL))
        (self.work/'file').write_bytes(b'x')
        r=self.h('prefix',t,self.work/'file','0.2.0');self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOTDIR))
        (t/'system.reg').write_bytes(b'REGEDIT5\n')
        r=self.h('prefix',t,self.work/'e/steam-1','0.2.0');self.assertEqual((r['rc'],r['errno']),(-1,errno.EIO))
        self.assertFalse((self.work/'e/steam-1').exists())
        (t/'template.json').write_text('{"version":"0.2.0","files":[{"path":"../escape","sha256":"'+'0'*64+'"}]}')
        r=self.h('prefix',t,self.work/'f/steam-1','0.2.0');self.assertEqual((r['rc'],r['errno']),(-1,errno.EPROTO))
        (t/'template.json').unlink()
        r=self.h('prefix',t,self.work/'g/steam-1','0.2.0');self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOENT))

    # ---- helpers -------------------------------------------------------------------------------
    def test_sha256_matches_hashlib(self):
        for n in [0,1,55,56,63,64,65,119,1000,1_000_003]:
            p=self.work/f'd{n}';data=os.urandom(n);p.write_bytes(data)
            r=self.h('sha256',p);self.assertEqual(r['stream'],hashlib.sha256(data).hexdigest(),n);self.assertEqual(r['oneshot'],r['stream'])
    def test_json_reader(self):
        def q(doc,*path):
            p=self.work/f'j{random.random()}.json';p.write_bytes(doc);return self.h('json',p,*path)
        for doc in [b'{}',b'[]',b'0',b'-0.5e+3',b'"x"',b' {"a":[1,{"b":null}],"c":true} ',b'"\\u00e9\\ud83d\\ude00"']:
            self.assertEqual(q(doc)['valid'],1,doc)
        for doc in [b'',b'{',b'{"a":1,}',b'[1,]',b'01',b'1.',b'.5',b'"\x01"',b'"\\x"',b'"\\u12"',b'{"a" 1}',b'{} {}',b'tru',b'nul',
                    b'['*33+b']'*33,b'{"a":1}x',b'"unterminated']:
            self.assertEqual(q(doc)['valid'],0,doc)
        self.assertEqual(q(b'['*32+b']'*32)['valid'],1)
        r=q(b'{"a":{"b":[10,"x",true]}}','a','b','#0');self.assertEqual((r['found'],r['u64'],r['value']),(1,1,10))
        r=q(b'{"a":{"b":[10,"x",true]}}','a','b','#2');self.assertEqual((r['bool'],r['flag']),(1,1))
        r=q(b'{"a":{"b":[10,"x",true]}}','a','b','#3');self.assertEqual(r['found'],0)
        r=q(b'{"s":"\\u00e9\\ud83d\\ude00\\n\\/"}','s');self.assertEqual(bytes.fromhex(r['text_hex']).decode(),'é😀\n/')
        for s in [b'"\\ud83d"',b'"\\ude00"',b'"\\u0000"',b'"\\ud83d\\u0041"']:
            r=q(b'{"s":'+s+b'}','s');self.assertEqual((r['valid'],r['string']),(1,0),s)
        self.assertEqual(q(b'{"n":18446744073709551615}','n')['value'],18446744073709551615)
        for n in [b'18446744073709551616',b'-1',b'1.0',b'1e3',b'00']:
            r=q(b'{"n":'+n+b'}','n');self.assertEqual(r['u64'],0,n)
        r=q(b'{"a":1,"a":2}','a');self.assertEqual(r['value'],1)
        for text in ['plain','quote " back \\ slash','tab\\x09nl\\x0a\\x01\\x7f','zażółć']:
            out=subprocess.run([str(self.bin),'json-put',text],capture_output=True,env=ENV).stdout.strip()
            expected=text.encode().decode('unicode_escape').encode('latin-1').decode('utf-8') if '\\x' in text else text
            self.assertEqual(json.loads(out),expected)
    def test_atomic_write_and_bounded_read(self):
        p=self.work/'f.txt'
        self.assertEqual(self.h('atomic',p,'one','644')['rc'],0);self.assertEqual(p.read_text(),'one')
        self.assertEqual(self.h('atomic',p,'one','600')['rc'],1);self.assertEqual(stat.S_IMODE(p.stat().st_mode),0o600)
        for k in range(1,6):
            r=self.h('atomic',p,'two','644',k,errno.EIO)
            if r['rc']==0:break
            self.assertEqual((r['rc'],r['errno']),(-1,errno.EIO));self.assertEqual(p.read_text(),'one')
            self.assertEqual(sorted(x.name for x in self.work.iterdir()),['f.txt'])
        link=self.work/'link';link.symlink_to(p)
        self.assertEqual(self.h('atomic',link,'x','644')['errno'],errno.ELOOP)
        self.assertEqual(self.h('read',p,10)['rc'],0)
        r=self.h('read',p,1);self.assertEqual((r['rc'],r['errno'],r['managed_end']),(-1,errno.EFBIG,0))
        self.assertEqual(self.h('read',self.work/'none',10)['rc'],1)
        self.assertEqual(self.h('read',link,10)['rc'],-1)
    def test_windows_paths(self):
        cases=[('/data/ps5steam/games/steam-1','bin/x.exe','Z:\\data\\ps5steam\\games\\steam-1\\bin\\x.exe'),
               ('/mnt/usb0/ps5steam/games/steam-1','a\\b\\.\\c.exe','Z:\\mnt\\usb0\\ps5steam\\games\\steam-1\\a\\b\\c.exe'),
               ('/','-','Z:\\'),('//data//x/','-','Z:\\data\\x'),
               # Extended storage (docs/EXTENDED_STORAGE.md): M.2 /mnt/ext1 and USB extended storage /mnt/ext0 map through Z: too.
               ('/mnt/ext1/ps5pcgamelauncher/games/epic-3','Bin/Game.exe','Z:\\mnt\\ext1\\ps5pcgamelauncher\\games\\epic-3\\Bin\\Game.exe'),
               ('/mnt/ext0/Games/Moon Lander','-','Z:\\mnt\\ext0\\Games\\Moon Lander')]
        for posix,rel,expected in cases:
            self.assertEqual(self.h('winpath',posix,rel),{'rc':0,'path':expected})
        # A whole profile for a game on the M.2: executable and working folder on Z:\mnt\ext1.
        rc,text,_=self.render(install_dir='/mnt/ext1/ps5pcgamelauncher/games/steam-220')
        self.assertEqual(rc,0)
        self.assertIn(b'Z:\\mnt\\ext1\\ps5pcgamelauncher\\games\\steam-220\\hl2.exe',text)
        for posix,rel in [('/data/a:b','-'),('/data/a\\b','-'),('/data/..','-'),('/data','a/../b'),('/data','a"b'),('/data','a. /b')]:
            self.assertNotEqual(self.h('winpath',posix,rel)['rc'],0,(posix,rel))

if __name__=='__main__':
    unittest.main()
