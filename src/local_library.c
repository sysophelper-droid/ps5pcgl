/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(local): Local games worker thread and library snapshot | Wątek gier lokalnych i migawka biblioteki */
/* "Lokalne" worker thread and snapshot (local_library.h, docs/LOCAL_GAMES.md section 4). */
#include "local_library.h"
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#include "build_info.h"
#include "lan_fs.h"
#endif
#include "diagnostics.h"
#include "local_manage.h"
#include "memory_budget.h"
#include "provider.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

struct LocalLibrary {
    pthread_t thread;pthread_mutex_t lock;pthread_cond_t cond;int started,stop,rescan;
    atomic_int cancelled;LocalAttach attach;void *ctx;unsigned tick_ms;
    char private_root[STORAGE_PATH_MAX],local_dir[STORAGE_PATH_MAX];
    LocalRegistry registry;StorageTargetList targets;   /* worker only */
    LocalGameTable table;LocalStatus status;            /* lock */
    int republish;                                      /* lock: metadata changed, publish the library part again */
    /* Stage 2: local-meta.bin (meta_lock, taken before lock) and one registry rekey for the worker (lock). */
    pthread_mutex_t meta_lock;LocalMeta meta;
    int rekey_state;char rekey_old[LOCAL_KEY_MAX],rekey_new[LOCAL_KEY_MAX];   /* 0 none, 1 asked */
};
/* The metadata in effect for one scanned game (docs/LOCAL_GAMES.md section 11): "Usuń dopasowanie" > the player's pick >
 * steam_appid.txt > automatic search; the name: the player's > the matched store name > the folder's. */
static void effective(LocalGame *g,const LocalMetaEntry *e){
    const char *steam_name="";g->steam_appid=0;g->match=LOCAL_MATCH_NONE;g->renamed=0;g->no_match=0;
    if(e&&(e->flags&LOCAL_META_NO_MATCH))g->no_match=1;
    else if(e&&e->source==LOCAL_MATCH_MANUAL){g->steam_appid=e->appid;g->match=LOCAL_MATCH_MANUAL;steam_name=e->steam_name;}
    else if(g->file_appid){g->steam_appid=g->file_appid;g->match=LOCAL_MATCH_FILE;if(e&&e->source==LOCAL_MATCH_FILE&&e->appid==g->file_appid)steam_name=e->steam_name;}
    else if(e&&e->source==LOCAL_MATCH_AUTO){g->steam_appid=e->appid;g->match=LOCAL_MATCH_AUTO;steam_name=e->steam_name;}
    const char *name=e&&e->name[0]?e->name:g->steam_appid&&steam_name[0]?steam_name:g->folder;g->renamed=e&&e->name[0];
    if(name!=g->name)memmove(g->name,name,strlen(name)+1);
}
/* meta_lock held; the table under lock when it is the published one. */
static void apply_table(LocalLibrary *l,LocalGameTable *t){for(uint32_t i=0;i<t->count;++i)effective(&t->games[i],local_meta_find(&l->meta,t->games[i].key));}
static void apply_published(LocalLibrary *l){
    pthread_mutex_lock(&l->lock);apply_table(l,&l->table);l->republish=1;++l->status.revision;pthread_cond_broadcast(&l->cond);pthread_mutex_unlock(&l->lock);}
static _Atomic(LocalLibrary *) active;
LocalLibrary *local_library_active(void){return atomic_load(&active);}

