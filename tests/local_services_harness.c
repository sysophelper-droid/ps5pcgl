/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for lapy_client.c, smp_client.c and psfwd_tile.c. Console
 * ports are remapped to test servers through WPF_PORT_<port>=<port>; an
 * unmapped port is refused, so a test never reaches a real local service. */
#include "app_paths.h"
#include "diagnostics.h"
#include "lapy_client.h"
#include "memory_budget.h"
#include "psfwd_tile.h"
#include "runtime_prospero.h"
#include "smp_client.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static unsigned long long managed(void){MemoryStats m;memory_stats(&m);return (unsigned long long)m.current;}
static unsigned slept;
static int remap_connect(void *c,unsigned port,unsigned timeout)
{
    (void)c;char key[32];snprintf(key,sizeof(key),"WPF_PORT_%u",port);
    const char *v=getenv(key);
    if(!v){errno=ECONNREFUSED;return -1;}
    return local_net_default()->connect(NULL,(unsigned)atoi(v),timeout);
}
static int p_send(void *c,int fd,const void *d,size_t n,unsigned t){(void)c;return local_net_default()->send(NULL,fd,d,n,t);}
static long p_recv(void *c,int fd,void *d,size_t n,unsigned t){(void)c;return local_net_default()->recv(NULL,fd,d,n,t);}
static int p_shutdown(void *c,int fd){(void)c;return local_net_default()->shutdown_send(NULL,fd);}
static void p_close(void *c,int fd){(void)c;local_net_default()->close(NULL,fd);}
static void p_sleep(void *c,unsigned ms){(void)c;slept+=ms;}
static const LocalNetOps net={NULL,remap_connect,p_send,p_recv,p_shutdown,p_close,p_sleep};
/* Offline fault fixture. Discard output and return EOF on the first read. */
static int fake_connect(void *c,unsigned p,unsigned t){(void)c;(void)p;(void)t;return 1;}
static int discard_send(void *c,int fd,const void *d,size_t n,unsigned t){(void)c;(void)fd;(void)d;(void)n;(void)t;return 0;}
static long early_eof(void *c,int fd,void *d,size_t n,unsigned t){(void)c;(void)fd;(void)d;(void)n;(void)t;return 0;}
static void fake_close(void *c,int fd){(void)c;(void)fd;}
static const LocalNetOps disconnected={NULL,fake_connect,discard_send,early_eof,NULL,fake_close,p_sleep};

/* Fake console for the /data grant. */
static int visible0,elevated0,grant_after=-1,prepare_fail,prepared;
static int f_visible(void *c){(void)c;return visible0||(prepared&&grant_after>=0&&slept>=(unsigned)grant_after);}
static int f_elevated(void *c){(void)c;return elevated0||(prepared&&grant_after>=0&&slept>=(unsigned)grant_after);}
static int f_prepare(void *c){(void)c;prepared=1;return prepare_fail?-1:0;}
static int32_t f_pid(void *c){(void)c;return 4242;}
static int flap;   /* 1.4.5 (O5): the first <flap> usable checks fail (LAPY_FLAP) */
static int f_usable(void *c){(void)c;if(flap>0){--flap;return 0;}return 1;}

