/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for src/steam_cloud.c (WP-G). Fake "Cloud.*#1" CM service whose
 * state lives in <work>/cloudstate (so a simulated power loss can be resumed by
 * a second run), a plain HTTP/1.1 client talking to the Python fake storage
 * server (tests/test_steam_cloud.py), fault hooks, and a tab-separated command
 * script on stdin. Every command prints one JSON line. Test-only code. */
#include "steam_cloud.h"
#include "steam_native_internal.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <mbedtls/sha1.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static char WORK[1024],SRV[1024],CS[1024],GAME[1024],PREFIX[1024],STATE[1024];static int PORT;static uint32_t APPID;static uint64_t STEAMID;
static atomic_int CANCEL;
/* ---------- stubs ---------- */
static struct {int event,result,error;} DIAG[4096];static int ndiag;
void diag_emit(diag_event e,int result,int error){if(ndiag<4096)DIAG[ndiag++]=(typeof(DIAG[0])){(int)e,result,error};}
int np_random(unsigned char *b,size_t n){static unsigned x=12345;for(size_t i=0;i<n;++i){x=x*1103515245u+12345u;b[i]=(unsigned char)(x>>16);}return 0;}
static char FAULT_STEP[96];static int FAULT_MODE,FAULT_HITS;
int steam_cloud_test_fault(const char *step){if(FAULT_STEP[0]&&!strcmp(step,FAULT_STEP)){++FAULT_HITS;if(FAULT_MODE==2){fflush(stdout);_exit(77);}if(FAULT_MODE!=3)FAULT_STEP[0]=0;return 1;}return 0;}
/* CM adapter boundary (steam_cloud_rpc_cm / _native). */
static int CM_CALLS,CM_FORGETS;static unsigned CM_KIND,CM_TIMEOUT;static char CM_METHOD[96];static unsigned char CM_REPLY[8]={8,42};
int steam_cm_request(SteamCM *cm,unsigned kind,SteamSlice body,const char *method,unsigned timeout,SteamSlice *reply,int *result){(void)cm;(void)body;++CM_CALLS;CM_KIND=kind;CM_TIMEOUT=timeout;snprintf(CM_METHOD,sizeof(CM_METHOD),"%s",method?method:"");*reply=(SteamSlice){CM_REPLY,2};*result=1;return 0;}
void steam_cm_forget_reply(SteamCM *cm){(void)cm;++CM_FORGETS;}

