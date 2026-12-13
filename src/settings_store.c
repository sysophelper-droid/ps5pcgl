/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(storage): Versioned settings file with fault hooks for host tests | Wersjonowany plik ustawień z hakami awarii dla testów na hoście */
#include "settings_store.h"
#include "app_paths.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

/* Fault hooks exist only in the host harness, never in a console build. */
#ifdef SETTINGS_TEST
void settings_test_checkpoint(int stage);
#define checkpoint(n) settings_test_checkpoint(n)
#else
#define checkpoint(n) ((void)0)
#endif

enum { RECORD_SIZE=32 };
static void path(const SettingsStore *s,const char *name,char out[1200])
{ snprintf(out,1200,"%s/%s",s->directory,name); }

static int failure(SettingsStore *s)
{
    s->status.state=SETTINGS_ERROR;s->status.error=errno ? errno : EIO;
    ++s->status.revision;return -1;
}
static uint32_t u32(const unsigned char *p)
{ return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24; }
static void put(unsigned char *p,uint32_t v)
{ for(unsigned i=0;i<4;++i) p[i]=(unsigned char)(v>>(i*8)); }
static uint32_t checksum(const unsigned char *p,size_t length)
{
    uint32_t crc=~0u;
    for(size_t i=0;i<length;++i) {crc^=p[i];for(unsigned j=0;j<8;++j) crc=(crc>>1)^(0xedb88320u & (0u-(crc&1)));}
    return ~crc;
}
static void encode(unsigned char *p,unsigned tile,uint32_t generation)
{
    memset(p,0,RECORD_SIZE);memcpy(p,"PS5SCFG",7);
    put(p+8,1);put(p+12,RECORD_SIZE);put(p+16,generation);put(p+20,tile);
    put(p+28,checksum(p,28));
}
static int secure_file(SettingsStore *s,const char *name,int flags)
{
    char file[1200];path(s,name,file);
    int fd=open(file,flags|O_NOFOLLOW,0600);
    if(fd<0) {if(errno!=ENOENT) s->status.stage=61;return -1;}
    struct stat st;
    if(fstat(fd,&st)) {int e=errno;s->status.stage=62;close(fd);errno=e;return -1;}
    s->status.observed_file_mode=st.st_mode;s->status.observed_file_owner=st.st_uid;
    s->status.observed_file_links=st.st_nlink;
    if(!S_ISREG(st.st_mode) || !settings_file_links_valid(s->directory,st.st_nlink) ||
       st.st_uid!=s->status.owner || (st.st_mode&0777)!=0600) {
        s->status.stage=63;
        close(fd);errno=EPERM;return -1;
    }
    return fd;
}
/* 0 valid, 1 absent, -1 invalid/unsafe, -2 future schema (never overwrite). */
static int read_record(SettingsStore *s,const char *name,unsigned char *record)
{
    int fd=secure_file(s,name,O_RDONLY);
    if(fd<0) return errno==ENOENT ? 1 : -1;
    unsigned char data[RECORD_SIZE+1];size_t used=0;
    for(;;) {
        ssize_t n=read(fd,data+used,sizeof(data)-used);
        if(n<0 && errno==EINTR) continue;
        if(n<0) {int e=errno;close(fd);errno=e;return -1;}
        if(!n || (used+=(size_t)n)==sizeof(data)) break;
    }
    close(fd);
    if(used>=12 && !memcmp(data,"PS5SCFG\0",8) && u32(data+8)>1) {errno=ENOTSUP;return -2;}
    if(used!=RECORD_SIZE || memcmp(data,"PS5SCFG\0",8) || u32(data+8)!=1 || u32(data+12)!=RECORD_SIZE ||
       !u32(data+16) || u32(data+20)>4 || u32(data+24) || u32(data+28)!=checksum(data,28)) {errno=EINVAL;return -1;}
    memcpy(record,data,RECORD_SIZE);return 0;
}
static int remove_staging(SettingsStore *s,const char *name)
{
    char file[1200];path(s,name,file);
    int fd=secure_file(s,name,O_RDONLY);
    if(fd<0) return errno==ENOENT ? 0 : -1;
    close(fd);
    return unlink(file);
}
static int space(SettingsStore *s,int writing)
{
    uint64_t available=0;
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    /* AppContent reports only the /download0 mount; the migrated /data root
     * is measured with libkernel _fstatfs (app_paths). */
    if(strncmp(s->directory,APP_PATHS_LEGACY_ROOT,sizeof(APP_PATHS_LEGACY_ROOT)-1)) {
        if(app_paths_free_bytes_fd(s->directory_fd,&available)) return -1;
    } else
#endif
    if(settings_available_bytes(s->directory_fd,&available)) return -1;
    s->status.free_mib=available/(1024*1024)>UINT32_MAX ? UINT32_MAX : (uint32_t)(available/(1024*1024));
    if(writing && available<65536) {errno=ENOSPC;return -1;}
    return 0;
}
int settings_store_open(SettingsStore *s,const char *directory)
{
    memset(s,0,sizeof(*s));s->directory_fd=s->lock_fd=-1;
    if(!directory || directory[0]!='/' || strlen(directory)>=sizeof(s->directory)) {errno=EINVAL;return failure(s);}
    strcpy(s->directory,directory);snprintf(s->status.directory,sizeof(s->status.directory),"%s",directory);
    s->status.stage=1;
    if(mkdir(directory,0700) && errno!=EEXIST) return failure(s);
    struct stat after;
    s->status.stage=2;
    s->directory_fd=open(directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    if(s->directory_fd<0) return failure(s);
    s->status.stage=3;
    if(fstat(s->directory_fd,&after)) goto failed;
    s->status.owner=after.st_uid;s->status.effective_uid=geteuid();
    s->status.directory_mode=after.st_mode&0777;
    s->status.stage=4;
    int owner_ok=after.st_uid==geteuid();
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    /* This title's private download mount presents created objects as uid 0,
     * while the application runs with euid 1 (verified on firmware 13.60). */
    owner_ok|=after.st_uid==0 && app_paths_is_private_root(directory);
#endif
    if(!S_ISDIR(after.st_mode) || !owner_ok || (after.st_mode&0777)!=0700) {errno=EPERM;goto failed;}
    s->status.stage=8;
    if(space(s,0)) goto failed;
    s->status.stage=6;
    s->lock_fd=secure_file(s,"settings.lock",O_RDWR|O_CREAT);
    if(s->lock_fd<0) goto failed;
    s->status.stage=7;
    if(flock(s->lock_fd,LOCK_EX|LOCK_NB)) goto failed;
    s->status.stage=9;
    if(fsync(s->directory_fd)) goto failed;
    return settings_store_load(s);
failed:
    failure(s);settings_store_close(s);return -1;
}
int settings_store_load(SettingsStore *s)
{
    if(s->directory_fd<0 || s->lock_fd<0) {
        if(s->status.state==SETTINGS_ERROR) return -1;
        errno=EBADF;return failure(s);
    }
    s->status.stage=10;
    unsigned char record[RECORD_SIZE];
    int main=read_record(s,"settings.bin",record),backup=1,state=SETTINGS_LOADED;
    if(main==-2) return failure(s);
    if(main) {
        backup=read_record(s,"settings.bak",record);
        if(backup==-2) return failure(s);
        if(backup==0) state=SETTINGS_RECOVERED;
        else if(main==1 && backup==1) state=SETTINGS_DEFAULT;
        else {errno=EINVAL;return failure(s);}
    }
    if(remove_staging(s,"settings.tmp") || remove_staging(s,"settings.bak.tmp") || fsync(s->directory_fd) || space(s,0)) return failure(s);
    s->status.startup_tile=state==SETTINGS_DEFAULT ? 0 : u32(record+20);
    s->status.generation=state==SETTINGS_DEFAULT ? 0 : u32(record+16);
    s->status.file_mode=state==SETTINGS_DEFAULT ? 0 : 0600;
    s->status.state=state;s->status.error=0;++s->status.revision;return 0;
}
static int write_record(SettingsStore *s,const char *name,const unsigned char *record,size_t size)
{
    if(remove_staging(s,name)) return -1;
    int fd=secure_file(s,name,O_WRONLY|O_CREAT|O_EXCL);
    if(fd<0) return -1;
    size_t done=0;
    while(done<size) {
        ssize_t n=write(fd,record+done,size-done);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) {int e=n ? errno : EIO;close(fd);errno=e;return -1;}
        done+=(size_t)n;
    }
    int rc=fsync(fd),e=errno;
    if(close(fd) && !rc) return -1;
    errno=e;return rc;
}
static int promote(SettingsStore *s,const char *from,const char *to)
{
    char a[1200],b[1200];path(s,from,a);path(s,to,b);
    /* Never replace a link or foreign file, even within our namespace. */
    int fd=secure_file(s,to,O_RDONLY);
    if(fd>=0) close(fd);
    else if(errno!=ENOENT) return -1;
    return rename(a,b);
}
int settings_store_save(SettingsStore *s,unsigned tile,int interrupt)
{
    if(s->status.state==SETTINGS_ERROR) return -1;
    s->status.stage=11;
    if(s->directory_fd<0 || s->lock_fd<0 || tile>4) {errno=EINVAL;return failure(s);}
    if(s->status.generation==UINT32_MAX) {errno=EOVERFLOW;return failure(s);}
    if(space(s,1)) return failure(s);
    unsigned char next[RECORD_SIZE],old[RECORD_SIZE],verify[RECORD_SIZE];
    encode(next,tile,s->status.generation+1);
    checkpoint(1);
    if(write_record(s,"settings.tmp",next,interrupt ? 17 : RECORD_SIZE)) return failure(s);
    checkpoint(2);
    if(interrupt) {
        if(fsync(s->directory_fd)) return failure(s);
        s->status.state=SETTINGS_INTERRUPTED;s->status.error=0;++s->status.revision;return 0;
    }
    if(read_record(s,"settings.tmp",verify) || memcmp(next,verify,RECORD_SIZE)) {errno=EIO;return failure(s);}
    checkpoint(3);
    int existing=read_record(s,"settings.bin",old);
    if(existing==-2) return failure(s);
    if(existing==0) {
        if(write_record(s,"settings.bak.tmp",old,RECORD_SIZE) || read_record(s,"settings.bak.tmp",verify) || memcmp(old,verify,RECORD_SIZE)) return failure(s);
        checkpoint(4);
        if(promote(s,"settings.bak.tmp","settings.bak") || fsync(s->directory_fd)) return failure(s);
    } else if(existing!=1 && s->status.state!=SETTINGS_RECOVERED) return failure(s);
    checkpoint(5);
    if(promote(s,"settings.tmp","settings.bin")) return failure(s);
    checkpoint(6);
    if(fsync(s->directory_fd)) return failure(s);
    checkpoint(7);
    if(read_record(s,"settings.bin",verify) || memcmp(next,verify,RECORD_SIZE)) {errno=EIO;return failure(s);}
    s->status.state=SETTINGS_SAVED;s->status.startup_tile=tile;++s->status.generation;
    s->status.file_mode=0600;s->status.error=0;++s->status.revision;return 0;
}
void settings_store_close(SettingsStore *s)
{
    if(s->lock_fd>=0) close(s->lock_fd);
    if(s->directory_fd>=0) close(s->directory_fd);
    s->lock_fd=s->directory_fd=-1;
}

int settings_cdn_host(SettingsCdnHost *out,const char *host){
    SettingsCdnHost h={{0}};unsigned n=0,label=0;
    if(!out||!host)return -1;
    for(;n<sizeof(h.host)&&host[n];++n){
        char c=host[n];if(c>='A'&&c<='Z')c+='a'-'A';
        if(c=='.'){if(!label||h.host[n-1]=='-')return -1;label=0;}
        else if(++label>63||!((c>='a'&&c<='z')||(c>='0'&&c<='9')||(c=='-'&&label>1)))return -1;
        h.host[n]=c;
    }
    if(n==sizeof(h.host)||(n&&(!label||h.host[n-1]=='-')))return -1;
    *out=h;return 0;
}
int settings_cdn_decode(SettingsCdnHost *out,unsigned count,const void *data,unsigned size){
    if(!out||!data||count>3||size!=count*sizeof(*out))return -1;
    SettingsCdnHost parsed[3];const unsigned char *p=data;
    for(unsigned i=0;i<count;++i,p+=sizeof(*out))if(settings_cdn_host(&parsed[i],(const char *)p))return -1;
    memcpy(out,parsed,size);return 0;
}
