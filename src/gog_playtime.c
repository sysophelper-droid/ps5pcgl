/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(gog): GOG playtime queue and reports | Kolejka i raporty czasu gry GOG */
/* GOG playtime queue and reports (gog_playtime.h). Endpoints as described in GOG_DESIGN §6 (Heroic gog/games.ts); written
 * from scratch. No JSON library: the answers are one number (the launch pipeline links this module). Nothing is logged. */
#include "gog_playtime.h"
#include "memory_budget.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAGIC "GPQ1"
#define REC 80u
static pthread_mutex_t queue_lock=PTHREAD_MUTEX_INITIALIZER;
static _Atomic(GogPlaytimeHttp) transport;
void gog_playtime_set_transport(GogPlaytimeHttp h){atomic_store(&transport,h);}
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static uint32_t crc32_bytes(const unsigned char *p,size_t n){uint32_t c=0xffffffffu;for(size_t i=0;i<n;++i){c^=p[i];for(int k=0;k<8;++k)c=(c>>1)^(0xedb88320u&(0u-(c&1u)));}return ~c;}
static void put32(unsigned char *p,uint32_t v){for(int i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static void put64(unsigned char *p,uint64_t v){for(int i=0;i<8;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint32_t get32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t get64(const unsigned char *p){return (uint64_t)get32(p)|(uint64_t)get32(p+4)<<32;}
typedef struct {uint32_t id;uint8_t state,attempts;uint64_t product,start,end,opened;char session[GOG_PLAYTIME_SESSION_ID];} Entry;
static uint64_t now_s(uint64_t now){if(now)return now;time_t t=time(NULL);return t>0?(uint64_t)t:0;}
int gog_playtime_parse(const char *json,size_t size,uint32_t *minutes){
    if(!json||!minutes||!size||size>GOG_PLAYTIME_JSON_MAX||memchr(json,0,size))return GOG_PLAYTIME_E_RESPONSE;
    char *t=memory_alloc(size+1);if(!t)return GOG_PLAYTIME_E_RESPONSE;memcpy(t,json,size);t[size]=0;
    const char *k=strstr(t,"\"time_sum\"");int rc=GOG_PLAYTIME_E_RESPONSE;
    if(k&&!strstr(k+10,"\"time_sum\"")){const char *p=k+10;while(*p==' '||*p=='\t'||*p=='\n'||*p=='\r')++p;
        if(*p==':'){++p;while(*p==' '||*p=='\t'||*p=='\n'||*p=='\r')++p;char *e=NULL;
            if(*p>='0'&&*p<='9'){unsigned long long v=strtoull(p,&e,10);if(e&&(*e==','||*e=='}'||*e==' '||*e=='\n'||*e=='\r')&&v<=0xffffffffull){*minutes=(uint32_t)v;rc=0;}}}}
    memory_free(t);return rc;
}
static int path_of(const char *dir,char *out,size_t cap){return snprintf(out,cap,"%s/" GOG_PLAYTIME_QUEUE_FILE,dir)>=(int)cap?-1:0;}
/* Caller holds queue_lock. n entries (absent file = 0); a damaged file reads as empty. */
static int load(const char *dir,Entry *e,unsigned *n){
    *n=0;char p[1100];if(path_of(dir,p,sizeof(p))){errno=ENAMETOOLONG;return -1;}
    int fd=open(p,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT?0:-1;
    unsigned char *b=memory_alloc(12+GOG_PLAYTIME_QUEUE_MAX*REC+8);if(!b){close(fd);errno=ENOMEM;return -1;}
    ssize_t r=read(fd,b,12+GOG_PLAYTIME_QUEUE_MAX*REC+8);close(fd);
    if(r>=12&&!memcmp(b,MAGIC,4)){uint32_t c=get32(b+4);size_t need=8+(size_t)c*REC+4;
        if(c<=GOG_PLAYTIME_QUEUE_MAX&&(size_t)r==need&&get32(b+need-4)==crc32_bytes(b,need-4)){
            for(uint32_t i=0;i<c;++i){const unsigned char *x=b+8+i*REC;Entry *o=&e[i];o->id=get32(x);o->state=x[4];o->attempts=x[5];o->product=get64(x+8);o->start=get64(x+16);
                o->end=get64(x+24);o->opened=get64(x+32);memcpy(o->session,x+40,GOG_PLAYTIME_SESSION_ID);o->session[GOG_PLAYTIME_SESSION_ID-1]=0;}
            *n=c;}}
    wipe(b,12+GOG_PLAYTIME_QUEUE_MAX*REC+8);memory_free(b);return 0;
}
static int save(const char *dir,const Entry *e,unsigned n){
    char p[1100],t[1110];if(path_of(dir,p,sizeof(p))||snprintf(t,sizeof(t),"%s.tmp",p)>=(int)sizeof(t)){errno=ENAMETOOLONG;return -1;}
    if(!n)return unlink(p)&&errno!=ENOENT?-1:0;
    size_t sz=8+(size_t)n*REC+4;unsigned char *b=memory_calloc(1,sz);if(!b){errno=ENOMEM;return -1;}
    memcpy(b,MAGIC,4);put32(b+4,n);
    for(unsigned i=0;i<n;++i){unsigned char *x=b+8+i*REC;put32(x,e[i].id);x[4]=e[i].state;x[5]=e[i].attempts;put64(x+8,e[i].product);put64(x+16,e[i].start);put64(x+24,e[i].end);put64(x+32,e[i].opened);memcpy(x+40,e[i].session,GOG_PLAYTIME_SESSION_ID);}
    put32(b+sz-4,crc32_bytes(b,sz-4));
    int fd=open(t,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600),rc=-1,err=EIO;
    if(fd>=0){int ok=write(fd,b,sz)==(ssize_t)sz&&!fsync(fd);ok&=!close(fd);if(ok&&!rename(t,p))rc=0;else{err=errno?errno:EIO;unlink(t);}}else err=errno;
    wipe(b,sz);memory_free(b);if(rc)errno=err;return rc;
}
/* Old open entries (app killed) and old closed ones go. */
static unsigned prune(Entry *e,unsigned n,uint64_t now){
    unsigned k=0;for(unsigned i=0;i<n;++i){const Entry *x=&e[i];
        if(x->state==1&&now>x->opened+GOG_PLAYTIME_OPEN_AGE_S)continue;
        if(x->state==2&&now>x->end+GOG_PLAYTIME_QUEUE_AGE_S)continue;
        if(x->state!=1&&x->state!=2)continue;e[k++]=*x;}
    return k;
}
static int session_ok(const char *s){size_t n=s?strlen(s):0;if(!n||n>=GOG_PLAYTIME_SESSION_ID)return 0;for(size_t i=0;i<n;++i)if((unsigned char)s[i]<33||(unsigned char)s[i]>126)return 0;return 1;}
int gog_playtime_begin(const char *dir,uint32_t id,uint64_t product,const char *session,uint64_t now){
    if(!dir||!id||!product||!session_ok(session)){errno=EINVAL;return -1;}now=now_s(now);
    Entry *e=memory_calloc(GOG_PLAYTIME_QUEUE_MAX+1,sizeof(Entry));if(!e){errno=ENOMEM;return -1;}unsigned n=0;
    pthread_mutex_lock(&queue_lock);int rc=load(dir,e,&n);
    if(!rc){n=prune(e,n,now);if(n>=GOG_PLAYTIME_QUEUE_MAX){memmove(e,e+1,(n-1)*sizeof(Entry));--n;}   /* the oldest goes when full */
        Entry *x=&e[n++];memset(x,0,sizeof(*x));x->id=id;x->state=1;x->product=product;x->opened=now;snprintf(x->session,sizeof(x->session),"%s",session);rc=save(dir,e,n);}
    pthread_mutex_unlock(&queue_lock);int err=errno;memory_free(e);errno=err;return rc;
}
int gog_playtime_end(const char *dir,const char *session,uint32_t id,uint64_t start,uint64_t end,uint64_t now){
    if(!dir||!session_ok(session)){errno=EINVAL;return -1;}now=now_s(now);
    Entry *e=memory_calloc(GOG_PLAYTIME_QUEUE_MAX+1,sizeof(Entry));if(!e){errno=ENOMEM;return -1;}unsigned n=0;
    pthread_mutex_lock(&queue_lock);int rc=load(dir,e,&n),out=1;
    if(!rc){n=prune(e,n,now);for(unsigned i=0;i<n;++i){Entry *x=&e[i];if(x->state!=1||x->id!=id||strcmp(x->session,session))continue;
            if(start&&end>start&&end-start>=60&&end-start<=GOG_PLAYTIME_SESSION_MAX_S){x->state=2;x->start=start;x->end=end;out=0;}
            else{memmove(x,x+1,(n-i-1)*sizeof(Entry));--n;}
            break;}
        rc=save(dir,e,n);}
    pthread_mutex_unlock(&queue_lock);int err=errno;memory_free(e);errno=err;return rc?-1:out;
}
int gog_playtime_queue_info(const char *dir,uint64_t now,GogPlaytimeQueueInfo *o){
    if(!dir||!o){errno=EINVAL;return -1;}memset(o,0,sizeof(*o));Entry *e=memory_calloc(GOG_PLAYTIME_QUEUE_MAX+1,sizeof(Entry));if(!e){errno=ENOMEM;return -1;}unsigned n=0;
    pthread_mutex_lock(&queue_lock);int rc=load(dir,e,&n);if(!rc){unsigned k=prune(e,n,now_s(now));if(k!=n)rc=save(dir,e,k);n=k;}pthread_mutex_unlock(&queue_lock);
    for(unsigned i=0;i<n;++i){if(e[i].state==1)++o->open;else ++o->closed;}memory_free(e);return rc;
}
static int headers(const GogToken *s,char *h,size_t cap,int post){
    int n=snprintf(h,cap,"Authorization: Bearer %s\r\nUser-Agent: " GOG_USER_AGENT "\r\nAccept: application/json\r\n%s",s->access_token,post?"Content-Type: application/json\r\n":"");
    return n<0||(size_t)n>=cap?-1:0;
}
static int user_ok(const char *u){size_t n=strlen(u);if(!n||n>GOG_USER_ID_MAX||u[0]<'1'||u[0]>'9')return 0;for(size_t i=0;i<n;++i)if(u[i]<'0'||u[i]>'9')return 0;return 1;}
static int session_valid(const GogToken *s){return s&&s->access_token[0]&&user_ok(s->user_id);}
int gog_playtime_flush(const char *dir,const GogToken *s,atomic_int *cancel,uint64_t now){
    if(!dir||!session_valid(s))return GOG_PLAYTIME_E_ARGUMENT;GogPlaytimeHttp http=atomic_load(&transport);if(!http)return GOG_PLAYTIME_E_NO_TRANSPORT;now=now_s(now);
    Entry *e=memory_calloc(GOG_PLAYTIME_QUEUE_MAX+1,sizeof(Entry));char *h=memory_alloc(GOG_TOKEN_MAX+256);if(!e||!h){memory_free(e);memory_free(h);return GOG_PLAYTIME_E_STORE;}
    unsigned n=0;int sent=0,stop=0;
    pthread_mutex_lock(&queue_lock);
    if(load(dir,e,&n)){pthread_mutex_unlock(&queue_lock);memory_free(e);memory_free(h);return GOG_PLAYTIME_E_STORE;}
    n=prune(e,n,now);
    for(unsigned i=0;i<n&&!stop;){
        Entry *x=&e[i];if(x->state!=2){++i;continue;}
        if(cancel&&atomic_load(cancel))break;
        char path[160],body[96];snprintf(path,sizeof(path),"/games/%" PRIu64 "/users/%s/sessions",x->product,s->user_id);
        int bn=snprintf(body,sizeof(body),"{\"session_date\":%" PRIu64 ",\"time\":%" PRIu64 "}",x->start,(x->end-x->start)/60u);
        if(headers(s,h,GOG_TOKEN_MAX+256,1)){stop=GOG_PLAYTIME_E_ARGUMENT;break;}
        int status=0;unsigned char *out=NULL;size_t on=0;int rc=http(cancel,"POST",GOG_PLAYTIME_HOST,path,h,(const unsigned char *)body,(size_t)bn,GOG_PLAYTIME_JSON_MAX,&status,&out,&on);
        if(out){wipe(out,on);memory_free(out);}wipe(h,GOG_TOKEN_MAX+256);
        if(!rc&&status>=200&&status<300){memmove(x,x+1,(n-i-1)*sizeof(Entry));--n;++sent;continue;}
        if(!rc&&(status==401||status==403)){stop=GOG_PLAYTIME_E_AUTH;break;}
        if(!rc&&status>=400&&status<500&&status!=429){memmove(x,x+1,(n-i-1)*sizeof(Entry));--n;continue;}   /* refused: never sent again */
        if(++x->attempts>=GOG_PLAYTIME_ATTEMPTS_MAX){memmove(x,x+1,(n-i-1)*sizeof(Entry));--n;}
        stop=rc?rc:GOG_PLAYTIME_E_SERVER;
    }
    int sv=save(dir,e,n);pthread_mutex_unlock(&queue_lock);memory_free(e);wipe(h,GOG_TOKEN_MAX+256);memory_free(h);
    if(sv)return GOG_PLAYTIME_E_STORE;return stop&&!sent?stop:sent;
}
int gog_playtime_after_session(const char *dir,const GogToken *s,atomic_int *cancel){int rc=gog_playtime_flush(dir,s,cancel,0);return rc<0?rc:0;}
int gog_playtime_read(const GogToken *s,uint64_t product,atomic_int *cancel,uint32_t *minutes){
    if(!session_valid(s)||!product||!minutes)return GOG_PLAYTIME_E_ARGUMENT;GogPlaytimeHttp http=atomic_load(&transport);if(!http)return GOG_PLAYTIME_E_NO_TRANSPORT;
    char path[160],*h=memory_alloc(GOG_TOKEN_MAX+256);if(!h)return GOG_PLAYTIME_E_STORE;snprintf(path,sizeof(path),"/games/%" PRIu64 "/users/%s/sessions",product,s->user_id);
    if(headers(s,h,GOG_TOKEN_MAX+256,0)){memory_free(h);return GOG_PLAYTIME_E_ARGUMENT;}
    int status=0;unsigned char *out=NULL;size_t on=0;int rc=http(cancel,"GET",GOG_PLAYTIME_HOST,path,h,NULL,0,GOG_PLAYTIME_JSON_MAX,&status,&out,&on);wipe(h,GOG_TOKEN_MAX+256);memory_free(h);
    int r;if(rc)r=rc;else if(status==404)r=0;else if(status==401||status==403)r=GOG_PLAYTIME_E_AUTH;else if(status!=200)r=GOG_PLAYTIME_E_SERVER;
    else r=gog_playtime_parse((const char *)out,on,minutes)?GOG_PLAYTIME_E_RESPONSE:1;
    if(out){wipe(out,on);memory_free(out);}return r;
}
