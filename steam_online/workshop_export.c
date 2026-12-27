/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Workshop views for Valve and gbe_fork | Pliki Workshop dla Valve i gbe_fork */
#include "workshop_internal.h"
#include <stdarg.h>
#define VIEW_BYTES (4u<<20)
typedef struct { char *buf;size_t len;int error; } Text;
static void print(Text *t,const char *fmt,...)
{
    if(t->error)return;
    va_list ap;va_start(ap,fmt);int n=vsnprintf(t->buf+t->len,VIEW_BYTES-t->len,fmt,ap);va_end(ap);
    if(n<0||(size_t)n>=VIEW_BYTES-t->len)t->error=SO_LIMIT;else t->len+=n;
}
static void json(Text *t,const char *s)
{
    print(t,"\"");
    for(;*s;++s){
        unsigned char c=(unsigned char)*s;
        if(c<32)print(t,"\\u%04x",c);
        else print(t,"%s%c",c=='\\'||c=='"'?"\\":"",c);
    }
    print(t,"\"");
}
static int publish(int d,const char *file,Text *t,int remove)
{
    /* A crash between marker and data leaves both the previous and pending
     * digest valid. A hand-authored replacement is never ours to remove. */
    char marker[128],old[65]={0},next[65],pair[130]={0};unsigned char raw[32];
    snprintf(marker,sizeof(marker),".ps5pcgl-%s.sha256",file);
    if(t->error)return t->error;
    struct stat st;
    if(!fstatat(d,file,&st,AT_SYMLINK_NOFOLLOW)){
        if(!S_ISREG(st.st_mode)||st.st_size>VIEW_BYTES||so_hash(d,file,old))return SO_CONFLICT;
        int fd=so_file(d,marker);if(fd<0)return SO_CONFLICT;
        ssize_t n=read(fd,pair,sizeof(pair));close(fd);
        if(n!=sizeof(pair)||(memcmp(pair,old,65)&&memcmp(pair+65,old,65)))return SO_CONFLICT;
    }else if(errno!=ENOENT)return SO_IO;
    if(remove)return so_remove(d,file)||so_remove(d,marker)?SO_IO:0;
    runtime_sha256(t->buf,t->len,raw);runtime_sha256_hex(raw,next);
    if(!strcmp(next,old))return 0;
    memcpy(pair,old,65);memcpy(pair+65,next,65);
    if(so_game_atomic(d,marker,pair,sizeof(pair))||so_game_atomic(d,file,t->buf,t->len))return SO_IO;
    memset(pair,0,65);return so_game_atomic(d,marker,pair,sizeof(pair));
}
static int compare(const void *a,const void *b)
{
    uint64_t x=((const SoLocal *)a)->id,y=((const SoLocal *)b)->id;
    return (x>y)-(x<y);
}
static int by_hand(int settings,Text *t,uint64_t ids[SO_ITEMS],unsigned *n)
{
    int fd=so_dir(settings,"mods",0);
    if(fd<0)return errno==ENOENT?0:SO_IO;
    DIR *dir=fdopendir(fd);if(!dir){close(fd);return SO_IO;}
    int rc=0;
    for(;;){
        errno=0;struct dirent *e=readdir(dir);
        if(!e){if(errno)rc=SO_IO;break;}
        uint64_t id;struct stat st;
        if(so_number(e->d_name,&id)||!id||fstatat(fd,e->d_name,&st,AT_SYMLINK_NOFOLLOW)||!S_ISDIR(st.st_mode))continue;
        if(*n>=SO_ITEMS){rc=SO_LIMIT;break;}
        print(t,"%s\"%s\":{}",*n?",":"",e->d_name);ids[(*n)++]=id;
    }
    closedir(dir);return rc;
}
static int mods(int settings,int content,uint32_t app,const SoLocal *list,unsigned count,Text *t)
{
    t->len=0;print(t,"{\n");uint64_t ids[SO_ITEMS];unsigned manual=0,managed=0;
    int rc=by_hand(settings,t,ids,&manual);if(rc)return rc;
    for(unsigned i=0;i<count;++i){
        const SoLocal *v=list+i;unsigned k=0;
        while(k<manual&&ids[k]!=v->id)++k;
        if(k<manual)continue;
        char id[32];snprintf(id,sizeof(id),"%" PRIu64,v->id);
        SoInstalled r;if(so_ws_read(content,id,&r))return SO_IO;
        print(t,"%s\"%s\":{\"title\":",managed++||manual?",\n":"",id);json(t,v->title);
        print(t,",\"path\":\"C:\\\\Program Files (x86)\\\\Steam\\\\steamapps\\\\workshop\\\\content\\\\%u\\\\%s\"",app,id);
        uint64_t bytes=v->bytes;
        if(*r.primary){
            int d=so_dir(content,id,0);if(d<0)return SO_IO;
            struct stat st;
            if(!fstatat(d,r.primary,&st,AT_SYMLINK_NOFOLLOW)&&S_ISREG(st.st_mode)){
                print(t,",\"primary_filename\":");json(t,r.primary);bytes=(uint64_t)st.st_size;
            }
            close(d);
        }
        if(r.author)print(t,",\"steam_id_owner\":%" PRIu64,r.author);
        print(t,",\"primary_filesize\":%u,\"total_files_sizes\":%" PRIu64 ",\"time_updated\":%u,"
                "\"workshop_item_url\":\"https://steamcommunity.com/sharedfiles/filedetails/?id=%s\"}",
              bytes>INT32_MAX?INT32_MAX:(unsigned)bytes,v->bytes,v->updated,id);
    }
    print(t,"\n}\n");return publish(settings,"mods.json",t,!managed);
}
/* Valve may rewrite this file between sessions. Merge the sections owned by
 * the launcher and keep unrelated keys, details and manually placed entries.
 * Accept one well-formed AppWorkshop root for this app only. */