/* ---------- JSON helpers ---------- */
static void jstr(const char *s){putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');}

/* ---------- persisted fake Cloud ---------- */
typedef struct {char name[1100];int state,reupload;uint64_t time;unsigned char *data;size_t size;} CFile;
static CFile F[512];static int NF;static uint64_t CHANGE;
static unsigned char *slurp(const char *path,size_t *n){FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long m=ftell(f);fseek(f,0,SEEK_SET);unsigned char *b=malloc((size_t)m+1);if(m&&fread(b,1,(size_t)m,f)!=(size_t)m){free(b);fclose(f);return NULL;}fclose(f);*n=(size_t)m;return b;}
static void spit(const char *path,const void *d,size_t n){FILE *f=fopen(path,"wb");if(!f){perror(path);exit(3);}if(n)fwrite(d,1,n,f);fclose(f);}
static void load_cloud(void){
 char p[1200];snprintf(p,sizeof(p),"%s/change.txt",CS);size_t n;unsigned char *c=slurp(p,&n);CHANGE=c?strtoull((char *)c,NULL,10):100;free(c);
 snprintf(p,sizeof(p),"%s/index.txt",CS);FILE *f=fopen(p,"r");NF=0;if(!f)return;char line[1400];
 while(fgets(line,sizeof(line),f)&&NF<512){line[strcspn(line,"\n")]=0;if(!*line)continue;CFile *e=&F[NF];char *t1=strchr(line,'\t'),*t2=t1?strchr(t1+1,'\t'):NULL,*t3=t2?strchr(t2+1,'\t'):NULL;if(!t3)exit(4);
  *t1=*t2=*t3=0;e->state=atoi(line);e->time=strtoull(t1+1,NULL,10);e->reupload=atoi(t2+1);snprintf(e->name,sizeof(e->name),"%s",t3+1);
  snprintf(p,sizeof(p),"%s/blob-%d",CS,NF);e->data=slurp(p,&e->size);if(!e->data){e->data=malloc(1);e->size=0;}++NF;}
 fclose(f);
}
static void save_cloud(void){
 char p[1200];snprintf(p,sizeof(p),"%s/change.txt",CS);char num[32];int k=snprintf(num,sizeof(num),"%llu\n",(unsigned long long)CHANGE);spit(p,num,(size_t)k);
 snprintf(p,sizeof(p),"%s/index.txt",CS);FILE *f=fopen(p,"w");for(int i=0;i<NF;++i){fprintf(f,"%d\t%llu\t%d\t%s\n",F[i].state,(unsigned long long)F[i].time,F[i].reupload,F[i].name);char b[1200];snprintf(b,sizeof(b),"%s/blob-%d",CS,i);spit(b,F[i].data,F[i].size);}fclose(f);
}
static int find_file(const char *name){for(int i=0;i<NF;++i)if(!strcasecmp(F[i].name,name))return i;return -1;}

/* ---------- fake Cloud service ---------- */
static struct {int host_header,cancel_on_progress,cancel_on_http,delta,missing_sha,dup,bad_prefix,encrypted,explicit_delete,wrong_sha,encrypt_upload,bad_method,commit_false,batch_off,block,explicit_block,refuse_eresult,bump_on_list,pending,zip,post,no_change,
               fuzz_seed,fuzz_on;char refuse[96],fuzz_method[96];} O={.block=4096};
static int LIST_CALLS;static struct {char method[96];int n;} CALLS[32];static int NCALLS;
static void count_call(const char *m){for(int i=0;i<NCALLS;++i)if(!strcmp(CALLS[i].method,m)){++CALLS[i].n;return;}if(NCALLS<32){snprintf(CALLS[NCALLS].method,96,"%s",m);CALLS[NCALLS++].n=1;}}
static unsigned char *REPLY;static size_t REPLY_SIZE;static int FORGETS;
static uint64_t BATCH=0;static int BATCH_OPEN,BATCH_RESULT;static char UPLOAD_NAME[1100];static uint64_t UPLOAD_TIME,UPLOAD_SIZE;static unsigned char UPLOAD_SHA[20];static unsigned UPLOAD_ID;static int ZIP_COUNTER;
static void set_reply(SteamWriter *w){free(REPLY);REPLY=malloc(w->size+1);memcpy(REPLY,w->data,w->size);REPLY_SIZE=w->size;}
static uint32_t crc32b(const unsigned char *p,size_t n){uint32_t c=~0u;for(size_t i=0;i<n;++i){c^=p[i];for(int k=0;k<8;++k)c=(c>>1)^((c&1)?0xedb88320u:0);}return ~c;}
static void le16(unsigned char *p,unsigned v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);}
static void le32(unsigned char *p,uint32_t v){for(int i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
/* Stored-method single-entry ZIP (the deflate path is covered with a Python-made archive). */
static unsigned char *zip_stored(const unsigned char *d,size_t n,size_t *out){
 const char *name="data";size_t nl=4,total=30+nl+n+46+nl+22;unsigned char *z=calloc(1,total);uint32_t crc=crc32b(d,n);unsigned char *p=z;
 le32(p,0x04034b50);le16(p+4,20);le16(p+8,0);le32(p+14,crc);le32(p+18,(uint32_t)n);le32(p+22,(uint32_t)n);le16(p+26,(unsigned)nl);memcpy(p+30,name,nl);memcpy(p+30+nl,d,n);p+=30+nl+n;
 unsigned char *cd=p;le32(p,0x02014b50);le16(p+4,20);le16(p+6,20);le32(p+16,crc);le32(p+20,(uint32_t)n);le32(p+24,(uint32_t)n);le16(p+28,(unsigned)nl);le32(p+42,0);memcpy(p+46,name,nl);p+=46+nl;
 le32(p,0x06054b50);le16(p+8,1);le16(p+10,1);le32(p+12,(uint32_t)(p-cd));le32(p+16,(uint32_t)(cd-z));*out=total;return z;
}
static void encode_list(SteamWriter *w){
 char prefixes[512][1100];int np=0;sw_var(w,1,CHANGE);if(O.delta)sw_var(w,3,1);
 for(int i=0;i<NF;++i){const CFile *e=&F[i];unsigned char sub[2048];SteamWriter s;sw_init(&s,sub,sizeof(sub));const char *slash=e->name[0]=='%'?strrchr(e->name,'/'):NULL;int pi=-1;
  if(slash){size_t pl=(size_t)(slash-e->name)+1;for(int k=0;k<np;++k)if(strlen(prefixes[k])==pl&&!strncmp(prefixes[k],e->name,pl))pi=k;if(pi<0){memcpy(prefixes[np],e->name,pl);prefixes[np][pl]=0;pi=np++;}sw_string(&s,1,slash+1);}
  else sw_string(&s,1,e->name);
  unsigned char h[20];mbedtls_sha1(e->data,e->size,h);if(O.wrong_sha==1)h[0]^=1;if(!(O.missing_sha&&i==0))sw_bytes(&s,2,h,20);sw_var(&s,3,e->time);sw_var(&s,4,e->size);if(e->state)sw_var(&s,5,(uint64_t)e->state);
  sw_var(&s,6,1);if(pi>=0)sw_var(&s,7,O.bad_prefix?999:(uint64_t)pi);if(e->reupload)sw_var(&s,9,1);sw_bytes(w,2,sub,s.size);if(O.dup&&i==0)sw_bytes(w,2,sub,s.size);}
 for(int k=0;k<np;++k)sw_string(w,4,prefixes[k]);sw_string(w,5,"OTHER-PC");
}
static int field_str(SteamSlice in,unsigned f,char *out,size_t cap){out[0]=0;return sr_string(in,f,out,cap);}
static void add_header(SteamWriter *w,unsigned field,const char *name,const char *value){unsigned char hdr[256];SteamWriter hw;sw_init(&hw,hdr,sizeof(hdr));sw_string(&hw,1,name);sw_string(&hw,2,value);sw_bytes(w,field,hdr,hw.size);}
/* Framing headers as Steam's S3 tickets carry them (host_header 1), or a ticket naming another host (2). */
static void framing_headers(SteamWriter *w,unsigned field,uint64_t length,int upload){
 if(!O.host_header)return;add_header(w,field,"Host",O.host_header==2?"evil.test":"CLOUD.test");
 if(upload){char n[24];snprintf(n,sizeof(n),"%llu",(unsigned long long)length);add_header(w,field,"Content-Length",n);add_header(w,field,"Expect","100-continue");}
 else add_header(w,field,"Connection","close");}
static int fake_call(void *ctx,const char *method,SteamSlice req,SteamSlice *reply,int *eresult){
 (void)ctx;count_call(method);if(!sr_valid(req)){fprintf(stderr,"invalid request %s\n",method);exit(5);}
 static unsigned char out[1<<20];SteamWriter w;sw_init(&w,out,sizeof(out));*eresult=1;uint64_t v=0;
 if(O.refuse[0]&&!strcmp(O.refuse,method)){*eresult=O.refuse_eresult?O.refuse_eresult:15;O.refuse[0]=0;*reply=(SteamSlice){out,0};return 0;}
 if(sr_u64(req,1,&v)!=1){fprintf(stderr,"no appid %s\n",method);exit(5);}
 if(!strcmp(method,"Cloud.GetAppFileChangelist#1")){if(v!=APPID)exit(6);uint64_t synced=1;if(sr_u64(req,2,&synced)!=1||synced)exit(6);
  if(O.bump_on_list&&++LIST_CALLS==O.bump_on_list)++CHANGE;encode_list(&w);}
 else if(!strcmp(method,"Cloud.ClientFileDownload#1")){char name[1100];uint64_t realm=0;if(field_str(req,2,name,sizeof(name))!=1||sr_u64(req,3,&realm)!=1||realm!=1)exit(6);int i=find_file(name);if(i<0||F[i].state){*eresult=9;*reply=(SteamSlice){out,0};return 0;}
  const CFile *e=&F[i];unsigned id=(unsigned)i;char path[64],blob[1200];snprintf(path,sizeof(path),"/dl/%u",id);snprintf(blob,sizeof(blob),"%s/blob-dl-%u",SRV,id);
  unsigned char h[20];mbedtls_sha1(e->data,e->size,h);if(O.wrong_sha==2)h[0]^=1;size_t wire=e->size;
  char zp[1200];snprintf(zp,sizeof(zp),"%s/zip-%d",CS,i);size_t zn=0;unsigned char *zipped=slurp(zp,&zn); /* Python-made deflate archive */
  if(!zipped&&O.zip){zipped=zip_stored(e->data,e->size,&zn);}
  if(zipped){spit(blob,zipped,zn);wire=zn;free(zipped);++ZIP_COUNTER;}else spit(blob,e->data,e->size);
  sw_var(&w,1,APPID);sw_var(&w,2,wire);sw_var(&w,3,e->size);sw_bytes(&w,4,h,20);sw_var(&w,5,e->time);if(O.explicit_delete)sw_var(&w,6,1);sw_string(&w,7,"cloud.test");sw_string(&w,8,path);sw_var(&w,9,0);
  unsigned char hdr[128];SteamWriter hw;sw_init(&hw,hdr,sizeof(hdr));sw_string(&hw,1,"x-test-auth");char tok[32];snprintf(tok,sizeof(tok),"tok-dl-%u",id);sw_string(&hw,2,tok);sw_bytes(&w,10,hdr,hw.size);framing_headers(&w,10,0,0);
  if(O.encrypted)sw_var(&w,11,1);}
 else if(!strcmp(method,"Cloud.BeginAppUploadBatch#1")){char m[64];if(field_str(req,2,m,sizeof(m))!=1||strcmp(m,STEAM_CLOUD_MACHINE))exit(7);uint64_t client=0;if(sr_u64(req,5,&client)!=1||!client)exit(7);
  BATCH=900+CHANGE;BATCH_OPEN=1;sw_var(&w,1,BATCH);sw_var(&w,4,O.no_change?0:CHANGE+1+(uint64_t)O.batch_off);}
 else if(!strcmp(method,"Cloud.ClientBeginFileUpload#1")){uint64_t fs=0,raw=0,t=0,batch=0,enc=1;SteamSlice sha;char name[1100];
  if(sr_u64(req,2,&fs)!=1||sr_u64(req,3,&raw)!=1||fs!=raw||sr_slice(req,4,&sha)!=1||sha.size!=20||sr_u64(req,5,&t)!=1||field_str(req,6,name,sizeof(name))!=1||sr_u64(req,10,&enc)!=1||enc||sr_u64(req,13,&batch)!=1||batch!=BATCH||!BATCH_OPEN)exit(8);
  snprintf(UPLOAD_NAME,sizeof(UPLOAD_NAME),"%s",name);UPLOAD_TIME=t;UPLOAD_SIZE=raw;memcpy(UPLOAD_SHA,sha.data,20);++UPLOAD_ID;
  if(O.encrypt_upload)sw_var(&w,1,1);
  unsigned blk=O.block?(unsigned)O.block:4096;unsigned k=0;
  for(uint64_t off=0;off<raw||(!raw&&!k);off+=blk,++k){uint64_t len=raw-off<blk?raw-off:blk;unsigned char b[512];SteamWriter bw;sw_init(&bw,b,sizeof(b));char p[64],tok[32];snprintf(p,sizeof(p),"/up/%u/%u",UPLOAD_ID,k);snprintf(tok,sizeof(tok),"tok-up-%u",UPLOAD_ID);
   sw_string(&bw,1,"cloud.test");sw_string(&bw,2,p);sw_var(&bw,3,0);sw_var(&bw,4,O.bad_method?1:O.post?3:4);unsigned char hdr[128];SteamWriter hw;sw_init(&hw,hdr,sizeof(hdr));sw_string(&hw,1,"x-test-auth");sw_string(&hw,2,tok);sw_bytes(&bw,5,hdr,hw.size);framing_headers(&bw,5,len,1);
   sw_var(&bw,6,off);sw_var(&bw,7,O.bad_method==2?len+raw+1:len);sw_bytes(&w,2,b,bw.size);if(!raw)break;}
  if(O.explicit_block){unsigned char b[512];SteamWriter bw;sw_init(&bw,b,sizeof(b));char p[64],tok[32];snprintf(p,sizeof(p),"/up/%u/commit",UPLOAD_ID);snprintf(tok,sizeof(tok),"tok-up-%u",UPLOAD_ID);
   sw_string(&bw,1,"cloud.test");sw_string(&bw,2,p);sw_var(&bw,4,4);unsigned char hdr[128];SteamWriter hw;sw_init(&hw,hdr,sizeof(hdr));sw_string(&hw,1,"x-test-auth");sw_string(&hw,2,tok);sw_bytes(&bw,5,hdr,hw.size);framing_headers(&bw,5,9,1);sw_bytes(&bw,8,"BLOCKLIST",9);sw_bytes(&w,2,b,bw.size);}}
 else if(!strcmp(method,"Cloud.ClientCommitFileUpload#1")){uint64_t ok=0;SteamSlice sha;char name[1100];if(sr_u64(req,1,&ok)!=1||sr_u64(req,2,&v)!=1||sr_slice(req,3,&sha)!=1||field_str(req,4,name,sizeof(name))!=1||strcmp(name,UPLOAD_NAME))exit(9);
  int committed=0;if(ok&&!O.commit_false){size_t total=0;unsigned char *data=malloc(UPLOAD_SIZE+1);for(unsigned k=0;total<UPLOAD_SIZE;++k){char p[1200];snprintf(p,sizeof(p),"%s/up-%u-%u",SRV,UPLOAD_ID,k);size_t n;unsigned char *b=slurp(p,&n);if(!b)break;if(total+n>UPLOAD_SIZE){free(b);break;}memcpy(data+total,b,n);total+=n;free(b);}
   unsigned char h[20];mbedtls_sha1(data,total,h);if(total==UPLOAD_SIZE&&!memcmp(h,UPLOAD_SHA,20)&&!memcmp(h,sha.data,20)){int i=find_file(name);if(i<0){i=NF++;snprintf(F[i].name,sizeof(F[i].name),"%s",name);}else free(F[i].data);F[i].data=data;F[i].size=total;F[i].time=UPLOAD_TIME;F[i].state=0;F[i].reupload=0;committed=1;save_cloud();}else free(data);}
  sw_var(&w,1,committed);}
 else if(!strcmp(method,"Cloud.ClientDeleteFile#1")){char name[1100];uint64_t ex=0,batch=0;if(field_str(req,2,name,sizeof(name))!=1||sr_u64(req,3,&ex)!=1||!ex||sr_u64(req,4,&batch)!=1||batch!=BATCH)exit(10);int i=find_file(name);if(i>=0){F[i].state=2;save_cloud();}}
 else if(!strcmp(method,"Cloud.CompleteAppUploadBatchBlocking#1")){uint64_t batch=0,er=0;if(sr_u64(req,2,&batch)!=1||batch!=BATCH||sr_u64(req,3,&er)!=1)exit(11);BATCH_OPEN=0;BATCH_RESULT=(int)er;if(er==1){++CHANGE;save_cloud();}}
 else if(!strcmp(method,"Cloud.SignalAppLaunchIntent#1")){uint64_t client=0;char m[64];if(sr_u64(req,2,&client)!=1||!client||field_str(req,3,m,sizeof(m))!=1)exit(12);
  for(int i=0;i<O.pending;++i){unsigned char b[32];SteamWriter bw;sw_init(&bw,b,sizeof(b));sw_var(&bw,1,(uint64_t)(1+i%4));sw_string(&bw,2,"OTHER-PC");sw_bytes(&w,1,b,bw.size);}}
 else{fprintf(stderr,"unknown method %s\n",method);exit(13);}
 if(w.error)exit(14);
 if(O.fuzz_on&&!strcmp(O.fuzz_method,method)&&w.size){unsigned x=(unsigned)O.fuzz_seed++*2654435761u+1;int flips=1+(int)(x%4);for(int i=0;i<flips;++i){x=x*1103515245u+12345u;out[(x>>8)%w.size]^=(unsigned char)(1u<<(x%8));}x=x*1103515245u+12345u;if(x%3==0)w.size=(x>>4)%w.size;}
 set_reply(&w);*reply=(SteamSlice){REPLY,REPLY_SIZE};return 0;
}
static void fake_forget(void *ctx){(void)ctx;++FORGETS;if(REPLY){memset(REPLY,0,REPLY_SIZE);}}

/* ---------- plain HTTP/1.1 client to the Python fake storage ---------- */
static int HTTP_REQUESTS,HTTP_BAD_HOST,HTTP_FRAMING;
static int send_all(int fd,const void *b,size_t n){const unsigned char *p=b;while(n){ssize_t w=send(fd,p,n,0);if(w<=0)return -1;p+=w;n-=(size_t)w;}return 0;}
static int http_send(void *ctx,const SteamCloudHttpRequest *q,int *status){
 (void)ctx;++HTTP_REQUESTS;if(O.cancel_on_http&&HTTP_REQUESTS==O.cancel_on_http)atomic_store(&CANCEL,1); /* the player cancels while this transfer runs */
 if(strcmp(q->host,"cloud.test")){++HTTP_BAD_HOST;return STEAM_IO_DNS;}
 /* Same contract as the production transport (download_cloud_http_send): it writes the framing
  * headers itself and refuses a request that names them again. */
 for(unsigned i=0;i<q->header_count;++i){const char *n=q->headers[i].name;
  if(!strcasecmp(n,"Host")||!strcasecmp(n,"Content-Length")||!strcasecmp(n,"Connection")||!strcasecmp(n,"Transfer-Encoding")||!strcasecmp(n,"Expect")){++HTTP_FRAMING;return STEAM_IO_PROTOCOL;}}
 int fd=socket(AF_INET,SOCK_STREAM,0);struct sockaddr_in a={0};a.sin_family=AF_INET;a.sin_port=htons((uint16_t)PORT);a.sin_addr.s_addr=htonl(0x7f000001);struct timeval tv={5,0};setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
 if(connect(fd,(struct sockaddr *)&a,sizeof(a))){close(fd);return STEAM_IO_ERROR;}
 char head[8192];int n=snprintf(head,sizeof(head),"%s %s HTTP/1.1\r\nHost: %s\r\nContent-Length: %llu\r\nConnection: close\r\n",q->method==1?"GET":q->method==3?"POST":"PUT",q->path,q->host,(unsigned long long)q->body_size);
 for(unsigned i=0;i<q->header_count;++i)n+=snprintf(head+n,sizeof(head)-(size_t)n,"%s: %s\r\n",q->headers[i].name,q->headers[i].value);n+=snprintf(head+n,sizeof(head)-(size_t)n,"\r\n");
 int rc=send_all(fd,head,(size_t)n)?STEAM_IO_ERROR:0;unsigned char buf[16384];
 for(uint64_t off=0;!rc&&off<q->body_size;){size_t k=q->body_size-off<sizeof(buf)?(size_t)(q->body_size-off):sizeof(buf);rc=q->body(q->body_ctx,off,buf,k);if(!rc&&send_all(fd,buf,k))rc=STEAM_IO_ERROR;off+=k;}
 if(rc){close(fd);return rc;}
 /* response: headers then Content-Length body */
 char resp[8192];size_t got=0;char *end=NULL;while(!end){if(got>=sizeof(resp)-1){close(fd);return STEAM_IO_PROTOCOL;}ssize_t r=recv(fd,resp+got,sizeof(resp)-1-got,0);if(r<=0){close(fd);return STEAM_IO_ERROR;}got+=(size_t)r;resp[got]=0;end=strstr(resp,"\r\n\r\n");}
 int code=0;if(sscanf(resp,"HTTP/1.%*d %d",&code)!=1){close(fd);return STEAM_IO_PROTOCOL;}char *cl=strcasestr(resp,"\r\ncontent-length:");if(!cl||cl>end){close(fd);return STEAM_IO_PROTOCOL;}
 unsigned long long length=strtoull(cl+17,NULL,10);if(length>q->response_limit){close(fd);return STEAM_IO_LIMIT;}size_t have=got-(size_t)(end+4-resp);unsigned long long done=0;
 if(have){if(have>length)have=(size_t)length;if(q->sink&&(rc=q->sink(q->sink_ctx,(unsigned char *)end+4,have))){close(fd);return rc;}done=have;}
 while(done<length){ssize_t r=recv(fd,buf,sizeof(buf),0);if(r<=0){close(fd);return STEAM_IO_ERROR;}size_t k=(size_t)r;if(done+k>length)k=(size_t)(length-done);if(q->sink&&(rc=q->sink(q->sink_ctx,buf,k))){close(fd);return rc;}done+=k;}
 close(fd);*status=code;return 0;
}

/* ---------- commands ---------- */
static SteamAppInstallInfo INFO;static SteamCloudPlan *PLAN;static uint64_t PROGRESS_DONE,PROGRESS_TOTAL;static int PROGRESS_CALLS;
static void progress(void *ctx,uint64_t done,uint64_t total){(void)ctx;++PROGRESS_CALLS;PROGRESS_DONE=done;PROGRESS_TOTAL=total;if(O.cancel_on_progress&&done)atomic_store(&CANCEL,1);}
static SteamCloudIo io(void){SteamCloudIo x={{fake_call,fake_forget,NULL},{http_send,NULL},&CANCEL,progress,NULL};return x;}
static SteamCloudLocation location(void){SteamCloudLocation l={APPID,STEAMID,GAME,PREFIX,STATE};return l;}
static void print_plan(int rc,int failure){
 printf("{\"cmd\":\"check\",\"rc\":%d,\"failure\":%d",rc,failure);if(!PLAN){printf("}\n");return;}SteamCloudSummary s;steam_cloud_plan_summary(PLAN,&s);
 printf(",\"status\":%d,\"change\":%llu,\"first_overwrite\":%d,\"needs_account\":%d,\"downloads\":%u,\"uploads\":%u,\"conflicts\":%u,\"unchanged\":%u,\"unavailable\":%u,\"unmapped\":%u,\"local_files\":%u,\"remote_files\":%u,\"local_bytes\":%llu,\"remote_bytes\":%llu,\"local_latest\":%llu,\"remote_latest\":%llu,\"items\":[",
  s.status,(unsigned long long)s.change_number,s.first_overwrite,s.needs_account,s.downloads,s.uploads,s.conflicts,s.unchanged,s.unavailable,s.unmapped,s.local_files,s.remote_files,(unsigned long long)s.local_bytes,(unsigned long long)s.remote_bytes,(unsigned long long)s.local_latest,(unsigned long long)s.remote_latest);
 for(size_t i=0;i<steam_cloud_plan_count(PLAN);++i){SteamCloudItem it;if(steam_cloud_plan_item(PLAN,i,&it))exit(15);printf("%s{\"name\":",i?",":"");jstr(it.name);printf(",\"action\":%d,\"local\":%d,\"remote\":%d}",it.action,it.local_present,it.remote_present);}
 printf("]}\n");
}
static void fuzz(int seed,int n,const char *method,int do_apply){
 O.fuzz_on=1;O.fuzz_seed=seed;snprintf(O.fuzz_method,sizeof(O.fuzz_method),"%s",method);int ok=0,failed=0;
 for(int i=0;i<n;++i){steam_cloud_plan_free(PLAN);PLAN=NULL;int f=0;SteamCloudIo x=io();SteamCloudLocation l=location();
  if(do_apply){O.fuzz_on=0;int rc=steam_cloud_check(&l,&INFO,&x,&PLAN,&f);O.fuzz_on=1;if(rc||!PLAN)continue;steam_cloud_resolve(PLAN,STEAM_CLOUD_KEEP_CLOUD,1);SteamCloudOutcome o;rc=steam_cloud_apply(PLAN,&l,&x,&o);if(rc)++failed;else ++ok;}
  else{int rc=steam_cloud_check(&l,&INFO,&x,&PLAN,&f);if(rc)++failed;else ++ok;}}
 O.fuzz_on=0;steam_cloud_plan_free(PLAN);PLAN=NULL;MemoryStats m;memory_stats(&m);printf("{\"cmd\":\"fuzz\",\"ok\":%d,\"failed\":%d,\"memory\":%llu}\n",ok,failed,(unsigned long long)m.current);
}
int main(int argc,char **argv){
 if(argc<5)return 2;snprintf(WORK,sizeof(WORK),"%s",argv[1]);PORT=atoi(argv[2]);APPID=(uint32_t)strtoul(argv[3],NULL,10);STEAMID=strtoull(argv[4],NULL,10);
 snprintf(SRV,sizeof(SRV),"%s/srv",WORK);snprintf(CS,sizeof(CS),"%s/cloudstate",WORK);snprintf(GAME,sizeof(GAME),"%s/game",WORK);snprintf(PREFIX,sizeof(PREFIX),"%s/prefix",WORK);snprintf(STATE,sizeof(STATE),"%s/state/cloud/%u",WORK,APPID);
 mkdir(SRV,0700);mkdir(CS,0700);load_cloud();INFO.appid=APPID;
 char line[8192];setvbuf(stdout,NULL,_IOLBF,0);
 while(fgets(line,sizeof(line),stdin)){line[strcspn(line,"\n")]=0;char *arg[8]={0};int na=0;char *p=line;while(p&&na<8){arg[na++]=p;p=strchr(p,'\t');if(p)*p++=0;}
  const char *c=arg[0];if(!c||!*c)continue;
  if(!strcmp(c,"ufs")){INFO.has_cloud=1;INFO.cloud_quota=strtoull(arg[1],NULL,10);INFO.cloud_max_files=(uint32_t)atoi(arg[2]);printf("{\"cmd\":\"ufs\"}\n");}
  else if(!strcmp(c,"nocloud")){INFO.has_cloud=0;printf("{\"cmd\":\"nocloud\"}\n");}
  else if(!strcmp(c,"rule")){SteamCloudRule *r=&INFO.cloud[INFO.cloud_count++];snprintf(r->root,sizeof(r->root),"%s",arg[1]);snprintf(r->path,sizeof(r->path),"%s",arg[2]);snprintf(r->pattern,sizeof(r->pattern),"%s",arg[3]);r->recursive=(uint8_t)atoi(arg[4]);r->os_windows=(uint8_t)atoi(arg[5]);r->os_other=(uint8_t)atoi(arg[6]);printf("{\"cmd\":\"rule\"}\n");}
  else if(!strcmp(c,"check")){steam_cloud_plan_free(PLAN);PLAN=NULL;int f=-1;SteamCloudIo x=io();SteamCloudLocation l=location();int rc=steam_cloud_check(&l,&INFO,&x,&PLAN,&f);print_plan(rc,f);}
  else if(!strcmp(c,"resolve")){int rc=steam_cloud_resolve(PLAN,atoi(arg[1]),atoi(arg[2]));printf("{\"cmd\":\"resolve\",\"rc\":%d}\n",rc);}
  else if(!strcmp(c,"apply")){SteamCloudOutcome o;memset(&o,0xa5,sizeof(o));SteamCloudIo x=io();SteamCloudLocation l=location();if(arg[1]&&!strcmp(arg[1],"other-account"))l.steamid^=1;int rc=steam_cloud_apply(PLAN,&l,&x,&o);
   printf("{\"cmd\":\"apply\",\"rc\":%d,\"failure\":%d,\"eresult\":%d,\"downloaded\":%u,\"uploaded\":%u,\"removed_local\":%u,\"removed_remote\":%u,\"backed_up\":%u,\"change\":%llu,\"batch_result\":%d,\"progress_done\":%llu,\"progress_total\":%llu}\n",
    rc,o.failure,o.eresult,o.downloaded,o.uploaded,o.removed_local,o.removed_remote,o.backed_up,(unsigned long long)o.change_number,BATCH_RESULT,(unsigned long long)PROGRESS_DONE,(unsigned long long)PROGRESS_TOTAL);BATCH_RESULT=0;}
  else if(!strcmp(c,"intent")){uint32_t pending=9,mask=9;SteamCloudIo x=io();SteamCloudLocation l=location();int rc=steam_cloud_launch_intent(&l,&x,&pending,&mask);printf("{\"cmd\":\"intent\",\"rc\":%d,\"pending\":%u,\"mask\":%u}\n",rc,pending,mask);}
  else if(!strcmp(c,"opt")){const char *k=arg[1];int v=arg[2]?atoi(arg[2]):1;
   if(!strcmp(k,"refuse")){snprintf(O.refuse,sizeof(O.refuse),"%s",arg[2]);O.refuse_eresult=arg[3]?atoi(arg[3]):15;}
#define OPT(n) else if(!strcmp(k,#n))O.n=v;
   OPT(host_header)OPT(cancel_on_progress)OPT(cancel_on_http)OPT(delta)OPT(missing_sha)OPT(dup)OPT(bad_prefix)OPT(encrypted)OPT(explicit_delete)OPT(wrong_sha)OPT(encrypt_upload)OPT(bad_method)OPT(commit_false)OPT(batch_off)OPT(block)OPT(explicit_block)OPT(bump_on_list)OPT(pending)OPT(zip)OPT(post)OPT(no_change)
   else{fprintf(stderr,"bad opt %s\n",k);return 16;}
   if(!strcmp(k,"bump_on_list"))LIST_CALLS=0;printf("{\"cmd\":\"opt\"}\n");}
  else if(!strcmp(c,"fault")){snprintf(FAULT_STEP,sizeof(FAULT_STEP),"%s",arg[1]);FAULT_MODE=arg[2]&&!strcmp(arg[2],"exit")?2:arg[2]&&!strcmp(arg[2],"always")?3:1;printf("{\"cmd\":\"fault\"}\n");}
  else if(!strcmp(c,"httpfault")){char path[1200];snprintf(path,sizeof(path),"%s/fault",SRV);FILE *f=fopen(path,"a");fprintf(f,"%s\n",arg[1]);fclose(f);printf("{\"cmd\":\"httpfault\"}\n");}
  else if(!strcmp(c,"write")){char path[1200];snprintf(path,sizeof(path),"%s/%s",WORK,arg[1]);spit(path,arg[2],strlen(arg[2]));printf("{\"cmd\":\"write\"}\n");}
  else if(!strcmp(c,"remove")){char path[1200];snprintf(path,sizeof(path),"%s/%s",WORK,arg[1]);int rc=unlink(path);printf("{\"cmd\":\"remove\",\"rc\":%d}\n",rc);}
  else if(!strcmp(c,"cancel")){atomic_store(&CANCEL,atoi(arg[1]));printf("{\"cmd\":\"cancel\"}\n");}
  else if(!strcmp(c,"glob")){printf("{\"cmd\":\"glob\",\"match\":%d}\n",steam_cloud_glob(arg[1],arg[2]?arg[2]:""));}
  else if(!strcmp(c,"norm")){char out[1100];int rc=steam_cloud_normalize(arg[1]?arg[1]:"",out,sizeof(out));printf("{\"cmd\":\"norm\",\"rc\":%d,\"out\":",rc);jstr(rc?"":out);printf("}\n");}
  else if(!strcmp(c,"fuzz"))fuzz(atoi(arg[1]),atoi(arg[2]),arg[3],arg[4]&&atoi(arg[4]));
  else if(!strcmp(c,"messages")){int ok=1;for(int i=0;i<STEAM_CLOUD_E_COUNT;++i){const char *m=steam_cloud_failure_message(i);if(!m||!*m||strstr(m,"Nieznany"))ok=0;}for(int s=0;s<=STEAM_CLOUD_NEEDS_ACCOUNT;++s)if(strstr(steam_cloud_status_message(s),"Nieznany"))ok=0;
   printf("{\"cmd\":\"messages\",\"ok\":%d,\"unknown\":",ok);jstr(steam_cloud_failure_message(999));printf(",\"sample\":");jstr(steam_cloud_failure_message(STEAM_CLOUD_E_CHANGED));printf("}\n");}
  else if(!strcmp(c,"adapter")){SteamCloudRpc r;steam_cloud_rpc_cm(&r,(SteamCM *)(void *)&CM_CALLS);SteamSlice reply;int er=0;unsigned char body[2]={8,1};int rc=r.call(r.ctx,"Cloud.X#1",(SteamSlice){body,2},&reply,&er);r.forget(r.ctx);
   SteamNative *s=calloc(1,sizeof(*s));uint64_t id=0;int denied=steam_cloud_rpc_native(&r,s,&id);s->status.state=3;s->logged_on=1;s->cm=(SteamCM *)(void *)&CM_CALLS;s->steamid=STEAMID;int allowed=steam_cloud_rpc_native(&r,s,&id);free(s);
   printf("{\"cmd\":\"adapter\",\"rc\":%d,\"eresult\":%d,\"kind\":%u,\"timeout\":%u,\"method\":",rc,er,CM_KIND,CM_TIMEOUT);jstr(CM_METHOD);printf(",\"reply\":%zu,\"forgets\":%d,\"denied\":%d,\"allowed\":%d,\"steamid_ok\":%d}\n",reply.size,CM_FORGETS,denied,allowed,id==STEAMID);}
  else if(!strcmp(c,"end"))break;
  else{fprintf(stderr,"unknown command %s\n",c);return 17;}
 }
 steam_cloud_plan_free(PLAN);free(REPLY);for(int i=0;i<NF;++i)free(F[i].data);MemoryStats m;memory_stats(&m);
 printf("{\"cmd\":\"end\",\"memory\":%llu,\"forgets\":%d,\"http\":%d,\"framing\":%d,\"bad_host\":%d,\"zip\":%d,\"progress_calls\":%d,\"fault_hits\":%d,\"calls\":{",(unsigned long long)m.current,FORGETS,HTTP_REQUESTS,HTTP_FRAMING,HTTP_BAD_HOST,ZIP_COUNTER,PROGRESS_CALLS,FAULT_HITS);
 for(int i=0;i<NCALLS;++i){printf("%s",i?",":"");jstr(CALLS[i].method);printf(":%d",CALLS[i].n);}printf("},\"diag\":[");
 for(int i=0;i<ndiag;++i)printf("%s[%d,%d,%d]",i?",":"",DIAG[i].event,DIAG[i].result,DIAG[i].error);printf("]}\n");return 0;
}
