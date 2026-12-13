/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(gog): GOG chunk CDN: secure links and chunk fetch | CDN fragmentów GOG: bezpieczne odnośniki i pobieranie fragmentów
 * GOG chunk CDN (gog_cdn.h, GOG_DESIGN §3.4-3.5). URL rules from the public behaviour of gogdl (dl_utils.py
 * get_secure_link / merge_url_with_params, task_executor.py) described in the design; written from scratch. */
#include "gog_cdn.h"
#include "md5_hash.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "steam_transport.h"
#include "gog_json.h"
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_STDIO
#include "../third_party/miniz/miniz_tinfl.h"   /* tinfl itself is compiled once, in steam_inflate.c */
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gog_auth.h"   /* GOG_USER_AGENT, GOG_TOKEN_MAX */

static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static unsigned renew_window_ms=3000;
#ifdef GOG_CDN_TEST
void gog_source_test_window(unsigned ms){renew_window_ms=ms;}
#endif
/* Characters allowed in a URL format / parameter value: printable ASCII without space, quotes, '#', '\', '<', '>'. */
static int url_text(const char *s,size_t max){if(!s)return 0;size_t n=0;for(;s[n];++n){unsigned char c=(unsigned char)s[n];if(n>=max||c<33||c>126||c=='"'||c=='\''||c=='#'||c=='\\'||c=='<'||c=='>')return 0;}return 1;}
static int https_host_ok(const char *u){
    if(strncmp(u,"https://",8))return 0;const char *h=u+8,*e=h;while(*e&&*e!='/'&&*e!='{'&&*e!='?')++e;
    if(e==h||*e!='/')return 0;for(const char *p=h;p<e;++p)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='.'||*p=='-'))return 0;return 1;
}
void gog_cdn_wipe(GogCdnList *l){if(l)wipe(l,sizeof(*l));}
static int param_add(GogCdnEndpoint *e,const char *k,const char *v){
    size_t kn=strlen(k),vn=strlen(v);if(!kn||kn>63||e->param_count>=GOG_CDN_PARAMS||e->params_used+kn+vn+2>sizeof(e->params))return -1;
    for(size_t i=0;i<kn;++i){char c=k[i];if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return -1;}
    if(!url_text(v,GOG_CDN_FORMAT_MAX)&&*v)return -1;
    memcpy(e->params+e->params_used,k,kn+1);e->params_used+=kn+1;memcpy(e->params+e->params_used,v,vn+1);e->params_used+=vn+1;++e->param_count;return 0;
}
static const char *param_get(const GogCdnEndpoint *e,const char *k,size_t kn){
    const char *p=e->params;for(unsigned i=0;i<e->param_count;++i){size_t n=strlen(p);const char *v=p+n+1;if(n==kn&&!memcmp(p,k,kn))return v;p=v+strlen(v)+1;}return NULL;
}
int gog_cdn_parse(const char *json,size_t size,GogCdnList *out){
    if(!out)return GOG_CDN_E_JSON;memset(out,0,sizeof(*out));if(!json||!size)return GOG_CDN_E_JSON;
    int oom=0;cJSON *root=gog_json_parse(json,size,&oom);const cJSON *urls=cJSON_IsObject(root)?cJSON_GetObjectItemCaseSensitive(root,"urls"):NULL,*u;
    if(!cJSON_IsArray(urls)){cJSON_Delete(root);return GOG_CDN_E_JSON;}
    GogCdnEndpoint *e=memory_alloc(sizeof(*e));if(!e){cJSON_Delete(root);return GOG_CDN_E_JSON;}
    cJSON_ArrayForEach(u,urls){
        memset(e,0,sizeof(*e));int ok=cJSON_IsObject(u);
        const cJSON *fmt=ok?cJSON_GetObjectItemCaseSensitive(u,"url_format"):NULL,*params=ok?cJSON_GetObjectItemCaseSensitive(u,"parameters"):NULL,
                    *url=ok?cJSON_GetObjectItemCaseSensitive(u,"url"):NULL,*prio=ok?cJSON_GetObjectItemCaseSensitive(u,"priority"):NULL,*p;
        if(ok&&cJSON_IsString(fmt)&&cJSON_IsObject(params)){
            /* "{base_url}/token=...{path}" (the host comes from a parameter) or "https://host/..."; the rendered URL is checked again */
            ok=strlen(fmt->valuestring)<GOG_CDN_FORMAT_MAX&&url_text(fmt->valuestring,GOG_CDN_FORMAT_MAX)&&(fmt->valuestring[0]=='{'||https_host_ok(fmt->valuestring));
            if(ok)memcpy(e->format,fmt->valuestring,strlen(fmt->valuestring)+1);
            cJSON_ArrayForEach(p,params){if(!ok)break;char num[32];const char *v=NULL;
                if(cJSON_IsString(p))v=p->valuestring;else if(cJSON_IsNumber(p)&&p->valuedouble>=0&&p->valuedouble<9007199254740992.0){snprintf(num,sizeof(num),"%" PRIu64,(uint64_t)p->valuedouble);v=num;}
                else if(cJSON_IsBool(p))v=cJSON_IsTrue(p)?"true":"false";
                if(!v||!p->string||param_add(e,p->string,v))ok=0;}
            /* open_link for dependencies (PS5 trial G6 2026-10-29): url_format is the full base URL with "parameters": {} -
             * no placeholder, used like "url" (base + /ab/cd/hash); with placeholders the path parameter is required. */
            if(ok&&!strchr(e->format,'{')){ok=strlen(e->format)<GOG_CDN_FORMAT_MAX-1&&!strchr(e->format,'?');
                if(ok){e->plain=1;e->param_count=0;size_t n=strlen(e->format);while(n>8&&e->format[n-1]=='/')e->format[--n]=0;}}
            else if(ok&&!param_get(e,"path",4))ok=0;
        }else if(ok&&cJSON_IsString(url)){
            ok=strlen(url->valuestring)<GOG_CDN_FORMAT_MAX-1&&url_text(url->valuestring,GOG_CDN_FORMAT_MAX)&&https_host_ok(url->valuestring)&&!strchr(url->valuestring,'?');
            if(ok){memcpy(e->format,url->valuestring,strlen(url->valuestring)+1);e->plain=1;size_t n=strlen(e->format);while(n>8&&e->format[n-1]=='/')e->format[--n]=0;}
        }else ok=0;
        if(ok&&prio&&cJSON_IsNumber(prio)&&prio->valuedouble>-1e6&&prio->valuedouble<1e6)e->priority=(int)prio->valuedouble;
        if(!ok||out->count>=GOG_CDN_MAX){++out->rejected;continue;}
        /* insertion by priority, highest first; equal priorities keep the answer's order */
        unsigned at=out->count;while(at&&out->e[at-1].priority<e->priority){out->e[at]=out->e[at-1];--at;}
        out->e[at]=*e;++out->count;
    }
    wipe(e,sizeof(*e));memory_free(e);cJSON_Delete(root);
    return out->count?0:out->rejected?GOG_CDN_E_URL:GOG_CDN_E_EMPTY;
}
static void galaxy(const unsigned char m[16],char out[40]){
    static const char x[]="0123456789abcdef";char h[33];for(int i=0;i<16;++i){h[2*i]=x[m[i]>>4];h[2*i+1]=x[m[i]&15];}h[32]=0;
    snprintf(out,40,"%.2s/%.2s/%s",h,h+2,h);
}
int gog_cdn_chunk_url(const GogCdnList *l,unsigned base,const unsigned char cm[16],char *out,size_t cap){
    if(!out||!cap)return -1;out[0]=0;if(!l||!l->count||!cm)return -1;
    const GogCdnEndpoint *e=&l->e[base%l->count];char g[40];galaxy(cm,g);size_t n=0;
    if(e->plain){int w=snprintf(out,cap,"%s/%s",e->format,g);if(w<0||(size_t)w>=cap){out[0]=0;return -1;}return w;}
    for(const char *f=e->format;*f;){
        if(*f=='{'){const char *c=strchr(f,'}');if(!c){out[0]=0;return -1;}const char *v=param_get(e,f+1,(size_t)(c-f-1));if(!v){out[0]=0;return -1;}
            size_t vn=strlen(v);int path=c-f-1==4&&!memcmp(f+1,"path",4);if(n+vn+(path?1+strlen(g):0)+1>cap){out[0]=0;return -1;}
            memcpy(out+n,v,vn);n+=vn;if(path){out[n++]='/';memcpy(out+n,g,strlen(g));n+=strlen(g);}f=c+1;continue;}
        if(n+2>cap){out[0]=0;return -1;}out[n++]=*f++;
    }
    out[n]=0;if(!https_host_ok(out)){wipe(out,n);out[0]=0;return -1;}return (int)n;
}
int gog_chunk_decode(const unsigned char cm[16],const unsigned char md5[16],uint32_t size,const unsigned char *data,size_t n,unsigned char *window,size_t cap,size_t *out){
    if(out)*out=0;if(!cm||!md5||!data||!window||!out||size>cap)return EPIC_CHUNK_E_ARG;
    unsigned char got[16];md5_bytes(data,n,got);if(memcmp(got,cm,16))return EPIC_CHUNK_E_GUID;
    tinfl_decompressor d;tinfl_init(&d);size_t in_n=n,out_n=size;
    tinfl_status st=tinfl_decompress(&d,data,&in_n,window,window,&out_n,TINFL_FLAG_PARSE_ZLIB_HEADER|TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if(st!=TINFL_STATUS_DONE||in_n!=n){wipe(window,size);return st==TINFL_STATUS_HAS_MORE_OUTPUT?EPIC_CHUNK_E_SIZE:EPIC_CHUNK_E_INFLATE;}
    if(out_n!=size){wipe(window,size);return EPIC_CHUNK_E_SIZE;}
    md5_bytes(window,size,got);if(memcmp(got,md5,16)){wipe(window,size);return EPIC_CHUNK_E_SHA1;}
    *out=size;return 0;
}
static int api_get(const char *path,const char *token,atomic_int *cancel,GogCdnList *out,int *status){
    char headers[GOG_TOKEN_MAX+160];int n=token?snprintf(headers,sizeof(headers),"Authorization: Bearer %s\r\nUser-Agent: " GOG_USER_AGENT "\r\n",token):snprintf(headers,sizeof(headers),"User-Agent: " GOG_USER_AGENT "\r\n");
    if(n<0||(size_t)n>=sizeof(headers)){wipe(headers,sizeof(headers));return EPIC_INSTALL_E_ARGUMENT;}
    atomic_int local;atomic_init(&local,0);unsigned char *body=NULL;size_t size=0;int st=0;
    int rc=steam_http_get_headers(GOG_CONTENT_HOST,path,"application/json",headers,GOG_SECURE_LINK_LIMIT,cancel?cancel:&local,&body,&size,&st);
    wipe(headers,sizeof(headers));if(status)*status=st;int r;
    if(rc==STEAM_IO_CANCELLED)r=EPIC_INSTALL_E_CANCELLED;else if(rc==STEAM_IO_LIMIT||rc==STEAM_IO_PROTOCOL)r=EPIC_INSTALL_E_RESPONSE;else if(rc)r=EPIC_INSTALL_E_NETWORK;
    else if(st==401||st==403)r=EPIC_INSTALL_E_AUTH;else if(st==404)r=EPIC_INSTALL_E_NOT_FOUND;else if(st==429||st>=500)r=EPIC_INSTALL_E_SERVER;
    else if(st!=200)r=EPIC_INSTALL_E_RESPONSE;else r=gog_cdn_parse((const char *)body,size,out)?EPIC_INSTALL_E_RESPONSE:0;
    if(body){wipe(body,size);memory_free(body);}return r;
}
static int token_ok(const char *t){size_t n=t?strlen(t):0;if(!n||n>GOG_TOKEN_MAX)return 0;for(size_t i=0;i<n;++i)if((unsigned char)t[i]<=32||(unsigned char)t[i]>126)return 0;return 1;}
int gog_cdn_secure_link(const char *token,uint64_t product,atomic_int *cancel,GogCdnList *out,int *status){
    if(status)*status=0;if(out)memset(out,0,sizeof(*out));if(!out||!product||!token_ok(token))return EPIC_INSTALL_E_ARGUMENT;
    char path[160];snprintf(path,sizeof(path),"/products/%" PRIu64 "/secure_link?_version=2&generation=2&path=/",product);
    return api_get(path,token,cancel,out,status);
}
int gog_cdn_open_link(atomic_int *cancel,GogCdnList *out,int *status){
    if(status)*status=0;if(!out)return EPIC_INSTALL_E_ARGUMENT;memset(out,0,sizeof(*out));
    return api_get("/open_link?generation=2&_version=2&path=/dependencies/store/",NULL,cancel,out,status);
}

/* ---- EpicChunkSource ---- */
struct GogSource {
    pthread_mutex_t lock;GogTokenFn token;void *token_ctx;
    uint64_t product[GOG_SOURCE_SLOTS];GogCdnList *list[GOG_SOURCE_SLOTS];
    uint64_t renewed_at;unsigned renewals;
};
GogSource *gog_source_create(GogTokenFn token,void *ctx){
    GogSource *s=memory_calloc(1,sizeof(*s));if(!s)return NULL;
    if(pthread_mutex_init(&s->lock,NULL)){memory_free(s);return NULL;}s->token=token;s->token_ctx=ctx;return s;
}
int gog_source_set(GogSource *s,unsigned slot,uint64_t product,const GogCdnList *l){
    if(!s||slot>=GOG_SOURCE_SLOTS||!l)return -1;pthread_mutex_lock(&s->lock);
    if(!s->list[slot]&&!(s->list[slot]=memory_alloc(sizeof(GogCdnList)))){pthread_mutex_unlock(&s->lock);return -1;}
    *s->list[slot]=*l;s->product[slot]=product;pthread_mutex_unlock(&s->lock);return 0;
}
int gog_source_has(const GogSource *s,unsigned slot){return s&&slot<GOG_SOURCE_SLOTS&&s->list[slot]&&s->list[slot]->count;}
unsigned gog_source_renewals(const GogSource *s){return s?s->renewals:0;}
void gog_source_free(GogSource *s){
    if(!s)return;for(unsigned i=0;i<GOG_SOURCE_SLOTS;++i)if(s->list[i]){gog_cdn_wipe(s->list[i]);memory_free(s->list[i]);}
    pthread_mutex_destroy(&s->lock);memory_free(s);
}
static int src_url(void *ctx,const EpicManifest *m,uint32_t c,unsigned base,char *url,size_t cap){
    GogSource *s=ctx;if(!m||c>=m->chunk_count)return -1;unsigned slot=m->chunks[c].group;if(slot>=GOG_SOURCE_SLOTS)return -1;
    pthread_mutex_lock(&s->lock);int n=s->list[slot]?gog_cdn_chunk_url(s->list[slot],base,(const unsigned char *)m->chunks[c].guid.v,url,cap):-1;pthread_mutex_unlock(&s->lock);return n;
}
static unsigned src_bases(void *ctx){
    GogSource *s=ctx;unsigned n=1;pthread_mutex_lock(&s->lock);for(unsigned i=0;i<GOG_SOURCE_SLOTS;++i)if(s->list[i]&&s->list[i]->count>n)n=s->list[i]->count;pthread_mutex_unlock(&s->lock);return n;
}
static unsigned src_chunk_bases(void *ctx,const EpicManifest *m,uint32_t c){
    GogSource *s=ctx;if(!m||c>=m->chunk_count||m->chunks[c].group>=GOG_SOURCE_SLOTS)return 0;
    unsigned slot=m->chunks[c].group;pthread_mutex_lock(&s->lock);
    unsigned n=s->list[slot]?s->list[slot]->count:0;pthread_mutex_unlock(&s->lock);return n;
}
static int src_decode(void *ctx,const EpicManifest *m,uint32_t c,const unsigned char *data,size_t size,unsigned char *window,size_t cap,size_t *out){
    (void)ctx;if(!m||c>=m->chunk_count)return EPIC_CHUNK_E_ARG;const EpicManifestChunk *ch=&m->chunks[c];if(ch->has_sha!=2)return EPIC_CHUNK_E_NOHASH;
    return gog_chunk_decode((const unsigned char *)ch->guid.v,ch->sha,ch->window_size,data,size,window,cap,out);
}
static int src_renew(void *ctx,atomic_int *cancel){
    GogSource *s=ctx;pthread_mutex_lock(&s->lock);
    uint64_t now=np_milliseconds();
    if(s->renewed_at&&now-s->renewed_at<renew_window_ms){pthread_mutex_unlock(&s->lock);return 0;}   /* another worker renewed a moment ago */
    if(s->renewals>=GOG_SOURCE_RENEWALS){pthread_mutex_unlock(&s->lock);return -1;}
    ++s->renewals;char *token=memory_alloc(GOG_TOKEN_MAX+1);GogCdnList *fresh=memory_alloc(sizeof(*fresh));int rc=token&&fresh?0:-1,have_token=0;
    for(unsigned i=0;!rc&&i<GOG_SOURCE_SLOTS;++i){
        if(!s->list[i])continue;int status=0,r;
        if(s->product[i]){if(!have_token){if(!s->token||s->token(s->token_ctx,token,GOG_TOKEN_MAX+1)){rc=-1;break;}have_token=1;}r=gog_cdn_secure_link(token,s->product[i],cancel,fresh,&status);}
        else r=gog_cdn_open_link(cancel,fresh,&status);
        if(r){rc=-1;break;}*s->list[i]=*fresh;
    }
    if(token){wipe(token,GOG_TOKEN_MAX+1);memory_free(token);}if(fresh){gog_cdn_wipe(fresh);memory_free(fresh);}
    s->renewed_at=np_milliseconds();pthread_mutex_unlock(&s->lock);return rc;
}
void gog_source_bind(GogSource *s,EpicChunkSource *o){
    if(!o)return;memset(o,0,sizeof(*o));o->ctx=s;o->chunk_url=src_url;o->base_count=src_bases;o->chunk_base_count=src_chunk_bases;o->decode=src_decode;o->renew=src_renew;o->max_window=EPIC_MANIFEST_GOG_MAX_WINDOW;
}