typedef struct {
    Text *t;
    const SoLocal *list;
    unsigned count;
    uint32_t app;
    uint64_t bytes;
    unsigned installed,found,skip;
    uint64_t *previous;
    unsigned previous_count;
} Merge;
static int managed(const Merge *m,uint64_t id)
{
    for(unsigned i=0;i<m->count;++i)if(m->list[i].id==id)return 1;
    for(unsigned i=0;i<m->previous_count;++i)if(m->previous[i]==id)return 1;
    return 0;
}
static void entries(Merge *m)
{
    for(unsigned i=0;i<m->count;++i){
        const SoLocal *v=m->list+i;
        print(m->t,"\"%" PRIu64 "\" { \"size\" \"%" PRIu64 "\" \"timeupdated\" \"%u\" \"manifest\" \"%" PRIu64 "\" }\n",
              v->id,v->bytes,v->updated,v->manifest);
    }
}
static int merge_field(void *context,int event,const SteamVdfNode *n)
{
    Merge *m=context;Text *t=m->t;
    if(n->truncated||!strcmp(n->key,"?"))return SO_FORMAT;
    if(m->skip){
        if(event==STEAM_VDF_CLOSE&&m->skip==n->depth)m->skip=0;
        return 0;
    }
    if(!n->depth&&!steam_vdf_key(n->key,"AppWorkshop"))return SO_FORMAT;
    if(n->depth==1){
        if(steam_vdf_key(n->key,"appid")){
            uint64_t id;
            if(event!=STEAM_VDF_VALUE||m->found++||so_number(n->value,&id)||id!=m->app)return SO_FORMAT;
        }else if(steam_vdf_key(n->key,"SizeOnDisk")||steam_vdf_key(n->key,"NeedsDownload"))
            return event==STEAM_VDF_VALUE?0:SO_FORMAT;
        else if(steam_vdf_key(n->key,"WorkshopItemsInstalled")){
            if(event==STEAM_VDF_VALUE)return SO_FORMAT;
            if(event==STEAM_VDF_OPEN&&m->installed++)return SO_FORMAT;
            if(event==STEAM_VDF_CLOSE)entries(m);
        }
    }
    if(n->depth==2&&event==STEAM_VDF_OPEN){
        uint64_t id=0;
        if(!so_number(n->key,&id)&&managed(m,id)){
            if(steam_vdf_key(n->path[1],"WorkshopItemsInstalled"))m->skip=n->depth;
            else if(steam_vdf_key(n->path[1],"WorkshopItemDetails")){
                unsigned i=0;while(i<m->count&&m->list[i].id!=id)++i;
                if(i==m->count)m->skip=n->depth;
            }
            if(m->skip)return 0;
        }
    }
    if(n->depth==3&&event==STEAM_VDF_VALUE&&steam_vdf_key(n->path[1],"WorkshopItemsInstalled")&&steam_vdf_key(n->key,"size")){
        uint64_t size;
        if(so_number(n->value,&size)||size>UINT64_MAX-m->bytes)return SO_FORMAT;
        m->bytes+=size;
    }
    if(event==STEAM_VDF_CLOSE){
        if(!n->depth){
            if(!m->installed){print(t,"\"WorkshopItemsInstalled\"\n{\n");entries(m);print(t,"}\n");}
            print(t,"\"SizeOnDisk\" \"%" PRIu64 "\"\n\"NeedsDownload\" \"0\"\n",m->bytes);
        }
        print(t,"}\n");
    }else{
        json(t,n->key);
        if(event==STEAM_VDF_OPEN)print(t,"\n{\n");
        else{print(t," ");json(t,n->value);print(t,"\n");}
    }
    return t->error;
}
static int acf(int w,uint32_t app,const SoLocal *list,unsigned count,Text *t)
{
    char name[64],ids[64];snprintf(name,sizeof(name),"appworkshop_%u.acf",app);
    snprintf(ids,sizeof(ids),".ps5pcgl-%u.items",app);
    uint64_t prior[2*SO_ITEMS];Merge m={.t=t,.list=list,.count=count,.app=app,.previous=prior};
    for(unsigned i=0;i<count;++i)m.bytes+=list[i].bytes;
    int fd=so_file(w,ids);
    if(fd>=0){
        ssize_t n=read(fd,prior,sizeof(prior));char extra;
        int ok=n>=0&&n%8==0&&read(fd,&extra,1)==0;close(fd);
        if(!ok)return SO_CONFLICT;
        m.previous_count=(unsigned)n/8;
    }else if(errno!=ENOENT)return SO_CONFLICT;
    if(!m.previous_count&&!count)return 0;
    fd=so_file(w,name);
    if(fd>=0){
        struct stat st;
        if(fstat(fd,&st)||st.st_size<=0||st.st_size>VIEW_BYTES){close(fd);return SO_CONFLICT;}
        size_t size=(size_t)st.st_size;
        unsigned char *data=memory_alloc(size);
        if(!data){close(fd);return SO_LIMIT;}
        int ok=read(fd,data,size)==(ssize_t)size&&!steam_vdf_walk((SteamSlice){data,size},4096,merge_field,&m)&&m.found;
        close(fd);memory_free(data);
        if(!ok)return SO_CONFLICT;
    }else if(errno==ENOENT){
        print(t,"\"AppWorkshop\"\n{\n\"appid\" \"%u\"\n\"SizeOnDisk\" \"%" PRIu64 "\"\n"
             "\"NeedsUpdate\" \"0\"\n\"NeedsDownload\" \"0\"\n\"TimeLastUpdated\" \"0\"\n"
             "\"TimeLastAppRan\" \"0\"\n\"LastBuildID\" \"0\"\n\"WorkshopItemsInstalled\"\n{\n",app,m.bytes);
        entries(&m);print(t,"}\n\"WorkshopItemDetails\" {}\n}\n");
    }else return SO_CONFLICT;
    if(t->error)return t->error;
    /* A cut on either side of the ACF rename must leave every published
     * entry in the ownership file. Only shrink it after publication. */
    unsigned used=m.previous_count;
    for(unsigned i=0;i<count;++i){
        unsigned j=0;while(j<used&&prior[j]!=list[i].id)++j;
        if(j<used)continue;
        if(used==2*SO_ITEMS)return SO_LIMIT;
        prior[used++]=list[i].id;
    }
    if(so_atomic(w,ids,prior,used*sizeof(*prior))||so_atomic(w,name,t->buf,t->len))return SO_IO;
    for(unsigned i=0;i<count;++i)prior[i]=list[i].id;
    return so_atomic(w,ids,prior,count*sizeof(*prior));
}

int so_workshop_export(const SoWorkshop *job,const char *settings)
{
    SoLocal *list=memory_calloc(SO_ITEMS,sizeof(*list));Text t={.buf=memory_alloc(VIEW_BYTES)};
    unsigned count=0;int d=-1,w=-1,rc=SO_LIMIT;
    if(!list||!t.buf)goto done;
    if((rc=so_workshop_list(job,list,SO_ITEMS,&count))||(rc=so_ws_directory(job,&w,&d)))goto done;
    qsort(list,count,sizeof(*list),compare);
    rc=acf(w,job->app,list,count,&t);
    if(settings){
        int fd=so_root(settings);int result=fd<0?SO_IO:mods(fd,d,job->app,list,count,&t);
        if(fd>=0)close(fd);
        if(!rc)rc=result;
    }
done:
    if(w>=0)close(w);
    if(d>=0)close(d);
    memory_free(list);memory_free(t.buf);return rc;
}
