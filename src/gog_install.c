/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(gog): GOG install orchestration: builds, depots, dependencies | Orkiestracja instalacji GOG: buildy, depoty, zależności
 * GOG install orchestration (gog_install.h, docs/GOG_INSTALL.md). Behaviour follows the public descriptions in
 * GOG_DESIGN §3-4 (gogdl managers/v2.py, dependencies.py, launch.py; Heroic types/gog.ts); written from scratch. */
#include "gog_install.h"
#include "gog_cdn.h"
#include "gog_auth.h"
#include "md5_hash.h"
#include "gog_library.h"
#include "memory_budget.h"
#include "steam_cdn.h"
#include "steam_transport.h"
#include "storage_targets.h"
#include "gog_json.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
void gog_plan_free(GogPlan *p){if(!p)return;gog_meta_free(&p->meta);if(p->owned){wipe(p->owned,(size_t)p->owned_count*sizeof(uint64_t));memory_free(p->owned);}wipe(p,sizeof(*p));}
uint64_t gog_install_gid(const unsigned char d[16]){uint64_t g=0;for(int i=7;i>=0;--i)g=g<<8|d[i];return g?g:1;}
static size_t headroom(void){MemoryStats m;memory_stats(&m);uint64_t f=APP_MEMORY_LIMIT>m.current?APP_MEMORY_LIMIT-m.current:0,keep=8u*1024u*1024u;return f>keep?(size_t)(f-keep):0;}

/* ---- HTTP ---- */
static int get(const char *host,const char *path,const char *token,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size,int *status){
    *body=NULL;*size=0;char headers[GOG_TOKEN_MAX+160];
    int n=token?snprintf(headers,sizeof(headers),"Authorization: Bearer %s\r\nUser-Agent: " GOG_USER_AGENT "\r\n",token):snprintf(headers,sizeof(headers),"User-Agent: " GOG_USER_AGENT "\r\n");
    if(n<0||(size_t)n>=sizeof(headers)){wipe(headers,sizeof(headers));return EPIC_INSTALL_E_ARGUMENT;}
    atomic_int local;atomic_init(&local,0);int st=0;
    int rc=steam_http_get_headers(host,path,"application/json",headers,limit,cancel?cancel:&local,body,size,&st);
    wipe(headers,sizeof(headers));if(status)*status=st;
    if(rc){if(*body){wipe(*body,*size);memory_free(*body);*body=NULL;}*size=0;}
    if(rc==STEAM_IO_CANCELLED)return EPIC_INSTALL_E_CANCELLED;if(rc==STEAM_IO_LIMIT)return limit<headroom()?EPIC_INSTALL_E_RESPONSE:EPIC_INSTALL_E_MEMORY;
    if(rc==STEAM_IO_PROTOCOL)return EPIC_INSTALL_E_RESPONSE;if(rc)return EPIC_INSTALL_E_NETWORK;
    int r=st==200?0:st==401||st==403?EPIC_INSTALL_E_AUTH:st==404?EPIC_INSTALL_E_NOT_FOUND:st==429||st>=500?EPIC_INSTALL_E_SERVER:EPIC_INSTALL_E_RESPONSE;
    if(r&&*body){wipe(*body,*size);memory_free(*body);*body=NULL;*size=0;}
    return r;
}
/* Public CDN body (meta, depot manifests, dependency repository; up to GOG_DEPOT_MANIFEST_COMPRESSED_MAX, above the 8 MiB
 * of steam_http_get_headers): steam_cdn with a host connection, no credentials. Codes as get(). */
