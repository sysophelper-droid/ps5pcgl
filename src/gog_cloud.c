/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(gog): GOG Cloud saves sync | Synchronizacja zapisów GOG Cloud
 * GOG Cloud saves (gog_cloud.h, docs/GOG_CLOUD.md). Protocol as described in GOG_DESIGN §5 (gogdl saves.py, Heroic
 * save_sync.ts / library.ts); written from scratch. Nothing is logged. */
#include "gog_cloud.h"
#include "app_paths.h"
#include "epic_cloud.h"
#include "gog_auth.h"
#include "gog_manifest.h"
#include "md5_hash.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "steam_transport.h"
#include "storage_targets.h"
#include "gog_json.h"
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_STDIO
#include "../third_party/miniz/miniz_tinfl.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define PATHBUF (GOG_CLOUD_PATH_MAX+GOG_CLOUD_PATH_MAX+64u)
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static void wipe_free(void *p,size_t n){if(p){wipe(p,n);memory_free(p);}}
static uint32_t crc32_update(uint32_t c,const unsigned char *p,size_t n){c=~c;while(n--){c^=*p++;for(int k=0;k<8;++k)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;}
const char *gog_cloud_error_name(int e){
    static const char *const t[GOG_CLOUD_E_COUNT]={"ok","argument","transport","auth","refused","server","response","too_large","local_io","path","cancelled","memory","damaged","disabled","local_changed"};
    return e>=0&&e<GOG_CLOUD_E_COUNT?t[e]:"unknown";
}
static int cancelled(atomic_int *c){return c&&atomic_load(c);}
static int id_ok(const char *s,size_t max){if(!s||!*s)return 0;size_t n=0;for(;s[n];++n){char c=s[n];if(n>=max||!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')))return 0;}return 1;}
static int token_ok(const char *t){size_t n=t?strlen(t):0;if(!n||n>GOG_TOKEN_MAX)return 0;for(size_t i=0;i<n;++i)if((unsigned char)t[i]<=32||(unsigned char)t[i]>126)return 0;return 1;}

/* ---------------------------------------------------------------- gzip */
int gog_cloud_gzip(const unsigned char *in,size_t n,unsigned char **out,size_t *on){
    *out=NULL;*on=0;if(n>GOG_CLOUD_FILE_MAX)return GOG_CLOUD_E_TOO_LARGE;
    size_t cap=n+n/8u+64u;unsigned char *z=memory_alloc(cap),*g=memory_alloc(cap+18u);if(!z||!g){memory_free(z);memory_free(g);return GOG_CLOUD_E_MEMORY;}
    size_t zn=epic_cloud_zlib(in,n,z,cap);if(zn<6){wipe_free(z,cap);memory_free(g);return GOG_CLOUD_E_MEMORY;}
    static const unsigned char head[10]={0x1f,0x8b,8,0,0,0,0,0,0,0xff};memcpy(g,head,10);size_t d=zn-6;memcpy(g+10,z+2,d);
    uint32_t crc=crc32_update(0,in,n);for(int i=0;i<4;++i){g[10+d+i]=(unsigned char)(crc>>(8*i));g[14+d+i]=(unsigned char)((uint32_t)n>>(8*i));}
    wipe_free(z,cap);*out=g;*on=d+18;return 0;
}
int gog_cloud_gunzip(const unsigned char *in,size_t n,size_t limit,unsigned char **out,size_t *on){
    *out=NULL;*on=0;if(!in||n<18||in[0]!=0x1f||in[1]!=0x8b||in[2]!=8||(in[3]&0xe0))return GOG_CLOUD_E_DAMAGED;
    size_t at=10;unsigned f=in[3];
    if(f&4){if(at+2>n)return GOG_CLOUD_E_DAMAGED;size_t x=(size_t)in[at]|(size_t)in[at+1]<<8;at+=2+x;}
    if(f&8){while(at<n&&in[at])++at;++at;}if(f&16){while(at<n&&in[at])++at;++at;}if(f&2)at+=2;
    if(at+8>n)return GOG_CLOUD_E_DAMAGED;
    uint32_t crc=(uint32_t)in[n-8]|(uint32_t)in[n-7]<<8|(uint32_t)in[n-6]<<16|(uint32_t)in[n-5]<<24,size=(uint32_t)in[n-4]|(uint32_t)in[n-3]<<8|(uint32_t)in[n-2]<<16|(uint32_t)in[n-1]<<24;
    if(size>limit)return GOG_CLOUD_E_TOO_LARGE;
    unsigned char *o=memory_alloc(size?size:1);tinfl_decompressor *d=memory_alloc(sizeof(*d));if(!o||!d){memory_free(o);memory_free(d);return GOG_CLOUD_E_MEMORY;}
    tinfl_init(d);size_t in_n=n-8-at,out_n=size;
    tinfl_status st=tinfl_decompress(d,in+at,&in_n,o,o,&out_n,TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);memory_free(d);
    if(st!=TINFL_STATUS_DONE||in_n!=n-8-at||out_n!=size||crc32_update(0,o,size)!=crc){wipe_free(o,size?size:1);return GOG_CLOUD_E_DAMAGED;}
    *out=o;*on=size;return 0;
}

/* ---------------------------------------------------------------- HTTPS */
static int tls_headers(SteamTLS *s,char *out,size_t cap,uint64_t dl){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,dl);if(rc)return rc;++n;if(n>=4&&!memcmp(out+n-4,"\r\n\r\n",4)){out[n]=0;return 0;}}return STEAM_IO_LIMIT;}
static int tls_line(SteamTLS *s,char *out,size_t cap,uint64_t dl){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,dl);if(rc)return rc;if(n&&out[n]=='\n'&&out[n-1]=='\r'){out[n-1]=0;return 0;}++n;}return STEAM_IO_LIMIT;}
static int header_value(const char *h,const char *key,char *out,size_t cap){
    const char *p=strstr(h,"\r\n");int found=0;size_t k=strlen(key);if(!p)return -1;p+=2;
    while(*p&&strncmp(p,"\r\n",2)){const char *e=strstr(p,"\r\n");if(!e)return -1;if(*p==' '||*p=='\t'||!memchr(p,':',(size_t)(e-p)))return -1;
        if((size_t)(e-p)>k&&p[k]==':'&&!strncasecmp(p,key,k)){if(found++)return -1;const char *v=p+k+1;while(v<e&&(*v==' '||*v=='\t'))++v;size_t n=(size_t)(e-v);while(n&&(v[n-1]==' '||v[n-1]=='\t'))--n;if(n>=cap)return -1;memcpy(out,v,n);out[n]=0;}
        p=e+2;}
    return found;
}
typedef struct {const char *method,*host,*path,*headers;const unsigned char *body;size_t body_size,limit;} Req;
typedef struct {int status,gzip;unsigned char *body;size_t size;char lastmod[64];} Resp;
static void resp_free(Resp *r){if(r->body){wipe(r->body,r->size+1);memory_free(r->body);}memset(r,0,sizeof(*r));}
/* One request per TLS connection. 0 (any status in r->status) or STEAM_IO_*. The request head (token) is wiped. */
static int https(atomic_int *cancel,const Req *q,Resp *r){
    memset(r,0,sizeof(*r));atomic_int local;atomic_init(&local,0);if(!cancel)cancel=&local;
    size_t cap=strlen(q->path)+strlen(q->host)+(q->headers?strlen(q->headers):0)+512;char *req=memory_alloc(cap);if(!req)return STEAM_IO_LIMIT;
    int n=snprintf(req,cap,"%s %s HTTP/1.1\r\nHost: %s\r\n%sAccept-Encoding: gzip, identity\r\nConnection: close\r\n",q->method,q->path,q->host,q->headers?q->headers:"");
    if(n>0&&strcmp(q->method,"GET")&&strcmp(q->method,"DELETE"))n+=snprintf(req+n,cap-(size_t)n,"Content-Length: %zu\r\n",q->body_size);
    if(n>0&&(size_t)n<cap)n+=snprintf(req+n,cap-(size_t)n,"\r\n");
    if(n<=0||(size_t)n>=cap){wipe_free(req,cap);return STEAM_IO_LIMIT;}
    SteamTLS *s=steam_tls_create(cancel);if(!s){wipe_free(req,cap);return STEAM_IO_LIMIT;}
    unsigned char *body=NULL;uint64_t dl=np_milliseconds()+60000;int rc=steam_tls_open(s,q->host,443,dl);
    if(!rc)rc=steam_tls_write(s,req,(size_t)n,dl);wipe_free(req,cap);
    if(!rc&&q->body_size)rc=steam_tls_write(s,q->body,q->body_size,dl);if(rc)goto done;
    char hdr[16384],cl[64],te[64],ce[64];if((rc=tls_headers(s,hdr,sizeof(hdr),dl)))goto done;
    int code=0;if(strncmp(hdr,"HTTP/1.",7)||sscanf(hdr+8," %d",&code)!=1||code<100||code>999){rc=STEAM_IO_PROTOCOL;goto done;}
    int has_len=header_value(hdr,"Content-Length",cl,sizeof(cl)),chunked=header_value(hdr,"Transfer-Encoding",te,sizeof(te)),enc=header_value(hdr,"Content-Encoding",ce,sizeof(ce)),
        lm=header_value(hdr,"X-Object-Meta-LocalLastModified",r->lastmod,sizeof(r->lastmod));
    if(has_len<0||chunked<0||enc<0||lm<0||(has_len&&chunked)||(chunked&&strcasecmp(te,"chunked"))||(enc==1&&strcasecmp(ce,"gzip")&&strcasecmp(ce,"identity"))){rc=STEAM_IO_PROTOCOL;goto done;}
    if(lm!=1)r->lastmod[0]=0;r->gzip=enc==1&&!strcasecmp(ce,"gzip");
    /* The body buffer follows Content-Length, else grows by doubling (a save may be up to GOG_CLOUD_FILE_MAX: never reserved
     * up front from the budget). */
    size_t limit=q->limit,used=0,cap2=0;
    if(code==204||code==304){}
    else if(has_len){char *e=NULL;unsigned long long v=strtoull(cl,&e,10);if(cl[0]<'0'||cl[0]>'9'||!e||*e){rc=STEAM_IO_PROTOCOL;goto done;}if(v>limit){rc=STEAM_IO_LIMIT;goto done;}
        cap2=(size_t)v;if(!(body=memory_alloc(cap2+1))){rc=STEAM_IO_LIMIT;goto done;}used=(size_t)v;if((rc=steam_tls_exact(s,body,used,dl)))goto done;}
    else{
        for(;;){
            size_t want=0;int last=0;
            if(chunked){char raw[128],*e;if((rc=tls_line(s,raw,sizeof(raw),dl)))goto done;errno=0;unsigned long long v=strtoull(raw,&e,16);if(e==raw||errno||(*e&&*e!=';')){rc=STEAM_IO_PROTOCOL;goto done;}if(v>limit-used){rc=STEAM_IO_LIMIT;goto done;}
                if(!v){unsigned t=0;do{if((rc=tls_line(s,raw,sizeof(raw),dl)))goto done;if(++t>32){rc=STEAM_IO_LIMIT;goto done;}}while(*raw);break;}want=(size_t)v;}
            else{want=65536;if(used==limit){unsigned char x;int got=steam_tls_read(s,&x,1,dl);if(got){rc=got<0?got:STEAM_IO_LIMIT;goto done;}break;}}
            if(used+want>cap2){size_t c=cap2?cap2:65536;while(c<used+want)c*=2;if(c>limit)c=limit;if(c<used+(chunked?want:1)){rc=STEAM_IO_LIMIT;goto done;}
                unsigned char *g=memory_alloc(c+1);if(!g){rc=STEAM_IO_LIMIT;goto done;}if(used)memcpy(g,body,used);wipe_free(body,cap2+1);body=g;cap2=c;}
            if(chunked){if((rc=steam_tls_exact(s,body+used,want,dl)))goto done;used+=want;char crlf[2];if((rc=steam_tls_exact(s,crlf,2,dl)))goto done;if(memcmp(crlf,"\r\n",2)){rc=STEAM_IO_PROTOCOL;goto done;}continue;}
            {int got=steam_tls_read(s,body+used,cap2-used,dl);if(got<0){rc=got;goto done;}if(!got)last=1;else used+=(size_t)got;}
            if(last)break;
        }
    }
    if(!body&&!(body=memory_alloc(1))){rc=STEAM_IO_LIMIT;goto done;}
    body[used]=0;r->status=code;r->size=used;r->body=body;body=NULL;rc=0;
done:
    if(body)wipe_free(body,cap2+1);steam_tls_destroy(s);return rc;
}
int gog_cloud_http(atomic_int *cancel,const char *method,const char *host,const char *path,const char *headers,
                   const unsigned char *body,size_t size,size_t limit,int *status,unsigned char **out,size_t *out_size){
    if(status)*status=0;if(out)*out=NULL;if(out_size)*out_size=0;
    if(!method||!host||!*host||!path||path[0]!='/'||strpbrk(path,"\r\n \t")||strpbrk(host,"/\r\n :")||!status||!out||!out_size||!limit||limit>GOG_CLOUD_FILE_MAX||(size&&!body))return STEAM_IO_PROTOCOL;
    if(strcmp(method,"GET")&&strcmp(method,"POST")&&strcmp(method,"PUT")&&strcmp(method,"DELETE"))return STEAM_IO_PROTOCOL;
    Req q={method,host,path,headers,body,size,limit};Resp r;int rc=https(cancel,&q,&r);if(rc)return rc;*status=r.status;
    if(r.gzip&&r.size){unsigned char *plain=NULL;size_t pn=0;if(gog_cloud_gunzip(r.body,r.size,limit,&plain,&pn)){resp_free(&r);return STEAM_IO_PROTOCOL;}
        unsigned char *b=memory_alloc(pn+1);if(!b){wipe_free(plain,pn?pn:1);resp_free(&r);return STEAM_IO_LIMIT;}memcpy(b,plain,pn);b[pn]=0;wipe_free(plain,pn?pn:1);resp_free(&r);*out=b;*out_size=pn;return 0;}
    *out=r.body;*out_size=r.size;r.body=NULL;return 0;
}
static int status_error(int st){return st==401||st==403?GOG_CLOUD_E_AUTH:st==429||st>=500?GOG_CLOUD_E_SERVER:GOG_CLOUD_E_REFUSED;}
static int io_error(int rc){return rc==STEAM_IO_CANCELLED?GOG_CLOUD_E_CANCELLED:rc==STEAM_IO_LIMIT?GOG_CLOUD_E_TOO_LARGE:rc==STEAM_IO_PROTOCOL?GOG_CLOUD_E_RESPONSE:GOG_CLOUD_E_TRANSPORT;}

