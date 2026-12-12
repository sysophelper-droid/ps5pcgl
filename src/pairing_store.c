/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(storage): Pairing token store and durable logout intent (legacy service) | Magazyn tokenu parowania i trwała intencja wylogowania (dawny serwis) */
#include "pairing_store.h"
#include "settings_store.h"
#include "app_paths.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static int hex(const char *s) {if(strlen(s)!=64) return 0;for(unsigned i=0;i<64;++i) if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f'))) return 0;return 1;}
static int file(const char *directory,const char *name,int flags,unsigned owner)
{
    char path[1200];snprintf(path,sizeof(path),"%s/%s",directory,name);
    int fd=open(path,flags|O_NOFOLLOW,0600);if(fd<0) return -1;
    struct stat s;
    if(fstat(fd,&s)||!S_ISREG(s.st_mode)||(s.st_mode&0777)!=0600||s.st_uid!=owner||!settings_file_links_valid(directory,s.st_nlink)) {
        close(fd);errno=EPERM;return -1;
    }
    return fd;
}
static int directory_open(const char *directory,int *lock,unsigned *owner)
{
    *lock=-1;
    if(!directory||directory[0]!='/'||strlen(directory)>1000) {errno=EINVAL;return -1;}
    int fd=open(directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0) return -1;
    struct stat s;
    if(fstat(fd,&s)) {close(fd);return -1;}
    int allowed=s.st_uid==geteuid();
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    allowed|=s.st_uid==0&&app_paths_is_private_root(directory);
#endif
    if(!S_ISDIR(s.st_mode)||(s.st_mode&0777)!=0700||!allowed) {close(fd);errno=EPERM;return -1;}
    *owner=s.st_uid;*lock=file(directory,"pairing.lock",O_RDWR|O_CREAT,*owner);
    if(*lock<0||settings_lock_wait(*lock)) {if(*lock>=0) close(*lock);close(fd);*lock=-1;return -1;}
    return fd;
}
static int remove_file(const char *directory,const char *name,unsigned owner)
{
    int fd=file(directory,name,O_RDONLY,owner);
    if(fd<0) return errno==ENOENT?0:-1;
    close(fd);char path[1200];snprintf(path,sizeof(path),"%s/%s",directory,name);return unlink(path);
}
int pairing_load(const char *directory,const char *binding,char token[65])
{
    if(!binding||!hex(binding)) {errno=EINVAL;return -1;}
    int lock;unsigned owner;int dir=directory_open(directory,&lock,&owner);if(dir<0) return -1;
    int fd=file(directory,"pairing.bin",O_RDONLY,owner),rc=-1;unsigned char record[137];size_t used=0;
    if(fd<0) {rc=errno==ENOENT?1:-1;goto done;}
    while(used<sizeof(record)) {
        ssize_t n=read(fd,record+used,sizeof(record)-used);
        if(n<0&&errno==EINTR) continue;
        if(n<0) goto done;
        if(!n) break;
        used+=(size_t)n;
    }
    if(used!=136||memcmp(record,"PS5PAIR1",8)||memcmp(record+8,binding,64)) {errno=EINVAL;goto done;}
    char candidate[65];memcpy(candidate,record+72,64);candidate[64]=0;
    if(!hex(candidate)) {errno=EINVAL;goto done;}
    memcpy(token,candidate,65);memset(candidate,0,sizeof(candidate));rc=0;
done:
    {int error=errno;if(fd>=0) close(fd);close(lock);close(dir);memset(record,0,sizeof(record));errno=error;}return rc;
}
int pairing_save(const char *directory,const char *binding,const char token[65])
{
    if(!binding||!token||!hex(binding)||!hex(token)) {errno=EINVAL;return -1;}
    int lock;unsigned owner;int dir=directory_open(directory,&lock,&owner);if(dir<0) return -1;
    int rc=-1,fd=-1;char tmp[1200],dest[1200];unsigned char record[136];
    snprintf(tmp,sizeof(tmp),"%s/pairing.tmp",directory);snprintf(dest,sizeof(dest),"%s/pairing.bin",directory);
    // Existing credentials must not be silently replaced by this enrollment operation.
    fd=file(directory,"pairing.bin",O_RDONLY,owner);
    if(fd>=0) {errno=EEXIST;goto done;}if(errno!=ENOENT) goto done;
    if(remove_file(directory,"pairing.tmp",owner)) goto done;
    memcpy(record,"PS5PAIR1",8);memcpy(record+8,binding,64);memcpy(record+72,token,64);
    fd=file(directory,"pairing.tmp",O_WRONLY|O_CREAT|O_EXCL,owner);if(fd<0) goto done;
    size_t used=0;
    while(used<sizeof(record)) {ssize_t n=write(fd,record+used,sizeof(record)-used);if(n<0&&errno==EINTR) continue;if(n<=0) goto done;used+=(size_t)n;}
    if(fsync(fd)) goto done;
    close(fd);fd=-1;
    if(rename(tmp,dest)||fsync(dir)) goto done;
    rc=0;
done:
    {int error=errno;if(fd>=0) close(fd);close(lock);close(dir);memset(record,0,sizeof(record));errno=error;}return rc;
}
int pairing_clear(const char *directory)
{
    int lock;unsigned owner;int dir=directory_open(directory,&lock,&owner);if(dir<0) return -1;
    int rc=remove_file(directory,"pairing.bin",owner);
    if(!rc) rc=remove_file(directory,"pairing.tmp",owner);
    if(!rc) rc=fsync(dir);
    int error=errno;close(lock);close(dir);errno=error;return rc;
}