static void print_hex(const unsigned char *p,size_t n){for(size_t i=0;i<n;++i)printf("%02x",p[i]);}
static void reply_json(int rc,int error,const PsfwdReply *r)
{
    printf("{\"rc\":%d,\"errno\":%d,\"received\":%d,\"status\":%d,\"stage\":%u,\"first\":%u,\"second\":%u,\"user\":%d,\"managed_end\":%llu}\n",
           rc,error,r->received,r->status,r->stage,r->first_code,r->second_code,r->user,managed());
}
static void tile_json(int rc,int error,const PsfwdTileReport *r)
{
    printf("{\"rc\":%d,\"errno\":%d,\"title\":\"%s\",\"replaced\":%d,\"smp_state\":%d,\"smp_code\":%u,\"managed_end\":%llu}\n",
           rc,error,r->title_id,r->replaced,r->smp_state,r->smp_code,managed());
}
static uint32_t *cover(unsigned w,unsigned h)
{
    uint32_t *p=memory_alloc((size_t)w*h*4);
    for(unsigned y=0;p&&y<h;++y) for(unsigned x=0;x<w;++x) p[y*w+x]=((x*255/(w>1?w-1:1))<<16)|((y*255/(h>1?h-1:1))<<8)|0x40u;
    return p;
}
int main(int argc,char **argv)
{
    if(argc<2) return 2;
    const char *c=argv[1];
    int user_request=0;
    for(int i=2;i<argc;++i) {
        if(!strncmp(argv[i],"--homebrew=",11)) app_paths_set_roots_for_test(NULL,NULL,argv[i]+11,NULL,NULL);
        else if(!strncmp(argv[i],"--private=",10)) app_paths_set_roots_for_test(argv[i]+10,NULL,NULL,NULL,NULL);
        else if(!strcmp(argv[i],"--user")) user_request=1;
    }
    if(!strcmp(c,"grant")&&argc>=3) {
        /* grant <helper> [visible elevated grant_after_ms prepare_fail max_wait] */
        if(argc>=8){visible0=atoi(argv[3]);elevated0=atoi(argv[4]);grant_after=atoi(argv[5]);prepare_fail=atoi(argv[6]);}
        unsigned wait=argc>=8?(unsigned)atoi(argv[7]):LAPY_DATA_WAIT_MS;
        LapyHostOps host={NULL,f_visible,f_elevated,f_prepare,f_pid,f_usable};
        if(getenv("LAPY_FLAP"))flap=atoi(getenv("LAPY_FLAP"));
        const LocalNetOps *ops=getenv("LAPY_TEST_EOF")?&disconnected:&net;
        LapyResult r;errno=0;int rc=lapy_grant_data(ops,&host,argv[2],wait,&r);int error=rc?errno:0;
        printf("{\"rc\":%d,\"errno\":%d,\"failure_stage\":%u,\"data_before\":%d,\"elevated_before\":%d,\"helper_completed\":%d,\"helper_errno\":%d,"
               "\"data_after\":%d,\"elevated_after\":%d,\"waited\":%u,\"settled\":%u,\"status\":%u,\"prepared\":%d,\"slept\":%u,\"managed_end\":%llu}\n",
               rc,error,r.failure_stage,r.data_before,r.elevated_before,r.helper_completed,r.helper_errno,r.data_after,r.elevated_after,r.waited_ms,r.settled_ms,
               r.status,prepared,slept,managed());
        return 0;
    }
    if(!strcmp(c,"lapy-codec")) {
        LapyMessage m={LAPY_MAGIC,LAPY_VERSION,24,LAPY_PREPARE,LAPY_CAP_FILESYSTEM,0x01020304u,LAPY_TARGET_MISMATCH},d;unsigned char b[24];
        lapy_encode(&m,b);lapy_decode(b,&d);print_hex(b,24);
        printf(" %d %d %d %d %d %d\n",memcmp(&m,&d,sizeof(m))==0,lapy_status_errno(LAPY_TARGET_MISMATCH)==ESRCH,lapy_status_errno(LAPY_UNAVAILABLE)==ENOENT,
               lapy_status_errno(LAPY_PREPARE_FAILED)==EPERM,lapy_status_errno(LAPY_TRANSPORT_ERROR)==ETIMEDOUT,lapy_status_errno(99)==EACCES);
        return 0;
    }
    if(!strcmp(c,"elfldr")&&argc>=3) {
        char *elf=NULL;size_t n=0;if(runtime_read_file(argv[2],1<<22,&elf,&n)) return 3;
        int rc=elfldr_send_payload(&net,(unsigned char *)elf,n,2000);int error=rc?errno:0;memory_free(elf);
        printf("{\"rc\":%d,\"errno\":%d,\"managed_end\":%llu}\n",rc,error,managed());return 0;
    }
    SmpClient smp;smp_client_init(&smp,&net);smp.timeout_ms=1500;
    if(!strcmp(c,"smp-post")&&argc>=4) {
        char *body=NULL;size_t n=0;int http=0;int rc=smp_post(&smp,argv[2],argv[3],&http,&body,&n);int error=rc?errno:0;
        printf("{\"rc\":%d,\"errno\":%d,\"http\":%d,\"size\":%zu,\"body_hex\":\"",rc,error,http,n);if(body)print_hex((unsigned char *)body,n);
        memory_free(body);printf("\",\"managed_end\":%llu}\n",managed());return 0;
    }
    if(!strcmp(c,"smp-parse")&&argc>=5) {
        char *doc=NULL;size_t n=0;if(runtime_read_file(argv[2],1<<21,&doc,&n)) return 3;
        int state=-9;int rc=smp_parse_games(doc,n,argv[3],strcmp(argv[4],"-")?argv[4]:NULL,&state);memory_free(doc);
        printf("{\"rc\":%d,\"state\":%d,\"managed_end\":%llu}\n",rc,state,managed());return 0;
    }
    if(!strcmp(c,"smp")&&argc>=4) {
        SmpResult r;memset(&r,0,sizeof(r));int rc,state=-9;errno=0;
        if(!strcmp(argv[2],"query")) rc=smp_query(&smp,argv[3],&state);
        else if(!strcmp(argv[2],"register")) rc=smp_register(&smp,argv[3],&r);
        else if(!strcmp(argv[2],"remove")) rc=smp_remove_source(&smp,argv[3],&r);
        else rc=smp_uninstall(&smp,argv[3],&r);
        int error=rc?errno:0;
        printf("{\"rc\":%d,\"errno\":%d,\"state\":%d,\"ok\":%d,\"stage\":%d,\"code\":%u,\"managed_end\":%llu}\n",rc,error,state,r.ok,r.stage,r.code,managed());
        return 0;
    }
    if(!strcmp(c,"titles")) {for(int i=2;i<argc;++i) printf("%s%d%d%d",i>2?" ":"",psfwd_title_valid(argv[i]),psfwd_title_reserved(argv[i]),smp_title_allowed(argv[i]));printf("\n");return 0;}
    if(!strcmp(c,"remover-titles")) {   /* psfwd_remover_title_ok == the tile allocator's IDs, over PPSA99000-99999 */
        unsigned bad=0,ok=0;char t[16];
        for(unsigned v=99000;v<=99999;++v){snprintf(t,sizeof(t),"PPSA%05u",v);int want=v>=PSFWD_FIRST_ID&&v<=PSFWD_LAST_ID&&!psfwd_title_reserved(t);
            if(psfwd_remover_title_ok(t)!=want) ++bad;ok+=(unsigned)want;}
        bad+=(unsigned)psfwd_remover_title_ok("PPSA992000")+(unsigned)psfwd_remover_title_ok("CUSA99200")+(unsigned)psfwd_remover_title_ok(NULL);
        uint32_t st=9,cd=9;int rc=psfwd_tile_unregister(local_net_default(),"PPSA99200",&st,&cd),e=errno;
        printf("{\"mismatch\":%u,\"allowed\":%u,\"rc\":%d,\"errno\":%d,\"stage\":%u}\n",bad,ok,rc,e,st);return 0;}
    if(!strcmp(c,"forwarder")&&argc>=3) {char out[2048];size_t n=0;int rc=psfwd_forwarder_json((uint32_t)strtoul(argv[2],NULL,10),out,sizeof(out),&n);if(!rc)fwrite(out,1,n,stdout);return rc?1:0;}
    if(!strcmp(c,"param")&&argc>=4) {char out[4096];size_t n=0;int rc=psfwd_param_json(argv[2],argv[3],out,sizeof(out),&n);if(!rc)fwrite(out,1,n,stdout);return rc?1:0;}
    if(!strcmp(c,"icon")&&argc>=5) {
        unsigned w=(unsigned)atoi(argv[2]),h=(unsigned)atoi(argv[3]);uint32_t *px=w&&h?cover(w,h):NULL;
        unsigned char *png=NULL;size_t n=0;int rc=psfwd_icon_png(px,w,h,&png,&n);
        if(!rc){FILE *f=fopen(argv[4],"wb");fwrite(png,1,n,f);fclose(f);}
        memory_free(png);memory_free(px);printf("{\"rc\":%d,\"size\":%zu,\"managed_end\":%llu}\n",rc,n,managed());return 0;
    }
    if(!strcmp(c,"template")&&argc>=3) {int rc=psfwd_template_verify(argv[2]);printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);return 0;}
    if(!strcmp(c,"encode")&&argc>=3) {
        unsigned char out[PSFWD_REQUEST_SIZE];const char *words[80];int n=0;
        for(int i=3;i<argc&&n<80;++i) if(strncmp(argv[i],"--",2)||strncmp(argv[i],"--homebrew=",11)) words[n++]=argv[i];
        int count=n;if(n&&!strcmp(words[n-1],"@many")){count=65;for(int i=0;i<65;++i)words[i]="x";}
        int rc=psfwd_launcher_encode(argv[2],count,words,out);
        printf("{\"rc\":%d,\"hex\":\"",rc);if(!rc)print_hex(out,sizeof(out));printf("\"}\n");return 0;
    }
    if(!strcmp(c,"decode")&&argc>=3) {
        unsigned char in[PSFWD_REPLY_SIZE];if(strlen(argv[2])!=2*PSFWD_REPLY_SIZE) return 3;
        for(unsigned i=0;i<PSFWD_REPLY_SIZE;++i){unsigned v;sscanf(argv[2]+2*i,"%2x",&v);in[i]=(unsigned char)v;}
        PsfwdReply r;int rc=psfwd_launcher_decode(in,&r);reply_json(rc,0,&r);return 0;
    }
    if(!strcmp(c,"launch")&&argc>=4) {
        /* launch <target> <elf|-> args... */
        char *elf=NULL;size_t n=0;if(strcmp(argv[3],"-")&&runtime_read_file(argv[3],1<<22,&elf,&n)) return 3;
        const char *words[64];int count=0;for(int i=4;i<argc&&count<64;++i) words[count++]=argv[i];
        PsfwdReply r;errno=0;int rc=psfwd_launcher_launch(&net,argv[2],count,words,(unsigned char *)elf,n,&r);int error=rc?errno:0;
        memory_free(elf);reply_json(rc,error,&r);return 0;
    }
    if(!strcmp(c,"tile")&&argc>=4) {
        /* tile create|install|remove|remove-user|status|optout-get|optout-set|find|allocate <appid> [template|ID] [name] [cover WxH]
         *      --homebrew=... [--private=...] [--user] */
        PsfwdTileReport r;memset(&r,0,sizeof(r));int rc=0;errno=0;
        uint32_t appid=(uint32_t)strtoul(argv[3],NULL,10);
        PsfwdTileSpec s;memset(&s,0,sizeof(s));s.appid=appid;s.user_request=user_request;
        if(argc>=6&&strncmp(argv[5],"--",2)) snprintf(s.name,sizeof(s.name),"%s",argv[5]);
        unsigned w=0,h=0;uint32_t *px=NULL;
        if(argc>=7&&strncmp(argv[6],"--",2)&&sscanf(argv[6],"%ux%u",&w,&h)==2&&w&&h){px=cover(w,h);s.cover=px;s.cover_width=w;s.cover_height=h;}
        const char *tpl=argc>=5&&strcmp(argv[4],"-")&&strncmp(argv[4],"--",2)?argv[4]:NULL;
        if(!strcmp(argv[2],"create")) rc=psfwd_tile_create(&s,tpl,&r);
        else if(!strcmp(argv[2],"install")) rc=psfwd_tile_install(&s,tpl,&smp,&r);
        else if(!strcmp(argv[2],"remove")) rc=psfwd_tile_remove(appid,&smp,&r);
        else if(!strcmp(argv[2],"remove-offline")) rc=psfwd_tile_remove(appid,NULL,&r);
        else if(!strcmp(argv[2],"remove-user")) rc=psfwd_tile_remove_user(appid,&smp,&r);
        else if(!strcmp(argv[2],"remove-user-offline")) rc=psfwd_tile_remove_user(appid,NULL,&r);
        else if(!strcmp(argv[2],"status")||!strcmp(argv[2],"status-offline")) {
            PsfwdTileStatus t;memset(&t,0x55,sizeof(t));
            rc=psfwd_tile_status(appid,strcmp(argv[2],"status")?NULL:&smp,&t);int error=rc?errno:0;memory_free(px);
            printf("{\"rc\":%d,\"errno\":%d,\"state\":%d,\"smp\":%d,\"user_removed\":%d,\"title\":\"%s\",\"managed_end\":%llu}\n",
                   rc,error,t.state,t.smp,t.user_removed,rc?"":t.title_id,managed());
            return 0;
        }
        else if(!strcmp(argv[2],"optout-get")) rc=psfwd_tile_optout_get(appid,r.title_id);
        else if(!strcmp(argv[2],"optout-set")||!strcmp(argv[2],"optout-clear"))
            rc=psfwd_tile_optout_set(appid,!strcmp(argv[2],"optout-set"),argc>=5&&strncmp(argv[4],"--",2)&&strcmp(argv[4],"-")?argv[4]:NULL);
        else if(!strcmp(argv[2],"find")) rc=psfwd_tile_find(appid,r.title_id);
        else if(!strcmp(argv[2],"refresh")) {unsigned n=0;rc=psfwd_tile_refresh(tpl,&n);r.replaced=(int)n;}
        else rc=psfwd_tile_allocate(r.title_id);
        int error=rc?errno:0;memory_free(px);tile_json(rc,error,&r);return 0;
    }
    return 2;
}
