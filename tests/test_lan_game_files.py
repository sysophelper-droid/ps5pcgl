# SPDX-License-Identifier: GPL-3.0-or-later
"""Run HTTP and FTP file handlers with in-memory transports and real storage."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from scripts import lan_assets
from tests.test_lan_web import ROOT, SOURCES, ENV


class LocalGameFiles(unittest.TestCase):
    def test_import_and_direct_upload_use_real_publication_paths(self):
        src = r'''
#define np_send collect
#include "lan_web.c"
#include "diagnostics.h"
#include <assert.h>
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
void ftp_uploads(LanWeb *,atomic_int *);
static int status;
int collect(int fd,const unsigned char *buf,size_t n){
    (void)fd;
    if(n>=12&&!memcmp(buf,"HTTP/1.1 ",9))status=(buf[9]-48)*100+(buf[10]-48)*10+buf[11]-48;
    return (int)n;
}
static void request(LanWeb *l,int action,const char *query,int expected){
    status=0;
    Req r={.query=query,.query_len=strlen(query),.length=2,.extra=2};
    memcpy(l->head,"MZ",2);
    if(action==0)api_folder(l,-1,&r,1);
    else if(action==3)api_add(l,-1,&r,1);
    else api_file(l,-1,&r,1,action==2);
    if(status!=expected)fprintf(stderr,"action %d returned %d, expected %d\n",action,status,expected);
    assert(status==expected);
}
int main(int argc,char **argv){
    assert(argc==3);
    storage_targets_set_roots_for_test(argv[1],argv[2],0);
    static LanWeb l;
    for(unsigned i=0;i<STORAGE_TARGET_MAX;++i)l.mounts[i]=-1;
    assert(!pthread_mutex_init(&l.lock,NULL));
    l.entries_max=LAN_WEB_ENTRIES_MAX;l.read_ms=l.idle_ms=l.grace_ms=30000;
    l.buf=memory_alloc(LAN_WEB_BUFFER);assert(l.buf);
    request(&l,0,"d=16&f=Local&n=3",201);
    request(&l,1,"d=16&f=Local&p=title.exe",201);
    request(&l,1,"d=16&f=Local&p=steam_appid.txt",201);
    request(&l,1,"d=16&f=Local&p=steam_settings/config.ini",201);
    request(&l,3,"d=16&f=Local",200);
    request(&l,2,"d=16&p=Local/bin/steam_appid.txt",201);
    request(&l,2,"d=16&p=Local/bin/steam_settings/config.ini",201);
    request(&l,2,"d=16&p=Local/bin/online-session.txt",400);
    ftp_uploads(&l,&l.ftp_writers);
    request(&l,3,"d=16&f=Imported&n=3",200);
    close_mounts(&l);memory_free(l.buf);pthread_mutex_destroy(&l.lock);
    return 0;
}'''
        with tempfile.TemporaryDirectory() as work:
            root = Path(work).resolve()
            data, mnt = root / 'data', root / 'mnt'
            data.mkdir()
            (mnt / 'usb0').mkdir(parents=True)
            lan_assets.generate(root)
            ftp = root / 'transfer.c'
            ftp.write_text(r'''
#define np_accept_timeout fake_accept
#define np_send fake_send
#define np_recv fake_recv
#define np_close fake_close
#include "lan_ftp.c"
#include <assert.h>
static int code,remaining;
int fake_accept(int fd,unsigned ms,uint32_t *peer,atomic_int *cancel){
    (void)fd;(void)ms;(void)cancel;*peer=0;remaining=1;return 101;
}
int fake_send(int fd,const unsigned char *p,size_t n){
    (void)fd;assert(n>=3);code=100*(p[0]-48)+10*(p[1]-48)+p[2]-48;return (int)n;
}
int fake_recv(int fd,unsigned char *p,size_t n){
    if(fd!=101){errno=EAGAIN;return -1;}
    if(!remaining)return 0;
    remaining=0;assert(n>=2);memcpy(p,"MZ",2);return 2;
}
void fake_close(int fd){(void)fd;}
static void upload(FtpSession *s,const char *path,int expected){
    code=0;s->passive=100;s->pasv_until=np_milliseconds()+5000;
    transfer_file(s,path,1);assert(code==expected);
}
void ftp_uploads(LanWeb *web,atomic_int *writers){
    static LanFtp ftp;
    ftp.web=web;ftp.writers=writers;ftp.rate_ms=ftp.data_ms=5000;
    storage_targets_locations(&ftp.targets);
    static unsigned char buf[FTP_BUFFER];
    ftp.workers[0].buf=buf;
    FtpSession s={.ftp=&ftp,.worker=ftp.workers,.control=99,.data=-1,.passive=-1};
    mutate(&s,"/usb0/ps5pcgl-import/Imported",FTP_MKD,0);assert(code==257);
    mutate(&s,"/usb0/ps5pcgl-import/Imported/steam_settings",FTP_MKD,0);assert(code==257);
    upload(&s,"/usb0/ps5pcgl-import/Imported/main.exe",226);
    upload(&s,"/usb0/ps5pcgl-import/Imported/steam_appid.txt",226);
    upload(&s,"/usb0/ps5pcgl-import/Imported/steam_settings/config.ini",226);
    mutate(&s,"/usb0/Games/Local/extra",FTP_MKD,0);assert(code==257);
    mutate(&s,"/usb0/Games/Local/extra/steam_settings",FTP_MKD,0);assert(code==257);
    upload(&s,"/usb0/Games/Local/extra/steam_appid.txt",226);
    upload(&s,"/usb0/Games/Local/extra/steam_settings/config.ini",226);
    upload(&s,"/usb0/Games/Local/extra/online.account",550);
}
''')
            subprocess.run(['clang','-std=c11','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                            '-pthread','-DLAN_WEB_TEST=1','-I',root,'-I',ROOT/'src','-x','c','-',
                            ftp, *[ROOT / 'src' / f for f in SOURCES if f not in ('lan_web.c','lan_ftp.c')], '-o',root/'upload'],
                           input=src, text=True, check=True)
            subprocess.run([root/'upload',data,mnt],env=ENV,check=True)
            for path in ('steam_appid.txt','steam_settings/config.ini'):
                for base in ('Local','Local/bin','Local/extra','Imported'):
                    self.assertEqual((mnt/'usb0/Games'/base/path).read_bytes(), b'MZ')
