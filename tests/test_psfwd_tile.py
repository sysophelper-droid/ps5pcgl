"""Per-game Home tiles in PS5 Forwarder Format v1 and the launcher payload client
(src/psfwd_tile.c). Tiles are read back with the upstream psfwd reference library."""
import errno
import json
import os
from pathlib import Path
import shutil
import socket
import stat
import struct
import subprocess
import tempfile
import threading
import unittest
import zlib

ROOT=Path(__file__).resolve().parent.parent
FWD=ROOT/'third_party/ps5-forwarder-format'
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
SAN=['-fsanitize=address,undefined','-fno-sanitize-recover=undefined']
QUEUED=0x80940010
SOURCES=['lapy_client.c','smp_client.c','psfwd_tile.c','runtime_prospero.c','app_paths.c','memory_budget.c','net_platform.c']

def build_services(out):
    subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror',*SAN,'-DAPP_PATHS_TEST','-I',str(ROOT/'src'),
                    str(ROOT/'tests/local_services_harness.c'),*[str(ROOT/'src'/s) for s in SOURCES],'-o',str(out)],check=True)

def png_pixels(data):
    assert data[:8]==b'\x89PNG\r\n\x1a\n'
    at=8;chunks=[]
    while at<len(data):
        n,=struct.unpack('>I',data[at:at+4]);kind=data[at+4:at+8];body=data[at+8:at+8+n];crc,=struct.unpack('>I',data[at+8+n:at+12+n])
        assert zlib.crc32(kind+body)&0xffffffff==crc,kind
        chunks.append((kind,body));at+=12+n
    assert [k for k,_ in chunks]==[b'IHDR',b'IDAT',b'IEND']
    w,h,depth,color,comp,filt,inter=struct.unpack('>IIBBBBB',chunks[0][1])
    raw=zlib.decompress(chunks[1][1]);row=1+3*w
    assert len(raw)==row*h and all(raw[y*row]==0 for y in range(h))
    return w,h,depth,color,lambda x,y:tuple(raw[y*row+1+3*x:y*row+4+3*x])

class Server:
    """One-shot TCP server on 127.0.0.1 running handler(conn) in a thread."""
    def __init__(self,handler,count=1):
        self.sock=socket.socket();self.sock.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
        self.sock.bind(('127.0.0.1',0));self.sock.listen(8);self.port=self.sock.getsockname()[1];self.errors=[]
        def run():
            for _ in range(count):
                try:
                    self.sock.settimeout(10);conn,_=self.sock.accept()
                except OSError:return
                with conn:
                    try:handler(conn)
                    except Exception as e:self.errors.append(e)
        self.thread=threading.Thread(target=run,daemon=True);self.thread.start()
    def close(self):
        self.thread.join(15);self.sock.close()

def recv_exact(conn,n):
    data=b''
    while len(data)<n:
        part=conn.recv(n-len(data))
        if not part:raise EOFError
        data+=part
    return data

class PsfwdTileTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();t=Path(cls.tmp.name)
        cls.bin=t/'services';cls.reference=t/'reference';build_services(cls.bin)
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g',*SAN,'-I',str(FWD/'include'),str(ROOT/'tests/psfwd_reference.c'),
                        str(FWD/'src/psfwd.c'),'-o',str(cls.reference)],check=True)
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def setUp(self):
        self.work=Path(tempfile.mkdtemp(dir=self.tmp.name));self.homebrew=self.work/'homebrew'
    def tearDown(self):shutil.rmtree(self.work,ignore_errors=True)
    def run_bin(self,*args,ports=None,check_json=True):
        env=dict(ENV)
        for k,v in (ports or {}).items():env[f'WPF_PORT_{k}']=str(v)
        out=subprocess.run([str(self.bin),*map(str,args)],capture_output=True,env=env,timeout=60)
        self.assertIn(out.returncode,(0,1),out.stderr.decode(errors='replace'))
        return json.loads(out.stdout) if check_json else out
    def ref(self,*args):
        out=subprocess.run([str(self.reference),*map(str,args)],capture_output=True,env=ENV,timeout=60)
        return out.stdout
    def tile(self,action,appid,template=None,name='Half-Life 2',cover='180x270',ports=None):
        r=self.run_bin('tile',action,appid,template or FWD/'template',name,cover,f'--homebrew={self.homebrew}',ports=ports)
        self.assertEqual(r['managed_end'],0);return r

    def test_file_bodies_match_the_reference_library(self):
        ours=self.run_bin('forwarder',220,check_json=False).stdout
        self.assertEqual(ours,self.ref('forwarder','PPSA99587','PS5 PC Game Launcher','--launch','steam:220','--exit-after-game'))
        doc=json.loads(ours);self.assertEqual(doc,{'format':'ps5-forwarder/1','target':'PPSA99587','args':['--launch','steam:220','--exit-after-game'],'creator':'PS5 PC Game Launcher'})
        for name in ['Half-Life 2','Quote " and \\ back','Zażółć gęślą jaźń','']:
            with self.subTest(name=name):
                ours=self.run_bin('param','PPSA99231',name,check_json=False).stdout
                self.assertEqual(ours,self.ref('param','PPSA99231',name))
                p=json.loads(ours);self.assertEqual(p['contentId'],'UP9000-PPSA99231_00-PS5FORWARDER0000');self.assertEqual(p['conceptId'],'99231')
        self.assertEqual(self.run_bin('param','XX',"n",check_json=False).returncode,1)
        out=subprocess.run([str(self.bin),'titles','PPSA99200','PPSA99203','PPSA99995','PPSA99587','CUSA00001','LAPY12345','PPSA9920','ABCD99200','PPSA99899','PPSA99900'],
                           capture_output=True,text=True,env=ENV).stdout.split()
        self.assertEqual(out,['101','111','111','110','100','100','000','000','101','100'])

    def test_icon_is_a_valid_512_png_with_letterboxed_cover(self):
        for w,h in [(180,270),(300,100),(1,1),(0,0)]:
            with self.subTest(cover=(w,h)):
                p=self.work/f'icon{w}x{h}.png';r=self.run_bin('icon',w,h,p)
                self.assertEqual((r['rc'],r['managed_end']),(0,0))
                W,H,depth,color,px=png_pixels(p.read_bytes())
                self.assertEqual((W,H,depth,color),(512,512,8,2))
                if w==180:
                    self.assertEqual(px(0,0),(0x17,0x26,0x38));self.assertEqual(px(511,256),(0x17,0x26,0x38))
                    r_,g,b=px(256,256);self.assertLess(abs(r_-127),4);self.assertLess(abs(g-127),4);self.assertEqual(b,0x40)
                    self.assertLess(px(86,0)[0],6);self.assertGreater(px(424,511)[1],249)
                if w==300:
                    self.assertEqual(px(256,0),(0x17,0x26,0x38));self.assertEqual(px(256,256)[2],0x40)
                if w==0:
                    self.assertEqual(px(256,256),(0x23,0x37,0x4c))
        self.assertEqual(self.run_bin('icon',5000,1,self.work/'x.png')['rc'],-1)

    def test_template_verification(self):
        self.assertEqual(self.run_bin('template',FWD/'template')['rc'],0)
        t=self.work/'tpl';shutil.copytree(FWD/'template',t)
        with open(t/'eboot.bin','r+b') as f:f.seek(100);f.write(b'X')
        self.assertEqual(self.run_bin('template',t),{'rc':-1,'errno':errno.EBADMSG})
        self.assertEqual(self.run_bin('template',self.work/'none'),{'rc':-1,'errno':errno.ENOENT})

    def test_create_find_replace_and_remove_tiles(self):
        r=self.tile('create',220)
        self.assertEqual((r['rc'],r['title'],r['replaced']),(0,'PPSA99200',0))
        d=self.homebrew/'PPSA99200'
        self.assertEqual((d/'eboot.bin').read_bytes(),(FWD/'template/eboot.bin').read_bytes())
        self.assertEqual((d/'sce_module/libc.prx').read_bytes(),(FWD/'template/sce_module/libc.prx').read_bytes())
        self.assertEqual(stat.S_IMODE((d/'eboot.bin').stat().st_mode),0o777)
        self.assertEqual(stat.S_IMODE((d/'sce_sys/param.json').stat().st_mode),0o666)
        self.assertEqual(sorted(str(p.relative_to(d)) for p in d.rglob('*') if p.is_file()),
                         ['eboot.bin','forwarder.json','ps5steam-tile.json','sce_module/libc.prx','sce_sys/icon0.png','sce_sys/param.json'])
        self.assertEqual(sorted(p.name for p in self.homebrew.iterdir()),['PPSA99200'])
        info=json.loads(self.ref('read',d))
        self.assertEqual((info['ok'],info['is_forwarder'],info['title_id'],info['name'],info['target'],info['creator'],info['format'],info['has_icon']),
                         (1,1,'PPSA99200','Half-Life 2','PPSA99587','PS5 PC Game Launcher',1,1))
        self.assertEqual(info['argv'],['--launch','steam:220','--exit-after-game'])
        tag=json.loads((d/'ps5steam-tile.json').read_text());self.assertEqual((tag['appid'],tag['title_id']),(220,'PPSA99200'))
        icon=(d/'sce_sys/icon0.png').read_bytes()
        r=self.tile('create',220,name='Half-Life 2: Episode',cover='-')
        self.assertEqual((r['rc'],r['title'],r['replaced']),(0,'PPSA99200',1))
        self.assertEqual((d/'sce_sys/icon0.png').read_bytes(),icon)
        self.assertEqual(json.loads(self.ref('read',d))['name'],'Half-Life 2: Episode')
        self.assertEqual(sorted(p.name for p in self.homebrew.iterdir()),['PPSA99200'])
        self.assertEqual(self.tile('create',221)['title'],'PPSA99201')
        self.assertEqual(self.tile('create',222)['title'],'PPSA99202')
        (self.homebrew/'PPSA99204').mkdir()
        self.assertEqual(self.tile('create',223)['title'],'PPSA99205')  # 99203 reserved, 99204 foreign
        self.assertEqual(self.tile('find',221)['title'],'PPSA99201')
        self.assertEqual(self.tile('find',999)['rc'],1)
        r=self.tile('create',224,name=b'Evil\x01\x7fName  '.decode('latin-1'))
        self.assertEqual(json.loads(self.ref('read',self.homebrew/r['title']))['name'],'EvilName')
        self.assertEqual(json.loads(self.ref('upgrade',self.homebrew,FWD/'template'))['upgraded'],0)
        r=self.tile('remove-offline',221);self.assertEqual((r['rc'],r['title']),(0,'PPSA99201'))
        self.assertFalse((self.homebrew/'PPSA99201').exists());self.assertTrue((self.homebrew/'PPSA99204').exists())
        self.assertEqual(self.tile('remove-offline',221)['rc'],1)
        self.assertEqual(self.tile('create',225)['title'],'PPSA99201')
        self.assertFalse(any(p.name.startswith('.') for p in self.homebrew.iterdir()))

    def test_refresh_gives_our_tiles_the_current_program_only(self):
        # 2026-12-13: tiles made earlier get the current forwarder program (it asks for SkipLaunchCheck); a folder without
        # our tag stays untouched and a second pass changes nothing.
        self.assertEqual(self.tile('create',220)['rc'],0)
        d=self.homebrew/'PPSA99200';(d/'eboot.bin').write_bytes(b'old forwarder program')
        other=self.homebrew/'PPSA99300';(other/'sce_module').mkdir(parents=True);(other/'eboot.bin').write_bytes(b'not ours')
        r=self.tile('refresh',220);self.assertEqual((r['rc'],r['replaced']),(0,1))
        self.assertEqual((d/'eboot.bin').read_bytes(),(FWD/'template/eboot.bin').read_bytes())
        self.assertEqual(stat.S_IMODE((d/'eboot.bin').stat().st_mode),0o777)
        self.assertFalse((d/'eboot.bin.new').exists())
        self.assertEqual((other/'eboot.bin').read_bytes(),b'not ours')
        r=self.tile('refresh',220);self.assertEqual((r['rc'],r['replaced']),(0,0))

    def test_tile_refusals(self):
        r=self.tile('create',0);self.assertEqual((r['rc'],r['errno']),(-1,errno.EINVAL))
        r=self.tile('create',220,template=self.work/'none');self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOENT))
        self.assertFalse(self.homebrew.exists() and any(self.homebrew.iterdir()))
        self.homebrew.mkdir()
        for v in range(99200,99900):(self.homebrew/f'PPSA{v}').mkdir()
        r=self.tile('create',220);self.assertEqual((r['rc'],r['errno']),(-1,errno.ENOSPC))
        # A folder that is not ours (no tag) is never treated as our tile.
        shutil.rmtree(self.homebrew);d=self.homebrew/'PPSA99300';(d/'sce_sys').mkdir(parents=True)
        (d/'forwarder.json').write_text('{"target":"PPSA99587","args":["--launch","steam:220"]}')
        self.assertEqual(self.tile('find',220)['rc'],1)
        self.assertEqual(self.tile('remove-offline',220)['rc'],1);self.assertTrue(d.exists())
        (d/'ps5steam-tile.json').write_text('{"appid":220,"title_id":"PPSA99301"}')
        self.assertEqual(self.tile('find',220)['rc'],1)

    def smp_server(self,games,count,log,add_status=0,scan_status=0,uninstall_status=0):
        def handler(conn):
            data=b''
            while b'\r\n\r\n' not in data:data+=conn.recv(4096)
            head,_,body=data.partition(b'\r\n\r\n')
            length=int(re_header(head,b'content-length'))
            while len(body)<length:body+=conn.recv(4096)
            path=head.split(b' ')[1].decode();log.append((path,json.loads(body)))
            reply={'status':0}
            if path=='/api/v1/games':reply={'status':0,'games':games}
            elif path=='/api/v1/manual/add':reply={'status':add_status}
            elif path=='/api/v1/scan':reply={'status':scan_status}
            elif path=='/api/v1/games/uninstall':reply={'status':uninstall_status}
            payload=json.dumps(reply).encode()
            conn.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n'%len(payload)+payload)
        return Server(handler,count)
    def test_install_registers_with_shadowmount_and_avoids_taken_ids(self):
        taken=[{'title_id':'PPSA99200','path':'/user/app/PPSA99200','managed':False,'installed':True,'source_available':True,'source_type':'pkg'}]
        log=[];srv=self.smp_server(taken,5,log)
        r=self.tile('install',220,ports={10101:srv.port});srv.close()
        self.assertEqual(srv.errors,[])
        self.assertEqual((r['rc'],r['title'],r['smp_state']),(0,'PPSA99201',0))
        self.assertEqual([p for p,_ in log],['/api/v1/games','/api/v1/games','/api/v1/games','/api/v1/manual/add','/api/v1/scan'])
        self.assertEqual(log[3][1],{'path':f'{self.homebrew}/PPSA99201'})
        self.assertTrue((self.homebrew/'PPSA99201/forwarder.json').exists());self.assertFalse((self.homebrew/'PPSA99200').exists())
        r=self.tile('install',230)   # SMP unreachable: the tile is still written, registration reported
        self.assertEqual((r['rc'],r['title'],r['smp_state']),(0,'PPSA99200',5))
        log=[];srv=self.smp_server([],2,log)
        r=self.tile('remove',220,ports={10101:srv.port});srv.close()
        self.assertEqual((r['rc'],r['title'],r['smp_state']),(0,'PPSA99201',8))
        self.assertEqual(log,[('/api/v1/manual/remove',{'path':f'{self.homebrew}/PPSA99201'}),('/api/v1/games/uninstall',{'title_id':'PPSA99201'})])
        self.assertFalse((self.homebrew/'PPSA99201').exists())

    def test_interrupted_replace_is_recovered(self):
        # Verifier fix: a crash between rename(final,.old-ID) and rename(.staging-ID,final) used to orphan the tile.
        self.assertEqual(self.tile('create',220)['title'],'PPSA99200')
        d=self.homebrew/'PPSA99200';d.rename(self.homebrew/'.old-PPSA99200')
        (self.homebrew/'.staging-PPSA99200').mkdir()
        self.assertEqual(self.tile('find',220)['title'],'PPSA99200')
        self.assertTrue((d/'forwarder.json').is_file())
        r=self.tile('create',220,name='Renamed')
        self.assertEqual((r['rc'],r['title'],r['replaced']),(0,'PPSA99200',1))
        self.assertEqual(sorted(p.name for p in self.homebrew.iterdir()),['PPSA99200'])
        # Another app's .old- folder, or one whose final folder exists, is never touched.
        self.assertEqual(self.tile('create',221)['title'],'PPSA99201')
        (self.homebrew/'PPSA99201').rename(self.homebrew/'.old-PPSA99201')
        self.assertEqual(self.tile('find',220)['title'],'PPSA99200')
        self.assertTrue((self.homebrew/'.old-PPSA99201').exists())

    def test_remover_ids_and_refused_uninstall(self):
        # SMP refuses games/uninstall while a title runs (2026-12-13): the app falls back to the remover payload, which
        # only the native app embeds. Its ID check matches the allocator exactly; without the payload the state stays 7.
        r=self.run_bin('remover-titles')
        self.assertEqual((r['mismatch'],r['allowed'],r['rc'],r['errno'],r['stage']),(0,697,-1,errno.ENOSYS,5))
        self.assertEqual(self.tile('create',220)['title'],'PPSA99200')
        log=[];srv=self.smp_server([],2,log,uninstall_status=1)
        r=self.tile('remove',220,ports={10101:srv.port});srv.close()
        self.assertEqual((r['rc'],r['title'],r['smp_state']),(0,'PPSA99200',7))
        self.assertEqual([p for p,_ in log],['/api/v1/manual/remove','/api/v1/games/uninstall'])
        self.assertFalse((self.homebrew/'PPSA99200').exists())

    def test_remove_deregisters_even_when_the_folder_cannot_be_deleted(self):
        # Verifier fix: a failed delete after the rename used to skip SMP, leaving a registration
        # nobody could clean up (the tile is no longer found by psfwd_tile_find).
        self.assertEqual(self.tile('create',220)['title'],'PPSA99200')
        locked=self.homebrew/'PPSA99200/sce_sys';locked.chmod(0o555)
        try:
            log=[];srv=self.smp_server([],2,log)
            r=self.tile('remove',220,ports={10101:srv.port});srv.close()
            self.assertEqual((r['rc'],r['errno'],r['title'],r['smp_state']),(-1,errno.EACCES,'PPSA99200',8))
            self.assertEqual([p for p,_ in log],['/api/v1/manual/remove','/api/v1/games/uninstall'])
            self.assertFalse((self.homebrew/'PPSA99200').exists())
            self.assertEqual(self.tile('find',220)['rc'],1)
        finally:
            (self.homebrew/'.removing-PPSA99200/sce_sys').chmod(0o755)
        # The leftover is cleared by the next tile on that ID.
        r=self.tile('create',221);self.assertEqual(r['title'],'PPSA99200')
        self.assertEqual(sorted(p.name for p in self.homebrew.iterdir()),['PPSA99200'])

    # ---- launcher payload --------------------------------------------------------------------
    def test_request_encoding_and_reply_decoding(self):
        r=self.run_bin('encode','PPSA99587','--launch','steam:220','--exit-after-game')
        raw=bytes.fromhex(r['hex']);self.assertEqual(len(raw),0x1020)
        magic,version=struct.unpack('<II',raw[:8]);self.assertEqual((magic,version),(0x4C574650,1))
        self.assertEqual(raw[8:24],b'PPSA99587'+b'\0'*7)
        argc,used=struct.unpack('<II',raw[0x18:0x20]);self.assertEqual((argc,used),(3,len(b'--launch\0steam:220\0--exit-after-game\0')))
        self.assertEqual(raw[0x20:0x20+used],b'--launch\0steam:220\0--exit-after-game\0');self.assertEqual(raw[0x20+used:],b'\0'*(4096-used))
        self.assertEqual(self.run_bin('encode','PPSA99587')['rc'],0)
        self.assertEqual(self.run_bin('encode','PPSA99587','@many')['rc'],-1)
        self.assertEqual(self.run_bin('encode','PPSA99587','a'*4095)['rc'],0)
        self.assertEqual(self.run_bin('encode','PPSA99587','a'*4096)['rc'],-1)
        self.assertEqual(self.run_bin('encode','PPSA99587','a'*2000,'b'*2094)['rc'],0)
        self.assertEqual(self.run_bin('encode','PPSA99587','a'*2000,'b'*2095)['rc'],-1)
        self.assertEqual(self.run_bin('encode','bad')['rc'],-1)
        def reply(stage,a=0,b=0,user=5,magic=0x4C574650,version=1):return struct.pack('<IIIIIi',magic,version,stage,a,b,user).hex()
        cases=[(reply(0),0,0),(reply(3,QUEUED,QUEUED),0,1),(reply(3,QUEUED,0x80020001),0,5),(reply(1),0,3),(reply(2),0,4),(reply(9),0,5),
               (reply(0,magic=1),-1,6),(reply(0,version=2),-1,6)]
        for hexa,rc,status in cases:
            r=self.run_bin('decode',hexa);self.assertEqual((r['rc'],r['status']),(rc,status),hexa)
        r=self.run_bin('decode',reply(0,user=-1));self.assertEqual(r['user'],-1)

    def test_launch_through_running_or_started_launcher(self):
        got=[]
        def launcher(conn):
            got.append(recv_exact(conn,0x1020));conn.sendall(struct.pack('<IIIIIi',0x4C574650,1,3,QUEUED,QUEUED,1))
        srv=Server(launcher)
        r=self.run_bin('launch','PPSA99587','-','--launch','steam:220',ports={10199:srv.port});srv.close()
        self.assertEqual((r['rc'],r['status'],r['stage'],r['user'],r['managed_end']),(0,1,3,1,0))
        self.assertEqual(struct.unpack('<I',got[0][0x18:0x1c])[0],2)
        r=self.run_bin('launch','PPSA99587','-','x');self.assertEqual((r['rc'],r['errno'],r['status']),(-1,errno.ECONNREFUSED,2))
        # No launcher yet: it is sent to elfldr, which starts it.
        holder={}
        def launcher2(conn):
            recv_exact(conn,0x1020);conn.sendall(struct.pack('<IIIIIi',0x4C574650,1,0,0,0,1))
        # The launcher port is only known once elfldr "starts" it: reserve one in advance.
        pre=socket.socket();pre.bind(('127.0.0.1',0));port=pre.getsockname()[1];pre.close()
        def elfldr_fixed(conn):
            data=b''
            while True:
                part=conn.recv(65536)
                if not part:break
                data+=part
            holder['elf']=data
            s=socket.socket();s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1);s.bind(('127.0.0.1',port));s.listen(1)
            def serve():
                c,_=s.accept()
                with c:launcher2(c)
                s.close()
            threading.Thread(target=serve,daemon=True).start()
        loader=Server(elfldr_fixed)
        elf=self.work/'launcher.elf';elf.write_bytes((FWD/'template/launcher.elf').read_bytes())
        r=self.run_bin('launch','PPSA99587',elf,'x',ports={10199:port,9021:loader.port});loader.close()
        self.assertEqual(loader.errors,[])
        self.assertEqual((r['rc'],r['status']),(0,0));self.assertEqual(holder['elf'],elf.read_bytes())
        def garbage(conn):recv_exact(conn,0x1020);conn.sendall(b'\0'*24)
        srv=Server(garbage)
        r=self.run_bin('launch','PPSA99587','-',ports={10199:srv.port});srv.close()
        self.assertEqual((r['rc'],r['status']),(-1,6))
        def hangup(conn):recv_exact(conn,0x1020)
        srv=Server(hangup)
        r=self.run_bin('launch','PPSA99587','-',ports={10199:srv.port});srv.close()
        self.assertEqual((r['rc'],r['received']),(-1,0))

def re_header(head,name):
    for line in head.split(b'\r\n')[1:]:
        k,_,v=line.partition(b':')
        if k.strip().lower()==name:return v.strip()
    raise KeyError(name)

if __name__=='__main__':
    unittest.main()