static int publish(LocalLibrary *l){
    if(!l->attach)return 0;
    pthread_mutex_lock(&l->lock);ContractApp *apps=NULL;uint32_t n=0;int rc=local_games_to_apps(&l->table,&apps,&n);pthread_mutex_unlock(&l->lock);
    if(rc)return -1;
    return l->attach(l->ctx,PROVIDER_LOCAL,apps,n);
}
static void scan(LocalLibrary *l,int reason){
    diag_emit(DIAG_LOCAL_SCAN,1,reason);
    pthread_mutex_lock(&l->lock);l->status.scanning=1;pthread_mutex_unlock(&l->lock);
    LocalGameTable t;int rc=local_games_scan(&l->targets,l->local_dir[0]?l->local_dir:NULL,&l->registry,&l->cancelled,&t),e=errno;
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    if(PS5PCGL_LOG_HOST[0]&&reason!=2)
        lan_fs_diagnose(&l->cancelled,&l->targets,l->local_dir[0]?l->private_root:"");
#endif
    uint32_t usb=0;for(uint32_t i=0;i<l->targets.count&&i<STORAGE_TARGET_MAX;++i){const StorageTarget *x=&l->targets.targets[i];
        usb+=storage_kind_drive(x->kind)&&storage_target_listable(x);}
    if(!rc){pthread_mutex_lock(&l->meta_lock);apply_table(l,&t);pthread_mutex_unlock(&l->meta_lock);}
    pthread_mutex_lock(&l->lock);l->status.scanning=0;
    if(!rc){LocalGameTable old=l->table;t.generation=l->targets.generation;l->table=t;
        l->status.games=t.count;l->status.no_exe=t.stats.no_exe;l->status.unsupported=t.stats.unsupported;l->status.roots_usb=usb;
        l->status.last_scan_utc=(uint64_t)time(NULL);l->status.ready=1;l->status.last_error=0;++l->status.revision;
        pthread_mutex_unlock(&l->lock);local_games_table_free(&old);}
    else{l->status.last_error=e;pthread_mutex_unlock(&l->lock);}
}
static void *worker(void *arg){
    LocalLibrary *l=arg;uint32_t seen=0;int first=1,attach_pending=0;
    for(;;){
        pthread_mutex_lock(&l->lock);int stop=l->stop,rescan=l->rescan,republish=l->republish,rekey=l->rekey_state==1;l->rescan=0;l->republish=0;
        char from[LOCAL_KEY_MAX],to[LOCAL_KEY_MAX];if(rekey){memcpy(from,l->rekey_old,sizeof(from));memcpy(to,l->rekey_new,sizeof(to));}
        pthread_mutex_unlock(&l->lock);
        /* A moved game keeps its number (registry: worker only), before the scan that sees it in its new place - also when
         * the app is closing right after the move (the number must not be lost). */
        if(rekey){int rc=local_registry_rekey(&l->registry,from,to);if(!rc)rc=local_registry_save(&l->registry);diag_emit(DIAG_LOCAL_SCAN,17,rc?errno:0);
            pthread_mutex_lock(&l->lock);l->rekey_state=0;pthread_cond_broadcast(&l->cond);pthread_mutex_unlock(&l->lock);rescan=1;}
        if(stop)break;
        if(first&&l->local_dir[0])(void)local_manage_cleanup(l->local_dir);   /* copies/removals cut short by a power loss */
        if(republish)attach_pending=1;
        /* Presence only (stat/statfs): the write probe of storage_targets_refresh stays with the download manager. */
        storage_targets_presence(&l->targets);
        if(first||rescan||l->targets.generation!=seen){
            scan(l,first?1:rescan?3:2);seen=l->targets.generation;first=0;attach_pending=1;}
        if(attach_pending&&!atomic_load(&l->cancelled)){
            if(!publish(l))attach_pending=0;
            else{int e=errno;diag_emit(DIAG_LOCAL_SCAN,12,e);if(e!=EAGAIN)attach_pending=0;
                pthread_mutex_lock(&l->lock);l->status.last_error=e;pthread_mutex_unlock(&l->lock);}}
        pthread_mutex_lock(&l->lock);
        if(!l->stop&&!l->rescan&&!l->republish&&l->rekey_state!=1){struct timeval now;gettimeofday(&now,NULL);struct timespec until;
            uint64_t ns=(uint64_t)now.tv_usec*1000u+(uint64_t)(l->tick_ms%1000u)*1000000u;
            until.tv_sec=now.tv_sec+(time_t)(l->tick_ms/1000u)+(time_t)(ns/1000000000u);until.tv_nsec=(long)(ns%1000000000u);
            pthread_cond_timedwait(&l->cond,&l->lock,&until);}
        pthread_mutex_unlock(&l->lock);
    }
    return NULL;
}
LocalLibrary *local_library_create(const char *private_root,const char *local_dir,LocalAttach attach,void *ctx,unsigned tick_ms){
    if((private_root&&strlen(private_root)>=STORAGE_PATH_MAX)||(local_dir&&strlen(local_dir)>=STORAGE_PATH_MAX)){errno=EINVAL;return NULL;}
    LocalLibrary *l=memory_calloc(1,sizeof(*l));if(!l){errno=ENOMEM;return NULL;}
    if(private_root)memcpy(l->private_root,private_root,strlen(private_root)+1);
    if(local_dir){memcpy(l->local_dir,local_dir,strlen(local_dir)+1);
        if(mkdir(local_dir,0777)==0)(void)chmod(local_dir,0777);}   /* FTP copies games there */
    l->attach=attach;l->ctx=ctx;l->tick_ms=tick_ms?tick_ms:5000u;
    if(local_registry_load(&l->registry,private_root)){memory_free(l);return NULL;}
    if(local_meta_load(&l->meta,private_root)){local_registry_free(&l->registry);memory_free(l);return NULL;}
    (void)provider_register(provider_local_ops());
    if(pthread_mutex_init(&l->meta_lock,NULL)){local_meta_free(&l->meta);local_registry_free(&l->registry);memory_free(l);return NULL;}
    if(pthread_mutex_init(&l->lock,NULL)){pthread_mutex_destroy(&l->meta_lock);local_meta_free(&l->meta);local_registry_free(&l->registry);memory_free(l);return NULL;}
    if(pthread_cond_init(&l->cond,NULL)){pthread_mutex_destroy(&l->lock);pthread_mutex_destroy(&l->meta_lock);local_meta_free(&l->meta);local_registry_free(&l->registry);memory_free(l);return NULL;}
    pthread_attr_t a;int rc=pthread_attr_init(&a);
    if(!rc){rc=pthread_attr_setstacksize(&a,256*1024);if(!rc)rc=pthread_create(&l->thread,&a,worker,l);pthread_attr_destroy(&a);}
    if(rc){pthread_cond_destroy(&l->cond);pthread_mutex_destroy(&l->lock);pthread_mutex_destroy(&l->meta_lock);local_meta_free(&l->meta);local_registry_free(&l->registry);memory_free(l);errno=rc;return NULL;}
    l->started=1;atomic_store(&active,l);return l;
}
void local_library_destroy(LocalLibrary *l){
    if(!l)return;LocalLibrary *expected=l;atomic_compare_exchange_strong(&active,&expected,NULL);
    atomic_store(&l->cancelled,1);pthread_mutex_lock(&l->lock);l->stop=1;pthread_cond_broadcast(&l->cond);pthread_mutex_unlock(&l->lock);
    if(l->started)pthread_join(l->thread,NULL);
    local_games_table_free(&l->table);local_registry_free(&l->registry);local_meta_free(&l->meta);
    pthread_cond_destroy(&l->cond);pthread_mutex_destroy(&l->lock);pthread_mutex_destroy(&l->meta_lock);memory_free(l);
}
int local_library_locate(LocalLibrary *l,uint32_t id,char *dir,size_t capacity){
    if(!l||!dir||!capacity||GAME_ID_PROVIDER(id)!=PROVIDER_LOCAL)return 1;
    dir[0]=0;pthread_mutex_lock(&l->lock);const LocalGame *g=local_games_find(&l->table,id);int rc=1;
    uint64_t dev=0;if(g){size_t n=strlen(g->dir);if(n<capacity){memcpy(dir,g->dir,n+1);dev=g->dev;rc=0;}}
    pthread_mutex_unlock(&l->lock);
    /* The folder of the scan, not a namesake on another drive swapped into the same slot since. */
    if(!rc){struct stat st;if(stat(dir,&st)||!S_ISDIR(st.st_mode)||(dev&&(uint64_t)st.st_dev!=dev)){dir[0]=0;rc=3;}}
    return rc;
}
int local_library_info(LocalLibrary *l,uint32_t id,LocalGame *out){
    if(!l||!out){errno=EINVAL;return -1;}pthread_mutex_lock(&l->lock);const LocalGame *g=local_games_find(&l->table,id);
    if(g)*out=*g;pthread_mutex_unlock(&l->lock);if(!g){errno=ENOENT;return -1;}return 0;
}
unsigned local_library_scan_entries(LocalLibrary *l,InstallScanEntry *out,unsigned capacity){
    if(!l||!out)return 0;unsigned n=0;pthread_mutex_lock(&l->lock);
    for(uint32_t i=0;i<l->table.count&&n<capacity;++i){const LocalGame *g=&l->table.games[i];InstallScanEntry *e=&out[n++];memset(e,0,sizeof(*e));
        e->appid=g->id;e->target_id=g->target_id;e->state=INSTALL_INSTALLED;e->record=0;e->size_on_disk=g->size_complete?g->size_bytes:0;}
    pthread_mutex_unlock(&l->lock);return n;
}
unsigned local_library_ids(LocalLibrary *l,uint32_t *ids,unsigned capacity){
    if(!l||!ids)return 0;unsigned n=0;pthread_mutex_lock(&l->lock);
    for(uint32_t i=0;i<l->table.count&&n<capacity;++i)ids[n++]=l->table.games[i].id;pthread_mutex_unlock(&l->lock);return n;
}
int local_library_command(LocalLibrary *l,int command){
    if(!l||command!=LOCAL_CMD_RESCAN){errno=EINVAL;return -1;}
    pthread_mutex_lock(&l->lock);l->rescan=1;pthread_cond_broadcast(&l->cond);pthread_mutex_unlock(&l->lock);return 0;
}
void local_library_status(LocalLibrary *l,LocalStatus *out){
    if(!out)return;memset(out,0,sizeof(*out));if(!l)return;pthread_mutex_lock(&l->lock);*out=l->status;pthread_mutex_unlock(&l->lock);
}
static int ext_cover(const char *n){
    static const char *const names[]={"cover.jpg","cover.jpeg","cover.png"};
    for(size_t i=0;i<sizeof(names)/sizeof(names[0]);++i)if(!strcasecmp(n,names[i]))return 1;return 0;}
