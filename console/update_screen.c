/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(payload): Updater payload: verified staged replacement of a known package | Payload aktualizatora: zweryfikowana podmiana znanego pakietu
 * Update only a known PS5 PC Game Launcher (formerly PS5Steam) package: every installed file must have the
 * size and SHA-256 of the previous package (only digests are embedded, which
 * keeps the payload near one package in size). Stage and byte-verify all
 * replacement files first; keep the previous files and roll back on failure.
 * A file new in this package (old_sha256 NULL: lapy.elf, psfwd/...) must be
 * absent or already byte-identical to the new one (a manual FTP copy); its
 * missing parent folders are created here and removed again on rollback.
 * O18: a row with data NULL is a file whose bytes this package did not change
 * (native_app.py write_update_data): the installed file must match old_sha256
 * and old_size (== size) like any other, and is then kept - never staged,
 * renamed or backed up, so a rollback never touches it either. It is kept only
 * as a rewrite would have left it: a regular file with its package mode
 * (0755 for executables and modules, 0644 otherwise; an asset left at 0755 by
 * an older native update is accepted too) and one link. Otherwise
 * the whole update is refused: `native_app.py update --full` rewrites all.
 */
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "build_info.h"
#include "diagnostics.h"
#include "update_data.h"
#include "console_lang.h"
#ifndef INSTALL_ROOT
#define INSTALL_ROOT "/data/homebrew"
#endif
#define APP_PATH INSTALL_ROOT "/PPSA99587"
#define MAX_FILES 12
#define MAX_DIRS 8
typedef struct { char reserved[45]; char message[3075]; } notification_request;
int sceKernelSendNotificationRequest(int,notification_request *,size_t,int);

/* FIPS 180-4 SHA-256, only for the previous package's digests. */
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
{
    static const uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(s->h,h,sizeof(h));s->bytes=0;s->used=0;
}
static void sha_update(Sha256 *s,const unsigned char *p,size_t n)
{
    s->bytes+=n;
    while(n) {
        size_t take=64-s->used;if(take>n) take=n;
        memcpy(s->block+s->used,p,take);s->used+=take;p+=take;n-=take;
        if(s->used==64){sha_compress(s,s->block);s->used=0;}
    }
}
static void sha_hex(Sha256 *s,char out[65])
{
    uint64_t bits=s->bytes*8;unsigned char pad[72]={0x80};size_t n=(s->used<56?56:120)-s->used;
    for(int i=0;i<8;++i) pad[n+i]=(unsigned char)(bits>>(56-8*i));
    sha_update(s,pad,n+8);
    for(int i=0;i<32;++i) snprintf(out+2*i,3,"%02x",(unsigned)(s->h[i/4]>>(24-8*(i%4)))&0xffu);
}

/* path is a regular file (never a symlink) of size bytes equal to data, or,
 * when data is NULL, with that lowercase hex SHA-256. */
static int match(const char *path,const unsigned char *data,const char *sha256,size_t size)
{
    int fd=open(path,O_RDONLY|O_NOFOLLOW);
    if(fd<0) return -1;
    struct stat st;
    if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size!=(off_t)size) {
        close(fd);errno=EINVAL;return -1;
    }
    size_t offset=0;
    unsigned char buf[8192];
    Sha256 sha;sha_init(&sha);
    while(offset<size) {
        size_t n=size-offset;if(n>sizeof(buf)) n=sizeof(buf);
        ssize_t got=read(fd,buf,n);
        if(got<0 && errno==EINTR) continue;
        if(got<=0 || (data && memcmp(buf,data+offset,(size_t)got))) {close(fd);errno=EIO;return -1;}
        if(!data) sha_update(&sha,buf,(size_t)got);
        offset+=(size_t)got;
    }
    close(fd);
    if(!data) {char hex[65];sha_hex(&sha,hex);if(!sha256||strcmp(hex,sha256)){errno=EIO;return -1;}}
    return 0;
}

/* A kept (unchanged) file: regular, one link, the package mode - or 0755 for an asset (0644), which older native
 * updates wrote for every file (a release ZIP / in-app update writes 0644). */
static int keepable(const char *path,mode_t mode)
{
    struct stat st;mode_t have;
    if(lstat(path,&st)) return -1;
    have=st.st_mode&07777;
    if(!S_ISREG(st.st_mode)||st.st_nlink!=1||(have!=mode&&!(mode==0644&&have==0755))){errno=EPERM;return -1;}
    return 0;
}

