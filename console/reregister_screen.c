/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(payload): Re-registration of the Home tile after the rebrand | Ponowna rejestracja kafelka Home po rebrandingu
 * Re-registration of the PPSA99587 Home tile after the rebrand (docs/REBRAND.md "Kafelek na Home").
 * ShadowMountPlus registers /data/homebrew/PPSA99587 once and afterwards only remounts it: the metadata it
 * copied at registration (/user/appmeta/<ID>, /user/app/<ID>/sce_sys, /system_data/priv/appmeta/<ID>) and the
 * title row in app.db keep the old name and icon. Modes (REREGISTER_MODE, chosen when the payload is built):
 *  1 META    replace the cached copies of param.json / icon0.png / pic0.dds / pic1.dds (Home background, since 1.0.0;
 *            docs/PACKAGING.md) with the installed package's (backup first,
 *            all-or-nothing, idempotent); no system API, no app.db write.
 *  2 FULL    back up the package, SMP /api/v1/games/uninstall + scan (the scanner registers the folder again,
 *            new app.db row), restore any package file the uninstall damaged, wait for the new registration,
 *            then META. Refused without /data/ps5pcgamelauncher (data must already live outside the title).
 *  3 RESTORE put the META backups back (rollback) and repair package files from the FULL backup.
 * Never opens /data/ps5pcgamelauncher (only checks that it exists), never deletes recursively, never follows
 * symlinks. Backups: /data/ps5pcgl-reregister (flat *.bak names: nothing there looks like a title to SMP).
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include "build_info.h"
#include "diagnostics.h"
#include "reregister_data.h"
#define CONSOLE_LANG_SYSTEM_ONLY 1   /* never opens the private root (see above): the console language only */
#include "console_lang.h"

#ifndef INSTALL_ROOT
#define INSTALL_ROOT "/data/homebrew"
#endif
#ifndef USER_ROOT
#define USER_ROOT "/user"
#endif
#ifndef SYSTEM_DATA_ROOT
#define SYSTEM_DATA_ROOT "/system_data"
#endif
#ifndef DATA_ROOT
#define DATA_ROOT "/data"
#endif
#ifndef REREG_SMP_PORT
#define REREG_SMP_PORT 10101
#endif
#ifndef REREG_POLL_MS
#define REREG_POLL_MS 2000
#endif
#ifndef REREG_WAIT_MS
#define REREG_WAIT_MS 120000
#endif
#ifndef REREGISTER_MODE
#error "REREGISTER_MODE (1 meta, 2 full, 3 restore) must be set by scripts/native_app.py"
#endif
#define TITLE "PPSA99587"
#define APP_PATH INSTALL_ROOT "/" TITLE
#define APP_DATA DATA_ROOT "/ps5pcgamelauncher"
#define STATE DATA_ROOT "/ps5pcgl-reregister"
#define LOCK STATE "/.lock"
#define META_LIMIT (16u*1024u*1024u)
#define PACKAGE_LIMIT (64u*1024u*1024u)
#define HTTP_LIMIT (1024u*1024u)
#define MAX_PACKAGE 12
enum {MODE_META=1,MODE_FULL=2,MODE_RESTORE=3};
/* install.stage codes (docs/REBRAND.md): 900-921 progress, 950-961 install.failed. */
enum {ST_START=900,ST_PACKAGE=901,ST_META_SKIPPED=903,ST_META_ABSENT=904,ST_META_READY=905,ST_SMP_BEFORE=910,ST_BACKUP=911,
      ST_UNINSTALLED=912,ST_UNINSTALL_UNCERTAIN=913,ST_PACKAGE_RESTORED=914,ST_MANUAL_ADD=915,ST_REGISTERED=916,
      ST_RESTORED_META=920,ST_RESTORED_PACKAGE=921,
      RF_LOCK=950,RF_PACKAGE=951,RF_TARGET=952,RF_BACKUP=953,RF_REPLACE=954,RF_SMP=955,RF_SMP_TITLE=956,RF_NO_DATA=957,
      RF_UNINSTALL=958,RF_TIMEOUT=959,RF_PACKAGE_RESTORE=960,RF_RESTORE=961};
enum {SMP_ABSENT,SMP_PENDING,SMP_READY,SMP_OTHER};
typedef struct { char reserved[45]; char message[3075]; } notification_request;
int sceKernelSendNotificationRequest(int,notification_request *,size_t,int);

/* Cached copies the system and SMP keep (sm_install.c mount_and_install/update_trophy_metadata; SMP copies every *.png,
 * *.dds and *.at9 of sce_sys to /user/appmeta/<ID>, but only at the first registration). */
