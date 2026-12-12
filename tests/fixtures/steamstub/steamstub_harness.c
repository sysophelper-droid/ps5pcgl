/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for src/steamstub.c (tests/test_steamstub.py; ASan/UBSan, -DSTEAMSTUB_TEST). */
#include "diagnostics.h"
#include "memory_budget.h"
#include "steamstub.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int events[64][2];static _Atomic unsigned event_count; /* atomic: the concurrent command emits from threads */
void diag_emit(diag_event event,int result,int error){
 if(event!=DIAG_STEAMSTUB_STAGE)abort();
 unsigned i=atomic_fetch_add(&event_count,1);
 if(i<64){events[i][0]=result;events[i][1]=error;}
}
static void json_string(const char *s){
 putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');
}
static void print_info(const SteamStubInfo *s){
 char text[128];if(steamstub_describe(s,text,sizeof(text)))text[0]=0;
 printf("\"variant\":%u,\"arch\":%u,\"has_bind\":%u,\"via_tls\":%u,\"encrypted\":%u,\"unwrap_supported\":%u,\"reason\":%u,"
  "\"app_id\":%u,\"flags\":%u,\"stub_rva\":%u,\"header_rva\":%u,\"header_size\":%u,\"oep_rva\":%u,\"code_rva\":%u,\"code_size\":%llu,"
  "\"tls_array_rva\":%u,\"oep_ambiguous\":%u,\"text\":",
  s->variant,s->arch,s->has_bind,s->via_tls,s->encrypted,s->unwrap_supported,s->reason,s->app_id,s->flags,s->stub_rva,
  s->header_rva,s->header_size,s->oep_rva,s->code_rva,(unsigned long long)s->code_size,s->tls_array_rva,s->oep_ambiguous);
 json_string(text);printf(",\"name\":");json_string(steamstub_variant_name(s->variant));
 printf(",\"reason_text\":");json_string(steamstub_reason_text(s->reason));
}
static void print_tail(void){
 MemoryStats m;memory_stats(&m);
 printf(",\"memory_current\":%llu,\"memory_peak\":%llu,\"events\":[",(unsigned long long)m.current,(unsigned long long)m.peak);
 for(unsigned i=0;i<event_count&&i<64;++i)printf("%s[%d,%d]",i?",":"",events[i][0],events[i][1]);
 printf("]}\n");
}
static unsigned fail_at,crash_at;
static int fail_hook(unsigned index){return index==fail_at?-1:0;}
static int crash_hook(unsigned index){if(index==crash_at)_exit(42);return 0;}
/* Another process replaces "<destination>.tmp" while this run is still writing it. */
static char swap_path[1200];static unsigned swap_at;
static int swap_hook(unsigned index){
 if(index==swap_at){unlink(swap_path);FILE *f=fopen(swap_path,"wb");if(f){fputs("other writer",f);fclose(f);}}
 return 0;
}
static int unwrap(const char *src,const char *dst,const SteamStubLicence *licence){
 SteamStubResult r;int rc=steamstub_unwrap_file(src,dst,licence,&r);int error=errno;
 printf("{\"rc\":%d,\"errno\":%d,",rc,rc<0?error:0);print_info(&r.info);
 printf(",\"entry_rva\":%u,\"tls_callback_rva\":%u,\"entropy\":%u,\"verify_failure\":%u",r.entry_rva,r.tls_callback_rva,r.entropy_milli,r.verify_failure);
 print_tail();return 0;
}
static void make_licence(SteamStubLicence *l,int argc,char **argv,int first){
 memset(l,0,sizeof(*l));l->appid=(uint32_t)strtoul(argv[first],NULL,10);l->confirmed=(uint8_t)atoi(argv[first+1]);
 for(int i=first+2;i<argc&&l->owned_count<STEAMSTUB_LICENCE_IDS;++i)l->owned[l->owned_count++]=(uint32_t)strtoul(argv[i],NULL,10);
}
static uint64_t rng_state;
static uint32_t rnd(void){rng_state=rng_state*6364136223846793005ull+1442695040888963407ull;return (uint32_t)(rng_state>>33);}
static int fuzz(const char *path,unsigned iterations,unsigned seed){
 FILE *f=fopen(path,"rb");if(!f)return 2;fseek(f,0,SEEK_END);long size=ftell(f);fseek(f,0,SEEK_SET);
 unsigned char *base=malloc((size_t)size);if(!base||fread(base,1,(size_t)size,f)!=(size_t)size){fclose(f);free(base);return 2;}fclose(f);
 rng_state=seed;unsigned parsed=0,stubs=0;
 for(unsigned it=0;it<iterations;++it){
  unsigned char *w=malloc((size_t)size);memcpy(w,base,(size_t)size);size_t n=(size_t)size;
  unsigned kind=rnd()%3;
  if(kind==0)n=rnd()%((size_t)size+1);
  else{unsigned flips=1+rnd()%24;for(unsigned k=0;k<flips;++k){size_t at=kind==1?(size_t)size-1-(rnd()%((size_t)size<0x1400?(size_t)size:0x1400)):rnd()%(size_t)size;w[at]=(unsigned char)rnd();}}
  PeReader r;pe_reader_memory(&r,w,n);PeImage img;SteamStubInfo s;
  if(!pe_parse(&r,&img)){++parsed;if(!steamstub_detect(&r,&img,&s)&&s.variant)++stubs;char t[96];(void)steamstub_describe(&s,t,sizeof(t));}
  free(w);
 }
 free(base);printf("{\"iterations\":%u,\"parsed\":%u,\"stubs\":%u}\n",iterations,parsed,stubs);return 0;
}
static unsigned char *load(const char *path,size_t *size){
 FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);
 unsigned char *p=n>0?malloc((size_t)n):NULL;if(!p||fread(p,1,(size_t)n,f)!=(size_t)n){fclose(f);free(p);return NULL;}
 fclose(f);*size=(size_t)n;return p;
}
static int store(const char *path,const unsigned char *p,size_t n){
 FILE *f=fopen(path,"wb");if(!f)return -1;int rc=fwrite(p,1,n,f)==n?0:-1;if(fclose(f))rc=-1;return rc;
}
static int exists(const char *path){return !access(path,F_OK);}
/* Invariants of one unwrap of a damaged input: no leftover .tmp, memory back to 0, an output
 * only on success, and a published copy that never starts inside .bind any more. */
