/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(storage): Settings file platform checks: links, locks, free space | Kontrole platformy dla pliku ustawień: dowiązania, blokady, wolne miejsce */
#include "settings_store.h"
#include "app_paths.h"
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

int settings_file_links_valid(const char *directory,uint64_t links)
{
    if(links==1) return 1;
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    /* The title's PFS reports zero for named regular files on 13.60.
     * It does not provide a usable count; never accept reported multiple links.
     * Only the private roots (download0 or the migrated /data root) qualify. */
    return links==0 && app_paths_is_private_root(directory);
#else
    (void)directory;return 0;
#endif
}

int settings_lock_wait(int fd)
{
    /* Every open() is a separate flock owner, also between this app's worker
     * threads. Wait out another worker's short write instead of failing. */
    for(unsigned waited=0;;waited+=10) {
        if(!flock(fd,LOCK_EX|LOCK_NB)) return 0;
        if((errno!=EWOULDBLOCK&&errno!=EINTR)||waited>=SETTINGS_LOCK_WAIT_MS) return -1;
        usleep(10000);
    }
}

#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#include "diagnostics.h"
typedef int (*SpaceQuery)(const void *,uint64_t *);
typedef int (*ContentInit)(const void *,void *);
int sceAppContentDownloadDataGetAvailableSpaceKb(const void *,uint64_t *);
int sceAppContentInitialize(const void *,void *);
int sceSysmoduleLoadModule(uint16_t);
static int initialized;
static int module_attempted;
#ifdef SETTINGS_PLATFORM_TEST
static int missing_import;
void settings_test_missing_imports(int missing) { missing_import=missing; }
#endif
int settings_available_bytes(int fd,uint64_t *available)
{
    (void)fd;
    if(!module_attempted) {
        int (*volatile load)(uint16_t)=sceSysmoduleLoadModule;
        if(!load) {errno=ENOSYS;return -1;}
        module_attempted=1;int loaded=load(0xb4);diag_emit(DIAG_STORAGE_MODULE,loaded,0);
    }
    /* Load addresses through the function GOT, like other native imports.
     * Volatile locals retain the checks without external R_X86_64_64 data relocations. */
    SpaceQuery volatile imported_query=sceAppContentDownloadDataGetAvailableSpaceKb;
    ContentInit volatile imported_initialize=sceAppContentInitialize;
#ifdef SETTINGS_PLATFORM_TEST
    if(missing_import) imported_query=NULL;
#endif
    SpaceQuery query=imported_query;ContentInit initialize=imported_initialize;
    diag_emit(DIAG_STORAGE_IMPORTS,(query ? 1 : 0)|(initialize ? 2 : 0),0);
    if(!query || !initialize) {errno=ENOSYS;return -1;}
    /* AppContentMountPoint is a fixed 16-byte mount name; output is KiB. */
    const char mount[16]="/download0";uint64_t kb=UINT64_MAX;
    int rc=query(mount,&kb);
    diag_emit(DIAG_STORAGE_QUERY,0,rc);
    if(rc && initialize && !initialized) {
        /* Public AppContent initialization passes a zeroed reserved record,
         * not NULL. Firmware 13.60 rejects NULL with 0x80d90002. */
        _Alignas(16) unsigned char input[32]={0};
        _Alignas(16) unsigned char boot[4096]={0};
        initialized=1;int init=initialize(input,boot);diag_emit(DIAG_STORAGE_INITIALIZE,0,init);
        if(init) {errno=init;return -1;}
        kb=UINT64_MAX;rc=query(mount,&kb);diag_emit(DIAG_STORAGE_QUERY,1,rc);
    }
    if(rc || kb==UINT64_MAX || kb>UINT64_MAX/1024) {errno=rc ? rc : EOVERFLOW;return -1;}
    *available=kb*1024;return 0;
}
#else
#include <sys/mount.h>
int settings_available_bytes(int fd,uint64_t *available)
{
    struct statfs fs;memset(&fs,0,sizeof(fs));
    if(fstatfs(fd,&fs)) return -1;
    if(!fs.f_bsize || (int64_t)fs.f_bavail<0 || (uint64_t)fs.f_bavail>UINT64_MAX/(uint64_t)fs.f_bsize) {errno=EIO;return -1;}
    *available=(uint64_t)fs.f_bavail*(uint64_t)fs.f_bsize;return 0;
}
#endif