enum {K_PARAM,K_ICON,K_PIC};
static const struct {const char *path;int kind;} targets[]={
    {USER_ROOT "/appmeta/" TITLE "/param.json",K_PARAM},{USER_ROOT "/appmeta/" TITLE "/icon0.png",K_ICON},
    {USER_ROOT "/app/" TITLE "/sce_sys/param.json",K_PARAM},{USER_ROOT "/app/" TITLE "/sce_sys/icon0.png",K_ICON},
    {USER_ROOT "/app/" TITLE "/icon0.png",K_ICON},{SYSTEM_DATA_ROOT "/priv/appmeta/" TITLE "/param.json",K_PARAM},
    {USER_ROOT "/appmeta/" TITLE "/pic0.dds",K_PIC},{USER_ROOT "/appmeta/" TITLE "/pic1.dds",K_PIC},
    {USER_ROOT "/app/" TITLE "/sce_sys/pic0.dds",K_PIC},{USER_ROOT "/app/" TITLE "/sce_sys/pic1.dds",K_PIC}};
#define TARGETS (sizeof(targets)/sizeof(targets[0]))
#define PACKAGE (sizeof(rereg_package)/sizeof(rereg_package[0]))
static const unsigned char *target_data(unsigned i){return targets[i].kind==K_PIC?rereg_pic:targets[i].kind==K_ICON?rereg_icon:rereg_param;}
static size_t target_size(unsigned i){return targets[i].kind==K_PIC?sizeof(rereg_pic):targets[i].kind==K_ICON?sizeof(rereg_icon):sizeof(rereg_param);}
static int fail_stage,fail_error;
static int fail(int stage,int error){if(!fail_stage){fail_stage=stage;fail_error=error;}errno=error;return -1;}

/* FIPS 180-4 SHA-256 (as console/update_screen.c). */
typedef struct {uint32_t h[8];uint64_t bytes;unsigned char block[64];size_t used;} Sha256;
static const uint32_t sha_k[64]={
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
    0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
    0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
    0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define ROR(x,n) (((x)>>(n))|((x)<<(32-(n))))
static void sha_compress(Sha256 *s,const unsigned char *p)
{
    uint32_t w[64],a[8];
    for(int i=0;i<16;++i) w[i]=(uint32_t)p[4*i]<<24|(uint32_t)p[4*i+1]<<16|(uint32_t)p[4*i+2]<<8|p[4*i+3];
    for(int i=16;i<64;++i) w[i]=w[i-16]+(ROR(w[i-15],7)^ROR(w[i-15],18)^(w[i-15]>>3))+w[i-7]+(ROR(w[i-2],17)^ROR(w[i-2],19)^(w[i-2]>>10));
    memcpy(a,s->h,sizeof(a));
    for(int i=0;i<64;++i) {
        uint32_t t1=a[7]+(ROR(a[4],6)^ROR(a[4],11)^ROR(a[4],25))+((a[4]&a[5])^(~a[4]&a[6]))+sha_k[i]+w[i];
        uint32_t t2=(ROR(a[0],2)^ROR(a[0],13)^ROR(a[0],22))+((a[0]&a[1])^(a[0]&a[2])^(a[1]&a[2]));
        memmove(a+1,a,7*sizeof(a[0]));a[4]+=t1;a[0]=t1+t2;
    }
    for(int i=0;i<8;++i) s->h[i]+=a[i];
}
static void sha_init(Sha256 *s)
{static const uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};memcpy(s->h,h,sizeof(h));s->bytes=0;s->used=0;}
static void sha_update(Sha256 *s,const unsigned char *p,size_t n)
{
    s->bytes+=n;
    while(n){size_t take=64-s->used;if(take>n)take=n;memcpy(s->block+s->used,p,take);s->used+=take;p+=take;n-=take;if(s->used==64){sha_compress(s,s->block);s->used=0;}}
}
static void sha_hex(Sha256 *s,char out[65])
{
    uint64_t bits=s->bytes*8;unsigned char pad[72]={0x80};size_t n=(s->used<56?56:120)-s->used;
    for(int i=0;i<8;++i) pad[n+i]=(unsigned char)(bits>>(56-8*i));
    sha_update(s,pad,n+8);
    for(int i=0;i<32;++i) snprintf(out+2*i,3,"%02x",(unsigned)(s->h[i/4]>>(24-8*(i%4)))&0xffu);
}

/* Regular file (never a symlink) of at most limit bytes: SHA-256 and size. 0, -1 errno (ENOENT absent, EINVAL not regular). */
static int file_sha(const char *path,size_t limit,char hex[65],size_t *size)
{
    int fd=open(path,O_RDONLY|O_NOFOLLOW);struct stat st;
    if(fd<0){if(errno==ELOOP||errno==EMLINK)errno=EINVAL;return -1;}
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<0||(uint64_t)st.st_size>limit){close(fd);errno=EINVAL;return -1;}
    Sha256 sha;sha_init(&sha);unsigned char buf[16384];size_t total=0;
    for(;;){ssize_t got=read(fd,buf,sizeof(buf));if(got<0&&errno==EINTR)continue;if(got<0){int e=errno;close(fd);errno=e;return -1;}if(!got)break;
        total+=(size_t)got;if(total>limit){close(fd);errno=EFBIG;return -1;}sha_update(&sha,buf,(size_t)got);}
    close(fd);sha_hex(&sha,hex);if(size)*size=total;return 0;
}
static void data_sha(const unsigned char *data,size_t size,char hex[65]){Sha256 s;sha_init(&s);sha_update(&s,data,size);sha_hex(&s,hex);}
/* 1 equal to data, 0 absent, 2 a different regular file, -1 error (EINVAL: symlink or not a regular file). */
static int probe(const char *path,const unsigned char *data,size_t size)
{
    struct stat st;char have[65],want[65];size_t n;
    if(lstat(path,&st)) return errno==ENOENT?0:-1;
    if(!S_ISREG(st.st_mode)){errno=EINVAL;return -1;}
    if(file_sha(path,META_LIMIT,have,&n)) return -1;
    data_sha(data,size,want);return n==size&&!strcmp(have,want)?1:2;
}
static int is_dir(const char *path){struct stat st;if(lstat(path,&st))return errno==ENOENT?0:-1;if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}return 1;}
static void parent_of(const char *path,char *out,size_t cap){snprintf(out,cap,"%s",path);char *slash=strrchr(out,'/');if(slash)*slash=0;}
static int fsync_dir(const char *path){char dir[512];parent_of(path,dir,sizeof(dir));int fd=open(dir,O_RDONLY);if(fd<0)return 0;fsync(fd);close(fd);return 0;}