int local_library_cover(LocalLibrary *l,uint32_t id,unsigned char **body,size_t *size){
    if(!body||!size){errno=EINVAL;return -1;}*body=NULL;*size=0;
    char dir[STORAGE_PATH_MAX];if(local_library_locate(l,id,dir,sizeof(dir)))return 1;
    DIR *d=opendir(dir);if(!d)return 1;struct dirent *e;char name[256]="";
    while((e=readdir(d)))if(ext_cover(e->d_name)&&(!name[0]||strcmp(e->d_name,name)<0))snprintf(name,sizeof(name),"%s",e->d_name);
    closedir(d);if(!name[0])return 1;
    char path[STORAGE_PATH_MAX+260];snprintf(path,sizeof(path),"%s/%s",dir,name);
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return 1;struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||(uint64_t)st.st_size>LOCAL_COVER_MAX){close(fd);return 1;}
    size_t n=(size_t)st.st_size,at=0;unsigned char *b=memory_alloc(n);if(!b){close(fd);errno=ENOMEM;return -1;}
    while(at<n){ssize_t r=read(fd,b+at,n-at);if(r<0&&errno==EINTR)continue;if(r<=0)break;at+=(size_t)r;}
    close(fd);if(at!=n){memory_free(b);return 1;}*body=b;*size=n;return 0;
}

