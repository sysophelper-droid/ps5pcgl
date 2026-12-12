/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): ShadowMountPlus local API client (Home tile registration) | Klient lokalnego API ShadowMountPlus (rejestracja kafelków Home) */
#include "smp_client.h"
#include "app_paths.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "runtime_prospero.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void smp_client_init(SmpClient *c,const LocalNetOps *net){if(!c)return;c->net=net?net:local_net_default();c->port=SMP_PORT;c->timeout_ms=SMP_TIMEOUT_MS;}
int smp_title_allowed(const char *t)
{
    if(!t||strlen(t)!=9||memcmp(t,"PPSA",4)) return 0;
    if(!strcmp(t,APP_PATHS_RUNTIME_TITLE_ID)) return 1;
    if(!strcmp(t,APP_PATHS_TITLE_ID)) return 0;
    unsigned v=0;
    for(unsigned i=4;i<9;++i){if(t[i]<'0'||t[i]>'9')return 0;v=v*10+(unsigned)(t[i]-'0');}
    return v>=99200&&v<=99899;
}
static int ci_prefix(const char *s,size_t n,const char *word)
{
    size_t k=strlen(word);if(n<k) return 0;
    for(size_t i=0;i<k;++i){char a=s[i],b=word[i];if(a>='A'&&a<='Z')a=(char)(a+32);if(a!=b)return 0;}
    return 1;
}
/* Response framing: status line, headers, then Content-Length, chunked or close-delimited body. */
static int parse_response(char *raw,size_t n,int *status,char **body,size_t *body_size)
{
    char *end=NULL;
    for(size_t i=0;i+3<n;++i) if(!memcmp(raw+i,"\r\n\r\n",4)){end=raw+i;break;}
    if(!end||n<12||memcmp(raw,"HTTP/1.",7)||raw[8]!=' ') return -1;
    int code=0;for(int i=9;i<12;++i){if(raw[i]<'0'||raw[i]>'9')return -1;code=code*10+(raw[i]-'0');}
    *status=code;
    size_t header_size=(size_t)(end-raw);
    long long length=-1;int chunked=0;
    for(size_t at=0;at<header_size;) {
        size_t e=at;while(e<header_size&&raw[e]!='\r')++e;
        const char *line=raw+at;size_t k=e-at;at=e+2;
        if(ci_prefix(line,k,"content-length:")) {
            const char *v=line+15;size_t m=k-15;while(m&&*v==' '){++v;--m;}
            length=0;if(!m) return -1;
            for(size_t i=0;i<m;++i){if(v[i]<'0'||v[i]>'9'||length>SMP_RESPONSE_LIMIT)return -1;length=length*10+(v[i]-'0');}
        } else if(ci_prefix(line,k,"transfer-encoding:")) {
            const char *v=line+18;size_t m=k-18;while(m&&*v==' '){++v;--m;}
            if(m==7&&ci_prefix(v,m,"chunked")) chunked=1; else return -1;
        }
    }
    char *b=end+4;size_t available=n-(size_t)(b-raw);
    if(chunked) {
        size_t in=0,outp=0;
        for(;;) {
            size_t size=0,digits=0;
            while(in<available&&b[in]!='\r'&&b[in]!=';'){char c=b[in++];int d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;if(d<0||++digits>8)return -1;size=size*16+(size_t)d;}
            while(in<available&&b[in]!='\n')++in;
            if(in>=available||!digits) return -1;
            ++in;
            if(!size) break;
            if(size>available-in||available-in-size<2||b[in+size]!='\r'||b[in+size+1]!='\n') return -1;
            memmove(b+outp,b+in,size);outp+=size;in+=size+2;
        }
        available=outp;
    } else if(length>=0) {
        if((size_t)length>available) return -1;
        available=(size_t)length;
    }
    b[available]=0;*body=b;*body_size=available;return 0;
}
int smp_post(const SmpClient *c,const char *route,const char *body,int *http_status,char **response,size_t *size)
{
    if(!c||!c->net||!route||route[0]!='/'||strlen(route)>128||!body||!http_status||!response||!size){errno=EINVAL;return -1;}
    *response=NULL;*size=0;*http_status=0;
    for(const char *p=route;*p;++p) if(!((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||*p=='/'||*p=='_'||*p=='-')){errno=EINVAL;return -1;}
    size_t body_length=strlen(body);
    char head[512];
    int n=snprintf(head,sizeof(head),"POST %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nContent-Type: application/json\r\n"
                   "Content-Length: %zu\r\nConnection: close\r\nAccept: application/json\r\n\r\n",route,c->port,body_length);
    if(n<0||(size_t)n>=sizeof(head)){errno=E2BIG;return -1;}
    const LocalNetOps *net=c->net;
    int fd=net->connect(net->context,c->port,c->timeout_ms);
    if(fd<0) return -1;
    char *raw=memory_alloc(SMP_RESPONSE_LIMIT+4096+1);size_t used=0;int rc=-1;
    if(!raw) goto done;
    if(net->send(net->context,fd,head,(size_t)n,c->timeout_ms)||net->send(net->context,fd,body,body_length,c->timeout_ms)) goto done;
    for(;;) {
        if(used>=SMP_RESPONSE_LIMIT+4096){errno=EFBIG;goto done;}
        long got=net->recv(net->context,fd,raw+used,SMP_RESPONSE_LIMIT+4096-used,c->timeout_ms);
        if(got<0) goto done;
        if(!got) break;
        used+=(size_t)got;
    }
    raw[used]=0;
    char *b;size_t bn;
    if(parse_response(raw,used,http_status,&b,&bn)){errno=EPROTO;goto done;}
    memmove(raw,b,bn+1);*response=raw;*size=bn;raw=NULL;rc=0;
    done:{int error=errno;memory_free(raw);net->close(net->context,fd);errno=error;}
    return rc;
}
int smp_status(const char *json,size_t size,uint64_t *code)
{
    size_t v;
    if(!json||!code||runtime_json_validate(json,size)||runtime_json_find(json,size,0,"status",&v)||runtime_json_u64(json,size,v,code)) return -1;
    return 0;
}
static int text_of(const char *s,size_t n,size_t object,const char *key,char *out,size_t capacity)
{
    size_t v;out[0]=0;int f=runtime_json_find(s,n,object,key,&v);
    if(f) return f;
    return runtime_json_string(s,n,v,out,capacity)?-1:0;
}
/* 1/0 present, -1 absent or not a bool. */
static int flag_of(const char *s,size_t n,size_t object,const char *key)
{size_t v;int b;if(runtime_json_find(s,n,object,key,&v)||runtime_json_bool(s,n,v,&b))return -1;return b;}
static int title_shape(const char *t)
{
    if(strlen(t)!=9) return 0;
    for(unsigned i=0;i<9;++i) if(i<4?(t[i]<'A'||t[i]>'Z'):(t[i]<'0'||t[i]>'9')) return 0;
    return 1;
}
int smp_parse_games(const char *s,size_t n,const char *title,const char *homebrew,int *state)
{
    uint64_t code;size_t v,cursor,item;char expected[APP_PATHS_MAX],id[32],path[APP_PATHS_MAX],type[32],runtime_path[APP_PATHS_MAX];
    if(!state) return -1;
    *state=SMP_UNAVAILABLE;
    if(!title||!title_shape(title)||smp_status(s,n,&code)||code) return -1;
    if(snprintf(expected,sizeof(expected),"%s/%s",homebrew?homebrew:APP_PATHS_HOMEBREW,title)>=(int)sizeof(expected)) return -1;
    if(runtime_json_find(s,n,0,"games",&v)||s[v]!='[') return -1;
    int result=SMP_ABSENT;unsigned matches=0;int k;cursor=v;
    while((k=runtime_json_next(s,n,&cursor,&item))==1) {
        /* An incomplete inventory can never imply absence. */
        if(text_of(s,n,item,"title_id",id,sizeof(id))||!title_shape(id)) return -1;
        if(strcmp(id,title)) continue;
        if(text_of(s,n,item,"path",path,sizeof(path))>0) path[0]=0;
        int managed=flag_of(s,n,item,"managed");
        int has_runtime=text_of(s,n,item,"runtime_path",runtime_path,sizeof(runtime_path))==0,has_type=text_of(s,n,item,"source_type",type,sizeof(type))==0;
        int installed=flag_of(s,n,item,"installed"),mounted=flag_of(s,n,item,"mounted"),available=flag_of(s,n,item,"source_available");
        /* SMP keeps a tombstone row after removal: treat it as absent. */
        if(managed==0&&path[0]&&!strcmp(path,expected)&&has_runtime&&!strcmp(runtime_path,path)&&has_type&&!strcmp(type,"folder")&&
           installed==0&&mounted==0&&available==0) continue;
        if(++matches>1){*state=SMP_COLLISION;return 0;}
        if(!path[0]||managed<0) return -1;
        if(strcmp(path,expected)||!managed){result=SMP_COLLISION;continue;}
        if(installed<0||available<0||!has_type||!type[0]) return -1;
        result=installed&&available&&!strcmp(type,"folder")?SMP_READY:SMP_PENDING;
    }
    if(k<0) return -1;
    *state=result;return 0;
}
static int post_status(const SmpClient *c,const char *route,const char *body,SmpResult *r,int stage_ok)
{
    char *response=NULL;size_t size=0;int http=0;uint64_t code=0;
    memset(r,0,sizeof(*r));r->stage=SMP_STAGE_REFUSED;
    if(smp_post(c,route,body,&http,&response,&size)){r->code=(uint32_t)errno;r->stage=SMP_STAGE_UNCERTAIN;memory_free(response);return -1;}
    int parsed=smp_status(response,size,&code);memory_free(response);
    if(parsed||code>0xffffffffu){r->code=EPROTO;errno=EPROTO;return -1;}
    r->code=(uint32_t)code;r->ok=code==0;
    if(r->ok) r->stage=stage_ok;
    else errno=EIO;
    return r->ok?0:-1;
}
int smp_query(const SmpClient *c,const char *title,int *state)
{
    char *response=NULL;size_t size=0;int http=0;
    if(!state){errno=EINVAL;return -1;}
    *state=SMP_UNAVAILABLE;
    if(!title_shape(title?title:"")){errno=EINVAL;return -1;}
    if(smp_post(c,"/api/v1/games","{}",&http,&response,&size)) return -1;
    char homebrew[APP_PATHS_MAX];
    int rc=app_paths_build(APP_PATH_HOMEBREW,0,NULL,homebrew,sizeof(homebrew))?-1:smp_parse_games(response,size,title,homebrew,state);
    memory_free(response);
    if(rc){*state=SMP_UNAVAILABLE;errno=EPROTO;}
    return rc;
}
static int source_body(const char *title,char *out,size_t capacity)
{
    char homebrew[APP_PATHS_MAX],path[APP_PATHS_MAX];size_t used=0;
    if(app_paths_build(APP_PATH_HOMEBREW,0,NULL,homebrew,sizeof(homebrew))||snprintf(path,sizeof(path),"%s/%s",homebrew,title)>=(int)sizeof(path)) return -1;
    if(capacity<16) return -1;
    memcpy(out,"{\"path\":",8);used=8;
    if(runtime_json_put_string(out,capacity,&used,path)||used+2>capacity) return -1;
    out[used++]='}';out[used]=0;return 0;
}
int smp_register(const SmpClient *c,const char *title,SmpResult *result)
{
    SmpResult local;SmpResult *r=result?result:&local;memset(r,0,sizeof(*r));
    char body[APP_PATHS_MAX+32];int state;
    if(!smp_title_allowed(title)){r->stage=SMP_STAGE_TITLE;r->code=EINVAL;errno=EINVAL;return -1;}
    if(smp_query(c,title,&state)){r->stage=SMP_STAGE_QUERY;r->code=EIO;diag_emit(DIAG_RUNTIME_FAILED,700,SMP_STAGE_QUERY);errno=EIO;return -1;}
    if(state==SMP_COLLISION){r->stage=SMP_STAGE_COLLISION;r->code=EEXIST;diag_emit(DIAG_RUNTIME_FAILED,700,SMP_STAGE_COLLISION);errno=EEXIST;return -1;}
    if(state==SMP_READY){r->ok=1;r->stage=SMP_STAGE_REGISTERED;diag_emit(DIAG_RUNTIME_STAGE,700,SMP_STAGE_REGISTERED);return 0;}
    /* Already submitted and waiting for its scan: never submit it again. */
    if(state==SMP_PENDING){r->ok=1;r->stage=SMP_STAGE_PENDING;diag_emit(DIAG_RUNTIME_STAGE,700,SMP_STAGE_PENDING);return 0;}
    if(source_body(title,body,sizeof(body))){r->stage=SMP_STAGE_TITLE;r->code=ENAMETOOLONG;errno=ENAMETOOLONG;return -1;}
    if(post_status(c,"/api/v1/manual/add",body,r,SMP_STAGE_PENDING)) {
        /* No answer: the add may have happened; the caller only queries now. */
        if(r->stage==SMP_STAGE_UNCERTAIN){r->code=ETIMEDOUT;errno=ETIMEDOUT;}
        diag_emit(DIAG_RUNTIME_FAILED,701,r->stage);return -1;
    }
    SmpResult scan;
    if(post_status(c,"/api/v1/scan","{}",&scan,SMP_STAGE_REGISTERED)) {r->ok=1;r->stage=SMP_STAGE_SCAN_DEFERRED;r->code=0;}
    else *r=scan;
    diag_emit(DIAG_RUNTIME_STAGE,700,r->stage);
    return 0;
}
int smp_remove_source(const SmpClient *c,const char *title,SmpResult *result)
{
    SmpResult local;SmpResult *r=result?result:&local;char body[APP_PATHS_MAX+32];
    memset(r,0,sizeof(*r));
    if(!smp_title_allowed(title)||source_body(title,body,sizeof(body))){r->stage=SMP_STAGE_TITLE;errno=EINVAL;return -1;}
    return post_status(c,"/api/v1/manual/remove",body,r,SMP_STAGE_DONE);
}
int smp_uninstall(const SmpClient *c,const char *title,SmpResult *result)
{
    SmpResult local;SmpResult *r=result?result:&local;char body[64];
    memset(r,0,sizeof(*r));
    if(!smp_title_allowed(title)){r->stage=SMP_STAGE_TITLE;errno=EINVAL;return -1;}
    snprintf(body,sizeof(body),"{\"title_id\":\"%s\"}",title);
    return post_status(c,"/api/v1/games/uninstall",body,r,SMP_STAGE_DONE);
}