typedef struct {unsigned runs,rc[6],violations,published_clean;long first_violation;} Tally;
static void check_unwrap(const char *input,const char *output,const SteamStubLicence *l,long tag,Tally *t){
 char tmp[1200];snprintf(tmp,sizeof(tmp),"%s.tmp",output);unlink(output);unlink(tmp);
 event_count=0;SteamStubResult r;int rc=steamstub_unwrap_file(input,output,l,&r);
 MemoryStats m;memory_stats(&m);int bad=m.current!=0||exists(tmp)||rc<-1||rc>4||(rc!=0&&exists(output));
 if(rc==0){
  PeReader pr;PeImage img;SteamStubInfo s;
  if(pe_reader_file(&pr,output)||pe_parse(&pr,&img)||steamstub_detect(&pr,&img,&s)||s.variant!=STEAMSTUB_NONE)bad=1;else ++t->published_clean;
  pe_reader_close(&pr);
 }
 ++t->runs;++t->rc[rc+1];if(bad){if(!t->violations)t->first_violation=tag;++t->violations;}
}
static void print_tally(const Tally *t,unsigned detect_stubs){
 printf("{\"runs\":%u,\"rc\":[%u,%u,%u,%u,%u,%u],\"violations\":%u,\"first_violation\":%ld,\"published_clean\":%u,\"detect_stubs\":%u}\n",
  t->runs,t->rc[0],t->rc[1],t->rc[2],t->rc[3],t->rc[4],t->rc[5],t->violations,t->first_violation,t->published_clean,detect_stubs);
}
static uint32_t get32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static void set32(unsigned char *p,uint32_t v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);p[2]=(unsigned char)(v>>16);p[3]=(unsigned char)(v>>24);}
/* Shrinks section raw sizes to the first n bytes so the truncated file stays a consistent PE
 * (data past the cut becomes unbacked/zero-filled instead of failing pe_parse). */
