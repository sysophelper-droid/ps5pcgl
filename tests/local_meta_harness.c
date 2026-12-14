/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness of local games stage 2 (tests/test_local_meta.py, docs/LOCAL_GAMES.md section 11): local_library.c with
 * local-meta.bin, local_manage.c and the game_meta.c worker against a fake store.steampowered.com. One JSON line per command;
 * diagnostics as {"diag":..} lines on stderr. Games are named by their folder. Commands:
 *   open <private> <local_dir> <data> <mnt> | list | rename <folder> <name> | match <folder> <appid> <name> | unmatch <folder>
 *   next <now> | done <folder> <appid> <name> <now> | placed <folder> <moved> <dest> | rescan | close
 *   gm <port|0> [auto] | desc <folder|steam:<appid>> | search <folder> <query> | pick <folder> <i> | gunmatch <folder>
 *   grename <folder> <name> | lookups <n> | stats | gmclose
 *   full <folder|steam:<appid>|epic:<n>> [revision] | retry <epic:<n>|...> | limit <MiB> (2026-10-30: full descriptions; epic:<n> is a fake
 *   provider whose description hook answers by n % 10: 1 both texts, 2 none, 3 transient until retried, 4 full only (16 KiB
 *   text), 5 short only)
 *   copy <src> <dst> | measure <dir> | remove <dir> | inside <dir> <root>... | cleanup <root> */
#include "i18n.h"
#include "game_meta.h"
#include "local_library.h"
#include "local_manage.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "provider.h"
#include "steam_transport.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
void diag_emit(diag_event event,int result,int error){fprintf(stderr,"{\"diag\":%d,\"result\":%d,\"error\":%d}\n",(int)event,result,error);}
/* provider_local's Steam artwork (steam_catalog.c is not linked here). */
int steam_native_asset(uint32_t appid,const char *path,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *size)
{(void)appid;(void)path;(void)limit;(void)cancelled;*body=NULL;*size=0;return STEAM_IO_NOT_FOUND;}
/* A Steam provider with only what descriptions need (its public store page = the id). */
static Provider *p_create(atomic_int *c,const char *d){(void)c;(void)d;return NULL;}
static void p_destroy(Provider *p){(void)p;}
static int p_ok(Provider *p){(void)p;return 0;}
static void p_cancel(Provider *p){(void)p;}
static void p_status(const Provider *p,ProviderStatus *s){(void)p;memset(s,0,sizeof(*s));}
static int p_library(Provider *p,MetadataSnapshot *o){(void)p;(void)o;return STEAM_IO_NOT_FOUND;}
static int p_known(const char *o,uint32_t id){(void)o;(void)id;return 0;}
static int p_cover(const char *o,uint32_t id,atomic_int *c,unsigned char **b,size_t *s){(void)o;(void)id;(void)c;*b=NULL;*s=0;return STEAM_IO_NOT_FOUND;}
static unsigned p_refs(const char *o,uint32_t id,int k,char r[][PROVIDER_REF_MAX],unsigned n){(void)o;(void)id;(void)k;(void)r;(void)n;return 0;}
static int p_asset(uint32_t id,const char *r,size_t l,atomic_int *c,unsigned char **b,size_t *s){(void)id;(void)r;(void)l;(void)c;*b=NULL;*s=0;return STEAM_IO_NOT_FOUND;}
static uint32_t p_appid(uint32_t id){return id;}
static const ProviderOps steam_fake={.id=PROVIDER_STEAM,.key="steam",.label="Steam",.create=p_create,.destroy=p_destroy,.login_begin=p_ok,.login_poll=p_ok,
    .login_cancel=p_cancel,.restore=p_ok,.reconnect=p_ok,.interrupt=p_cancel,.logout=p_ok,.finish_logout=p_ok,.status=p_status,.library=p_library,
    .artwork_known=p_known,.cover=p_cover,.artwork_refs=p_refs,.asset=p_asset,.steam_appid=p_appid};
