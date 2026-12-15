/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(epic): Epic Online Services overlay download and freshness check | Pobieranie nakładki Epic Online Services i kontrola jej aktualności */
#include "epic_overlay.h"
#include "epic_install.h"
#include "install_store.h"
#include "memory_budget.h"
#include "app_paths.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#define PACKAGE 1u   /* names of the overlay's .ps5steam files (epic-manifest-1.bin, epic-journal-1.bin, ...) */
/* ".ps5steam/overlay-check": "<unix seconds of the last good check>\n". */
static uint64_t checked_at(const char *dir){
    char p[1024],t[32]={0};if(snprintf(p,sizeof(p),"%s/" INSTALL_META "/overlay-check",dir)>=(int)sizeof(p))return 0;
    int fd=open(p,O_RDONLY|O_NOFOLLOW);if(fd<0)return 0;ssize_t n=read(fd,t,sizeof(t)-1);close(fd);return n>0?strtoull(t,NULL,10):0;
}
static void mark_checked(const char *dir){
    char p[1024],t[32];if(snprintf(p,sizeof(p),"%s/" INSTALL_META "/overlay-check",dir)>=(int)sizeof(p))return;
    int n=snprintf(t,sizeof(t),"%llu\n",(unsigned long long)time(NULL));int fd=open(p,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0666);
    if(fd>=0){(void)!write(fd,t,(size_t)n);close(fd);}
}
int epic_overlay_ensure(const char *dir,const char *token,atomic_int *cancel){
    if(!dir||!*dir||!token||!*token)return -EPIC_INSTALL_E_ARGUMENT;
    char build[128],meta_dir[1024];int installed=epic_overlay_installed(dir,build,sizeof(build));
    uint64_t now=(uint64_t)time(NULL),last=checked_at(dir);
    if(installed&&last&&last<=now&&now-last<EPIC_OVERLAY_CHECK_S)return 0;
    if(snprintf(meta_dir,sizeof(meta_dir),"%s/" INSTALL_META,dir)>=(int)sizeof(meta_dir))return -EPIC_INSTALL_E_ARGUMENT;
    if((app_paths_mkdirs(dir,0777)&&errno!=EEXIST)||(app_paths_mkdirs(meta_dir,0777)&&errno!=EEXIST))return installed?1:-EPIC_INSTALL_E_IO;
    EpicAssets *assets=memory_calloc(1,sizeof(*assets));EpicManifest *target=memory_calloc(1,sizeof(*target)),*previous=memory_calloc(1,sizeof(*previous));
    int rc=EPIC_INSTALL_E_MEMORY,have_previous=0;
    if(!assets||!target||!previous)goto done;
    if((rc=epic_install_assets(token,EPIC_OVERLAY_NAMESPACE,EPIC_OVERLAY_CATALOG,EPIC_OVERLAY_APP,cancel,assets,NULL)))goto done;
    if(installed&&assets->build_version[0]&&!strcmp(assets->build_version,build)){mark_checked(dir);rc=0;goto done;}
    if((rc=epic_install_fetch_manifest(assets,EPIC_MANIFEST_MAX_BYTES,cancel,target,NULL)))goto done;
    have_previous=!epic_install_manifest_load(dir,PACKAGE,previous);
    EpicPackageSpec spec;memset(&spec,0,sizeof(spec));EpicPackageStats st;memset(&st,0,sizeof(st));
    spec.game_dir=dir;spec.package=PACKAGE;spec.target=target;spec.previous=have_previous?previous:NULL;spec.assets=assets;spec.workers=4;
    spec.buffer_budget=8u*1024u*1024u;spec.reserve=0;spec.cancel=cancel;
    if(!(rc=epic_install_package(&spec,&st))){(void)epic_install_commit_done(dir,PACKAGE);mark_checked(dir);}
    done:
    if(target)epic_manifest_free(target);
    if(have_previous)epic_stored_free(previous);
    if(assets)epic_assets_wipe(assets);
    memory_free(assets);memory_free(target);memory_free(previous);
    if(!rc)return epic_overlay_installed(dir,NULL,0)?0:-EPIC_INSTALL_E_DAMAGED;
    return epic_overlay_installed(dir,NULL,0)?1:-rc;
}