static void fit_sections(unsigned char *p,size_t n){
 if(n<0x40)return;uint32_t pe=get32(p+0x3c);if((uint64_t)pe+24>n)return;
 uint32_t count=(uint32_t)p[pe+6]|(uint32_t)p[pe+7]<<8,optional=(uint32_t)p[pe+20]|(uint32_t)p[pe+21]<<8;
 for(uint32_t i=0;i<count;++i){
  uint64_t e=(uint64_t)pe+24+optional+40ull*i;if(e+40>n)return;
  uint32_t raw=get32(p+e+16),at=get32(p+e+20);
  if(raw&&(uint64_t)at+raw>n){uint32_t keep=n>at?(uint32_t)(n-at):0;set32(p+e+16,keep);if(!keep)set32(p+e+20,0);}
 }
}
/* truncate <src> <workdir> <step> <appid> <fit>: every prefix length 0, step, 2*step ... size-1, size;
 * fit=1 rewrites the section table to the cut (consistent truncated PE). */
static int truncations(const char *src,const char *dir,unsigned step,uint32_t appid,int fit){
 size_t size;unsigned char *base=load(src,&size);if(!base||!step){free(base);return 2;}
 char in[1024],out[1024];snprintf(in,sizeof(in),"%s/t.exe",dir);snprintf(out,sizeof(out),"%s/t.out.exe",dir);
 SteamStubLicence l;memset(&l,0,sizeof(l));l.appid=appid;l.confirmed=1;Tally t;memset(&t,0,sizeof(t));t.first_violation=-1;unsigned stubs=0;
 for(size_t n=0;n<=size;){
  unsigned char *w=malloc(size);if(!w){free(base);return 2;}memcpy(w,base,size);if(fit)fit_sections(w,n);
  PeReader mr;PeImage img;SteamStubInfo s;pe_reader_memory(&mr,w,n);
  if(!pe_parse(&mr,&img)&&!steamstub_detect(&mr,&img,&s)&&s.variant)++stubs;
  int stored=store(in,w,n);free(w);if(stored){free(base);return 2;}
  check_unwrap(in,out,&l,(long)n,&t);
  if(n==size)break;
  n=n+step<size-1?n+step:(n<size-1?size-1:size);
 }
 free(base);print_tally(&t,stubs);return 0;
}
/* fuzz_unwrap <src> <workdir> <iterations> <seed> <appid>: random byte damage, full unwrap each time. */
static int fuzz_unwrap(const char *src,const char *dir,unsigned iterations,unsigned seed,uint32_t appid){
 size_t size;unsigned char *base=load(src,&size);if(!base||size<0x400){free(base);return 2;}
 unsigned char *w=malloc(size);if(!w){free(base);return 2;}
 char in[1024],out[1024];snprintf(in,sizeof(in),"%s/f.exe",dir);snprintf(out,sizeof(out),"%s/f.out.exe",dir);
 SteamStubLicence l;memset(&l,0,sizeof(l));l.appid=appid;l.confirmed=1;Tally t;memset(&t,0,sizeof(t));t.first_violation=-1;
 rng_state=seed;
 for(unsigned it=0;it<iterations;++it){
  memcpy(w,base,size);unsigned flips=1+rnd()%6,region=rnd()%3;
  for(unsigned k=0;k<flips;++k){
   size_t at=region==0?rnd()%0x400:region==1?size-1-(rnd()%(size<0x1400?size:0x1400)):rnd()%size;
   w[at]=(unsigned char)(rnd()%5?rnd():0);
  }
  if(store(in,w,size)){free(w);free(base);return 2;}
  check_unwrap(in,out,&l,(long)it,&t);
 }
 free(w);free(base);print_tally(&t,0);return 0;
}
/* concurrent <src> <dst> <reference> <threads> <rounds> <appid>: several worker threads unwrap the same
 * source to the same destination (each write is slowed down to widen race windows). After every
 * successful call the published destination must be complete (byte-identical to the reference); at
 * the end there is no .tmp and the managed memory is back to 0. */