static int cdn_get(const char *host,const char *path,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size,int *status){
    *body=NULL;*size=0;if(status)*status=0;atomic_int local;atomic_init(&local,0);
    SteamCdn *c=steam_cdn_create_host(host,cancel?cancel:&local);if(!c)return EPIC_INSTALL_E_MEMORY;
    int st=0,rc=steam_cdn_get(c,path,limit,body,size,&st);steam_cdn_destroy(c);if(status)*status=st;
    if(rc){if(*body){wipe(*body,*size);memory_free(*body);*body=NULL;}*size=0;}
    if(rc==STEAM_IO_CANCELLED)return EPIC_INSTALL_E_CANCELLED;if(rc==STEAM_IO_LIMIT)return limit<headroom()?EPIC_INSTALL_E_RESPONSE:EPIC_INSTALL_E_MEMORY;
    if(rc==STEAM_IO_PROTOCOL)return EPIC_INSTALL_E_RESPONSE;if(rc)return EPIC_INSTALL_E_NETWORK;
    int r=st==200?0:st==401||st==403?EPIC_INSTALL_E_AUTH:st==404?EPIC_INSTALL_E_NOT_FOUND:st==429||st>=500?EPIC_INSTALL_E_SERVER:EPIC_INSTALL_E_RESPONSE;
    if(r&&*body){wipe(*body,*size);memory_free(*body);*body=NULL;*size=0;}
    return r;
}
static void drop(unsigned char *b,size_t n){if(b){wipe(b,n);memory_free(b);}}
static int token_ok(const char *t){size_t n=t?strlen(t):0;if(!n||n>GOG_TOKEN_MAX)return 0;for(size_t i=0;i<n;++i)if((unsigned char)t[i]<=32||(unsigned char)t[i]>126)return 0;return 1;}
/* "https://host/path" -> host, path. */
static int split(const char *url,char host[128],char *path,size_t cap){
    if(strncmp(url,"https://",8))return -1;const char *h=url+8,*s=strchr(h,'/');if(!s||s==h||(size_t)(s-h)>=128||strlen(s)>=cap)return -1;
    memcpy(host,h,(size_t)(s-h));host[s-h]=0;memcpy(path,s,strlen(s)+1);return 0;
}
/* {"owned":[id,...]} -> sorted unique ids (managed). */
static int parse_owned(const char *json,size_t n,uint64_t **out,unsigned *count){
    *out=NULL;*count=0;int oom=0;cJSON *root=gog_json_parse(json,n,&oom);const cJSON *a=cJSON_IsObject(root)?cJSON_GetObjectItemCaseSensitive(root,"owned"):NULL,*x;
    if(!cJSON_IsArray(a)){cJSON_Delete(root);return oom?EPIC_INSTALL_E_MEMORY:EPIC_INSTALL_E_RESPONSE;}
    int total=cJSON_GetArraySize(a);if(total>(int)GOG_OWNED_MAX){cJSON_Delete(root);return EPIC_INSTALL_E_RESPONSE;}
    uint64_t *v=memory_alloc((size_t)(total?total:1)*sizeof(uint64_t));if(!v){cJSON_Delete(root);return EPIC_INSTALL_E_MEMORY;}unsigned k=0;
    cJSON_ArrayForEach(x,a){if(cJSON_IsNumber(x)&&x->valuedouble>=1&&x->valuedouble<=(double)GOG_PRODUCT_ID_MAX&&x->valuedouble==(double)(uint64_t)x->valuedouble)v[k++]=(uint64_t)x->valuedouble;}
    cJSON_Delete(root);
    for(unsigned i=1;i<k;++i){uint64_t t=v[i];unsigned j=i;while(j&&v[j-1]>t){v[j]=v[j-1];--j;}v[j]=t;}   /* small lists; insertion sort */
    unsigned u=0;for(unsigned i=0;i<k;++i)if(!u||v[u-1]!=v[i])v[u++]=v[i];
    *out=v;*count=u;return 0;
}
/* Selection + product slots + digest. */
static int select_depots(GogPlan *p){
    char chosen[GOG_LANGUAGE_MAX];int n=gog_meta_select(&p->meta,p->language,p->owned,p->owned_count,chosen);
    if(n<0)return EPIC_INSTALL_E_NOT_FOUND;memcpy(p->language,chosen,sizeof(chosen));
    p->product_count=0;p->products[p->product_count++]=p->meta.base_product;Md5 md;md5_init(&md);
    for(unsigned i=0;i<p->meta.depot_count;++i){const GogDepot *d=&p->meta.depots[i];if(!d->selected)continue;
        unsigned k=0;while(k<p->product_count&&p->products[k]!=d->product)++k;
        if(k==p->product_count){if(p->product_count>=GOG_SOURCE_SLOTS)return EPIC_INSTALL_E_RESPONSE;p->products[p->product_count++]=d->product;}
        md5_update(&md,d->manifest,32);}
    md5_final(&md,p->digest);return 0;
}
int gog_install_resolve(const char *token,uint64_t product,const char *language,atomic_int *cancel,GogPlan *p,int *status,int *stage){
    if(status)*status=0;if(stage)*stage=0;if(!p)return EPIC_INSTALL_E_ARGUMENT;memset(p,0,sizeof(*p));
    if(!token_ok(token)||!product||product>GOG_PRODUCT_ID_MAX)return EPIC_INSTALL_E_ARGUMENT;
    p->product=product;snprintf(p->language,sizeof(p->language),"%s",language&&*language?language:"en-US");
    char path[192],host[128],*mpath=memory_alloc(GOG_LINK_MAX);unsigned char *body=NULL;size_t size=0;int rc;
    if(!mpath)return EPIC_INSTALL_E_MEMORY;
    /* 1. builds */
    if(stage)*stage=1;snprintf(path,sizeof(path),"/products/%" PRIu64 "/os/windows/builds?generation=2",product);
    rc=get(GOG_CONTENT_HOST,path,token,GOG_BUILDS_MAX,cancel,&body,&size,status);
    if(!rc){int b=gog_parse_builds((const char *)body,size,&p->build,NULL);drop(body,size);body=NULL;
        rc=b==GOG_MANIFEST_E_NO_BUILD?GOG_INSTALL_E_NO_BUILD:b==GOG_MANIFEST_E_GENERATION?GOG_INSTALL_E_GENERATION:b?EPIC_INSTALL_E_RESPONSE:p->build.generation==1?GOG_INSTALL_E_LEGACY:0;}
    else if(rc==EPIC_INSTALL_E_NOT_FOUND)rc=GOG_INSTALL_E_NO_BUILD;
    /* 2. meta (public CDN, gzip/zlib or JSON) */
    if(!rc){if(stage)*stage=2;
        if(split(p->build.link,host,mpath,GOG_LINK_MAX))rc=EPIC_INSTALL_E_RESPONSE;
        else rc=cdn_get(host,mpath,GOG_META_COMPRESSED_MAX,cancel,&body,&size,status);
        if(!rc){int m=gog_parse_meta(body,size,&p->meta);drop(body,size);body=NULL;rc=m==GOG_MANIFEST_E_ALLOC?EPIC_INSTALL_E_MEMORY:m?EPIC_INSTALL_E_MANIFEST:0;
            if(!rc&&p->meta.base_product!=product)rc=EPIC_INSTALL_E_MANIFEST;}}
    /* 3. owned products (DLC) */
    if(!rc){if(stage)*stage=3;rc=get(GOG_EMBED_HOST_INSTALL,"/user/data/games",token,GOG_OWNED_LIMIT,cancel,&body,&size,status);
        if(!rc){rc=parse_owned((const char *)body,size,&p->owned,&p->owned_count);drop(body,size);body=NULL;}}
    if(!rc){if(stage)*stage=4;rc=select_depots(p);}
    memory_free(mpath);
    if(rc){int keep_status=status?*status:0;gog_plan_free(p);if(status)*status=keep_status;}
    return rc;
}
int gog_install_drop_product(GogPlan *p,uint64_t product){
    if(!p||!p->meta.depots||product==p->meta.base_product)return EPIC_INSTALL_E_ARGUMENT;
    unsigned k=0;for(unsigned i=0;i<p->owned_count;++i)if(p->owned[i]!=product)p->owned[k++]=p->owned[i];p->owned_count=k;
    return select_depots(p);
}
int gog_install_dependencies(GogPlan *p,atomic_int *cancel,int *status){
    if(status)*status=0;if(!p)return EPIC_INSTALL_E_ARGUMENT;p->dep_count=p->redist_skipped=0;memset(p->dep_digest,0,16);
    if(!p->meta.dependency_count)return 0;
    unsigned char *body=NULL,*text=NULL;size_t size=0,tn=0;char host[128],*path=memory_alloc(GOG_LINK_MAX);if(!path)return EPIC_INSTALL_E_MEMORY;
    int rc=get(GOG_CONTENT_HOST,"/dependencies/repository?generation=2",NULL,64u*1024u,cancel,&body,&size,status);cJSON *root=NULL;int oom=0;
    if(!rc){root=gog_json_parse((const char *)body,size,&oom);drop(body,size);body=NULL;
        const cJSON *l=cJSON_IsObject(root)?cJSON_GetObjectItemCaseSensitive(root,"repository_manifest"):NULL;
        if(!cJSON_IsString(l)||split(l->valuestring,host,path,GOG_LINK_MAX)||(strlen(host)<9||(strcmp(host+strlen(host)-8,".gog.com")&&strcmp(host+strlen(host)-8,".gcdn.co"))))rc=oom?EPIC_INSTALL_E_MEMORY:EPIC_INSTALL_E_RESPONSE;
        cJSON_Delete(root);root=NULL;}
    if(!rc)rc=cdn_get(host,path,GOG_DEP_REPO_MAX,cancel,&body,&size,status);
    memory_free(path);
    if(!rc){int g=gog_inflate_json(body,size,GOG_DEP_REPO_MAX,&text,&tn);drop(body,size);body=NULL;if(g)return g==GOG_MANIFEST_E_ALLOC?EPIC_INSTALL_E_MEMORY:EPIC_INSTALL_E_RESPONSE;
        root=gog_json_parse((const char *)text,tn,&oom);drop(text,tn);}
    if(rc)return rc;
    const cJSON *depots=cJSON_IsObject(root)?cJSON_GetObjectItemCaseSensitive(root,"depots"):NULL,*d;
    if(!cJSON_IsArray(depots)||cJSON_GetArraySize(depots)>(int)GOG_DEP_REPO_DEPOTS){cJSON_Delete(root);return oom?EPIC_INSTALL_E_MEMORY:EPIC_INSTALL_E_RESPONSE;}
    Md5 md;md5_init(&md);
    for(unsigned k=0;k<p->meta.dependency_count;++k){const char *want=p->meta.dependencies[k];
        cJSON_ArrayForEach(d,depots){
            const cJSON *id=cJSON_GetObjectItemCaseSensitive(d,"dependencyId"),*man=cJSON_GetObjectItemCaseSensitive(d,"manifest"),*exe=cJSON_GetObjectItemCaseSensitive(d,"executable");
            if(!cJSON_IsString(id)||strcmp(id->valuestring,want))continue;
            const cJSON *ep=cJSON_IsObject(exe)?cJSON_GetObjectItemCaseSensitive(exe,"path"):NULL;const char *x=cJSON_IsString(ep)?ep->valuestring:"";
            if(!strncasecmp(x,"__redist",8)){++p->redist_skipped;break;}   /* system installers: the runtime's prefix has them */
            char g[64];if(!cJSON_IsString(man)||gog_galaxy_path(man->valuestring,g,sizeof(g))<0||p->dep_count>=GOG_DEPENDENCIES_MAX)break;
            GogDependency *o=&p->deps[p->dep_count++];snprintf(o->id,sizeof(o->id),"%s",want);memcpy(o->manifest,man->valuestring,33);
            const cJSON *s=cJSON_GetObjectItemCaseSensitive(d,"size"),*cs=cJSON_GetObjectItemCaseSensitive(d,"compressedSize");
            o->size=cJSON_IsNumber(s)&&s->valuedouble>=0?(uint64_t)s->valuedouble:0;o->compressed_size=cJSON_IsNumber(cs)&&cs->valuedouble>=0?(uint64_t)cs->valuedouble:0;
            md5_update(&md,o->manifest,32);break;}
    }
    md5_final(&md,p->dep_digest);cJSON_Delete(root);return 0;
}

