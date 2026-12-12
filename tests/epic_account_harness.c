/* SPDX-License-Identifier: GPL-3.0-or-later
 * Epic account end to end (tests/test_epic_account.py): the production EpicAccount worker (epic_account.c) with the
 * Epic provider (provider_epic.c, epic_auth.c, epic_library.c) against a local fake TLS Epic, attached to a real
 * NetworkClient (aggregated library, network_client.c) whose Steam catalog comes from the NETWORK_CLIENT_TEST hook,
 * and a second NetworkClient as the images worker (Epic covers through the provider's artwork operations).
 *   epic_account_harness <store> <op> [args]...   one JSON line per op on stdout; diagnostics as {"diag":id,...} lines on
 *   stderr (written by worker threads at any time).
 *   connect <port> | second <ms> | commit | uncommit | epic | noepic | login | cancel | logout | sync | code <text>
 *   wait <state> <ms>          until the Epic state is <state> with no job (phase idle) and no sync loading
 *   waitattach <count> <ms>    until the aggregated library holds <count> Epic entries (provider_games + DLC)
 *   status | catalog | cover <appid> <ms> | large <appid> <kind> <ms> | mem */
#include "epic_account.h"
#include "provider_epic.h"
#include "network_client.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include "steam_transport.h"
#include "epic_auth.h"
#include "net_platform.h"
#include "cover_image.h"
#include "game_id.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <pthread.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int network_test_commit_catalog(NetworkClient *c,ContractApp *apps,uint32_t count);
static pthread_mutex_t out_lock=PTHREAD_MUTEX_INITIALIZER;
void diag_emit(diag_event event,int result,int error){pthread_mutex_lock(&out_lock);fprintf(stderr,"{\"diag\":%d,\"result\":%d,\"error\":%d}\n",(int)event,result,error);pthread_mutex_unlock(&out_lock);}
/* B3: the after-session report hook (epic_playtime_after_session in the app). */
static atomic_int pt_calls,pt_valid,pt_return;static char pt_store[1024];
static int pt_hook(const char *dir,const char *token,const char *account,atomic_int *cancel){
    int ok=dir&&!strcmp(dir,pt_store)&&token&&token[0]&&account&&strlen(account)==32&&cancel;atomic_store(&pt_valid,ok);atomic_fetch_add(&pt_calls,1);return atomic_load(&pt_return);}
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static void jstr(const char *k,const char *v){printf(",\"%s\":\"",k);for(const unsigned char *p=(const unsigned char *)v;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<32)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
static void status_json(const char *op,EpicAccount *a){
    EpicAccountStatus s;epic_account_status(a,&s);
    printf("{\"op\":\"%s\",\"state\":%d,\"phase\":%d,\"error\":%d,\"storage\":%d,\"sync\":%d,\"games\":%u,\"dlc\":%u,\"unsupported\":%u,\"dropped\":%u,\"attached\":%u,\"expires\":%d",
           op,s.state,s.phase,s.error,s.storage,s.sync,s.games,s.dlc,s.unsupported,s.dropped,s.attached,s.expires_at>(uint64_t)time(NULL));
    jstr("qr",s.qr);jstr("user_code",s.user_code);jstr("name",s.display_name);printf("}\n");fflush(stdout);(void)out_lock;
}
static void steam_commit(NetworkClient *c){
    ContractApp *apps=memory_calloc(3,sizeof(*apps));
    apps[0]=(ContractApp){.appid=20,.name="Steam A",.source_type="game"};apps[1]=(ContractApp){.appid=30,.name="Steam B",.source_type="game"};
    apps[2]=(ContractApp){.appid=40,.app_type=1,.name="Steam DLC",.source_type="dlc"};
    int rc=network_test_commit_catalog(c,apps,3);printf("{\"op\":\"commit\",\"rc\":%d}\n",rc);
}
static uint32_t epic_entries(NetworkClient *c){
    NetworkStatus *s=calloc(1,sizeof(*s));network_status(c,s);uint32_t n=0;
    if(s->catalog&&s->licenses_state==2){ContractApp *rows=calloc(64,sizeof(*rows));uint32_t total=0;
        int k=network_catalog_window(c,0,64,rows,&total);for(int i=0;i<k;++i)n+=GAME_ID_PROVIDER(rows[i].appid)==PROVIDER_EPIC;free(rows);}
    free(s);return n;
}
int main(int argc,char **argv){
    if(argc<2)return 2;const char *store=argv[1];
    NetworkClient *net=network_create_with_store(store),*images=network_create_with_store(store);EpicAccount *a=NULL;
    if(!net||!images)return 3;
    network_catalog_default_filter(net,-1);
    for(int i=2;i<argc;++i){const char *op=argv[i];
        if(!strcmp(op,"connect")&&i+1<argc){steam_test_connect_override("127.0.0.1",(unsigned)atoi(argv[++i]));printf("{\"op\":\"connect\"}\n");}
        else if(!strcmp(op,"second")&&i+1<argc){epic_test_second_ms=(unsigned)atoi(argv[++i]);printf("{\"op\":\"second\"}\n");}
        else if(!strcmp(op,"commit"))steam_commit(net);
        else if(!strcmp(op,"uncommit")){int rc=network_test_commit_catalog(net,NULL,0);printf("{\"op\":\"uncommit\",\"rc\":%d}\n",rc);}
        else if(!strcmp(op,"epic")){a=epic_account_create(store,net);printf("{\"op\":\"epic\",\"ok\":%d}\n",a!=NULL);}
        else if(!strcmp(op,"noepic")){epic_account_destroy(a);a=NULL;printf("{\"op\":\"noepic\"}\n");}
        else if(!strcmp(op,"login")||!strcmp(op,"cancel")||!strcmp(op,"logout")||!strcmp(op,"sync")){
            int cmd=!strcmp(op,"login")?EPIC_CMD_LOGIN:!strcmp(op,"cancel")?EPIC_CMD_CANCEL:!strcmp(op,"logout")?EPIC_CMD_LOGOUT:EPIC_CMD_SYNC;
            printf("{\"op\":\"%s\",\"rc\":%d}\n",op,epic_account_command(a,cmd,NULL));}
        else if(!strcmp(op,"code")&&i+1<argc){printf("{\"op\":\"code\",\"rc\":%d}\n",epic_account_command(a,EPIC_CMD_CODE,argv[++i]));}
        else if(!strcmp(op,"wait")&&i+2<argc){
            int want=atoi(argv[i+1]);unsigned ms=(unsigned)atoi(argv[i+2]);i+=2;uint64_t end=np_milliseconds()+ms;EpicAccountStatus s;
            /* a fresh command may still be queued: give the worker one tick before trusting an idle phase */
            usleep(250000);
            for(;;){epic_account_status(a,&s);if(s.state==want&&s.phase==EPIC_PHASE_IDLE&&s.sync!=EPIC_SYNC_LOADING)break;if(np_milliseconds()>=end)break;usleep(20000);}
            status_json("wait",a);
        }
        else if(!strcmp(op,"waitattach")&&i+2<argc){
            uint32_t want=(uint32_t)atoi(argv[i+1]);unsigned ms=(unsigned)atoi(argv[i+2]);i+=2;uint64_t end=np_milliseconds()+ms;uint32_t n=0;
            while((n=epic_entries(net))!=want&&np_milliseconds()<end)usleep(20000);
            printf("{\"op\":\"waitattach\",\"entries\":%u}\n",n);
        }
        else if(!strcmp(op,"status"))status_json("status",a);
        else if(!strcmp(op,"catalog")){
            ContractApp *rows=calloc(64,sizeof(*rows));uint32_t total=0;int k=network_catalog_window(net,0,64,rows,&total);
            NetworkStatus *s=calloc(1,sizeof(*s));network_status(net,s);
            printf("{\"op\":\"catalog\",\"rc\":%d,\"total\":%u,\"providers\":%u,\"parts\":%u,\"epic_games\":%u,\"rows\":[",k,total,s->library_providers,s->library_parts,s->provider_games[PROVIDER_EPIC]);
            for(int j=0;j<k;++j){printf("%s{\"id\":%u,\"provider\":%u,\"local\":%u,\"type\":%d,\"playtime\":%d",j?",":"",rows[j].appid,GAME_ID_PROVIDER(rows[j].appid),GAME_ID_LOCAL(rows[j].appid),rows[j].app_type,rows[j].has_playtime);
                jstr("name",rows[j].name);jstr("source",rows[j].source_type);printf("}");}
            printf("]}\n");free(rows);free(s);
        }
        else if(!strcmp(op,"cover")&&i+2<argc){
            uint32_t id=(uint32_t)strtoul(argv[i+1],NULL,10);unsigned ms=(unsigned)atoi(argv[i+2]);i+=2;
            NetworkStatus *s=calloc(1,sizeof(*s));CoverView *v=calloc(1,sizeof(*v));uint64_t end=np_milliseconds()+ms;
            for(;;){network_status(net,s);network_cover_update(images,s,id);network_cover_view(images,v);
                if(v->appid==id&&(v->state==COVER_READY||v->state==COVER_UNAVAILABLE))break;if(np_milliseconds()>=end)break;usleep(20000);}
            uint32_t mid=v->pixels[COVER_PIXELS/2];printf("{\"op\":\"cover\",\"state\":%d,\"r\":%u,\"g\":%u,\"b\":%u}\n",v->state,mid>>16&255,mid>>8&255,mid&255);
            network_cover_update(images,s,0);free(s);free(v);
        }
        else if(!strcmp(op,"large")&&i+3<argc){
            uint32_t id=(uint32_t)strtoul(argv[i+1],NULL,10);int kind=atoi(argv[i+2]);unsigned ms=(unsigned)atoi(argv[i+3]);i+=3;
            NetworkStatus *s=calloc(1,sizeof(*s));uint64_t end=np_milliseconds()+ms;int state=COVER_NONE;uint32_t *px=NULL;unsigned w=0,h=0;
            for(;;){network_status(net,s);network_large_update(images,s,id,kind);state=network_large_take(images,id,kind,&px,&w,&h);
                if(state==COVER_READY||state==COVER_UNAVAILABLE)break;if(np_milliseconds()>=end)break;usleep(20000);}
            printf("{\"op\":\"large\",\"state\":%d,\"w\":%u,\"h\":%u}\n",state,w,h);memory_free(px);network_large_update(images,s,0,kind);free(s);
        }
        else if(!strcmp(op,"mem"))printf("{\"op\":\"mem\",\"current\":%llu}\n",mem());
        /* B3: pthook <ret> | ptsession | ptwait <calls> <ms> (calls of the hook, its arguments valid, the catalog revision). */
        else if(!strcmp(op,"pthook")&&i+1<argc){snprintf(pt_store,sizeof(pt_store),"%s",store);atomic_store(&pt_return,atoi(argv[++i]));epic_account_set_playtime_hook(pt_hook);printf("{\"op\":\"pthook\"}\n");}
        else if(!strcmp(op,"ptsession")){epic_account_playtime_after_session(a);printf("{\"op\":\"ptsession\"}\n");}
        else if(!strcmp(op,"ptwait")&&i+2<argc){
            int want=atoi(argv[i+1]);unsigned ms=(unsigned)atoi(argv[i+2]);i+=2;uint64_t end=np_milliseconds()+ms;
            while(atomic_load(&pt_calls)<want&&np_milliseconds()<end)usleep(20000);
            usleep(300000);NetworkStatus *s=calloc(1,sizeof(*s));network_status(net,s);
            printf("{\"op\":\"ptwait\",\"calls\":%d,\"valid\":%d,\"revision\":%u}\n",atomic_load(&pt_calls),atomic_load(&pt_valid),s->catalog_revision);free(s);}
        /* "Wyczyść cache" of Epic (catalog answers, cover URLs, library file); waits for its result. */
        else if(!strcmp(op,"clearcache")){int rc=epic_account_command(a,EPIC_CMD_CLEAR_CACHE,NULL),st=EPIC_CLEAR_RUNNING;
            for(unsigned k=0;k<500&&(st=epic_account_cache_clear_state(a))==EPIC_CLEAR_RUNNING;++k)usleep(10000);
            printf("{\"op\":\"clearcache\",\"rc\":%d,\"state\":%d}\n",rc,st);}
        /* Launch gate of an installed game: Epic known or the platform to sign in to. */
        else if(!strcmp(op,"gate")&&i+1<argc){uint32_t id=(uint32_t)strtoul(argv[++i],NULL,10);NetworkStatus *s=calloc(1,sizeof(*s));network_status(net,s);
            int known=epic_account_known(a);printf("{\"op\":\"gate\",\"known\":%d,\"sign_in\":%d}\n",known,network_launch_sign_in(s,known?1u<<PROVIDER_EPIC:0u,id));free(s);}
        /* Titles of installed games: keep the given id, then its display record. */
        else if(!strcmp(op,"title")&&i+1<argc){uint32_t id=(uint32_t)strtoul(argv[++i],NULL,10);ContractApp *r=calloc(1,sizeof(*r));
            int kept=network_titles_keep(net,&id,1),rc=network_title_lookup(net,id,r);printf("{\"op\":\"title\",\"keep\":%d,\"rc\":%d",kept,rc);jstr("name",r->name);printf("}\n");free(r);}
        /* Epic B helpers for other threads: session copy, exchange code, ownership token, epic-games.bin facts. */
        else if(!strcmp(op,"session")){EpicSession *x=calloc(1,sizeof(*x));int rc=epic_account_session(a,x);
            printf("{\"op\":\"session\",\"rc\":%d,\"ready\":%d",rc,epic_account_ready(a));jstr("token",x->access_token);jstr("account",x->account_id);jstr("name",x->display_name);
            printf("}\n");epic_session_wipe(x);free(x);}
        else if(!strcmp(op,"exchange")){EpicSession *x=calloc(1,sizeof(*x));char code[129]={0};int rc=epic_account_session(a,x);
            if(!rc)rc=epic_account_exchange(x,code,sizeof(code),NULL);printf("{\"op\":\"exchange\",\"rc\":%d",rc);jstr("code",code);printf("}\n");epic_session_wipe(x);free(x);}
        else if(!strcmp(op,"ownership")&&i+2<argc){EpicSession *x=calloc(1,sizeof(*x));unsigned char *t=NULL;size_t n=0;const char *ns=argv[++i],*cat=argv[++i];
            int rc=epic_account_session(a,x);if(!rc)rc=epic_account_ownership(x,ns,cat,&t,&n,NULL);
            char text[256]={0};if(t&&n<sizeof(text))memcpy(text,t,n);printf("{\"op\":\"ownership\",\"rc\":%d,\"size\":%zu",rc,n);jstr("token",text);printf("}\n");
            if(t){memset(t,0,n);memory_free(t);}epic_session_wipe(x);free(x);}
        else if(!strcmp(op,"describe")&&i+1<argc){char d1[1024];char *d2=calloc(1,16384);const ProviderOps *ops=provider_epic_ops();
            int rc=ops->description?ops->description((uint32_t)strtoul(argv[++i],NULL,10),NULL,d1,sizeof(d1),d2,16384):-99;
            printf("{\"op\":\"describe\",\"rc\":%d",rc);jstr("short",d1);jstr("full",d2);printf("}\n");free(d2);}
        else if(!strcmp(op,"facts")&&i+1<argc){EpicGameFacts *f=calloc(1,sizeof(*f));uint32_t dlc[8];unsigned nd=0;
            int rc=epic_games_find(store,(uint32_t)strtoul(argv[++i],NULL,10),f,dlc,8,&nd);
            printf("{\"op\":\"facts\",\"rc\":%d,\"id\":%u,\"main\":%u,\"flags\":%u,\"third\":%u",rc,f->id,f->main_id,f->flags,f->third_party);
            jstr("app",f->app_name);jstr("ns",f->namespace_id);jstr("catalog",f->catalog_item_id);jstr("build",f->build_version);jstr("cloud",f->cloud_folder);jstr("args",f->launch_args);
            printf(",\"dlc\":[");for(unsigned k=0;k<nd;++k)printf("%s%u",k?",":"",dlc[k]);printf("]}\n");free(f);}
        else{fprintf(stderr,"bad op %s\n",op);return 2;}
        fflush(stdout);
    }
    epic_account_destroy(a);network_destroy(images);network_destroy(net);
    printf("{\"memory_current\":%llu}\n",mem());return 0;
}
