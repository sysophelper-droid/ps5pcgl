/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(payload): One-shot payload that unregisters a retired Home tile | Jednorazowy payload wyrejestrowujący usunięty kafelek Home */
/* ShadowMountPlus refuses games/uninstall while any title runs, and the app is a running title when it removes a tile.
 * The app sends this payload to elfldr (127.0.0.1:9021); it serves one request on 127.0.0.1:PSFWD_REMOVER_PORT and
 * exits. It only unregisters an ID of our tile range whose folder /data/homebrew/<ID> is already gone (the app
 * retires the folder first), so it never touches an app that holds the ID. Order as Playden's title remover
 * (tools/title-remover, GPL-3.0-or-later): initialize AppInstUtil, take the installer authid, then uninstall.
 * Wire format: psfwd_tile.h (PSFWD_REMOVER_*). The uninstall completes asynchronously. */
#include "psfwd_tile.h"
#include <ps5/kernel.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define AUTHID_INSTALLER 0x4800000000000006ull   /* ShadowMountPlus main.c */
int sceAppInstUtilInitialize(void);
int sceAppInstUtilAppUnInstall(const char *title_id);

/* Constant step lines and the tile ID only (no game names); appended, like forwarder-launcher.log. */
#define LOG_PATH "/data/ps5pcgamelauncher/tile-remover.log"
static void log_line(const char *format,...) __attribute__((format(printf,1,2)));
static void log_line(const char *format,...)
{
    char text[256];va_list args;va_start(args,format);int n=vsnprintf(text,sizeof(text)-1,format,args);va_end(args);
    if(n<0) return;
    if(n>(int)sizeof(text)-2) n=(int)sizeof(text)-2;
    text[n++]='\n';
    int fd=open(LOG_PATH,O_WRONLY|O_CREAT|O_APPEND,0644);if(fd<0) return;
    (void)write(fd,text,(size_t)n);close(fd);
}
static void le32(unsigned char *p,uint32_t v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);p[2]=(unsigned char)(v>>16);p[3]=(unsigned char)(v>>24);}
static uint32_t rd32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static void reply(int fd,uint32_t stage,uint32_t code)
{
    unsigned char out[PSFWD_REMOVER_REPLY_SIZE]={0};le32(out,PSFWD_REMOVER_MAGIC);le32(out+4,1);le32(out+8,stage);le32(out+12,code);
    (void)send(fd,out,sizeof(out),0);
    log_line("reply: stage=%u code=0x%08X",(unsigned)stage,(unsigned)code);
}
static int read_all(int fd,unsigned char *p,size_t n)
{
    size_t got=0;
    while(got<n){struct pollfd w={fd,POLLIN,0};if(poll(&w,1,5000)<=0) return -1;ssize_t r=recv(fd,p+got,n-got,0);if(r<=0) return -1;got+=(size_t)r;}
    return 0;
}
static void serve(int fd)
{
    unsigned char in[PSFWD_REMOVER_REQUEST_SIZE];char title[16],path[64];struct stat st;
    if(read_all(fd,in,sizeof(in))||rd32(in)!=PSFWD_REMOVER_MAGIC||rd32(in+4)!=1){reply(fd,PSFWD_REMOVER_BAD_REQUEST,0);return;}
    memcpy(title,in+8,9);title[9]=0;
    if(!psfwd_remover_title_ok(title)){reply(fd,PSFWD_REMOVER_BAD_REQUEST,0);return;}
    log_line("request: unregister %s",title);
    memcpy(path,"/data/homebrew/",15);memcpy(path+15,title,10);
    if(!lstat(path,&st)||errno!=ENOENT){reply(fd,PSFWD_REMOVER_FOLDER_PRESENT,0);return;}
    int code=sceAppInstUtilInitialize();
    log_line("sceAppInstUtilInitialize rc=0x%08X",(unsigned)code);
    if(code){reply(fd,PSFWD_REMOVER_INIT_FAILED,(uint32_t)code);return;}
    int authid=kernel_set_ucred_authid(-1,AUTHID_INSTALLER);
    code=sceAppInstUtilAppUnInstall(title);
    log_line("authid rc=%d; sceAppInstUtilAppUnInstall rc=0x%08X",authid,(unsigned)code);
    reply(fd,code?PSFWD_REMOVER_REFUSED:PSFWD_REMOVER_DONE,(uint32_t)code);
}
int main(void)
{
    log_line("tile remover starting (pid %d), port %u",(int)getpid(),PSFWD_REMOVER_PORT);
    int server=socket(AF_INET,SOCK_STREAM,0);if(server<0){log_line("socket failed errno=%d",errno);return 1;}
    int on=1;(void)setsockopt(server,SOL_SOCKET,SO_REUSEADDR,&on,sizeof(on));
    struct sockaddr_in a;memset(&a,0,sizeof(a));a.sin_family=AF_INET;a.sin_port=htons(PSFWD_REMOVER_PORT);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(bind(server,(struct sockaddr *)&a,sizeof(a))||listen(server,1)){log_line("bind/listen failed errno=%d",errno);close(server);return 2;}
    struct pollfd w={server,POLLIN,0};
    if(poll(&w,1,15000)>0) {int fd=accept(server,NULL,NULL);if(fd>=0){serve(fd);close(fd);}}
    else log_line("no request within 15 s");
    log_line("tile remover ends");
    close(server);return 0;
}
