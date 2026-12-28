/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Per-game online play and private handoff | Tryb gry i prywatne przekazanie sesji */
#include "internal.h"
#include "steam_depot.h"
#include "steamworks_layer.h"
#include "host/core/shc.h"
#include <time.h>
#include <stdarg.h>

static int clean(const char *s,size_t cap)
{
    size_t i=0;
    for(;i<cap&&s[i];++i)if((unsigned char)s[i]<=32||(unsigned char)s[i]>=127)return 0;
    return i>0&&i<cap;
}
void so_account_clear(SoAccount *a){if(a)steam_secure_zero(a,sizeof(*a));}
int so_account_from_poll(SoAccount *a,SteamSlice msg,uint64_t owner)
{
    if(!a)return SO_FORMAT;
    so_account_clear(a);
    char token[STEAM_TOKEN_MAX+1];uint64_t id=0;
    int ok=so_person(owner)&&sr_string(msg,3,token,sizeof(token))==1&&
        !steam_native_token_identity(token,&id)&&id==owner&&
        sr_string(msg,6,a->name,sizeof(a->name))==1&&clean(a->name,sizeof(a->name));
    steam_secure_zero(token,sizeof(token));
    if(!ok){so_account_clear(a);return SO_AUTH;}
    a->owner=owner;return 0;
}
/* The QR response supplies account_name. A restore only carries a token, so
 * keep this account binding alongside the private store, never in the UI. */
