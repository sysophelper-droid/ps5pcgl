/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for GOG OAuth (src/gog_auth.c) against a local fake TLS auth.gog.com / embed.gog.com.
 *   gog_auth_harness <op> [args]... ; one JSON line per op ("mem" = managed memory counter after the op).
 *   connect <port> | cancel | reset | deadline <ms> | now <unix>
 *   url | extract <text> | exchange <code> | refresh | game <refresh> <client_id> <secret> | user <access>
 *   settoken <access|-> <refresh|-> <user_id|-> [name] | save <dir> | load <dir> | beginlogout <dir> | clear <dir> | finish <dir>
 *   stale <now> <margin> | uid <s> */
#include "gog_auth.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "net_platform.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Residue tracker, independent of the module's own wiping: gog_auth.c and gog_json.c are compiled with
 * -Dmemory_alloc=gog_test_alloc -Dmemory_calloc=gog_test_calloc -Dmemory_free=gog_test_free, so every block they release
 * (request, response, query, token temporaries, session record, every cJSON node and string) is checked here before
 * the real memory_free: each non-zero byte counts. */
void *gog_test_alloc(size_t n);void *gog_test_calloc(size_t c,size_t n);void gog_test_free(void *p);
enum {TRACK_MAX=65536};static struct {void *p;size_t n;} track[TRACK_MAX];static unsigned tracked;static size_t gog_test_residue,blocks_checked;
void *gog_test_alloc(size_t n){void *p=memory_alloc(n);if(!p)return NULL;for(unsigned i=0;i<TRACK_MAX;++i)if(!track[i].p){track[i].p=p;track[i].n=n;++tracked;return p;}fprintf(stderr,"track full\n");abort();}
void *gog_test_calloc(size_t c,size_t n){if(n&&c>SIZE_MAX/n)return NULL;void *p=gog_test_alloc(c*n);if(p)memset(p,0,c*n);return p;}
void gog_test_free(void *p){if(!p)return;for(unsigned i=0;i<TRACK_MAX;++i)if(track[i].p==p){const unsigned char *b=p;for(size_t k=0;k<track[i].n;++k)if(b[k])++gog_test_residue;++blocks_checked;track[i].p=NULL;--tracked;memory_free(p);return;}
 fprintf(stderr,"untracked free\n");abort();}