/* ---------------- stage 2: metadata and management (docs/LOCAL_GAMES.md section 11) ---------------- */
int local_library_meta_info(LocalLibrary *l,uint32_t id,LocalMetaInfo *out){
    if(!l||!out){errno=EINVAL;return -1;}memset(out,0,sizeof(*out));pthread_mutex_lock(&l->lock);const LocalGame *g=local_games_find(&l->table,id);
    if(g){out->id=g->id;out->steam_appid=g->steam_appid;out->file_appid=g->file_appid;out->match=g->match;out->renamed=g->renamed;out->no_match=g->no_match;
        out->root_kind=g->root_kind;out->target_id=g->target_id;memcpy(out->name,g->name,sizeof(out->name));memcpy(out->folder,g->folder,sizeof(out->folder));}
    pthread_mutex_unlock(&l->lock);if(!g){errno=ENOENT;return -1;}return 0;
}
uint32_t local_library_steam_appid(LocalLibrary *l,uint32_t id){
    if(!l)return 0;pthread_mutex_lock(&l->lock);const LocalGame *g=local_games_find(&l->table,id);uint32_t a=g?g->steam_appid:0;pthread_mutex_unlock(&l->lock);return a;}
static int key_of(LocalLibrary *l,uint32_t id,char key[LOCAL_KEY_MAX]){
    pthread_mutex_lock(&l->lock);const LocalGame *g=local_games_find(&l->table,id);if(g)memcpy(key,g->key,LOCAL_KEY_MAX);pthread_mutex_unlock(&l->lock);
    if(!g){errno=ENOENT;return -1;}return 0;}