/* Writes data to path through <path>.ps5pcgl-tmp (fsync, byte check, rename); mode is applied explicitly. */
static int write_atomic(const char *path,const unsigned char *data,size_t size,mode_t mode)
{
    char tmp[512];int n=snprintf(tmp,sizeof(tmp),"%s.ps5pcgl-tmp",path);
    if(n<0||(size_t)n>=sizeof(tmp)){errno=ENAMETOOLONG;return -1;}
    unlink(tmp);
    int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0) return -1;
    size_t off=0;int error=0;
    if(fchmod(fd,mode)) error=errno;
    while(!error&&off<size){ssize_t w=write(fd,data+off,size-off);if(w<0&&errno==EINTR)continue;if(w<=0){error=w<0?errno:EIO;break;}off+=(size_t)w;}
    if(!error&&fsync(fd)) error=errno;
    if(close(fd)&&!error) error=errno;
    if(!error&&probe(tmp,data,size)!=1) error=EIO;
    if(!error&&rename(tmp,path)) error=errno;
    if(error){unlink(tmp);errno=error;return -1;}
    fsync_dir(path);return 0;
}
/* Streams src to dst (atomic as above); the copy is re-hashed and must equal the source (and want, when given). */
static int copy_atomic(const char *src,const char *dst,const char *want,size_t limit,mode_t mode)
{
    char tmp[512],have[65],copied[65];size_t total=0;Sha256 sha;sha_init(&sha);
    int n=snprintf(tmp,sizeof(tmp),"%s.ps5pcgl-tmp",dst);
    if(n<0||(size_t)n>=sizeof(tmp)){errno=ENAMETOOLONG;return -1;}
    int in=open(src,O_RDONLY|O_NOFOLLOW);struct stat st;
    if(in<0) return -1;
    if(fstat(in,&st)||!S_ISREG(st.st_mode)||(uint64_t)st.st_size>limit){close(in);errno=EINVAL;return -1;}
    unlink(tmp);
    int out=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600),error=0;
    if(out<0){error=errno;close(in);errno=error;return -1;}
    if(fchmod(out,mode)) error=errno;
    unsigned char buf[16384];
    while(!error){
        ssize_t got=read(in,buf,sizeof(buf));
        if(got<0&&errno==EINTR) continue;
        if(got<0){error=errno;break;}
        if(!got) break;
        total+=(size_t)got;if(total>limit){error=EFBIG;break;}
        sha_update(&sha,buf,(size_t)got);
        for(ssize_t off=0;off<got;){ssize_t w=write(out,buf+off,(size_t)(got-off));if(w<0&&errno==EINTR)continue;if(w<=0){error=w<0?errno:EIO;break;}off+=w;}
    }
    close(in);
    if(!error&&fsync(out)) error=errno;
    if(close(out)&&!error) error=errno;
    if(!error){sha_hex(&sha,have);if(file_sha(tmp,limit,copied,NULL)||strcmp(have,copied)||(want&&strcmp(have,want)))error=EIO;}
    if(!error&&rename(tmp,dst)) error=errno;
    if(error){unlink(tmp);errno=error;return -1;}
    fsync_dir(dst);return 0;
}
static int ensure_state(void)
{
    int d=is_dir(STATE);
    if(d<0) return -1;
    if(!d&&mkdir(STATE,0700)) return -1;
    return 0;
}
static void state_path(char *out,size_t cap,const char *kind,unsigned i,const char *suffix){snprintf(out,cap,STATE "/%s-%u.%s",kind,i,suffix);}