static atomic_int cancel_flag;static uint64_t deadline_ms;static GogToken tok;
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static void jstr(const char *k,const char *v){printf(",\"%s\":\"",k);for(const unsigned char *p=(const unsigned char *)v;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<32)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
static void call_json(const GogAuthCall *c){printf(",\"stage\":%d,\"http\":%d,\"retry_after\":%u",c->stage,c->http_status,c->retry_after_s);}
static void token_json(const GogToken *t){printf(",\"token\":{\"exp\":%" PRId64,t->expires_at);jstr("access",t->access_token);jstr("refresh",t->refresh_token);jstr("user",t->user_id);jstr("name",t->username);printf("}");}
static int zero(const void *p,size_t n){const unsigned char *b=p;for(size_t i=0;i<n;++i)if(b[i])return 0;return 1;}
static void end(void){printf(",\"residue\":%zu,\"blocks\":%zu,\"mem\":%llu}\n",gog_test_residue,blocks_checked,mem());}
int main(int argc,char **argv){
 atomic_init(&cancel_flag,0);
 for(int i=1;i<argc;++i){const char *op=argv[i];GogAuthCall c;memset(&c,0,sizeof(c));c.cancelled=&cancel_flag;c.deadline_ms=deadline_ms;
  if(!strcmp(op,"connect")&&i+1<argc){steam_test_connect_override("127.0.0.1",(unsigned)atoi(argv[++i]));printf("{\"op\":\"connect\"}\n");}
  else if(!strcmp(op,"cancel")){atomic_store(&cancel_flag,1);printf("{\"op\":\"cancel\"}\n");}
  else if(!strcmp(op,"reset")){atomic_store(&cancel_flag,0);deadline_ms=0;printf("{\"op\":\"reset\"}\n");}
  else if(!strcmp(op,"deadline")&&i+1<argc){unsigned ms=(unsigned)atoi(argv[++i]);deadline_ms=ms?np_milliseconds()+ms:0;printf("{\"op\":\"deadline\"}\n");}
  else if(!strcmp(op,"now")&&i+1<argc){gog_test_now=strtoll(argv[++i],NULL,10);printf("{\"op\":\"now\"}\n");}
  else if(!strcmp(op,"url")){char u[256],small[100];int n=gog_auth_login_url(u,sizeof(u)),s=gog_auth_login_url(small,sizeof(small));printf("{\"op\":\"url\",\"rc\":%d,\"small\":%d,\"cleared\":%d",n,s,small[0]==0);jstr("url",n>0?u:"");printf("}\n");}
  else if(!strcmp(op,"extract")&&i+1<argc){char out[GOG_AUTH_CODE_MAX+1];memset(out,'x',sizeof(out));int rc=gog_auth_code_extract(argv[++i],out);printf("{\"op\":\"extract\",\"rc\":%d,\"zeroed\":%d",rc,rc?zero(out,sizeof(out)):1);jstr("code",rc?"":out);printf("}\n");}
  else if(!strcmp(op,"exchange")&&i+1<argc){memset(&tok,'x',sizeof(tok));tok.access_token[GOG_TOKEN_MAX]=0;tok.refresh_token[GOG_REFRESH_MAX]=0;tok.user_id[GOG_USER_ID_MAX]=0;tok.username[GOG_NAME_MAX]=0;
   GogToken keep=tok;int rc=gog_auth_exchange_code(&c,argv[++i],&tok);printf("{\"op\":\"exchange\",\"rc\":%d,\"untouched\":%d",rc,!memcmp(&keep,&tok,sizeof(tok)));if(!rc)token_json(&tok);else gog_token_wipe(&tok);call_json(&c);end();gog_token_wipe(&keep);}
  else if(!strcmp(op,"refresh")){GogToken keep=tok;int rc=gog_auth_refresh(&c,&tok);printf("{\"op\":\"refresh\",\"rc\":%d,\"untouched\":%d",rc,!memcmp(&keep,&tok,sizeof(tok)));token_json(&tok);call_json(&c);end();gog_token_wipe(&keep);}
  else if(!strcmp(op,"game")&&i+3<argc){char access[GOG_TOKEN_MAX+1],uid[GOG_USER_ID_MAX+1];int rc=gog_auth_game_token(&c,argv[i+1],argv[i+2],argv[i+3],access,sizeof(access),uid,sizeof(uid));i+=3;
   printf("{\"op\":\"game\",\"rc\":%d,\"zeroed\":%d",rc,rc?zero(access,sizeof(access))&&zero(uid,sizeof(uid)):1);jstr("access",rc?"":access);jstr("user",rc?"":uid);call_json(&c);end();}
  else if(!strcmp(op,"user")&&i+1<argc){char name[GOG_NAME_MAX+1],sum[GOG_CHECKSUM_MAX+1];int rc=gog_auth_user(&c,argv[++i],name,sizeof(name),sum);printf("{\"op\":\"user\",\"rc\":%d",rc);jstr("name",name);jstr("checksum",sum);call_json(&c);end();}
  else if(!strcmp(op,"settoken")&&i+3<argc){gog_token_wipe(&tok);if(strcmp(argv[i+1],"-"))snprintf(tok.access_token,sizeof(tok.access_token),"%s",argv[i+1]);if(strcmp(argv[i+2],"-"))snprintf(tok.refresh_token,sizeof(tok.refresh_token),"%s",argv[i+2]);
   if(strcmp(argv[i+3],"-"))snprintf(tok.user_id,sizeof(tok.user_id),"%s",argv[i+3]);i+=3;if(i+1<argc&&!strncmp(argv[i+1],"name=",5)){snprintf(tok.username,sizeof(tok.username),"%s",argv[i+1]+5);++i;}printf("{\"op\":\"settoken\"}\n");}
  else if(!strcmp(op,"save")&&i+1<argc){int rc=gog_auth_store_save(argv[++i],&tok);printf("{\"op\":\"save\",\"rc\":%d",rc);end();}
  else if(!strcmp(op,"load")&&i+1<argc){memset(&tok,'x',sizeof(tok));int rc=gog_auth_store_load(argv[++i],&tok);printf("{\"op\":\"load\",\"rc\":%d,\"zeroed\":%d",rc,rc?zero(&tok,sizeof(tok)):0);if(!rc)token_json(&tok);end();}
  else if(!strcmp(op,"beginlogout")&&i+1<argc)printf("{\"op\":\"beginlogout\",\"rc\":%d}\n",gog_auth_store_begin_logout(argv[++i]));
  else if(!strcmp(op,"clear")&&i+1<argc)printf("{\"op\":\"clear\",\"rc\":%d}\n",gog_auth_store_clear_credentials(argv[++i]));
  else if(!strcmp(op,"finish")&&i+1<argc)printf("{\"op\":\"finish\",\"rc\":%d}\n",gog_auth_store_finish_logout(argv[++i]));
  else if(!strcmp(op,"stale")&&i+2<argc){printf("{\"op\":\"stale\",\"value\":%d}\n",gog_token_access_stale(&tok,strtoll(argv[i+1],NULL,10),strtoll(argv[i+2],NULL,10)));i+=2;}
  else if(!strcmp(op,"setexp")&&i+1<argc){tok.expires_at=strtoll(argv[++i],NULL,10);printf("{\"op\":\"setexp\"}\n");}
  else if(!strcmp(op,"tracker")){size_t before=gog_test_residue;unsigned char *b=gog_test_alloc(8);memcpy(b,"secret!",8);gog_test_free(b);printf("{\"op\":\"tracker\",\"seen\":%zu",gog_test_residue-before);gog_test_residue=before;end();}
  else if(!strcmp(op,"uid")&&i+1<argc)printf("{\"op\":\"uid\",\"value\":%d}\n",gog_user_id_valid(argv[++i]));
  else{fprintf(stderr,"bad op %s\n",op);return 2;}
  fflush(stdout);
 }
 gog_token_wipe(&tok);printf("{\"memory_current\":%llu}\n",mem());return 0;
}
