/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): SteamGridDB title matching and request rate gate | Dopasowanie tytułów SteamGridDB i bramka częstości zapytań */
#include "sgdb_match.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "private_store.h"
#include "net_platform.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
/* ---- matching ---- */
size_t sgdb_normalize(const char *title,char *out,size_t cap){
 if(!out||!cap)return 0;out[0]=0;if(!title)return 0;size_t n=0;const unsigned char *p=(const unsigned char *)title;
 while(*p){
  if(*p<0x80){unsigned char c=*p++;const char *add=NULL;char one[2]={0,0};
   if(c>='A'&&c<='Z')one[0]=(char)(c+32);else if((c>='a'&&c<='z')||(c>='0'&&c<='9'))one[0]=(char)c;else if(c=='&')add="and";
   if(one[0])add=one;if(!add)continue;size_t k=strlen(add);if(n+k>=cap)break;memcpy(out+n,add,k);n+=k;continue;}
  size_t k=(*p&0xE0)==0xC0?2:(*p&0xF0)==0xE0?3:(*p&0xF8)==0xF0?4:1;size_t have=0;while(have<k&&p[have])++have;if(have<k){break;}
  /* dropped: ™ ® © and the no-break space, typographic quotes and dashes (‘ ’ “ ” – —: "Tom Clancy’s" = "Tom Clancy's") */
  if((k==3&&p[0]==0xE2&&p[1]==0x84&&p[2]==0xA2)||(k==2&&p[0]==0xC2&&(p[1]==0xAE||p[1]==0xA9||p[1]==0xA0))||
     (k==3&&p[0]==0xE2&&p[1]==0x80&&(p[2]==0x93||p[2]==0x94||p[2]==0x98||p[2]==0x99||p[2]==0x9C||p[2]==0x9D))){p+=k;continue;}
  if(k==1){++p;continue;}   /* a stray continuation byte */
  if(n+k>=cap)break;memcpy(out+n,p,k);n+=k;p+=k;
 }
 out[n]=0;return n;
}
int sgdb_match_pick(const char *title,const SgdbGame *games,unsigned count,int strict,int *outcome){
 int dummy;if(!outcome)outcome=&dummy;*outcome=SGDB_FIND_NONE;if(!games||!count)return -1;
 char want[SGDB_NORM_MAX],have[SGDB_NORM_MAX];size_t wn=sgdb_normalize(title,want,sizeof(want));int first=-1;unsigned exact=0;
 for(unsigned i=0;wn&&i<count;++i)if(sgdb_normalize(games[i].name,have,sizeof(have))==wn&&!memcmp(want,have,wn)){if(first<0)first=(int)i;++exact;}
 if(strict){if(exact==1){*outcome=SGDB_FIND_EXACT;return first;}*outcome=exact?SGDB_FIND_AMBIGUOUS:SGDB_FIND_INEXACT;return -1;}
 if(first>=0){*outcome=SGDB_FIND_EXACT;return first;}
 *outcome=SGDB_FIND_FIRST;return 0;
}
unsigned sgdb_top_grid(const SgdbGrid *grids,unsigned count){unsigned best=0;for(unsigned i=1;grids&&i<count;++i)if(grids[i].score>grids[best].score)best=i;return best;}
/* ---- the request gate ---- */
static pthread_mutex_t gate_lock=PTHREAD_MUTEX_INITIALIZER;
static int gate_busy;static uint64_t gate_next;   /* earliest start of the next request (np_milliseconds) */
int sgdb_gate_enter(atomic_int *cancel,unsigned wait_ms){
 uint64_t deadline=np_milliseconds()+wait_ms;
 for(;;){
  if(cancel&&atomic_load(cancel))return STEAM_IO_CANCELLED;
  uint64_t now=np_milliseconds();pthread_mutex_lock(&gate_lock);
  if(!gate_busy&&now>=gate_next){gate_busy=1;pthread_mutex_unlock(&gate_lock);return 0;}
  int hopeless=!gate_busy&&gate_next>deadline;pthread_mutex_unlock(&gate_lock);
  if(hopeless||now>=deadline)return SGDB_E_RATE;
  usleep(20000);
 }
}
void sgdb_gate_leave(int rc,unsigned retry_after){
 uint64_t now=np_milliseconds(),gap=rc==SGDB_E_RATE?(uint64_t)(retry_after?(retry_after>3600u?3600u:retry_after):SGDB_RATE_DEFAULT_S)*1000u:PS5PCGL_SGDB_GAP_MS;
 pthread_mutex_lock(&gate_lock);gate_busy=0;if(now+gap>gate_next)gate_next=now+gap;pthread_mutex_unlock(&gate_lock);
}
void sgdb_gate_reset(void){pthread_mutex_lock(&gate_lock);gate_busy=0;gate_next=0;pthread_mutex_unlock(&gate_lock);}
int sgdb_find(const char *key,const char *title,int strict,unsigned wait_ms,SgdbGame *game,SgdbGrid *grids,unsigned capacity,
              unsigned *count,int *outcome,atomic_int *cancel){
 if(count)*count=0;if(outcome)*outcome=SGDB_FIND_NONE;if(!game||!count||!outcome||(capacity&&!grids))return STEAM_IO_PROTOCOL;memset(game,0,sizeof(*game));
 SgdbGame *found=memory_calloc(SGDB_GAMES_MAX,sizeof(*found));if(!found)return STEAM_IO_LIMIT;
 unsigned n=0,retry=0;int rc=sgdb_gate_enter(cancel,wait_ms);
 if(!rc){rc=sgdb_search(key,title,found,SGDB_GAMES_MAX,&n,&retry,cancel);sgdb_gate_leave(rc,retry);}
 int at=rc?-1:sgdb_match_pick(title,found,n,strict,outcome);
 if(at>=0){*game=found[at];
  if(!(rc=sgdb_gate_enter(cancel,wait_ms))){rc=sgdb_grids_game(key,game->id,grids,capacity,count,&retry,cancel);sgdb_gate_leave(rc,retry);}
  if(rc){*count=0;memset(game,0,sizeof(*game));}}
 memset(found,0,SGDB_GAMES_MAX*sizeof(*found));memory_free(found);return rc;
}
/* ---- automatic matches ---- */
static const char *const exts[3]={".jpg",".png",".jpeg"};
static int hexval(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;}
int sgdb_match_set_url(SgdbMatch *m,const char *url){
 static const char prefix[]="https://cdn2.steamgriddb.com/grid/";if(!m||!sgdb_url_valid(url,0)||strncmp(url,prefix,sizeof(prefix)-1))return -1;
 const char *h=url+sizeof(prefix)-1;for(unsigned i=0;i<16;++i){int a=hexval(h[2*i]),b=hexval(h[2*i+1]);if(a<0||b<0)return -1;m->hash[i]=(uint8_t)(a<<4|b);}
 for(unsigned e=0;e<3;++e)if(!strcmp(h+32,exts[e])){m->ext=(uint8_t)e;return 0;}
 return -1;
}
int sgdb_match_url(const SgdbMatch *m,char url[SGDB_URL_MAX]){
 if(!m||!url||m->state!=SGDB_MATCH_FOUND||m->ext>2)return -1;int n=snprintf(url,SGDB_URL_MAX,"https://cdn2.steamgriddb.com/grid/");
 for(unsigned i=0;i<16;++i)n+=snprintf(url+n,SGDB_URL_MAX-(size_t)n,"%02x",m->hash[i]);snprintf(url+n,SGDB_URL_MAX-(size_t)n,"%s",exts[m->ext]);return 0;
}
int sgdb_match_fresh(const SgdbMatch *m,uint32_t now){
 if(!m)return 0;if(m->state==SGDB_MATCH_FOUND)return 1;if(m->state!=SGDB_MATCH_MISSING)return 0;
 return now<m->checked||now-m->checked<SGDB_MATCH_RETRY_S;
}
static uint32_t crc32_of(const unsigned char *p,size_t n){uint32_t c=0xFFFFFFFFu;while(n--){c^=*p++;for(unsigned k=0;k<8;++k)c=c&1?(c>>1)^0xEDB88320u:c>>1;}return ~c;}
static void put32(unsigned char *p,uint32_t v){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint32_t get32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static int record_valid(const SgdbMatch *m){
 static const uint8_t zero[16];if(!m->id)return 0;
 if(m->state==SGDB_MATCH_FOUND)return m->game&&m->ext<=2&&m->applied<=3;
 return m->state==SGDB_MATCH_MISSING&&!m->game&&!m->applied&&!m->ext&&!memcmp(m->hash,zero,16);
}
int sgdb_match_encode(const SgdbMatch *e,unsigned count,unsigned char *out,size_t capacity,size_t *size){
 size_t need=12u+(size_t)count*SGDB_MATCH_RECORD+4u;if(size)*size=0;
 if(!out||!size||(count&&!e)||count>SGDB_MATCH_MAX||capacity<need){errno=EINVAL;return -1;}
 for(unsigned i=0;i<count;++i)if(!record_valid(&e[i])||(i&&e[i-1].id>=e[i].id)){errno=EINVAL;return -1;}
 memset(out,0,need);memcpy(out,"SGDM",4);out[4]=1;put32(out+8,count);
 for(unsigned i=0;i<count;++i){unsigned char *r=out+12+(size_t)i*SGDB_MATCH_RECORD;put32(r,e[i].id);put32(r+4,e[i].game);put32(r+8,e[i].checked);
  r[12]=e[i].state;r[13]=e[i].applied;r[14]=e[i].ext;memcpy(r+16,e[i].hash,16);}
 put32(out+need-4,crc32_of(out,need-4));*size=need;return 0;
}
int sgdb_match_decode(const unsigned char *d,size_t size,SgdbMatch *e,unsigned capacity,unsigned *count){
 if(count)*count=0;if(!d||!count||size<16||memcmp(d,"SGDM",4)||d[4]!=1||d[5]||d[6]||d[7]){errno=EINVAL;return -1;}
 uint32_t n=get32(d+8);if(n>SGDB_MATCH_MAX||n>capacity||(n&&!e)||size!=12u+(size_t)n*SGDB_MATCH_RECORD+4u||crc32_of(d,size-4)!=get32(d+size-4)){errno=EINVAL;return -1;}
 for(uint32_t i=0;i<n;++i){const unsigned char *r=d+12+(size_t)i*SGDB_MATCH_RECORD;SgdbMatch m;memset(&m,0,sizeof(m));
  m.id=get32(r);m.game=get32(r+4);m.checked=get32(r+8);m.state=r[12];m.applied=r[13];m.ext=r[14];memcpy(m.hash,r+16,16);
  if(r[15]||!record_valid(&m)||(i&&e[i-1].id>=m.id)){errno=EINVAL;return -1;}e[i]=m;}
 *count=n;return 0;
}
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static SgdbMatch *table;static unsigned table_count;static char table_dir[1024];
#define FILE_MAX (12u+SGDB_MATCH_MAX*SGDB_MATCH_RECORD+4u)
/* Under lock: the table of dir, read once; a damaged file = empty (replaced by the next write); an unreadable one is
 * not taken as empty (-1, read again next time) so a later put never drops the saved decisions. */
static int ensure_locked(const char *dir){
 if(!dir||dir[0]!='/'||strlen(dir)>=sizeof(table_dir)){errno=EINVAL;return -1;}
 if(table&&!strcmp(table_dir,dir))return 0;
 memory_free(table);table=NULL;table_count=0;table_dir[0]=0;
 SgdbMatch *t=memory_calloc(SGDB_MATCH_MAX,sizeof(*t));unsigned char *data=memory_alloc(FILE_MAX);
 if(!t||!data){memory_free(t);memory_free(data);errno=ENOMEM;return -1;}
 PrivateStore s;size_t size=0;int rc=-1;unsigned n=0;
 if(!private_store_open(&s,dir,SGDB_MATCH_LOCK)){rc=private_store_read(&s,SGDB_MATCH_FILE,data,FILE_MAX,&size);private_store_close(&s);}
 if(rc<0){int error=errno?errno:EIO;memory_free(data);memory_free(t);errno=error;return -1;}
 if(!rc&&sgdb_match_decode(data,size,t,SGDB_MATCH_MAX,&n))n=0;
 memory_free(data);table=t;table_count=n;snprintf(table_dir,sizeof(table_dir),"%s",dir);return 0;
}
static int write_locked(const char *dir){
 unsigned char *data=memory_alloc(FILE_MAX);if(!data){errno=ENOMEM;return -1;}size_t size=0;int rc=sgdb_match_encode(table,table_count,data,FILE_MAX,&size);
 PrivateStore s;if(!rc){if(private_store_open(&s,dir,SGDB_MATCH_LOCK))rc=-1;else{rc=private_store_write(&s,SGDB_MATCH_FILE,data,size);private_store_close(&s);}}
 int error=errno;memory_free(data);errno=error;return rc;
}
static int find_locked(uint32_t id){unsigned lo=0,hi=table_count;while(lo<hi){unsigned mid=lo+(hi-lo)/2u;if(table[mid].id==id)return (int)mid;if(table[mid].id<id)lo=mid+1;else hi=mid;}return -1;}
int sgdb_match_get(const char *dir,uint32_t id,SgdbMatch *out){
 if(!id||!out){errno=EINVAL;return -1;}pthread_mutex_lock(&lock);int rc=ensure_locked(dir);
 if(!rc){int at=find_locked(id);if(at<0)rc=1;else *out=table[at];}
 pthread_mutex_unlock(&lock);return rc;
}
int sgdb_match_put(const char *dir,const SgdbMatch *m){
 if(!m||!record_valid(m)){errno=EINVAL;return -1;}pthread_mutex_lock(&lock);int rc=ensure_locked(dir);
 if(!rc){
  SgdbMatch *saved=memory_alloc((size_t)SGDB_MATCH_MAX*sizeof(*saved));unsigned saved_count=table_count;
  if(!saved){errno=ENOMEM;rc=-1;}
  else{
   memcpy(saved,table,(size_t)table_count*sizeof(*table));int at=find_locked(m->id);
   if(at>=0)table[at]=*m;
   else{
    if(table_count>=SGDB_MATCH_MAX){unsigned old=0;for(unsigned i=1;i<table_count;++i)if(table[i].checked<table[old].checked)old=i;
     memmove(&table[old],&table[old+1],(table_count-old-1u)*sizeof(*table));--table_count;}
    unsigned i=table_count;while(i&&table[i-1].id>m->id){table[i]=table[i-1];--i;}table[i]=*m;++table_count;
   }
   if(write_locked(dir)){int error=errno;memcpy(table,saved,(size_t)saved_count*sizeof(*table));table_count=saved_count;errno=error;rc=-1;}   /* the table stays what the file holds */
   memory_free(saved);
  }
 }
 pthread_mutex_unlock(&lock);return rc;
}
int sgdb_match_clear(const char *dir){
 if(!dir||dir[0]!='/'){errno=EINVAL;return -1;}pthread_mutex_lock(&lock);memory_free(table);table=NULL;table_count=0;table_dir[0]=0;
 PrivateStore s;int rc=private_store_open(&s,dir,SGDB_MATCH_LOCK);if(!rc){rc=private_store_remove(&s,SGDB_MATCH_FILE);private_store_close(&s);}
 pthread_mutex_unlock(&lock);return rc;
}
void sgdb_match_reset(void){pthread_mutex_lock(&lock);memory_free(table);table=NULL;table_count=0;table_dir[0]=0;pthread_mutex_unlock(&lock);}
