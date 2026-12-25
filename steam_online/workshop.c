/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Workshop item lifecycle | Lokalny stan i aktualizacje elementów Workshop */
#include "workshop_internal.h"
#include "steam_depot.h"

static const unsigned char version[8]={'P','C','G','L','W','S',1,0};
static void key(char name[32],uint64_t id){snprintf(name,32,"%" PRIu64,id);}
static int exists(int dir,const char *name)
{
    struct stat st;return !fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)||errno!=ENOENT;
}
int so_ws_read(int dir,const char *name,SoInstalled *record)
{
    int d=so_dir(dir,name,0);if(d<0)return errno==ENOENT?STEAM_IO_NOT_FOUND:SO_CONFLICT;
    int fd=so_file(d,SO_WS_MARK);close(d);
    if(fd<0)return SO_CONFLICT;
    unsigned char extra;
    int ok=read(fd,record,sizeof(*record))==sizeof(*record)&&read(fd,&extra,1)==0;close(fd);
    if(!ok||memcmp(record->version,version,8)||!record->local.id||!record->local.manifest||
       !memchr(record->local.title,0,sizeof(record->local.title))||!memchr(record->primary,0,sizeof(record->primary))||
       !so_person(record->owner)||!game_id_steam_appid(record->app)||record->local.bytes>SO_WS_LIMIT||
       (*record->primary&&!so_part(record->primary))||steam_vdf_clean_name(record->local.title,0))return SO_CONFLICT;
    return 0;
}
/* TRASH is reserved for detached, already verified directories. Its contents
 * no longer need a marker, even if a cut interrupted the recursive unlink. */
