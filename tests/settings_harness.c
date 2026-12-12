#include "settings_store.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <unistd.h>

static int armed;
void settings_test_checkpoint(int stage)
{
    armed=1;
    const char *crash=getenv("SETTINGS_CRASH");
    if(crash && atoi(crash)==stage) _exit(77);
}
ssize_t store_test_write(int fd,const void *buffer,size_t length)
{
    const char *crash=getenv("SETTINGS_CRASH"),*fault=getenv("SETTINGS_FAIL");
    if(armed && crash && !strcmp(crash,"write")) { (void)write(fd,buffer,11);_exit(77); }
    if(armed && fault && !strcmp(fault,"write")) {errno=ENOSPC;return -1;}
    if(armed && fault && !strcmp(fault,"short") && length>3) length=3;
    return write(fd,buffer,length);
}
int store_test_fsync(int fd)
{
    const char *fault=getenv("SETTINGS_FAIL");
    if(armed && fault && !strcmp(fault,"fsync")) {errno=EIO;return -1;}
    return fsync(fd);
}
int store_test_rename(const char *from,const char *to)
{
    const char *fault=getenv("SETTINGS_FAIL");
    if(armed && fault && !strcmp(fault,"rename")) {errno=EIO;return -1;}
    return rename(from,to);
}
int store_test_fstatfs(int fd,struct statfs *fs)
{
    const char *fault=getenv("SETTINGS_FAIL");
    int rc=fstatfs(fd,fs);
    if(!rc && fault && !strcmp(fault,"space")) fs->f_bavail=0;
    return rc;
}
int main(int argc,char **argv)
{
    if(argc<3) return 2;
    SettingsStore store;int rc=settings_store_open(&store,argv[1]);
    if(!rc && !strcmp(argv[2],"hold")) {puts("locked");fflush(stdout);pause();}
    if(!rc && strcmp(argv[2],"load")) rc=settings_store_save(&store,argc>3 ? (unsigned)atoi(argv[3]) : 0,!strcmp(argv[2],"interrupt"));
    SettingsStatus s=store.status;
    printf("{\"state\":%d,\"error\":%d,\"tile\":%u,\"generation\":%u,\"free_mib\":%u,\"directory_mode\":%u,\"file_mode\":%u}\n",
           s.state,s.error,s.startup_tile,s.generation,s.free_mib,s.directory_mode,s.file_mode);
    settings_store_close(&store);return rc ? 1 : 0;
}
