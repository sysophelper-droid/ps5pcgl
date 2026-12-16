/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host driver for tests/test_install_store.py. One process = one "app run":
 * commands load synthetic manifests (text format below), "download" chunks
 * from a local chunk store directory and print one JSON line. Built with
 * -DINSTALL_STORE_TEST and ASan/UBSan.
 *
 * Manifest text format (hex strings for names/hashes, '-' for none):
 *   M <depot> <gid> <file_count> <chunk_count>
 *   F <flags> <size> <chunk_first> <chunk_count> <sha_content|-> <name> <link|->
 *   C <sha> <adler> <offset> <size_original> <size_compressed>
 */
#undef open
#undef fsync
#include "install_store.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Count data-file opens and syncs separately from metadata and input chunks. */
static unsigned staged_opens,staged_syncs;
static unsigned char staged_fd[1024];
int test_store_open(const char *path,int flags,...){
 int fd;
 if(flags&O_CREAT){va_list ap;va_start(ap,flags);int mode=va_arg(ap,int);va_end(ap);fd=open(path,flags,mode);}
 else fd=open(path,flags);
 int staging=fd>=0&&(flags&O_ACCMODE)==O_RDWR&&strstr(path,"/.ps5steam/staging/")!=NULL;
 if(fd>=0&&(unsigned)fd<sizeof(staged_fd))staged_fd[fd]=(unsigned char)staging;
 if(staging)++staged_opens;return fd;
}
int test_store_fsync(int fd){
 if(fd>=0&&(unsigned)fd<sizeof(staged_fd)&&staged_fd[fd])++staged_syncs;
 return fsync(fd);
}

static unsigned diag_count,diag_install_errors;
static int stage_codes[64],stage_values[64];static unsigned stage_n;   /* install.stage codes >= 18 (verification) */
void diag_emit(diag_event event,int result,int error){
 if(result<0||result>1000000){fprintf(stderr,"diag result out of range %d\n",result);abort();}
 if(event!=DIAG_INSTALL_STAGE&&event!=DIAG_INSTALL_ERROR&&event!=DIAG_STORAGE_TARGET){fprintf(stderr,"unexpected event %d\n",(int)event);abort();}
 if(event==DIAG_INSTALL_ERROR)++diag_install_errors;
 if(event==DIAG_INSTALL_STAGE&&result>=18&&stage_n<64){stage_codes[stage_n]=result;stage_values[stage_n++]=error;}
 ++diag_count;
}
static void print_stages(void){printf("\"stages\":[");for(unsigned i=0;i<stage_n;++i)printf("%s[%d,%d]",i?",":"",stage_codes[i],stage_values[i]);printf("]");}
/* Progress hook: per phase the number of calls, the last done/total and the first done; the
 * cancel flag is raised once a phase passed cancel_at bytes (pause latency checks). */
