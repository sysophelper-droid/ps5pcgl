/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for Epic OAuth (src/epic_auth.c) against a local fake TLS account service.
 *   epic_auth_harness <op> [args]... ; one JSON line per op ("mem" = managed memory counter after the op).
 *   connect <port> | cancel | reset | cancelafter <ms> | deadline <ms from now, 0 = none> | nullcancel
 *   second <ms> | now <unix>            test clock knobs (epic_test_second_ms / epic_test_now)
 *   start | poll | wait | qr | setdevice <uri> <complete|-> <user_code> | deviceexpire
 *   tolauncher | tolauncherself | exchange <slot> | exlogin <code> | codelogin <typed> | normalize <typed>
 *   refresh | verify <slot> | logout <slot> | settoken <slot> <access|-> <refresh|-> <account|-> <client> [name]
 *   save <dir> | load <dir> | beginlogout <dir> | clear <dir> | finish <dir>
 *   time <iso> | stale <now> <margin> | usable <now> <margin> | codeurl
 * Slots: "sw" (Switch token from poll/wait) and "tok" (launcher token). */
#include "epic_auth.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "net_platform.h"
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static atomic_int cancel_flag;static unsigned cancel_ms;static int cancel_armed,null_cancel;static uint64_t deadline_ms;
static EpicToken sw,tok;static EpicDeviceAuth dev;
static void *canceller(void *arg){(void)arg;usleep(cancel_ms*1000u);atomic_store(&cancel_flag,1);return NULL;}
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static pthread_t arm(int *armed){*armed=0;pthread_t t;memset(&t,0,sizeof(t));if(cancel_armed){cancel_armed=0;if(!pthread_create(&t,NULL,canceller,NULL))*armed=1;}return t;}
static void call_init(EpicAuthCall *c){memset(c,0,sizeof(*c));memset(c->continuation_url,'x',sizeof(c->continuation_url)-1);c->cancelled=null_cancel?NULL:&cancel_flag;c->deadline_ms=deadline_ms;}
static void jstr(const char *k,const char *v){printf(",\"%s\":\"",k);for(const unsigned char *p=(const unsigned char *)v;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<32)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
static void call_json(const EpicAuthCall *c){printf(",\"stage\":%d,\"http\":%d,\"numeric\":%d,\"retry_after\":%u",c->stage,c->http_status,c->numeric_error,c->retry_after_s);jstr("continuation",c->continuation_url);}
static void token_json(const char *k,const EpicToken *t){printf(",\"%s\":{\"client\":%d,\"exp\":%" PRId64 ",\"rexp\":%" PRId64,k,t->client,t->expires_at,t->refresh_expires_at);
 jstr("access",t->access_token);jstr("refresh",t->refresh_token);jstr("account",t->account_id);jstr("name",t->display_name);printf("}");}
static int zero(const void *p,size_t n){const unsigned char *b=p;for(size_t i=0;i<n;++i)if(b[i])return 0;return 1;}
static EpicToken *slot(const char *s){return !strcmp(s,"sw")?&sw:&tok;}
static void end(void){printf(",\"residue\":%zu,\"mem\":%llu}\n",epic_test_residue,mem());}
int main(int argc,char **argv){
 atomic_init(&cancel_flag,0);
 for(int i=1;i<argc;++i){const char *op=argv[i];EpicAuthCall c;call_init(&c);int armed=0;pthread_t t;
  if(!strcmp(op,"connect")&&i+1<argc){steam_test_connect_override("127.0.0.1",(unsigned)atoi(argv[++i]));printf("{\"op\":\"connect\"}\n");}
  else if(!strcmp(op,"cancel")){atomic_store(&cancel_flag,1);printf("{\"op\":\"cancel\"}\n");}
  else if(!strcmp(op,"reset")){atomic_store(&cancel_flag,0);null_cancel=0;deadline_ms=0;printf("{\"op\":\"reset\"}\n");}
  else if(!strcmp(op,"nullcancel")){null_cancel=1;printf("{\"op\":\"nullcancel\"}\n");}
  else if(!strcmp(op,"cancelafter")&&i+1<argc){cancel_ms=(unsigned)atoi(argv[++i]);cancel_armed=1;printf("{\"op\":\"cancelafter\"}\n");}
  else if(!strcmp(op,"deadline")&&i+1<argc){unsigned ms=(unsigned)atoi(argv[++i]);deadline_ms=ms?np_milliseconds()+ms:0;printf("{\"op\":\"deadline\"}\n");}
  else if(!strcmp(op,"second")&&i+1<argc){epic_test_second_ms=(unsigned)atoi(argv[++i]);printf("{\"op\":\"second\"}\n");}
  else if(!strcmp(op,"now")&&i+1<argc){epic_test_now=strtoll(argv[++i],NULL,10);printf("{\"op\":\"now\"}\n");}
  else if(!strcmp(op,"start")){t=arm(&armed);int rc=epic_auth_device_start(&c,&dev);if(armed)pthread_join(t,NULL);char qr[EPIC_URL_MAX+1];int q=epic_auth_qr_url(&dev,qr,sizeof(qr));
   printf("{\"op\":\"start\",\"rc\":%d,\"expires_in\":%u,\"interval\":%u,\"window\":%" PRIu64 ",\"wiped\":%d",rc,dev.expires_in,dev.interval,dev.deadline_ms-dev.started_ms,zero(&dev,sizeof(dev)));
   jstr("device_code",dev.device_code);jstr("user_code",dev.user_code);jstr("uri",dev.verification_uri);jstr("complete",dev.verification_uri_complete);jstr("qr",q>=0?qr:"");call_json(&c);end();}
  else if(!strcmp(op,"setdevice")&&i+3<argc){epic_device_wipe(&dev);snprintf(dev.verification_uri,sizeof(dev.verification_uri),"%s",argv[i+1]);if(strcmp(argv[i+2],"-"))snprintf(dev.verification_uri_complete,sizeof(dev.verification_uri_complete),"%s",argv[i+2]);
   snprintf(dev.user_code,sizeof(dev.user_code),"%s",argv[i+3]);i+=3;printf("{\"op\":\"setdevice\"}\n");}
  else if(!strcmp(op,"deviceexpire")){dev.deadline_ms=np_milliseconds();printf("{\"op\":\"deviceexpire\"}\n");}
  else if(!strcmp(op,"qr")){char qr[16];int q=epic_auth_qr_url(&dev,qr,sizeof(qr));char big[EPIC_URL_MAX+1];int b=epic_auth_qr_url(&dev,big,sizeof(big));printf("{\"op\":\"qr\",\"small\":%d,\"rc\":%d",q,b);jstr("url",b>=0?big:"");printf(",\"cleared\":%d}\n",b<0?big[0]==0:1);}
  else if(!strcmp(op,"poll")||!strcmp(op,"wait")){uint64_t t0=np_milliseconds();t=arm(&armed);int rc=!strcmp(op,"poll")?epic_auth_device_poll(&c,&dev,&sw):epic_auth_device_wait(&c,&dev,&sw);if(armed)pthread_join(t,NULL);
   printf("{\"op\":\"%s\",\"rc\":%d,\"interval\":%u,\"elapsed\":%" PRIu64,op,rc,dev.interval,np_milliseconds()-t0);token_json("token",&sw);call_json(&c);end();}
  else if(!strcmp(op,"tolauncher")){t=arm(&armed);int rc=epic_auth_device_to_launcher(&c,&sw,&tok);if(armed)pthread_join(t,NULL);printf("{\"op\":\"tolauncher\",\"rc\":%d,\"sw_wiped\":%d",rc,zero(&sw,sizeof(sw)));token_json("token",&tok);call_json(&c);end();}
  else if(!strcmp(op,"tolauncherself")){int rc=epic_auth_device_to_launcher(&c,&sw,&sw);printf("{\"op\":\"tolauncherself\",\"rc\":%d",rc);token_json("token",&sw);call_json(&c);end();}
  else if(!strcmp(op,"exchange")&&i+1<argc){char code[EPIC_EXCHANGE_CODE_MAX+1];memset(code,'x',sizeof(code));t=arm(&armed);int rc=epic_auth_exchange_code(&c,slot(argv[++i]),code);if(armed)pthread_join(t,NULL);
   printf("{\"op\":\"exchange\",\"rc\":%d,\"zeroed\":%d",rc,rc?zero(code,sizeof(code)):1);jstr("code",rc?"":code);call_json(&c);end();}
  else if(!strcmp(op,"exlogin")&&i+1<argc){int rc=epic_auth_exchange_login(&c,argv[++i],&tok);printf("{\"op\":\"exlogin\",\"rc\":%d",rc);token_json("token",&tok);call_json(&c);end();}
  else if(!strcmp(op,"codelogin")&&i+1<argc){int rc=epic_auth_code_login(&c,argv[++i],&tok);printf("{\"op\":\"codelogin\",\"rc\":%d",rc);token_json("token",&tok);call_json(&c);end();}
  else if(!strcmp(op,"normalize")&&i+1<argc){char out[EPIC_AUTH_CODE_LEN+1];memset(out,'x',sizeof(out));int rc=epic_auth_code_normalize(argv[++i],out);printf("{\"op\":\"normalize\",\"rc\":%d,\"zeroed\":%d",rc,rc?zero(out,sizeof(out)):1);jstr("code",rc?"":out);printf("}\n");}
  else if(!strcmp(op,"refresh")){t=arm(&armed);int rc=epic_auth_refresh(&c,&tok);if(armed)pthread_join(t,NULL);printf("{\"op\":\"refresh\",\"rc\":%d",rc);token_json("token",&tok);call_json(&c);end();}
  else if(!strcmp(op,"verify")&&i+1<argc){EpicToken *s=slot(argv[++i]);int rc=epic_auth_verify(&c,s);printf("{\"op\":\"verify\",\"rc\":%d",rc);token_json("token",s);call_json(&c);end();}
  else if(!strcmp(op,"logout")&&i+1<argc){int rc=epic_auth_logout(&c,slot(argv[++i]));printf("{\"op\":\"logout\",\"rc\":%d",rc);call_json(&c);end();}
  else if(!strcmp(op,"settoken")&&i+5<argc){EpicToken *s=slot(argv[i+1]);epic_token_wipe(s);if(strcmp(argv[i+2],"-"))snprintf(s->access_token,sizeof(s->access_token),"%s",argv[i+2]);
   if(strcmp(argv[i+3],"-"))snprintf(s->refresh_token,sizeof(s->refresh_token),"%s",argv[i+3]);if(strcmp(argv[i+4],"-"))snprintf(s->account_id,sizeof(s->account_id),"%s",argv[i+4]);s->client=atoi(argv[i+5]);i+=5;
   if(i+1<argc&&!strncmp(argv[i+1],"name=",5)){snprintf(s->display_name,sizeof(s->display_name),"%s",argv[i+1]+5);++i;}printf("{\"op\":\"settoken\"}\n");}
  else if(!strcmp(op,"setrexp")&&i+1<argc){tok.refresh_expires_at=strtoll(argv[++i],NULL,10);printf("{\"op\":\"setrexp\"}\n");}
  else if(!strcmp(op,"save")&&i+1<argc){int rc=epic_auth_store_save(argv[++i],&tok);printf("{\"op\":\"save\",\"rc\":%d",rc);end();}
  else if(!strcmp(op,"load")&&i+1<argc){memset(&tok,'x',sizeof(tok));int rc=epic_auth_store_load(argv[++i],&tok);printf("{\"op\":\"load\",\"rc\":%d,\"zeroed\":%d",rc,rc?zero(&tok,sizeof(tok)):0);token_json("token",&tok);end();}
  else if(!strcmp(op,"beginlogout")&&i+1<argc){printf("{\"op\":\"beginlogout\",\"rc\":%d}\n",epic_auth_store_begin_logout(argv[++i]));}
  else if(!strcmp(op,"clear")&&i+1<argc){printf("{\"op\":\"clear\",\"rc\":%d}\n",epic_auth_store_clear_credentials(argv[++i]));}
  else if(!strcmp(op,"finish")&&i+1<argc){printf("{\"op\":\"finish\",\"rc\":%d}\n",epic_auth_store_finish_logout(argv[++i]));}
  else if(!strcmp(op,"time")&&i+1<argc){printf("{\"op\":\"time\",\"value\":%" PRId64 "}\n",epic_parse_time(argv[++i]));}
  else if(!strcmp(op,"stale")&&i+2<argc){printf("{\"op\":\"stale\",\"value\":%d}\n",epic_token_access_stale(&tok,strtoll(argv[i+1],NULL,10),strtoll(argv[i+2],NULL,10)));i+=2;}
  else if(!strcmp(op,"usable")&&i+2<argc){printf("{\"op\":\"usable\",\"value\":%d}\n",epic_token_refresh_usable(&tok,strtoll(argv[i+1],NULL,10),strtoll(argv[i+2],NULL,10)));i+=2;}
  else if(!strcmp(op,"setexp")&&i+1<argc){tok.expires_at=strtoll(argv[++i],NULL,10);printf("{\"op\":\"setexp\"}\n");}
  else if(!strcmp(op,"codeurl")){printf("{\"op\":\"codeurl\"");jstr("url",epic_auth_code_url());printf("}\n");}
  else{fprintf(stderr,"bad op %s\n",op);return 2;}
  fflush(stdout);
 }
 epic_token_wipe(&sw);epic_token_wipe(&tok);epic_device_wipe(&dev);
 printf("{\"memory_current\":%llu}\n",mem());return 0;
}
