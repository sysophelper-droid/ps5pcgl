/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(epic): Epic playtime: library read and session reports | Czas gry Epic: odczyt z biblioteki i raporty sesji */
/* Epic Games playtime: read (library sync) and session reports (docs/PLAYTIME.md). Nothing here logs. */
#include "epic_playtime.h"
#if defined(__has_include)
#if __has_include("build_info.h")
#include "build_info.h"
#endif
#endif
/* Interactive builds only (like ui_bridge_net.c): the non-interactive payload has no private store or sockets. */
#if !defined(PS5PCGL_INTERACTIVE) || PS5PCGL_INTERACTIVE
#include "game_id.h"
#include "memory_budget.h"
#include "private_store.h"
#include "net_platform.h"
#include "steam_transport.h"
#include "../third_party/cjson/cJSON.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define T_MAGIC "EPT1"
#define Q_MAGIC "EPQ1"
#define VERSION 1u
#define T_HEADER 52u                 /* magic 4, version 1, pad 3, account 32, fetched_at 8, count 4 */
#define Q_HEADER 48u                 /* magic 4, version 1, pad 3, machine id 36, count 4 */
#define Q_RECORD 162u                /* id 4, state 1, attempts 1, appName 64, account 32, session 36, start/end/created 8 each */
#define T_FILE_MAX (T_HEADER+EPIC_PLAYTIME_TABLE_MAX*8u+4u)
#define Q_FILE_MAX (Q_HEADER+EPIC_PLAYTIME_QUEUE_MAX*Q_RECORD+4u)
enum {Q_OPEN=1,Q_CLOSED=2};
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static uint32_t crc32_bytes(const unsigned char *p,size_t n){uint32_t c=~0u;while(n--){c^=*p++;for(int k=0;k<8;++k)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;}
static void put32(unsigned char *b,uint32_t v){for(int i=0;i<4;++i)b[i]=(unsigned char)(v>>(8*i));}
static void put64(unsigned char *b,uint64_t v){for(int i=0;i<8;++i)b[i]=(unsigned char)(v>>(8*i));}
static uint32_t get32(const unsigned char *b){return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
static uint64_t get64(const unsigned char *b){uint64_t v=0;for(int i=7;i>=0;--i)v=v<<8|b[i];return v;}
static int name_char(char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-';}
int epic_playtime_name_valid(const char *s){if(!s||!s[0]||s[0]=='.')return 0;size_t n=0;while(s[n]){if(n>=EPIC_NAME_MAX-1||!name_char(s[n]))return 0;++n;}return 1;}
static int account_valid(const char *s){if(!s)return 0;for(unsigned i=0;i<32;++i)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return 0;return !s[32];}
static int session_valid(const char *s){if(!s)return 0;size_t n=strlen(s);if(!n||n>36)return 0;for(size_t i=0;i<n;++i)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')||(s[i]>='A'&&s[i]<='F')||s[i]=='-'))return 0;return 1;}
static int epic_id(uint32_t id){return game_id_valid(id)&&GAME_ID_PROVIDER(id)==PROVIDER_EPIC;}
static uint64_t now_or(uint64_t now){return now?now:(uint64_t)time(NULL);}

/* ---------------------------------------------------------------- pure helpers */
static int space(char c){return c==' '||c=='\t'||c=='\r'||c=='\n';}
static cJSON *parse(const char *json,size_t size){
    if(!json||!size||memchr(json,0,size))return NULL;const char *end=NULL;
    cJSON *j=cJSON_ParseWithLengthOpts(json,size,&end,0);if(!j)return NULL;
    for(const char *p=end;p&&p<json+size;++p)if(!space(*p)){cJSON_Delete(j);return NULL;}
    return j;
}
static int seconds_of(const cJSON *v,uint32_t *out){
    if(!cJSON_IsNumber(v))return -1;double d=v->valuedouble;if(!(d>=0&&d<=4294967295.0)||d!=(double)(uint64_t)d)return -1;*out=(uint32_t)d;return 0;
}
/* One record: 0 and the artifact/seconds, -1 malformed. */
static int record(const cJSON *o,const char *account_id,const char **artifact,uint32_t *seconds){
    if(!cJSON_IsObject(o))return -1;
    const cJSON *a=cJSON_GetObjectItemCaseSensitive(o,"artifactId"),*t=cJSON_GetObjectItemCaseSensitive(o,"totalTime"),*acc=cJSON_GetObjectItemCaseSensitive(o,"accountId");
    if(!cJSON_IsString(a)||!epic_playtime_name_valid(a->valuestring)||seconds_of(t,seconds))return -1;
    if(acc&&(!cJSON_IsString(acc)||!account_id||strcmp(acc->valuestring,account_id)))return -1;
    *artifact=a->valuestring;return 0;
}
static int ptr_cmp(const void *a,const void *b){return strcmp(*(const char *const *)a,*(const char *const *)b);}
int epic_playtime_parse_all(const char *json,size_t size,const char *account_id,EpicPlaytimeVisit visit,void *ctx){
    if(!visit||size>EPIC_PLAYTIME_JSON_MAX)return EPIC_PLAYTIME_E_ARGUMENT;
    cJSON *j=parse(json,size);if(!cJSON_IsArray(j)){cJSON_Delete(j);return EPIC_PLAYTIME_E_RESPONSE;}
    int n=cJSON_GetArraySize(j);if(n<0||(unsigned)n>EPIC_PLAYTIME_RECORDS_MAX){cJSON_Delete(j);return EPIC_PLAYTIME_E_RESPONSE;}
    const char **names=memory_alloc((size_t)(n?n:1)*sizeof(*names));if(!names){cJSON_Delete(j);return STEAM_IO_LIMIT;}
    int rc=0,k=0;uint32_t s;const char *a;
    for(const cJSON *o=j->child;o;o=o->next){if(record(o,account_id,&a,&s)){rc=EPIC_PLAYTIME_E_RESPONSE;break;}names[k++]=a;}
    if(!rc&&k>1){qsort(names,(size_t)k,sizeof(*names),ptr_cmp);for(int i=1;i<k;++i)if(!strcmp(names[i-1],names[i])){rc=EPIC_PLAYTIME_E_RESPONSE;break;}}
    memory_free(names);
    if(!rc)for(const cJSON *o=j->child;o;o=o->next){(void)record(o,account_id,&a,&s);int v=visit(ctx,a,s);if(v<0){rc=v;break;}}
    cJSON_Delete(j);return rc?rc:k;
}
int epic_playtime_parse_one(const char *json,size_t size,const char *account_id,const char *artifact,uint32_t *seconds){
    if(!seconds||!artifact||size>EPIC_PLAYTIME_ONE_MAX)return EPIC_PLAYTIME_E_ARGUMENT;
    cJSON *j=parse(json,size);const char *a;uint32_t s;int rc=EPIC_PLAYTIME_E_RESPONSE;
    if(j&&!record(j,account_id,&a,&s)&&!strcmp(a,artifact)){*seconds=s;rc=0;}
    cJSON_Delete(j);return rc;
}
/* UTC civil date from days since 1970 (gmtime_r is not importable in the native app; same as epic_cloud.c). */
static void civil_from_days(int64_t z,int *y,int *m,int *d){z+=719468;int64_t era=(z>=0?z:z-146096)/146097,doe=z-era*146097,yoe=(doe-doe/1460+doe/36524-doe/146096)/365,doy=doe-(365*yoe+yoe/4-yoe/100),mp=(5*doy+2)/153;*d=(int)(doy-(153*mp+2)/5+1);*m=(int)(mp<10?mp+3:mp-9);*y=(int)(yoe+era*400+(*m<=2));}
int epic_playtime_iso8601(uint64_t unix_s,char out[32]){
    if(!out||unix_s>253402300799ull)return -1;int y,mo,d,s=(int)(unix_s%86400);civil_from_days((int64_t)(unix_s/86400),&y,&mo,&d);
    return snprintf(out,32,"%04d-%02d-%02dT%02d:%02d:%02d.000Z",y,mo,d,s/3600,s/60%60,s%60)==24?0:-1;
}
int epic_playtime_body(const char *machine,const char *artifact,uint64_t start,uint64_t end,char *out,size_t cap){
    char a[32],b[32];if(!out||!session_valid(machine)||strlen(machine)!=36||!epic_playtime_name_valid(artifact)||start>=end||epic_playtime_iso8601(start,a)||epic_playtime_iso8601(end,b))return -1;
    int n=snprintf(out,cap,"{\"machineId\":\"%s\",\"artifactId\":\"%s\",\"startTime\":\"%s\",\"endTime\":\"%s\",\"startSegment\":true,\"endSegment\":true}",machine,artifact,a,b);
    return n<0||(size_t)n>=cap?-1:n;
}

/* ---------------------------------------------------------------- table */
typedef struct {uint32_t id,seconds;} Row;
static pthread_mutex_t table_lock=PTHREAD_MUTEX_INITIALIZER;
static Row table[EPIC_PLAYTIME_TABLE_MAX];static unsigned table_count;static char table_account[33];static uint64_t table_fetched;
static int table_loaded;static char table_dir[1024];static atomic_uint table_revision;
static int row_cmp(const void *a,const void *b){uint32_t x=((const Row *)a)->id,y=((const Row *)b)->id;return x<y?-1:x>y;}
static Row *row_find(uint32_t id){Row key={id,0};return table_count?bsearch(&key,table,table_count,sizeof(Row),row_cmp):NULL;}
void epic_playtime_set_dir(const char *dir){pthread_mutex_lock(&table_lock);if(dir&&dir[0]=='/'&&strlen(dir)<sizeof(table_dir))snprintf(table_dir,sizeof(table_dir),"%s",dir);pthread_mutex_unlock(&table_lock);}
static int table_save_locked(void){
    if(!table_dir[0])return 0;PrivateStore st;if(private_store_open(&st,table_dir,EPIC_PLAYTIME_LOCK))return -1;int rc;
    if(!table_count&&!table_account[0])rc=private_store_remove(&st,EPIC_PLAYTIME_FILE);
    else{
        size_t n=T_HEADER+(size_t)table_count*8u+4u;unsigned char *b=memory_calloc(1,n);if(!b){private_store_close(&st);errno=ENOMEM;return -1;}
        memcpy(b,T_MAGIC,4);b[4]=VERSION;memcpy(b+8,table_account,32);put64(b+40,table_fetched);put32(b+48,table_count);
        for(unsigned i=0;i<table_count;++i){put32(b+T_HEADER+8u*i,table[i].id);put32(b+T_HEADER+8u*i+4,table[i].seconds);}
        put32(b+n-4,crc32_bytes(b,n-4));rc=private_store_write(&st,EPIC_PLAYTIME_FILE,b,n);wipe(b,n);memory_free(b);
    }
    int e=errno;private_store_close(&st);errno=e;return rc?-1:0;
}
static int table_load_locked(const char *dir){
    PrivateStore st;if(private_store_open(&st,dir,EPIC_PLAYTIME_LOCK))return -1;
    unsigned char *b=memory_alloc(T_FILE_MAX);if(!b){private_store_close(&st);errno=ENOMEM;return -1;}size_t n=0;
    int rc=private_store_read(&st,EPIC_PLAYTIME_FILE,b,T_FILE_MAX,&n),e=errno;private_store_close(&st);
    if(!rc){
        uint32_t count=n>=T_HEADER+4?get32(b+48):0;
        if(n<T_HEADER+4||memcmp(b,T_MAGIC,4)||b[4]!=VERSION||count>EPIC_PLAYTIME_TABLE_MAX||n!=T_HEADER+(size_t)count*8u+4u||get32(b+n-4)!=crc32_bytes(b,n-4)){rc=-1;e=EBADMSG;}
        else{
            char acc[33];memcpy(acc,b+8,32);acc[32]=0;
            for(uint32_t i=0;i<count&&!rc;++i){uint32_t id=get32(b+T_HEADER+8u*i);if(!epic_id(id)||(i&&id<=get32(b+T_HEADER+8u*(i-1))))rc=-1;}
            if(rc||(acc[0]&&!account_valid(acc))){rc=-1;e=EBADMSG;}
            else{for(uint32_t i=0;i<count;++i){table[i].id=get32(b+T_HEADER+8u*i);table[i].seconds=get32(b+T_HEADER+8u*i+4);}table_count=count;memcpy(table_account,acc,33);table_fetched=get64(b+40);}
        }
    }
    wipe(b,T_FILE_MAX);memory_free(b);errno=e;return rc;
}
static void ensure_loaded_locked(void){if(!table_loaded&&table_dir[0]){table_loaded=1;(void)table_load_locked(table_dir);}}
int epic_playtime_table_load(const char *dir){
    if(!dir||dir[0]!='/'){errno=EINVAL;return -1;}pthread_mutex_lock(&table_lock);int rc=table_load_locked(dir),e=errno;if(rc>=0)table_loaded=1;pthread_mutex_unlock(&table_lock);errno=e;return rc;
}
int epic_playtime_publish(const char *account_id,const uint32_t *ids,const uint32_t *seconds,unsigned count,uint64_t fetched_at){
    if(!account_valid(account_id)||(count&&(!ids||!seconds))||count>EPIC_PLAYTIME_TABLE_MAX){errno=EINVAL;return -1;}
    pthread_mutex_lock(&table_lock);unsigned n=0;
    for(unsigned i=0;i<count;++i)if(epic_id(ids[i]))table[n++]=(Row){ids[i],seconds[i]};
    qsort(table,n,sizeof(Row),row_cmp);unsigned k=0;for(unsigned i=0;i<n;++i)if(!k||table[k-1].id!=table[i].id)table[k++]=table[i];
    table_count=k;memcpy(table_account,account_id,33);table_fetched=fetched_at;table_loaded=1;
    int rc=table_save_locked(),e=errno;pthread_mutex_unlock(&table_lock);errno=e;return rc;
}
/* One game's total after a session (insert or update). */
static void table_set(const char *account_id,uint32_t id,uint32_t seconds){
    pthread_mutex_lock(&table_lock);ensure_loaded_locked();
    if(table_account[0]&&strcmp(table_account,account_id)){pthread_mutex_unlock(&table_lock);return;}   /* another account's table */
    Row *r=row_find(id);int changed=0;
    if(r){changed=r->seconds!=seconds;r->seconds=seconds;}
    else if(table_count<EPIC_PLAYTIME_TABLE_MAX&&epic_id(id)){table[table_count++]=(Row){id,seconds};qsort(table,table_count,sizeof(Row),row_cmp);changed=1;}
    if(!table_account[0])memcpy(table_account,account_id,33);
    if(changed){(void)table_save_locked();atomic_fetch_add(&table_revision,1u);}
    pthread_mutex_unlock(&table_lock);
}
int epic_playtime_lookup(uint32_t id,uint32_t *seconds){
    pthread_mutex_lock(&table_lock);ensure_loaded_locked();Row *r=row_find(id);if(r&&seconds)*seconds=r->seconds;pthread_mutex_unlock(&table_lock);return r!=NULL;
}
unsigned epic_playtime_apply(ContractApp *apps,uint32_t count){
    if(!apps)return 0;unsigned known=0;pthread_mutex_lock(&table_lock);ensure_loaded_locked();
    for(uint32_t i=0;i<count;++i){if(GAME_ID_PROVIDER(apps[i].appid)!=PROVIDER_EPIC)continue;Row *r=row_find(apps[i].appid);
        apps[i].has_playtime=r!=NULL;apps[i].playtime_minutes=r?r->seconds/60u:0;known+=r!=NULL;}
    pthread_mutex_unlock(&table_lock);return known;
}
void epic_playtime_forget(const char *account_id){
    pthread_mutex_lock(&table_lock);ensure_loaded_locked();
    if(!account_id||strcmp(table_account,account_id)){int had=table_count||table_account[0];table_count=0;table_account[0]=0;table_fetched=0;if(had)(void)table_save_locked();}
    pthread_mutex_unlock(&table_lock);
}
unsigned epic_playtime_revision(void){return atomic_load(&table_revision);}

/* ---------------------------------------------------------------- queue */
typedef struct {uint32_t id;uint8_t state,attempts;char app[EPIC_NAME_MAX],account[33],session[37];uint64_t start,end,created;} Entry;
typedef struct {char machine[37];unsigned count;Entry e[EPIC_PLAYTIME_QUEUE_MAX];} Queue;
static pthread_mutex_t queue_lock=PTHREAD_MUTEX_INITIALIZER,flush_lock=PTHREAD_MUTEX_INITIALIZER;
static void field_get(char *out,size_t cap,const unsigned char *b,size_t n){size_t k=0;while(k<n&&k+1<cap&&b[k])++k;memcpy(out,b,k);out[k]=0;}
static int queue_load(PrivateStore *st,Queue *q){
    memset(q,0,sizeof(*q));unsigned char *b=memory_alloc(Q_FILE_MAX);if(!b){errno=ENOMEM;return -1;}size_t n=0;
    int rc=private_store_read(st,EPIC_PLAYTIME_QUEUE_FILE,b,Q_FILE_MAX,&n),e=errno;
    if(rc==1)rc=0;
    else if(!rc){
        uint32_t count=n>=Q_HEADER+4?get32(b+44):0;
        if(n<Q_HEADER+4||memcmp(b,Q_MAGIC,4)||b[4]!=VERSION||count>EPIC_PLAYTIME_QUEUE_MAX||n!=Q_HEADER+(size_t)count*Q_RECORD+4u||get32(b+n-4)!=crc32_bytes(b,n-4)){rc=-1;e=EBADMSG;}
        else{
            field_get(q->machine,sizeof(q->machine),b+8,36);if(q->machine[0]&&!session_valid(q->machine))q->machine[0]=0;
            for(uint32_t i=0;i<count;++i){const unsigned char *r=b+Q_HEADER+(size_t)i*Q_RECORD;Entry x;memset(&x,0,sizeof(x));
                x.id=get32(r);x.state=r[4];x.attempts=r[5];field_get(x.app,sizeof(x.app),r+6,64);field_get(x.account,sizeof(x.account),r+70,32);
                field_get(x.session,sizeof(x.session),r+102,36);x.start=get64(r+138);x.end=get64(r+146);x.created=get64(r+154);
                if(!epic_id(x.id)||(x.state!=Q_OPEN&&x.state!=Q_CLOSED)||!epic_playtime_name_valid(x.app)||(x.account[0]&&!account_valid(x.account))||!session_valid(x.session))continue;   /* a bad record goes, the rest stays */
                q->e[q->count++]=x;}
        }
    }
    wipe(b,Q_FILE_MAX);memory_free(b);errno=e;return rc;
}
static int queue_save(PrivateStore *st,const Queue *q){
    if(!q->count&&!q->machine[0])return private_store_remove(st,EPIC_PLAYTIME_QUEUE_FILE);
    size_t n=Q_HEADER+(size_t)q->count*Q_RECORD+4u;unsigned char *b=memory_calloc(1,n);if(!b){errno=ENOMEM;return -1;}
    memcpy(b,Q_MAGIC,4);b[4]=VERSION;memcpy(b+8,q->machine,strlen(q->machine));put32(b+44,q->count);
    for(unsigned i=0;i<q->count;++i){unsigned char *r=b+Q_HEADER+(size_t)i*Q_RECORD;const Entry *x=q->e+i;
        put32(r,x->id);r[4]=x->state;r[5]=x->attempts;memcpy(r+6,x->app,strlen(x->app));memcpy(r+70,x->account,strlen(x->account));
        memcpy(r+102,x->session,strlen(x->session));put64(r+138,x->start);put64(r+146,x->end);put64(r+154,x->created);}
    put32(b+n-4,crc32_bytes(b,n-4));int rc=private_store_write(st,EPIC_PLAYTIME_QUEUE_FILE,b,n),e=errno;wipe(b,n);memory_free(b);errno=e;return rc;
}
static void queue_remove(Queue *q,unsigned i){memmove(q->e+i,q->e+i+1,(q->count-i-1)*sizeof(Entry));--q->count;wipe(q->e+q->count,sizeof(Entry));}
static unsigned queue_prune(Queue *q,uint64_t now){
    unsigned dropped=0;
    for(unsigned i=0;i<q->count;){const Entry *x=q->e+i;
        int old=x->state==Q_OPEN?x->created+EPIC_PLAYTIME_OPEN_AGE_S<now:x->end+EPIC_PLAYTIME_QUEUE_AGE_S<now;
        if(old||x->attempts>=EPIC_PLAYTIME_ATTEMPTS_MAX){queue_remove(q,i);++dropped;}else ++i;}
    return dropped;
}
/* Opens the store, loads, runs fn, saves when fn returns >= 0 with changed set. */
typedef int (*QueueEdit)(Queue *q,void *ctx,int *changed);
static int queue_edit(const char *dir,QueueEdit fn,void *ctx,uint64_t now){
    if(!dir||dir[0]!='/'){errno=EINVAL;return -1;}
    Queue *q=memory_alloc(sizeof(*q));if(!q){errno=ENOMEM;return -1;}
    pthread_mutex_lock(&queue_lock);PrivateStore st;int rc=-1,e=0;
    if(!private_store_open(&st,dir,EPIC_PLAYTIME_LOCK)){
        int damaged=queue_load(&st,q)<0;   /* a damaged file is replaced: losing sessions beats blocking reports for good */
        int changed=damaged||queue_prune(q,now)>0;rc=fn(q,ctx,&changed);
        if(rc>=0&&changed&&queue_save(&st,q))rc=-1;e=errno;private_store_close(&st);
    }else e=errno;
    pthread_mutex_unlock(&queue_lock);wipe(q,sizeof(*q));memory_free(q);errno=e;return rc;
}
typedef struct {uint32_t id;const char *app,*account,*session;uint64_t start,end,now;} Edit;
static int begin_fn(Queue *q,void *ctx,int *changed){
    const Edit *d=ctx;for(unsigned i=0;i<q->count;++i)if(!strcmp(q->e[i].session,d->session)){queue_remove(q,i);break;}
    if(q->count==EPIC_PLAYTIME_QUEUE_MAX){unsigned old=0;for(unsigned i=1;i<q->count;++i)if(q->e[i].created<q->e[old].created)old=i;queue_remove(q,old);}
    Entry *x=q->e+q->count++;memset(x,0,sizeof(*x));x->id=d->id;x->state=Q_OPEN;snprintf(x->app,sizeof(x->app),"%s",d->app);
    snprintf(x->account,sizeof(x->account),"%s",d->account?d->account:"");snprintf(x->session,sizeof(x->session),"%s",d->session);x->created=d->now;*changed=1;return 0;
}
int epic_playtime_begin(const char *dir,uint32_t id,const char *app,const char *account,const char *session,uint64_t now){
    if(!epic_id(id)||!epic_playtime_name_valid(app)||(account&&account[0]&&!account_valid(account))||!session_valid(session)){errno=EINVAL;return -1;}
    Edit d={id,app,account,session,0,0,now_or(now)};return queue_edit(dir,begin_fn,&d,d.now);
}
static int end_fn(Queue *q,void *ctx,int *changed){
    const Edit *d=ctx;
    for(unsigned i=0;i<q->count;++i){Entry *x=q->e+i;if(x->state!=Q_OPEN||x->id!=d->id||strcmp(x->session,d->session))continue;*changed=1;
        if(d->start&&d->end>d->start&&d->end-d->start<=EPIC_PLAYTIME_SESSION_MAX_S){x->state=Q_CLOSED;x->start=d->start;x->end=d->end;return 0;}
        queue_remove(q,i);return 1;}
    return 1;
}
int epic_playtime_end(const char *dir,const char *session,uint32_t id,uint64_t start,uint64_t end,uint64_t now){
    if(!epic_id(id)||!session_valid(session)){errno=EINVAL;return -1;}
    Edit d={id,NULL,NULL,session,start,end,now_or(now)};return queue_edit(dir,end_fn,&d,d.now);
}
static int info_fn(Queue *q,void *ctx,int *changed){(void)changed;EpicPlaytimeQueueInfo *o=ctx;for(unsigned i=0;i<q->count;++i){o->open+=q->e[i].state==Q_OPEN;o->closed+=q->e[i].state==Q_CLOSED;}return 0;}
int epic_playtime_queue_info(const char *dir,uint64_t now,EpicPlaytimeQueueInfo *out){if(!out){errno=EINVAL;return -1;}memset(out,0,sizeof(*out));return queue_edit(dir,info_fn,out,now_or(now));}

/* ---------------------------------------------------------------- network */
static _Atomic(EpicPlaytimeTransport) transport_make;
void epic_playtime_set_transport(EpicPlaytimeTransport make){atomic_store(&transport_make,make);}
static atomic_int never;
static int request_ok(const EpicPlaytimeRequest *r){size_t n=r&&r->token?strlen(r->token):0;if(!n||n>EPIC_LIBRARY_TOKEN_MAX||!account_valid(r->account_id))return 0;for(size_t i=0;i<n;++i)if((unsigned char)r->token[i]<0x21||(unsigned char)r->token[i]>0x7e)return 0;return 1;}
static int cancelled(const EpicPlaytimeRequest *r){return r->cancel&&atomic_load(r->cancel);}
static int call(const EpicPlaytimeRequest *r,int method,const char *path,const char *body,size_t limit,unsigned char **out,size_t *size,int *status){
    *out=NULL;*size=0;*status=0;EpicPlaytimeTransport make=atomic_load(&transport_make);if(!make)return EPIC_PLAYTIME_E_NO_TRANSPORT;
    if(cancelled(r))return STEAM_IO_CANCELLED;
    EpicCloudTransport t;memset(&t,0,sizeof(t));make(&t,r->cancel?r->cancel:&never);if(!t.send)return EPIC_PLAYTIME_E_NO_TRANSPORT;
    char auth[EPIC_LIBRARY_TOKEN_MAX+16];snprintf(auth,sizeof(auth),"bearer %s",r->token);
    EpicCloudRequest q={method,EPIC_PLAYTIME_HOST,path,auth,body?"application/json":NULL,(const unsigned char *)body,body?strlen(body):0,limit};
    unsigned retry=0;int rc=t.send(t.ctx,&q,out,size,status,&retry);wipe(auth,sizeof(auth));
    if(rc&&*out){wipe(*out,*size);memory_free(*out);*out=NULL;*size=0;}
    return rc;
}
static void body_free(unsigned char *b,size_t n){if(b){wipe(b,n);memory_free(b);}}
static int http_error(int status){return status==401||status==403?EPIC_PLAYTIME_E_AUTH:status==429||status>=500?EPIC_PLAYTIME_E_SERVER:EPIC_PLAYTIME_E_RESPONSE;}
int epic_playtime_fetch_all(const EpicPlaytimeRequest *r,EpicPlaytimeVisit visit,void *ctx){
    if(!request_ok(r)||!visit)return EPIC_PLAYTIME_E_ARGUMENT;char path[128];snprintf(path,sizeof(path),"/library/api/public/playtime/account/%s/all",r->account_id);
    unsigned char *b=NULL;size_t n=0;int status=0,rc=call(r,EPIC_CLOUD_GET,path,NULL,EPIC_PLAYTIME_JSON_MAX,&b,&n,&status);
    if(!rc)rc=status==200?epic_playtime_parse_all((const char *)b,n,r->account_id,visit,ctx):http_error(status);
    body_free(b,n);wipe(path,sizeof(path));return rc;
}
static int fetch_one(const EpicPlaytimeRequest *r,const char *app,uint32_t *seconds){
    char path[192];snprintf(path,sizeof(path),"/library/api/public/playtime/account/%s/artifact/%s",r->account_id,app);
    unsigned char *b=NULL;size_t n=0;int status=0,rc=call(r,EPIC_CLOUD_GET,path,NULL,EPIC_PLAYTIME_ONE_MAX,&b,&n,&status);
    if(!rc)rc=status==200?epic_playtime_parse_one((const char *)b,n,r->account_id,app,seconds):http_error(status);
    body_free(b,n);wipe(path,sizeof(path));return rc;
}
/* Flush: the candidates are copied out under the queue lock, sent without it, and the results applied by session. */
typedef struct {Entry e[EPIC_PLAYTIME_QUEUE_MAX];int result[EPIC_PLAYTIME_QUEUE_MAX];unsigned count;const char *account;char machine[37];} Batch;
enum {R_NONE=0,R_SENT=1,R_REJECTED=2,R_RETRY=3};
static void new_machine(char out[37]){
    unsigned char u[16];if(np_random(u,sizeof(u))){memset(u,0,sizeof(u));uint64_t t=(uint64_t)time(NULL);memcpy(u,&t,sizeof(t));}
    u[6]=(unsigned char)((u[6]&0x0f)|0x40);u[8]=(unsigned char)((u[8]&0x3f)|0x80);
    snprintf(out,37,"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",u[0],u[1],u[2],u[3],u[4],u[5],u[6],u[7],u[8],u[9],u[10],u[11],u[12],u[13],u[14],u[15]);
}
static int collect_fn(Queue *q,void *ctx,int *changed){
    Batch *b=ctx;if(!q->machine[0]){new_machine(q->machine);*changed=1;}memcpy(b->machine,q->machine,37);b->count=0;
    for(unsigned i=0;i<q->count;++i){const Entry *x=q->e+i;if(x->state==Q_CLOSED&&(!x->account[0]||!strcmp(x->account,b->account)))b->e[b->count++]=*x;}
    return 0;
}
static int apply_fn(Queue *q,void *ctx,int *changed){
    Batch *b=ctx;
    for(unsigned k=0;k<b->count;++k){if(b->result[k]==R_NONE)continue;
        for(unsigned i=0;i<q->count;++i){Entry *x=q->e+i;if(x->state!=Q_CLOSED||strcmp(x->session,b->e[k].session))continue;*changed=1;
            if(b->result[k]==R_RETRY){if(++x->attempts>=EPIC_PLAYTIME_ATTEMPTS_MAX)queue_remove(q,i);}else queue_remove(q,i);break;}}
    return 0;
}
int epic_playtime_flush(const EpicPlaytimeRequest *r,EpicPlaytimeFlush *out){
    EpicPlaytimeFlush f;memset(&f,0,sizeof(f));if(out)*out=f;
    if(!request_ok(r)||!r->dir)return EPIC_PLAYTIME_E_ARGUMENT;
    if(!atomic_load(&transport_make))return EPIC_PLAYTIME_E_NO_TRANSPORT;
    Batch *b=memory_calloc(1,sizeof(*b));if(!b)return STEAM_IO_LIMIT;b->account=r->account_id;
    pthread_mutex_lock(&flush_lock);uint64_t now=now_or(r->now);int rc=0;
    if(queue_edit(r->dir,collect_fn,b,now)<0)rc=EPIC_PLAYTIME_E_STORE;
    char path[96],body[512];snprintf(path,sizeof(path),"/library/api/public/playtime/account/%s",r->account_id);
    for(unsigned k=0;!rc&&k<b->count;++k){
        if(epic_playtime_body(b->machine,b->e[k].app,b->e[k].start,b->e[k].end,body,sizeof(body))<0){b->result[k]=R_REJECTED;++f.rejected;continue;}
        unsigned char *resp=NULL;size_t n=0;int status=0,x=call(r,EPIC_CLOUD_PUT,path,body,EPIC_PLAYTIME_ONE_MAX,&resp,&n,&status);body_free(resp,n);wipe(body,sizeof(body));
        f.status=x?0:status;
        if(x){b->result[k]=x==STEAM_IO_CANCELLED?R_NONE:R_RETRY;rc=x;}
        else if(status>=200&&status<300){b->result[k]=R_SENT;++f.sent;}
        else if(status==401){rc=EPIC_PLAYTIME_E_AUTH;}   /* expired token: kept as is, the next sync has a fresh one */
        else if(status==403){b->result[k]=R_RETRY;rc=EPIC_PLAYTIME_E_AUTH;}   /* no UPDATE right (?): counted, dropped after the attempts limit */
        else if(status==429||status>=500){b->result[k]=R_RETRY;rc=EPIC_PLAYTIME_E_SERVER;}
        else{b->result[k]=R_REJECTED;++f.rejected;}
    }
    for(unsigned k=0;k<b->count;++k)if(b->result[k]==R_NONE||b->result[k]==R_RETRY)++f.kept;
    if(b->count&&queue_edit(r->dir,apply_fn,b,now)<0&&!rc)rc=EPIC_PLAYTIME_E_STORE;
    /* The new totals of the reported games (a failed read leaves the table as it was). */
    for(unsigned k=0;k<b->count;++k){if(b->result[k]!=R_SENT||cancelled(r))continue;uint32_t s=0;if(!fetch_one(r,b->e[k].app,&s)){table_set(r->account_id,b->e[k].id,s);++f.updated;}}
    pthread_mutex_unlock(&flush_lock);wipe(path,sizeof(path));wipe(b,sizeof(*b));memory_free(b);if(out)*out=f;return rc;
}
int epic_playtime_after_session(const char *dir,const char *token,const char *account,atomic_int *cancel){
    EpicPlaytimeRequest r={dir,token,account,cancel,0};EpicPlaytimeFlush f;int rc=epic_playtime_flush(&r,&f);
    return f.updated?1:rc<0?rc:0;
}

/* ---------------------------------------------------------------- library hook */
static pthread_mutex_t hook_lock=PTHREAD_MUTEX_INITIALIZER;
static struct {int state;unsigned count;uint64_t hash,fetched;char account[33];uint32_t seconds[EPIC_LIBRARY_ITEMS_MAX];uint8_t known[EPIC_LIBRARY_ITEMS_MAX];
               uint16_t index[EPIC_LIBRARY_ITEMS_MAX];const EpicLibrary *lib;uint32_t ids[EPIC_LIBRARY_ITEMS_MAX],out[EPIC_LIBRARY_ITEMS_MAX];} stage;
static uint64_t names_hash(const EpicLibrary *l){uint64_t h=1469598103934665603ull;for(unsigned i=0;i<l->count;++i){for(const char *p=l->games[i].app_name;*p;++p)h=(h^(unsigned char)*p)*1099511628211ull;h=(h^0xff)*1099511628211ull;}return h^l->count;}
static int index_cmp(const void *a,const void *b){return strcmp(stage.lib->games[*(const uint16_t *)a].app_name,stage.lib->games[*(const uint16_t *)b].app_name);}
static int stage_visit(void *ctx,const char *artifact,uint32_t seconds){
    (void)ctx;unsigned lo=0,hi=stage.count;
    while(lo<hi){unsigned mid=lo+(hi-lo)/2;int c=strcmp(stage.lib->games[stage.index[mid]].app_name,artifact);if(!c){stage.seconds[stage.index[mid]]=seconds;stage.known[stage.index[mid]]=1;return 0;}if(c<0)lo=mid+1;else hi=mid;}
    return 0;   /* not in this library (not owned, filtered, mods) */
}
void epic_playtime_library_hook(int phase,const EpicLibraryRequest *r,const EpicLibrary *l){
    if(!l||!l->games||l->count>EPIC_LIBRARY_ITEMS_MAX)return;
    pthread_mutex_lock(&hook_lock);
    if(phase==EPIC_LIBRARY_PLAYTIME_FETCH){
        stage.state=0;
        if(r&&account_valid(r->account_id)){
            if(r->catalog_dir){epic_playtime_set_dir(r->catalog_dir);EpicPlaytimeRequest q={r->catalog_dir,r->token,r->account_id,r->cancel,0};EpicPlaytimeFlush f;(void)epic_playtime_flush(&q,&f);}
            stage.lib=l;stage.count=l->count;memset(stage.known,0,sizeof(stage.known));memset(stage.seconds,0,sizeof(stage.seconds));
            for(unsigned i=0;i<l->count;++i)stage.index[i]=(uint16_t)i;qsort(stage.index,l->count,sizeof(uint16_t),index_cmp);
            EpicPlaytimeRequest q={r->catalog_dir,r->token,r->account_id,r->cancel,0};
            int rc=epic_playtime_fetch_all(&q,stage_visit,NULL);stage.lib=NULL;
            stage.state=rc>=0?1:-1;stage.hash=names_hash(l);stage.fetched=(uint64_t)time(NULL);memcpy(stage.account,r->account_id,33);
        }
    }else if(phase==EPIC_LIBRARY_PLAYTIME_IDS&&stage.state){
        if(stage.state==1&&stage.count==l->count&&stage.hash==names_hash(l)){
            unsigned n=0;for(unsigned i=0;i<l->count;++i)if(stage.known[i]&&l->games[i].id){stage.ids[n]=l->games[i].id;stage.out[n++]=stage.seconds[i];}
            (void)epic_playtime_publish(stage.account,stage.ids,stage.out,n,stage.fetched);
        }else if(stage.state<0)epic_playtime_forget(stage.account);   /* no answer: another account's table must not show */
        stage.state=0;wipe(stage.account,sizeof(stage.account));
    }
    pthread_mutex_unlock(&hook_lock);
}
#ifdef EPIC_PLAYTIME_TEST
void epic_playtime_test_reset(void){
    pthread_mutex_lock(&table_lock);table_count=0;table_account[0]=0;table_fetched=0;table_loaded=0;table_dir[0]=0;atomic_store(&table_revision,0u);pthread_mutex_unlock(&table_lock);
    pthread_mutex_lock(&hook_lock);memset(&stage,0,sizeof(stage));pthread_mutex_unlock(&hook_lock);atomic_store(&transport_make,NULL);
}
#endif
#else
/* Non-interactive payload: no playtime (ISO C needs a declaration). */
typedef int epic_playtime_unused;
#endif