int so_account_store(const char *dir,const SoAccount *a)
{
    int d=so_root(dir);if(d<0)return SO_IO;
    int rc;
    if(!a)rc=so_remove(d,"online.account")||so_remove(d,".online.account.new")?SO_IO:0;
    else if(!so_person(a->owner)||!clean(a->name,sizeof(a->name)))rc=SO_AUTH;
    else {
        SoAccount copy={.owner=a->owner};strcpy(copy.name,a->name);
        rc=so_atomic(d,"online.account",&copy,sizeof(copy));so_account_clear(&copy);
    }
    close(d);return rc;
}
int so_account_load(const char *dir,uint64_t owner,SoAccount *a)
{
    if(!a)return SO_FORMAT;
    so_account_clear(a);
    int d=so_root(dir);if(d<0)return SO_IO;
    int fd=so_file(d,"online.account");close(d);if(fd<0)return SO_AUTH;
    char extra;
    int ok=!fchmod(fd,0600)&&read(fd,a,sizeof(*a))==sizeof(*a)&&read(fd,&extra,1)==0&&
        a->owner==owner&&so_person(owner)&&clean(a->name,sizeof(a->name));
    close(fd);if(!ok)so_account_clear(a);return ok?0:SO_AUTH;
}
static int valid(const SoOptions *o)
{
    return o&&o->mode<=SO_CEG&&o->invites<=SO_SHOW&&(!o->keep||o->mode!=SO_OFF)&&
           !(o->keep&&o->chain)&&!(o->mode==SO_CEG&&o->invites);
}
int so_set_options(const char *private_dir,uint32_t app,const SoOptions *o)
{
    if(!game_id_steam_appid(app)||!valid(o))return SO_FORMAT;
    int d=so_root(private_dir);if(d<0)return SO_IO;
    char name[48];snprintf(name,sizeof(name),"steam-%u.online",app);
    unsigned char data[]={1,o->mode,o->invites,!!o->keep,!!o->invisible,!!o->notice,!!o->chain,!!o->polish};
    int rc=so_atomic(d,name,data,sizeof(data));close(d);return rc;
}
int so_get_options(const char *private_dir,uint32_t app,SoOptions *o)
{
    if(!o||!game_id_steam_appid(app))return SO_FORMAT;
    *o=(SoOptions){0};
    int d=so_root(private_dir);if(d<0)return SO_IO;
    char name[48];snprintf(name,sizeof(name),"steam-%u.online",app);
    int f=so_file(d,name),e=errno;close(d);
    if(f<0)return e==ENOENT?0:SO_IO;
    unsigned char b[9];ssize_t n=read(f,b,sizeof(b));close(f);
    if(n!=8||b[0]!=1)return SO_FORMAT;
    for(int i=3;i<8;++i)if(b[i]>1)return SO_FORMAT;
    SoOptions value={b[1],b[2],b[3],b[4],b[5],b[6],b[7]};
    if(!valid(&value))return SO_FORMAT;
    *o=value;return 0;
}
static int env(RuntimeLaunchSpec *s,const char *line)
{
    for(unsigned i=0;i<s->env_count;++i)
        if(prospero_env_same_name(s->env[i],line))return strcmp(s->env[i],line)?SO_CONFLICT:0;
    if(s->env_count==RUNTIME_ENV_MAX||strlen(line)>=RUNTIME_ENV_SIZE)return SO_LIMIT;
    strcpy(s->env[s->env_count++],line);return 0;
}
int so_plan(RuntimeLaunchSpec *s,const SoLaunch *l)
{
    if(!s||!l||!game_id_steam_appid(s->appid)||!valid(&l->options)||s->env_count>RUNTIME_ENV_MAX)return SO_FORMAT;
    if(l->options.mode==SO_OFF)return 0;
    if(!memchr(s->name,0,sizeof(s->name))||!memchr(s->install_dir,0,sizeof(s->install_dir))||
       !memchr(s->executable,0,sizeof(s->executable))||!memchr(s->working_dir,0,sizeof(s->working_dir))||
       s->install_dir[0]!='/'||!s->executable[0])return SO_FORMAT;
    for(unsigned i=0;i<s->env_count;++i)if(!memchr(s->env[i],0,sizeof(s->env[i])))return SO_FORMAT;
    int ceg=l->options.mode==SO_CEG;
    if(!(l->caps&RUNTIME_CAP_CHILD_PROCESSES)||(ceg&&!l->debug_registers))return SO_RUNTIME;
    if(!l->parent||*l->parent!='/'||strstr(l->parent,"..")||strstr(l->parent,"//")||strchr(l->parent,':'))return SO_FORMAT;
    if(ceg&&(l->social.join_friend||l->social.count))return SO_CONFLICT;
    char program[RUNTIME_ENV_SIZE],ready[RUNTIME_ENV_SIZE];
    if(snprintf(program,sizeof(program),"PW_HELPER=Z:%s/client/%s",l->parent,ceg?"steam-ceg.exe":"steam.exe")>=(int)sizeof(program))return SO_LIMIT;
    snprintf(ready,sizeof(ready),"PW_HELPER_READY=%d:ps5pcgl/steam-host.ready",ceg?120:SHC_READY_S);
    RuntimeLaunchSpec copy=*s;int rc;
    for(unsigned i=0;i<copy.env_count;++i)
        if(!strcmp(copy.env[i],"PW_SMALL_SECTIONS=1")||(!ceg&&prospero_env_same_name(copy.env[i],"PW_DEBUG_REGS=1")))return SO_CONFLICT;
    if((rc=env(&copy,"PW_CHILDREN=1"))||(rc=env(&copy,program))||(rc=env(&copy,ready))||
       (rc=env(&copy,"PW_REAL_NETTABLES=1"))||(ceg&&(rc=env(&copy,"PW_DEBUG_REGS=1"))))return rc;
    if(prospero_env_list_check(copy.env,copy.env_count,copy.show_fps,NULL))return SO_FORMAT;
    *s=copy;return 0;
}
static int remove_in(int root,const char *path,const char *name)
{
    int dir=so_dir(root,path,0);if(dir<0)return errno==ENOENT?0:SO_IO;
    int rc=so_remove(dir,name);if(fsync(dir))rc=SO_IO;close(dir);return rc;
}
/* Only a complete, explicitly kept handoff for this account survives a return. */
static int kept(int d,uint64_t owner)
{
    if(!so_person(owner))return 0;
    int f=so_file(d,"online-session.txt");if(f<0)return 0;
    char text[12288];ShcSession s={0};ssize_t n=read(f,text,sizeof(text));
    int ok=n>0&&n<(ssize_t)sizeof(text)&&ShcParseSession(text,(size_t)n,&s)&&s.keep&&s.steam_id==owner&&
           s.client_sha256[0]&&!fchmod(f,0600)&&!fchmod(d,0700);
    close(f);ShcWipeSession(&s);steam_secure_zero(text,sizeof(text));return ok;
}
int so_cleanup(const char *prefix,const char *parent,uint64_t preserve_owner)
{
    static const char *const files[]={".online-session.txt.new","online-session.next.txt","online-session.next.alive",
        "online-session.next.alive.tmp","online-launch.txt",".online-launch.txt.new","steam-host.ready",
        "steam-host.ready.tmp","steam-host.ready.say","steam-host.ready.ask","steam-host.ready.ask.tmp",
        "steam-host.ready.answer",".steam-host.ready.answer.new"};
    int p=so_root(prefix),rc=p<0&&errno!=ENOENT?SO_IO:0,keep=0;
    int r=so_root(parent);
    if(r<0&&errno!=ENOENT)rc=SO_IO;
    if(p>=0){
        int d=so_dir(p,SO_SESSION,0);
        if(d>=0){
            keep=kept(d,preserve_owner);
            for(unsigned i=0;i<sizeof(files)/sizeof(files[0]);++i)if(so_remove(d,files[i]))rc=SO_IO;
            if(!keep&&so_remove(d,"online-session.txt"))rc=SO_IO;
            /* The recovery index must not disappear before these unlinks. */
            if(fsync(d))rc=SO_IO;
            close(d);
        }else if(errno!=ENOENT)rc=SO_IO;
        if(!keep&&remove_in(p,"drive_c/users/prospero/AppData/Local/Steam","local.vdf"))rc=SO_IO;
        close(p);
    }
    if(r>=0){
        /* Shared Valve cache never supplies a different game's sign-in. */
        if(remove_in(r,"client/config","loginusers.vdf"))rc=SO_IO;
        if(remove_in(r,"client/config","config.vdf"))rc=SO_IO;
        close(r);
    }
    return rc;
}
typedef struct { char *buf;size_t len,cap;int error; } Acf;
static void append(Acf *a,const char *fmt,...)
{
    if(a->error)return;
    va_list ap;va_start(ap,fmt);int n=vsnprintf(a->buf+a->len,a->cap-a->len,fmt,ap);va_end(ap);
    if(n<0||(size_t)n>=a->cap-a->len)a->error=SO_LIMIT;
    else a->len+=(size_t)n;
}
static void quoted(Acf *a,const char *s,int windows)
{
    append(a,"\"");
    for(;*s;++s){
        unsigned char c=(unsigned char)*s;
        if(c<32||c==127){a->error=SO_FORMAT;return;}
        if(windows&&c=='/')c='\\';
        if(c=='\\'||c=='"')append(a,"\\");
        append(a,"%c",c);
    }
    append(a,"\"\n");
}
static int library(int p,int r,const SoLaunch *l,const RuntimeLaunchSpec *s)
{
    if(l->depot_count>256||(l->depot_count&&!l->depots)||!so_part(l->installdir))return SO_FORMAT;
    Acf a={.buf=memory_alloc(131072),.cap=131072};if(!a.buf)return SO_LIMIT;
    append(&a,"\"libraryfolders\"\n{\n\"0\" { \"path\" \"Z:");
    for(const char *t=l->parent;*t;++t)if(*t=='/')append(&a,"\\\\");else append(&a,"%c",*t);
    append(&a,"\\\\client\" \"apps\" {} }\n\"1\" { \"path\" \"C:\\\\Program Files (x86)\\\\Steam\" \"apps\" {} }\n}\n");
    int rc=a.error;
    const char *dirs[]={"client/config","client/steamapps"};
    for(unsigned i=0;!rc&&i<2;++i){
        int d=so_dir(r,dirs[i],1);if(d<0){rc=SO_IO;break;}
        rc=so_atomic(d,"libraryfolders.vdf",a.buf,a.len);close(d);
    }
    if(rc)goto done;
    a.len=0;
    append(&a,"\"AppState\"\n{\n\"appid\" \"%u\"\n\"Universe\" \"1\"\n\"name\" ",s->appid);
    quoted(&a,s->name,0);
    append(&a,"\"StateFlags\" \"4\"\n\"installdir\" ");quoted(&a,l->installdir,0);
    append(&a,"\"LastUpdated\" \"%" PRIu64 "\"\n\"SizeOnDisk\" \"%" PRIu64 "\"\n",l->updated,l->install_bytes);
    append(&a,"\"buildid\" \"0\"\n\"AutoUpdateBehavior\" \"0\"\n\"AllowOtherDownloadsWhileRunning\" \"0\"\n"
              "\"ScheduledAutoUpdate\" \"0\"\n\"InstalledDepots\"\n{\n");
    for(unsigned i=0;i<l->depot_count;++i){
        SoDepot d=l->depots[i];if(!d.id||!d.manifest){rc=SO_FORMAT;goto done;}
        append(&a,"\"%u\" { \"manifest\" \"%" PRIu64 "\" \"size\" \"0\" ",d.id,d.manifest);
        if(d.owner&&d.owner!=s->appid)append(&a,"\"dlcappid\" \"%u\" ",d.owner);
        append(&a,"}\n");
    }
    append(&a,"}\n");
    if(l->options.mode==SO_CEG){
        int mui=so_dir(p,"drive_c/windows/system32/mui",1);
        if(mui<0){rc=SO_IO;goto done;}close(mui);
        append(&a,"\"checkguid\"\n{\n");
        if(!l->ceg||!l->ceg->count||l->ceg->count>SO_CEG_MAX){rc=SO_FORMAT;goto done;}
        for(unsigned i=0;i<l->ceg->count;++i){
            const char *path=l->ceg->paths[i];
            if(!memchr(path,0,260)||!*path||*path=='/'||strstr(path,"..")||strpbrk(path,"\\:")){rc=SO_FORMAT;goto done;}
            append(&a,"\"%u\" ",i);quoted(&a,path,1);
        }
        append(&a,"}\n");
    }
    for(unsigned i=0;i<2;++i){
        append(&a,"\"%sConfig\" { \"language\" ",i?"Mounted":"User");
        quoted(&a,l->language&&*l->language?l->language:"english",0);
        if(l->branch&&*l->branch&&strcmp(l->branch,"public")){append(&a,"\"betakey\" ");quoted(&a,l->branch,0);}
        append(&a,"}\n");
    }
    append(&a,"}\n");
    int apps=so_dir(p,SO_APPS,1);if(apps<0){rc=SO_IO;goto done;}
    char name[64];snprintf(name,sizeof(name),"appmanifest_%u.acf",s->appid);
    rc=a.error?a.error:so_atomic(apps,name,a.buf,a.len);close(apps);
done:
    memory_free(a.buf);return rc;
}
/* These two files contain only a public number. exFAT cannot enforce
 * modes. Never use the private writer or replace an existing spelling. */