/* ---- model ---- */
typedef struct {const GogDepotManifest *m;unsigned d;uint32_t f;} Ent;
static int ent_fold(const void *a,const void *b){const Ent *x=a,*y=b;int r=storage_name_compare_fold(x->m->files[x->f].name,y->m->files[y->f].name);if(r)return r;if(x->d!=y->d)return x->d<y->d?-1:1;return x->f<y->f?-1:x->f>y->f;}
static int ent_name(const void *a,const void *b){const Ent *x=a,*y=b;return strcmp(x->m->files[x->f].name,y->m->files[y->f].name);}
typedef struct {EpicManifestGuid g;const GogChunk *c;uint32_t part;uint8_t slot;} Cref;
static int guid_cmp(const EpicManifestGuid *a,const EpicManifestGuid *b){for(int i=0;i<4;++i)if(a->v[i]!=b->v[i])return a->v[i]<b->v[i]?-1:1;return 0;}
static int cref_cmp(const void *a,const void *b){const Cref *x=a,*y=b;int r=guid_cmp(&x->g,&y->g);return r?r:(x->part>y->part)-(x->part<y->part);}
int gog_install_model(const GogDepotManifest *const *dm,const uint8_t *slot,unsigned n,const unsigned char digest[16],EpicManifest *out){
    if(!out)return EPIC_MANIFEST_E_ARGS;memset(out,0,sizeof(*out));if(!dm||!slot||!digest)return EPIC_MANIFEST_E_ARGS;
    uint64_t total=0;for(unsigned i=0;i<n;++i)if(dm[i])total+=dm[i]->file_count;
    if(total>EPIC_MANIFEST_MAX_FILES*4ull)return EPIC_MANIFEST_E_LIMIT;
    Ent *e=memory_alloc((size_t)(total?total:1)*sizeof(Ent));if(!e)return EPIC_MANIFEST_E_ALLOC;
    size_t k=0;for(unsigned i=0;i<n;++i)if(dm[i])for(uint32_t f=0;f<dm[i]->file_count;++f){e[k].m=dm[i];e[k].d=i;e[k].f=f;++k;}
    qsort(e,k,sizeof(Ent),ent_fold);
    size_t kept=0;for(size_t i=0;i<k;++i){if(i+1<k&&!storage_name_compare_fold(e[i].m->files[e[i].f].name,e[i+1].m->files[e[i+1].f].name))continue;e[kept++]=e[i];}   /* a later depot wins the name */
    if(kept>EPIC_MANIFEST_MAX_FILES){memory_free(e);return EPIC_MANIFEST_E_LIMIT;}
    qsort(e,kept,sizeof(Ent),ent_name);
    uint64_t parts=0;size_t names=1;for(size_t i=0;i<kept;++i){parts+=e[i].m->files[e[i].f].part_count;names+=strlen(e[i].m->files[e[i].f].name)+1;}
    if(parts>EPIC_MANIFEST_MAX_PARTS){memory_free(e);return EPIC_MANIFEST_E_LIMIT;}
    Cref *c=memory_alloc((size_t)(parts?parts:1)*sizeof(Cref));uint32_t *pc=memory_alloc((size_t)(parts?parts:1)*sizeof(uint32_t));
    out->files=memory_calloc(kept?kept:1,sizeof(EpicManifestFile));out->parts=memory_calloc((size_t)(parts?parts:1),sizeof(EpicManifestPart));out->strings=memory_alloc(names);
    int rc=0;
    if(!c||!pc||!out->files||!out->parts||!out->strings){rc=EPIC_MANIFEST_E_ALLOC;goto done;}
    out->strings[0]=0;out->strings_size=names;size_t at=1;uint32_t p=0;
    for(size_t i=0;i<kept;++i){const GogFile *g=&e[i].m->files[e[i].f];EpicManifestFile *f=&out->files[i];
        size_t ln=strlen(g->name);memcpy(out->strings+at,g->name,ln+1);f->name=out->strings+at;at+=ln+1;f->install_tags=out->strings;
        f->size=g->size;f->flags=(uint8_t)((g->flags&GOG_FILE_EXECUTABLE?EPIC_FILE_EXECUTABLE:0)|(g->hash_kind==GOG_HASH_PARTS?EPIC_FILE_HASH_PARTS:EPIC_FILE_HASH_MD5));
        f->part_first=p;f->part_count=g->part_count;Md5 md;md5_init(&md);
        for(uint32_t q=0;q<g->part_count;++q){const GogPart *gp=&e[i].m->parts[g->part_first+q];const GogChunk *ch=&e[i].m->chunks[gp->chunk];
            memcpy(&c[p].g,ch->compressed_md5,16);c[p].c=ch;c[p].part=p;c[p].slot=slot[e[i].d];
            out->parts[p].offset=0;out->parts[p].size=gp->size;out->parts[p].file_offset=gp->file_offset;md5_update(&md,ch->md5,16);++p;}
        unsigned char list[16];md5_final(&md,list);
        if(g->hash_kind==GOG_HASH_PARTS){memcpy(f->sha,list,16);memcpy(f->sha+16,"PRTS",4);}else memcpy(f->sha,g->md5,16);
        out->install_size+=f->size;}
    out->file_count=(uint32_t)kept;out->part_count=p;
    qsort(c,p,sizeof(Cref),cref_cmp);
    uint32_t u=0;for(uint32_t i=0;i<p;++i){
        if(i&&!guid_cmp(&c[i].g,&c[i-1].g)){const GogChunk *a=c[i].c,*b=c[i-1].c;
            if(memcmp(a->md5,b->md5,16)||a->size!=b->size||a->compressed_size!=b->compressed_size){rc=EPIC_MANIFEST_E_CHUNK;goto done;}}
        else ++u;
        pc[c[i].part]=u-1;}
    if(u>EPIC_MANIFEST_MAX_CHUNKS){rc=EPIC_MANIFEST_E_LIMIT;goto done;}
    if(!(out->chunks=memory_calloc(u?u:1,sizeof(EpicManifestChunk)))){rc=EPIC_MANIFEST_E_ALLOC;goto done;}
    u=0;for(uint32_t i=0;i<p;++i){if(i&&!guid_cmp(&c[i].g,&c[i-1].g))continue;EpicManifestChunk *ch=&out->chunks[u];
        ch->guid=c[i].g;ch->file_size=c[i].c->compressed_size;ch->window_size=c[i].c->size;memcpy(ch->sha,c[i].c->md5,16);ch->has_sha=2;ch->group=c[i].slot;ch->source=u;
        out->download_size+=ch->file_size;++u;}
    out->chunk_count=u;out->referenced_chunks=u;
    for(uint32_t i=0;i<p;++i)out->parts[i].chunk=pc[i];
    out->format=EPIC_MANIFEST_GOG;out->version=2;memcpy(out->body_sha,digest,16);
    out->app_name=out->build_version=out->launch_exe=out->launch_command=out->prereq_ids=out->prereq_name=out->prereq_path=out->prereq_args=out->build_id=out->uninstall_path=out->uninstall_args=out->strings;
done:
    memory_free(e);memory_free(c);memory_free(pc);if(rc)epic_manifest_free(out);return rc;
}
int gog_install_fetch_package(const GogPlan *p,int deps,atomic_int *cancel,EpicManifest *out,char **dirs,size_t *dirs_size,int *status,int *parse){
    if(status)*status=0;if(parse)*parse=0;if(dirs)*dirs=NULL;if(dirs_size)*dirs_size=0;
    if(!p||!out)return EPIC_INSTALL_E_ARGUMENT;memset(out,0,sizeof(*out));
    unsigned n=0;for(unsigned i=0;!deps&&i<p->meta.depot_count;++i)n+=p->meta.depots[i].selected;if(deps)n=p->dep_count;
    GogDepotManifest *dm=memory_calloc(n?n:1,sizeof(*dm));const GogDepotManifest **ptr=memory_calloc(n?n:1,sizeof(*ptr));uint8_t *slot=memory_calloc(n?n:1,1);
    char *path=memory_alloc(256);int rc=0;unsigned k=0;
    if(!dm||!ptr||!slot||!path){rc=EPIC_INSTALL_E_MEMORY;goto done;}
    static const char *const hosts[]=GOG_META_HOSTS;
    for(unsigned i=0;!rc&&k<n;++i){
        const char *man;uint8_t s=0;
        if(deps)man=p->deps[k].manifest;else{if(i>=p->meta.depot_count)break;const GogDepot *d=&p->meta.depots[i];if(!d->selected)continue;man=d->manifest;
            for(unsigned q=0;q<p->product_count;++q)if(p->products[q]==d->product)s=(uint8_t)q;}
        char g[64];if(gog_galaxy_path(man,g,sizeof(g))<0){rc=EPIC_INSTALL_E_MANIFEST;break;}
        snprintf(path,256,"/content-system/v2/%smeta/%s",deps?"dependencies/":"",g);
        size_t limit=headroom();if(limit>GOG_DEPOT_MANIFEST_COMPRESSED_MAX)limit=GOG_DEPOT_MANIFEST_COMPRESSED_MAX;if(limit<65536)limit=65536;
        rc=EPIC_INSTALL_E_MANIFEST;
        for(unsigned h=0;h<sizeof(hosts)/sizeof(hosts[0]);++h){
            unsigned char *body=NULL;size_t size=0;int r=cdn_get(hosts[h],path,limit,cancel,&body,&size,status);
            if(r==EPIC_INSTALL_E_CANCELLED||r==EPIC_INSTALL_E_MEMORY){rc=r;break;}
            if(r){rc=r==EPIC_INSTALL_E_NETWORK?r:EPIC_INSTALL_E_MANIFEST;continue;}
            int pr=gog_parse_depot_manifest(body,size,&dm[k]);drop(body,size);if(parse)*parse=pr;
            rc=pr==GOG_MANIFEST_E_ALLOC?EPIC_INSTALL_E_MEMORY:pr?EPIC_INSTALL_E_MANIFEST:0;break;   /* the same body everywhere */
        }
        if(!rc){ptr[k]=&dm[k];slot[k]=s;++k;}
    }
    if(!rc){int mr=gog_install_model(ptr,slot,k,deps?p->dep_digest:p->digest,out);rc=mr==EPIC_MANIFEST_E_ALLOC?EPIC_INSTALL_E_MEMORY:mr?EPIC_INSTALL_E_MANIFEST:0;if(mr&&parse)*parse=mr;}
    if(!rc&&dirs&&dirs_size){size_t sz=0;for(unsigned i=0;i<k;++i)for(uint32_t d=0;d<dm[i].dir_count;++d)sz+=strlen(dm[i].dirs[d])+1;
        if(sz){char *b=memory_alloc(sz);if(!b)rc=EPIC_INSTALL_E_MEMORY;else{size_t at=0;for(unsigned i=0;i<k;++i)for(uint32_t d=0;d<dm[i].dir_count;++d){size_t l=strlen(dm[i].dirs[d]);memcpy(b+at,dm[i].dirs[d],l+1);at+=l+1;}*dirs=b;*dirs_size=sz;}}}
    if(rc)epic_manifest_free(out);
done:
    for(unsigned i=0;dm&&i<n;++i)gog_depot_manifest_free(&dm[i]);
    memory_free(dm);memory_free(ptr);memory_free(slot);memory_free(path);return rc;
}
int gog_install_create_dirs(const char *game,const char *dirs,size_t size){
    if(!game){errno=EINVAL;return -1;}
    for(size_t at=0;dirs&&at<size;){const char *d=dirs+at;size_t l=strlen(d);at+=l+1;if(storage_relative_path_check(d))continue;
        char p[1100];if(snprintf(p,sizeof(p),"%s/%s",game,d)>=(int)sizeof(p))continue;
        for(char *s=p+strlen(game)+1;;++s){if(*s=='/'||!*s){char c=*s;*s=0;if(mkdir(p,0755)&&errno!=EEXIST)return -1;*s=c;if(!c)break;}}}
    return 0;
}