static int pending_locked(const char *directory,unsigned owner)
{
    int fd=file(directory,"logout.pending",O_RDONLY,owner);
    if(fd<0)return errno==ENOENT?0:-1;
    char value[9]={0};ssize_t n=read(fd,value,sizeof(value));int error=errno;close(fd);
    if(n!=8||memcmp(value,"PS5LOGO1",8)){errno=n<0?error:EINVAL;return -1;}return 1;
}
int pairing_logout_pending(const char *directory)
{
    int lock;unsigned owner;int dir=directory_open(directory,&lock,&owner);
    if(dir<0)return errno==ENOENT?0:-1;
    int result=pending_locked(directory,owner),error=errno;close(lock);close(dir);errno=error;return result;
}
int pairing_logout_begin(const char *directory)
{
    int lock;unsigned owner;int dir=directory_open(directory,&lock,&owner);if(dir<0)return -1;
    int rc=-1,fd=-1,pending=pending_locked(directory,owner);
    if(pending==1){rc=0;goto done;}
    if(pending<0){if(errno!=EINVAL||remove_file(directory,"logout.pending",owner))goto done;}
    fd=file(directory,"logout.pending",O_WRONLY|O_CREAT|O_EXCL,owner);if(fd<0)goto done;
    size_t used=0;
    while(used<8){ssize_t n=write(fd,&"PS5LOGO1"[used],8-used);if(n<0&&errno==EINTR)continue;if(n<=0)goto done;used+=(size_t)n;}
    if(fsync(fd)||fsync(dir))goto done;rc=0;
done:
    {int error=errno;if(fd>=0)close(fd);close(lock);close(dir);errno=error;}return rc;
}
int pairing_logout_finish(const char *directory)
{
    int lock;unsigned owner;int dir=directory_open(directory,&lock,&owner);if(dir<0)return -1;
    int rc=-1;if(pending_locked(directory,owner)<0)goto done;
    if(remove_file(directory,"pairing.bin",owner)||remove_file(directory,"pairing.tmp",owner)||fsync(dir))goto done;
    if(remove_file(directory,"logout.pending",owner)||fsync(dir))goto done;rc=0;
done:
    {int error=errno;close(lock);close(dir);errno=error;}return rc;
}