/* Fake platform with its own description hook (game_meta.c must call it, not the Steam store). */
static atomic_int hook_calls,hook_heal;
static int e_describe(uint32_t id,atomic_int *c,char *out,size_t cap,char *full,size_t fcap){
    (void)c;atomic_fetch_add(&hook_calls,1);unsigned n=(id&0x0fffffffu)%10u;out[0]=0;full[0]=0;
    if(n==2)return STEAM_IO_NOT_FOUND;if(n==3&&!atomic_load(&hook_heal))return STEAM_IO_TIMEOUT;
    if(n==1||n==3){snprintf(out,cap,"Krótki %u",(unsigned)(id&0x0fffffffu));snprintf(full,fcap,"Pełny opis %u\n\n– punkt",(unsigned)(id&0x0fffffffu));return 0;}
    if(n==4){for(size_t k=0;k+1<fcap;++k)full[k]="Długi tekst opisu\n"[k%19];full[fcap-1]=0;return 0;}   /* full only, at the limit */
    if(n==5){snprintf(out,cap,"Tylko krótki");return 0;}
    return STEAM_IO_PROTOCOL;}
static const ProviderOps epic_fake={.id=PROVIDER_EPIC,.key="epic",.label="Epic Games",.create=p_create,.destroy=p_destroy,.login_begin=p_ok,.login_poll=p_ok,
    .login_cancel=p_cancel,.restore=p_ok,.reconnect=p_ok,.interrupt=p_cancel,.logout=p_ok,.finish_logout=p_ok,.status=p_status,.library=p_library,
    .artwork_known=p_known,.cover=p_cover,.artwork_refs=p_refs,.asset=p_asset,.description=e_describe};
