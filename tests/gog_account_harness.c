/* SPDX-License-Identifier: GPL-3.0-or-later
 * GOG account end to end (tests/test_gog_account.py, test_gog_only_stack.py): the production GogAccount worker
 * (gog_account.c) with the GOG provider (provider_gog.c, gog_auth.c, gog_library.c, lan_paste.c) against a local fake TLS
 * GOG, attached to a real NetworkClient (aggregated library) whose Steam catalog comes from the NETWORK_CLIENT_TEST hook
 * (only when "commit" is used), and a second NetworkClient as the images worker.
 *   gog_account_harness <store> <op> [args]...   one JSON line per op on stdout; diagnostics {"diag":id,...} on stderr.
 *   connect <port> | second <ms> | lanlocal | commit | uncommit | gog | nogog | login | cancel | logout | sync | code <text>
 *   wait <state> <ms> | waitattach <count> <ms> | status | catalog | cover <appid> <ms> | large <appid> <kind> <ms>
 *   phone <text>        POST v=<text> to the LAN page shown now (the test's phone); "get" fetches the page
 *   session | ready | factsdir | registry <appid> | clearcache | gate <appid> | title <appid> | mem */
#include "gog_account.h"
#include "gog_library.h"
#include "provider_gog.h"
#include "lan_paste.h"
#include "network_client.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include "steam_transport.h"
#include "net_platform.h"
#include "cover_image.h"
#include "game_id.h"
#include <arpa/inet.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
int network_test_commit_catalog(NetworkClient *c,ContractApp *apps,uint32_t count);
static pthread_mutex_t out_lock=PTHREAD_MUTEX_INITIALIZER;
void diag_emit(diag_event event,int result,int error){pthread_mutex_lock(&out_lock);fprintf(stderr,"{\"diag\":%d,\"result\":%d,\"error\":%d}\n",(int)event,result,error);pthread_mutex_unlock(&out_lock);}
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static void jstr(const char *k,const char *v){printf(",\"%s\":\"",k);for(const unsigned char *p=(const unsigned char *)v;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<32)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
static void status_json(const char *op,GogAccount *a){
    GogAccountStatus s;gog_account_status(a,&s);
    printf("{\"op\":\"%s\",\"state\":%d,\"phase\":%d,\"error\":%d,\"storage\":%d,\"sync\":%d,\"games\":%u,\"dlc\":%u,\"unsupported\":%u,\"dropped\":%u,\"attached\":%u,\"expires\":%d,\"posts\":%u",
           op,s.state,s.phase,s.error,s.storage,s.sync,s.games,s.dlc,s.unsupported,s.dropped,s.attached,s.expires_at>(uint64_t)time(NULL),s.lan_posts);
    jstr("qr",s.qr);jstr("name",s.display_name);printf("}\n");fflush(stdout);
}
static void steam_commit(NetworkClient *c){
    ContractApp *apps=memory_calloc(2,sizeof(*apps));
    apps[0]=(ContractApp){.appid=20,.name="Steam A",.source_type="game"};apps[1]=(ContractApp){.appid=30,.name="Steam B",.source_type="game"};
    int rc=network_test_commit_catalog(c,apps,2);printf("{\"op\":\"commit\",\"rc\":%d}\n",rc);
}
static uint32_t gog_entries(NetworkClient *c){
    NetworkStatus *s=calloc(1,sizeof(*s));network_status(c,s);uint32_t n=0;
    if(s->catalog&&s->licenses_state==2){ContractApp *rows=calloc(64,sizeof(*rows));uint32_t total=0;
        int k=network_catalog_window(c,0,64,rows,&total);for(int i=0;i<k;++i)n+=GAME_ID_PROVIDER(rows[i].appid)==PROVIDER_GOG;free(rows);}
    free(s);return n;
}
static int hexv(int c){return c>='0'&&c<='9'?c-'0':c>='A'&&c<='F'?c-'A'+10:-1;}
/* The phone: one HTTP request to the LAN page of the status (loopback). Prints the status and fixed markers. */
static void phone(GogAccount *a,const char *text,int get){
    GogAccountStatus s;gog_account_status(a,&s);char host[16]={0},path[64]={0};unsigned port=0;
    if(sscanf(s.qr,"http://%15[0-9.]:%u%63s",host,&port,path)!=3){printf("{\"op\":\"phone\",\"status\":-1}\n");return;}
    char body[2400];size_t o=0;memcpy(body,"v=",2);o=2;
    for(const unsigned char *p=(const unsigned char *)text;*p&&o+4<sizeof(body);++p){
        if((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='-'||*p=='_'||*p=='.')body[o++]=(char)*p;else o+=(size_t)snprintf(body+o,4,"%%%02X",*p);}
    body[o]=0;(void)hexv;
    char req[3000];int n=get?snprintf(req,sizeof(req),"GET %s HTTP/1.1\r\nHost: %s\r\n\r\n",path,host):
        snprintf(req,sizeof(req),"POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: %zu\r\n\r\n%s",path,host,o,body);
    int fd=socket(AF_INET,SOCK_STREAM,0);struct sockaddr_in sa;memset(&sa,0,sizeof(sa));sa.sin_family=AF_INET;sa.sin_port=htons((uint16_t)port);inet_pton(AF_INET,host,&sa.sin_addr);
    struct timeval tv={30,0};setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
    static char reply[16384];size_t got=0;int status=0;
    if(!connect(fd,(struct sockaddr *)&sa,sizeof(sa))&&send(fd,req,(size_t)n,0)==n){ssize_t k;while(got<sizeof(reply)-1&&(k=recv(fd,reply+got,sizeof(reply)-1-got,0))>0)got+=(size_t)k;}
    close(fd);reply[got]=0;sscanf(reply,"HTTP/1.1 %d",&status);
    printf("{\"op\":\"phone\",\"status\":%d,\"done\":%d,\"rejected\":%d,\"address\":%d,\"later\":%d,\"locked\":%d,\"form\":%d}\n",status,strstr(reply,"Gotowe")!=NULL,
           strstr(reply,"Kod odrzucony")!=NULL,strstr(reply,"To nie jest adres")!=NULL,strstr(reply,"Sprawdź ekran")!=NULL,strstr(reply,"Za dużo prób")!=NULL,strstr(reply,"name=\"v\"")!=NULL);
}
int main(int argc,char **argv){
    if(argc<2)return 2;const char *store=argv[1];
    NetworkClient *net=network_create_with_store(store),*images=network_create_with_store(store);GogAccount *a=NULL;
    if(!net||!images)return 3;
    network_catalog_default_filter(net,-1);
    for(int i=2;i<argc;++i){const char *op=argv[i];
        if(!strcmp(op,"connect")&&i+1<argc){steam_test_connect_override("127.0.0.1",(unsigned)atoi(argv[++i]));printf("{\"op\":\"connect\"}\n");}
        else if(!strcmp(op,"second")&&i+1<argc){gog_account_test_second_ms=(unsigned)atoi(argv[++i]);gog_library_test_backoff(1);printf("{\"op\":\"second\"}\n");}
        else if(!strcmp(op,"lanlocal")){lan_paste_test_config("127.0.0.1",NULL,0,2000,0);printf("{\"op\":\"lanlocal\"}\n");}
        else if(!strcmp(op,"commit"))steam_commit(net);
        else if(!strcmp(op,"uncommit")){int rc=network_test_commit_catalog(net,NULL,0);printf("{\"op\":\"uncommit\",\"rc\":%d}\n",rc);}
        else if(!strcmp(op,"gog")){a=gog_account_create(store,net);printf("{\"op\":\"gog\",\"ok\":%d}\n",a!=NULL);}
        else if(!strcmp(op,"nogog")){gog_account_destroy(a);a=NULL;printf("{\"op\":\"nogog\"}\n");}
        else if(!strcmp(op,"login")||!strcmp(op,"cancel")||!strcmp(op,"logout")||!strcmp(op,"sync")){
            int cmd=!strcmp(op,"login")?GOG_CMD_LOGIN:!strcmp(op,"cancel")?GOG_CMD_CANCEL:!strcmp(op,"logout")?GOG_CMD_LOGOUT:GOG_CMD_SYNC;
            printf("{\"op\":\"%s\",\"rc\":%d}\n",op,gog_account_command(a,cmd,NULL));}
        else if(!strcmp(op,"code")&&i+1<argc){printf("{\"op\":\"code\",\"rc\":%d}\n",gog_account_command(a,GOG_CMD_CODE,argv[++i]));}
        else if(!strcmp(op,"phone")&&i+1<argc){phone(a,argv[++i],0);}
        else if(!strcmp(op,"get")){phone(a,"",1);}
        else if(!strcmp(op,"wait")&&i+2<argc){
            int want=atoi(argv[i+1]);unsigned ms=(unsigned)atoi(argv[i+2]);i+=2;uint64_t end=np_milliseconds()+ms;GogAccountStatus s;
            usleep(250000);
            for(;;){gog_account_status(a,&s);if(s.state==want&&s.phase==GOG_PHASE_IDLE&&s.sync!=GOG_SYNC_LOADING)break;if(np_milliseconds()>=end)break;usleep(20000);}
            status_json("wait",a);
        }
        else if(!strcmp(op,"waitattach")&&i+2<argc){
            uint32_t want=(uint32_t)atoi(argv[i+1]);unsigned ms=(unsigned)atoi(argv[i+2]);i+=2;uint64_t end=np_milliseconds()+ms;uint32_t n=0;
            while((n=gog_entries(net))!=want&&np_milliseconds()<end)usleep(20000);
            printf("{\"op\":\"waitattach\",\"entries\":%u}\n",n);
        }
        else if(!strcmp(op,"status")){usleep(300000);status_json("status",a);}
        else if(!strcmp(op,"catalog")){
            ContractApp *rows=calloc(64,sizeof(*rows));uint32_t total=0;int k=network_catalog_window(net,0,64,rows,&total);
            NetworkStatus *s=calloc(1,sizeof(*s));network_status(net,s);
            printf("{\"op\":\"catalog\",\"rc\":%d,\"total\":%u,\"providers\":%u,\"parts\":%u,\"gog_games\":%u,\"rows\":[",k,total,s->library_providers,s->library_parts,s->provider_games[PROVIDER_GOG]);
            for(int j=0;j<k;++j){printf("%s{\"id\":%u,\"provider\":%u,\"type\":%d",j?",":"",rows[j].appid,GAME_ID_PROVIDER(rows[j].appid),rows[j].app_type);
                jstr("name",rows[j].name);jstr("source",rows[j].source_type);printf("}");}
            printf("]}\n");free(rows);free(s);
        }
        else if(!strcmp(op,"cover")&&i+2<argc){
            uint32_t id=(uint32_t)strtoul(argv[i+1],NULL,10);unsigned ms=(unsigned)atoi(argv[i+2]);i+=2;
            NetworkStatus *s=calloc(1,sizeof(*s));CoverView *v=calloc(1,sizeof(*v));uint64_t end=np_milliseconds()+ms;
            for(;;){network_status(net,s);network_cover_update(images,s,id);network_cover_view(images,v);
                if(v->appid==id&&(v->state==COVER_READY||v->state==COVER_UNAVAILABLE))break;if(np_milliseconds()>=end)break;usleep(20000);}
            printf("{\"op\":\"cover\",\"state\":%d}\n",v->state);network_cover_update(images,s,0);free(s);free(v);
        }
        else if(!strcmp(op,"large")&&i+3<argc){
            uint32_t id=(uint32_t)strtoul(argv[i+1],NULL,10);int kind=atoi(argv[i+2]);unsigned ms=(unsigned)atoi(argv[i+3]);i+=3;
            NetworkStatus *s=calloc(1,sizeof(*s));uint64_t end=np_milliseconds()+ms;int state=COVER_NONE;uint32_t *px=NULL;unsigned w=0,h=0;
            for(;;){network_status(net,s);network_large_update(images,s,id,kind);state=network_large_take(images,id,kind,&px,&w,&h);
                if(state==COVER_READY||state==COVER_UNAVAILABLE)break;if(np_milliseconds()>=end)break;usleep(20000);}
            printf("{\"op\":\"large\",\"state\":%d,\"w\":%u,\"h\":%u}\n",state,w,h);memory_free(px);network_large_update(images,s,0,kind);free(s);
        }
        else if(!strcmp(op,"session")){GogToken *x=calloc(1,sizeof(*x));int rc=gog_account_session(a,x);
            printf("{\"op\":\"session\",\"rc\":%d,\"ready\":%d,\"valid_for\":%lld",rc,gog_account_ready(a),(long long)(x->expires_at?x->expires_at-(int64_t)time(NULL):0));
            jstr("token",x->access_token);jstr("refresh",x->refresh_token);jstr("user",x->user_id);jstr("name",x->username);printf("}\n");gog_token_wipe(x);free(x);}
        else if(!strcmp(op,"factsdir")){const char *d=gog_account_facts_dir(a);printf("{\"op\":\"factsdir\",\"same\":%d}\n",d&&!strcmp(d,store));}
        else if(!strcmp(op,"registry")&&i+1<argc){uint32_t id=(uint32_t)strtoul(argv[++i],NULL,10);GogRegistry *r=NULL;int rc=gog_registry_load(gog_account_facts_dir(a),&r);
            const char *k=rc?NULL:gog_registry_key(r,id);printf("{\"op\":\"registry\",\"rc\":%d",rc);jstr("key",k?k:"");printf("}\n");gog_registry_free(r);}
        else if(!strcmp(op,"clearcache")){int rc=gog_account_command(a,GOG_CMD_CLEAR_CACHE,NULL),st=GOG_CLEAR_RUNNING;
            for(unsigned k=0;k<500&&(st=gog_account_cache_clear_state(a))==GOG_CLEAR_RUNNING;++k)usleep(10000);
            printf("{\"op\":\"clearcache\",\"rc\":%d,\"state\":%d}\n",rc,st);}
        else if(!strcmp(op,"gate")&&i+1<argc){uint32_t id=(uint32_t)strtoul(argv[++i],NULL,10);NetworkStatus *s=calloc(1,sizeof(*s));network_status(net,s);
            int known=gog_account_known(a);printf("{\"op\":\"gate\",\"known\":%d,\"sign_in\":%d}\n",known,network_launch_sign_in(s,known?1u<<PROVIDER_GOG:0u,id));free(s);}
        else if(!strcmp(op,"title")&&i+1<argc){uint32_t id=(uint32_t)strtoul(argv[++i],NULL,10);ContractApp *r=calloc(1,sizeof(*r));
            int kept=network_titles_keep(net,&id,1),rc=network_title_lookup(net,id,r);printf("{\"op\":\"title\",\"keep\":%d,\"rc\":%d",kept,rc);jstr("name",r->name);printf("}\n");free(r);}
        else if(!strcmp(op,"describe")&&i+1<argc){char d1[1024];char *d2=calloc(1,16384);const ProviderOps *ops=provider_gog_ops();
            int rc=ops->description?ops->description((uint32_t)strtoul(argv[++i],NULL,10),NULL,d1,sizeof(d1),d2,16384):-99;
            printf("{\"op\":\"describe\",\"rc\":%d",rc);jstr("short",d1);jstr("full",d2);printf("}\n");free(d2);}
        else if(!strcmp(op,"mem"))printf("{\"op\":\"mem\",\"current\":%llu}\n",mem());
        else{fprintf(stderr,"bad op %s\n",op);return 2;}
        fflush(stdout);
    }
    gog_account_destroy(a);network_destroy(images);network_destroy(net);
    printf("{\"memory_current\":%llu}\n",mem());return 0;
}