typedef struct {const char *src,*dst;const unsigned char *reference;size_t size;unsigned rounds;uint32_t appid;unsigned ok,failed,torn;} Worker;
static int slow_hook(unsigned index){(void)index;usleep(150);return 0;}
static void *worker_main(void *arg){
 Worker *w=arg;SteamStubLicence l;memset(&l,0,sizeof(l));l.appid=w->appid;l.confirmed=1;
 for(unsigned i=0;i<w->rounds;++i){
  SteamStubResult r;int rc=steamstub_unwrap_file(w->src,w->dst,&l,&r);
  if(rc){++w->failed;continue;}
  ++w->ok;size_t n=0;unsigned char *now=load(w->dst,&n);
  if(!now||n!=w->size||memcmp(now,w->reference,n))++w->torn;
  free(now);
 }
 return NULL;
}
static int concurrent(const char *src,const char *dst,const char *reference,unsigned threads,unsigned rounds,uint32_t appid){
 size_t size;unsigned char *ref=load(reference,&size);if(!ref||!threads||threads>8){free(ref);return 2;}
 Worker w[8];pthread_t t[8];memset(w,0,sizeof(w));steamstub_test_set_write_hook(slow_hook);
 for(unsigned i=0;i<threads;++i){
  w[i]=(Worker){src,dst,ref,size,rounds,appid,0,0,0};
  if(pthread_create(&t[i],NULL,worker_main,&w[i])){free(ref);return 2;}
 }
 unsigned ok=0,failed=0,torn=0;
 for(unsigned i=0;i<threads;++i){pthread_join(t[i],NULL);ok+=w[i].ok;failed+=w[i].failed;torn+=w[i].torn;}
 steamstub_test_set_write_hook(NULL);
 size_t n=0;unsigned char *final=load(dst,&n);int same=final&&n==size&&!memcmp(final,ref,n);free(final);free(ref);
 char tmp[1200];snprintf(tmp,sizeof(tmp),"%s.tmp",dst);MemoryStats m;memory_stats(&m);
 printf("{\"ok\":%u,\"failed\":%u,\"torn\":%u,\"final_same\":%d,\"tmp_left\":%d,\"memory_current\":%llu}\n",
  ok,failed,torn,same,exists(tmp),(unsigned long long)m.current);
 return 0;
}
int main(int argc,char **argv){
 if(argc<2)return 2;
 if(!strcmp(argv[1],"concurrent")&&argc==8)
  return concurrent(argv[2],argv[3],argv[4],(unsigned)atoi(argv[5]),(unsigned)atoi(argv[6]),(uint32_t)strtoul(argv[7],NULL,10));
 if(!strcmp(argv[1],"detect")&&argc==3){
  PeReader r;PeImage img;SteamStubInfo s;memset(&s,0,sizeof(s));
  if(pe_reader_file(&r,argv[2])||pe_parse(&r,&img)){printf("{\"rc\":-1,\"errno\":%d}\n",errno);pe_reader_close(&r);return 0;}
  int rc=steamstub_detect(&r,&img,&s);pe_reader_close(&r);printf("{\"rc\":%d,",rc);print_info(&s);printf("}\n");return 0;
 }
 if(!strcmp(argv[1],"ioerror")&&argc==3){
  /* Parse normally, then break the descriptor: detection must report the read error, not "no stub". */
  PeReader r;PeImage img;SteamStubInfo s;memset(&s,0,sizeof(s));
  if(pe_reader_file(&r,argv[2])||pe_parse(&r,&img)){printf("{\"rc\":-2}\n");pe_reader_close(&r);return 0;}
  close(r.fd);int rc=steamstub_detect(&r,&img,&s);int error=errno;r.fd=-1;pe_reader_close(&r);
  printf("{\"rc\":%d,\"errno\":%d,\"variant\":%u}\n",rc,rc?error:0,s.variant);return 0;
 }
 if(!strcmp(argv[1],"unwrap")&&argc>=6){SteamStubLicence l;make_licence(&l,argc,argv,4);return unwrap(argv[2],argv[3],&l);}
 if(!strcmp(argv[1],"nolicence")&&argc==4)return unwrap(argv[2],argv[3],NULL);
 if(!strcmp(argv[1],"fault")&&argc==7){
  fail_at=(unsigned)atoi(argv[6]);steamstub_test_set_write_hook(fail_hook);SteamStubLicence l;make_licence(&l,6,argv,4);return unwrap(argv[2],argv[3],&l);
 }
 if(!strcmp(argv[1],"swap")&&argc==7){
  snprintf(swap_path,sizeof(swap_path),"%s.tmp",argv[3]);swap_at=(unsigned)atoi(argv[6]);steamstub_test_set_write_hook(swap_hook);
  SteamStubLicence l;make_licence(&l,6,argv,4);return unwrap(argv[2],argv[3],&l);
 }
 if(!strcmp(argv[1],"crash")&&argc==7){
  crash_at=(unsigned)atoi(argv[6]);steamstub_test_set_write_hook(crash_hook);SteamStubLicence l;make_licence(&l,6,argv,4);return unwrap(argv[2],argv[3],&l);
 }
 if(!strcmp(argv[1],"fuzz")&&argc==5)return fuzz(argv[2],(unsigned)atoi(argv[3]),(unsigned)atoi(argv[4]));
 if(!strcmp(argv[1],"truncate")&&argc==7)
  return truncations(argv[2],argv[3],(unsigned)atoi(argv[4]),(uint32_t)strtoul(argv[5],NULL,10),atoi(argv[6]));
 if(!strcmp(argv[1],"fuzz_unwrap")&&argc==7)
  return fuzz_unwrap(argv[2],argv[3],(unsigned)atoi(argv[4]),(unsigned)atoi(argv[5]),(uint32_t)strtoul(argv[6],NULL,10));
 if(!strcmp(argv[1],"reasons")){printf("[");for(int v=-1;v<=6;++v){printf("%s",v>-1?",":"");json_string(steamstub_reason_text(v));}printf("]\n");return 0;}
 if(!strcmp(argv[1],"path")){
  printf("[");for(int i=2;i<argc;++i){char out[64];int rc=steamstub_unwrapped_path(argv[i],out,sizeof(out));printf("%s[%d,",i>2?",":"",rc);json_string(rc?"":out);printf("]");}printf("]\n");return 0;
 }
 if(!strcmp(argv[1],"licence")&&argc>=5){
  /* licence <stub_appid> <appid> <confirmed> [owned...] */
  SteamStubLicence l;make_licence(&l,argc,argv,3);printf("%d\n",steamstub_licence_allows(&l,(uint32_t)strtoul(argv[2],NULL,10)));return 0;
 }
 if(!strcmp(argv[1],"licence_overflow")){SteamStubLicence l;memset(&l,0,sizeof(l));l.appid=5;l.confirmed=1;l.owned_count=200;printf("%d\n",steamstub_licence_allows(&l,5));return 0;}
 if(!strcmp(argv[1],"names")){printf("[");for(int v=-1;v<=7;++v){printf("%s",v>-1?",":"");json_string(steamstub_variant_name(v));}printf("]\n");return 0;}
 if(!strcmp(argv[1],"nulls")){
  char t[4];SteamStubInfo s;memset(&s,0,sizeof(s));s.variant=STEAMSTUB_V31;s.arch=64;s.unwrap_supported=1;
  printf("[%d,%d,%d,%d,%d]\n",steamstub_detect(NULL,NULL,&s),steamstub_describe(&s,t,sizeof(t)),steamstub_unwrap_file(NULL,"x",NULL,NULL),
   steamstub_unwrapped_path("",t,sizeof(t)),steamstub_detect(NULL,NULL,NULL));return 0;
 }
 return 2;
}