static void js(const char *s){putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');}
static LocalLibrary *lib;static GameMeta *gm;static atomic_int attaches,covers;
static int attach(void *ctx,unsigned provider,ContractApp *apps,uint32_t count){(void)ctx;(void)provider;(void)count;memory_free(apps);atomic_fetch_add(&attaches,1);return 0;}
static void covers_changed(void *ctx,uint32_t id){(void)ctx;(void)id;atomic_fetch_add(&covers,1);}
/* "<folder>", or "usb:<folder>" / "data:<folder>" when both roots hold one. */
static uint32_t id_of(const char *folder){
    int root=-1;if(!strncmp(folder,"usb:",4)){root=LOCAL_ROOT_USB;folder+=4;}else if(!strncmp(folder,"data:",5)){root=LOCAL_ROOT_DATA;folder+=5;}
    uint32_t ids[LOCAL_GAMES_MAX];unsigned n=local_library_ids(lib,ids,LOCAL_GAMES_MAX);
    for(unsigned i=0;i<n;++i){LocalMetaInfo m;if(!local_library_meta_info(lib,ids[i],&m)&&!strcmp(m.folder,folder)&&(root<0||m.root_kind==root))return ids[i];}return 0;}
static uint32_t game_of(const char *w){return !strncmp(w,"steam:",6)?(uint32_t)strtoul(w+6,NULL,10):!strncmp(w,"epic:",5)?GAME_ID(PROVIDER_EPIC,(uint32_t)strtoul(w+5,NULL,10)):id_of(w);}
static void wait_scan(uint32_t after){LocalStatus s;for(int i=0;i<10000;++i){local_library_status(lib,&s);if(s.ready&&s.revision>after&&!s.scanning)return;usleep(1000);}}
static void list(void){
    uint32_t ids[LOCAL_GAMES_MAX];unsigned n=local_library_ids(lib,ids,LOCAL_GAMES_MAX);printf("{\"op\":\"list\",\"games\":[");
    for(unsigned i=0;i<n;++i){LocalMetaInfo m;if(local_library_meta_info(lib,ids[i],&m))continue;
        printf("%s{\"id\":%u,\"name\":",i?",":"",m.id);js(m.name);printf(",\"folder\":");js(m.folder);
        printf(",\"appid\":%u,\"file\":%u,\"match\":%u,\"renamed\":%u,\"no_match\":%u,\"root\":%u,\"target\":%u}",m.steam_appid,m.file_appid,m.match,m.renamed,m.no_match,m.root_kind,m.target_id);}
    printf("],\"attaches\":%d,\"covers\":%d}\n",atomic_load(&attaches),atomic_load(&covers));}
static void rescan(void){LocalStatus s;local_library_status(lib,&s);local_library_command(lib,LOCAL_CMD_RESCAN);wait_scan(s.revision);}
int main(int argc,char **argv){
    setvbuf(stdout,NULL,_IOLBF,0);(void)provider_register(&steam_fake);(void)provider_register(&epic_fake);int rc;
    for(int i=1;i<argc;++i){const char *op=argv[i];
        if(!strcmp(op,"open")&&i+4<argc){storage_targets_set_roots_for_test(argv[i+3],argv[i+4],0);lib=local_library_create(argv[i+1],argv[i+2],attach,NULL,50);i+=4;
            wait_scan(0);printf("{\"op\":\"open\",\"ok\":%d}\n",lib!=NULL);}
        else if(!strcmp(op,"list"))list();
        else if(!strcmp(op,"rescan")){rescan();printf("{\"op\":\"rescan\"}\n");}
        else if(!strcmp(op,"rename")&&i+2<argc){LocalStatus s;local_library_status(lib,&s);rc=local_library_rename(lib,id_of(argv[i+1]),argv[i+2]);i+=2;printf("{\"op\":\"rename\",\"rc\":%d}\n",rc);}
        else if(!strcmp(op,"match")&&i+3<argc){rc=local_library_set_match(lib,id_of(argv[i+1]),(uint32_t)strtoul(argv[i+2],NULL,10),argv[i+3]);i+=3;printf("{\"op\":\"match\",\"rc\":%d}\n",rc);}
        else if(!strcmp(op,"unmatch")&&i+1<argc){rc=local_library_set_match(lib,id_of(argv[++i]),0,NULL);printf("{\"op\":\"unmatch\",\"rc\":%d}\n",rc);}
        else if(!strcmp(op,"next")&&i+1<argc){LocalLookup j;uint64_t now=strtoull(argv[++i],NULL,10);uint32_t after=0;printf("{\"op\":\"next\",\"jobs\":[");int k=0;
            while(local_library_lookup_next(lib,after,now,&j)){printf("%s{\"folder\":",k++?",":"");js(j.folder);printf(",\"kind\":%d,\"appid\":%u}",j.kind,j.appid);after=j.id;}printf("]}\n");}
        else if(!strcmp(op,"done")&&i+4<argc){LocalLookup j;uint32_t id=id_of(argv[i+1]),after=0;int found=0;uint64_t now=strtoull(argv[i+4],NULL,10);
            while(local_library_lookup_next(lib,after,now,&j)){if(j.id==id){found=1;break;}after=j.id;}
            rc=found?local_library_lookup_done(lib,&j,(uint32_t)strtoul(argv[i+2],NULL,10),argv[i+3],now):-9;i+=4;printf("{\"op\":\"done\",\"rc\":%d}\n",rc);}
        else if(!strcmp(op,"placed")&&i+3<argc){rc=local_library_placed(lib,id_of(argv[i+1]),atoi(argv[i+2]),argv[i+3]);i+=3;printf("{\"op\":\"placed\",\"rc\":%d}\n",rc);}
        else if(!strcmp(op,"close")){local_library_destroy(lib);lib=NULL;printf("{\"op\":\"close\"}\n");}
        else if(!strcmp(op,"gm")&&i+1<argc){unsigned port=(unsigned)atoi(argv[++i]);int autom=i+1<argc&&!strcmp(argv[i+1],"auto");if(autom)++i;
            if(port)steam_test_connect_override("127.0.0.1",port);
            GameMetaConfig c;memset(&c,0,sizeof(c));c.local=lib;c.cache_dir=getenv("GM_CACHE");c.covers_changed=covers_changed;c.gap_ms=20;c.automatic=autom;
            gm=game_meta_create(&c);printf("{\"op\":\"gm\",\"ok\":%d}\n",gm!=NULL);}
        else if(!strcmp(op,"limit")&&i+1<argc){size_t l=memory_set_limit((size_t)strtoul(argv[++i],NULL,10)*1024u*1024u);printf("{\"op\":\"limit\",\"mib\":%zu}\n",l>>20);}
        else if(!strcmp(op,"full")&&i+1<argc){const char *w=argv[++i];uint32_t id=game_of(w),rev=0,held=0;if(i+1<argc&&argv[i+1][0]>='0'&&argv[i+1][0]<='9')held=(uint32_t)strtoul(argv[++i],NULL,10);
            char *text=malloc(GAME_META_FULL_MAX);strcpy(text,"(nie ruszono)");int st=GAME_META_DESC_NONE;
            for(int k=0;k<15000;++k){rev=held;strcpy(text,"(nie ruszono)");st=game_meta_full_description(gm,id,text,GAME_META_FULL_MAX,&rev);if(st!=GAME_META_DESC_LOADING)break;usleep(1000);}
            printf("{\"op\":\"full\",\"state\":%d,\"revision\":%u,\"len\":%zu,\"text\":",st,rev,strlen(text));js(text);printf("}\n");free(text);}
        else if(!strcmp(op,"retry")&&i+1<argc){uint32_t id=game_of(argv[++i]);atomic_store(&hook_heal,1);rc=game_meta_retry(gm,id);printf("{\"op\":\"retry\",\"rc\":%d}\n",rc);}
        else if(!strcmp(op,"desc")&&i+1<argc){const char *w=argv[++i];uint32_t id=game_of(w);
            char text[STEAM_STORE_DESCRIPTION_MAX];int st=GAME_META_DESC_NONE,first=game_meta_description(gm,id,text,sizeof(text));
            for(int k=0;k<15000;++k){st=game_meta_description(gm,id,text,sizeof(text));if(st!=GAME_META_DESC_LOADING)break;usleep(1000);}
            printf("{\"op\":\"desc\",\"first\":%d,\"state\":%d,\"text\":",first,st);js(text);printf("}\n");}
        else if(!strcmp(op,"search")&&i+2<argc){rc=game_meta_search(gm,id_of(argv[i+1]),argv[i+2]);i+=2;GameMetaSearch s;
            for(int k=0;k<15000;++k){game_meta_search_status(gm,&s);if(s.state!=GAME_META_SEARCH_RUNNING)break;usleep(1000);}
            printf("{\"op\":\"search\",\"rc\":%d,\"state\":%d,\"results\":[",rc,s.state);for(unsigned k=0;k<s.count;++k){printf("%s{\"appid\":%u,\"name\":",k?",":"",s.results[k].appid);js(s.results[k].name);printf("}");}printf("]}\n");}
        else if(!strcmp(op,"pick")||!strcmp(op,"gunmatch")||!strcmp(op,"grename")){uint32_t id=id_of(argv[i+1]),epoch=0,before=0;game_meta_job_state(gm,NULL,&before);
            rc=!strcmp(op,"pick")?game_meta_pick(gm,id,(unsigned)atoi(argv[i+2])):!strcmp(op,"gunmatch")?game_meta_unmatch(gm,id):game_meta_rename(gm,id,argv[i+2]);
            i+=!strcmp(op,"gunmatch")?1:2;int st=0;for(int k=0;k<15000&&!rc;++k){st=game_meta_job_state(gm,NULL,&epoch);if(epoch!=before)break;usleep(1000);}
            LocalStatus s;local_library_status(lib,&s);wait_scan(0);printf("{\"op\":\"%s\",\"rc\":%d,\"state\":%d}\n",op,rc,st);}
        /* The UI's pick (app_shell.c): META_PICK, then nav_back leaves the results and META_CLOSE clears them in the same frame. */
        else if(!strcmp(op,"uipick")&&i+2<argc){uint32_t id=id_of(argv[i+1]),epoch=0,before=0;game_meta_job_state(gm,NULL,&before);
            rc=game_meta_pick(gm,id,(unsigned)atoi(argv[i+2]));if(!rc)game_meta_search_clear(gm);i+=2;int st=0;
            for(int k=0;k<15000&&!rc;++k){st=game_meta_job_state(gm,NULL,&epoch);if(epoch!=before)break;usleep(1000);}
            wait_scan(0);printf("{\"op\":\"uipick\",\"rc\":%d,\"state\":%d}\n",rc,st);}
        /* Leaked-lock detector: one non-blocking flock of <dir>/<lock> by a fresh descriptor (no wait). */
        else if(!strcmp(op,"lockfree")&&i+2<argc){char p[1200];snprintf(p,sizeof(p),"%s/%s",argv[i+1],argv[i+2]);i+=2;int fd=open(p,O_RDWR|O_CREAT,0600),ok=fd>=0&&!flock(fd,LOCK_EX|LOCK_NB);
            int e=ok?0:errno;if(fd>=0)close(fd);printf("{\"op\":\"lockfree\",\"ok\":%d,\"errno\":%d}\n",ok,e);}
        else if(!strcmp(op,"lookups")&&i+1<argc){unsigned n=(unsigned)atoi(argv[++i]);GameMetaStats s;
            for(int k=0;k<20000;++k){game_meta_stats(gm,&s);if(s.lookups>=n)break;usleep(1000);}usleep(100000);game_meta_stats(gm,&s);
            printf("{\"op\":\"lookups\",\"lookups\":%u,\"matched\":%u}\n",s.lookups,s.matched);}
        else if(!strcmp(op,"stats")){GameMetaStats s;game_meta_stats(gm,&s);printf("{\"op\":\"stats\",\"lookups\":%u,\"matched\":%u,\"requests\":%u,\"entries\":%u,\"full_entries\":%u,\"full_bytes\":%u,\"full_limit\":%u,\"hook\":%d}\n",
            s.lookups,s.matched,s.requests,s.cache_entries,s.full_entries,s.full_bytes,s.full_limit,atomic_load(&hook_calls));}
        else if(!strcmp(op,"lang")&&i+1<argc){rc=i18n_set_language(argv[++i]);printf("{\"op\":\"lang\",\"rc\":%d}\n",rc);}   /* the app language (UI thread) */
        else if(!strcmp(op,"gmclose")){game_meta_destroy(gm);gm=NULL;printf("{\"op\":\"gmclose\"}\n");}
        else if(!strcmp(op,"measure")&&i+1<argc){LocalTreeStats t;rc=local_manage_measure(argv[++i],&t,NULL);printf("{\"op\":\"measure\",\"rc\":%d,\"errno\":%d,\"bytes\":%llu,\"files\":%u,\"dirs\":%u}\n",rc,rc?errno:0,(unsigned long long)t.bytes,t.files,t.dirs);}
        else if(!strcmp(op,"copy")&&i+2<argc){LocalTreeStats t;local_manage_measure(argv[i+1],&t,NULL);rc=local_manage_copy(argv[i+1],argv[i+2],&t,NULL,NULL,NULL);i+=2;printf("{\"op\":\"copy\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
        else if(!strcmp(op,"remove")&&i+1<argc){rc=local_manage_remove(argv[++i],NULL);printf("{\"op\":\"remove\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
        else if(!strcmp(op,"cleanup")&&i+1<argc){rc=local_manage_cleanup(argv[++i]);printf("{\"op\":\"cleanup\",\"rc\":%d}\n",rc);}
        else if(!strcmp(op,"inside")&&i+2<argc){const char *dir=argv[++i];const char *roots[4];unsigned n=0;while(i+1<argc&&n<4&&strcmp(argv[i+1],"--"))roots[n++]=argv[++i];if(i+1<argc)++i;
            printf("{\"op\":\"inside\",\"ok\":%d}\n",local_manage_inside(dir,roots,n));}
        else{printf("{\"op\":\"unknown\"}\n");return 2;}
    }
    if(gm)game_meta_destroy(gm);if(lib)local_library_destroy(lib);
    MemoryStats m;memory_stats(&m);printf("{\"memory_current\":%llu}\n",(unsigned long long)m.current);return 0;
}
