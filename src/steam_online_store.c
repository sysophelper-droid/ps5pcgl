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
static int forget_account;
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
int online_options(uint64_t owner,uint32_t app,SoOptions *o,int save)
{
    char root[SO_PATH],dir[SO_PATH],name[40];
    if(!so_person(owner)||!game_id_steam_appid(app))return SO_AUTH;
    snprintf(name,sizeof(name),"account-%" PRIu64,owner);
    int rc=online_parent(root,sizeof(root),save);
    if(!rc)rc=private_dir(dir,sizeof(dir),root,name,save);
    if(rc==1&&!save){*o=(SoOptions){0};return 0;}
    return rc?rc:save?so_set_options(dir,app,o):so_get_options(dir,app,o);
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
    return S_ISREG(st.st_mode)&&st.st_nlink==1?1:-1;
}
int online_record(const RuntimeLaunchSpec *s,uint64_t owner)
{
    char root[SO_PATH],name[48];int rc=SO_IO;
    pthread_mutex_lock(&journal);
    if(!online_parent(root,sizeof(root),1)){
        int fd=so_root(root);
        if(fd>=0){
            IdPaths paths={.root=s->working_dir_root};
            strcpy(paths.exe,s->executable);strcpy(paths.work,s->working_dir);
            entry(name,"ids",s->appid);
            /* The handoff cannot be created until both renames are durable. */
            if(!so_atomic(fd,name,&paths,sizeof(paths))&&!mark(fd,"pending",s->appid)){
                prepared_owner=owner;prepared_app=s->appid;rc=0;
            }
            close(fd);
        }
    }
    pthread_mutex_unlock(&journal);return rc;
}
static int clean(int d,const char *root,uint32_t app,uint64_t owner)
{
    char pending[48],kept[48],revoke[48],prefix[SO_PATH];SoOptions opts={0};
    entry(pending,"pending",app);entry(kept,"kept",app);
    entry(revoke,"revoke",app);
    if(!exists(d,pending)&&!exists(d,kept)&&!exists(d,revoke))return 0;
    if(app_paths_build(APP_PATH_PW_PREFIX,app,NULL,prefix,sizeof(prefix)))return SO_IO;
    if(exists(d,revoke)||!owner||online_options(owner,app,&opts,0)||!opts.keep)owner=0;
    /* A failed explicit revocation must still beat the old keep preference after a crash. */
    if(!owner&&!exists(d,revoke)) (void)mark(d,"revoke",app);
    if(prepared_app==app){prepared_app=0;steam_secure_zero(&prepared_owner,sizeof(prepared_owner));}
    if(so_cleanup(prefix,root,owner))return SO_IO;
    /* When preserving a token, publish its revocation index first. */
    if(owner?mark(d,"kept",app):so_remove(d,kept))return SO_IO;
    return so_remove(d,pending)||so_remove(d,revoke)||fsync(d)?SO_IO:0;
}
static int sweep(uint64_t owner,uint32_t only,int logout)
{
    char root[SO_PATH];int rc=0;
    pthread_mutex_lock(&journal);
    int status=online_parent(root,sizeof(root),0);
    if(status<0)rc=SO_IO;
    if(logout)forget_account=1;
    if(forget_account){
        if(status==1||(!status&&!so_account_store(root,NULL)))forget_account=0;
        else rc=SO_IO;
    }
    if(!status){
        int fd=so_root(root);
        if(fd<0)rc=SO_IO;
        else if(only){if(clean(fd,root,only,0))rc=SO_IO;close(fd);}
        else{
            /* Snapshot before renaming entries. A kept and pending pair is harmless. */
            DIR *dir=fdopendir(fd);
            uint32_t *ids=memory_alloc(60000*sizeof(*ids));unsigned n=0;
            if(!dir||!ids)rc=SO_IO;
            else for(;;){
                errno=0;struct dirent *e=readdir(dir);
                if(!e){if(errno)rc=SO_IO;break;}
                const char *p=e->d_name;
                if(!strncmp(p,"pending-",8))p+=8;else if(!strncmp(p,"kept-",5))p+=5;else if(!strncmp(p,"revoke-",7))p+=7;else continue;
                uint64_t id;
                if(so_number(p,&id)||id>UINT32_MAX||!game_id_steam_appid((uint32_t)id)||n>=60000){rc=SO_IO;continue;}
                ids[n++]=(uint32_t)id;
            }
            for(unsigned i=0;i<n;++i)if(clean(fd,root,ids[i],owner))rc=SO_IO;
            memory_free(ids);if(dir)closedir(dir);else close(fd);
        }
    }
    if(rc||!only)atomic_store(&warning,!!rc);
    pthread_mutex_unlock(&journal);return rc;
}
int online_recover(uint64_t owner){return sweep(owner,0,0);}
int online_logout(void){return sweep(0,0,1);}
void online_startup(void)
{
    if(app_paths_root_kind()!=APP_ROOT_DATA)return;
    char root[SO_PATH];
    if(online_parent(root,sizeof(root),0)==1)return;
    /* Before a session exists, only a valid saved session may preserve a tile. */
    char token[STEAM_STORED_TOKEN_MAX+1]={0};uint64_t owner=0;
    if(steam_session_store_load(app_paths_private_root(),token)||steam_native_token_identity(token,&owner))owner=0;
    steam_secure_zero(token,sizeof(token));
    if(owner)online_recover(owner);else online_logout();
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
int online_pending(uint32_t app,uint64_t owner)
{
    pthread_mutex_lock(&journal);
    int ok=owner&&prepared_app==app&&prepared_owner==owner&&tracked(app,"pending");
    pthread_mutex_unlock(&journal);return ok;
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
    int rc=sweep(0,app,0);
    if(game&&online_clear_ids(app,game))rc=SO_IO;
    return rc;
}
#endif