static int directory(const char *path)
{
    struct stat st;
    if(lstat(path,&st)) return -1;
    if(!S_ISDIR(st.st_mode)) {errno=EINVAL;return -1;}
    return 0;
}

static int absent(const char *path)
{
    struct stat st;
    if(!lstat(path,&st)) {errno=EEXIST;return -1;}
    return errno==ENOENT ? 0 : -1;
}

/* These files are exclusively our updater's rollback namespace (".ps5steam-*" names kept
 * after item 67: an interrupted update of an earlier build is still recognized). Keep only
 * this transaction's old package after the replacement is fully verified. */
static int backup_name(const char *name)
{
    const char *prefix=".ps5steam-old-";size_t n=strlen(prefix);
    if(strncmp(name,prefix,n)||(strlen(name)!=n+14&&strlen(name)!=n+15))return 0;
    for(unsigned i=0;i<12;++i){char c=name[n+i];if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return 0;}
    if(name[n+12]!='-'||name[n+13]<'0'||name[n+13]>'9')return 0;
    return !name[n+14]||(name[n+13]=='1'&&name[n+14]>='0'&&name[n+14]<'0'+MAX_FILES-10);
}
static int prune_backups(void)
{
    DIR *dir=opendir(APP_PATH);if(!dir)return -1;
    struct dirent *entry;int error=0;
    while(1){
        errno=0;entry=readdir(dir);if(!entry){error=errno;break;}
        const char *current=".ps5steam-old-" PS5PCGL_BUILD_ID "-";
        if(!backup_name(entry->d_name)||!strncmp(entry->d_name,current,strlen(current)))continue;
        char path[256];int n=snprintf(path,sizeof(path),APP_PATH "/%s",entry->d_name);
        if(n<0||(size_t)n>=sizeof(path)){error=ENAMETOOLONG;break;}
        struct stat st;
        if(lstat(path,&st)){error=errno;break;}
        if(!S_ISREG(st.st_mode)||st.st_nlink!=1){error=EINVAL;break;}
        if(unlink(path)){error=errno;break;}
    }
    if(closedir(dir)&&!error)error=errno;
    if(error){errno=error;return -1;}return 0;
}

/* Missing parent folders of path (inside APP_PATH), created top-down. Existing
 * components must be real directories, never symlinks. */
static int parents(const char *path,char made[MAX_DIRS][256],unsigned *made_count)
{
    char dir[256];size_t base=strlen(APP_PATH)+1,n=strlen(path);
    if(n>=sizeof(dir)){errno=ENAMETOOLONG;return -1;}
    for(size_t i=base;i<n;++i) {
        if(path[i]!='/') continue;
        memcpy(dir,path,i);dir[i]=0;
        struct stat st;
        if(!lstat(dir,&st)){if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}continue;}
        if(errno!=ENOENT||*made_count>=MAX_DIRS){if(errno==ENOENT)errno=EMLINK;return -1;}
        if(mkdir(dir,0755)) return -1;
        memcpy(made[(*made_count)++],dir,i+1);
    }
    return 0;
}