static uint64_t utc_now(void){time_t t=time(NULL);return t>0?(uint64_t)t:1;}
/* meta_lock held: save, then the table in effect. */
static int meta_commit(LocalLibrary *l){int rc=local_meta_save(&l->meta),e=errno;apply_published(l);errno=e;return rc;}
int local_library_rename(LocalLibrary *l,uint32_t id,const char *name){
    if(!l||!name){errno=EINVAL;return -1;}char key[LOCAL_KEY_MAX],clean[LOCAL_NAME_MAX+1]="";if(key_of(l,id,key))return -1;
    if(name[0]){local_games_clean_name(name,clean,sizeof(clean));if(!strcmp(clean,"?")&&strcmp(name,"?"))clean[0]=0;}
    pthread_mutex_lock(&l->meta_lock);LocalMetaEntry *e=clean[0]?local_meta_get(&l->meta,key,utc_now()):local_meta_find(&l->meta,key);int rc=0;
    if(!e&&clean[0])rc=-1;
    else if(e){memset(e->name,0,sizeof(e->name));memcpy(e->name,clean,strlen(clean)+1);e->updated_utc=utc_now();l->meta.dirty=1;rc=meta_commit(l);}
    int er=errno;pthread_mutex_unlock(&l->meta_lock);errno=er;return rc;
}
int local_library_set_match(LocalLibrary *l,uint32_t id,uint32_t appid,const char *steam_name){
    if(!l||appid>GAME_ID_LOCAL_MAX){errno=EINVAL;return -1;}char key[LOCAL_KEY_MAX];if(key_of(l,id,key))return -1;
    pthread_mutex_lock(&l->meta_lock);LocalMetaEntry *e=local_meta_get(&l->meta,key,utc_now());int rc=-1;
    if(e){memset(e->steam_name,0,sizeof(e->steam_name));
        if(appid){e->appid=appid;e->source=LOCAL_MATCH_MANUAL;e->flags&=(uint8_t)~LOCAL_META_NO_MATCH;if(steam_name)local_games_clean_name(steam_name,e->steam_name,sizeof(e->steam_name));}
        else{e->appid=0;e->source=LOCAL_MATCH_NONE;e->flags|=LOCAL_META_NO_MATCH;memset(e->name,0,sizeof(e->name));}
        e->checked_utc=0;e->updated_utc=utc_now();l->meta.dirty=1;rc=meta_commit(l);}
    int er=errno;pthread_mutex_unlock(&l->meta_lock);errno=er;return rc;
}
int local_library_lookup_next(LocalLibrary *l,uint32_t after_id,uint64_t now,LocalLookup *out){
    if(!l||!out)return 0;memset(out,0,sizeof(*out));int found=0;
    pthread_mutex_lock(&l->meta_lock);pthread_mutex_lock(&l->lock);
    for(uint32_t i=0;i<l->table.count&&!found;++i){const LocalGame *g=&l->table.games[i];if(g->id<=after_id||g->no_match)continue;
        const LocalMetaEntry *e=local_meta_find(&l->meta,g->key);
        if(e&&(e->source==LOCAL_MATCH_MANUAL||(e->flags&LOCAL_META_NO_MATCH)))continue;
        int due=!e||!e->checked_utc||now<e->checked_utc||now-e->checked_utc>=LOCAL_META_RETRY_S;
        if(g->file_appid){
            if(e&&e->source==LOCAL_MATCH_FILE&&e->appid==g->file_appid&&e->steam_name[0])continue;
            if(e&&e->appid!=g->file_appid)due=1;   /* the file names another AppID than the one asked about */
            if(!due)continue;out->kind=LOCAL_LOOKUP_NAME;out->appid=g->file_appid;}
        else{if(e&&e->source==LOCAL_MATCH_AUTO)continue;if(!due)continue;out->kind=LOCAL_LOOKUP_SEARCH;}
        out->id=g->id;memcpy(out->folder,g->folder,sizeof(out->folder));memcpy(out->key,g->key,sizeof(out->key));found=1;}
    pthread_mutex_unlock(&l->lock);pthread_mutex_unlock(&l->meta_lock);return found;
}
int local_library_lookup_done(LocalLibrary *l,const LocalLookup *job,uint32_t appid,const char *steam_name,uint64_t now){
    if(!l||!job||appid>GAME_ID_LOCAL_MAX){errno=EINVAL;return -1;}
    char key[LOCAL_KEY_MAX];if(key_of(l,job->id,key)||storage_name_compare_fold(key,job->key))return 0;   /* gone or another folder */
    pthread_mutex_lock(&l->meta_lock);LocalMetaEntry *e=local_meta_get(&l->meta,key,now);int rc=-1;
    if(e&&(e->source==LOCAL_MATCH_MANUAL||(e->flags&LOCAL_META_NO_MATCH)))rc=0;   /* the player decided meanwhile */
    else if(e){
        if(appid){e->appid=appid;e->source=job->kind==LOCAL_LOOKUP_NAME?LOCAL_MATCH_FILE:LOCAL_MATCH_AUTO;memset(e->steam_name,0,sizeof(e->steam_name));
            if(steam_name)local_games_clean_name(steam_name,e->steam_name,sizeof(e->steam_name));e->checked_utc=0;}
        else{if(job->kind==LOCAL_LOOKUP_NAME){e->appid=job->appid;e->source=LOCAL_MATCH_FILE;memset(e->steam_name,0,sizeof(e->steam_name));}e->checked_utc=now?now:1;}
        e->updated_utc=now;l->meta.dirty=1;rc=meta_commit(l);}
    int er=errno;pthread_mutex_unlock(&l->meta_lock);errno=er;return rc;
}
int local_library_source(LocalLibrary *l,uint32_t id,char *dir,size_t capacity,uint32_t *target_id,int *root_kind){
    int rc=local_library_locate(l,id,dir,capacity);if(rc)return rc;
    pthread_mutex_lock(&l->lock);const LocalGame *g=local_games_find(&l->table,id);if(g){if(target_id)*target_id=g->target_id;if(root_kind)*root_kind=g->root_kind;}
    pthread_mutex_unlock(&l->lock);return g?0:1;
}
const char *local_library_local_dir(LocalLibrary *l){return l?l->local_dir:"";}
int local_library_placed(LocalLibrary *l,uint32_t id,int moved,const char *dest_dir){
    if(!l||!dest_dir){errno=EINVAL;return -1;}
    char old_key[LOCAL_KEY_MAX],new_key[LOCAL_KEY_MAX];if(key_of(l,id,old_key))return -1;
    const char *slash=strrchr(dest_dir,'/');if(!slash||!slash[1]){errno=EINVAL;return -1;}
    size_t parent=(size_t)(slash-dest_dir);int kind=l->local_dir[0]&&strlen(l->local_dir)==parent&&!strncmp(l->local_dir,dest_dir,parent)?LOCAL_ROOT_DATA:LOCAL_ROOT_USB;
    if(local_games_key(kind,slash+1,new_key,sizeof(new_key))){errno=ENAMETOOLONG;return -1;}
    pthread_mutex_lock(&l->meta_lock);int rc=moved?local_meta_rekey(&l->meta,old_key,new_key):local_meta_copy(&l->meta,old_key,new_key,utc_now());
    if(!rc)rc=local_meta_save(&l->meta);int er=errno;pthread_mutex_unlock(&l->meta_lock);
    pthread_mutex_lock(&l->lock);
    if(moved){   /* one request at a time (the download manager runs one job); the worker applies it before its next scan */
        for(int guard=0;l->rekey_state==1&&!l->stop&&guard<600;++guard){struct timeval now;gettimeofday(&now,NULL);struct timespec until={now.tv_sec+1,(long)now.tv_usec*1000};pthread_cond_timedwait(&l->cond,&l->lock,&until);}
        memcpy(l->rekey_old,old_key,sizeof(old_key));memcpy(l->rekey_new,new_key,sizeof(new_key));l->rekey_state=1;}
    l->rescan=1;pthread_cond_broadcast(&l->cond);
    /* The download manager deletes the source next: the registry follows first (bounded wait; else the worker still does it
     * before its next scan). */
    for(int guard=0;moved&&l->rekey_state==1&&!l->stop&&guard<50;++guard){struct timeval now;gettimeofday(&now,NULL);
        uint64_t ns=(uint64_t)now.tv_usec*1000u+100000000u;struct timespec until={now.tv_sec+(time_t)(ns/1000000000u),(long)(ns%1000000000u)};
        pthread_cond_timedwait(&l->cond,&l->lock,&until);}
    pthread_mutex_unlock(&l->lock);
    errno=er;return rc;
}