static int create_id(int d,const char *name,const char *value,size_t n)
{
    int fd=openat(d,name,O_WRONLY|O_EXCL|O_NOFOLLOW|O_CREAT,0644);
    if(fd<0)return errno==EEXIST?SO_CONFLICT:SO_IO;
    int bad=so_write(fd,value,n)||fsync(fd);
    if(close(fd)||bad){so_remove(d,name);return SO_IO;}
    return 0;
}
/* Scan until the first number ends, even across short reads. An
 * ambiguous prefix at the 64 KiB limit cannot authorize a launch. */
static int shipped_id(int fd,uint32_t app)
{
    char buf[256];uint32_t id=0;int digits=0;
    for(size_t left=65536;left;){
        ssize_t got=read(fd,buf,left<sizeof(buf)?left:sizeof(buf));
        if(got<0){if(errno==EINTR)continue;return SO_IO;}
        if(!got)break;
        left-=(size_t)got;
        for(ssize_t i=0;i<got;++i){
            unsigned char c=buf[i];
            if(!digits&&(c==' '||(c>='\t'&&c<='\r')))continue;
            if(c<'0'||c>'9')return id&&id!=app?SO_CONFLICT:0;
            digits=1;
            if(id>(UINT32_MAX-(c-'0'))/10)return SO_CONFLICT;
            id=id*10+(c-'0');
        }
        if(!left)return SO_CONFLICT;
    }
    return id&&id!=app?SO_CONFLICT:0;
}
/* SteamAPI_Init checks the working directory. Some launchers change it to
 * the directory of the loaded Steam API. Never replace a shipped file.
 * Another game's number refuses the start only where this game starts
 * (required): a copy in a side folder belongs to a different program. */