/* ---------------------------------------------------------------- config, secret, paths */
int gog_cloud_parse_config(const char *json,size_t size,const char *client_id,GogCloudLocations *o){
    if(!o)return GOG_CLOUD_E_ARGUMENT;memset(o,0,sizeof(*o));if(!json||!size||!id_ok(client_id,GOG_GAME_CLIENT_MAX))return GOG_CLOUD_E_ARGUMENT;
    int oom=0;cJSON *root=gog_json_parse(json,size,&oom);
    const cJSON *c=cJSON_IsObject(root)?cJSON_GetObjectItemCaseSensitive(root,"content"):NULL,*w=cJSON_IsObject(c)?cJSON_GetObjectItemCaseSensitive(c,"Windows"):NULL,
                *cs=cJSON_IsObject(w)?cJSON_GetObjectItemCaseSensitive(w,"cloudStorage"):NULL,*en=cJSON_IsObject(cs)?cJSON_GetObjectItemCaseSensitive(cs,"enabled"):NULL,
                *locs=cJSON_IsObject(cs)?cJSON_GetObjectItemCaseSensitive(cs,"locations"):NULL,*l;
    if(!root){return oom?GOG_CLOUD_E_MEMORY:GOG_CLOUD_E_RESPONSE;}
    if(!cJSON_IsObject(cs)||!cJSON_IsTrue(en)){cJSON_Delete(root);return 0;}   /* enabled 0: no saves in GOG Cloud */
    o->enabled=1;int rc=0;
    cJSON_ArrayForEach(l,locs){
        const cJSON *nm=cJSON_GetObjectItemCaseSensitive(l,"name"),*lc=cJSON_GetObjectItemCaseSensitive(l,"location");
        if(!cJSON_IsString(nm)||!cJSON_IsString(lc)||!nm->valuestring[0]||strlen(nm->valuestring)>=GOG_CLOUD_NAME_MAX||strchr(nm->valuestring,'/')||strchr(nm->valuestring,'\\')||
           storage_name_component_check(nm->valuestring,strlen(nm->valuestring))||strlen(lc->valuestring)>=GOG_CLOUD_PATH_MAX)continue;
        if(o->count>=GOG_CLOUD_LOCATIONS_MAX){rc=GOG_CLOUD_E_TOO_LARGE;break;}
        memcpy(o->loc[o->count].name,nm->valuestring,strlen(nm->valuestring)+1);memcpy(o->loc[o->count].location,lc->valuestring,strlen(lc->valuestring)+1);++o->count;}
    cJSON_Delete(root);if(rc)return rc;
    if(!o->count){snprintf(o->loc[0].name,GOG_CLOUD_NAME_MAX,"__default");
        snprintf(o->loc[0].location,GOG_CLOUD_PATH_MAX,"%%LocalAppData%%/GOG.com/Galaxy/Applications/%s/Storage/Shared/Files",client_id);o->count=1;}
    return 0;
}
int gog_cloud_locations(const char *client_id,atomic_int *cancel,GogCloudLocations *out,int *status){
    if(status)*status=0;if(!out||!id_ok(client_id,GOG_GAME_CLIENT_MAX))return GOG_CLOUD_E_ARGUMENT;memset(out,0,sizeof(*out));
    char path[256];snprintf(path,sizeof(path),"/components/galaxy_client/clients/%s?component_version=2.0.45",client_id);
    Req q={"GET",GOG_REMOTE_CONFIG_HOST,path,"User-Agent: " GOG_USER_AGENT "\r\nAccept: application/json\r\n",NULL,0,GOG_REMOTE_CONFIG_LIMIT};Resp r;
    int rc=https(cancel,&q,&r);if(rc)return io_error(rc);if(status)*status=r.status;
    if(r.status!=200){resp_free(&r);return status_error(r.status);}
    unsigned char *plain=NULL;size_t pn=0;
    if(r.gzip&&(rc=gog_cloud_gunzip(r.body,r.size,GOG_REMOTE_CONFIG_LIMIT,&plain,&pn))){resp_free(&r);return rc;}
    rc=gog_cloud_parse_config(plain?(const char *)plain:(const char *)r.body,plain?pn:r.size,client_id,out);wipe_free(plain,pn?pn:1);resp_free(&r);return rc;
}
static int fetch_json(const char *host,const char *path,const char *token,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size,int *status){
    *body=NULL;*size=0;char headers[GOG_TOKEN_MAX+160];
    int n=token?snprintf(headers,sizeof(headers),"Authorization: Bearer %s\r\nUser-Agent: " GOG_USER_AGENT "\r\n",token):snprintf(headers,sizeof(headers),"User-Agent: " GOG_USER_AGENT "\r\n");
    if(n<0||(size_t)n>=sizeof(headers))return GOG_CLOUD_E_ARGUMENT;
    atomic_int local;atomic_init(&local,0);int st=0,rc=steam_http_get_headers(host,path,"application/json",headers,limit,cancel?cancel:&local,body,size,&st);wipe(headers,sizeof(headers));
    if(status)*status=st;if(rc)return io_error(rc);if(st!=200){wipe_free(*body,*size);*body=NULL;*size=0;return status_error(st);}return 0;
}
int gog_cloud_client_secret(const char *token,uint64_t product,const char *client_id,atomic_int *cancel,char *secret,size_t cap,int *status){
    if(secret&&cap)secret[0]=0;if(status)*status=0;if(!token_ok(token)||!product||!id_ok(client_id,GOG_GAME_CLIENT_MAX)||!secret||cap<2)return GOG_CLOUD_E_ARGUMENT;
    char path[160],host[128],*mp=memory_alloc(GOG_LINK_MAX);unsigned char *body=NULL;size_t size=0;GogBuild b;GogMeta *m=memory_calloc(1,sizeof(*m));
    if(!mp||!m){memory_free(mp);memory_free(m);return GOG_CLOUD_E_MEMORY;}
    snprintf(path,sizeof(path),"/products/%" PRIu64 "/os/windows/builds?generation=2",product);
    int rc=fetch_json("content-system.gog.com",path,token,GOG_BUILDS_MAX,cancel,&body,&size,status);
    if(!rc){rc=gog_parse_builds((const char *)body,size,&b,NULL)||b.generation!=2?GOG_CLOUD_E_RESPONSE:0;wipe_free(body,size);body=NULL;}
    if(!rc){const char *h=b.link+8,*sl=strchr(h,'/');if(!sl||(size_t)(sl-h)>=sizeof(host))rc=GOG_CLOUD_E_RESPONSE;else{memcpy(host,h,(size_t)(sl-h));host[sl-h]=0;snprintf(mp,GOG_LINK_MAX,"%s",sl);}}
    if(!rc)rc=fetch_json(host,mp,NULL,GOG_META_COMPRESSED_MAX,cancel,&body,&size,status);
    if(!rc){int pr=gog_parse_meta(body,size,m);wipe_free(body,size);rc=pr==GOG_MANIFEST_E_ALLOC?GOG_CLOUD_E_MEMORY:pr?GOG_CLOUD_E_RESPONSE:0;
        if(!rc&&(strcmp(m->client_id,client_id)||!m->client_secret[0]||strlen(m->client_secret)>=cap))rc=GOG_CLOUD_E_RESPONSE;
        if(!rc)memcpy(secret,m->client_secret,strlen(m->client_secret)+1);gog_meta_free(m);}
    memory_free(m);memory_free(mp);return rc;
}
/* Existing child of dir equal to name ignoring case (exact first), else name itself. */
static void fold_child(const char *dir,char *name){
    struct stat st;char p[PATHBUF];if(snprintf(p,sizeof(p),"%s/%s",dir,name)>=(int)sizeof(p)||!lstat(p,&st))return;
    AppDir *d=app_dir_open(dir);if(!d)return;const char *e;unsigned type;
    while((e=app_dir_next(d,&type))!=NULL)if(strlen(e)==strlen(name)&&!storage_name_compare_fold(e,name)){memcpy(name,e,strlen(e)+1);break;}
    app_dir_close(d);
}
int gog_cloud_resolve(const char *loc,const char *prefix,const char *install,char *out,size_t cap){
    if(!loc||!prefix||!out||cap<2)return GOG_CLOUD_E_ARGUMENT;out[0]=0;
    static const struct {const char *var,*rel;} V[]={{"<?INSTALL?>",NULL},{"<?SAVED_GAMES?>","Saved Games"},{"<?APPLICATION_DATA_LOCAL?>","AppData/Local"},
        {"<?APPLICATION_DATA_LOCAL_LOW?>","AppData/LocalLow"},{"<?APPLICATION_DATA_ROAMING?>","AppData/Roaming"},{"<?DOCUMENTS?>","Documents"},
        {"%LocalAppData%","AppData/Local"},{"%AppData%","AppData/Roaming"},{"%USERPROFILE%",""}};
    const char *rest=NULL;char base[PATHBUF];int ok=0;
    for(size_t i=0;i<sizeof(V)/sizeof(V[0])&&!ok;++i){size_t k=strlen(V[i].var);if(strncasecmp(loc,V[i].var,k))continue;rest=loc+k;ok=1;
        if(!V[i].rel){if(!install||!*install)return GOG_CLOUD_E_PATH;if(snprintf(base,sizeof(base),"%s",install)>=(int)sizeof(base))return GOG_CLOUD_E_PATH;}
        else if(snprintf(base,sizeof(base),"%s/drive_c/users/prospero%s%s",prefix,V[i].rel[0]?"/":"",V[i].rel)>=(int)sizeof(base))return GOG_CLOUD_E_PATH;}
    if(!ok)return GOG_CLOUD_E_PATH;
    size_t n=strlen(base);char comp[256];unsigned depth=0;
    for(const char *p=rest;*p;){
        while(*p=='/'||*p=='\\')++p;if(!*p)break;size_t k=0;while(p[k]&&p[k]!='/'&&p[k]!='\\')++k;
        if(!k||k>=sizeof(comp)||++depth>GOG_CLOUD_DEPTH_MAX)return GOG_CLOUD_E_PATH;memcpy(comp,p,k);comp[k]=0;p+=k;
        if(!strcmp(comp,".")||!strcmp(comp,"..")||strchr(comp,':')||strchr(comp,'<')||strchr(comp,'%')||storage_name_component_check(comp,k))return GOG_CLOUD_E_PATH;
        fold_child(base,comp);if(n+1+strlen(comp)>=sizeof(base))return GOG_CLOUD_E_PATH;base[n++]='/';memcpy(base+n,comp,strlen(comp)+1);n+=strlen(comp);}
    if(n>=cap||n>=GOG_CLOUD_PATH_MAX)return GOG_CLOUD_E_PATH;memcpy(out,base,n+1);return 0;
}