/* ---- goggame-<id>.info ---- */
static int rel_path(const char *in,char *out,size_t cap){
    while(*in=='\\'||*in=='/')++in;if(in[0]=='.'&&(in[1]=='\\'||in[1]=='/'))in+=2;size_t n=strlen(in);if(n>=cap)return -1;
    for(size_t i=0;i<=n;++i)out[i]=in[i]=='\\'?'/':in[i];while(n&&out[n-1]=='/')out[--n]=0;
    return !n||storage_relative_path_check(out)?-1:0;
}
int gog_parse_info(const char *json,size_t size,GogTask *t){
    if(!t)return -1;memset(t,0,sizeof(*t));if(!json||!size||size>GOG_INFO_FILE_MAX)return -1;
    int oom=0;cJSON *root=gog_json_parse(json,size,&oom);if(!cJSON_IsObject(root)){cJSON_Delete(root);return -1;}
    const cJSON *tasks=cJSON_GetObjectItemCaseSensitive(root,"playTasks"),*x,*pick=NULL;int rule=0,game_task=0;
    /* A primary "launcher" task with a separate "game" task (A.D. 2044: AD2044Start.exe asks for administrator rights and
     * would start ad2044.exe as a second process, which the runtime cannot): the game task wins (PS5 trial 2026-10-29). */
    cJSON_ArrayForEach(x,tasks){const cJSON *type=cJSON_GetObjectItemCaseSensitive(x,"type"),*cat=cJSON_GetObjectItemCaseSensitive(x,"category");
        if(cJSON_IsString(type)&&!strcmp(type->valuestring,"FileTask")&&cJSON_IsString(cJSON_GetObjectItemCaseSensitive(x,"path"))&&cJSON_IsString(cat)&&
           !strcmp(cat->valuestring,"game")&&!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(x,"isHidden")))game_task=1;}
    for(int r=1;r<=3&&!pick;++r)cJSON_ArrayForEach(x,tasks){
        const cJSON *type=cJSON_GetObjectItemCaseSensitive(x,"type"),*cat=cJSON_GetObjectItemCaseSensitive(x,"category"),*path=cJSON_GetObjectItemCaseSensitive(x,"path");
        if(!cJSON_IsString(type)||strcmp(type->valuestring,"FileTask")||!cJSON_IsString(path))continue;
        int launcher=cJSON_IsString(cat)&&!strcmp(cat->valuestring,"launcher");
        int ok=r==1?cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(x,"isPrimary"))&&!(launcher&&game_task):r==2?cJSON_IsString(cat)&&!strcmp(cat->valuestring,"game")&&!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(x,"isHidden")):1;
        if(ok){pick=x;rule=r;break;}}
    if(pick){const cJSON *path=cJSON_GetObjectItemCaseSensitive(pick,"path"),*wd=cJSON_GetObjectItemCaseSensitive(pick,"workingDir"),*args=cJSON_GetObjectItemCaseSensitive(pick,"arguments");
        if(!rel_path(path->valuestring,t->path,sizeof(t->path))){t->found=1;t->rule=rule;
            if(cJSON_IsString(wd)&&wd->valuestring[0]&&rel_path(wd->valuestring,t->working_dir,sizeof(t->working_dir)))t->working_dir[0]=0;
            if(cJSON_IsString(args)&&args->valuestring[0]){if(gog_launch_text_ok(args->valuestring,sizeof(t->arguments)))snprintf(t->arguments,sizeof(t->arguments),"%s",args->valuestring);else t->args_dropped=1;}}}
    cJSON_Delete(root);return 0;
}
/* Manifest file whose name equals want ignoring case (exFAT); NULL none. */
static const EpicManifestFile *find_fold(const EpicManifest *m,const char *want){
    if(!m)return NULL;for(uint32_t i=0;i<m->file_count;++i)if(!storage_name_compare_fold(m->files[i].name,want))return &m->files[i];return NULL;
}
int gog_install_info_build(const char *game,const GogPlan *p,uint32_t id,const EpicManifest *gm,const EpicManifest *deps,GogInstallInfo *o){
    if(!game||!p||!o){errno=EINVAL;return -1;}memset(o,0,sizeof(*o));
    o->id=id;o->product=p->product;o->flags=(p->meta.script_interpreter?GOG_INFO_SCRIPT:0)|(p->dep_count?GOG_INFO_DEPENDENCIES:0);
    snprintf(o->build_id,sizeof(o->build_id),"%s",p->meta.build_id[0]?p->meta.build_id:p->build.build_id);
    for(const char *v=p->build.version_name;*v;++v)if(*v=='"'||*v=='\\'){goto noversion;}
    snprintf(o->version_name,sizeof(o->version_name),"%s",p->build.version_name);
noversion:
    if(strlen(p->meta.client_id)<sizeof(o->client_id))memcpy(o->client_id,p->meta.client_id,strlen(p->meta.client_id)+1);
    snprintf(o->language,sizeof(o->language),"%s",p->language);
    if(!strchr(p->meta.install_directory,'"'))snprintf(o->install_dir,sizeof(o->install_dir),"%s",p->meta.install_directory);
    for(unsigned i=1;i<p->product_count&&o->dlc_count<GOG_INFO_DLC;++i)o->dlc[o->dlc_count++]=p->products[i];
    /* Galaxy SDK: Galaxy.dll / Galaxy64.dll anywhere in the game (the game starts without the Galaxy service). */
    for(uint32_t i=0;gm&&i<gm->file_count&&!(o->flags&GOG_INFO_GALAXY);++i){const char *b=strrchr(gm->files[i].name,'/');b=b?b+1:gm->files[i].name;
        if(!storage_name_compare_fold(b,"Galaxy64.dll")||!storage_name_compare_fold(b,"Galaxy.dll"))o->flags|=GOG_INFO_GALAXY;}
    char name[64];snprintf(name,sizeof(name),"goggame-%" PRIu64 ".info",p->product);const EpicManifestFile *f=find_fold(gm,name);if(!f)return 0;
    char path[1100];if(snprintf(path,sizeof(path),"%s/%s",game,f->name)>=(int)sizeof(path))return 0;
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT?0:-1;
    struct stat st;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||(uint64_t)st.st_size>GOG_INFO_FILE_MAX){close(fd);return 0;}
    char *t=memory_alloc((size_t)st.st_size+1);if(!t){close(fd);errno=ENOMEM;return -1;}
    size_t n=0;while(n<(size_t)st.st_size){ssize_t r=read(fd,t+n,(size_t)st.st_size-n);if(r<=0)break;n+=(size_t)r;}close(fd);t[n]=0;
    GogTask task;int pr=gog_parse_info(t,n,&task);wipe(t,n+1);memory_free(t);if(pr||!task.found)return 0;
    const EpicManifestFile *exe=find_fold(gm,task.path);int dep=0;if(!exe&&(exe=find_fold(deps,task.path))!=NULL)dep=1;
    if(!exe||strlen(exe->name)>=sizeof(o->launch_exe))return 0;
    memcpy(o->launch_exe,exe->name,strlen(exe->name)+1);o->flags|=GOG_INFO_TASK|(dep?GOG_INFO_DOSBOX:0);
    /* working dir: the exe's own spelling when it names one of the exe's folders, else as written */
    size_t wl=strlen(task.working_dir);
    if(wl&&wl<strlen(exe->name)&&exe->name[wl]=='/'){char pre[GOG_INFO_PATH];memcpy(pre,exe->name,wl);pre[wl]=0;if(!storage_name_compare_fold(pre,task.working_dir))memcpy(task.working_dir,pre,wl+1);}
    memcpy(o->working_dir,task.working_dir,sizeof(o->working_dir));memcpy(o->arguments,task.arguments,sizeof(o->arguments));
    return 0;
}