static int appid_at(int root,const char *path,int file,uint32_t app,int required,int clear)
{
    char rel[SO_PATH];if(strlen(path)>=sizeof(rel))return SO_LIMIT;
    strcpy(rel,path);for(char *c=rel;*c;++c)if(*c=='\\')*c='/';
    if(*rel=='/')return SO_FORMAT;
    if(file){char *slash=strrchr(rel,'/');if(slash)*slash=0;else rel[0]=0;}
    int d=*rel?so_dir(root,rel,0):openat(root,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    if(d<0)return clear&&(errno==ENOENT||errno==ENOTDIR)?0:SO_IO;
    const char *name="steam_appid.txt",*mark=".ps5pcgl-online-appid";
    char value[24],buf[32];int n=snprintf(value,sizeof(value),"%u\n",app);
    int rc=0,m=so_file(d,mark);
    if(m<0&&errno!=ENOENT){close(d);return SO_CONFLICT;}
    int ours=m>=0&&read(m,buf,sizeof(buf))==n&&!memcmp(value,buf,n);
    if(m>=0)close(m);
    int fd=so_file(d,name);
    if(fd>=0){
        if(!clear&&required)rc=shipped_id(fd,app);
        int same=clear&&ours&&read(fd,buf,sizeof(buf))==n&&!memcmp(value,buf,n);
        close(fd);
        if(same)rc=so_remove(d,name);
    }else if(errno!=ENOENT)rc=SO_CONFLICT;
    else if(!clear){
        if(m>=0&&!ours)rc=SO_CONFLICT;
        else{
            if(!ours)rc=create_id(d,mark,value,(size_t)n);
            if(!rc){
                rc=create_id(d,name,value,(size_t)n);
                if(rc)so_remove(d,mark);
            }
        }
    }
    if(!rc&&clear&&ours)rc=so_remove(d,mark);
    close(d);return rc;
}
int so_game_ids(const RuntimeLaunchSpec *s,int clear)
{
    if(!s||!game_id_steam_appid(s->appid)||!memchr(s->install_dir,0,sizeof(s->install_dir))||
       !memchr(s->executable,0,sizeof(s->executable))||!memchr(s->working_dir,0,sizeof(s->working_dir)))return SO_FORMAT;
    int root=so_root(s->install_dir);if(root<0)return clear&&(errno==ENOENT||errno==ENOTDIR)?0:SO_IO;
    char (*paths)[STEAMWORKS_PATH_MAX]=memory_calloc(STEAMWORKS_FOUND_MAX,sizeof(*paths));
    unsigned count=0;int rc=SO_LIMIT;
    if(!paths)goto done;
    if(steamworks_find(s->install_dir,paths,STEAMWORKS_FOUND_MAX,&count)){
        if(errno!=E2BIG&&errno!=ENAMETOOLONG)rc=SO_IO;
        goto done;
    }
    rc=appid_at(root,s->executable,1,s->appid,1,clear);
    if(!rc&&(s->working_dir_root||*s->working_dir))
        rc=appid_at(root,s->working_dir_root?"":s->working_dir,0,s->appid,1,clear);
    for(unsigned i=0;i<count&&!rc;++i)rc=appid_at(root,paths[i],1,s->appid,0,clear);
done:
    memory_free(paths);close(root);return rc;
}
static int prepare_game(const SoLaunch *l,RuntimeLaunchSpec *s)
{
    SteamworksResult restore;
    /* Valve sees the library on C:. Native title-side consumers of the
     * working directory do not resolve Wine tables. Keep the game on Z:. */
    char library_dir[sizeof(s->windows_dir)];
    s->windows_dir[0]=0;
    so_stage(l,SO_STAGE_LINK);
    int link=runtime_prefix_steam_link(l->prefix,l->installdir,s->install_dir,library_dir,sizeof(library_dir));
    if(link)return link>0?SO_CONFLICT:errno==EFBIG||errno==ENOSPC?SO_LIMIT:SO_IO;
    so_stage(l,SO_STAGE_REGISTRY);
    if(runtime_prefix_steamclient(l->prefix,NULL,NULL,0)<0)return SO_IO;
    so_stage(l,SO_STAGE_RESTORE);
    if(steamworks_restore(s->install_dir,NULL,&restore)!=STEAMWORKS_OK)return SO_CONFLICT;
    so_stage(l,SO_STAGE_IDS);
    return so_game_ids(s,0);
}
/* A Home tile can reuse a previous opt-in without passing a token to the UI
 * or requiring a second CM session. The user must still be signed in to the
 * launcher as this owner. The helper signs in via Valve for the actual game. */
int so_prepare_tile(uint64_t owner,const SoLaunch *l,RuntimeLaunchSpec *spec)
{
    if(!l||!spec||!l->prefix||!l->parent||!so_person(owner)||!l->options.keep||
       l->options.mode==SO_OFF||l->social.count||l->social.join_friend)return SO_AUTH;
    RuntimeLaunchSpec copy=*spec;
    so_stage(l,SO_STAGE_PLAN);
    int rc=so_plan(&copy,l);if(rc)return rc;
    SoClient client;
    so_stage(l,SO_STAGE_CLEAN);
    if((rc=so_cleanup(l->prefix,l->parent,owner)))return rc;
    so_stage(l,SO_STAGE_VERIFY);
    if((rc=so_client_verify(l->parent,&client,l->options.mode,l->cancel)))return rc;
    so_stage(l,SO_STAGE_TILE);
    int p=so_root(l->prefix);if(p<0)return SO_IO;
    int d=so_dir(p,SO_SESSION,0);close(p);if(d<0)return SO_AUTH;
    int f=so_file(d,"online-session.txt");if(f<0){close(d);return SO_AUTH;}
    char text[12288];ssize_t n=read(f,text,sizeof(text));close(f);
    ShcSession hand={0};uint64_t id=0;int ceg=l->options.mode==SO_CEG;
    int ok=n>0&&n<(ssize_t)sizeof(text)&&ShcParseSession(text,(size_t)n,&hand)&&hand.keep&&
        hand.app_id==spec->appid&&hand.steam_id==owner&&!steam_native_token_identity(hand.token,&id)&&id==owner&&
        !strcmp(hand.client_sha256,ceg?client.dll32:client.dll64)&&(!ceg||!strcmp(hand.service_sha256,client.service))&&
        hand.invites==(int)l->options.invites&&hand.persona==(l->options.invisible?7u:1u)&&
        hand.notice==!!l->options.notice;
    /* Only the two-byte display language may change on a kept handoff. */
    if(ok&&hand.polish!=!!l->options.polish){
        text[n]=0;
        char *lang=strstr(text,"\nlang=");
        if(!lang||strncmp(lang+6,hand.polish?"pl\n":"en\n",3))ok=0;
        else{
            memcpy(lang+6,l->options.polish?"pl":"en",2);
            rc=so_atomic(d,"online-session.txt",text,(size_t)n);
        }
    }
    close(d);
    steam_secure_zero(text,sizeof(text));ShcWipeSession(&hand);
    if(rc)return rc;
    if(!ok)return so_cleanup(l->prefix,l->parent,0)?SO_IO:SO_AUTH;
    so_stage(l,SO_STAGE_LIBRARY);
    p=so_root(l->prefix);int r=so_root(l->parent);
    rc=p>=0&&r>=0?library(p,r,l,&copy):SO_IO;
    if(p>=0)close(p);
    if(r>=0)close(r);
    if(rc)return rc;
    if((rc=prepare_game(l,&copy))){(void)so_game_ids(&copy,1);return rc;}
    *spec=copy;return 0;
}

int so_prepare(SteamNative *s,const SoLaunch *l,RuntimeLaunchSpec *spec)
{
    if(!l||!spec||!l->prefix||!l->parent||!valid(&l->options)||!game_id_steam_appid(spec->appid))return SO_FORMAT;
    if(l->options.mode==SO_OFF){
        int clean_rc=so_cleanup(l->prefix,l->parent,0);
        int ids=so_game_ids(spec,1);
        return clean_rc?clean_rc:ids;
    }
    RuntimeLaunchSpec copy=*spec;
    so_stage(l,SO_STAGE_PLAN);
    int rc=so_plan(&copy,l);if(rc)return rc;
    so_stage(l,SO_STAGE_AUTH);
    const SoAccount *a=l->account;uint64_t id=0;
    if(!s||!a||!so_person(a->owner)||a->owner!=s->steamid||steam_native_ready(s)||s->playing_blocked||
       !clean(a->name,sizeof(a->name))||!clean(s->token,sizeof(s->token))||
       steam_native_token_identity(s->token,&id)||id!=a->owner||steam_native_owns_app(s,spec->appid)!=1)return SO_AUTH;
    char social[768],text[12288];SoClient client;
    so_stage(l,SO_STAGE_SOCIAL);
    if((rc=so_social(l->friends,id,spec->appid,&l->social,social,sizeof(social))))return rc;
    so_stage(l,SO_STAGE_VERIFY);
    if((rc=so_client_verify(l->parent,&client,l->options.mode,l->cancel?l->cancel:s->cancelled)))return rc;
    so_stage(l,SO_STAGE_CLEAN);
    if((rc=so_cleanup(l->prefix,l->parent,0)))return rc;
    so_stage(l,SO_STAGE_SESSION_DIR);
    int p=so_root(l->prefix),r=so_root(l->parent),d=-1;
    rc=SO_IO;
    if(p<0||r<0||(d=so_dir(p,SO_SESSION,1))<0||fchmod(d,0700))goto done;
    so_stage(l,SO_STAGE_LIBRARY);
    if((rc=library(p,r,l,&copy)))goto done;
    if((rc=prepare_game(l,&copy)))goto done;
    rc=SO_IO;
    if(*social){
        so_stage(l,SO_STAGE_INVITES);
        time_t now=time(NULL);if(now<=0)goto done;
        int n=snprintf(text,sizeof(text),"written=%" PRIu64 "\n%s",(uint64_t)now,social);
        if(n<0||n>=(int)sizeof(text)||so_atomic(d,"online-launch.txt",text,n))goto done;
    }
    so_stage(l,SO_STAGE_HANDOFF);
    static const char *const invites[]={"off","join","ask","show"};
    SoOptions o=l->options;
    time_t issued=time(NULL);
    if(issued<=0)goto done;
    int n=snprintf(text,sizeof(text),"written=%" PRIu64 "\napp_id=%u\nsteam_id=%" PRIu64 "\naccount_name=%s\nrefresh_token=%s\n"
        "persona=%s\ninvites=%s\nlang=%s\nkeep=%d\nchain=%d\nnotice=%d\nclient_sha256=%s\nservice_sha256=%s\n",
        (uint64_t)issued,copy.appid,id,a->name,s->token,o.invisible?"invisible":"online",invites[o.invites],o.polish?"pl":"en",
        !!o.keep,!!o.chain,!!o.notice,o.mode==SO_CEG?client.dll32:client.dll64,client.service);
    rc=SO_IO;
    if(n<0||n>=(int)sizeof(text)||so_stop(s->cancelled)||so_atomic(d,"online-session.txt",text,n))goto done;
    rc=0;*spec=copy;
done:
    steam_secure_zero(text,sizeof(text));steam_secure_zero(social,sizeof(social));
    if(d>=0){if(rc){so_remove(d,"online-launch.txt");(void)so_game_ids(&copy,1);}close(d);}
    if(p>=0)close(p);
    if(r>=0)close(r);
    return rc;
}