/* ---------------------------------------------------------------- file sets */
typedef struct {uint32_t name;unsigned char md5[16];char hash[33];uint64_t size;int64_t mtime;uint8_t loc,flag;} Item;
typedef struct {Item *v;unsigned n,cap;char *s;size_t used,scap;uint64_t bytes;int64_t latest;} Set;
static void set_free(Set *s){memory_free(s->v);wipe_free(s->s,s->scap);memset(s,0,sizeof(*s));}
static const char *nm(const Set *s,const Item *i){return s->s+i->name;}
static int set_add(Set *s,const char *name,Item **out){
    if(s->n>=GOG_CLOUD_MAX_FILES)return GOG_CLOUD_E_TOO_LARGE;size_t k=strlen(name)+1;
    if(s->n==s->cap){unsigned c=s->cap?s->cap*2:64;Item *v=memory_alloc((size_t)c*sizeof(Item));if(!v)return GOG_CLOUD_E_MEMORY;if(s->n)memcpy(v,s->v,(size_t)s->n*sizeof(Item));memory_free(s->v);s->v=v;s->cap=c;}
    if(s->used+k>s->scap){size_t c=s->scap?s->scap*2:8192;while(c<s->used+k)c*=2;char *t=memory_alloc(c);if(!t)return GOG_CLOUD_E_MEMORY;if(s->used)memcpy(t,s->s,s->used);wipe_free(s->s,s->scap);s->s=t;s->scap=c;}
    memcpy(s->s+s->used,name,k);Item *i=&s->v[s->n++];memset(i,0,sizeof(*i));i->name=(uint32_t)s->used;s->used+=k;*out=i;return 0;
}
static const Set *sort_set;static int item_cmp(const void *a,const void *b){return strcmp(nm(sort_set,a),nm(sort_set,b));}
static void set_sort(Set *s){sort_set=s;qsort(s->v,s->n,sizeof(Item),item_cmp);sort_set=NULL;}   /* the GOG Cloud thread only */
static Item *set_find(const Set *s,const char *name){size_t lo=0,hi=s->n;while(lo<hi){size_t m=(lo+hi)/2;int c=strcmp(nm(s,&s->v[m]),name);if(!c)return &s->v[m];if(c<0)lo=m+1;else hi=m;}return NULL;}
/* MD5 of a file's content; 0, or GOG_CLOUD_E_LOCAL_IO. */
static int file_md5(const char *path,unsigned char out[16],uint64_t *size,int64_t *mtime){
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return GOG_CLOUD_E_LOCAL_IO;struct stat st;if(fstat(fd,&st)||!S_ISREG(st.st_mode)){close(fd);return GOG_CLOUD_E_LOCAL_IO;}
    unsigned char *b=memory_alloc(65536);if(!b){close(fd);return GOG_CLOUD_E_MEMORY;}Md5 m;md5_init(&m);uint64_t t=0;ssize_t r;
    while((r=read(fd,b,65536))>0){md5_update(&m,b,(size_t)r);t+=(uint64_t)r;}close(fd);wipe_free(b,65536);if(r<0)return GOG_CLOUD_E_LOCAL_IO;
    md5_final(&m,out);*size=t;*mtime=(int64_t)st.st_mtime;return 0;
}
static int scan_dir(Set *s,const char *root,char *rel,size_t rl,uint8_t loc,const char *lname,unsigned depth){
    if(depth>GOG_CLOUD_DEPTH_MAX)return GOG_CLOUD_E_TOO_LARGE;char dir[PATHBUF];
    if(snprintf(dir,sizeof(dir),"%s%s%s",root,rl?"/":"",rel)>=(int)sizeof(dir))return GOG_CLOUD_E_PATH;
    AppDir *d=app_dir_open(dir);if(!d)return errno==ENOENT||errno==ENOTDIR?0:GOG_CLOUD_E_LOCAL_IO;
    const char *e;unsigned type;int rc=0;char (*names)[256]=memory_alloc(64*256);if(!names){app_dir_close(d);return GOG_CLOUD_E_MEMORY;}
    for(;;){unsigned k=0;   /* batches: the handle is not kept across recursion */
        while(k<64&&(e=app_dir_next(d,&type))!=NULL){if(!strcmp(e,".")||!strcmp(e,"..")||strlen(e)>=256)continue;memcpy(names[k++],e,strlen(e)+1);}
        for(unsigned i=0;i<k&&!rc;++i){
            size_t nl=strlen(names[i]);if(rl+1+nl>=GOG_CLOUD_PATH_MAX){rc=GOG_CLOUD_E_PATH;break;}
            size_t at=rl;if(rl)rel[at++]='/';memcpy(rel+at,names[i],nl+1);char p[PATHBUF];struct stat st;
            if(snprintf(p,sizeof(p),"%s/%s",root,rel)>=(int)sizeof(p)||lstat(p,&st)){rel[rl]=0;continue;}
            if(S_ISDIR(st.st_mode))rc=scan_dir(s,root,rel,at+nl,loc,lname,depth+1);
            else if(S_ISREG(st.st_mode)){char full[GOG_CLOUD_PATH_MAX+GOG_CLOUD_NAME_MAX+2];Item *it;snprintf(full,sizeof(full),"%s/%s",lname,rel);
                if(!(rc=set_add(s,full,&it))){it->loc=loc;rc=file_md5(p,it->md5,&it->size,&it->mtime);s->bytes+=it->size;if(it->mtime>s->latest)s->latest=it->mtime;
                    if(s->bytes>GOG_CLOUD_MAX_BYTES||it->size>GOG_CLOUD_FILE_MAX)rc=GOG_CLOUD_E_TOO_LARGE;}}
            rel[rl]=0;}
        if(rc||k<64)break;
    }
    memory_free(names);app_dir_close(d);return rc;
}
/* ISO-8601 UTC ("2024-01-02T03:04:05[.fff](Z|+00:00)") -> Unix seconds, -1 unparsable. */
static int64_t iso_time(const char *s){
    int y,mo,d,h,mi,se;if(!s||sscanf(s,"%4d-%2d-%2dT%2d:%2d:%2d",&y,&mo,&d,&h,&mi,&se)!=6||mo<1||mo>12||d<1||d>31||h>23||mi>59||se>60)return -1;
    int64_t yy=y-(mo<=2);int64_t era=(yy>=0?yy:yy-399)/400;int64_t yoe=yy-era*400,doy=(153*(mo+(mo>2?-3:9))+2)/5+d-1,doe=yoe*365+yoe/4-yoe/100+doy;
    return (era*146097+doe-719468)*86400+h*3600+mi*60+se;
}
static void iso_text(int64_t t,char out[32]){
    int64_t days=t/86400,s=t%86400;if(s<0){s+=86400;--days;}days+=719468;int64_t era=(days>=0?days:days-146096)/146097,doe=days-era*146097,yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
    int64_t y=yoe+era*400,doy=doe-(365*yoe+yoe/4-yoe/100),mp=(5*doy+2)/153,d=doy-(153*mp+2)/5+1,m=mp+(mp<10?3:-9);y+=m<=2;
    snprintf(out,32,"%04d-%02d-%02dT%02d:%02d:%02d+00:00",(int)y,(int)m,(int)d,(int)(s/3600),(int)(s/60%60),(int)(s%60));
}
/* "/v1/<user>/<client>[/<name, each byte outside [A-Za-z0-9._~/-] as %XX>]". */
static int cloud_path(const GogCloudIo *io,const char *name,char *out,size_t cap){
    int n=snprintf(out,cap,"/v1/%s/%s",io->user_id,io->client_id);if(n<0||(size_t)n>=cap)return -1;size_t at=(size_t)n;if(!name)return 0;
    if(at+1>=cap)return -1;out[at++]='/';
    for(const unsigned char *p=(const unsigned char *)name;*p;++p){
        if((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||strchr("._~/-",*p)){if(at+1>=cap)return -1;out[at++]=(char)*p;}
        else{if(at+3>=cap)return -1;static const char x[]="0123456789ABCDEF";out[at++]='%';out[at++]=x[*p>>4];out[at++]=x[*p&15];}}
    out[at]=0;return 0;
}
static int auth_headers(const GogCloudIo *io,char *h,size_t cap,const char *extra){
    int n=snprintf(h,cap,"Authorization: Bearer %s\r\nUser-Agent: " GOG_CLOUD_AGENT "\r\nX-Object-Meta-User-Agent: " GOG_CLOUD_AGENT "\r\n%s",io->access_token,extra?extra:"");
    return n<0||(size_t)n>=cap?-1:0;
}
/* Listing -> set (names "<location>/<rel>" of known locations, safe paths; deleted markers skipped). */
static int list_remote(const GogCloudIo *io,const GogCloudLocations *L,Set *out,int *status){
    char path[512],*h=memory_alloc(GOG_TOKEN_MAX+512);if(!h)return GOG_CLOUD_E_MEMORY;
    if(cloud_path(io,NULL,path,sizeof(path))||auth_headers(io,h,GOG_TOKEN_MAX+512,"Accept: application/json\r\n")){wipe_free(h,GOG_TOKEN_MAX+512);return GOG_CLOUD_E_ARGUMENT;}
    Req q={"GET",GOG_CLOUD_HOST,path,h,NULL,0,GOG_CLOUD_LIST_LIMIT};Resp r;int rc=https(io->cancel,&q,&r);wipe_free(h,GOG_TOKEN_MAX+512);
    if(rc)return io_error(rc);if(status)*status=r.status;
    if(r.status==404){resp_free(&r);return 0;}   /* nothing stored yet */
    if(r.status!=200){resp_free(&r);return status_error(r.status);}
    unsigned char *plain=NULL;size_t pn=0;if(r.gzip&&(rc=gog_cloud_gunzip(r.body,r.size,GOG_CLOUD_LIST_LIMIT,&plain,&pn))){resp_free(&r);return rc;}
    int oom=0;cJSON *root=gog_json_parse(plain?(const char *)plain:(const char *)r.body,plain?pn:r.size,&oom),*x;wipe_free(plain,pn?pn:1);resp_free(&r);
    if(!cJSON_IsArray(root)){cJSON_Delete(root);return oom?GOG_CLOUD_E_MEMORY:GOG_CLOUD_E_RESPONSE;}
    cJSON_ArrayForEach(x,root){
        const cJSON *n=cJSON_GetObjectItemCaseSensitive(x,"name"),*hs=cJSON_GetObjectItemCaseSensitive(x,"hash"),*lm=cJSON_GetObjectItemCaseSensitive(x,"last_modified");
        if(!cJSON_IsString(n)||!cJSON_IsString(hs)||strlen(hs->valuestring)!=32||!strcasecmp(hs->valuestring,GOG_CLOUD_DELETED_HASH))continue;
        const char *sl=strchr(n->valuestring,'/');if(!sl||strlen(n->valuestring)>=GOG_CLOUD_PATH_MAX||storage_relative_path_check(sl+1))continue;
        int loc=-1;for(unsigned i=0;i<L->count;++i)if((size_t)(sl-n->valuestring)==strlen(L->loc[i].name)&&!strncmp(n->valuestring,L->loc[i].name,(size_t)(sl-n->valuestring)))loc=(int)i;
        if(loc<0)continue;
        Item *it;if((rc=set_add(out,n->valuestring,&it)))break;it->loc=(uint8_t)loc;for(int k=0;k<32;++k)it->hash[k]=(char)(hs->valuestring[k]|0x20);
        it->mtime=cJSON_IsString(lm)?iso_time(lm->valuestring):-1;if(it->mtime>out->latest)out->latest=it->mtime;}
    cJSON_Delete(root);if(rc)return rc;
    set_sort(out);unsigned k=0;for(unsigned i=0;i<out->n;++i)if(!k||strcmp(nm(out,&out->v[k-1]),nm(out,&out->v[i])))out->v[k++]=out->v[i];out->n=k;   /* a repeated name: kept once */
    return 0;
}
/* ---------------------------------------------------------------- baseline GCB1 */
static uint64_t account_hash(const char *u){uint64_t h=1469598103934665603ull;for(;u&&*u;++u){h^=(unsigned char)*u;h*=1099511628211ull;}return h?h:1;}
static int base_load(const GogCloudIo *io,Set *b){
    char p[PATHBUF];if(snprintf(p,sizeof(p),"%s/" GOG_CLOUD_BASELINE_FILE,io->state_root)>=(int)sizeof(p))return -1;
    int fd=open(p,O_RDONLY|O_NOFOLLOW);if(fd<0)return 1;struct stat st;if(fstat(fd,&st)||st.st_size<24||st.st_size>64*1024*1024){close(fd);return 1;}
    unsigned char *d=memory_alloc((size_t)st.st_size);if(!d){close(fd);return -1;}size_t n=0;ssize_t r;while(n<(size_t)st.st_size&&(r=read(fd,d+n,(size_t)st.st_size-n))>0)n+=(size_t)r;close(fd);
    int ok=n==(size_t)st.st_size&&!memcmp(d,"GCB1",4);uint64_t acct=0;for(int i=0;ok&&i<8;++i)acct|=(uint64_t)d[4+i]<<(8*i);
    uint32_t crc=0;for(int i=0;ok&&i<4;++i)crc|=(uint32_t)d[n-4+i]<<(8*i);if(ok&&(crc!=crc32_update(0,d,n-4)||acct!=account_hash(io->user_id)))ok=0;
    uint32_t count=ok?(uint32_t)d[12]|(uint32_t)d[13]<<8|(uint32_t)d[14]<<16|(uint32_t)d[15]<<24:0;size_t at=16;
    for(uint32_t i=0;ok&&i<count;++i){if(at+2>n-4){ok=0;break;}size_t l=(size_t)d[at]|(size_t)d[at+1]<<8;at+=2;if(!l||l>=GOG_CLOUD_PATH_MAX||at+l+16+32+8>n-4){ok=0;break;}
        char name[GOG_CLOUD_PATH_MAX];memcpy(name,d+at,l);name[l]=0;at+=l;Item *it;if(memchr(name,0,l)||set_add(b,name,&it)){ok=0;break;}
        memcpy(it->md5,d+at,16);at+=16;memcpy(it->hash,d+at,32);it->hash[32]=0;at+=32;for(int k=0;k<8;++k)it->size|=(uint64_t)d[at+k]<<(8*k);at+=8;}
    if(ok&&at!=n-4)ok=0;wipe_free(d,(size_t)st.st_size);if(!ok){set_free(b);return 1;}set_sort(b);return 0;
}
static int base_save(const GogCloudIo *io,const Set *local,const Set *remote){
    size_t cap=24;for(unsigned i=0;i<local->n;++i)cap+=2+strlen(nm(local,&local->v[i]))+16+32+8;
    unsigned char *d=memory_alloc(cap);if(!d)return GOG_CLOUD_E_MEMORY;memcpy(d,"GCB1",4);uint64_t a=account_hash(io->user_id);for(int i=0;i<8;++i)d[4+i]=(unsigned char)(a>>(8*i));
    size_t at=16;uint32_t count=0;
    for(unsigned i=0;i<local->n;++i){const char *n=nm(local,&local->v[i]);const Item *r=set_find(remote,n);if(!r)continue;size_t l=strlen(n);
        d[at]=(unsigned char)l;d[at+1]=(unsigned char)(l>>8);at+=2;memcpy(d+at,n,l);at+=l;memcpy(d+at,local->v[i].md5,16);at+=16;memcpy(d+at,r->hash,32);at+=32;
        for(int k=0;k<8;++k)d[at+k]=(unsigned char)(local->v[i].size>>(8*k));at+=8;++count;}
    for(int i=0;i<4;++i)d[12+i]=(unsigned char)(count>>(8*i));uint32_t crc=crc32_update(0,d,at);for(int i=0;i<4;++i)d[at+i]=(unsigned char)(crc>>(8*i));at+=4;
    char p[PATHBUF],t[PATHBUF+8];int rc=GOG_CLOUD_E_LOCAL_IO;
    if(snprintf(p,sizeof(p),"%s/" GOG_CLOUD_BASELINE_FILE,io->state_root)<(int)sizeof(p)&&snprintf(t,sizeof(t),"%s.tmp",p)<(int)sizeof(t)&&!(app_paths_mkdirs(io->state_root,0700)&&errno!=EEXIST)){
        int fd=open(t,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600);if(fd>=0){int ok=write(fd,d,at)==(ssize_t)at&&!fsync(fd);ok&=!close(fd);if(ok&&!rename(t,p))rc=0;else unlink(t);}}
    wipe_free(d,cap);return rc;
}
/* ---------------------------------------------------------------- transfers */
static int mkparents(const char *path){char p[PATHBUF];snprintf(p,sizeof(p),"%s",path);for(char *s=p+1;*s;++s)if(*s=='/'){*s=0;if(mkdir(p,0755)&&errno!=EEXIST)return -1;*s='/';}return 0;}
static int local_path(const GogCloudLocations *L,char (*roots)[GOG_CLOUD_PATH_MAX],const Set *s,const Item *it,char *out,size_t cap){
    const char *n=nm(s,it),*rel=n+strlen(L->loc[it->loc].name)+1;return snprintf(out,cap,"%s/%s",roots[it->loc],rel)>=(int)cap?-1:0;
}
static int copy_file(const char *from,const char *to){
    if(mkparents(to))return -1;int in=open(from,O_RDONLY|O_NOFOLLOW);if(in<0)return -1;int out=open(to,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0644);if(out<0){close(in);return -1;}
    unsigned char b[16384];ssize_t r;int ok=1;while(ok&&(r=read(in,b,sizeof(b)))>0)ok=write(out,b,(size_t)r)==r;if(r<0)ok=0;close(in);if(close(out))ok=0;return ok?0:-1;
}
static int put_file(const GogCloudIo *io,const char *name,const char *path,int *status){
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return GOG_CLOUD_E_LOCAL_IO;struct stat st;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||(uint64_t)st.st_size>GOG_CLOUD_FILE_MAX){close(fd);return GOG_CLOUD_E_LOCAL_IO;}
    size_t n=(size_t)st.st_size;unsigned char *data=memory_alloc(n?n:1);if(!data){close(fd);return GOG_CLOUD_E_MEMORY;}
    size_t got=0;ssize_t r;while(got<n&&(r=read(fd,data+got,n-got))>0)got+=(size_t)r;close(fd);if(got!=n){wipe_free(data,n?n:1);return GOG_CLOUD_E_LOCAL_CHANGED;}
    unsigned char *gz=NULL;size_t gn=0;int rc=gog_cloud_gzip(data,n,&gz,&gn);wipe_free(data,n?n:1);if(rc)return rc;
    unsigned char m[16];md5_bytes(gz,gn,m);char extra[256],when[32],hex[33];for(int i=0;i<16;++i)snprintf(hex+2*i,3,"%02x",m[i]);iso_text((int64_t)st.st_mtime,when);
    snprintf(extra,sizeof(extra),"Content-Type: application/octet-stream\r\nContent-Encoding: gzip\r\nEtag: %s\r\nX-Object-Meta-LocalLastModified: %s\r\n",hex,when);
    char path_q[GOG_CLOUD_PATH_MAX*3+128],*h=memory_alloc(GOG_TOKEN_MAX+1024);
    if(!h||cloud_path(io,name,path_q,sizeof(path_q))||auth_headers(io,h,GOG_TOKEN_MAX+1024,extra)){wipe_free(h,GOG_TOKEN_MAX+1024);wipe_free(gz,gn);return h?GOG_CLOUD_E_PATH:GOG_CLOUD_E_MEMORY;}
    Req q={"PUT",GOG_CLOUD_HOST,path_q,h,gz,gn,64u*1024u};Resp re;rc=https(io->cancel,&q,&re);wipe_free(h,GOG_TOKEN_MAX+1024);wipe_free(gz,gn);
    if(rc)return io_error(rc);if(status)*status=re.status;int st2=re.status;resp_free(&re);return st2>=200&&st2<300?0:status_error(st2);
}
static int delete_remote(const GogCloudIo *io,const char *name,int *status){
    char path_q[GOG_CLOUD_PATH_MAX*3+128],*h=memory_alloc(GOG_TOKEN_MAX+512);if(!h)return GOG_CLOUD_E_MEMORY;
    if(cloud_path(io,name,path_q,sizeof(path_q))||auth_headers(io,h,GOG_TOKEN_MAX+512,NULL)){wipe_free(h,GOG_TOKEN_MAX+512);return GOG_CLOUD_E_PATH;}
    Req q={"DELETE",GOG_CLOUD_HOST,path_q,h,NULL,0,64u*1024u};Resp re;int rc=https(io->cancel,&q,&re);wipe_free(h,GOG_TOKEN_MAX+512);
    if(rc)return io_error(rc);if(status)*status=re.status;int st=re.status;resp_free(&re);return (st>=200&&st<300)||st==404?0:status_error(st);
}
static int get_file(const GogCloudIo *io,const char *name,const char *to,int *status){
    char path_q[GOG_CLOUD_PATH_MAX*3+128],*h=memory_alloc(GOG_TOKEN_MAX+512);if(!h)return GOG_CLOUD_E_MEMORY;
    if(cloud_path(io,name,path_q,sizeof(path_q))||auth_headers(io,h,GOG_TOKEN_MAX+512,NULL)){wipe_free(h,GOG_TOKEN_MAX+512);return GOG_CLOUD_E_PATH;}
    Req q={"GET",GOG_CLOUD_HOST,path_q,h,NULL,0,GOG_CLOUD_FILE_MAX};Resp re;int rc=https(io->cancel,&q,&re);wipe_free(h,GOG_TOKEN_MAX+512);
    if(rc)return io_error(rc);if(status)*status=re.status;if(re.status!=200){int st=re.status;resp_free(&re);return status_error(st);}
    unsigned char *plain=NULL;size_t pn=0;
    if(re.gzip||(re.size>=18&&re.body[0]==0x1f&&re.body[1]==0x8b)){rc=gog_cloud_gunzip(re.body,re.size,GOG_CLOUD_FILE_MAX,&plain,&pn);if(rc){resp_free(&re);return rc;}}
    const unsigned char *data=plain?plain:re.body;size_t n=plain?pn:re.size;int64_t when=iso_time(re.lastmod);
    rc=GOG_CLOUD_E_LOCAL_IO;
    if(!mkparents(to)){int fd=open(to,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0644);if(fd>=0){size_t at=0;ssize_t w=0;while(at<n&&(w=write(fd,data+at,n-at))>0)at+=(size_t)w;int ok=at==n&&!fsync(fd);ok&=!close(fd);
        if(ok){rc=0;if(when>0){struct timeval tv[2]={{(time_t)when,0},{(time_t)when,0}};(void)utimes(to,tv);}}}}
    wipe_free(plain,pn?pn:1);resp_free(&re);return rc;
}
static int remove_tree(const char *dir,unsigned depth){
    if(depth>GOG_CLOUD_DEPTH_MAX+2)return -1;AppDir *d=app_dir_open(dir);if(!d)return errno==ENOENT?0:-1;
    char names[32][256];unsigned k;const char *e;unsigned type;
    do{k=0;while(k<32&&(e=app_dir_next(d,&type))!=NULL)if(strcmp(e,".")&&strcmp(e,"..")&&strlen(e)<256)memcpy(names[k++],e,strlen(e)+1);
        for(unsigned i=0;i<k;++i){char p[PATHBUF];struct stat st;if(snprintf(p,sizeof(p),"%s/%s",dir,names[i])>=(int)sizeof(p)||lstat(p,&st))continue;
            if(S_ISDIR(st.st_mode)){if(remove_tree(p,depth+1)){app_dir_close(d);return -1;}}else if(unlink(p)){app_dir_close(d);return -1;}}
        if(k){app_dir_close(d);d=app_dir_open(dir);if(!d)return -1;}}while(k);
    app_dir_close(d);return rmdir(dir)&&errno!=ENOENT?-1:0;
}
int gog_cloud_sync(const GogCloudIo *io,const GogCloudLocations *L,int force,GogCloudReport *rep,int *stage,int *status){
    int stg=0,st=0,rc=0,v=GOG_CLOUD_SYNC_NONE;if(stage)*stage=0;if(status)*status=0;if(rep)memset(rep,0,sizeof(*rep));
    if(!io||!L||!rep||!io->prefix_root||!io->state_root||!id_ok(io->user_id,GOG_USER_ID_MAX)||!id_ok(io->client_id,GOG_GAME_CLIENT_MAX)||!token_ok(io->access_token))return GOG_CLOUD_E_ARGUMENT;
    if(!L->enabled)return GOG_CLOUD_E_DISABLED;
    char (*roots)[GOG_CLOUD_PATH_MAX]=memory_calloc(GOG_CLOUD_LOCATIONS_MAX,GOG_CLOUD_PATH_MAX);char *rel=memory_alloc(GOG_CLOUD_PATH_MAX),*a=memory_alloc(PATHBUF),*b=memory_alloc(PATHBUF);
    Set local,remote,base;memset(&local,0,sizeof(local));memset(&remote,0,sizeof(remote));memset(&base,0,sizeof(base));
    if(!roots||!rel||!a||!b){rc=GOG_CLOUD_E_MEMORY;goto done;}
    for(unsigned i=0;i<L->count;++i)if((rc=gog_cloud_resolve(L->loc[i].location,io->prefix_root,io->install_dir,roots[i],GOG_CLOUD_PATH_MAX))){stg=GOG_CLOUD_STAGE_SCAN;goto done;}
    stg=GOG_CLOUD_STAGE_LIST;if((rc=list_remote(io,L,&remote,&st)))goto done;
    stg=GOG_CLOUD_STAGE_SCAN;for(unsigned i=0;i<L->count&&!rc;++i){rel[0]=0;rc=scan_dir(&local,roots[i],rel,0,(uint8_t)i,L->loc[i].name,0);}if(rc)goto done;set_sort(&local);
    rep->baseline=base_load(io,&base)==0;
    int lch=0,rch=0;
    for(unsigned i=0;i<local.n;++i){const Item *x=set_find(&base,nm(&local,&local.v[i]));if(!x||memcmp(x->md5,local.v[i].md5,16))lch=1;}
    for(unsigned i=0;i<remote.n;++i){const Item *x=set_find(&base,nm(&remote,&remote.v[i]));if(!x||strcmp(x->hash,remote.v[i].hash))rch=1;}
    for(unsigned i=0;i<base.n;++i){if(!set_find(&local,nm(&base,&base.v[i])))lch=1;if(!set_find(&remote,nm(&base,&base.v[i])))rch=1;}
    if(!local.n&&!remote.n)v=GOG_CLOUD_SYNC_NONE;
    else if(!rep->baseline)v=!remote.n?GOG_CLOUD_SYNC_UPLOAD:!local.n?GOG_CLOUD_SYNC_DOWNLOAD:GOG_CLOUD_SYNC_CONFLICT;
    else v=lch&&rch?GOG_CLOUD_SYNC_CONFLICT:lch?GOG_CLOUD_SYNC_UPLOAD:rch?GOG_CLOUD_SYNC_DOWNLOAD:GOG_CLOUD_SYNC_UP_TO_DATE;
    rep->verdict=v;rep->local_files=local.n;rep->remote_files=remote.n;rep->local_bytes=local.bytes;rep->local_latest=local.latest;rep->remote_latest=remote.latest;
    if(force==GOG_CLOUD_KEEP_LOCAL)v=GOG_CLOUD_SYNC_UPLOAD;else if(force==GOG_CLOUD_KEEP_CLOUD)v=GOG_CLOUD_SYNC_DOWNLOAD;
    if(v==GOG_CLOUD_SYNC_CONFLICT||v==GOG_CLOUD_SYNC_NONE)goto done;
    if(v==GOG_CLOUD_SYNC_UP_TO_DATE){if(!rep->baseline){stg=GOG_CLOUD_STAGE_BASELINE;rc=base_save(io,&local,&remote);}goto done;}   /* equal sides: the baseline starts now */
    uint64_t total=0,doneb=0;
    if(v==GOG_CLOUD_SYNC_UPLOAD){
        for(unsigned i=0;i<local.n;++i)total+=local.v[i].size;
        for(unsigned i=0;i<local.n&&!rc;++i){const Item *it=&local.v[i],*x=set_find(&base,nm(&local,it)),*r=set_find(&remote,nm(&local,it));
            if(rep->baseline&&x&&r&&!memcmp(x->md5,it->md5,16)&&!strcmp(x->hash,r->hash)){doneb+=it->size;continue;}   /* unchanged on both sides */
            if(cancelled(io->cancel)){rc=GOG_CLOUD_E_CANCELLED;break;}
            stg=GOG_CLOUD_STAGE_UPLOAD;if(local_path(L,roots,&local,it,a,PATHBUF)){rc=GOG_CLOUD_E_PATH;break;}
            if(!(rc=put_file(io,nm(&local,it),a,&st))){++rep->uploads;doneb+=it->size;if(io->progress)io->progress(io->progress_ctx,doneb,total);}}
        for(unsigned i=0;i<remote.n&&!rc;++i)if(!set_find(&local,nm(&remote,&remote.v[i]))){stg=GOG_CLOUD_STAGE_DELETE;if(!(rc=delete_remote(io,nm(&remote,&remote.v[i]),&st)))++rep->deletes;}
    }else{
        char work[PATHBUF],backup[PATHBUF];stg=GOG_CLOUD_STAGE_WRITE;
        if(snprintf(work,sizeof(work),"%s/work",io->state_root)>=(int)sizeof(work)||snprintf(backup,sizeof(backup),"%s/backup",io->state_root)>=(int)sizeof(backup)){rc=GOG_CLOUD_E_PATH;goto done;}
        (void)remove_tree(work,0);if(app_paths_mkdirs(work,0700)&&errno!=EEXIST){rc=GOG_CLOUD_E_LOCAL_IO;goto done;}
        for(unsigned i=0;i<remote.n;++i)remote.v[i].flag=0;
        for(unsigned i=0;i<remote.n&&!rc;++i){Item *it=&remote.v[i];const Item *x=set_find(&base,nm(&remote,it)),*l=set_find(&local,nm(&remote,it));
            if(rep->baseline&&x&&l&&!strcmp(x->hash,it->hash)&&!memcmp(x->md5,l->md5,16))continue;   /* this file is the same on both sides */
            if(cancelled(io->cancel)){rc=GOG_CLOUD_E_CANCELLED;break;}
            stg=GOG_CLOUD_STAGE_DOWNLOAD;if(snprintf(a,PATHBUF,"%s/%u",work,i)>=(int)PATHBUF){rc=GOG_CLOUD_E_PATH;break;}
            if(!(rc=get_file(io,nm(&remote,it),a,&st))){it->flag=1;++rep->downloads;struct stat s2;if(!stat(a,&s2))doneb+=(uint64_t)s2.st_size;if(io->progress)io->progress(io->progress_ctx,doneb,0);}}
        /* Every file staged: backups, then the moves; local files the Cloud does not have go (backed up first). */
        stg=GOG_CLOUD_STAGE_WRITE;
        for(unsigned i=0;i<remote.n&&!rc;++i){Item *it=&remote.v[i];if(!it->flag)continue;if(local_path(L,roots,&remote,it,b,PATHBUF)){rc=GOG_CLOUD_E_PATH;break;}
            struct stat s2;if(!lstat(b,&s2)&&S_ISREG(s2.st_mode)){char bk[PATHBUF];if(snprintf(bk,sizeof(bk),"%s/%s",backup,nm(&remote,it))>=(int)sizeof(bk)||copy_file(b,bk)){rc=GOG_CLOUD_E_LOCAL_IO;break;}++rep->backed_up;}}
        for(unsigned i=0;i<local.n&&!rc;++i){const Item *it=&local.v[i];if(set_find(&remote,nm(&local,it)))continue;if(local_path(L,roots,&local,it,b,PATHBUF)){rc=GOG_CLOUD_E_PATH;break;}
            char bk[PATHBUF];if(snprintf(bk,sizeof(bk),"%s/%s",backup,nm(&local,it))>=(int)sizeof(bk)||copy_file(b,bk)||unlink(b)){rc=GOG_CLOUD_E_LOCAL_IO;break;}++rep->backed_up;++rep->deletes;}
        for(unsigned i=0;i<remote.n&&!rc;++i){Item *it=&remote.v[i];if(!it->flag)continue;snprintf(a,PATHBUF,"%s/%u",work,i);
            if(local_path(L,roots,&remote,it,b,PATHBUF)||mkparents(b)||rename(a,b)){rc=GOG_CLOUD_E_LOCAL_IO;break;}}
        (void)remove_tree(work,0);
    }
    if(rc)goto done;
    /* The new baseline: what both sides hold now (the Cloud listed again: its hashes of our uploads). */
    set_free(&remote);set_free(&local);stg=GOG_CLOUD_STAGE_LIST;if((rc=list_remote(io,L,&remote,&st)))goto done;
    stg=GOG_CLOUD_STAGE_SCAN;for(unsigned i=0;i<L->count&&!rc;++i){rel[0]=0;rc=scan_dir(&local,roots[i],rel,0,(uint8_t)i,L->loc[i].name,0);}if(rc)goto done;set_sort(&local);
    stg=GOG_CLOUD_STAGE_BASELINE;rc=base_save(io,&local,&remote);
done:
    set_free(&local);set_free(&remote);set_free(&base);memory_free(roots);memory_free(rel);memory_free(a);memory_free(b);
    if(rc&&stage)*stage=stg;if(status)*status=st;return rc;
}