static atomic_int cancel_flag;
static struct {unsigned calls;unsigned long long first,done,total;} prog[6];static int cancel_phase;static unsigned long long cancel_at;
static unsigned long long cancel_set_ns,cancel_seen_ns;
static unsigned long long now_ns(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (unsigned long long)t.tv_sec*1000000000ull+(unsigned long long)t.tv_nsec;}
static void on_progress(void *ctx,int phase,uint64_t done,uint64_t total){
 (void)ctx;if(phase<1||phase>5){fprintf(stderr,"bad phase %d\n",phase);abort();}
 if(done>total){fprintf(stderr,"done>total %d\n",phase);abort();}
 if(!prog[phase].calls)prog[phase].first=done;++prog[phase].calls;prog[phase].done=done;prog[phase].total=total;
 if(cancel_phase==phase&&done>=cancel_at&&!atomic_load(&cancel_flag)){atomic_store(&cancel_flag,1);cancel_set_ns=now_ns();}
}
static void print_progress(void){
 printf("\"progress_phases\":{");for(int i=1;i<=5;++i)printf("%s\"%d\":[%u,%llu,%llu,%llu]",i>1?",":"",i,prog[i].calls,prog[i].first,prog[i].done,prog[i].total);
 printf("},\"cancel_latency_ms\":%.3f,",cancel_set_ns&&cancel_seen_ns>=cancel_set_ns?(double)(cancel_seen_ns-cancel_set_ns)/1e6:-1.0);
}
static int unhex(const char *s,unsigned char *out,size_t cap,size_t *n){
 size_t len=strlen(s);if(len%2||len/2>cap)return -1;
 for(size_t i=0;i<len/2;++i){unsigned v;if(sscanf(s+2*i,"%2x",&v)!=1)return -1;out[i]=(unsigned char)v;}
 *n=len/2;return 0;
}
/* Loads a text manifest into managed memory (same three blocks as the parser). */
static int load_text(const char *path,SteamManifest *m){
 memset(m,0,sizeof(*m));FILE *f=fopen(path,"r");if(!f)return -1;
 char *line=NULL;size_t cap=0;uint32_t fi=0,ci=0;size_t strings_cap=0,used=0;int rc=-1;
 unsigned char *tmp=malloc(70000);
 uint32_t *name_off=NULL,*link_off=NULL;
 while(getline(&line,&cap,f)>0){
  if(line[0]=='M'){unsigned long long gid;unsigned depot,fc,cc;
   if(sscanf(line,"M %u %llu %u %u",&depot,&gid,&fc,&cc)!=4)goto done;
   m->depot_id=depot;m->gid=gid;m->file_count=fc;m->chunk_count=cc;
   m->files=fc?memory_calloc(fc,sizeof(*m->files)):NULL;m->chunks=cc?memory_calloc(cc,sizeof(*m->chunks)):NULL;
   name_off=calloc(fc+1,4);link_off=calloc(fc+1,4);strings_cap=1<<16;m->strings=memory_alloc(strings_cap);
   if((fc&&!m->files)||(cc&&!m->chunks)||!m->strings)goto done;}
  else if(line[0]=='F'){
   if(fi>=m->file_count)goto done;
   unsigned flags,first,count;unsigned long long size;char sha[64],name[4200],link[4200];
   if(sscanf(line,"F %u %llu %u %u %63s %4199s %4199s",&flags,&size,&first,&count,sha,name,link)!=7)goto done;
   SteamManifestFile *x=&m->files[fi];x->flags=flags;x->size=size;x->chunk_first=first;x->chunk_count=count;size_t n;
   if(strcmp(sha,"-")&&(unhex(sha,x->sha_content,20,&n)||n!=20))goto done;
   for(int which=0;which<2;++which){const char *h=which?link:name;
    if(which&&!strcmp(h,"-")){link_off[fi]=UINT32_MAX;continue;}
    if(!strcmp(h,"="))n=0;else if(unhex(h,tmp,70000,&n))goto done;
    if(used+n+1>strings_cap){size_t c2=(used+n+1)*2;char *g=memory_realloc(m->strings,c2);if(!g)goto done;m->strings=g;strings_cap=c2;}
    memcpy(m->strings+used,tmp,n);m->strings[used+n]=0;(which?link_off:name_off)[fi]=(uint32_t)used;used+=n+1;}
   ++fi;}
  else if(line[0]=='C'){
   if(ci>=m->chunk_count)goto done;
   char sha[64];unsigned adler,so,sc;unsigned long long off;size_t n;
   if(sscanf(line,"C %63s %u %llu %u %u",sha,&adler,&off,&so,&sc)!=5)goto done;
   SteamChunkRef *c=&m->chunks[ci++];if(unhex(sha,c->sha,20,&n)||n!=20)goto done;
   c->checksum=adler;c->offset=off;c->size_original=so;c->size_compressed=sc;}
 }
 if(fi!=m->file_count||ci!=m->chunk_count)goto done;
 m->strings_size=used;
 for(uint32_t i=0;i<m->file_count;++i){m->files[i].name=m->strings+name_off[i];m->files[i].link_target=link_off[i]==UINT32_MAX?NULL:m->strings+link_off[i];}
 rc=0;
 done:free(line);free(tmp);free(name_off);free(link_off);fclose(f);
 if(rc){install_manifest_release(m);errno=EINVAL;}
 return rc;
}
static int read_chunk(const char *store,const SteamChunkRef *c,unsigned char *buf,size_t cap,size_t *n){
 char hex[41],p[2048];for(int i=0;i<20;++i)snprintf(hex+2*i,3,"%02x",c->sha[i]);
 snprintf(p,sizeof(p),"%s/%s",store,hex);
 int fd=open(p,O_RDONLY);if(fd<0)return -1;ssize_t r=read(fd,buf,cap);close(fd);if(r<0)return -1;*n=(size_t)r;return 0;
}
static uint64_t memory_now(void){MemoryStats s;memory_stats(&s);return s.current;}
static void parse_faults(int argc,char **argv){
 for(int i=0;i<argc;++i)if(!strcmp(argv[i],"--fault")&&i+1<argc){
  static const char *const names[]={"","write","fsync","rename","mkdir","unlink","open","read"};
  char op[16];unsigned count;int err;
  if(sscanf(argv[i+1],"%15[a-z]:%u:%d",op,&count,&err)!=3)continue;
  for(int k=1;k<INSTALL_FAULT_COUNT;++k)if(!strcmp(op,names[k]))install_store_test_fault(k,count,err);
 }
}
static const char *opt(int argc,char **argv,const char *name){for(int i=0;i+1<argc;++i)if(!strcmp(argv[i],name))return argv[i+1];return NULL;}
static int flag(int argc,char **argv,const char *name){for(int i=0;i<argc;++i)if(!strcmp(argv[i],name))return 1;return 0;}
static void print_plan(const InstallPlan *p){
 printf("\"plan\":{\"keep\":%u,\"write\":%u,\"new\":%u,\"dirs\":%u,\"links_copy\":%u,\"links_skipped\":%u,\"download\":%u,\"reuse\":%u,"
        "\"download_bytes\":%llu,\"write_bytes\":%llu,\"reuse_bytes\":%llu,\"required\":%llu,\"removed\":%u,\"error\":%d,\"error_file\":%d,\"name_error\":%d}",
        p->files_keep,p->files_write,p->files_new,p->directories,p->links_copy,p->links_skipped,p->chunks_download,p->chunks_reuse,
        (unsigned long long)p->download_bytes,(unsigned long long)p->write_bytes,(unsigned long long)p->reuse_bytes,(unsigned long long)p->required_bytes,
        p->removed_count,p->error,p->error_file==UINT32_MAX?-1:(int)p->error_file,p->name_error);
}
static void print_record(const char *game){
 InstallRecord r;int rc=install_record_load(game,&r);
 if(rc){printf("\"record\":{\"rc\":%d,\"errno\":%d}",rc,rc<0?errno:0);return;}
 printf("\"record\":{\"rc\":0,\"appid\":%u,\"state\":%u,\"target\":%u,\"flags\":%u,\"moved_from\":%u,\"depots\":%u,\"size\":%llu,\"created\":%llu,\"updated\":%llu,\"last_error\":%u,\"gids\":[",
        r.appid,r.state,r.target_id,r.flags,r.moved_from,r.depot_count,(unsigned long long)r.size_on_disk,(unsigned long long)r.created_utc,(unsigned long long)r.updated_utc,r.last_error);
 for(uint32_t i=0;i<r.depot_count;++i)printf("%s[%u,%llu,%llu,%llu]",i?",":"",r.depots[i].depot_id,(unsigned long long)r.depots[i].manifest_gid,(unsigned long long)r.depots[i].target_gid,(unsigned long long)r.depots[i].size);
 printf("]}");
}
/* Occupies disk space (simulates another writer filling the drive mid-download). */
static void fill(const char *path,unsigned long long bytes){
 int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC,0644);if(fd<0)return;
 static unsigned char zero[1<<20];
 while(bytes){size_t n=bytes>sizeof(zero)?sizeof(zero):(size_t)bytes;ssize_t w=write(fd,zero,n);if(w<=0)break;bytes-=(unsigned long long)w;}
 fsync(fd);close(fd);
}
/* install <root> <appid> <store> <manifest>... [--previous stored|none] [--limit N] [--flush K] [--target ID] [--block B] [--repair]
 *   [--verified]                 chunks stored with install_session_write_verified (the store's data is trusted)
 *   [--cancel-phase P --cancel-at BYTES]  raise the cancel flag once progress phase P passed BYTES */