/* --- META ------------------------------------------------------------------------------------------- */
enum {T_SKIP,T_EQUAL,T_CREATE,T_REPLACE};
static int meta_refresh(unsigned *changed)
{
    int plan[TARGETS],done[TARGETS]={0};mode_t modes[TARGETS];unsigned skipped=0,absent=0;*changed=0;
    /* Inspect everything before the first write. */
    for(unsigned i=0;i<TARGETS;++i) {
        char dir[512];parent_of(targets[i].path,dir,sizeof(dir));
        int d=is_dir(dir);
        if(d<0) return fail(RF_TARGET,errno);
        if(!d){plan[i]=T_SKIP;++skipped;continue;}
        int p=probe(targets[i].path,target_data(i),target_size(i));
        if(p<0) return fail(RF_TARGET,errno);
        plan[i]=p==1?T_EQUAL:p==0?T_CREATE:T_REPLACE;modes[i]=0644;
        if(p==0) ++absent;
        if(p==2){struct stat st;if(lstat(targets[i].path,&st))return fail(RF_TARGET,errno);modes[i]=st.st_mode&0777;}
    }
    diag_emit(DIAG_INSTALL_STAGE,ST_META_SKIPPED,(int)skipped);
    if(absent) diag_emit(DIAG_INSTALL_STAGE,ST_META_ABSENT,(int)absent);
    for(unsigned i=0;i<TARGETS;++i) if(plan[i]>=T_CREATE) {
        /* The first original is kept: a repeated run never overwrites an older backup. */
        char bak[512],none[512];
        if(ensure_state()) return fail(RF_BACKUP,errno);
        state_path(bak,sizeof(bak),"meta",i,"bak");state_path(none,sizeof(none),"meta",i,"none");
        struct stat st;int have_bak=!lstat(bak,&st),have_none=!lstat(none,&st);
        if(plan[i]==T_REPLACE&&!have_bak&&!have_none&&copy_atomic(targets[i].path,bak,NULL,META_LIMIT,0600)) return fail(RF_BACKUP,errno);
        if(plan[i]==T_CREATE&&!have_bak&&!have_none){int fd=open(none,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(fd<0)return fail(RF_BACKUP,errno);close(fd);}
    }
    for(unsigned i=0;i<TARGETS;++i) if(plan[i]>=T_CREATE) {
        if(write_atomic(targets[i].path,target_data(i),target_size(i),modes[i])) {
            int error=errno,rollback=0;
            for(unsigned j=0;j<i;++j) if(done[j]) {
                char bak[512];state_path(bak,sizeof(bak),"meta",j,"bak");struct stat st;
                if(plan[j]==T_REPLACE&&!lstat(bak,&st)){if(copy_atomic(bak,targets[j].path,NULL,META_LIMIT,modes[j]))rollback=errno;}
                else if(plan[j]==T_CREATE&&unlink(targets[j].path)) rollback=errno;
            }
            if(rollback) diag_emit(DIAG_INSTALL_ROLLBACK_FAILED,RF_REPLACE,rollback);
            return fail(RF_REPLACE,error);
        }
        done[i]=1;++*changed;
    }
    diag_emit(DIAG_INSTALL_STAGE,ST_META_READY,(int)*changed);
    return 0;
}

/* --- package backup / repair ------------------------------------------------------------------------ */
static int package_path(char *out,size_t cap,unsigned i)
{int n=snprintf(out,cap,APP_PATH "/%s",rereg_package[i].path);if(n<0||(size_t)n>=cap){errno=ENAMETOOLONG;return -1;}return 0;}
static int package_ok(unsigned i)
{
    char path[512],hex[65];size_t n;
    if(package_path(path,sizeof(path),i)||file_sha(path,PACKAGE_LIMIT,hex,&n)) return 0;
    return n==rereg_package[i].size&&!strcmp(hex,rereg_package[i].sha256);
}
static int backup_ok(unsigned i)
{
    char bak[512],hex[65];size_t n;state_path(bak,sizeof(bak),"package",i,"bak");
    return !file_sha(bak,PACKAGE_LIMIT,hex,&n)&&n==rereg_package[i].size&&!strcmp(hex,rereg_package[i].sha256);
}
static int backup_package(void)
{
    if(ensure_state()) return fail(RF_BACKUP,errno);
    for(unsigned i=0;i<PACKAGE;++i) {
        char path[512],bak[512];
        if(backup_ok(i)) continue;
        state_path(bak,sizeof(bak),"package",i,"bak");
        if(package_path(path,sizeof(path),i)||copy_atomic(path,bak,rereg_package[i].sha256,PACKAGE_LIMIT,0600)) return fail(RF_BACKUP,errno);
    }
    diag_emit(DIAG_INSTALL_STAGE,ST_BACKUP,(int)PACKAGE);
    return 0;
}
/* Missing parents inside APP_PATH (APP_PATH itself included) are created; symlinks are refused. */
static int make_parents(const char *path)
{
    char dir[512];size_t base=strlen(INSTALL_ROOT)+1,n=strlen(path);
    if(n>=sizeof(dir)){errno=ENAMETOOLONG;return -1;}
    for(size_t i=base;i<n;++i) {
        if(path[i]!='/') continue;
        memcpy(dir,path,i);dir[i]=0;
        int d=is_dir(dir);
        if(d<0) return -1;
        if(!d&&mkdir(dir,0755)) return -1;
    }
    return 0;
}
/* Rewrites every package file that differs from its verified backup. strict: a damaged file without a good
 * backup is an error (FULL); otherwise it is only counted in *missing (RESTORE after a later update). */
static int repair_package(unsigned *restored,int strict,unsigned *missing)
{
    *restored=0;if(missing)*missing=0;
    for(unsigned i=0;i<PACKAGE;++i) {
        char path[512],bak[512];
        if(package_ok(i)) continue;
        if(!backup_ok(i)){if(strict)return fail(RF_PACKAGE_RESTORE,ENOENT);if(missing)++*missing;continue;}
        state_path(bak,sizeof(bak),"package",i,"bak");
        if(package_path(path,sizeof(path),i)) return fail(RF_PACKAGE_RESTORE,errno);
        struct stat st;
        if(!lstat(path,&st)&&!S_ISREG(st.st_mode)) return fail(RF_PACKAGE_RESTORE,EINVAL);
        if(make_parents(path)||copy_atomic(bak,path,rereg_package[i].sha256,PACKAGE_LIMIT,0755)) return fail(RF_PACKAGE_RESTORE,errno);
        ++*restored;
    }
    return 0;
}

/* --- ShadowMountPlus API (http://127.0.0.1:10101, the routes used by src/smp_client.c) ---------------- */
static char http_buffer[HTTP_LIMIT+4096+1];
static int ci_prefix(const char *s,size_t n,const char *word)
{size_t k=strlen(word);if(n<k)return 0;for(size_t i=0;i<k;++i){char a=s[i];if(a>='A'&&a<='Z')a=(char)(a+32);if(a!=word[i])return 0;}return 1;}
/* Status line, headers, then a Content-Length, chunked or close-delimited body (as smp_client.c). */
static int parse_http(char *raw,size_t n,int *status,char **body,size_t *body_size)
{
    char *end=NULL;
    for(size_t i=0;i+3<n;++i) if(!memcmp(raw+i,"\r\n\r\n",4)){end=raw+i;break;}
    if(!end||n<12||memcmp(raw,"HTTP/1.",7)||raw[8]!=' ') return -1;
    int code=0;for(int i=9;i<12;++i){if(raw[i]<'0'||raw[i]>'9')return -1;code=code*10+(raw[i]-'0');}
    *status=code;
    size_t header_size=(size_t)(end-raw);long long length=-1;int chunked=0;
    for(size_t at=0;at<header_size;) {
        size_t e=at;while(e<header_size&&raw[e]!='\r')++e;
        const char *line=raw+at;size_t k=e-at;at=e+2;
        if(ci_prefix(line,k,"content-length:")) {
            const char *v=line+15;size_t m=k-15;while(m&&*v==' '){++v;--m;}
            length=0;if(!m) return -1;
            for(size_t i=0;i<m;++i){if(v[i]<'0'||v[i]>'9'||length>HTTP_LIMIT)return -1;length=length*10+(v[i]-'0');}
        } else if(ci_prefix(line,k,"transfer-encoding:")) {
            const char *v=line+18;size_t m=k-18;while(m&&*v==' '){++v;--m;}
            if(m==7&&ci_prefix(v,m,"chunked")) chunked=1; else return -1;
        }
    }
    char *b=end+4;size_t available=n-(size_t)(b-raw);
    if(chunked) {
        size_t in=0,outp=0;
        for(;;) {
            size_t size=0,digits=0;
            while(in<available&&b[in]!='\r'&&b[in]!=';'){char c=b[in++];int d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;if(d<0||++digits>8)return -1;size=size*16+(size_t)d;}
            while(in<available&&b[in]!='\n')++in;
            if(in>=available||!digits) return -1;
            ++in;
            if(!size) break;
            if(size>available-in||available-in-size<2||b[in+size]!='\r'||b[in+size+1]!='\n') return -1;
            memmove(b+outp,b+in,size);outp+=size;in+=size+2;
        }
        available=outp;
    } else if(length>=0) {
        if((size_t)length>available) return -1;
        available=(size_t)length;
    }
    b[available]=0;*body=b;*body_size=available;return 0;
}
/* POST route body: 0 with the body in http_buffer, -1 errno (transport or framing). */
static int smp_post(const char *route,const char *body,char **out,size_t *out_size)
{
    char head[512];size_t body_length=strlen(body);
    int n=snprintf(head,sizeof(head),"POST %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nContent-Type: application/json\r\n"
                   "Content-Length: %zu\r\nConnection: close\r\nAccept: application/json\r\n\r\n",route,(unsigned)REREG_SMP_PORT,body_length);
    if(n<0||(size_t)n>=sizeof(head)){errno=E2BIG;return -1;}
    int fd=socket(AF_INET,SOCK_STREAM,0);
    if(fd<0) return -1;
    struct timeval tv={5,0};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
    struct sockaddr_in addr;memset(&addr,0,sizeof(addr));addr.sin_family=AF_INET;addr.sin_port=htons(REREG_SMP_PORT);addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    int error=0;size_t used=0;
    if(connect(fd,(struct sockaddr *)&addr,sizeof(addr))) error=errno;
    const char *parts[2]={head,body};size_t sizes[2]={(size_t)n,body_length};
    for(int p=0;p<2&&!error;++p) for(size_t off=0;off<sizes[p];){ssize_t w=send(fd,parts[p]+off,sizes[p]-off,0);if(w<0&&errno==EINTR)continue;if(w<=0){error=w<0?errno:EIO;break;}off+=(size_t)w;}
    while(!error) {
        if(used>=HTTP_LIMIT+4096){error=EFBIG;break;}
        ssize_t got=recv(fd,http_buffer+used,HTTP_LIMIT+4096-used,0);
        if(got<0&&errno==EINTR) continue;
        if(got<0){error=errno;break;}
        if(!got) break;
        used+=(size_t)got;
    }
    close(fd);
    if(error){errno=error;return -1;}
    http_buffer[used]=0;int status;
    if(parse_http(http_buffer,used,&status,out,out_size)){errno=EPROTO;return -1;}
    return 0;
}
/* Minimal JSON walking: positions of values, never decoding more than the fields read here. */
static size_t ws(const char *s,size_t n,size_t i){while(i<n&&(s[i]==' '||s[i]=='\t'||s[i]=='\r'||s[i]=='\n'))++i;return i;}
static size_t skip(const char *s,size_t n,size_t i,int depth)
{
    i=ws(s,n,i);
    if(i>=n||depth>32) return 0;
    if(s[i]=='"'){for(++i;i<n;++i){if(s[i]=='\\'){++i;continue;}if(s[i]=='"')return i+1;if((unsigned char)s[i]<0x20)return 0;}return 0;}
    if(s[i]=='{'||s[i]=='[') {
        char close=s[i]=='{'?'}':']';i=ws(s,n,i+1);
        if(i<n&&s[i]==close) return i+1;
        for(;;) {
            if(close=='}'){if(i>=n||s[i]!='"')return 0;i=skip(s,n,i,depth+1);if(!i)return 0;i=ws(s,n,i);if(i>=n||s[i]!=':')return 0;++i;}
            i=skip(s,n,i,depth+1);if(!i) return 0;
            i=ws(s,n,i);if(i>=n) return 0;
            if(s[i]==close) return i+1;
            if(s[i]!=',') return 0;
            i=ws(s,n,i+1);
        }
    }
    size_t start=i;
    while(i<n&&((s[i]>='a'&&s[i]<='z')||(s[i]>='0'&&s[i]<='9')||s[i]=='-'||s[i]=='+'||s[i]=='.'||s[i]=='E'))++i;
    return i>start?i:0;
}
/* Value position of key in the object at o: 0 found, 1 absent, -1 malformed. */
static int field(const char *s,size_t n,size_t o,const char *key,size_t *v)
{
    size_t i=ws(s,n,o),k=strlen(key);
    if(i>=n||s[i]!='{') return -1;
    i=ws(s,n,i+1);if(i<n&&s[i]=='}') return 1;
    for(;;) {
        if(i>=n||s[i]!='"') return -1;
        size_t e=skip(s,n,i,1);if(!e) return -1;
        int hit=e-i==k+2&&!memcmp(s+i+1,key,k);
        i=ws(s,n,e);if(i>=n||s[i]!=':') return -1;
        i=ws(s,n,i+1);if(hit){*v=i;return 0;}
        e=skip(s,n,i,1);if(!e) return -1;
        i=ws(s,n,e);if(i>=n) return -1;
        if(s[i]=='}') return 1;
        if(s[i]!=',') return -1;
        i=ws(s,n,i+1);
    }
}
/* String value (only \" \\ \/ escapes: title ids and paths). 0, 1 absent/other type, -1 malformed or too long. */
static int text(const char *s,size_t n,size_t o,const char *key,char *out,size_t cap)
{
    size_t v,j=0;int f=field(s,n,o,key,&v);out[0]=0;
    if(f) return f;
    if(s[v]!='"') return 1;
    for(size_t i=v+1;i<n&&s[i]!='"';++i){char c=s[i];if(c=='\\'){if(++i>=n)return -1;c=s[i];if(c!='"'&&c!='\\'&&c!='/')return -1;}if(j+1>=cap)return -1;out[j++]=c;}
    out[j]=0;return 0;
}
static int flag(const char *s,size_t n,size_t o,const char *key)
{size_t v;if(field(s,n,o,key,&v))return -1;if(v+4<=n&&!memcmp(s+v,"true",4))return 1;if(v+5<=n&&!memcmp(s+v,"false",5))return 0;return -1;}
/* Registration of TITLE from a /api/v1/games answer: SMP_ABSENT/PENDING/READY/OTHER, -1 malformed or status != 0. */
static int games_state(const char *s,size_t n)
{
    size_t end=skip(s,n,0,0),v,item;
    if(!end||ws(s,n,end)!=n||field(s,n,0,"status",&v)||s[v]!='0'||(v+1<n&&s[v+1]>='0'&&s[v+1]<='9')) return -1;
    if(field(s,n,0,"games",&v)||s[v]!='[') return -1;
    int state=SMP_ABSENT,other=0;size_t i=ws(s,n,v+1);
    if(i<n&&s[i]==']') return state;
    for(;;) {
        item=i;size_t e=skip(s,n,item,1);if(!e||s[item]!='{') return -1;
        char id[32],path[512];
        if(text(s,n,item,"title_id",id,sizeof(id))) return -1;
        if(!strcmp(id,TITLE)) {
            if(text(s,n,item,"path",path,sizeof(path))<0) return -1;
            size_t len=strlen(path);while(len>1&&path[len-1]=='/')path[--len]=0;
            int installed=flag(s,n,item,"installed"),available=flag(s,n,item,"source_available");
            int managed=flag(s,n,item,"managed"),mounted=flag(s,n,item,"mounted");
            /* SMP keeps a tombstone row after an uninstall: it is not a registration. */
            if(!(installed==0&&available==0&&mounted!=1&&managed!=1)) {
                if(strcmp(path,APP_PATH)) other=1;
                else if(state!=SMP_READY) state=installed==1&&available==1?SMP_READY:SMP_PENDING;
            }
        }
        i=ws(s,n,e);if(i>=n) return -1;
        if(s[i]==']') break;
        if(s[i]!=',') return -1;
        i=ws(s,n,i+1);
    }
    return other?SMP_OTHER:state;
}
static int smp_state(void){char *b;size_t n;if(smp_post("/api/v1/games","{}",&b,&n))return -1;int st=games_state(b,n);if(st<0)errno=EPROTO;return st;}
/* -1 transport/framing (errno), else the API "status" (0 accepted). */
static long smp_call(const char *route,const char *body)
{
    char *b;size_t n,v;
    if(smp_post(route,body,&b,&n)) return -1;
    if(!skip(b,n,0,0)||field(b,n,0,"status",&v)||b[v]<'0'||b[v]>'9'){errno=EPROTO;return -1;}
    long code=0;for(size_t i=v;i<n&&b[i]>='0'&&b[i]<='9'&&code<1000000;++i)code=code*10+(b[i]-'0');
    return code;
}
static void sleep_ms(unsigned ms){while(ms){unsigned step=ms>500?500:ms;usleep((useconds_t)step*1000u);ms-=step;}}

/* --- modes ------------------------------------------------------------------------------------------- */
static int check_package(void)
{
    if(is_dir(APP_PATH)!=1) return fail(RF_PACKAGE,ENOENT);
    for(unsigned i=0;i<PACKAGE;++i) if(!package_ok(i)) return fail(RF_PACKAGE,EIO);
    /* The cached copies come from the installed package: it must carry the embedded metadata. */
    char path[512];
    snprintf(path,sizeof(path),APP_PATH "/sce_sys/param.json");if(probe(path,rereg_param,sizeof(rereg_param))!=1) return fail(RF_PACKAGE,EIO);
    snprintf(path,sizeof(path),APP_PATH "/sce_sys/icon0.png");if(probe(path,rereg_icon,sizeof(rereg_icon))!=1) return fail(RF_PACKAGE,EIO);
    snprintf(path,sizeof(path),APP_PATH "/sce_sys/pic0.dds");if(probe(path,rereg_pic,sizeof(rereg_pic))!=1) return fail(RF_PACKAGE,EIO);
    snprintf(path,sizeof(path),APP_PATH "/sce_sys/pic1.dds");if(probe(path,rereg_pic,sizeof(rereg_pic))!=1) return fail(RF_PACKAGE,EIO);
    diag_emit(DIAG_INSTALL_STAGE,ST_PACKAGE,(int)PACKAGE);
    return 0;
}
static int run_full(unsigned *changed)
{
    unsigned restored=0;
    if(is_dir(APP_DATA)!=1) return fail(RF_NO_DATA,ENOENT);
    if(check_package()) return -1;
    int before=smp_state();
    if(before<0) return fail(RF_SMP,errno);
    diag_emit(DIAG_INSTALL_STAGE,ST_SMP_BEFORE,before);
    if(before==SMP_ABSENT) return fail(RF_SMP_TITLE,ENOENT);
    if(before==SMP_OTHER) return fail(RF_SMP_TITLE,EEXIST);
    if(backup_package()) return -1;
    long code=smp_call("/api/v1/games/uninstall","{\"title_id\":\"" TITLE "\"}");
    if(code>0) return fail(RF_UNINSTALL,(int)code);
    diag_emit(DIAG_INSTALL_STAGE,code==0?ST_UNINSTALLED:ST_UNINSTALL_UNCERTAIN,code==0?0:errno);
    sleep_ms(REREG_POLL_MS);
    if(repair_package(&restored,1,NULL)) return -1;
    if(restored) diag_emit(DIAG_INSTALL_STAGE,ST_PACKAGE_RESTORED,(int)restored);
    /* READY counts once the uninstall was accepted, or (lost answer) after SMP has shown the title gone once:
     * a list that never changed proves nothing. Looked at once more before the scan can re-add it. */
    int gone=code==0,added=0,ready=0;unsigned waited=0;
    if(!gone){int st=smp_state();gone=st>=0&&st!=SMP_READY;}
    (void)smp_call("/api/v1/scan","{}");
    while(waited<=REREG_WAIT_MS) {
        int st=smp_state();
        if(st>=0&&st!=SMP_READY) gone=1;
        if(st==SMP_READY&&gone){ready=1;break;}
        if(st==SMP_ABSENT&&!added&&waited>=REREG_WAIT_MS/2) {
            /* The scanner did not pick the folder up again: submit it once as a manual source. */
            if(smp_call("/api/v1/manual/add","{\"path\":\"" APP_PATH "\"}")==0) (void)smp_call("/api/v1/scan","{}");
            added=1;diag_emit(DIAG_INSTALL_STAGE,ST_MANUAL_ADD,0);
        }
        if(repair_package(&restored,1,NULL)) return -1;
        if(restored) diag_emit(DIAG_INSTALL_STAGE,ST_PACKAGE_RESTORED,(int)restored);
        sleep_ms(REREG_POLL_MS);waited+=REREG_POLL_MS;
    }
    if(!ready) return fail(RF_TIMEOUT,gone?ETIMEDOUT:EALREADY);
    diag_emit(DIAG_INSTALL_STAGE,ST_REGISTERED,(int)(waited/1000u));
    if(repair_package(&restored,1,NULL)) return -1;
    return meta_refresh(changed);
}
static int run_restore(unsigned *changed)
{
    unsigned restored=0,count=0;*changed=0;
    for(unsigned i=0;i<TARGETS;++i) {
        char bak[512],none[512],dir[512],a[65],b[65];struct stat st;
        state_path(bak,sizeof(bak),"meta",i,"bak");state_path(none,sizeof(none),"meta",i,"none");
        parent_of(targets[i].path,dir,sizeof(dir));
        int have_bak=!lstat(bak,&st),have_none=!lstat(none,&st),d=is_dir(dir);
        if(d<0) return fail(RF_RESTORE,errno);
        if(have_bak&&d) {
            /* Only a regular file (or nothing) is replaced; the backup goes back byte for byte. */
            if(!lstat(targets[i].path,&st)&&!S_ISREG(st.st_mode)) return fail(RF_RESTORE,EINVAL);
            if(file_sha(bak,META_LIMIT,a,NULL)) return fail(RF_RESTORE,errno);
            if(file_sha(targets[i].path,META_LIMIT,b,NULL)||strcmp(a,b)){if(copy_atomic(bak,targets[i].path,a,META_LIMIT,0644))return fail(RF_RESTORE,errno);++count;}
        }
        /* A file this tool created is removed only while it still holds our bytes. */
        if(have_none&&d&&probe(targets[i].path,target_data(i),target_size(i))==1){if(unlink(targets[i].path))return fail(RF_RESTORE,errno);++count;}
        /* Done for this file; a backup whose folder is gone (title unregistered) is kept. */
        if(d){unlink(bak);unlink(none);}
    }
    diag_emit(DIAG_INSTALL_STAGE,ST_RESTORED_META,(int)count);
    unsigned missing=0;
    if(repair_package(&restored,0,&missing)) return -1;
    if(missing) diag_emit(DIAG_INSTALL_ERROR,RF_PACKAGE_RESTORE,(int)missing);
    diag_emit(DIAG_INSTALL_STAGE,ST_RESTORED_PACKAGE,(int)restored);
    *changed=count+restored;return 0;
}

int main(void)
{
    unsigned changed=0;int rc=-1,locked=0;
    diag_init(PS5PCGL_BUILD_ID,PS5PCGL_SDK_VERSION,PS5PCGL_LOG_HOST,PS5PCGL_LOG_PORT);
    diag_emit(DIAG_INSTALL_STAGE,ST_START,REREGISTER_MODE);
    if(PACKAGE>MAX_PACKAGE) fail(RF_PACKAGE,EINVAL);
    else if(ensure_state()) fail(RF_LOCK,errno);
    else if(mkdir(LOCK,0700)) fail(RF_LOCK,errno);
    else {
        locked=1;
        if(REREGISTER_MODE==MODE_META) rc=check_package()?-1:meta_refresh(&changed);
        else if(REREGISTER_MODE==MODE_FULL) rc=run_full(&changed);
        else rc=run_restore(&changed);
    }
    if(locked) rmdir(LOCK);
    notification_request request={0};
    if(!rc) {
        static const unsigned done[]={0,I18N_CONSOLE_REREGISTER_META,I18N_CONSOLE_REREGISTER_FULL,I18N_CONSOLE_REREGISTER_RESTORE};
        I18nArg files=I18N_ARG_UINT("files",changed);
        console_notice(request.message,sizeof(request.message),PS5PCGL_BUILD_ID,done[REREGISTER_MODE],&files,1);
    } else {
        diag_emit(DIAG_INSTALL_FAILED,fail_stage,fail_error);
        I18nArg why[]={I18N_ARG_INT("stage",fail_stage),I18N_ARG_INT("error",fail_error)};
        console_notice(request.message,sizeof(request.message),PS5PCGL_BUILD_ID,I18N_CONSOLE_REREGISTER_FAILED,why,2);
    }
    int sent=sceKernelSendNotificationRequest(0,&request,sizeof(request),0);
    diag_emit(sent==0?DIAG_NOTIFICATION_OK:DIAG_NOTIFICATION_FAILED,sent,0);
    if(!rc) diag_emit(DIAG_INSTALL_READY,(int)changed,0);
    diag_finish(rc||sent?1:0);
    return rc||sent?1:0;
}
