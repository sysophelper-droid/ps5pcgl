/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Private opt-ins and recovery of Steam handoffs | Prywatne zgody i odzyskiwanie przekazań Steam */
#if PS5PCGL_STEAM_ONLINE
#include "steam_online_app.h"
#include "../steam_online/internal.h"
#include "app_paths.h"
#include "steam_session_store.h"
#include <pthread.h>

/* No game paths in the recovery index. Only the game lock holder may access ids-*
 * with the current installation root. Session callbacks never acquire game_lock. */
static pthread_mutex_t journal=PTHREAD_MUTEX_INITIALIZER;
static atomic_int warning;
static uint64_t active_owner;
static uint32_t warning_app;
/* Recheck the active account between preflight and LoadExec. This binding
 * lives only in this process and never enters a UI report or runtime profile. */
static uint64_t prepared_owner;
static uint32_t prepared_app;
int online_warning(void){return atomic_load(&warning);}
static int private_dir(char *path,size_t cap,const char *root,const char *name,int create)
{
    if(!root||root[0]!='/'||snprintf(path,cap,"%s/%s",root,name)>=(int)cap)return SO_IO;
    if(create&&mkdir(path,0700)&&errno!=EEXIST)return SO_IO;
    int fd=so_root(path);
    if(fd<0)return !create&&errno==ENOENT?1:SO_IO;
    int rc=create&&fchmod(fd,0700)?SO_IO:0;close(fd);return rc;
}
int online_parent(char *path,size_t cap,int create)
{
    return private_dir(path,cap,app_paths_private_root(),"steam-online",create);
}
static void account_name(uint64_t owner,char name[73])
{
    unsigned char hash[32];char id[32];
    int n=snprintf(id,sizeof(id),"steam:%" PRIu64,owner);
    runtime_sha256(id,(size_t)n,hash);steam_secure_zero(id,sizeof(id));
    memcpy(name,"account-",8);runtime_sha256_hex(hash,name+8);
}
static int options_locked(uint64_t owner,uint32_t app,SoOptions *o,int save)
{
    char root[SO_PATH],dir[SO_PATH],name[73],legacy[40];
    if(!so_person(owner)||!game_id_steam_appid(app))return SO_AUTH;
    if(!save)*o=(SoOptions){0};
    if(save&&o->keep&&owner!=active_owner)return SO_AUTH;
    int rc=online_parent(root,sizeof(root),save);
    if(rc)return rc==1&&!save?0:rc;
    account_name(owner,name);
    int d=so_root(root);if(d<0)return SO_IO;
    snprintf(legacy,sizeof(legacy),"account-%" PRIu64,owner);
    struct stat st;
    if(fstatat(d,name,&st,AT_SYMLINK_NOFOLLOW)&&errno==ENOENT){
        if(!fstatat(d,legacy,&st,AT_SYMLINK_NOFOLLOW)){
            if(!S_ISDIR(st.st_mode)||renameat(d,legacy,d,name)||fsync(d))rc=SO_IO;
        }else if(errno!=ENOENT)rc=SO_IO;
    }
    close(d);
    if(rc)return rc;
    rc=private_dir(dir,sizeof(dir),root,name,save);
    if(rc==1&&!save)return 0;
    return rc?rc:save?so_set_options(dir,app,o):so_get_options(dir,app,o);
}
int online_options(uint64_t owner,uint32_t app,SoOptions *o,int save)
{
    pthread_mutex_lock(&journal);
    int rc=options_locked(owner,app,o,save);
    pthread_mutex_unlock(&journal);return rc;
}
typedef struct {char exe[260],work[260];uint8_t root;} IdPaths;
static void entry(char name[48],const char *kind,uint32_t app){snprintf(name,48,"%s-%u",kind,app);}
static int mark(int fd,const char *kind,uint32_t app)
{
    char name[48];entry(name,kind,app);
    return so_atomic(fd,name,&app,sizeof(app))||fsync(fd)?SO_IO:0;
}
static int exists(int fd,const char *name)
{
    struct stat st;
    if(fstatat(fd,name,&st,AT_SYMLINK_NOFOLLOW))return errno==ENOENT?0:-1;
    return S_ISREG(st.st_mode)&&st.st_nlink<=1?1:-1;
}
static int record_locked(const RuntimeLaunchSpec *s,uint64_t owner)
{
    char root[SO_PATH],name[48];
    if(!owner||owner!=active_owner||online_warning())return SO_AUTH;
    if(online_parent(root,sizeof(root),1))return SO_IO;
    int fd=so_root(root);if(fd<0)return SO_IO;
    IdPaths paths={.root=s->working_dir_root};
    strcpy(paths.exe,s->executable);strcpy(paths.work,s->working_dir);
    entry(name,"ids",s->appid);
    /* Both renames must be durable before a handoff can be written. */
    int rc=so_atomic(fd,name,&paths,sizeof(paths))||mark(fd,"pending",s->appid)?SO_IO:0;
    if(!rc){prepared_owner=owner;prepared_app=s->appid;}
    close(fd);return rc;
}
int online_record(const RuntimeLaunchSpec *s,uint64_t owner)
{
    pthread_mutex_lock(&journal);
    int rc=record_locked(s,owner);
    pthread_mutex_unlock(&journal);return rc;
}
int online_tile_locked(OnlineLaunch *x)
{
    /* Tile preparation can rewrite the language of a kept credential.
     * Serialize that rename with revocation, including account switches. */
    pthread_mutex_lock(&journal);
    SoOptions o={0};
    int rc=options_locked(x->owner,x->spec->appid,&o,0);
    if(!rc&&!o.keep)rc=SO_AUTH;
    if(!rc){so_stage(&x->launch,SO_STAGE_INDEX);rc=record_locked(x->spec,x->owner);}
    if(!rc)rc=so_prepare_tile(x->owner,&x->launch,x->spec);
    pthread_mutex_unlock(&journal);return rc;
}
static void unbind(uint32_t app)
{
    if(!app||prepared_app==app){prepared_app=0;steam_secure_zero(&prepared_owner,sizeof(prepared_owner));}
}
static int clean(int d,const char *root,uint32_t app,uint64_t owner)
{
    char pending[48],kept[48],revoke[48],prefix[SO_PATH];SoOptions opts={0};
    entry(pending,"pending",app);entry(kept,"kept",app);entry(revoke,"revoke",app);
    int indexed=d>=0&&(exists(d,pending)||exists(d,kept)||exists(d,revoke));
    unbind(app);
    if(app_paths_build(APP_PATH_PW_PREFIX,app,NULL,prefix,sizeof(prefix)))return SO_IO;
    if(!indexed||exists(d,revoke)||!owner||options_locked(owner,app,&opts,0)||!opts.keep)owner=0;
    if(indexed&&!owner&&!exists(d,revoke))(void)mark(d,"revoke",app);
    /* Explicit cleanup must reach the prefix even without an index or store. */
    if(so_cleanup(prefix,root,owner)){
        if(!indexed){
            char dir[SO_PATH];
            if(!online_parent(dir,sizeof(dir),1)){
                int fd=so_root(dir);if(fd>=0){(void)mark(fd,"revoke",app);close(fd);}
            }
        }
        return SO_IO;
    }
    if(!indexed)return 0;
    if(owner?mark(d,"kept",app):so_remove(d,kept))return SO_IO;
    return so_remove(d,pending)||so_remove(d,revoke)||fsync(d)?SO_IO:0;
}
static DIR *entries(int d)
{
    int fd=openat(d,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return NULL;
    DIR *dir=fdopendir(fd);if(!dir)close(fd);return dir;
}
static int clear_keep(int d,const char *root,const char *account,uint32_t only)
{
    char path[SO_PATH];
    if(private_dir(path,sizeof(path),root,account,0))return SO_IO;
    int fd=so_dir(d,account,0);if(fd<0)return SO_IO;
    DIR *dir=entries(fd);int rc=dir?0:SO_IO;
    unsigned n=0;
    while(dir){
        errno=0;struct dirent *e=readdir(dir);
        if(!e){if(errno)rc=SO_IO;break;}
        if(++n>60000){rc=SO_LIMIT;break;}
        uint32_t id;size_t len=game_id_parse_stem(e->d_name,&id);
        if(!len||!game_id_steam_appid(id)||strcmp(e->d_name+len,".online")||(only&&id!=only))continue;
        SoOptions opts;
        int read_rc=so_get_options(path,id,&opts);
        if(read_rc==SO_FORMAT)continue; /* malformed data cannot grant consent */
        if(read_rc){rc=SO_IO;continue;}
        if(opts.keep){opts.keep=0;if(so_set_options(path,id,&opts))rc=SO_IO;}
    }
    if(dir)closedir(dir);
    if(fsync(fd))rc=SO_IO;
    close(fd);return rc;
}
/* Drop only the keep choice in all accounts. Migrate legacy decimal names
 * on sign-out too, including accounts not opened in this run. */
static int revoke_options(int d,const char *root,uint32_t only)
{
    DIR *dir=entries(d);if(!dir)return SO_IO;
    int rc=0;unsigned visited=0;
    for(;;){
        errno=0;struct dirent *e=readdir(dir);
        if(!e){if(errno)rc=SO_IO;break;}
        if(++visited>60000){rc=SO_LIMIT;break;}
        const char *name=e->d_name;
        if(strncmp(name,"account-",8))continue;
        uint64_t owner=0;
        int legacy=!so_number(name+8,&owner)&&so_person(owner);
        if(!legacy&&(strlen(name+8)!=64||strspn(name+8,"0123456789abcdef")!=64))continue;
        if(clear_keep(d,root,name,only))rc=SO_IO;
        if(legacy&&!only){
            char digest[73];account_name(owner,digest);
            struct stat st;
            if(!fstatat(d,digest,&st,AT_SYMLINK_NOFOLLOW)){
                if(!S_ISDIR(st.st_mode)||so_tree(d,name,2))rc=SO_IO;
            }else if(errno!=ENOENT||renameat(d,name,d,digest))rc=SO_IO;
        }
    }
    closedir(dir);if(fsync(d))rc=SO_IO;return rc;
}
static int sweep_prefixes(int d,const char *root)
{
    char path[SO_PATH];if(app_paths_build(APP_PATH_PW_PREFIXES,0,NULL,path,sizeof(path)))return SO_IO;
    int fd=so_root(path);if(fd<0)return errno==ENOENT?0:SO_IO;
    DIR *dir=entries(fd);int rc=dir?0:SO_IO;unsigned n=0;
    while(dir){
        errno=0;struct dirent *e=readdir(dir);
        if(!e){if(errno)rc=SO_IO;break;}
        if(++n>60000){rc=SO_LIMIT;break;}
        uint32_t id;size_t len=game_id_parse_stem(e->d_name,&id);
        if(!len||!game_id_steam_appid(id))continue;
        if(!e->d_name[len]){if(clean(d,root,id,0))rc=SO_IO;}
        else if(!strcmp(e->d_name+len,".reset-old")){
            char old[SO_PATH];
            if(snprintf(old,sizeof(old),"%s/%s",path,e->d_name)>=(int)sizeof(old)||so_cleanup(old,root,0))rc=SO_IO;
        }
    }
    if(dir)closedir(dir);
    close(fd);return rc;
}
static int replay(int d,const char *root,uint64_t owner)
{
    /* Snapshot the index before renaming its entries. */
    DIR *dir=entries(d);if(!dir)return SO_IO;
    uint32_t *ids=memory_alloc(60000*sizeof(*ids));unsigned n=0;int rc=ids?0:SO_LIMIT;
    while(ids){
        errno=0;struct dirent *e=readdir(dir);
        if(!e){if(errno)rc=SO_IO;break;}
        const char *p=e->d_name;
        int reset=!strncmp(p,"reset-",6);
        if(reset)p+=6;
        else if(!strncmp(p,"pending-",8))p+=8;
        else if(!strncmp(p,"kept-",5))p+=5;
        else if(!strncmp(p,"revoke-",7))p+=7;
        else continue;
        uint64_t id;
        if(so_number(p,&id)||id>UINT32_MAX||!game_id_steam_appid((uint32_t)id)||n>=60000){rc=SO_IO;continue;}
        ids[n++]=(uint32_t)id|(reset?0x80000000u:0);
    }
    closedir(dir);
    for(unsigned i=0;i<n;++i){
        if(ids[i]&0x80000000u){
            uint32_t app=ids[i]&0x7fffffffu;char marker[48];entry(marker,"reset",app);
            if(revoke_options(d,root,app)||so_remove(d,marker)||fsync(d))rc=SO_IO;
        }else if(clean(d,root,ids[i],owner))rc=SO_IO;
    }
    memory_free(ids);return rc;
}
static int clear_client_dir(int d,const char *name)
{
    int client=so_dir(d,name,0);if(client<0)return errno==ENOENT?0:SO_IO;
    const char *names[]={"logs","userdata","config"};int rc=0;
    for(unsigned i=0;i<3;++i)if(so_tree(client,names[i],32))rc=SO_IO;
    if(fsync(client))rc=SO_IO;
    close(client);return rc;
}
static int clear_client(int d)
{
    int rc=clear_client_dir(d,"client");
    if(clear_client_dir(d,".client-prior"))rc=SO_IO;
    if(clear_client_dir(d,".client-trash"))rc=SO_IO;
    if(clear_client_dir(d,".client-displaced"))rc=SO_IO;
    return rc;
}
static int different_account(int d,uint64_t owner)
{
    if(active_owner&&active_owner!=owner)return 1;
    if(d<0)return 0;
    int f=so_file(d,"online.account");if(f<0)return 0;
    uint64_t saved=0;int other=read(f,&saved,sizeof(saved))==sizeof(saved)&&so_person(saved)&&saved!=owner;
    close(f);steam_secure_zero(&saved,sizeof(saved));return other;
}
static int sweep(uint64_t owner,uint32_t only,int logout,int revoke)
{
    char root[SO_PATH];int rc=0;
    pthread_mutex_lock(&journal);
    int status=online_parent(root,sizeof(root),0),token_error=0;
    int d=!status?so_root(root):-1;
    if(status<0||(!status&&d<0))rc=SO_IO;
    if(only){
        /* A failed preference update must be retried before another online
         * handoff. It cannot prevent removal of a game whose token is gone. */
        if(revoke&&d>=0){
            if(revoke_options(d,root,only)){(void)mark(d,"reset",only);rc=SO_IO;}
        }
        token_error=clean(d,root,only,0);
        if(token_error)rc=SO_IO;
    }else{
        if(owner&&different_account(d,owner))logout=1;
        if(d>=0){
            int pending=exists(d,"logout.pending");
            if(pending<0)rc=SO_IO; /* an unreadable marker does not establish a logout */
            else if(pending)logout=1;
        }
        if(logout){
            active_owner=0;unbind(0);
            if(d>=0){
                if(so_atomic(d,"logout.pending","1",1)||fsync(d))rc=SO_IO;
                if(revoke_options(d,root,0))rc=SO_IO;
                if(so_account_store(root,NULL))rc=SO_IO;
                if(clear_client(d))rc=SO_IO;
            }
            if(sweep_prefixes(d,root))rc=SO_IO;
        }
        if(d>=0&&replay(d,root,logout?0:owner))rc=SO_IO;
        if(logout&&d>=0&&!rc&&(so_remove(d,"logout.pending")||fsync(d)))rc=SO_IO;
        if(!rc)active_owner=owner;
    }
    if(d>=0)close(d);
    if(rc){
        if(!online_warning())warning_app=only;
        else if(warning_app!=only)warning_app=0;
        atomic_store(&warning,1);
    }else if(!only||warning_app==only){warning_app=0;atomic_store(&warning,0);}
    pthread_mutex_unlock(&journal);return only?token_error:rc;
}
int online_recover(uint64_t owner){return sweep(owner,0,0,0);}
int online_logout(void){return sweep(0,0,1,1);}
void online_startup(void)
{
    if(app_paths_root_kind()!=APP_ROOT_DATA)return;
    char root[SO_PATH];
    if(!online_parent(root,sizeof(root),0))so_client_recover(root);
    char token[STEAM_STORED_TOKEN_MAX+1]={0};uint64_t owner=0;
    int rc=steam_session_store_load(app_paths_private_root(),token);
    if(!rc&&steam_native_token_identity(token,&owner))owner=0;
    steam_secure_zero(token,sizeof(token));
    /* A transient store failure is not proof of logout. Leave the journal
     * for the next successful restore; no online handoff is allowed yet. */
    if(rc<0){
        pthread_mutex_lock(&journal);warning_app=0;atomic_store(&warning,1);pthread_mutex_unlock(&journal);
        return;
    }
    if(!rc&&owner)online_recover(owner);else online_logout();
}
static int tracked(uint32_t app,const char *kind)
{
    char root[SO_PATH],name[48];int yes=0;
    if(!online_parent(root,sizeof(root),0)){
        int d=so_root(root);
        if(d>=0){entry(name,kind,app);yes=exists(d,name)==1;close(d);}
    }
    return yes;
}
int online_recent(uint32_t app){return game_id_steam_appid(app)&&tracked(app,"ids");}
int online_current_handoff(uint32_t app)
{
    pthread_mutex_lock(&journal);
    int ok=active_owner&&prepared_app==app&&prepared_owner==active_owner;
    pthread_mutex_unlock(&journal);return ok;
}
/* Refresh only the fixed-width UTC field after Cloud, in place. Never create
 * another credential file. The caller revokes the handoff on any failure. */
static int refresh_time(int d,const char *file,uint64_t now,int optional)
{
    int fd=openat(d,file,O_RDWR|O_NONBLOCK|O_NOFOLLOW);
    if(fd<0)return optional&&errno==ENOENT?0:SO_IO;
    char stamp[32],old[32]={0};struct stat st;int rc=SO_IO;
    int n=snprintf(stamp,sizeof(stamp),"written=%" PRIu64 "\n",now);
    if(n>8&&n<(int)sizeof(stamp)&&!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_nlink<=1&&
       pread(fd,old,(size_t)n,0)==n&&!memcmp(old,"written=",8)&&old[n-1]=='\n'&&
       strspn(old+8,"0123456789")==((size_t)n-9)){
        /* Verify that the handoff still belongs to this game and account,
         * without reading the login name or token back into the launcher. */
        int same=optional;
        if(!optional){
            char header[80],on_disk[80];
            int len=snprintf(header,sizeof(header),"app_id=%u\nsteam_id=%" PRIu64 "\n",prepared_app,prepared_owner);
            same=len>0&&len<(int)sizeof(header)&&pread(fd,on_disk,(size_t)len,n)==len&&!memcmp(header,on_disk,(size_t)len);
            steam_secure_zero(header,sizeof(header));steam_secure_zero(on_disk,sizeof(on_disk));
        }
        if(same&&pwrite(fd,stamp+8,(size_t)n-9,8)==n-9&&!fsync(fd))rc=0;
    }
    if(close(fd))rc=SO_IO;
    return rc;
}
int online_refresh(uint32_t app,uint64_t owner,uint64_t now)
{
    int rc=SO_AUTH;
    pthread_mutex_lock(&journal);
    if(!online_warning()&&now&&now<=INT64_MAX&&owner&&owner==active_owner&&prepared_app==app&&
       prepared_owner==owner&&tracked(app,"pending")){
        char prefix[SO_PATH];int p=-1,d=-1;rc=SO_IO;
        if(!app_paths_build(APP_PATH_PW_PREFIX,app,NULL,prefix,sizeof(prefix))&&(p=so_root(prefix))>=0&&
           (d=so_dir(p,SO_SESSION,0))>=0){
            rc=refresh_time(d,"online-launch.txt",now,1);
            if(!rc)rc=refresh_time(d,"online-session.txt",now,0);
        }
        if(d>=0)close(d);
        if(p>=0)close(p);
    }
    pthread_mutex_unlock(&journal);return rc;
}
int online_clear_ids(uint32_t app,const char *game)
{
    char root[SO_PATH],name[48];int rc=online_parent(root,sizeof(root),0);
    if(rc)return rc==1?0:rc;
    int d=so_root(root);if(d<0)return SO_IO;
    entry(name,"ids",app);
    int f=so_file(d,name);
    if(f<0)rc=errno==ENOENT?0:SO_IO;
    else{
        IdPaths paths;RuntimeLaunchSpec *s=memory_calloc(1,sizeof(*s));
        if(!s||read(f,&paths,sizeof(paths))!=sizeof(paths)||strlen(game)>=sizeof(s->install_dir)||
           !memchr(paths.exe,0,sizeof(paths.exe))||!memchr(paths.work,0,sizeof(paths.work)))rc=SO_IO;
        else{
            s->appid=app;s->working_dir_root=paths.root;strcpy(s->install_dir,game);
            strcpy(s->executable,paths.exe);strcpy(s->working_dir,paths.work);
            rc=so_game_ids(s,1);if(!rc)rc=so_remove(d,name);
        }
        memory_free(s);close(f);
    }
    close(d);return rc;
}
int online_forget(uint32_t app,const char *game)
{
    if(!game_id_steam_appid(app))return 0;
    int rc=sweep(0,app,0,0);
    if(game)(void)online_clear_ids(app,game);
    return rc;
}
int online_revoke(uint32_t app,const char *game)
{
    if(!game_id_steam_appid(app))return 0;
    int rc=sweep(0,app,0,1);
    if(game)(void)online_clear_ids(app,game);
    return rc;
}
#endif