static int install(int argc,char **argv){
 const char *root=argv[2],*store=argv[4];uint32_t appid=(uint32_t)strtoul(argv[3],NULL,10);
 const char *limit_s=opt(argc,argv,"--limit"),*flush_s=opt(argc,argv,"--flush"),*target_s=opt(argc,argv,"--target");
 const char *crash_flush=opt(argc,argv,"--crash-flush");
 int interleave=flag(argc,argv,"--interleave");
 long limit=limit_s?strtol(limit_s,NULL,10):-1;
 const char *fill_path=opt(argc,argv,"--fill"),*fill_after_s=opt(argc,argv,"--fill-after"),*fill_bytes_s=opt(argc,argv,"--fill-bytes");
 const char *exec_cmd=opt(argc,argv,"--exec"),*exec_after_s=opt(argc,argv,"--exec-after");
 long exec_after=exec_after_s?strtol(exec_after_s,NULL,10):0;int executed=0;
 long fill_after=fill_after_s?strtol(fill_after_s,NULL,10):0;unsigned long long fill_bytes=fill_bytes_s?strtoull(fill_bytes_s,NULL,10):0;int filled=0;uint32_t flush=flush_s?(uint32_t)strtoul(flush_s,NULL,10):0;
 int repair=flag(argc,argv,"--repair"),no_previous=flag(argc,argv,"--fresh"),keep_record_depots=flag(argc,argv,"--only-listed"),verified=flag(argc,argv,"--verified");
 const char *cp=opt(argc,argv,"--cancel-phase"),*ca=opt(argc,argv,"--cancel-at");if(cp){cancel_phase=atoi(cp);cancel_at=ca?strtoull(ca,NULL,10):0;}
 InstallProgress before_finish;memset(&before_finish,0,sizeof(before_finish));
 (void)keep_record_depots;
 SteamManifest m[8];unsigned n=0;
 for(int i=5;i<argc&&argv[i][0]!='-'&&n<8;++i){if(load_text(argv[i],&m[n])){printf("{\"error\":\"manifest\"}\n");return 2;}++n;}
 char game[1024];install_game_dir(root,appid,game,sizeof(game));
 InstallDepot d[8];memset(d,0,sizeof(d));for(unsigned i=0;i<n;++i){d[i].depot_id=m[i].depot_id;d[i].target_gid=m[i].gid;}
 int rc=0,stage_rc=0;const char *stage="begin";unsigned total=n;
 InstallRecord rec;
 SteamManifest prev[8],empty[8];int have_prev[8]={0};InstallPlan plans[8];InstallPlan *pp[8];memset(plans,0,sizeof(plans));memset(empty,0,sizeof(empty));
 InstallVerifyReport damage[8];memset(damage,0,sizeof(damage));
 unsigned long long written=0;unsigned downloaded=0,reused_left=0,finish_calls=0,removal_plans=0;int finish_rc=-9;InstallProgress progress;memset(&progress,0,sizeof(progress));
 if(install_begin(root,appid,target_s?(uint32_t)strtoul(target_s,NULL,10):1,d,n,&rec)){rc=-1;goto out;}
 /* Depots left in the record with target 0 are removed via an empty manifest. */
 for(uint32_t i=0;i<rec.depot_count&&total<8;++i)if(!rec.depots[i].target_gid){
  empty[total].depot_id=rec.depots[i].depot_id;empty[total].gid=0;m[total]=empty[total];++total;++removal_plans;}
 stage="plan";
 for(unsigned i=0;i<total;++i){
  if(!no_previous){int lr=install_manifest_load(game,m[i].depot_id,&prev[i]);if(lr<0){rc=-1;goto out;}have_prev[i]=lr==0;}
  const InstallVerifyReport *dm=NULL;
  if(repair&&have_prev[i]){int vr=install_verify(game,&prev[i],NULL,&damage[i]);if(vr<0){rc=-1;goto out;}dm=&damage[i];}
  if(install_plan_build(&m[i],have_prev[i]?&prev[i]:NULL,dm,game,4096,&plans[i])){rc=-1;goto out;}
  pp[i]=&plans[i];
 }
 stage="check";
 if(install_plans_check(pp,total)){rc=-1;goto out;}
 for(unsigned i=0;i<total;++i){uint64_t w=0;if(install_plan_written(game,&plans[i],&w)){rc=-1;goto out;}written+=w;}   /* before any session */
 for(unsigned i=0;i<total;++i){
  stage="open";InstallSession *s;
  if(install_session_open(game,&plans[i],flush,&s)){rc=-1;goto out;}
  install_session_set_progress(s,on_progress,NULL);
  stage="reuse";
  if(install_session_reuse(s,&cancel_flag)){rc=-1;install_session_close(s);goto out;}
  stage="download";
  unsigned char *buf=malloc(INSTALL_CHUNK_MAX);
  for(int attempt=0;attempt<4;++attempt){
   for(unsigned pass=0;pass<(interleave?2u:1u)&&!rc;++pass){
    uint32_t cursor=0,c;
    while(install_session_next(s,&cursor,&c)==1){
     if(interleave&&c%2!=pass)continue;
     if(limit>=0&&(long)downloaded>=limit){
      if(crash_flush)install_store_test_fault(INSTALL_FAULT_FSYNC,(unsigned)strtoul(crash_flush,NULL,10),0);
      free(buf);install_session_progress(s,&progress);install_session_close(s);stage="limit";goto out;}
     if(fill_path&&(long)downloaded==fill_after&&!filled){filled=1;fill(fill_path,fill_bytes);}
     if(exec_cmd&&(long)downloaded==exec_after&&!executed){executed=1;if(system(exec_cmd)){}}
     size_t got;if(read_chunk(store,&m[i].chunks[c],buf,INSTALL_CHUNK_MAX,&got)){rc=-1;break;}
     if((verified?install_session_write_verified:install_session_write_chunk)(s,c,buf,got)){rc=-1;break;}
     ++downloaded;
    }
   }
   if(rc)break;
   stage="finish";++finish_calls;install_session_progress(s,&before_finish);finish_rc=install_session_finish(s,&cancel_flag);
   if(atomic_load(&cancel_flag)&&!cancel_seen_ns)cancel_seen_ns=now_ns();
   if(finish_rc!=1)break;
   stage="download";
  }
  free(buf);
  install_session_progress(s,&progress);reused_left=progress.chunks_reuse_left;
  int e=errno;install_session_close(s);errno=e;
  if(rc)goto out;
  if(finish_rc){rc=-1;goto out;}
 }
 stage="done";
 out:
 stage_rc=errno;
 printf("{\"rc\":%d,\"stage\":\"%s\",\"errno\":%d,\"downloaded\":%u,\"finish_calls\":%u,\"finish_rc\":%d,\"reuse_left\":%u,\"removal_plans\":%u,\"written\":%llu,",
        rc,stage,rc?stage_rc:0,downloaded,finish_calls,finish_rc,reused_left,removal_plans,written);
 printf("\"progress\":{\"total\":%u,\"done\":%u},",progress.chunks_total,progress.chunks_done);
 printf("\"staged_io\":{\"opens\":%u,\"syncs\":%u},",staged_opens,staged_syncs);
 printf("\"before_finish\":{\"verified\":%u,\"verify_bytes_left\":%llu},",before_finish.chunks_verified,(unsigned long long)before_finish.verify_bytes_left);
 print_progress();print_stages();printf(",");
 if(total)print_plan(&plans[0]);else printf("\"plan\":{}");
 printf(",\"plans\":[");for(unsigned i=0;i<total;++i){if(i)printf(",");printf("{\"write\":%u,\"keep\":%u,\"download\":%u,\"reuse\":%u,\"removed\":%u,\"error\":%d}",plans[i].files_write,plans[i].files_keep,plans[i].chunks_download,plans[i].chunks_reuse,plans[i].removed_count,plans[i].error);}
 printf("],");
 if(repair&&total)printf("\"damage\":{\"bad\":%u,\"missing\":%u,\"chunks\":%u},",damage[0].files_bad,damage[0].files_missing,damage[0].chunks_bad);
 print_record(game);
 for(unsigned i=0;i<total;++i){install_plan_free(&plans[i]);install_verify_free(&damage[i]);if(have_prev[i])install_manifest_release(&prev[i]);}
 for(unsigned i=0;i<n;++i)install_manifest_release(&m[i]);
 printf(",\"diag\":%u,\"memory\":%llu}\n",diag_count,(unsigned long long)memory_now());
 return rc?1:0;
}
static int plan_cmd(int argc,char **argv){
 SteamManifest t,p;int hp=0;if(load_text(argv[2],&t)){printf("{\"error\":\"manifest\"}\n");return 2;}
 const char *prev=opt(argc,argv,"--previous");if(prev){if(load_text(prev,&p)){install_manifest_release(&t);return 2;}hp=1;}
 const char *game=opt(argc,argv,"--game");if(!game)game="/tmp/ps5steam-plan-test/steam-1";
 InstallPlan plan;int rc=install_plan_build(&t,hp?&p:NULL,NULL,game,4096,&plan);int e=errno;
 printf("{\"rc\":%d,\"errno\":%d,",rc,rc?e:0);print_plan(&plan);
 if(!rc){printf(",\"actions\":[");for(uint32_t i=0;i<t.file_count;++i)printf("%s%u",i?",":"",plan.file_action[i]);printf("],\"sources\":[");
  for(uint32_t i=0;i<t.chunk_count;++i)printf("%s%d",i?",":"",plan.chunk_source[i]==INSTALL_CHUNK_DOWNLOAD?-1:(int)plan.chunk_source[i]);printf("]");}
 install_plan_free(&plan);install_manifest_release(&t);if(hp)install_manifest_release(&p);
 printf(",\"memory\":%llu}\n",(unsigned long long)memory_now());return 0;
}
static int plans_check_cmd(int argc,char **argv){
 SteamManifest m[4];InstallPlan p[4];InstallPlan *pp[4];unsigned n=0;
 for(int i=2;i<argc&&n<4;++i){if(load_text(argv[i],&m[n]))return 2;if(install_plan_build(&m[n],NULL,NULL,"/tmp/x/steam-1",4096,&p[n])){printf("{\"rc\":-2}\n");return 2;}pp[n]=&p[n];++n;}
 int rc=install_plans_check(pp,n),e=errno;
 printf("{\"rc\":%d,\"errno\":%d,\"errors\":[",rc,rc?e:0);for(unsigned i=0;i<n;++i)printf("%s%d",i?",":"",p[i].error);printf("]");
 printf(",\"actions\":[");for(unsigned i=0;i<n;++i){printf("%s[",i?",":"");for(uint32_t k=0;k<m[i].file_count;++k)printf("%s%u",k?",":"",p[i].file_action[k]);printf("]");}
 printf("],\"shadowed\":[");for(unsigned i=0;i<n;++i)printf("%s%u",i?",":"",p[i].files_shadowed);printf("]");
 for(unsigned i=0;i<n;++i){install_plan_free(&p[i]);install_manifest_release(&m[i]);}
 printf(",\"memory\":%llu}\n",(unsigned long long)memory_now());return 0;
}
/* verify <game> <depot> [--cancelled] [--checkpoint] [--cancel-at BYTES]  (progress phase 4) */
static int verify_cmd(int argc,char **argv){
 if(flag(argc,argv,"--cancelled"))atomic_store(&cancel_flag,1);
 const char *ca=opt(argc,argv,"--cancel-at");if(ca){cancel_phase=INSTALL_PROGRESS_CHECK;cancel_at=strtoull(ca,NULL,10);}
 SteamManifest m;int rc=install_manifest_load(argv[2],(uint32_t)strtoul(argv[3],NULL,10),&m);
 if(rc){printf("{\"rc\":%d,\"errno\":%d,\"memory\":%llu}\n",rc==1?-2:-1,rc<0?errno:0,(unsigned long long)memory_now());return 0;}
 InstallVerifyReport r;InstallVerifyOptions o;memset(&o,0,sizeof(o));o.cancelled=&cancel_flag;o.progress=on_progress;o.checkpoint=flag(argc,argv,"--checkpoint");
 rc=install_verify_ex(argv[2],&m,NULL,0,&o,&r);int ve=errno;
 if(atomic_load(&cancel_flag)&&!cancel_seen_ns)cancel_seen_ns=now_ns();
 if(rc<0){install_manifest_release(&m);printf("{\"rc\":-1,\"errno\":%d,",ve);print_progress();print_stages();printf(",\"memory\":%llu}\n",(unsigned long long)memory_now());(void)ve;return 0;}
printf("{\"rc\":%d,",rc);print_progress();print_stages();
 printf(",\"checked\":%u,\"missing\":%u,\"bad\":%u,\"chunks_bad\":%u,\"bytes_bad\":%llu,\"bad_chunks\":[",r.files_checked,r.files_missing,r.files_bad,r.chunks_bad,(unsigned long long)r.bytes_bad);
 int first=1;for(uint32_t i=0;rc>=0&&i<r.chunk_count;++i)if((r.bad_chunks[i>>3]>>(i&7))&1){printf("%s%u",first?"":",",i);first=0;}
 printf("]");
 install_verify_free(&r);install_manifest_release(&m);
 printf(",\"memory\":%llu}\n",(unsigned long long)memory_now());return 0;
}
/* verify-layered <game> <depot> <later depot>...: stored manifests, later depots shadow the first. */
static int verify_layered_cmd(int argc,char **argv){
 SteamManifest m[8];const SteamManifest *later[8];unsigned n=0;int rc=0;
 for(int i=3;i<argc&&n<8&&argv[i][0]!='-';++i){if(install_manifest_load(argv[2],(uint32_t)strtoul(argv[i],NULL,10),&m[n])){rc=-2;break;}if(n)later[n-1]=&m[n];++n;}
 InstallVerifyReport r;memset(&r,0,sizeof(r));
 if(!rc&&n)rc=install_verify_layered(argv[2],&m[0],later,n-1,NULL,&r);
 printf("{\"rc\":%d,\"checked\":%u,\"missing\":%u,\"bad\":%u",rc,r.files_checked,r.files_missing,r.files_bad);
 install_verify_free(&r);for(unsigned i=0;i<n;++i)install_manifest_release(&m[i]);
 printf(",\"memory\":%llu}\n",(unsigned long long)memory_now());return 0;
}
static int commit_cmd(int argc,char **argv){
 int rc=argc>3&&!strcmp(argv[3],"clear")?install_commit_clear(argv[2]):install_commit_pending(argv[2]),e=errno;
 printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc<0?e:0);return 0;
}
static int manifest_roundtrip(int argc,char **argv){
 (void)argc;SteamManifest a,b;if(load_text(argv[2],&a))return 2;
 int rc=install_manifest_save(argv[3],&a),e=errno,same=0;
 if(!rc){rc=install_manifest_load(argv[3],a.depot_id,&b);e=errno;
  if(!rc){same=a.depot_id==b.depot_id&&a.gid==b.gid&&a.file_count==b.file_count&&a.chunk_count==b.chunk_count&&a.total_original==b.total_original;
   for(uint32_t i=0;same&&i<a.file_count;++i){const SteamManifestFile *x=&a.files[i],*y=&b.files[i];
    same=!strcmp(x->name,y->name)&&(!x->link_target==!y->link_target)&&(!x->link_target||!strcmp(x->link_target,y->link_target))&&x->size==y->size&&x->flags==y->flags&&
         x->chunk_first==y->chunk_first&&x->chunk_count==y->chunk_count&&!memcmp(x->sha_content,y->sha_content,20);}
   for(uint32_t i=0;same&&i<a.chunk_count;++i)same=!memcmp(&a.chunks[i],&b.chunks[i],sizeof(SteamChunkRef));
   install_manifest_release(&b);}}
 install_manifest_release(&a);
 printf("{\"rc\":%d,\"errno\":%d,\"same\":%d,\"memory\":%llu}\n",rc,rc?e:0,same,(unsigned long long)memory_now());return 0;
}
static int manifest_load_cmd(int argc,char **argv){
 (void)argc;SteamManifest m;int rc=install_manifest_load(argv[2],(uint32_t)strtoul(argv[3],NULL,10),&m),e=errno;
 if(!rc)install_manifest_release(&m);
 printf("{\"rc\":%d,\"errno\":%d,\"memory\":%llu}\n",rc,rc<0?e:0,(unsigned long long)memory_now());return 0;
}
static int record_cmd(int argc,char **argv){(void)argc;printf("{");print_record(argv[2]);printf(",\"memory\":%llu}\n",(unsigned long long)memory_now());return 0;}
static int remove_cmd(int argc,char **argv){
 if(flag(argc,argv,"--cancelled"))atomic_store(&cancel_flag,1);
 int rc=install_remove(argv[2],(uint32_t)strtoul(argv[3],NULL,10),&cancel_flag),e=errno;
 printf("{\"rc\":%d,\"errno\":%d,\"memory\":%llu}\n",rc,rc<0?e:0,(unsigned long long)memory_now());return 0;
}
/* Targets come from test roots: internal mount + usb parent (plain directories). */
static void targets(char **argv,StorageTargetList *l){
 storage_targets_set_roots_for_test(argv[2],argv[3],0);memset(l,0,sizeof(*l));storage_targets_refresh(l);
 /* Move transactions in a private folder next to the internal root (the app: the download manager's state_dir). */
 static char private_dir[1100];snprintf(private_dir,sizeof(private_dir),"%s.private",argv[2]);(void)mkdir(private_dir,0700);
 install_store_set_private_dir(private_dir);
}
/* forge-moved <game> <moved_from>: the record says INSTALLED + MOVED from another target (as a drive prepared on a PC could). */
static int forge_cmd(int argc,char **argv){
 (void)argc;InstallRecord r;int rc=install_record_load(argv[2],&r);
 if(!rc){r.state=INSTALL_INSTALLED;r.flags=INSTALL_FLAG_MOVED;r.moved_from=(uint32_t)strtoul(argv[3],NULL,10);rc=install_record_save(argv[2],&r);}
 printf("{\"rc\":%d}\n",rc);return 0;
}
static int move_cmd(int argc,char **argv){
 (void)argc;StorageTargetList l;targets(argv,&l);
 const StorageTarget *from=storage_targets_find(&l,(uint32_t)strtoul(argv[4],NULL,10)),*to=storage_targets_find(&l,(uint32_t)strtoul(argv[5],NULL,10));
 const char *keep=opt(argc,argv,"--keep-free");
 const char *ca=opt(argc,argv,"--cancel-at");if(ca){cancel_phase=INSTALL_PROGRESS_MOVE;cancel_at=strtoull(ca,NULL,10);}
 int rc=install_move_ex(from,to,(uint32_t)strtoul(argv[6],NULL,10),keep?strtoull(keep,NULL,10):0,&cancel_flag,on_progress,NULL),e=errno;
 printf("{\"rc\":%d,\"errno\":%d,",rc,rc<0?e:0);print_progress();printf("\"memory\":%llu}\n",(unsigned long long)memory_now());return 0;
}
static int scan_cmd(int argc,char **argv){
 StorageTargetList l;targets(argv,&l);unsigned cap=argc>4?(unsigned)strtoul(argv[4],NULL,10):64;
 InstallScanEntry e[64];unsigned n=0;int rc=install_scan(l.targets,l.count,e,cap>64?64:cap,&n);
 printf("{\"rc\":%d,\"entries\":[",rc);
 for(unsigned i=0;i<n;++i)printf("%s{\"appid\":%u,\"target\":%u,\"state\":%u,\"flags\":%u,\"record\":%d,\"size\":%llu}",i?",":"",e[i].appid,e[i].target_id,e[i].state,e[i].flags,e[i].record,(unsigned long long)e[i].size_on_disk);
 printf("],\"memory\":%llu}\n",(unsigned long long)memory_now());return 0;
}
static int recover_cmd(int argc,char **argv){
 (void)argc;StorageTargetList l;targets(argv,&l);unsigned actions=0;int rc=install_recover(l.targets,l.count,NULL,&actions),e=errno;
 printf("{\"rc\":%d,\"errno\":%d,\"actions\":%u,\"memory\":%llu}\n",rc,rc?e:0,actions,(unsigned long long)memory_now());return 0;
}
static int space_cmd(int argc,char **argv){
 (void)argc;uint64_t avail=0;uint32_t block=0;int rc=install_space_check(argv[2],strtoull(argv[3],NULL,10),&avail),e=errno;
 (void)storage_space(argv[2],NULL,NULL,&block);
 printf("{\"rc\":%d,\"errno\":%d,\"available\":%llu,\"block\":%u}\n",rc,rc?e:0,(unsigned long long)avail,block);return 0;
}
static int state_cmd(int argc,char **argv){
 (void)argc;int rc=install_set_state(argv[2],(uint32_t)strtoul(argv[3],NULL,10),0),e=errno;
 printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc?e:0);return 0;
}
static int texts_cmd(void){
 printf("{\"states\":[");for(unsigned i=0;i<=INSTALL_STATE_COUNT;++i)printf("%s\"%s\"",i?",":"",install_state_text(i));
 printf("],\"plan\":[");for(int i=0;i<=INSTALL_PLAN_ERROR_COUNT;++i)printf("%s\"%s\"",i?",":"",install_plan_error_text(i));
 printf("]}\n");return 0;
}
static int game_dir_cmd(int argc,char **argv){
 (void)argc;char out[1024];int rc=install_game_dir(argv[2],(uint32_t)strtoul(argv[3],NULL,10),out,sizeof(out)),e=errno;
 printf("{\"rc\":%d,\"errno\":%d,\"path\":\"%s\"}\n",rc,rc?e:0,rc?"":out);return 0;
}
int main(int argc,char **argv){
 if(argc<2)return 2;
 parse_faults(argc,argv);
 const char *clock=opt(argc,argv,"--clock");if(clock)install_store_test_clock(strtoull(clock,NULL,10));
 if(flag(argc,argv,"--no-replace"))install_store_test_no_replace(1);
 const char *c=argv[1];
 if(!strcmp(c,"install")&&argc>=6)return install(argc,argv);
 if(!strcmp(c,"plan")&&argc>=3)return plan_cmd(argc,argv);
 if(!strcmp(c,"plans-check")&&argc>=3)return plans_check_cmd(argc,argv);
 if(!strcmp(c,"verify")&&argc>=4)return verify_cmd(argc,argv);
 if(!strcmp(c,"verify-layered")&&argc>=4)return verify_layered_cmd(argc,argv);
 if(!strcmp(c,"commit-pending")&&argc>=3)return commit_cmd(argc,argv);
 if(!strcmp(c,"manifest-roundtrip")&&argc>=4)return manifest_roundtrip(argc,argv);
 if(!strcmp(c,"manifest-load")&&argc>=4)return manifest_load_cmd(argc,argv);
 if(!strcmp(c,"record")&&argc>=3)return record_cmd(argc,argv);
 if(!strcmp(c,"remove")&&argc>=4)return remove_cmd(argc,argv);
 if(!strcmp(c,"move")&&argc>=7)return move_cmd(argc,argv);
 if(!strcmp(c,"scan")&&argc>=4)return scan_cmd(argc,argv);
 if(!strcmp(c,"recover")&&argc>=4)return recover_cmd(argc,argv);
 if(!strcmp(c,"forge-moved")&&argc>=4)return forge_cmd(argc,argv);
 if(!strcmp(c,"space")&&argc>=4)return space_cmd(argc,argv);
 if(!strcmp(c,"set-state")&&argc>=4)return state_cmd(argc,argv);
 if(!strcmp(c,"texts"))return texts_cmd();
 if(!strcmp(c,"game-dir")&&argc>=4)return game_dir_cmd(argc,argv);
 return 2;
}