int main(void)
{
    unsigned count=sizeof(update_files)/sizeof(update_files[0]),made_count=0;
    char paths[MAX_FILES][256],temp[MAX_FILES][256],backup[MAX_FILES][256],made[MAX_DIRS][256];
    int staged[MAX_FILES]={0},saved[MAX_FILES]={0},published[MAX_FILES]={0},present[MAX_FILES]={0},locked=0,step=0;
    unsigned kept=0;
    diag_init(PS5PCGL_BUILD_ID,PS5PCGL_SDK_VERSION,PS5PCGL_LOG_HOST,PS5PCGL_LOG_PORT);
    if(count>MAX_FILES) {errno=EINVAL;goto failed;}
    if(directory(APP_PATH) || directory(APP_PATH "/sce_sys") || directory(APP_PATH "/sce_module")) goto failed;
    if(mkdir(APP_PATH "/.ps5steam-update-lock",0700)) goto failed;
    locked=1;
    /* Build paths and check every original before changing a single file. */
    for(unsigned i=0;i<count;++i) {
        step=(int)i+1;
        int n=snprintf(paths[i],sizeof(paths[i]),APP_PATH "/%s",update_files[i].path);
        if(n<0 || (size_t)n>=sizeof(paths[i])) {errno=ENAMETOOLONG;goto failed;}
        snprintf(temp[i],sizeof(temp[i]),APP_PATH "/.ps5steam-new-" PS5PCGL_BUILD_ID "-%u",i);
        snprintf(backup[i],sizeof(backup[i]),APP_PATH "/.ps5steam-old-" PS5PCGL_BUILD_ID "-%u",i);
        if(absent(temp[i]) || absent(backup[i])) goto failed;
        /* Kept (unchanged) rows need the previous digest and the same size. */
        if(!update_files[i].data && (!update_files[i].old_sha256 || update_files[i].old_size!=update_files[i].size)) {errno=EINVAL;goto failed;}
        if(update_files[i].old_sha256) {
            if(match(paths[i],NULL,update_files[i].old_sha256,update_files[i].old_size)) goto failed;
            if(!update_files[i].data && keepable(paths[i],update_files[i].mode)) goto failed;
            present[i]=1;
        } else if(absent(paths[i])) {
            /* New in this package: only an identical copy may already be there. */
            if(errno!=EEXIST) goto failed;
            if(match(paths[i],update_files[i].data,NULL,update_files[i].size)) {errno=EEXIST;goto failed;}
            present[i]=1;
        }
    }
    for(unsigned i=0;i<count;++i) {
        step=(int)i+1;
        if(!present[i] && parents(paths[i],made,&made_count)) goto failed;
    }
    for(unsigned i=0;i<count;++i) {
        step=(int)i+1;
        if(!update_files[i].data) {++kept;continue;}
        mode_t mode=update_files[i].mode;
        int fd=open(temp[i],O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,mode);
        if(fd<0) goto failed;
        staged[i]=1;
        if(fchmod(fd,mode)) {close(fd);goto failed;}
        size_t offset=0;
        while(offset<update_files[i].size) {
            ssize_t n=write(fd,update_files[i].data+offset,update_files[i].size-offset);
            if(n<0 && errno==EINTR) continue;
            if(n<=0) {close(fd);goto failed;}
            offset+=(size_t)n;
        }
        if(fsync(fd)) {close(fd);goto failed;}
        if(close(fd) || match(temp[i],update_files[i].data,NULL,update_files[i].size)) goto failed;
    }
    /* Metadata is last in the fixed file table. No title is auto-launched. */
    for(unsigned i=0;i<count;++i) {
        step=(int)i+1;
        if(!update_files[i].data) continue;
        if(present[i]) {
            if(rename(paths[i],backup[i])) goto failed;
            saved[i]=1;
        }
        if(rename(temp[i],paths[i])) goto failed;
        staged[i]=0;published[i]=1;
    }
    for(unsigned i=0;i<count;++i) {
        step=(int)i+1;
        if(match(paths[i],update_files[i].data,update_files[i].data ? NULL : update_files[i].old_sha256,update_files[i].size) ||
           (!update_files[i].data && keepable(paths[i],update_files[i].mode))) goto failed;
    }
    /* The new package is published and verified: failing to remove older
     * backups is housekeeping, not a reason to roll the update back. */
    if(prune_backups())diag_emit(DIAG_INSTALL_PRUNE_FAILED,20,errno);
    rmdir(APP_PATH "/.ps5steam-update-lock");locked=0;
    diag_emit(DIAG_INSTALL_UPDATE_READY,(int)count,(int)kept);   /* error field: files kept unchanged (O18) */
    notification_request request={0};
    console_notice(request.message,sizeof(request.message),PS5PCGL_BUILD_ID,I18N_CONSOLE_UPDATE_DONE,NULL,0);
    int rc=sceKernelSendNotificationRequest(0,&request,sizeof(request),0);
    diag_emit(rc==0 ? DIAG_NOTIFICATION_OK : DIAG_NOTIFICATION_FAILED,rc,0);
    diag_finish(rc==0 ? 0 : 1);
    return rc==0 ? 0 : 1;

failed: {
    int error=errno,rollback_error=0;
    for(unsigned j=count<=MAX_FILES ? count : 0;j>0;--j) {
        unsigned i=j-1;
        if(published[i] && unlink(paths[i])) rollback_error=errno;
        if(saved[i] && rename(backup[i],paths[i])) rollback_error=errno;
        if(staged[i] && unlink(temp[i])) rollback_error=errno;
    }
    for(unsigned j=made_count;j>0;--j) if(rmdir(made[j-1])) rollback_error=errno;
    if(locked && !rollback_error) rmdir(APP_PATH "/.ps5steam-update-lock");
    if(rollback_error) diag_emit(DIAG_INSTALL_ROLLBACK_FAILED,step,rollback_error);
    diag_emit(DIAG_INSTALL_FAILED,step,error);
    diag_finish(1);return 1;
}}
