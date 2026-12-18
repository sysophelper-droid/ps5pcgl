/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(install): Discover and stage USB offline installers | Wykrywanie i instalacja pakietów offline z USB */
#include "offline_install.h"
#include "app_paths.h"
#include "gog_rules.h"
#include "memory_budget.h"
#include <dirent.h>
#include <pthread.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define OFFLINE_SOURCE_DIR "gameinstall"
#define OFFLINE_SCAN_ENTRIES 1024u
#define OFFLINE_CLEAN_LIMIT (INNO_TABLE_MAX*(INNO_PATH_DEPTH_MAX+1u))
#define OFFLINE_TEMP_TRIES 64u
#define OFFLINE_INI_MAX 65536u
static atomic_uint sequence;

static int stop(atomic_int *cancel){return cancel&&atomic_load(cancel);}
static int available(const StorageTarget *t){
    return storage_target_listable(t);
}
static int source_fs(const StorageTarget *t){
#ifdef DOWNLOAD_MANAGER_TEST
    if(t->fs==STORAGE_FS_POSIX&&getenv("DM_TEST_OFFLINE_USB"))return 1;
#endif
    return t->fs==STORAGE_FS_EXFAT;
}
static int setup_name(const char *n){
    size_t len=strlen(n);
    return len>10&&!strncasecmp(n,"setup_",6)&&!strcasecmp(n+len-4,".exe")&&!storage_name_component_check(n,len);
}
static int child_dir(int fd,const char *name,int create){
    if(create&&mkdirat(fd,name,0755)&&errno!=EEXIST)return -1;
    return openat(fd,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
}
static int drive_root(const StorageTarget *t){
    /* The GPU title's *at wrappers track directory paths only for openat/opendir, not open or dup. */
    int fd=openat(AT_FDCWD,t->mount,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return -1;
    struct stat st;if(fstat(fd,&st)||(t->dev&&t->dev!=(uint64_t)st.st_dev)){close(fd);errno=ENODEV;return -1;}
    return fd;
}
static int source_dir(const StorageTarget *t){
    int mount=drive_root(t);if(mount<0)return -1;
    int fd=child_dir(mount,OFFLINE_SOURCE_DIR,0);close(mount);return fd;
}
static void scan_dir(const StorageTarget *t,int fd,const char *prefix,unsigned *budget,atomic_int *cancel,OfflineCatalog *out){
    DIR *dir=fdopendir(fd);if(!dir){close(fd);return;}
    struct dirent *d;
    while(*budget&&out->count<OFFLINE_INSTALL_MAX&&!stop(cancel)&&(d=readdir(dir))){
        --*budget;const char *name=d->d_name;
        if(storage_name_component_check(name,strlen(name)))continue;
        struct stat st;if(fstatat(fd,name,&st,AT_SYMLINK_NOFOLLOW))continue;
        if(!*prefix&&S_ISDIR(st.st_mode)){int child=child_dir(fd,name,0);if(child>=0)scan_dir(t,child,name,budget,cancel,out);continue;}
        if(!S_ISREG(st.st_mode)||!setup_name(name))continue;
        OfflineSource *entry=&out->sources[out->count];memset(entry,0,sizeof(*entry));
        int n=snprintf(entry->relative,sizeof(entry->relative),"%s%s%s",prefix,*prefix?"/":"",name);
        if(n<0||(size_t)n>=sizeof(entry->relative))continue;
        entry->source=t->id;entry->dev=(uint64_t)st.st_dev;entry->ino=(uint64_t)st.st_ino;entry->size=(uint64_t)st.st_size;
        /* Full header pass (file and location tables, no data): the size for the target picker and table errors up front.
         * When it fails the light pass still gives the name and version. */
        InnoSetup *setup=NULL;entry->row.status=inno_open_at(fd,name,0,cancel,&setup);
        const InnoInfo *info=inno_info(setup);
        if(info){entry->row.sized=1;entry->row.bytes=info->bytes;entry->row.files=info->files;}
        else if(entry->row.status!=INNO_CANCELLED&&!stop(cancel)){(void)inno_open_at(fd,name,1,cancel,&setup);info=inno_info(setup);}
        if(info){memcpy(entry->row.name,info->name,sizeof(entry->row.name));memcpy(entry->row.version,info->version,sizeof(entry->row.version));}
        inno_close(setup);if(!entry->row.name[0])snprintf(entry->row.name,sizeof(entry->row.name),"%s",name);
        ++out->count;
    }
    closedir(dir);
}
static int order(const void *va,const void *vb){
    const OfflineSource *a=va,*b=vb;int by_name=storage_name_compare_fold(a->row.name,b->row.name);
    if(by_name)return by_name;
    if(a->source!=b->source)return a->source<b->source?-1:1;
    return strcmp(a->relative,b->relative);
}
void offline_scan(const StorageTargetList *targets,atomic_int *cancel,OfflineCatalog *out){
    memset(out,0,sizeof(*out));
    for(unsigned i=0;i<targets->count&&i<STORAGE_TARGET_MAX&&!stop(cancel);++i){
        const StorageTarget *t=&targets->targets[i];if(t->kind!=STORAGE_KIND_USB||!available(t)||!source_fs(t))continue;
        int fd=source_dir(t);unsigned budget=OFFLINE_SCAN_ENTRIES;if(fd>=0)scan_dir(t,fd,"",&budget,cancel,out);
    }
    qsort(out->sources,out->count,sizeof(*out->sources),order);
}
static int remove_tree(int root,const char *name,unsigned depth,unsigned *budget){
    int fd=child_dir(root,name,0);if(fd<0)return -1;
    DIR *d=fdopendir(fd);if(!d){close(fd);return -1;}int rc=0;struct dirent *item;
    while(!rc&&(item=readdir(d))){
        const char *leaf=item->d_name;if(!strcmp(leaf,".")||!strcmp(leaf,".."))continue;
        struct stat st;
        if(!*budget||fstatat(fd,leaf,&st,AT_SYMLINK_NOFOLLOW)){rc=-1;break;}
        --*budget;
        rc=S_ISDIR(st.st_mode)?depth<INNO_PATH_DEPTH_MAX?remove_tree(fd,leaf,depth+1,budget):-1:unlinkat(fd,leaf,0);
    }
    closedir(d);return rc?rc:unlinkat(root,name,AT_REMOVEDIR);
}
/* Our hidden staging folders (".offline-" + 8 hex digits) left by a pulled drive or a power cut. */
static pthread_mutex_t staging_lock=PTHREAD_MUTEX_INITIALIZER;
static unsigned staging_live;
static int staging_name(const char *n){
    return !strncmp(n,".offline-",9)&&strlen(n)==17&&strspn(n+9,"0123456789abcdef")==8;
}
static unsigned sweep_staging(const StorageTarget *t){
    int mount=drive_root(t);if(mount<0)return 0;
    int app=child_dir(mount,APP_PATHS_NAME,0);close(mount);if(app<0)return 0;
    int games=child_dir(app,"games",0);close(app);if(games<0)return 0;
    int fd=child_dir(games,".",0);DIR *d=fd>=0?fdopendir(fd):NULL;if(!d){if(fd>=0)close(fd);close(games);return 0;}
    char found[8][18];unsigned count=0,removed=0,visited=0;struct dirent *item;
    while(count<8&&visited++<OFFLINE_SCAN_ENTRIES&&(item=readdir(d))){
        struct stat st;
        if(staging_name(item->d_name)&&!fstatat(games,item->d_name,&st,AT_SYMLINK_NOFOLLOW)&&S_ISDIR(st.st_mode))strcpy(found[count++],item->d_name);
    }
    closedir(d);
    for(unsigned i=0;i<count;++i){unsigned budget=OFFLINE_CLEAN_LIMIT;removed+=!remove_tree(games,found[i],0,&budget);}
    close(games);return removed;
}
static int unused_name(int games,const char *stem){
    int fd=openat(games,".",O_RDONLY|O_DIRECTORY);if(fd<0)return -1;
    DIR *d=fdopendir(fd);if(!d){close(fd);return -1;}
    struct dirent *item;int result=0;unsigned visited=0;
    for(;;){errno=0;item=readdir(d);if(!item){if(errno)result=-1;break;}
        if(++visited>INNO_TABLE_MAX){result=-1;break;}
        if(!storage_name_compare_fold(item->d_name,stem)){result=1;break;}}
    closedir(d);return result;
}
static int write_all(int fd,const char *p,size_t n){
    while(n){ssize_t k=write(fd,p,n);if(k<0&&errno==EINTR)continue;if(k<=0)return -1;p+=k;n-=(size_t)k;}
    return 0;
}
int offline_has_marker(int dir){
    int fd=openat(dir,OFFLINE_MARKER,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);if(fd<0)return 0;
    struct stat st;char tag[sizeof(OFFLINE_MARKER_MAGIC)-1];
    int ok=!fstat(fd,&st)&&S_ISREG(st.st_mode)&&read(fd,tag,sizeof(tag))==(ssize_t)sizeof(tag)&&
           !memcmp(tag,OFFLINE_MARKER_MAGIC,sizeof(tag));
    close(fd);return ok;
}
static int wine_path(char out[STORAGE_PATH_MAX],const char *path){
    int n=snprintf(out,STORAGE_PATH_MAX,"Z:%s",path);
    if(n<0||(unsigned)n>=STORAGE_PATH_MAX)return -1;
    for(char *p=out;*p;++p)if(*p=='/')*p='\\';
    return 0;
}
/* Fresh staging reproduces setIni after extraction. On move or copy the three original
 * values must all still match, including case, trailing slashes and drive list. */
static InnoResult write_aliases(int dir,const char *name,const char *old,const char *win){
    struct stat st;
    int fd=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return !old&&errno==ENOENT?INNO_OK:INNO_IO;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||st.st_size>OFFLINE_INI_MAX){close(fd);return INNO_FORMAT;}
    size_t n=strlen(win),previous=old?strlen(old):0;
    if(old&&n>previous&&3*(n-previous)>OFFLINE_INI_MAX-(size_t)st.st_size){close(fd);return INNO_LIMIT;}
    size_t size=(size_t)st.st_size,used=0;char *ini=memory_alloc(size+1);
    if(!ini){close(fd);return INNO_MEMORY;}
    while(used<size){
        ssize_t n=read(fd,ini+used,size-used);if(n<0&&errno==EINTR)continue;if(n<=0)break;used+=(size_t)n;
    }
    close(fd);ini[used]=0;
    if(used!=size||memchr(ini,0,size)){memory_free(ini);return INNO_FORMAT;}
    const char *temp=".ps5pcgl-offline-ini";struct stat leftover;
    if(!fstatat(dir,temp,&leftover,AT_SYMLINK_NOFOLLOW)){
        if(!S_ISREG(leftover.st_mode)||unlinkat(dir,temp,0)){memory_free(ini);return INNO_IO;}
    }else if(errno!=ENOENT){memory_free(ini);return INNO_IO;}
    fd=openat(dir,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,old?st.st_mode&0777:0644);
    if(fd<0){memory_free(ini);return INNO_IO;}
    static const char *const keys[]={"HD0:=","CD1:=","CD2:="},*const suffix[]={"","\\Data\\","\\CD2\\;G:\\CD2\\"};
    int alias=0;InnoResult rc=INNO_OK;unsigned seen=0;
    for(char *line=ini;*line&&!rc;){
        char *end=line+strcspn(line,"\r\n"),*next=end+strspn(end,"\r\n");
        if(*line=='[')alias=end-line==7&&!strncasecmp(line,"[Alias]",7);
        unsigned i=0;while(i<3&&strncasecmp(line,keys[i],5))++i;
        if(alias&&i<3){
            size_t extra=strlen(suffix[i]);
            if(old&&((seen&(1u<<i))||(size_t)(end-line)!=5+previous+extra||
               memcmp(line+5,old,previous)||memcmp(line+5+previous,suffix[i],extra))){
                rc=INNO_FORMAT;break;
            }
            seen|=1u<<i;
            if(write_all(fd,line,5)||write_all(fd,win,n)||write_all(fd,suffix[i],extra)||write_all(fd,end,(size_t)(next-end)))rc=INNO_IO;
        }else if(write_all(fd,line,(size_t)(next-line)))rc=INNO_IO;
        line=next;
    }
    memory_free(ini);if(close(fd))rc=INNO_IO;
    if(!rc&&old){
        struct stat now;
        if(seen!=7)rc=INNO_FORMAT;
        else if(fstatat(dir,name,&now,AT_SYMLINK_NOFOLLOW)||!S_ISREG(now.st_mode)||now.st_dev!=st.st_dev||
                now.st_ino!=st.st_ino||now.st_size!=st.st_size||now.st_mtime!=st.st_mtime)rc=INNO_IO;
    }
    if(!rc&&seen==7){
        if(!renameat(dir,temp,dir,name))return INNO_OK;
        rc=INNO_IO;
    }
    if(unlinkat(dir,temp,0))return INNO_IO;
    return rc;
}
static InnoResult gog_aliases(int dir,const char *old,const char *dest){
    for(size_t i=0;i<sizeof(gog_rules)/sizeof(*gog_rules);++i){
        const GogRule *r=&gog_rules[i];if(r->rule!=GOG_RULE_ALIASES)continue;
        char info[40];struct stat st;
        snprintf(info,sizeof(info),"goggame-%llu.info",(unsigned long long)r->product);
        if(fstatat(dir,info,&st,AT_SYMLINK_NOFOLLOW)){if(errno==ENOENT)continue;return INNO_IO;}
        if(!S_ISREG(st.st_mode))return INNO_FORMAT;
        if(fstatat(dir,r->executable,&st,AT_SYMLINK_NOFOLLOW)||!S_ISREG(st.st_mode))continue;
        if(old&&!offline_has_marker(dir))return INNO_FORMAT;
        char from[STORAGE_PATH_MAX],to[STORAGE_PATH_MAX];
        if(wine_path(to,dest)||(old&&wine_path(from,old)))return INNO_PATH;
        return write_aliases(dir,r->ini,old?from:NULL,to);
    }
    return INNO_OK;
}
InnoResult offline_install_moved(const char *old,const char *dest){
    if(!old||!dest||*old!='/'||*dest!='/'||strnlen(old,STORAGE_PATH_MAX)>=STORAGE_PATH_MAX||
       strnlen(dest,STORAGE_PATH_MAX)>=STORAGE_PATH_MAX)return INNO_PATH;
    int dir=openat(AT_FDCWD,dest,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(dir<0)return INNO_IO;
    InnoResult rc=gog_aliases(dir,old,dest);close(dir);return rc;
}
static InnoResult installed_marker(int stage,const InnoInfo *info){
    int fd=openat(stage,OFFLINE_MARKER,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0644);if(fd<0)return INNO_IO;
    int rc=write_all(fd,OFFLINE_MARKER_MAGIC,sizeof(OFFLINE_MARKER_MAGIC)-1)||write_all(fd,info->name,strlen(info->name));
    if(close(fd))rc=-1;
    if(rc||!info->skipped_listed)return rc?INNO_IO:INNO_OK;
    fd=openat(stage,OFFLINE_SKIPPED_FILE,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0644);if(fd<0)return INNO_IO;
    for(unsigned i=0;i<info->skipped_listed&&!rc;++i){
        const char *path=info->skipped_paths[i];rc=write_all(fd,path,strlen(path))||write_all(fd,"\n",1);
    }
    if(close(fd))rc=-1;return rc?INNO_IO:INNO_OK;
}
static InnoResult stage_game(const StorageTarget *dst,const char *leaf,InnoSetup *setup,atomic_int *cancel,InnoProgress progress,void *ctx){
    char stem[STORAGE_PATH_MAX];size_t n=strlen(leaf)-4;memcpy(stem,leaf,n);stem[n]=0;
    if(storage_name_component_check(stem,n))return INNO_PATH;
    int mount=drive_root(dst);if(mount<0)return INNO_IO;
    int app=child_dir(mount,APP_PATHS_NAME,1);close(mount);if(app<0)return INNO_IO;
    int games=child_dir(app,"games",1);close(app);if(games<0)return INNO_IO;
    char temp[48];int stage=-1,created=0,taken=unused_name(games,stem);
    InnoResult rc=taken>0?INNO_EXISTS:taken<0?INNO_IO:INNO_OK;
    if(!rc){
        for(unsigned i=0;i<OFFLINE_TEMP_TRIES;++i){
            snprintf(temp,sizeof(temp),".offline-%08x",atomic_fetch_add(&sequence,1));
            if(!mkdirat(games,temp,0755)){created=1;stage=child_dir(games,temp,0);break;}if(errno!=EEXIST)break;
        }
        if(stage<0)rc=INNO_IO;
    }
    if(!rc)rc=inno_extract(setup,stage,cancel,progress,ctx);
    if(!rc){
        char path[STORAGE_PATH_MAX];int len=snprintf(path,sizeof(path),"%s/" APP_PATHS_NAME "/games/%s",dst->mount,stem);
        rc=len<0||(size_t)len>=sizeof(path)?INNO_PATH:gog_aliases(stage,NULL,path);
    }
    if(!rc)rc=installed_marker(stage,inno_info(setup));
    if(stage>=0)close(stage);
    if(!rc){
        taken=unused_name(games,stem);
        if(taken)rc=taken>0?INNO_EXISTS:INNO_IO;
        else if(stop(cancel))rc=INNO_CANCELLED;
        else if(renameat(games,temp,games,stem))rc=errno==ENOSPC?INNO_SPACE:errno==EEXIST||errno==ENOTEMPTY?INNO_EXISTS:INNO_IO;
    }
    if(rc&&created){unsigned budget=OFFLINE_CLEAN_LIMIT;(void)remove_tree(games,temp,0,&budget);}
    close(games);return rc;
}
static InnoResult install_one(const StorageTarget *src,StorageTarget dst,const OfflineSource *source,atomic_int *cancel,
                              InnoProgress progress,void *ctx,InnoInfo *report){
    if(storage_target_probe(&dst))return dst.status==STORAGE_STATUS_FULL?INNO_SPACE:INNO_IO;
    int dir=source_dir(src);if(dir<0)return INNO_IO;
    char path[STORAGE_PATH_MAX];strcpy(path,source->relative);char *leaf=strchr(path,'/');
    if(leaf){*leaf++=0;int sub=child_dir(dir,path,0);close(dir);dir=sub;}else leaf=path;
    if(dir<0)return INNO_IO;
    struct stat st;InnoSetup *setup=NULL;InnoResult rc=INNO_IO;
    if(setup_name(leaf)&&!fstatat(dir,leaf,&st,AT_SYMLINK_NOFOLLOW)&&S_ISREG(st.st_mode)&&
       source->dev==(uint64_t)st.st_dev&&source->ino==(uint64_t)st.st_ino&&source->size==(uint64_t)st.st_size)
        rc=inno_open_at(dir,leaf,0,cancel,&setup);
    close(dir);
    if(!rc&&!inno_source_matches(setup,source->dev,source->ino,source->size))rc=INNO_IO;
    if(!rc){
        const InnoInfo *info=inno_info(setup);if(report)*report=*info;
        uint64_t required=info->bytes+(uint64_t)dst.block_size*(info->files+1u);
        rc=required>storage_target_usable(&dst)?INNO_SPACE:stage_game(&dst,leaf,setup,cancel,progress,ctx);
    }
    inno_close(setup);return rc;
}
InnoResult offline_install_run(const StorageTargetList *targets,const OfflineSource *source,uint32_t target,
                               atomic_int *cancel,InnoProgress progress,void *ctx,InnoInfo *report){
    if(report)memset(report,0,sizeof(*report));
    if(!targets||!source||storage_relative_path_check(source->relative))return INNO_PATH;
    const StorageTarget *src=storage_targets_find(targets,source->source),*found=storage_targets_find(targets,target);
    if(!src||src->kind!=STORAGE_KIND_USB||!available(src)||!source_fs(src)||!found)return INNO_IO;
    /* Stale staging is swept before the free-space probe (it may hold the space this job needs), and only while no
     * other job of this process stages: the sweep and the count change under one lock. */
    pthread_mutex_lock(&staging_lock);if(!staging_live)(void)sweep_staging(found);++staging_live;pthread_mutex_unlock(&staging_lock);
    InnoResult rc=install_one(src,*found,source,cancel,progress,ctx,report);
    pthread_mutex_lock(&staging_lock);--staging_live;pthread_mutex_unlock(&staging_lock);
    return rc;
}