static int trash(int dir,const char *name)
{
    if(renameat(dir,name,dir,SO_WS_TRASH))return SO_IO;
    return so_tree(dir,SO_WS_TRASH,32);
}
static int recover(int dir,uint32_t app)
{
    if(so_tree(dir,SO_WS_TRASH,32))return SO_IO;
    if(exists(dir,SO_WS_OLD)){
        SoInstalled old;
        if(so_ws_read(dir,SO_WS_OLD,&old)||old.app!=app)return SO_CONFLICT;
        char id[32];key(id,old.local.id);
        if(!exists(dir,id)){
            if(renameat(dir,SO_WS_OLD,dir,id))return SO_IO;
        }else{
            SoInstalled now;
            if(so_ws_read(dir,id,&now)||now.owner!=old.owner||now.local.id!=old.local.id||now.app!=app)return SO_CONFLICT;
            if(trash(dir,SO_WS_OLD))return SO_IO;
        }
    }
    if(!exists(dir,SO_WS_STAGE))return 0;
    int d=so_dir(dir,SO_WS_STAGE,0);if(d<0)return SO_CONFLICT;
    int marker=so_file(d,".ps5pcgl-part");
    unsigned char tag[9];
    int partial=marker>=0&&read(marker,tag,sizeof(tag))==8&&!memcmp(tag,version,8);
    if(marker>=0)close(marker);
    SoInstalled item;
    if(!partial&&(so_ws_read(dir,SO_WS_STAGE,&item)||item.app!=app)){
        /* The first atomic marker write may have stopped before its rename.
         * rmdir refuses a foreign, nonempty directory. */
        int rc=so_remove(d,"..ps5pcgl-part.new");close(d);
        if(rc)return rc;
        if(!unlinkat(dir,SO_WS_STAGE,AT_REMOVEDIR))return 0;
        return errno==ENOTEMPTY||errno==EEXIST?SO_CONFLICT:SO_IO;
    }
    close(d);
    return trash(dir,SO_WS_STAGE);
}
int so_ws_directory(const SoWorkshop *job,int *workshop,int *content)
{
    if(!job||!so_person(job->owner)||!game_id_steam_appid(job->app))return SO_FORMAT;
    int p=so_root(job->prefix);if(p<0)return SO_IO;
    int w=so_dir(p,SO_WS,1);close(p);if(w<0)return SO_IO;
    char path[40];snprintf(path,sizeof(path),"content/%u",job->app);
    int d=so_dir(w,path,1);int rc=d<0?SO_IO:recover(d,job->app);
    if(rc){close(w);if(d>=0)close(d);return rc;}
    *workshop=w;*content=d;return 0;
}
static int local(int dir,const SoWorkshop *job,uint64_t id,SoInstalled *r)
{
    char name[32];key(name,id);
    int rc=so_ws_read(dir,name,r);
    if(rc)return rc;
    return r->local.id==id&&r->owner==job->owner&&r->app==job->app?0:SO_CONFLICT;
}
static int list_items(int dir,const SoWorkshop *job,SoLocal *out,unsigned cap,unsigned *count)
{
    *count=0;
    int fd=openat(dir,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return SO_IO;
    DIR *d=fdopendir(fd);if(!d){close(fd);return SO_IO;}
    int rc=0;unsigned visited=0;
    for(;;){
        errno=0;struct dirent *e=readdir(d);
        if(!e){if(errno)rc=SO_IO;break;}
        if(++visited>8192){rc=SO_LIMIT;break;}
        SoInstalled r;uint64_t id;
        if(*e->d_name=='0'||so_number(e->d_name,&id)||!id||local(dir,job,id,&r))continue;
        if(*count==cap){rc=SO_LIMIT;break;}
        out[(*count)++]=r.local;
    }
    closedir(d);return rc;
}
int so_workshop_list(const SoWorkshop *job,SoLocal *out,unsigned cap,unsigned *count)
{
    if(!count||!out)return SO_FORMAT;
    *count=0;int d,w,rc=so_ws_directory(job,&w,&d);if(rc)return rc;
    rc=list_items(d,job,out,cap,count);close(d);close(w);return rc;
}
static void off_name(char name[80],const SoWorkshop *j,uint64_t id)
{
    snprintf(name,80,".off-%" PRIu64 "-%" PRIu64,j->owner,id);
}
int so_workshop_enabled(const SoWorkshop *j,uint64_t id,int *enabled)
{
    if(!id||!enabled)return SO_FORMAT;
    int d,w,rc=so_ws_directory(j,&w,&d);if(rc)return rc;
    char name[80];off_name(name,j,id);*enabled=!exists(d,name);
    close(d);close(w);return 0;
}
int so_ws_legacy_url(const char *url,char host[128],const char **path,char digest[41])
{
    const char domain[]="steamusercontent.com";
    if(strncmp(url,"https://",8))return SO_FORMAT;
    const char *h=url+8,*p=strchr(h,'/');if(!p||strncmp(p,"/ugc/",5))return SO_FORMAT;
    size_t n=(size_t)(p-h),m=sizeof(domain)-1;
    if(n>=128||n<m||memcmp(p-m,domain,m)||(n!=m&&(n<=m+1||p[-(int)m-1]!='.')))return SO_FORMAT;
    memcpy(host,h,n);host[n]=0;
    if(strspn(host,"abcdefghijklmnopqrstuvwxyz0123456789-.")!=n||host[0]=='.'||strstr(host,".."))return SO_FORMAT;
    *path=p;p+=5;n=strspn(p,"0123456789");
    if(!n||n>20||p[n]!='/')return SO_FORMAT;
    p+=n+1;
    if(strspn(p,"0123456789ABCDEFabcdef")!=40||(p[40]&&strcmp(p+40,"/")))return SO_FORMAT;
    for(unsigned i=0;i<40;++i)digest[i]=(char)(p[i]>='A'&&p[i]<='F'?p[i]+32:p[i]);
    digest[40]=0;return 0;
}
static int prune_parts(int dir,const SoWorkshop *job,const SoSubscriptions *l,uint64_t removed)
{
    if(!l->complete||l->received!=l->total)return 0;
    char (*keep)[41]=memory_alloc(SO_ITEMS*sizeof(*keep));if(!keep)return SO_LIMIT;
    unsigned n=0;
    for(unsigned i=0;i<l->count;++i){
        const SoItem *item=&l->items[i];char host[128];const char *path;
        if(!item->legacy||item->id==removed)continue;
        /* A malformed reference is not evidence that a partial is stale. */
        if(!memchr(item->url,0,sizeof(item->url))||so_ws_legacy_url(item->url,host,&path,keep[n])){
            memory_free(keep);return 0;
        }
        ++n;
    }
    int rc=so_prune_parts(dir,".ps5pcgl-",keep,n,job->cancel);
    memory_free(keep);return rc;
}
int so_workshop_prune(const SoWorkshop *job,const SoSubscriptions *l,uint64_t removed)
{
    if(!job||!l||l->count>SO_ITEMS||!l->pages||l->app!=job->app||l->owner!=job->owner)return SO_FORMAT;
    int w,d,rc=so_ws_directory(job,&w,&d);if(rc)return rc;
    rc=prune_parts(d,job,l,removed);close(d);close(w);return rc;
}
static int discard(int d,const SoWorkshop *j,uint64_t id)
{
    SoInstalled r;int rc=local(d,j,id,&r);
    if(rc)return rc==STEAM_IO_NOT_FOUND?0:rc;
    char keyname[32];key(keyname,id);
    /* Once detached, any interrupted deletion is finished by recover(). */
    return trash(d,keyname);
}
int so_workshop_remove(const SoWorkshop *j,uint64_t id)
{
    if(!id)return SO_FORMAT;
    int d,w,rc=so_ws_directory(j,&w,&d);if(rc)return rc;
    rc=discard(d,j,id);close(d);close(w);return rc;
}
int so_workshop_enable(const SoWorkshop *j,uint64_t id,int enabled)
{
    if(!id)return SO_FORMAT;
    int d,w,rc=so_ws_directory(j,&w,&d);if(rc)return rc;
    char name[80];off_name(name,j,id);
    if(enabled)rc=so_remove(d,name);
    else if(!(rc=so_atomic(d,name,"off\n",4)))rc=discard(d,j,id);
    close(d);close(w);return rc;
}
static int install(int dir,const SoWorkshop *j,SteamNative *s,uint32_t depot,const SoItem *item,int update)
{
    if(mkdirat(dir,SO_WS_STAGE,0700))return SO_IO;
    int stage=so_dir(dir,SO_WS_STAGE,0);if(stage<0)return SO_IO;
    if(so_atomic(stage,".ps5pcgl-part",version,8)){
        close(stage);trash(dir,SO_WS_STAGE);return SO_IO;
    }
    SoInstalled r={.owner=j->owner,.app=j->app,.author=item->author,
        .local={.id=item->id,.manifest=item->manifest,.updated=item->updated}};
    memcpy(r.version,version,8);memcpy(r.local.title,item->title,sizeof(r.local.title));
    int rc=so_ws_download(j,s,depot,item,dir,stage,&r);
    if(!rc&&so_stop(j->cancel))rc=SO_CANCEL;
    if(!rc)rc=so_atomic(stage,SO_WS_MARK,&r,sizeof(r));
    if(!rc)rc=so_remove(stage,".ps5pcgl-part");
    close(stage);
    char id[32];key(id,item->id);
    if(!rc&&update){
        SoInstalled prior;
        if(local(dir,j,item->id,&prior)||renameat(dir,id,dir,SO_WS_OLD))rc=SO_IO;
    }
    if(!rc&&(exists(dir,id)||renameat(dir,SO_WS_STAGE,dir,id))){
        if(update&&!exists(dir,id))renameat(dir,SO_WS_OLD,dir,id);
        rc=SO_IO;
    }
    if(rc){if(trash(dir,SO_WS_STAGE))rc=SO_IO;}
    else if(update&&trash(dir,SO_WS_OLD))rc=SO_IO;
    return rc;
}
static void failure(SoReport *r,int rc){if(!r->failed++)r->first_error=rc;}
int so_workshop_sync(const SoWorkshop *j,SteamNative *s,const SoSubscriptions *l,SoReport *report)
{
    if(!report)return SO_FORMAT;
    *report=(SoReport){0};
    if(!j||!j->cancel||!s||!l||l->count>SO_ITEMS||!l->pages||!l->depot||j->app!=l->app||
        j->owner!=l->owner||s->steamid!=j->owner||steam_native_ready(s)||steam_native_owns_app(s,j->app)!=1)return SO_AUTH;
    int d,w,rc=so_ws_directory(j,&w,&d);if(rc)return rc;
    SoLocal *before=memory_calloc(SO_ITEMS,sizeof(SoLocal));unsigned n=0;
    if(!before){rc=SO_LIMIT;goto done;}
    if((rc=list_items(d,j,before,SO_ITEMS,&n)))goto done;
    for(unsigned i=0;i<l->count;++i){
        if(so_stop(j->cancel)){rc=SO_CANCEL;goto done;}
        const SoItem *item=&l->items[i];SoInstalled r;
        char off[80];off_name(off,j,item->id);
        int state=local(d,j,item->id,&r);
        if(state==SO_CONFLICT){++report->manual;continue;}
        if(exists(d,off)){
            if(state)++report->skipped;
            else if(discard(d,j,item->id)){failure(report,SO_IO);rc=SO_IO;goto done;}
            else ++report->removed;
            continue;
        }
        if(item->banned||!item->manifest){++report->skipped;continue;}
        if(!state&&item->manifest==r.local.manifest&&item->updated==r.local.updated){++report->kept;continue;}
        int err=install(d,j,s,l->depot,item,!state);
        if(err){
            failure(report,err);
            if(err==SO_CANCEL||err==SO_IO){rc=err;goto done;}
            /* A depot can be denied for just one item. Stop if the session
             * itself is no longer usable or belongs to a different owner. */
            if(so_stop(j->cancel)){rc=SO_CANCEL;goto done;}
            if(s->steamid!=j->owner||steam_native_ready(s)){rc=SO_AUTH;goto done;}
        }else if(state)++report->downloaded;
        else ++report->updated;
    }
    /* A missing subscription is evidence only after a complete, successful pass. */
    if(l->complete&&l->received==l->total&&!report->failed)for(unsigned i=0;i<n;++i){
        if(so_stop(j->cancel)){rc=SO_CANCEL;goto done;}
        unsigned k=0;while(k<l->count&&l->items[k].id!=before[i].id)++k;
        if(k!=l->count)continue;
        if(discard(d,j,before[i].id)){failure(report,SO_IO);rc=SO_IO;goto done;}
        ++report->removed;
    }
    rc=prune_parts(d,j,l,0);
    if(!rc)rc=report->first_error;
done:
    memory_free(before);close(d);close(w);return rc;
}
