/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(install): Install store: per-game record, journal, verification, updates, moves | Magazyn instalacji: rekord gry, dziennik, weryfikacja, aktualizacje, przenoszenie */
#include "install_store.h"
#include "diagnostics.h"
#include "game_id.h"
#include "i18n.h"
#include "memory_budget.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
enum {PATHBUF=STORAGE_PATH_MAX,IOBUF=65536,VERIFY_BUF=1<<20,RECORD_BODY=72+INSTALL_MAX_DEPOTS*32,JOURNAL_HEADER=64,MANIFEST_HEADER=96,
      FILE_ENTRY=48,CHUNK_ENTRY=40,FD_SLOTS=INSTALL_STAGING_FDS,RECOVER_ENTRIES=4096,REMOVE_PASSES=1000};
/* Fixed diagnostic stage codes (install.stage / install.error result field). */
enum {ST_BEGIN=1,ST_PLAN=2,ST_SESSION=3,ST_REUSE=4,ST_VERIFYING=5,ST_DEPOT_DONE=6,ST_INSTALLED=7,ST_REMOVE=8,ST_REMOVED=9,
      ST_MOVE=10,ST_MOVED=11,ST_SCAN=12,ST_RECOVER=13,ST_VERIFY=14,ST_JOURNAL_RESET=15,ST_SPACE=16,ST_COMMIT=17,
      ST_HASHING=18,ST_CHECKPOINT=19,ST_CHECK_RESUMED=20,ST_LEGACY_JOURNAL=21,ST_STAGED_LOST=22,ST_SPELL=23};
static int clamp(uint64_t v){return v>1000000u?1000000:(int)v;}
static void stage(int code,uint64_t value){diag_emit(DIAG_INSTALL_STAGE,code,clamp(value));}
static void failure(int code,int error){diag_emit(DIAG_INSTALL_ERROR,code,error);}

/* ---- injected IO (tests) ---- */
#ifdef INSTALL_STORE_TEST
static struct {unsigned countdown;int error;} faults[INSTALL_FAULT_COUNT];
static uint64_t test_clock;static int test_no_replace;static unsigned test_read_delay_us;
void install_store_test_read_delay(unsigned us){test_read_delay_us=us;}
void install_store_test_no_replace(int on){test_no_replace=on!=0;}
void install_store_test_fault(int op,unsigned countdown,int error){
 if(op<=0||op>=INSTALL_FAULT_COUNT){memset(faults,0,sizeof(faults));return;}
 faults[op].countdown=countdown;faults[op].error=error;
}
void install_store_test_clock(uint64_t utc){test_clock=utc;}
static int fault(int op){
 if(!faults[op].countdown||--faults[op].countdown)return 0;
 if(!faults[op].error)_exit(86); /* simulated power loss at this exact call */
 errno=faults[op].error;return 1;
}
#else
#define fault(op) 0
#endif
static uint64_t now_utc(void){
#ifdef INSTALL_STORE_TEST
 if(test_clock)return test_clock;
#endif
 time_t t=time(NULL);return t>0?(uint64_t)t:0;
}
static int io_open(const char *p,int flags,int mode){if(fault(INSTALL_FAULT_OPEN))return -1;return open(p,flags,mode);}
static int io_fsync(int fd){if(fault(INSTALL_FAULT_FSYNC))return -1;return fsync(fd);}
static int io_rename(const char *a,const char *b){
 if(fault(INSTALL_FAULT_RENAME))return -1;
#ifdef INSTALL_STORE_TEST
 struct stat st;if(test_no_replace&&!lstat(b,&st)&&!lstat(a,&st)){errno=EEXIST;return -1;}
#endif
 return rename(a,b);
}
static int io_mkdir(const char *p){if(fault(INSTALL_FAULT_MKDIR))return -1;return mkdir(p,0755);}
static int io_unlink(const char *p){if(fault(INSTALL_FAULT_UNLINK))return -1;return unlink(p);}
static int io_rmdir(const char *p){if(fault(INSTALL_FAULT_UNLINK))return -1;return rmdir(p);}
static int io_write(int fd,const void *data,size_t n){
 const unsigned char *p=data;
 for(size_t at=0;at<n;){if(fault(INSTALL_FAULT_WRITE))return -1;ssize_t r=write(fd,p+at,n-at);if(r<0&&errno==EINTR)continue;if(r<=0){if(!r)errno=EIO;return -1;}at+=(size_t)r;}
 return 0;
}
static int io_pwrite(int fd,const void *data,size_t n,uint64_t off){
 const unsigned char *p=data;
 for(size_t at=0;at<n;){if(fault(INSTALL_FAULT_WRITE))return -1;ssize_t r=pwrite(fd,p+at,n-at,(off_t)(off+at));if(r<0&&errno==EINTR)continue;if(r<=0){if(!r)errno=EIO;return -1;}at+=(size_t)r;}
 return 0;
}
/* Reads exactly n bytes; short file -> EIO. */
static int io_pread(int fd,void *data,size_t n,uint64_t off){
#ifdef INSTALL_STORE_TEST
 if(test_read_delay_us)usleep(test_read_delay_us);   /* slow disk: verification progress / pause latency tests */
#endif
 unsigned char *p=data;
 for(size_t at=0;at<n;){if(fault(INSTALL_FAULT_READ))return -1;ssize_t r=pread(fd,p+at,n-at,(off_t)(off+at));if(r<0&&errno==EINTR)continue;if(r<=0){if(!r)errno=EIO;return -1;}at+=(size_t)r;}
 return 0;
}

/* ---- small helpers ---- */
static uint32_t crc32_update(uint32_t c,const unsigned char *p,size_t n){
 static const uint32_t t[16]={0x00000000u,0x1db71064u,0x3b6e20c8u,0x26d930acu,0x76dc4190u,0x6b6b51f4u,0x4db26158u,0x5005713cu,
  0xedb88320u,0xf00f9344u,0xd6d6a3e8u,0xcb61b38cu,0x9b64c2b0u,0x86d3d2d4u,0xa00ae278u,0xbdbdf21cu};
 c=~c;for(size_t i=0;i<n;++i){c^=p[i];c=(c>>4)^t[c&15];c=(c>>4)^t[c&15];}return ~c;
}
static void put(unsigned char *p,uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint64_t get(const unsigned char *p,unsigned n){uint64_t v=0;for(unsigned i=0;i<n;++i)v|=(uint64_t)p[i]<<(8*i);return v;}
static uint32_t adler0(const unsigned char *p,size_t n){
 uint32_t a=0,b=0;while(n){size_t k=n<5552?n:5552;n-=k;while(k--){a+=*p++;b+=a;}a%=65521;b%=65521;}return (b<<16)|a;
}
/* Streaming SHA-1 (FIPS 180-4). Local so this module stays free of mbedTLS
 * and links into every build flavour. Integrity only, not authentication. */
typedef struct {uint32_t h[5];uint64_t length;unsigned char block[64];size_t used;} Sha1;
static uint32_t rol(uint32_t v,unsigned n){return (v<<n)|(v>>(32-n));}
static void sha1_block(Sha1 *c,const unsigned char *p){
 uint32_t w[80];
 for(unsigned i=0;i<16;++i)w[i]=(uint32_t)p[4*i]<<24|(uint32_t)p[4*i+1]<<16|(uint32_t)p[4*i+2]<<8|p[4*i+3];
 for(unsigned i=16;i<80;++i)w[i]=rol(w[i-3]^w[i-8]^w[i-14]^w[i-16],1);
 uint32_t a=c->h[0],b=c->h[1],d=c->h[2],e=c->h[3],f=c->h[4];
 for(unsigned i=0;i<80;++i){
  uint32_t k,x;
  if(i<20){x=(b&d)|(~b&e);k=0x5A827999u;}else if(i<40){x=b^d^e;k=0x6ED9EBA1u;}
  else if(i<60){x=(b&d)|(b&e)|(d&e);k=0x8F1BBCDCu;}else{x=b^d^e;k=0xCA62C1D6u;}
  uint32_t t=rol(a,5)+x+f+k+w[i];f=e;e=d;d=rol(b,30);b=a;a=t;
 }
 c->h[0]+=a;c->h[1]+=b;c->h[2]+=d;c->h[3]+=e;c->h[4]+=f;
}
static void sha1_init(Sha1 *c){static const uint32_t h[5]={0x67452301u,0xEFCDAB89u,0x98BADCFEu,0x10325476u,0xC3D2E1F0u};memcpy(c->h,h,sizeof(h));c->length=0;c->used=0;}
static void sha1_update(Sha1 *c,const unsigned char *p,size_t n){
 c->length+=n;
 if(c->used){size_t k=64-c->used;if(k>n)k=n;memcpy(c->block+c->used,p,k);c->used+=k;p+=k;n-=k;if(c->used==64){sha1_block(c,c->block);c->used=0;}}
 for(;n>=64;p+=64,n-=64)sha1_block(c,p);
 if(n){memcpy(c->block,p,n);c->used=n;}
}
static void sha1_final(Sha1 *c,unsigned char out[20]){
 uint64_t bits=c->length*8;unsigned char pad=0x80,zero=0,len[8];
 sha1_update(c,&pad,1);while(c->used!=56)sha1_update(c,&zero,1);
 for(unsigned i=0;i<8;++i)len[i]=(unsigned char)(bits>>(56-8*i));
 sha1_update(c,len,8);
 for(unsigned i=0;i<5;++i){out[4*i]=(unsigned char)(c->h[i]>>24);out[4*i+1]=(unsigned char)(c->h[i]>>16);out[4*i+2]=(unsigned char)(c->h[i]>>8);out[4*i+3]=(unsigned char)c->h[i];}
}
static void sha1(const unsigned char *p,size_t n,unsigned char out[20]){Sha1 c;sha1_init(&c);sha1_update(&c,p,n);sha1_final(&c,out);}
static int bit(const unsigned char *m,uint32_t i){return (m[i>>3]>>(i&7))&1;}
static void set_bit(unsigned char *m,uint32_t i){m[i>>3]=(unsigned char)(m[i>>3]|(1u<<(i&7)));}
static void clear_bit(unsigned char *m,uint32_t i){m[i>>3]=(unsigned char)(m[i>>3]&~(1u<<(i&7)));}
static size_t bitmap_bytes(uint32_t n){return ((size_t)n+7)/8;}
static int fmt(char *out,size_t cap,const char *f,const char *a,const char *b){
 int n=snprintf(out,cap,f,a,b);if(n<0||(size_t)n>=cap){errno=ENAMETOOLONG;return -1;}return 0;
}
static int join(char out[PATHBUF],const char *a,const char *b){return fmt(out,PATHBUF,"%s/%s",a,b);}
static int meta(char out[PATHBUF],const char *game,const char *name){return fmt(out,PATHBUF,"%s/" INSTALL_META "/%s",game,name);}
static uint64_t round_up(uint64_t v,uint32_t block){uint64_t b=block?block:4096;return v>UINT64_MAX-b?UINT64_MAX:(v+b-1)/b*b;}
static uint64_t add_sat(uint64_t a,uint64_t b){return a>UINT64_MAX-b?UINT64_MAX:a+b;}
/* Best-effort directory sync (exFAT drivers may reject fsync on directories). */
static void sync_dir(const char *path){int fd=open(path,O_RDONLY|O_DIRECTORY);if(fd>=0){(void)fsync(fd);close(fd);}}
/* Existing directory without following a final symbolic link, or create it. */
static int ensure_dir(const char *path){
 struct stat st;
 if(!lstat(path,&st)){if(S_ISDIR(st.st_mode))return 0;errno=S_ISLNK(st.st_mode)?ELOOP:ENOTDIR;return -1;}
 if(errno!=ENOENT)return -1;
 if(io_mkdir(path)&&errno!=EEXIST)return -1;
 if(lstat(path,&st))return -1;
 if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
 return 0;
}
/* A games root "<mount>/<launcher folder>/games" and its launcher folder are real directories when they exist: the two
 * levels below a drive's mount are the drive's content (prepared on a PC: untrusted) and a link there would send installs,
 * moves and removals off the drive. Links above (the system's own) are allowed. 0 (also when missing) or -1 ELOOP/ENOTDIR. */
static int root_safe(const char *root){
 char p[PATHBUF];size_t n=root?strlen(root):0;if(!n||n>=sizeof(p)){errno=n?ENAMETOOLONG:EINVAL;return -1;}
 memcpy(p,root,n+1);while(n>1&&p[n-1]=='/')p[--n]=0;
 for(int level=0;level<2;++level){
  struct stat st;
  if(!lstat(p,&st)){if(S_ISLNK(st.st_mode)){errno=ELOOP;return -1;}if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}}
  else if(errno!=ENOENT)return -1;
  char *slash=strrchr(p,'/');if(!slash||slash==p)break;*slash=0;
 }
 return 0;
}
/* mkdir -p for a games root (system links above its last two levels are allowed: root_safe). */
static int ensure_root(const char *root){
 if(!root||root[0]!='/'){errno=EINVAL;return -1;}
 char p[PATHBUF];size_t n=strlen(root);if(n>=sizeof(p)){errno=ENAMETOOLONG;return -1;}
 memcpy(p,root,n+1);while(n>1&&p[n-1]=='/')p[--n]=0;
 if(root_safe(p))return -1;
 for(size_t i=1;i<=n;++i){
  if(i<n&&p[i]!='/')continue;
  char c=p[i];p[i]=0;struct stat st;
  if(stat(p,&st)){if(errno!=ENOENT||(io_mkdir(p)&&errno!=EEXIST)){p[i]=c;return -1;}if(stat(p,&st)){p[i]=c;return -1;}}
  if(!S_ISDIR(st.st_mode)){p[i]=c;errno=ENOTDIR;return -1;}
  p[i]=c;
 }
 return root_safe(p);   /* again: a link created meanwhile is not followed further */
}
/* Creates the parent directories of a relative path below base (no links followed). */
static int make_parents(const char *base,const char *relative){
 char p[PATHBUF];if(join(p,base,relative))return -1;
 size_t start=strlen(base)+1;
 for(size_t i=start;p[i];++i)if(p[i]=='/'){p[i]=0;int rc=ensure_dir(p);p[i]='/';if(rc)return -1;}
 return 0;
}
static int unlink_regular(const char *path){
 struct stat st;if(lstat(path,&st))return errno==ENOENT?0:-1;
 if(S_ISDIR(st.st_mode)){errno=EISDIR;return -1;}
 return io_unlink(path)&&errno!=ENOENT?-1:0;
}
/* rename with a fallback for drivers that refuse to replace an existing file.
 * A backup left by an earlier interrupted replacement is stale once final
 * exists, and must go first or such a driver refuses final->backup forever. */
static int replace_file(const char *tmp,const char *final,const char *backup){
 if(!io_rename(tmp,final))return 0;
 int e=errno;struct stat st;
 if(lstat(final,&st)||S_ISDIR(st.st_mode)){errno=e;return -1;}
 if(backup){if(unlink_regular(backup)||io_rename(final,backup))return -1;}else if(io_unlink(final))return -1;
 if(io_rename(tmp,final))return -1;
 if(backup)(void)unlink(backup);
 return 0;
}

/* ---- buffered CRC-trailed files (record, journal, manifest model) ---- */
typedef struct {int fd,failed;unsigned char *buf;size_t used;uint32_t crc;} Out;
static int out_open(Out *o,const char *path){
 memset(o,0,sizeof(*o));o->fd=-1;
 if(unlink_regular(path))return -1;
 o->buf=memory_alloc(IOBUF);if(!o->buf)return -1;
 o->fd=io_open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0644);
 if(o->fd<0){int e=errno;memory_free(o->buf);o->buf=NULL;errno=e;return -1;}
 return 0;
}
static void out_raw(Out *o,const void *data,size_t n){
 const unsigned char *p=data;
 while(n&&!o->failed){size_t k=IOBUF-o->used;if(k>n)k=n;memcpy(o->buf+o->used,p,k);o->used+=k;p+=k;n-=k;
  if(o->used==IOBUF){if(io_write(o->fd,o->buf,o->used))o->failed=errno?errno:EIO;o->used=0;}}
}
static void out_put(Out *o,const void *data,size_t n){o->crc=crc32_update(o->crc,data,n);out_raw(o,data,n);}
/* Appends the CRC trailer, syncs and atomically publishes tmp as final. */
static int out_commit(Out *o,const char *tmp,const char *final,const char *backup,const char *dir){
 unsigned char c[4];put(c,o->crc,4);out_raw(o,c,4);
 int rc=-1;
 if(!o->failed&&o->used&&io_write(o->fd,o->buf,o->used))o->failed=errno?errno:EIO;
 if(o->failed)errno=o->failed;
 else if(io_fsync(o->fd)){}
 else{int fd=o->fd;o->fd=-1;if(close(fd)){}else if(!replace_file(tmp,final,backup)){rc=0;sync_dir(dir);}}
 int e=errno;if(o->fd>=0)close(o->fd);o->fd=-1;memory_free(o->buf);o->buf=NULL;if(rc)(void)unlink(tmp);errno=e;
 return rc;
}
typedef struct {int fd;unsigned char *buf;size_t pos,len;uint64_t remaining;uint32_t crc;} In;
static int in_open(In *r,const char *path){
 memset(r,0,sizeof(*r));r->fd=io_open(path,O_RDONLY|O_NOFOLLOW,0);if(r->fd<0)return errno==ENOENT?1:-1;
 struct stat st;
 if(fstat(r->fd,&st)){int e=errno;close(r->fd);r->fd=-1;errno=e;return -1;}
 if(!S_ISREG(st.st_mode)||st.st_size<4){close(r->fd);r->fd=-1;errno=S_ISREG(st.st_mode)?EBADMSG:EINVAL;return -1;}
 r->remaining=(uint64_t)st.st_size-4;r->buf=memory_alloc(IOBUF);
 if(!r->buf){int e=errno;close(r->fd);r->fd=-1;errno=e;return -1;}
 return 0;
}
static int in_raw(In *r,void *data,size_t n){
 unsigned char *p=data;
 while(n){
  if(r->pos==r->len){size_t want=IOBUF;r->pos=r->len=0;ssize_t got;
   do got=read(r->fd,r->buf,want);while(got<0&&errno==EINTR);
   if(fault(INSTALL_FAULT_READ))return -1;
   if(got<=0){errno=got?errno:EBADMSG;return -1;}r->len=(size_t)got;}
  size_t k=r->len-r->pos;if(k>n)k=n;memcpy(p,r->buf+r->pos,k);r->pos+=k;p+=k;n-=k;
 }
 return 0;
}
static int in_get(In *r,void *data,size_t n){
 if(n>r->remaining){errno=EBADMSG;return -1;}
 if(in_raw(r,data,n))return -1;
 r->remaining-=n;r->crc=crc32_update(r->crc,data,n);return 0;
}
static int in_finish(In *r){
 unsigned char c[4],extra;
 if(r->remaining||in_raw(r,c,4)||get(c,4)!=r->crc){errno=EBADMSG;return -1;}
 if(r->pos!=r->len||read(r->fd,&extra,1)!=0){errno=EBADMSG;return -1;}
 return 0;
}
static void in_close(In *r){int e=errno;if(r->fd>=0)close(r->fd);r->fd=-1;memory_free(r->buf);r->buf=NULL;errno=e;}

/* ---- paths and records ---- */
int install_game_dir(const char *games_root,uint32_t appid,char *out,size_t capacity){
 char stem[GAME_ID_STEM_MAX];if(!games_root||games_root[0]!='/'||game_id_stem(appid,stem,sizeof(stem))<0||!out||!capacity){errno=EINVAL;return -1;}
 int n=snprintf(out,capacity,"%s/%s",games_root,stem);
 if(n<0||(size_t)n>=capacity||(size_t)n>=PATHBUF-64){errno=ENAMETOOLONG;return -1;}
 return 0;
}
static int record_valid(const InstallRecord *r){
 if(!r->appid||r->state>=INSTALL_STATE_COUNT||r->depot_count>INSTALL_MAX_DEPOTS)return 0;
 for(uint32_t i=0;i<r->depot_count;++i){
  if(!r->depots[i].depot_id)return 0;
  for(uint32_t j=0;j<i;++j)if(r->depots[j].depot_id==r->depots[i].depot_id)return 0;
 }
 for(uint32_t i=r->depot_count;i<INSTALL_MAX_DEPOTS;++i){const InstallDepot *d=&r->depots[i];if(d->depot_id||d->manifest_gid||d->target_gid||d->size)return 0;}
 return 1;
}
static int record_read(const char *path,InstallRecord *out){
 In r;int rc=in_open(&r,path);if(rc)return rc;
 unsigned char b[RECORD_BODY];
 /* A newer version is reported (and never overwritten) whatever its size. */
 if(r.remaining<16||in_get(&r,b,16)||memcmp(b,"PS5INST1",8)){in_close(&r);errno=EBADMSG;return -1;}
 uint32_t version=(uint32_t)get(b+8,4);
 if(version>INSTALL_RECORD_VERSION){in_close(&r);errno=ENOTSUP;return -1;}
 if(version!=INSTALL_RECORD_VERSION||get(b+12,4)!=RECORD_BODY+4||r.remaining!=RECORD_BODY-16||in_get(&r,b+16,RECORD_BODY-16)||in_finish(&r)){in_close(&r);errno=EBADMSG;return -1;}
 in_close(&r);
 InstallRecord x;memset(&x,0,sizeof(x));
 x.appid=(uint32_t)get(b+16,4);x.state=(uint32_t)get(b+20,4);x.target_id=(uint32_t)get(b+24,4);x.flags=(uint32_t)get(b+28,4);
 x.moved_from=(uint32_t)get(b+32,4);x.build_id=(uint32_t)get(b+36,4);x.last_error=(uint32_t)get(b+40,4);x.depot_count=(uint32_t)get(b+44,4);
 x.created_utc=get(b+48,8);x.updated_utc=get(b+56,8);x.size_on_disk=get(b+64,8);
 for(uint32_t i=0;i<INSTALL_MAX_DEPOTS;++i){const unsigned char *d=b+72+i*32;
  x.depots[i].depot_id=(uint32_t)get(d,4);x.depots[i].reserved=(uint32_t)get(d+4,4);
  x.depots[i].manifest_gid=get(d+8,8);x.depots[i].target_gid=get(d+16,8);x.depots[i].size=get(d+24,8);}
 for(uint32_t i=0;i<INSTALL_MAX_DEPOTS;++i)if(x.depots[i].reserved){errno=EBADMSG;return -1;}
 if(!record_valid(&x)){errno=EBADMSG;return -1;}
 *out=x;return 0;
}
int install_record_load(const char *game_dir,InstallRecord *out){
 if(!game_dir||!out){errno=EINVAL;return -1;}
 char p[PATHBUF];if(meta(p,game_dir,"install.rec"))return -1;
 int rc=record_read(p,out);
 if(rc==1||(rc<0&&errno==EBADMSG)){
  /* Only present after an interrupted fallback replacement. */
  int e=errno;char b[PATHBUF];if(meta(b,game_dir,"install.rec.bak"))return -1;
  int backup=record_read(b,out);if(!backup)return 0;
  errno=e;
 }
 return rc;
}
static void record_encode(const InstallRecord *x,unsigned char b[RECORD_BODY]){
 memset(b,0,RECORD_BODY);
 memcpy(b,"PS5INST1",8);put(b+8,INSTALL_RECORD_VERSION,4);put(b+12,RECORD_BODY+4,4);
 put(b+16,x->appid,4);put(b+20,x->state,4);put(b+24,x->target_id,4);put(b+28,x->flags,4);put(b+32,x->moved_from,4);
 put(b+36,x->build_id,4);put(b+40,x->last_error,4);put(b+44,x->depot_count,4);
 put(b+48,x->created_utc,8);put(b+56,x->updated_utc,8);put(b+64,x->size_on_disk,8);
 for(uint32_t i=0;i<x->depot_count;++i){unsigned char *d=b+72+i*32;const InstallDepot *s=&x->depots[i];
  put(d,s->depot_id,4);put(d+8,s->manifest_gid,8);put(d+16,s->target_gid,8);put(d+24,s->size,8);}
}
int install_record_save(const char *game_dir,const InstallRecord *x){
 if(!game_dir||!x||!record_valid(x)){errno=EINVAL;return -1;}
 unsigned char b[RECORD_BODY];record_encode(x,b);
 char tmp[PATHBUF],final[PATHBUF],bak[PATHBUF],dir[PATHBUF];
 if(meta(tmp,game_dir,"install.rec.tmp")||meta(final,game_dir,"install.rec")||meta(bak,game_dir,"install.rec.bak")||join(dir,game_dir,INSTALL_META))return -1;
 Out o;if(out_open(&o,tmp))return -1;
 out_put(&o,b,sizeof(b));
 return out_commit(&o,tmp,final,bak,dir);
}
/* Last resort when the disk is full: rewrite the fixed-size record in place.
 * A torn write only makes the record unreadable, which removal tolerates. */
static int record_save_in_place(const char *game_dir,const InstallRecord *x){
 unsigned char b[RECORD_BODY+4];record_encode(x,b);put(b+RECORD_BODY,crc32_update(0,b,RECORD_BODY),4);
 char p[PATHBUF];if(meta(p,game_dir,"install.rec"))return -1;
 int fd=io_open(p,O_WRONLY|O_NOFOLLOW,0);if(fd<0)return -1;
 struct stat st;int rc=-1;
 if(!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_size==(off_t)sizeof(b)&&!io_pwrite(fd,b,sizeof(b),0)&&!io_fsync(fd))rc=0;
 else if(!errno)errno=EIO;
 int e=errno;close(fd);errno=e;return rc;
}
int install_record_complete(const InstallRecord *r){
 if(!r||!r->depot_count)return 0;
 for(uint32_t i=0;i<r->depot_count;++i)if(!r->depots[i].target_gid||r->depots[i].manifest_gid!=r->depots[i].target_gid)return 0;
 return 1;
}
unsigned install_state_key(uint32_t state){
 static const unsigned short key[INSTALL_STATE_COUNT]={I18N_MOD_INSTALL_STATE_NONE,I18N_MOD_INSTALL_STATE_PREPARING,I18N_MOD_INSTALL_STATE_DOWNLOADING,I18N_MOD_INSTALL_STATE_VERIFYING,
  I18N_MOD_INSTALL_STATE_INSTALLED,I18N_MOD_INSTALL_STATE_UPDATING,I18N_MOD_INSTALL_STATE_BROKEN,I18N_MOD_INSTALL_STATE_REMOVING};
 return state<INSTALL_STATE_COUNT?key[state]:I18N_MOD_INSTALL_STATE_UNKNOWN;
}
const char *install_state_text(uint32_t state){return i18n_text(install_state_key(state));}
int install_set_state(const char *game_dir,uint32_t state,uint32_t error){
 if(state>=INSTALL_STATE_COUNT){errno=EINVAL;return -1;}
 InstallRecord r;int rc=install_record_load(game_dir,&r);if(rc){if(rc==1)errno=ENOENT;return -1;}
 r.state=state;r.last_error=error;r.updated_utc=now_utc();
 if(state==INSTALL_INSTALLED&&install_record_complete(&r))r.flags&=~INSTALL_FLAG_FRESH;
 return install_record_save(game_dir,&r);
}
int install_begin(const char *root,uint32_t appid,uint32_t target_id,const InstallDepot *depots,uint32_t count,InstallRecord *out){
 if(!root||!appid||(!depots&&count)||count>INSTALL_MAX_DEPOTS){errno=EINVAL;return -1;}
 for(uint32_t i=0;i<count;++i){if(!depots[i].depot_id||!depots[i].target_gid){errno=EINVAL;return -1;}
  for(uint32_t j=0;j<i;++j)if(depots[j].depot_id==depots[i].depot_id){errno=EINVAL;return -1;}}
 char game[PATHBUF],p[PATHBUF];
 if(install_game_dir(root,appid,game,sizeof(game))||ensure_root(root)||ensure_dir(game)||join(p,game,INSTALL_META)||ensure_dir(p)||
    meta(p,game,"staging")||ensure_dir(p)){failure(ST_BEGIN,errno);return -1;}
 InstallRecord old,r;memset(&r,0,sizeof(r));
 int rc=install_record_load(game,&old);
 if(rc<0&&errno!=EBADMSG){failure(ST_BEGIN,errno);return -1;}
 if(!rc&&(old.state==INSTALL_REMOVING||(old.flags&INSTALL_FLAG_MOVING))){errno=EBUSY;return -1;}
 if(!rc&&old.appid!=appid){errno=EEXIST;return -1;}
 int have=rc==0,updating=0;
 r.appid=appid;r.target_id=target_id;r.created_utc=have?old.created_utc:now_utc();r.build_id=have?old.build_id:0;r.moved_from=have?old.moved_from:0;
 for(uint32_t i=0;i<count;++i){
  InstallDepot d=depots[i];d.reserved=0;d.manifest_gid=0;d.size=0;
  for(uint32_t j=0;have&&j<old.depot_count;++j)if(old.depots[j].depot_id==d.depot_id){d.manifest_gid=old.depots[j].manifest_gid;d.size=old.depots[j].size;}
  if(d.manifest_gid)updating=1;
  r.depots[r.depot_count++]=d;
 }
 for(uint32_t j=0;have&&j<old.depot_count;++j){
  const InstallDepot *o=&old.depots[j];int listed=0;
  for(uint32_t i=0;i<count;++i)if(depots[i].depot_id==o->depot_id)listed=1;
  if(listed||!o->manifest_gid)continue;
  if(r.depot_count>=INSTALL_MAX_DEPOTS){errno=E2BIG;return -1;}
  InstallDepot d=*o;d.target_gid=0;d.reserved=0;r.depots[r.depot_count++]=d;updating=1; /* removed depot: delete its files */
 }
 if(have&&(old.state==INSTALL_INSTALLED||old.state==INSTALL_UPDATING||old.state==INSTALL_BROKEN))updating=1;
 r.state=updating?INSTALL_UPDATING:INSTALL_STAGING;r.updated_utc=now_utc();
 /* Never completely installed yet (a first install, also after some of its
  * depots were committed): a cancel removes the folder instead of restoring. */
 if(!have||((old.flags&INSTALL_FLAG_FRESH)&&!(old.state==INSTALL_INSTALLED&&install_record_complete(&old))))r.flags|=INSTALL_FLAG_FRESH;
 for(uint32_t i=0;i<r.depot_count;++i)r.size_on_disk=add_sat(r.size_on_disk,r.depots[i].size);
 if(install_record_save(game,&r)){failure(ST_BEGIN,errno);return -1;}
 stage(ST_BEGIN,r.depot_count);
 if(out)*out=r;
 return 0;
}

/* ---- index sorting ---- */
typedef int (*Order)(const void *ctx,uint32_t a,uint32_t b);
static void sift(uint32_t *v,size_t root,size_t end,Order cmp,const void *ctx){
 for(;;){size_t child=2*root+1,top=root;if(child>end)return;
  if(cmp(ctx,v[top],v[child])<0)top=child;
  if(child+1<=end&&cmp(ctx,v[top],v[child+1])<0)top=child+1;
  if(top==root)return;uint32_t t=v[root];v[root]=v[top];v[top]=t;root=top;}
}
static void heap_sort(uint32_t *v,size_t n,Order cmp,const void *ctx){
 if(n<2)return;
 for(size_t s=(n-2)/2+1;s-->0;)sift(v,s,n-1,cmp,ctx);
 for(size_t end=n-1;end>0;--end){uint32_t t=v[0];v[0]=v[end];v[end]=t;sift(v,0,end-1,cmp,ctx);}
}
static int by_name(const void *ctx,uint32_t a,uint32_t b){
 const SteamManifest *m=ctx;int r=storage_name_compare_fold(m->files[a].name,m->files[b].name);
 return r?r:(a<b?-1:a>b);
}
static int by_chunk(const void *ctx,uint32_t a,uint32_t b){
 const SteamManifest *m=ctx;uint32_t x=m->files[a].chunk_first,y=m->files[b].chunk_first;
 return x!=y?(x<y?-1:1):(a<b?-1:a>b);
}
static int by_sha(const void *ctx,uint32_t a,uint32_t b){
 const SteamManifest *m=ctx;int r=memcmp(m->chunks[a].sha,m->chunks[b].sha,20);return r?r:(a<b?-1:a>b);
}
/* First position whose folded name is >= name. */
static uint32_t lower_name(const SteamManifest *m,const uint32_t *v,uint32_t n,const char *name){
 uint32_t lo=0,hi=n;while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(storage_name_compare_fold(m->files[v[mid]].name,name)<0)lo=mid+1;else hi=mid;}return lo;
}
/* Exact (case-sensitive) match among fold-equal names, else fold match when allow_fold. */
static uint32_t find_name(const SteamManifest *m,const uint32_t *v,uint32_t n,const char *name,int allow_fold){
 uint32_t fold=UINT32_MAX;
 for(uint32_t i=lower_name(m,v,n,name);i<n&&!storage_name_compare_fold(m->files[v[i]].name,name);++i){
  if(!strcmp(m->files[v[i]].name,name))return v[i];if(fold==UINT32_MAX)fold=v[i];}
 return allow_fold?fold:UINT32_MAX;
}
/* File owning chunk c from an index of files (with chunks) ordered by chunk_first. */
static uint32_t owner(const SteamManifest *m,const uint32_t *v,uint32_t n,uint32_t c){
 uint32_t lo=0,hi=n;while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(m->files[v[mid]].chunk_first<=c)lo=mid+1;else hi=mid;}
 if(!lo)return UINT32_MAX;const SteamManifestFile *f=&m->files[v[lo-1]];
 return c-f->chunk_first<f->chunk_count?v[lo-1]:UINT32_MAX;
}
/* Files with chunks ordered by chunk_first; ranges must be disjoint and in bounds. */
static uint32_t *chunk_index(const SteamManifest *m,uint32_t *count,int *bad){
 *count=0;*bad=0;uint32_t n=0;
 for(uint32_t i=0;i<m->file_count;++i){const SteamManifestFile *f=&m->files[i];
  if(f->chunk_count&&(f->chunk_first>m->chunk_count||f->chunk_count>m->chunk_count-f->chunk_first)){*bad=1;errno=EINVAL;return NULL;}
  if(f->chunk_count)++n;}
 uint32_t *v=memory_alloc((size_t)(n?n:1)*sizeof(uint32_t));if(!v)return NULL;
 n=0;for(uint32_t i=0;i<m->file_count;++i)if(m->files[i].chunk_count)v[n++]=i;
 heap_sort(v,n,by_chunk,m);
 for(uint32_t i=1;i<n;++i){const SteamManifestFile *a=&m->files[v[i-1]];if(a->chunk_first+a->chunk_count>m->files[v[i]].chunk_first){*bad=1;memory_free(v);errno=EINVAL;return NULL;}}
 *count=n;return v;
}
static int manifest_shape(const SteamManifest *m){
 if(!m||m->file_count>STEAM_MANIFEST_MAX_FILES||m->chunk_count>STEAM_MANIFEST_MAX_CHUNKS||(m->file_count&&!m->files)||(m->chunk_count&&!m->chunks))return 0;
 return 1;
}
/* Per-file chunk layout: sorted by offset, disjoint, inside the file, sane sizes. */
static int file_layout(const SteamManifest *m,const SteamManifestFile *f){
 if(f->chunk_count&&(f->chunk_first>m->chunk_count||f->chunk_count>m->chunk_count-f->chunk_first))return 0;
 uint64_t end=0;
 for(uint32_t k=0;k<f->chunk_count;++k){const SteamChunkRef *c=&m->chunks[f->chunk_first+k];
  if(!c->size_original||c->size_original>INSTALL_CHUNK_MAX||c->offset<end||c->offset>f->size||c->size_original>f->size-c->offset)return 0;
  end=c->offset+c->size_original;}
 return 1;
}

/* ---- stored manifest model ---- */
static int manifest_name(char out[PATHBUF],const char *game,uint32_t depot,const char *suffix){
 char name[64];snprintf(name,sizeof(name),"manifest-%u.bin%s",(unsigned)depot,suffix);return meta(out,game,name);
}
int install_manifest_save(const char *game,const SteamManifest *m){
 if(!game||!manifest_shape(m)||!m->depot_id){errno=EINVAL;return -1;}
 uint64_t strings=0;
 for(uint32_t i=0;i<m->file_count;++i){const SteamManifestFile *f=&m->files[i];if(!f->name){errno=EINVAL;return -1;}
  strings+=strlen(f->name)+1;if(f->link_target)strings+=strlen(f->link_target)+1;}
 if(strings>UINT32_MAX){errno=EFBIG;return -1;}
 char tmp[PATHBUF],final[PATHBUF],dir[PATHBUF];
 if(manifest_name(tmp,game,m->depot_id,".tmp")||manifest_name(final,game,m->depot_id,"")||join(dir,game,INSTALL_META))return -1;
 Out o;if(out_open(&o,tmp))return -1;
 unsigned char h[MANIFEST_HEADER];memset(h,0,sizeof(h));
 memcpy(h,"PS5MANI1",8);put(h+8,1,4);put(h+12,MANIFEST_HEADER,4);put(h+16,m->depot_id,4);put(h+20,m->filenames_encrypted?1:0,4);
 put(h+24,m->gid,8);put(h+32,m->creation_time,8);put(h+40,m->total_original,8);put(h+48,m->total_compressed,8);
 put(h+56,m->file_count,4);put(h+60,m->chunk_count,4);put(h+64,strings,8);
 out_put(&o,h,sizeof(h));
 uint32_t at=0;
 for(uint32_t i=0;i<m->file_count;++i){const SteamManifestFile *f=&m->files[i];unsigned char e[FILE_ENTRY];
  put(e,at,4);at+=(uint32_t)strlen(f->name)+1;
  if(f->link_target){put(e+4,at,4);at+=(uint32_t)strlen(f->link_target)+1;}else put(e+4,UINT32_MAX,4);
  put(e+8,f->size,8);put(e+16,f->flags,4);put(e+20,f->chunk_first,4);put(e+24,f->chunk_count,4);memcpy(e+28,f->sha_content,20);
  out_put(&o,e,sizeof(e));}
 for(uint32_t i=0;i<m->chunk_count;++i){const SteamChunkRef *c=&m->chunks[i];unsigned char e[CHUNK_ENTRY];
  memcpy(e,c->sha,20);put(e+20,c->checksum,4);put(e+24,c->offset,8);put(e+32,c->size_original,4);put(e+36,c->size_compressed,4);
  out_put(&o,e,sizeof(e));}
 for(uint32_t i=0;i<m->file_count;++i){const SteamManifestFile *f=&m->files[i];
  out_put(&o,f->name,strlen(f->name)+1);if(f->link_target)out_put(&o,f->link_target,strlen(f->link_target)+1);}
 return out_commit(&o,tmp,final,NULL,dir);
}
void install_manifest_release(SteamManifest *m){
 if(!m)return;memory_free(m->files);memory_free(m->chunks);memory_free(m->strings);memset(m,0,sizeof(*m));
}
int install_manifest_load(const char *game,uint32_t depot,SteamManifest *out){
 if(!game||!depot||!out){errno=EINVAL;return -1;}
 memset(out,0,sizeof(*out));
 char p[PATHBUF];if(manifest_name(p,game,depot,""))return -1;
 In r;int rc=in_open(&r,p);if(rc)return rc;
 unsigned char h[MANIFEST_HEADER];uint32_t *offsets=NULL;
 if(in_get(&r,h,sizeof(h)))goto bad;
 if(memcmp(h,"PS5MANI1",8)||get(h+8,4)!=1||get(h+12,4)!=MANIFEST_HEADER||get(h+16,4)!=depot||get(h+20,4)>1)goto bad;
 for(unsigned i=72;i<MANIFEST_HEADER;++i)if(h[i])goto bad;
 SteamManifest m;memset(&m,0,sizeof(m));
 m.depot_id=depot;m.filenames_encrypted=(uint8_t)get(h+20,4);m.gid=get(h+24,8);m.creation_time=get(h+32,8);
 m.total_original=get(h+40,8);m.total_compressed=get(h+48,8);m.file_count=(uint32_t)get(h+56,4);m.chunk_count=(uint32_t)get(h+60,4);
 uint64_t strings=get(h+64,8);
 if(m.file_count>STEAM_MANIFEST_MAX_FILES||m.chunk_count>STEAM_MANIFEST_MAX_CHUNKS||strings>UINT32_MAX||
    r.remaining!=(uint64_t)m.file_count*FILE_ENTRY+(uint64_t)m.chunk_count*CHUNK_ENTRY+strings||(m.file_count&&!strings))goto bad;
 m.strings_size=(size_t)strings;
 if((m.file_count&&!(m.files=memory_calloc(m.file_count,sizeof(*m.files))))||(m.chunk_count&&!(m.chunks=memory_calloc(m.chunk_count,sizeof(*m.chunks))))||
    (strings&&!(m.strings=memory_alloc((size_t)strings)))||(m.file_count&&!(offsets=memory_alloc((size_t)m.file_count*2*sizeof(uint32_t))))){
  int e=errno;install_manifest_release(&m);memory_free(offsets);in_close(&r);errno=e?e:ENOMEM;return -1;}
 for(uint32_t i=0;i<m.file_count;++i){unsigned char e[FILE_ENTRY];SteamManifestFile *f=&m.files[i];
  if(in_get(&r,e,sizeof(e)))goto bad_m;
  offsets[2*i]=(uint32_t)get(e,4);offsets[2*i+1]=(uint32_t)get(e+4,4);
  f->size=get(e+8,8);f->flags=(uint32_t)get(e+16,4);f->chunk_first=(uint32_t)get(e+20,4);f->chunk_count=(uint32_t)get(e+24,4);memcpy(f->sha_content,e+28,20);}
 for(uint32_t i=0;i<m.chunk_count;++i){unsigned char e[CHUNK_ENTRY];SteamChunkRef *c=&m.chunks[i];
  if(in_get(&r,e,sizeof(e)))goto bad_m;
  memcpy(c->sha,e,20);c->checksum=(uint32_t)get(e+20,4);c->offset=get(e+24,8);c->size_original=(uint32_t)get(e+32,4);c->size_compressed=(uint32_t)get(e+36,4);}
 if(strings&&in_get(&r,m.strings,(size_t)strings))goto bad_m;
 if(in_finish(&r))goto bad_m;
 if(strings&&m.strings[strings-1])goto bad_m;
 for(uint32_t i=0;i<m.file_count;++i){SteamManifestFile *f=&m.files[i];
  if(offsets[2*i]>=strings||(offsets[2*i+1]!=UINT32_MAX&&offsets[2*i+1]>=strings))goto bad_m;
  f->name=m.strings+offsets[2*i];f->link_target=offsets[2*i+1]==UINT32_MAX?NULL:m.strings+offsets[2*i+1];
  if(storage_relative_path_check(f->name))goto bad_m;
  if(f->chunk_count&&(f->chunk_first>m.chunk_count||f->chunk_count>m.chunk_count-f->chunk_first))goto bad_m;
  if(!file_layout(&m,f))goto bad_m;}
 memory_free(offsets);in_close(&r);*out=m;return 0;
 bad_m:install_manifest_release(&m);
 bad:memory_free(offsets);in_close(&r);errno=EBADMSG;return -1;
}

/* ---- verification ---- */
/* One read pass (verification, commit, move): buffer, cancel flag, progress. */
typedef struct {unsigned char *buf;size_t cap;atomic_int *cancelled;InstallProgressFn fn;void *ctx;int phase;uint64_t done,total,shown,read;} Pass;
static int pass_open(Pass *v,atomic_int *cancelled,InstallProgressFn fn,void *ctx,int phase){
 memset(v,0,sizeof(*v));v->cancelled=cancelled;v->fn=fn;v->ctx=ctx;v->phase=phase;
 /* Large sequential reads: 1 MiB (a whole typical chunk), 64 KiB when memory is short. */
 v->cap=VERIFY_BUF;v->buf=memory_alloc(v->cap);if(!v->buf){v->cap=IOBUF;v->buf=memory_alloc(v->cap);}
 return v->buf?0:-1;
}
static void pass_close(Pass *v){int e=errno;memory_free(v->buf);v->buf=NULL;errno=e;}
static int pass_stop(const Pass *v){if(v->cancelled&&atomic_load(v->cancelled)){errno=ECANCELED;return 1;}return 0;}
/* One call per read block (<= 1 MiB) or chunk: callers rate-limit what they display. */
static void pass_show(Pass *v,int force){
 if(!v->fn)return;if(v->done>v->total)v->total=v->done;
 if(force||v->done!=v->shown){v->shown=v->done;v->fn(v->ctx,v->phase,v->done,v->total);}
}
static void pass_add(Pass *v,uint64_t n){v->done+=n;v->read+=n;pass_show(v,0);}
/* Checks one file against its manifest entry. Returns 0 good, 1 damaged
 * (bad chunks flagged in mark; *whole set when bytes outside chunks or
 * the size are wrong), 2 missing, -1 IO error/cancel (ECANCELED). Chunks
 * whose bit is set in trust and that end at or before trust_end are not
 * read (verified earlier); bytes outside chunks are always read. Chunks
 * read and found good are set in good (if given) as soon as they are
 * hashed - also when the check stops later - and counted in *newly. */
static int check_file(const char *path,const SteamManifest *m,const SteamManifestFile *f,Pass *v,
                      unsigned char *mark,uint32_t *bad_chunks,int *whole,unsigned char *trust,uint64_t trust_end,uint32_t *newly){
 *whole=0;*bad_chunks=0;
 int fd=io_open(path,O_RDONLY|O_NOFOLLOW,0);if(fd<0)return (errno==ENOENT||errno==ENOTDIR||errno==ELOOP)?2:-1;
 struct stat st;int rc=0;unsigned char *buf=v->buf;size_t cap=v->cap;
 if(fstat(fd,&st)){rc=-1;goto done;}
 if(!S_ISREG(st.st_mode)){rc=2;goto done;}
 if((uint64_t)st.st_size!=f->size)*whole=1;
 uint64_t at=0;
 for(uint32_t k=0;k<=f->chunk_count;++k){
  const SteamChunkRef *c=k<f->chunk_count?&m->chunks[f->chunk_first+k]:NULL;
  uint64_t gap_end=c?c->offset:f->size;
  /* Bytes not covered by any chunk must read as zero. */
  while(!*whole&&at<gap_end){size_t n=gap_end-at>cap?cap:(size_t)(gap_end-at);
   if(pass_stop(v)){rc=-1;goto done;}
   if(io_pread(fd,buf,n,at)){if(errno==EIO){*whole=1;break;}rc=-1;goto done;}
   for(size_t i=0;i<n;++i)if(buf[i]){*whole=1;break;}at+=n;pass_add(v,n);}
  if(!c)break;
  if(pass_stop(v)){rc=-1;goto done;}
  int good=0;
  if(!*whole&&trust&&bit(trust,f->chunk_first+k)&&c->offset+c->size_original<=trust_end&&c->offset+c->size_original<=(uint64_t)st.st_size)good=1;
  else if(!*whole&&c->offset+c->size_original<=(uint64_t)st.st_size){
   Sha1 sha;sha1_init(&sha);unsigned char d[20];int ok=1;
   for(uint64_t done=0;done<c->size_original;){size_t n=c->size_original-done>cap?cap:(size_t)(c->size_original-done);
    if(done&&pass_stop(v)){rc=-1;goto done;}
    if(io_pread(fd,buf,n,c->offset+done)){if(errno!=EIO){rc=-1;goto done;}ok=0;break;}
    sha1_update(&sha,buf,n);done+=n;pass_add(v,n);}
   if(ok){sha1_final(&sha,d);if(!memcmp(d,c->sha,20)){good=1;if(trust&&!bit(trust,f->chunk_first+k)){set_bit(trust,f->chunk_first+k);if(newly)++*newly;}}}
  }
  if(!good){++*bad_chunks;if(mark)set_bit(mark,f->chunk_first+k);}
  at=c->offset+c->size_original;
 }
 if(*whole&&mark)for(uint32_t k=0;k<f->chunk_count;++k)set_bit(mark,f->chunk_first+k);
 if(*whole)*bad_chunks=f->chunk_count;
 rc=(*whole||*bad_chunks)?1:0;
 done:{int e=errno;close(fd);errno=e;}
 return rc;
}
void install_verify_free(InstallVerifyReport *r){if(!r)return;memory_free(r->bad_files);memory_free(r->bad_chunks);memset(r,0,sizeof(*r));}
/* Name indices of the later layers (depots installed after this one). */
typedef struct {const SteamManifest *m;uint32_t *v;} Layer;
static void layers_free(Layer *l,unsigned n){for(unsigned i=0;l&&i<n;++i)memory_free(l[i].v);memory_free(l);}
static Layer *layers_index(const SteamManifest *const *later,unsigned n){
 Layer *l=memory_calloc(n?n:1,sizeof(*l));if(!l)return NULL;
 for(unsigned i=0;i<n;++i){const SteamManifest *y=later[i];l[i].m=y;if(!y||!manifest_shape(y))continue;
  for(uint32_t k=0;k<y->file_count;++k)if(!y->files[k].name){errno=EINVAL;layers_free(l,n);return NULL;}
  if(!(l[i].v=memory_alloc(((size_t)y->file_count+1)*sizeof(uint32_t)))){layers_free(l,n);return NULL;}
  for(uint32_t k=0;k<y->file_count;++k)l[i].v[k]=k;heap_sort(l[i].v,y->file_count,by_name,y);}
 return l;
}
/* A non-directory entry that a later layer also writes as a non-directory. */
static int layered_over(const Layer *l,unsigned n,const SteamManifestFile *f){
 if(f->flags&STEAM_FILE_DIRECTORY)return 0;
 for(unsigned i=0;i<n;++i){if(!l[i].v)continue;uint32_t j=find_name(l[i].m,l[i].v,l[i].m->file_count,f->name,1);
  if(j!=UINT32_MAX&&!(l[i].m->files[j].flags&STEAM_FILE_DIRECTORY))return 1;}
 return 0;
}
/* "Sprawdź pliki" checkpoint ".ps5steam/check-<depot>.bin" (CRC trailer like every metadata file):
 * "PS5CHK01", version 1 @8, header 96 @12, depot @16, file_count @20, gid @24, chunk_count @32,
 * next file @36, later-layers key @40, saved UTC @48, files checked/missing/bad @56/@60/@64,
 * chunks bad @68, bytes checked @72, bytes bad @80, bitmap bytes (files @88, chunks @92), then the
 * damaged-file and damaged-chunk bitmaps. */
enum {CHECK_HEADER=96};
static int check_path(char out[PATHBUF],const char *game,uint32_t depot,const char *suffix){
 char name[64];snprintf(name,sizeof(name),"check-%u.bin%s",(unsigned)depot,suffix);return meta(out,game,name);
}
static uint64_t layers_key(const SteamManifest *const *later,unsigned n){
 uint64_t h=1469598103934665603ull;
 for(unsigned i=0;i<n;++i){const SteamManifest *y=later[i];uint64_t v[4]={y?y->depot_id:0,y?y->gid:0,y?y->file_count:0,y?y->chunk_count:0};
  for(unsigned k=0;k<4;++k)for(unsigned b=0;b<8;++b){h^=(v[k]>>(8*b))&255u;h*=1099511628211ull;}}
 return h;
}
static int checkpoint_save(const char *game,const SteamManifest *m,uint64_t key,uint32_t next,const InstallVerifyReport *r){
 char tmp[PATHBUF],final[PATHBUF],dir[PATHBUF];
 if(check_path(tmp,game,m->depot_id,".tmp")||check_path(final,game,m->depot_id,"")||join(dir,game,INSTALL_META))return -1;
 struct stat st;if(lstat(dir,&st)||!S_ISDIR(st.st_mode))return 0;   /* no metadata folder: nothing to resume into */
 unsigned char h[CHECK_HEADER];memset(h,0,sizeof(h));size_t fb=bitmap_bytes(m->file_count),cb=bitmap_bytes(m->chunk_count);
 memcpy(h,"PS5CHK01",8);put(h+8,1,4);put(h+12,CHECK_HEADER,4);put(h+16,m->depot_id,4);put(h+20,m->file_count,4);put(h+24,m->gid,8);
 put(h+32,m->chunk_count,4);put(h+36,next,4);put(h+40,key,8);put(h+48,now_utc(),8);put(h+56,r->files_checked,4);put(h+60,r->files_missing,4);
 put(h+64,r->files_bad,4);put(h+68,r->chunks_bad,4);put(h+72,r->bytes_checked,8);put(h+80,r->bytes_bad,8);put(h+88,fb,4);put(h+92,cb,4);
 Out o;if(out_open(&o,tmp))return -1;
 out_put(&o,h,sizeof(h));out_put(&o,r->bad_files,fb);out_put(&o,r->bad_chunks,cb);
 return out_commit(&o,tmp,final,NULL,dir);
}
/* Next file index to check (0 = from the start: no, stale or foreign checkpoint). */
static uint32_t checkpoint_load(const char *game,const SteamManifest *m,uint64_t key,InstallVerifyReport *r){
 char p[PATHBUF];if(check_path(p,game,m->depot_id,""))return 0;
 In in;if(in_open(&in,p))return 0;
 unsigned char h[CHECK_HEADER];size_t fb=bitmap_bytes(m->file_count),cb=bitmap_bytes(m->chunk_count);uint64_t now=now_utc();uint32_t next=0;
 if(in_get(&in,h,sizeof(h))||memcmp(h,"PS5CHK01",8)||get(h+8,4)!=1||get(h+12,4)!=CHECK_HEADER||get(h+16,4)!=m->depot_id||get(h+20,4)!=m->file_count||
    get(h+24,8)!=m->gid||get(h+32,4)!=m->chunk_count||get(h+40,8)!=key||get(h+88,4)!=fb||get(h+92,4)!=cb||get(h+36,4)>m->file_count||
    get(h+48,8)>now+60u||now-get(h+48,8)>INSTALL_CHECKPOINT_MAX_AGE||in_get(&in,r->bad_files,fb)||in_get(&in,r->bad_chunks,cb)||in_finish(&in)){
  memset(r->bad_files,0,fb);memset(r->bad_chunks,0,cb);in_close(&in);return 0;}
 in_close(&in);
 next=(uint32_t)get(h+36,4);r->files_checked=(uint32_t)get(h+56,4);r->files_missing=(uint32_t)get(h+60,4);r->files_bad=(uint32_t)get(h+64,4);
 r->chunks_bad=(uint32_t)get(h+68,4);r->bytes_checked=get(h+72,8);r->bytes_bad=get(h+80,8);
 return next;
}
static void checkpoint_drop(const char *game,uint32_t depot){char p[PATHBUF];if(!check_path(p,game,depot,""))(void)unlink_regular(p);}
int install_verify_discard(const char *game_dir){
 if(!game_dir){errno=EINVAL;return -1;}
 char dir[PATHBUF],p[PATHBUF];if(join(dir,game_dir,INSTALL_META))return -1;
 DIR *d=opendir(dir);if(!d)return errno==ENOENT?0:-1;
 int rc=0;unsigned seen=0;struct dirent *e;
 while((e=readdir(d))&&seen++<INSTALL_SCAN_MAX_ENTRIES){
  if(strncmp(e->d_name,"check-",6))continue;
  if(join(p,dir,e->d_name)||unlink_regular(p)){rc=-1;break;}}
 {int x=errno;closedir(d);errno=x;}
 return rc;
}
int install_verify(const char *game,const SteamManifest *m,atomic_int *cancelled,InstallVerifyReport *out){return install_verify_layered(game,m,NULL,0,cancelled,out);}
int install_verify_layered(const char *game,const SteamManifest *m,const SteamManifest *const *later,unsigned later_count,atomic_int *cancelled,InstallVerifyReport *out){
 InstallVerifyOptions o;memset(&o,0,sizeof(o));o.cancelled=cancelled;return install_verify_ex(game,m,later,later_count,&o,out);
}
int install_verify_ex(const char *game,const SteamManifest *m,const SteamManifest *const *later,unsigned later_count,const InstallVerifyOptions *opt,InstallVerifyReport *out){
 if(!game||!out||!manifest_shape(m)||(later_count&&!later)){errno=EINVAL;return -1;}
 InstallVerifyOptions none;memset(&none,0,sizeof(none));if(!opt)opt=&none;
 memset(out,0,sizeof(*out));
 out->file_count=m->file_count;out->chunk_count=m->chunk_count;
 out->bad_files=memory_calloc(bitmap_bytes(m->file_count)+1,1);out->bad_chunks=memory_calloc(bitmap_bytes(m->chunk_count)+1,1);
 Pass v;int popen=pass_open(&v,opt->cancelled,opt->progress,opt->ctx,INSTALL_PROGRESS_CHECK);Layer *layers=later_count?layers_index(later,later_count):NULL;
 if(!out->bad_files||!out->bad_chunks||popen||(later_count&&!layers)){int e=errno;if(!popen)pass_close(&v);layers_free(layers,later_count);install_verify_free(out);errno=e?e:ENOMEM;return -1;}
 uint64_t key=layers_key(later,later_count);uint32_t start=0;
 if(opt->checkpoint){start=checkpoint_load(game,m,key,out);if(start)stage(ST_CHECK_RESUMED,start);}
 /* Progress total: every regular file this depot owns on disk (the same units as bytes_checked). */
 for(uint32_t i=0;i<m->file_count;++i){const SteamManifestFile *f=&m->files[i];
  if(!f->name||(f->flags&(STEAM_FILE_SYMLINK|STEAM_FILE_DIRECTORY))||(layers&&layered_over(layers,later_count,f)))continue;v.total+=f->size;}
 v.done=out->bytes_checked;pass_show(&v,1);
 int rc=0;uint32_t i=start;uint64_t since=0;
 for(;i<m->file_count;++i){
  const SteamManifestFile *f=&m->files[i];char p[PATHBUF];
  if(!f->name||storage_relative_path_check(f->name)||join(p,game,f->name)){errno=EINVAL;rc=-1;break;}
  if(f->flags&STEAM_FILE_SYMLINK)continue;
  if(layers&&layered_over(layers,later_count,f))continue;   /* a later depot's copy is the one on disk */
  if(f->flags&STEAM_FILE_DIRECTORY){struct stat st;if(lstat(p,&st)||!S_ISDIR(st.st_mode)){set_bit(out->bad_files,i);++out->files_missing;}continue;}
  if(!file_layout(m,f)){errno=EINVAL;rc=-1;break;}
  uint64_t before=v.read;
  uint32_t bad=0;int whole=0;int c=check_file(p,m,f,&v,out->bad_chunks,&bad,&whole,NULL,0,NULL);
  if(c<0){ /* this file is checked again from its start: drop its partial marks */
   int e=errno;for(uint32_t k=0;k<f->chunk_count;++k)clear_bit(out->bad_chunks,f->chunk_first+k);errno=e;rc=-1;break;}
  ++out->files_checked;out->bytes_checked+=f->size;
  if(c==2){++out->files_missing;set_bit(out->bad_files,i);for(uint32_t k=0;k<f->chunk_count;++k)set_bit(out->bad_chunks,f->chunk_first+k);
   out->chunks_bad+=f->chunk_count;out->bytes_bad+=f->size;}
  else if(c==1){++out->files_bad;set_bit(out->bad_files,i);out->chunks_bad+=bad;
   if(whole)out->bytes_bad+=f->size;else for(uint32_t k=0;k<f->chunk_count;++k)if(bit(out->bad_chunks,f->chunk_first+k))out->bytes_bad+=m->chunks[f->chunk_first+k].size_original;}
  v.done=out->bytes_checked;pass_show(&v,0);
  since+=v.read-before;
  if(opt->checkpoint&&since>=INSTALL_CHECKPOINT_BYTES){since=0;(void)checkpoint_save(game,m,key,i+1,out);}
 }
 if(!rc)pass_show(&v,1);
 pass_close(&v);{int e=errno;layers_free(layers,later_count);errno=e;}
 if(rc){int e=errno;
  /* Interrupted: the files finished so far are not read again by the next (resumed) check. */
  if(opt->checkpoint&&i>start&&!checkpoint_save(game,m,key,i,out))stage(ST_CHECKPOINT,i);
  install_verify_free(out);if(e!=ECANCELED)failure(ST_VERIFY,e);errno=e;return -1;}
 if(opt->checkpoint)checkpoint_drop(game,m->depot_id);
 stage(ST_VERIFY,out->chunks_bad);
 return (out->files_missing||out->files_bad)?1:0;
}

/* ---- plans ---- */
/* Resolves a link target relative to the link's directory inside the depot. */
static int resolve_link(const char *link,const char *target,char out[PATHBUF]){
 if(!target||!target[0]||target[0]=='/'||target[0]=='\\'||(target[0]&&target[1]==':'))return -1;
 size_t n=strlen(link);while(n&&link[n-1]!='/')--n;if(n)--n; /* parent directory (without '/') */
 memcpy(out,link,n);out[n]=0;
 for(const char *s=target;*s;){
  const char *e=s;while(*e&&*e!='/'&&*e!='\\')++e;size_t k=(size_t)(e-s);
  if(k==2&&s[0]=='.'&&s[1]=='.'){if(!n)return -1;while(n&&out[n-1]!='/')--n;if(n)--n;out[n]=0;}
  else if(k&&!(k==1&&s[0]=='.')){if(n+k+2>=PATHBUF)return -1;if(n)out[n++]='/';memcpy(out+n,s,k);n+=k;out[n]=0;}
  s=*e?e+1:e;
 }
 return n?0:-1;
}
static int same_content(const SteamManifest *a,const SteamManifestFile *x,const SteamManifest *b,const SteamManifestFile *y){
 static const unsigned char zero[20];
 if(x->size!=y->size||((x->flags^y->flags)&(STEAM_FILE_DIRECTORY|STEAM_FILE_SYMLINK)))return 0;
 if(memcmp(x->sha_content,zero,20)&&!memcmp(x->sha_content,y->sha_content,20))return 1;
 if(x->chunk_count!=y->chunk_count)return 0;
 for(uint32_t k=0;k<x->chunk_count;++k){const SteamChunkRef *c=&a->chunks[x->chunk_first+k],*d=&b->chunks[y->chunk_first+k];
  if(c->offset!=d->offset||c->size_original!=d->size_original||memcmp(c->sha,d->sha,20))return 0;}
 return 1;
}
void install_plan_free(InstallPlan *p){
 if(!p)return;memory_free(p->file_action);memory_free(p->chunk_source);memory_free(p->link_target);memory_free(p->previous_by_chunk);memory_free(p->removed);
 memset(p,0,sizeof(*p));
}
int install_plan_build(const SteamManifest *t,const SteamManifest *prev,const InstallVerifyReport *damage,const char *game,uint32_t block,InstallPlan *p){
 if(!p){errno=EINVAL;return -1;}
 memset(p,0,sizeof(*p));p->error_file=UINT32_MAX;
 uint32_t *names=NULL,*prev_names=NULL,*shas=NULL,*tchunks=NULL,tchunk_count=0,ns=0;int bad=0,pe=0,pn=0,perr=0;uint32_t pf=UINT32_MAX;
#define FAIL(code,file,name_error,err) do{pe=(code);pf=(file);pn=(name_error);perr=(err);goto fail;}while(0)
 if(!game||game[0]!='/'||!manifest_shape(t)||(prev&&!manifest_shape(prev)))FAIL(INSTALL_PLAN_MANIFEST,UINT32_MAX,0,EINVAL);
 if(prev&&prev->depot_id!=t->depot_id)FAIL(INSTALL_PLAN_DEPOT,UINT32_MAX,0,EINVAL);
 if(damage&&(!prev||damage->file_count!=prev->file_count||damage->chunk_count!=prev->chunk_count||!damage->bad_files||!damage->bad_chunks))
  FAIL(INSTALL_PLAN_MANIFEST,UINT32_MAX,0,EINVAL);
 p->target=t;p->previous=prev;p->depot_id=t->depot_id;p->target_gid=t->gid;
 uint32_t fc=t->file_count,cc=t->chunk_count;size_t base=strlen(game);
 p->file_action=memory_calloc((size_t)fc+1,1);p->link_target=memory_alloc(((size_t)fc+1)*sizeof(uint32_t));
 p->chunk_source=memory_alloc(((size_t)cc+1)*sizeof(uint32_t));names=memory_alloc(((size_t)fc+1)*sizeof(uint32_t));
 if(!p->file_action||!p->link_target||!p->chunk_source||!names)goto nomem;
 for(uint32_t i=0;i<cc;++i)p->chunk_source[i]=INSTALL_CHUNK_DOWNLOAD;
 /* Target validation: names, reserved metadata dir, path length, chunk layout. */
 for(uint32_t i=0;i<fc;++i){
  const SteamManifestFile *f=&t->files[i];p->link_target[i]=UINT32_MAX;names[i]=i;
  if(!f->name){FAIL(INSTALL_PLAN_MANIFEST,i,0,EINVAL);}
  int ne=storage_relative_path_check(f->name);
  if(ne==STORAGE_NAME_PATH_TOO_LONG){FAIL(INSTALL_PLAN_PATH_TOO_LONG,i,ne,ENAMETOOLONG);}
  if(ne){FAIL(INSTALL_PLAN_NAME,i,ne,EINVAL);}
  if(base+1+strlen(f->name)>=PATHBUF){FAIL(INSTALL_PLAN_PATH_TOO_LONG,i,STORAGE_NAME_PATH_TOO_LONG,ENAMETOOLONG);}
  size_t first=strcspn(f->name,"/");char head[sizeof(INSTALL_META)];
  if(first==sizeof(INSTALL_META)-1){memcpy(head,f->name,first);head[first]=0;
   if(!storage_name_compare_fold(head,INSTALL_META)){FAIL(INSTALL_PLAN_RESERVED,i,0,EINVAL);}}
  if(((f->flags&STEAM_FILE_DIRECTORY)&&f->chunk_count)||!file_layout(t,f)){FAIL(INSTALL_PLAN_MANIFEST,i,0,EINVAL);}
 }
 tchunks=chunk_index(t,&tchunk_count,&bad);
 if(!tchunks){if(bad)FAIL(INSTALL_PLAN_MANIFEST,UINT32_MAX,0,EINVAL);goto nomem;}
 memory_free(tchunks);tchunks=NULL;
 /* Case-insensitive collisions (exFAT), including a file used as a parent directory. */
 heap_sort(names,fc,by_name,t);
 for(uint32_t i=1;i<fc;++i)if(!storage_name_compare_fold(t->files[names[i-1]].name,t->files[names[i]].name)){
  uint32_t f=names[i-1]>names[i]?names[i-1]:names[i];FAIL(INSTALL_PLAN_COLLISION,f,0,EEXIST);}
 for(uint32_t i=0;i<fc;++i){
  const char *name=t->files[i].name;char prefix[PATHBUF];
  for(size_t k=0;name[k];++k)if(name[k]=='/'){memcpy(prefix,name,k);prefix[k]=0;
   uint32_t j=find_name(t,names,fc,prefix,1);
   if(j!=UINT32_MAX&&!(t->files[j].flags&STEAM_FILE_DIRECTORY)){FAIL(INSTALL_PLAN_COLLISION,i,0,EEXIST);}}
 }
 if(prev){
  for(uint32_t i=0;i<prev->file_count;++i)if(!prev->files[i].name||(prev->files[i].chunk_count&&!file_layout(prev,&prev->files[i]))){FAIL(INSTALL_PLAN_MANIFEST,UINT32_MAX,0,EINVAL);}
  p->previous_by_chunk=chunk_index(prev,&p->previous_by_chunk_count,&bad);
  if(!p->previous_by_chunk){if(bad)FAIL(INSTALL_PLAN_MANIFEST,UINT32_MAX,0,EINVAL);goto nomem;}
  prev_names=memory_alloc(((size_t)prev->file_count+1)*sizeof(uint32_t));shas=memory_alloc(((size_t)prev->chunk_count+1)*sizeof(uint32_t));
  if(!prev_names||!shas)goto nomem;
  for(uint32_t i=0;i<prev->file_count;++i)prev_names[i]=i;
  heap_sort(prev_names,prev->file_count,by_name,prev);
  /* Reusable chunks: regular files, not damaged. */
  for(uint32_t v=0;v<p->previous_by_chunk_count;++v){uint32_t i=p->previous_by_chunk[v];const SteamManifestFile *f=&prev->files[i];
   if(f->flags&(STEAM_FILE_DIRECTORY|STEAM_FILE_SYMLINK))continue;
   for(uint32_t k=0;k<f->chunk_count;++k){uint32_t c=f->chunk_first+k;if(!damage||!bit(damage->bad_chunks,c))shas[ns++]=c;}}
  heap_sort(shas,ns,by_sha,prev);
 }
 uint64_t extra=0;
 for(uint32_t i=0;i<fc;++i){
  const SteamManifestFile *f=&t->files[i];
  if(f->flags&STEAM_FILE_DIRECTORY){p->file_action[i]=INSTALL_FILE_DIRECTORY;++p->directories;continue;}
  if(f->flags&STEAM_FILE_SYMLINK){
   char resolved[PATHBUF];uint32_t j=UINT32_MAX;
   if(!resolve_link(f->name,f->link_target,resolved))j=find_name(t,names,fc,resolved,1);
   if(j!=UINT32_MAX&&j!=i&&!(t->files[j].flags&(STEAM_FILE_DIRECTORY|STEAM_FILE_SYMLINK))){
    p->file_action[i]=INSTALL_FILE_LINK_COPY;p->link_target[i]=j;++p->links_copy;extra=add_sat(extra,round_up(t->files[j].size,block));}
   else{p->file_action[i]=INSTALL_FILE_LINK_SKIP;++p->links_skipped;}
   continue;
  }
  uint32_t old=prev?find_name(prev,prev_names,prev->file_count,f->name,0):UINT32_MAX;
  if(old!=UINT32_MAX&&same_content(t,f,prev,&prev->files[old])){
   int damaged=0;
   if(damage){damaged=bit(damage->bad_files,old);for(uint32_t k=0;!damaged&&k<prev->files[old].chunk_count;++k)damaged=bit(damage->bad_chunks,prev->files[old].chunk_first+k);}
   if(!damaged){p->file_action[i]=INSTALL_FILE_KEEP;++p->files_keep;continue;}
  }
  p->file_action[i]=INSTALL_FILE_WRITE;++p->files_write;if(old==UINT32_MAX)++p->files_new;
  p->write_bytes=add_sat(p->write_bytes,f->size);extra=add_sat(extra,round_up(f->size,block));
  for(uint32_t k=0;k<f->chunk_count;++k){
   uint32_t c=f->chunk_first+k;const SteamChunkRef *ref=&t->chunks[c];uint32_t src=INSTALL_CHUNK_DOWNLOAD;
   if(ns){uint32_t lo=0,hi=ns;while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(memcmp(prev->chunks[shas[mid]].sha,ref->sha,20)<0)lo=mid+1;else hi=mid;}
    for(;lo<ns&&!memcmp(prev->chunks[shas[lo]].sha,ref->sha,20);++lo)if(prev->chunks[shas[lo]].size_original==ref->size_original){src=shas[lo];break;}}
   p->chunk_source[c]=src;
   if(src==INSTALL_CHUNK_DOWNLOAD){++p->chunks_download;p->download_bytes=add_sat(p->download_bytes,ref->size_compressed);}
   else{++p->chunks_reuse;p->reuse_bytes=add_sat(p->reuse_bytes,ref->size_original);}
  }
 }
 if(prev){
  p->removed=memory_alloc(((size_t)prev->file_count+1)*sizeof(uint32_t));if(!p->removed)goto nomem;
  for(uint32_t i=0;i<prev->file_count;++i)if(find_name(t,names,fc,prev->files[i].name,0)==UINT32_MAX)p->removed[p->removed_count++]=i;
 }
 /* Metadata: journal bitmap + stored manifest model, plus 1 MiB slack. */
 uint64_t meta_bytes=bitmap_bytes(cc)+(uint64_t)fc*(FILE_ENTRY+64)+(uint64_t)cc*CHUNK_ENTRY+(1u<<20);
 p->required_bytes=add_sat(extra,round_up(meta_bytes,block));
 memory_free(names);memory_free(prev_names);memory_free(shas);
 stage(ST_PLAN,p->files_write);
 return 0;
 nomem:pe=INSTALL_PLAN_MEMORY;perr=errno?errno:ENOMEM;
 fail:memory_free(names);memory_free(prev_names);memory_free(shas);memory_free(tchunks);install_plan_free(p);
 p->error=pe;p->error_file=pf;p->name_error=pn;failure(ST_PLAN,perr);errno=perr;
 return -1;
#undef FAIL
}
/* Entry i of p is written by a later depot (DepotDownloader: the last depot
 * wins): nothing of it is downloaded, staged or committed here. */
static void plan_shadow(InstallPlan *p,uint32_t i){
 const SteamManifest *t=p->target;const SteamManifestFile *f=&t->files[i];int a=p->file_action[i];
 if(a==INSTALL_FILE_SHADOWED||a==INSTALL_FILE_DIRECTORY)return;
 if(a==INSTALL_FILE_WRITE){
  --p->files_write;p->write_bytes-=p->write_bytes<f->size?p->write_bytes:f->size;
  int was_new=1;for(uint32_t k=0;p->previous&&was_new&&k<p->previous->file_count;++k)was_new=strcmp(p->previous->files[k].name,f->name)!=0;
  if(was_new&&p->files_new)--p->files_new;
  for(uint32_t k=0;k<f->chunk_count;++k){uint32_t c=f->chunk_first+k;const SteamChunkRef *r=&t->chunks[c];
   if(p->chunk_source[c]==INSTALL_CHUNK_DOWNLOAD){--p->chunks_download;p->download_bytes-=p->download_bytes<r->size_compressed?p->download_bytes:r->size_compressed;}
   else{--p->chunks_reuse;p->reuse_bytes-=p->reuse_bytes<r->size_original?p->reuse_bytes:r->size_original;}
   p->chunk_source[c]=INSTALL_CHUNK_DOWNLOAD;}
 }else if(a==INSTALL_FILE_KEEP)--p->files_keep;
 else if(a==INSTALL_FILE_LINK_COPY){--p->links_copy;p->link_target[i]=UINT32_MAX;}
 else if(a==INSTALL_FILE_LINK_SKIP)--p->links_skipped;
 p->file_action[i]=INSTALL_FILE_SHADOWED;++p->files_shadowed;
 /* A link copy of the shadowed file would copy data this depot never wrote. */
 for(uint32_t k=0;k<t->file_count;++k)if(p->file_action[k]==INSTALL_FILE_LINK_COPY&&p->link_target[k]==i){
  p->file_action[k]=INSTALL_FILE_LINK_SKIP;p->link_target[k]=UINT32_MAX;--p->links_copy;++p->links_skipped;}
}
/* Shadows the entries of p that `later` (a depot after p's) writes too; a
 * file in one depot and a directory of the same name in the other is a
 * collision (EEXIST, plan error COLLISION on p). */
static int shadow_by(InstallPlan *p,const SteamManifest *y,InstallPlan *blame){
 const SteamManifest *x=p->target;
 uint32_t *v=memory_alloc(((size_t)y->file_count+1)*sizeof(uint32_t));if(!v)return -1;
 for(uint32_t i=0;i<y->file_count;++i){if(!y->files[i].name){memory_free(v);errno=EINVAL;return -1;}v[i]=i;}
 heap_sort(v,y->file_count,by_name,y);
 for(uint32_t i=0;i<x->file_count;++i){
  uint32_t j=find_name(y,v,y->file_count,x->files[i].name,1);if(j==UINT32_MAX)continue;
  int xd=(x->files[i].flags&STEAM_FILE_DIRECTORY)!=0,yd=(y->files[j].flags&STEAM_FILE_DIRECTORY)!=0;
  if(xd&&yd)continue;   /* the same directory in two depots */
  if(xd!=yd){memory_free(v);blame->error=INSTALL_PLAN_COLLISION;blame->error_file=blame==p?i:j;failure(ST_PLAN,EEXIST);errno=EEXIST;return -1;}
  plan_shadow(p,i);
 }
 memory_free(v);return 0;
}
int install_plan_shadow(InstallPlan *plan,const SteamManifest *later){
 if(!plan||!plan->target||!plan->file_action||!manifest_shape(later)){errno=EINVAL;return -1;}
 return shadow_by(plan,later,plan);
}
int install_plans_check(InstallPlan *const *plans,unsigned count){
 if(!plans&&count){errno=EINVAL;return -1;}
 for(unsigned a=0;a<count;++a)if(!plans[a]||!plans[a]->target||!plans[a]->file_action){errno=EINVAL;return -1;}
 for(unsigned a=0;a<count;++a)for(unsigned b=a+1;b<count;++b)if(shadow_by(plans[a],plans[b]->target,plans[b]))return -1;
 /* Drop removals of paths written by another depot (file moved between depots). */
 for(unsigned a=0;a<count;++a){
  InstallPlan *p=plans[a];if(!p->previous||!p->removed_count)continue;
  for(unsigned b=0;b<count;++b){
   if(a==b)continue;const SteamManifest *y=plans[b]->target;
   uint32_t *v=memory_alloc(((size_t)y->file_count+1)*sizeof(uint32_t));if(!v)return -1;
   for(uint32_t i=0;i<y->file_count;++i)v[i]=i;heap_sort(v,y->file_count,by_name,y);
   uint32_t kept=0;
   for(uint32_t r=0;r<p->removed_count;++r){uint32_t i=p->removed[r];
    if(find_name(y,v,y->file_count,p->previous->files[i].name,1)==UINT32_MAX)p->removed[kept++]=i;}
   p->removed_count=kept;memory_free(v);
  }
 }
 return 0;
}
unsigned install_plan_error_key(int e){
 static const unsigned short key[INSTALL_PLAN_ERROR_COUNT]={I18N_MOD_INSTALL_PLAN_OK,I18N_MOD_INSTALL_PLAN_NAME,
  I18N_MOD_INSTALL_PLAN_COLLISION,I18N_MOD_INSTALL_PLAN_PATH_TOO_LONG,I18N_MOD_INSTALL_PLAN_RESERVED,
  I18N_MOD_INSTALL_PLAN_MANIFEST,I18N_MOD_INSTALL_PLAN_MEMORY,I18N_MOD_INSTALL_PLAN_DEPOT};
 return e>=0&&e<INSTALL_PLAN_ERROR_COUNT?key[e]:I18N_MOD_INSTALL_PLAN_UNKNOWN;
}
const char *install_plan_error_text(int e){return i18n_text(install_plan_error_key(e));}

/* "PS5SKIP1", version 1 @8, count @12, build @16, then count u32 depot ids (CRC trailer). */
int install_skipped_load(const char *game,uint32_t *build,uint32_t *depots,unsigned capacity,unsigned *count){
 if(!game||!build||!count||(!depots&&capacity)){errno=EINVAL;return -1;}
 *count=0;*build=0;char p[PATHBUF];if(meta(p,game,"skipped.bin"))return -1;
 In r;int rc=in_open(&r,p);if(rc>0)return 0;if(rc<0)return errno==EBADMSG||errno==EINVAL?0:-1;
 unsigned char h[20];uint32_t n=0;
 if(in_get(&r,h,sizeof(h))||memcmp(h,"PS5SKIP1",8)||get(h+8,4)!=1||(n=(uint32_t)get(h+12,4))>INSTALL_MAX_DEPOTS||r.remaining!=(uint64_t)n*4u){in_close(&r);return 0;}
 uint32_t ids[INSTALL_MAX_DEPOTS];
 for(uint32_t i=0;i<n;++i){unsigned char b[4];if(in_get(&r,b,4)){in_close(&r);return 0;}ids[i]=(uint32_t)get(b,4);}
 if(in_finish(&r)){in_close(&r);return 0;}
 in_close(&r);
 for(uint32_t i=0;i<n&&i<capacity;++i)depots[i]=ids[i];
 *count=n<capacity?n:capacity;*build=(uint32_t)get(h+16,4);return 0;
}
int install_skipped_save(const char *game,uint32_t build,const uint32_t *depots,unsigned count){
 if(!game||(!depots&&count)||count>INSTALL_MAX_DEPOTS){errno=EINVAL;return -1;}
 char tmp[PATHBUF],final[PATHBUF],dir[PATHBUF];
 if(meta(final,game,"skipped.bin")||meta(tmp,game,"skipped.bin.tmp")||join(dir,game,INSTALL_META))return -1;
 if(!count)return unlink_regular(final);
 unsigned char h[20];memcpy(h,"PS5SKIP1",8);put(h+8,1,4);put(h+12,count,4);put(h+16,build,4);
 Out o;if(out_open(&o,tmp))return -1;out_put(&o,h,sizeof(h));
 for(unsigned i=0;i<count;++i){unsigned char b[4];put(b,depots[i],4);out_put(&o,b,4);}
 return out_commit(&o,tmp,final,NULL,dir);
}
/* The installed version travels with the directory, independently of private preferences. */
enum {BRANCH_HEADER=8+STEAM_BRANCH_BYTES,BRANCH_SOURCE=9,BRANCH_BYTES=BRANCH_HEADER+BRANCH_SOURCE*INSTALL_MAX_DEPOTS};
int install_branch_load(const char *game,InstallBranch *out){
 char p[PATHBUF];if(meta(p,game,"branch.bin"))return -1;
 In r;int rc=in_open(&r,p);if(rc)return rc;
 unsigned char b[BRANCH_BYTES];
 int bad=in_get(&r,b,sizeof(b))||in_finish(&r)||memcmp(b,"PS5BRCH1",8)||!steam_branch_valid((char *)b+8);
 in_close(&r);if(bad){errno=EBADMSG;return -1;}
 strcpy(out->name,(char *)b+8);
 for(unsigned i=0;i<INSTALL_MAX_DEPOTS;++i){
  const unsigned char *src=b+BRANCH_HEADER+BRANCH_SOURCE*i;
  out->shared[i]=(InstallDepotSource){(uint32_t)get(src,4),(uint32_t)get(src+4,4),src[8]};
 }
 return 0;
}
int install_branch_save(const char *game,const InstallBranch *branch){
 char tmp[PATHBUF],final[PATHBUF],dir[PATHBUF];
 if(meta(final,game,"branch.bin")||meta(tmp,game,"branch.bin.tmp")||join(dir,game,INSTALL_META))return -1;
 if(!branch->name[0])return unlink_regular(final);
 if(!steam_branch_valid(branch->name)){errno=EINVAL;return -1;}
 unsigned char b[BRANCH_BYTES]={0};memcpy(b,"PS5BRCH1",8);strcpy((char *)b+8,branch->name);
 for(unsigned i=0;i<INSTALL_MAX_DEPOTS;++i){
  unsigned char *dst=b+BRANCH_HEADER+BRANCH_SOURCE*i;const InstallDepotSource *src=&branch->shared[i];
  put(dst,src->depot_id,4);put(dst+4,src->owner,4);dst[8]=src->public_manifest;
 }
 Out o;if(out_open(&o,tmp))return -1;out_put(&o,b,sizeof(b));
 return out_commit(&o,tmp,final,NULL,dir);
}

/* ---- per-install Steam options (night 2026-11-15 L2, docs/STEAM_INSTALL_L2.md) ----
 * "PS5OPTS1", u32 version 1, u32 steam_path, u32 dlc_off_count, u32 dlc_off[count], CRC-32 trailer. */
int install_options_dlc_off(const InstallOptions *o,uint32_t dlc){
 if(!o||!dlc)return 0;for(uint32_t i=0;i<o->dlc_off_count&&i<INSTALL_DLC_OFF_MAX;++i)if(o->dlc_off[i]==dlc)return 1;return 0;
}
int install_options_set_dlc(InstallOptions *o,uint32_t dlc,int enabled){
 if(!o||!dlc||o->dlc_off_count>INSTALL_DLC_OFF_MAX){errno=EINVAL;return -1;}
 uint32_t k=0;for(uint32_t i=0;i<o->dlc_off_count;++i)if(o->dlc_off[i]!=dlc)o->dlc_off[k++]=o->dlc_off[i];
 if(!enabled){if(k>=INSTALL_DLC_OFF_MAX){errno=ENOSPC;return -1;}o->dlc_off[k++]=dlc;}
 for(uint32_t i=k;i<INSTALL_DLC_OFF_MAX;++i)o->dlc_off[i]=0;o->dlc_off_count=k;return 0;
}
int install_options_load(const char *game,InstallOptions *out){
 if(!game||!out){errno=EINVAL;return -1;}
 memset(out,0,sizeof(*out));char p[PATHBUF];if(meta(p,game,"options.bin"))return -1;
 In r;int rc=in_open(&r,p);if(rc>0)return 0;if(rc<0)return errno==EBADMSG||errno==EINVAL?0:-1;
 unsigned char h[20];uint32_t n=0;InstallOptions o;memset(&o,0,sizeof(o));
 if(in_get(&r,h,sizeof(h))||memcmp(h,"PS5OPTS1",8)||get(h+8,4)!=1||(n=(uint32_t)get(h+16,4))>INSTALL_DLC_OFF_MAX||r.remaining!=(uint64_t)n*4u){in_close(&r);return 0;}
 o.steam_path=(uint32_t)get(h+12,4);if(o.steam_path>INSTALL_STEAM_PATH_OFF)o.steam_path=INSTALL_STEAM_PATH_UNSET;
 for(uint32_t i=0;i<n;++i){unsigned char b[4];if(in_get(&r,b,4)){in_close(&r);return 0;}uint32_t id=(uint32_t)get(b,4);
  if(id&&!install_options_dlc_off(&o,id))o.dlc_off[o.dlc_off_count++]=id;}
 if(in_finish(&r)){in_close(&r);return 0;}
 in_close(&r);*out=o;return 0;
}
int install_options_save(const char *game,const InstallOptions *o){
 if(!game||!o||o->dlc_off_count>INSTALL_DLC_OFF_MAX||o->steam_path>INSTALL_STEAM_PATH_OFF){errno=EINVAL;return -1;}
 char tmp[PATHBUF],final[PATHBUF],dir[PATHBUF];
 if(meta(final,game,"options.bin")||meta(tmp,game,"options.bin.tmp")||join(dir,game,INSTALL_META))return -1;
 if(!o->dlc_off_count&&o->steam_path==INSTALL_STEAM_PATH_UNSET)return unlink_regular(final);
 if(ensure_dir(dir))return -1;
 unsigned char h[20];memcpy(h,"PS5OPTS1",8);put(h+8,1,4);put(h+12,o->steam_path,4);put(h+16,o->dlc_off_count,4);
 Out w;if(out_open(&w,tmp))return -1;out_put(&w,h,sizeof(h));
 for(uint32_t i=0;i<o->dlc_off_count;++i){unsigned char b[4];put(b,o->dlc_off[i],4);out_put(&w,b,4);}
 return out_commit(&w,tmp,final,NULL,dir);
}

/* ---- one spelling per folder (Playden #544) ---- */
/* 1 when a[0..n) and b[0..n) are the same name up to ASCII case (rewritable in place). */
static int ascii_case_eq(const char *a,const char *b,size_t n){
 for(size_t i=0;i<n;++i){unsigned char x=(unsigned char)a[i],y=(unsigned char)b[i];
  if(x>='A'&&x<='Z')x=(unsigned char)(x+32);if(y>='A'&&y<='Z')y=(unsigned char)(y+32);if(x!=y)return 0;}
 return 1;
}
/* Spelling of folder prefix name[0..n) in a reference manifest (an entry "<prefix>/..." or the folder entry itself). */
static const char *ref_prefix(const SteamManifest *m,const uint32_t *v,const char *name,size_t n){
 char key[PATHBUF];if(n+2>sizeof(key))return NULL;memcpy(key,name,n);key[n]='/';key[n+1]=0;
 uint32_t i=lower_name(m,v,m->file_count,key);
 if(i<m->file_count){const char *s=m->files[v[i]].name;if(strlen(s)>n&&s[n]=='/'&&ascii_case_eq(s,name,n))return s;}
 key[n]=0;uint32_t j=find_name(m,v,m->file_count,key,1);
 if(j!=UINT32_MAX){const char *s=m->files[j].name;if(strlen(s)==n&&ascii_case_eq(s,name,n))return s;}
 return NULL;
}
/* Folder component name[start..end) as already present under game/name[0..start) (readdir, bounded). 1 found (out). */
static int disk_component(const char *game,const char *name,size_t start,size_t end,char *out){
 char dir[PATHBUF];int n=snprintf(dir,sizeof(dir),"%s/%.*s",game,(int)start,name);if(n<0||(size_t)n>=sizeof(dir))return 0;
 DIR *d=opendir(dir);if(!d)return 0;struct dirent *e;size_t len=end-start;unsigned seen=0;int found=0;
 while((e=readdir(d))!=NULL&&++seen<=INSTALL_SCAN_MAX_ENTRIES){
  if(strlen(e->d_name)!=len||!ascii_case_eq(e->d_name,name+start,len))continue;
  if(!memcmp(e->d_name,name+start,len)){found=0;break;}   /* this spelling is there already: kept */
  if(!found){memcpy(out,e->d_name,len);found=1;}}
 closedir(d);return found;
}
int install_manifest_spell(SteamManifest *m,const SteamManifest *const *refs,unsigned ref_count,const char *game,uint32_t *changed){
 if(changed)*changed=0;
 if(!manifest_shape(m)||(ref_count&&!refs)||ref_count>INSTALL_MAX_DEPOTS){errno=EINVAL;return -1;}
 for(unsigned r=0;r<ref_count;++r)if(refs[r]&&!manifest_shape(refs[r])){errno=EINVAL;return -1;}
 for(uint32_t i=0;i<m->file_count;++i)if(!m->files[i].name||(m->strings&&(m->files[i].name<m->strings||m->files[i].name>=m->strings+m->strings_size))){errno=EINVAL;return -1;}
 if(!m->file_count)return 0;
 uint32_t *idx[INSTALL_MAX_DEPOTS+1];memset(idx,0,sizeof(idx));int rc=-1;uint32_t count=0;
 for(unsigned r=0;r<ref_count;++r){const SteamManifest *x=refs[r];if(!x||!x->file_count)continue;
  if(!(idx[r]=memory_alloc((size_t)x->file_count*sizeof(uint32_t))))goto done;
  for(uint32_t i=0;i<x->file_count;++i){if(!x->files[i].name){errno=EINVAL;goto done;}idx[r][i]=i;}heap_sort(idx[r],x->file_count,by_name,x);}
 uint32_t *own=idx[INSTALL_MAX_DEPOTS]=memory_alloc((size_t)m->file_count*sizeof(uint32_t));if(!own)goto done;
 for(uint32_t i=0;i<m->file_count;++i)own[i]=i;heap_sort(own,m->file_count,by_name,m);
 /* Files in case-insensitive order: a folder met again reuses the spelling of the previous file's folders (cur). */
 char cur[PATHBUF];size_t curlen=0;cur[0]=0;
 for(uint32_t o=0;o<m->file_count;++o){
  char *name=(char *)m->files[own[o]].name;size_t len=strlen(name),dl=len;
  if(!(m->files[own[o]].flags&STEAM_FILE_DIRECTORY)){while(dl&&name[dl-1]!='/')--dl;if(dl)--dl;}   /* folder part (a folder entry: all of it) */
  int touched=0;size_t at=0;
  while(at<dl){   /* component name[at..end) */
   size_t end=at;while(end<dl&&name[end]!='/')++end;
   if(end<=curlen&&(end==curlen||cur[end]=='/')&&ascii_case_eq(name,cur,end)){   /* same folder as the previous file: its spelling */
    if(memcmp(name+at,cur+at,end-at)){memcpy(name+at,cur+at,end-at);touched=1;}
   }else{
    const char *s=NULL;for(unsigned r=0;r<ref_count&&!s;++r)if(idx[r])s=ref_prefix(refs[r],idx[r],name,end);
    if(s){if(memcmp(name+at,s+at,end-at)){memcpy(name+at,s+at,end-at);touched=1;}}
    else if(game){char comp[256];if(end-at<sizeof(comp)&&disk_component(game,name,at,end,comp)){memcpy(name+at,comp,end-at);touched=1;}}
    curlen=0;   /* the rest of cur no longer matches */
   }
   at=end+1;
  }
  memcpy(cur,name,dl);cur[dl]=0;curlen=dl;
  /* The whole path in another case in a reference (a file renamed by case only): the installed spelling stays. */
  for(unsigned r=0;r<ref_count;++r){if(!idx[r])continue;uint32_t j=find_name(refs[r],idx[r],refs[r]->file_count,name,1);
   if(j==UINT32_MAX)continue;const char *s=refs[r]->files[j].name;
   if(strcmp(s,name)&&strlen(s)==len&&ascii_case_eq(s,name,len)){memcpy(name,s,len);touched=1;}
   break;}
  if(touched)++count;
 }
 rc=0;
 done:{int e=errno;for(unsigned r=0;r<=INSTALL_MAX_DEPOTS;++r)memory_free(idx[r]);errno=e;}
 if(!rc){if(changed)*changed=count;if(count)stage(ST_SPELL,count>1000000u?1000000u:count);}
 return rc;
}
int install_plan_keep(InstallPlan *p,const SteamManifest *y){
 if(!p||!p->target||!manifest_shape(y)){errno=EINVAL;return -1;}
 if(!p->previous||!p->removed_count||!y->file_count)return 0;
 uint32_t *v=memory_alloc((size_t)y->file_count*sizeof(uint32_t));if(!v)return -1;
 for(uint32_t i=0;i<y->file_count;++i){if(!y->files[i].name){memory_free(v);errno=EINVAL;return -1;}v[i]=i;}
 heap_sort(v,y->file_count,by_name,y);
 uint32_t kept=0,dropped=0;
 for(uint32_t r=0;r<p->removed_count;++r){uint32_t i=p->removed[r];
  if(find_name(y,v,y->file_count,p->previous->files[i].name,1)==UINT32_MAX)p->removed[kept++]=i;else ++dropped;}
 p->removed_count=kept;memory_free(v);return (int)dropped;
}
int install_space_check(const char *path,uint64_t required,uint64_t *available){
 uint64_t free_bytes=0;if(storage_space(path,&free_bytes,NULL,NULL))return -1;
 if(available)*available=free_bytes;
 if(required>UINT64_MAX-INSTALL_SPACE_RESERVE||free_bytes<required+INSTALL_SPACE_RESERVE){errno=ENOSPC;return 1;}
 return 0;
}

/* ---- sessions ---- */
/* Journal header flag @44 (bytes 44..63 are zero in journals of builds up to 0e41925d7608, which
 * ignore them): the verified bitmap lives in the sidecar "verified-<depot>.bin". */
enum {JOURNAL_FLAG_SIDECAR=1u};
struct InstallSession {
 char game[PATHBUF];const InstallPlan *plan;const SteamManifest *t;
 uint32_t flush_every,since_flush,chunks_total,chunks_done,download_left,reuse_left,by_chunk_count,verified_count;
 uint64_t bytes_total,bytes_done,download_bytes_left,since_bytes,flushed_at;
 unsigned char *done,*need,*verified,*dirty;uint32_t *source,*by_chunk;
 /* Space model: allocation-unit rounding, sparse gaps and chunkless files
  * of WRITE files still in progress (file_left = chunks not yet stored)
  * plus link copies; exFAT stores no sparse files and rounds every file. */
 uint32_t *file_left,block;uint64_t slack_left,link_bytes;
 struct {int fd;uint32_t file;uint64_t age;} fds[FD_SLOTS];uint64_t tick;
 uint32_t evicted_from,evicted_until;   /* dirty evictions may need reopening at the checkpoint */
 int resume_state,auto_flush,sidecar_disk;dev_t dev;ino_t ino;
 InstallProgressFn progress;void *progress_ctx;
};
static uint64_t mono_ms(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u;}
/* The game directory must still be the one opened (USB drive not unplugged
 * or replaced by the bare mount point directory). */
static int same_game(const InstallSession *s){
 struct stat st;if(lstat(s->game,&st))return -1;
 if(!S_ISDIR(st.st_mode)||st.st_dev!=s->dev||st.st_ino!=s->ino){errno=ENXIO;return -1;}
 return 0;
}
static int staging_path(char out[PATHBUF],const char *game,uint32_t depot,uint32_t file,const char *suffix){
 char name[80];snprintf(name,sizeof(name),"staging/%u-%u%s",(unsigned)depot,(unsigned)file,suffix);return meta(out,game,name);
}
static int journal_path(char out[PATHBUF],const char *game,uint32_t depot,const char *suffix){
 char name[64];snprintf(name,sizeof(name),"journal-%u.bin%s",(unsigned)depot,suffix);return meta(out,game,name);
}
static int sidecar_path(char out[PATHBUF],const char *game,uint32_t depot,const char *suffix){
 char name[64];snprintf(name,sizeof(name),"verified-%u.bin%s",(unsigned)depot,suffix);return meta(out,game,name);
}
/* Commit marker ".ps5steam/commit-<depot>": present from the first change of
 * the game files by a commit until the record names the new manifest. */
static int commit_path(char out[PATHBUF],const char *game,uint32_t depot){char name[40];snprintf(name,sizeof(name),"commit-%u",(unsigned)depot);return meta(out,game,name);}
static int commit_mark(const char *game,uint32_t depot){
 char tmp[PATHBUF],final[PATHBUF],dir[PATHBUF];unsigned char b[4];
 if(commit_path(final,game,depot)||fmt(tmp,PATHBUF,"%s%s",final,".tmp")||join(dir,game,INSTALL_META))return -1;
 Out o;if(out_open(&o,tmp))return -1;put(b,depot,4);out_put(&o,b,4);return out_commit(&o,tmp,final,NULL,dir);
}
/* 1 a marker was found (removed when clear), 0 none, -1 error. */
static int commit_scan(const char *game,int clear){
 char dir[PATHBUF],p[PATHBUF];if(join(dir,game,INSTALL_META))return -1;
 DIR *d=opendir(dir);if(!d)return errno==ENOENT?0:-1;
 int found=0,rc=0;unsigned seen=0;struct dirent *e;
 while((e=readdir(d))&&seen++<INSTALL_SCAN_MAX_ENTRIES){
  if(strncmp(e->d_name,"commit-",7))continue;found=1;if(!clear)break;
  if(join(p,dir,e->d_name)||unlink_regular(p)){rc=-1;break;}}
 {int x=errno;closedir(d);errno=x;}
 return rc?-1:found;
}
int install_commit_pending(const char *game_dir){if(!game_dir){errno=EINVAL;return -1;}return commit_scan(game_dir,0);}
int install_commit_clear(const char *game_dir){if(!game_dir){errno=EINVAL;return -1;}int rc=commit_scan(game_dir,1);if(rc>0)sync_dir(game_dir);return rc<0?-1:0;}
/* Removes staging files of one depot (bounded directory walk). */
static int clear_staging(const char *game,uint32_t depot){
 char dir[PATHBUF],prefix[24],p[PATHBUF];if(meta(dir,game,"staging"))return -1;
 snprintf(prefix,sizeof(prefix),"%u-",(unsigned)depot);size_t n=strlen(prefix);
 for(unsigned pass=0;pass<REMOVE_PASSES;++pass){
  DIR *d=opendir(dir);if(!d)return errno==ENOENT?0:-1;
  unsigned removed=0,seen=0;struct dirent *e;
  while((e=readdir(d))&&seen++<INSTALL_SCAN_MAX_ENTRIES){
   if(strncmp(e->d_name,prefix,n))continue;
   if(join(p,dir,e->d_name)||unlink_regular(p)){int x=errno;closedir(d);errno=x;return -1;}++removed;}
  closedir(d);if(!removed)return 0;
 }
 return 0;
}
static int journal_save(InstallSession *s){
 char tmp[PATHBUF],final[PATHBUF],dir[PATHBUF];
 if(journal_path(tmp,s->game,s->plan->depot_id,".tmp")||journal_path(final,s->game,s->plan->depot_id,"")||join(dir,s->game,INSTALL_META))return -1;
 unsigned char h[JOURNAL_HEADER];memset(h,0,sizeof(h));
 memcpy(h,"PS5JRNL1",8);put(h+8,1,4);put(h+12,JOURNAL_HEADER,4);put(h+16,s->plan->depot_id,4);put(h+20,s->t->file_count,4);
 put(h+24,s->plan->target_gid,8);put(h+32,s->t->chunk_count,4);put(h+36,s->chunks_done,4);put(h+40,(uint32_t)bitmap_bytes(s->t->chunk_count),4);
 put(h+44,JOURNAL_FLAG_SIDECAR,4);
 Out o;if(out_open(&o,tmp))return -1;
 out_put(&o,h,sizeof(h));out_put(&o,s->done,bitmap_bytes(s->t->chunk_count));
 return out_commit(&o,tmp,final,NULL,dir);
}
/* 0 loaded (*flags from @44), 1 absent, 2 other manifest or corrupt (start over), -1 IO error. */
static int journal_load(InstallSession *s,uint32_t *flags){
 char p[PATHBUF];if(journal_path(p,s->game,s->plan->depot_id,""))return -1;
 *flags=0;
 In r;int rc=in_open(&r,p);if(rc>0)return 1;if(rc<0)return errno==EBADMSG?2:-1;
 unsigned char h[JOURNAL_HEADER];size_t bytes=bitmap_bytes(s->t->chunk_count);
 errno=0;   /* a journal of another build is not an IO error, whatever errno held before */
 if(in_get(&r,h,sizeof(h))||memcmp(h,"PS5JRNL1",8)||get(h+8,4)!=1||get(h+12,4)!=JOURNAL_HEADER||get(h+16,4)!=s->plan->depot_id||
    get(h+20,4)!=s->t->file_count||get(h+24,8)!=s->plan->target_gid||get(h+32,4)!=s->t->chunk_count||get(h+40,4)!=bytes||
    r.remaining!=bytes||(bytes&&in_get(&r,s->done,bytes))||in_finish(&r)){
  int e=errno;in_close(&r);memset(s->done,0,bytes+1);if(e!=EBADMSG&&e!=0&&e!=EINVAL&&e!=EIO){errno=e;return -1;}return 2;}
 in_close(&r);*flags=(uint32_t)get(h+44,4);return 0;
}
/* Sidecar "verified-<depot>.bin": "PS5JVER1", version 1 @8, header 64 @12, depot @16, file_count
 * @20, target gid @24, chunk_count @32, verified chunks @36, bitmap bytes @40, then the bitmap of
 * chunks whose staged bytes were SHA-1-verified (CRC trailer). Absent = no verified chunk. Always
 * written before the journal, so a verified bit on disk only counts with the journal's done bit. */
static int sidecar_save(InstallSession *s){
 char tmp[PATHBUF],final[PATHBUF],dir[PATHBUF];
 if(sidecar_path(tmp,s->game,s->plan->depot_id,".tmp")||sidecar_path(final,s->game,s->plan->depot_id,"")||join(dir,s->game,INSTALL_META))return -1;
 if(!s->verified_count){if(s->sidecar_disk){if(unlink_regular(final))return -1;s->sidecar_disk=0;}return 0;}
 unsigned char h[JOURNAL_HEADER];memset(h,0,sizeof(h));size_t bytes=bitmap_bytes(s->t->chunk_count);
 memcpy(h,"PS5JVER1",8);put(h+8,1,4);put(h+12,JOURNAL_HEADER,4);put(h+16,s->plan->depot_id,4);put(h+20,s->t->file_count,4);
 put(h+24,s->plan->target_gid,8);put(h+32,s->t->chunk_count,4);put(h+36,s->verified_count,4);put(h+40,(uint32_t)bytes,4);
 Out o;if(out_open(&o,tmp))return -1;
 out_put(&o,h,sizeof(h));out_put(&o,s->verified,bytes);
 if(out_commit(&o,tmp,final,NULL,dir))return -1;
 s->sidecar_disk=1;return 0;
}
/* 0 loaded into s->verified, 1 absent or not matching (nothing verified), -1 IO error. */
static int sidecar_load(InstallSession *s){
 char p[PATHBUF];if(sidecar_path(p,s->game,s->plan->depot_id,""))return -1;
 size_t bytes=bitmap_bytes(s->t->chunk_count);
 In r;int rc=in_open(&r,p);if(rc>0)return 1;if(rc<0)return errno==EBADMSG||errno==EINVAL?1:-1;
 unsigned char h[JOURNAL_HEADER];errno=0;
 if(in_get(&r,h,sizeof(h))||memcmp(h,"PS5JVER1",8)||get(h+8,4)!=1||get(h+12,4)!=JOURNAL_HEADER||get(h+16,4)!=s->plan->depot_id||
    get(h+20,4)!=s->t->file_count||get(h+24,8)!=s->plan->target_gid||get(h+32,4)!=s->t->chunk_count||get(h+40,4)!=bytes||
    r.remaining!=bytes||(bytes&&in_get(&r,s->verified,bytes))||in_finish(&r)){
  int e=errno;in_close(&r);memset(s->verified,0,bytes+1);if(e!=EBADMSG&&e!=0&&e!=EINVAL&&e!=EIO){errno=e;return -1;}return 1;}
 in_close(&r);return 0;
}
static void count_verified(InstallSession *s){
 size_t bytes=bitmap_bytes(s->t->chunk_count);s->verified_count=0;
 for(size_t i=0;i<bytes;++i){s->verified[i]&=s->done[i];for(unsigned char b=s->verified[i];b;b&=(unsigned char)(b-1))++s->verified_count;}
}
/* Journalled chunks whose staged copy is gone or no longer reaches the chunk's end (a file or a size
 * that never became durable, a deleted staging file) are fetched again. Files already renamed into
 * place by an interrupted commit (marker present) keep their chunks; finish checks those. */
static int staged_check(InstallSession *s){
 char cp[PATHBUF];struct stat ms;int pending=!commit_path(cp,s->game,s->plan->depot_id)&&!lstat(cp,&ms);uint32_t lost=0;
 for(uint32_t i=0;i<s->t->file_count;++i){
  if(s->plan->file_action[i]!=INSTALL_FILE_WRITE)continue;const SteamManifestFile *f=&s->t->files[i];int any=0;
  for(uint32_t k=0;k<f->chunk_count&&!any;++k)any=bit(s->done,f->chunk_first+k);
  if(!any)continue;
  char sp[PATHBUF];struct stat st;if(staging_path(sp,s->game,s->plan->depot_id,i,""))return -1;
  uint64_t size=0;int found=!lstat(sp,&st);
  if(!found&&errno!=ENOENT&&errno!=ENOTDIR)return -1;
  if(found&&S_ISREG(st.st_mode))size=(uint64_t)st.st_size;
  else if(pending)continue;   /* renamed into place by the interrupted commit */
  for(uint32_t k=0;k<f->chunk_count;++k){uint32_t x=f->chunk_first+k;const SteamChunkRef *c=&s->t->chunks[x];
   if(!bit(s->done,x)||c->offset+c->size_original<=size)continue;
   clear_bit(s->done,x);if(bit(s->verified,x)){clear_bit(s->verified,x);--s->verified_count;}++lost;}
 }
 if(lost)stage(ST_STAGED_LOST,lost);
 return 0;
}
static void close_slot(InstallSession *s,unsigned i){if(s->fds[i].fd>=0)close(s->fds[i].fd);s->fds[i].fd=-1;}
static void close_slots(InstallSession *s){for(unsigned i=0;i<FD_SLOTS;++i)close_slot(s,i);}
static int open_staged(const InstallSession *s,uint32_t file,int create){
 char p[PATHBUF];if(staging_path(p,s->game,s->plan->depot_id,file,""))return -1;
 int fd=io_open(p,O_RDWR|O_NOFOLLOW|(create?O_CREAT:0),0644);if(fd<0)return -1;
 struct stat st;
 if(fstat(fd,&st)){int e=errno;close(fd);errno=e;return -1;}
 if(!S_ISREG(st.st_mode)){close(fd);errno=EINVAL;return -1;}
 return fd;
}
static int sync_staged(InstallSession *s){
 for(unsigned i=0;i<FD_SLOTS;++i){uint32_t file=s->fds[i].file;
  if(s->fds[i].fd>=0&&bit(s->dirty,file)){if(io_fsync(s->fds[i].fd))return -1;clear_bit(s->dirty,file);}}
 /* A checkpoint covers evicted partial files too. Reopen without O_CREAT:
  * a missing staging file must stop the journal from advancing. */
 for(uint32_t file=s->evicted_from;file<s->evicted_until;++file){
  if(!bit(s->dirty,file))continue;
  int fd=open_staged(s,file,0);if(fd<0)return -1;
  int rc=io_fsync(fd),e=errno;close(fd);if(rc){errno=e;return -1;}
  clear_bit(s->dirty,file);
 }
 s->evicted_from=s->evicted_until=0;return 0;
}
static int staging_slot(InstallSession *s,uint32_t file){
 unsigned victim=0;
 for(unsigned i=0;i<FD_SLOTS;++i){
  if(s->fds[i].fd>=0&&s->fds[i].file==file){s->fds[i].age=++s->tick;return (int)i;}
  if(s->fds[victim].fd>=0&&(s->fds[i].fd<0||s->fds[i].age<s->fds[victim].age))victim=i;
 }
 if(s->fds[victim].fd>=0){
  uint32_t old=s->fds[victim].file;
  if(bit(s->dirty,old)){
   if(!s->evicted_until||old<s->evicted_from)s->evicted_from=old;
   if(old>=s->evicted_until)s->evicted_until=old+1;
  }
  close_slot(s,victim);
 }
 int fd=open_staged(s,file,1);if(fd<0)return -1;
 s->fds[victim].fd=fd;s->fds[victim].file=file;s->fds[victim].age=++s->tick;return (int)victim;
}
static uint32_t target_owner(const InstallSession *s,uint32_t c){return owner(s->t,s->by_chunk,s->by_chunk_count,c);}
static void count_left(InstallSession *s){
 s->download_left=s->reuse_left=0;s->download_bytes_left=0;s->chunks_done=0;s->bytes_done=0;
 for(uint32_t c=0;c<s->t->chunk_count;++c){if(!bit(s->need,c))continue;const SteamChunkRef *r=&s->t->chunks[c];
  if(bit(s->done,c)){++s->chunks_done;s->bytes_done+=r->size_original;}
  else if(s->source[c]==INSTALL_CHUNK_DOWNLOAD){++s->download_left;s->download_bytes_left+=r->size_compressed;}
  else ++s->reuse_left;}
}
/* Bytes a WRITE file needs beyond its chunk data (rounding, gaps, no chunks). */
static uint64_t file_slack(const InstallSession *s,uint32_t i){
 const SteamManifestFile *f=&s->t->files[i];uint64_t data=0;
 for(uint32_t k=0;k<f->chunk_count;++k)data+=s->t->chunks[f->chunk_first+k].size_original;
 uint64_t full=round_up(f->size,s->block);return full>data?full-data:0;
}
static void count_space(InstallSession *s){
 s->slack_left=0;
 for(uint32_t i=0;i<s->t->file_count;++i){
  s->file_left[i]=0;if(s->plan->file_action[i]!=INSTALL_FILE_WRITE)continue;
  const SteamManifestFile *f=&s->t->files[i];
  for(uint32_t k=0;k<f->chunk_count;++k)if(!bit(s->done,f->chunk_first+k))++s->file_left[i];
  if(s->file_left[i]||!f->chunk_count)s->slack_left=add_sat(s->slack_left,file_slack(s,i));
 }
}
static void chunk_stored(InstallSession *s,uint32_t file){
 if(s->file_left[file]&&!--s->file_left[file]){uint64_t x=file_slack(s,file);s->slack_left-=s->slack_left<x?s->slack_left:x;}
}
static int space_left(InstallSession *s){
 uint64_t left=add_sat(add_sat(s->bytes_total-s->bytes_done,s->slack_left),s->link_bytes);
 if(!left)return 0; /* removals and keeps need no reserve (a full disk can still shrink) */
 uint64_t avail=0;int rc=install_space_check(s->game,left,&avail);
 if(rc==1){stage(ST_SPACE,avail>>20);failure(ST_SPACE,ENOSPC);errno=ENOSPC;return -1;}
 return rc;
}
static void session_free(InstallSession *s){
 if(!s)return;close_slots(s);memory_free(s->done);memory_free(s->need);memory_free(s->verified);memory_free(s->dirty);memory_free(s->source);memory_free(s->by_chunk);memory_free(s->file_left);memory_free(s);
}
int install_plan_written(const char *game,const InstallPlan *plan,uint64_t *bytes){
 if(bytes)*bytes=0;
 if(!game||!bytes||!plan||!plan->target||!plan->file_action||strlen(game)>=PATHBUF-128){errno=EINVAL;return -1;}
 const SteamManifest *t=plan->target;size_t n=bitmap_bytes(t->chunk_count);
 InstallSession *s=memory_calloc(1,sizeof(*s));if(!s)return -1;
 for(unsigned i=0;i<FD_SLOTS;++i)s->fds[i].fd=-1;
 memcpy(s->game,game,strlen(game)+1);s->plan=plan;s->t=t;
 if(!(s->done=memory_calloc(n+1,1))){session_free(s);return -1;}
 uint32_t flags=0;int rc=journal_load(s,&flags);
 if(rc<0){int e=errno;session_free(s);errno=e;return -1;}
 if(!rc)for(uint32_t i=0;i<t->file_count;++i){if(plan->file_action[i]!=INSTALL_FILE_WRITE)continue;const SteamManifestFile *f=&t->files[i];
  for(uint32_t k=0;k<f->chunk_count;++k)if(bit(s->done,f->chunk_first+k))*bytes=add_sat(*bytes,t->chunks[f->chunk_first+k].size_original);}
 session_free(s);return 0;
}
int install_session_open(const char *game,const InstallPlan *plan,uint32_t flush_every,InstallSession **out){
 if(!out){errno=EINVAL;return -1;}
 *out=NULL;
 if(!game||!plan||!plan->target||!plan->file_action||!plan->chunk_source||!plan->link_target||strlen(game)>=PATHBUF-128){errno=EINVAL;return -1;}
 InstallRecord r;int rc=install_record_load(game,&r);
 if(rc){if(rc==1)errno=ENOENT;failure(ST_SESSION,errno);return -1;}
 if(r.state==INSTALL_REMOVING||(r.flags&INSTALL_FLAG_MOVING)){errno=EBUSY;return -1;}
 uint32_t d=0;while(d<r.depot_count&&r.depots[d].depot_id!=plan->depot_id)++d;
 if(d==r.depot_count||r.depots[d].target_gid!=plan->target_gid){errno=ESTALE;failure(ST_SESSION,ESTALE);return -1;}
 const SteamManifest *t=plan->target;
 InstallSession *s=memory_calloc(1,sizeof(*s));if(!s)return -1;
 for(unsigned i=0;i<FD_SLOTS;++i)s->fds[i].fd=-1;
 memcpy(s->game,game,strlen(game)+1);s->plan=plan;s->t=t;s->flush_every=flush_every?flush_every:INSTALL_FLUSH_DEFAULT;s->auto_flush=!flush_every;
 size_t bytes=bitmap_bytes(t->chunk_count);int bad=0;
 s->done=memory_calloc(bytes+1,1);s->need=memory_calloc(bytes+1,1);s->verified=memory_calloc(bytes+1,1);s->source=memory_alloc(((size_t)t->chunk_count+1)*sizeof(uint32_t));
 s->dirty=memory_calloc(bitmap_bytes(t->file_count)+1,1);
 s->by_chunk=chunk_index(t,&s->by_chunk_count,&bad);s->file_left=memory_calloc((size_t)t->file_count+1,sizeof(uint32_t));
 if(!s->done||!s->need||!s->verified||!s->dirty||!s->source||!s->by_chunk||!s->file_left){int e=bad?EINVAL:(errno?errno:ENOMEM);session_free(s);errno=e;return -1;}
 if(t->chunk_count)memcpy(s->source,plan->chunk_source,(size_t)t->chunk_count*sizeof(uint32_t));
 for(uint32_t i=0;i<t->file_count;++i){if(plan->file_action[i]!=INSTALL_FILE_WRITE)continue;const SteamManifestFile *f=&t->files[i];
  for(uint32_t k=0;k<f->chunk_count;++k){set_bit(s->need,f->chunk_first+k);++s->chunks_total;s->bytes_total+=t->chunks[f->chunk_first+k].size_original;}}
 char staging[PATHBUF];struct stat gs;
 if(meta(staging,game,"staging")||ensure_dir(staging)||lstat(game,&gs)){int e=errno;session_free(s);failure(ST_SESSION,e);errno=e;return -1;}
 s->dev=gs.st_dev;s->ino=gs.st_ino;
 if(storage_space(game,NULL,NULL,&s->block)||!s->block)s->block=4096;
 for(uint32_t i=0;i<t->file_count;++i)if(plan->file_action[i]==INSTALL_FILE_LINK_COPY&&plan->link_target[i]<t->file_count)
  s->link_bytes=add_sat(s->link_bytes,round_up(t->files[plan->link_target[i]].size,s->block));
 uint32_t jflags=0;
 rc=journal_load(s,&jflags);
 if(rc<0){int e=errno;session_free(s);failure(ST_SESSION,e);errno=e;return -1;}
 if(rc==2)stage(ST_JOURNAL_RESET,0);
 /* Without a matching journal no staged byte is trusted. */
 if(rc&&clear_staging(game,plan->depot_id)){int e=errno;session_free(s);errno=e;return -1;}
 for(size_t i=0;i<bytes;++i)s->done[i]&=s->need[i];
 s->sidecar_disk=1;   /* unknown until the first save (a stale sidecar is replaced or removed then) */
 if(!rc){
  if(jflags&JOURNAL_FLAG_SIDECAR){if(sidecar_load(s)<0){int e=errno;session_free(s);failure(ST_SESSION,e);errno=e;return -1;}}
  /* Journal of a build without the sidecar (<= 0e41925d7608): it set a done bit only for data that was
   * SHA-1-checked in memory (steam_chunk_process / reuse) and fsynced before the journal was written,
   * which is exactly the verified guarantee - those chunks are not hashed again. */
  else{memcpy(s->verified,s->done,bytes);stage(ST_LEGACY_JOURNAL,0);}
 }
 count_verified(s);
 if(!rc&&staged_check(s)){int e=errno;session_free(s);failure(ST_SESSION,e);errno=e;return -1;}
 count_left(s);count_space(s);
 if(space_left(s)){int e=errno;session_free(s);errno=e;return -1;}
 int updating=r.state==INSTALL_UPDATING||r.state==INSTALL_INSTALLED||r.state==INSTALL_BROKEN;
 for(uint32_t i=0;i<r.depot_count;++i)if(r.depots[i].manifest_gid)updating=1;
 s->resume_state=updating?INSTALL_UPDATING:INSTALL_DOWNLOADING;
 if(r.state!=(uint32_t)s->resume_state){r.state=(uint32_t)s->resume_state;r.updated_utc=now_utc();
  if(install_record_save(game,&r)){int e=errno;session_free(s);failure(ST_SESSION,e);errno=e;return -1;}}
 s->flushed_at=mono_ms();
 stage(ST_SESSION,s->chunks_total);
 *out=s;return 0;
}
void install_session_set_progress(InstallSession *s,InstallProgressFn fn,void *ctx){if(s){s->progress=fn;s->progress_ctx=ctx;}}
int install_session_next(InstallSession *s,uint32_t *cursor,uint32_t *chunk){
 if(!s||!cursor||!chunk){errno=EINVAL;return -1;}
 for(uint32_t c=*cursor;c<s->t->chunk_count;++c)
  if(bit(s->need,c)&&!bit(s->done,c)&&s->source[c]==INSTALL_CHUNK_DOWNLOAD){*chunk=c;*cursor=c+1;return 1;}
 *cursor=s->t->chunk_count;return 0;
}
static int flush_due(InstallSession *s){
 if(!s->auto_flush)return s->since_flush>=s->flush_every;
 return s->since_flush>=s->flush_every||s->since_bytes>=INSTALL_FLUSH_BYTES||mono_ms()-s->flushed_at>=INSTALL_FLUSH_MS;
}
/* verified: the caller hashed exactly these bytes (SHA-1 == manifest) just before. */
static int store_chunk(InstallSession *s,uint32_t c,const unsigned char *data,int verified){
 uint32_t f=target_owner(s,c);if(f==UINT32_MAX){errno=EINVAL;return -1;}
 const SteamChunkRef *r=&s->t->chunks[c];
 /* Unverified bytes over a verified chunk: the sidecar must stop claiming it first. */
 if(!verified&&bit(s->verified,c)){
  clear_bit(s->verified,c);--s->verified_count;
  if(same_game(s)||sync_staged(s)||sidecar_save(s)){set_bit(s->verified,c);++s->verified_count;return -1;}
 }
 int slot=staging_slot(s,f);if(slot<0)return -1;int fd=s->fds[slot].fd;
 set_bit(s->dirty,f);
 if(io_pwrite(fd,data,r->size_original,r->offset))return -1;
 if(s->file_left[f]==1&&!bit(s->done,c)){
  /* All chunks of this file are written. Sync while its descriptor is open. */
  if(io_fsync(fd))return -1;
  clear_bit(s->dirty,f);close_slot(s,(unsigned)slot);
 }
 if(verified&&!bit(s->verified,c)){set_bit(s->verified,c);++s->verified_count;}
 if(!bit(s->done,c)){set_bit(s->done,c);++s->chunks_done;s->bytes_done+=r->size_original;
  chunk_stored(s,f);
  if(s->source[c]==INSTALL_CHUNK_DOWNLOAD){if(s->download_left)--s->download_left;s->download_bytes_left-=s->download_bytes_left<r->size_compressed?s->download_bytes_left:r->size_compressed;}
  else if(s->reuse_left)--s->reuse_left;
  ++s->since_flush;s->since_bytes+=r->size_original;
  if(flush_due(s))return install_session_flush(s);}
 return 0;
}
static int write_chunk(InstallSession *s,uint32_t c,const unsigned char *data,size_t size,int verified){
 if(!s||!data||c>=s->t->chunk_count||!bit(s->need,c)){errno=EINVAL;return -1;}
 const SteamChunkRef *r=&s->t->chunks[c];
 if(size!=r->size_original||adler0(data,size)!=r->checksum){errno=EBADMSG;failure(ST_SESSION,EBADMSG);return -1;}
 if(store_chunk(s,c,data,verified)){int e=errno;failure(ST_SESSION,e);errno=e;return -1;}
 return 0;
}
int install_session_write_chunk(InstallSession *s,uint32_t c,const unsigned char *data,size_t size){return write_chunk(s,c,data,size,0);}
int install_session_write_verified(InstallSession *s,uint32_t c,const unsigned char *data,size_t size){return write_chunk(s,c,data,size,1);}
int install_session_reuse(InstallSession *s,atomic_int *cancelled){
 if(!s){errno=EINVAL;return -1;}
 const SteamManifest *prev=s->plan->previous;if(!prev||!s->reuse_left)return 0;
 uint32_t largest=0;uint64_t total=0,done=0,shown=0;
 for(uint32_t c=0;c<s->t->chunk_count;++c)if(bit(s->need,c)&&!bit(s->done,c)&&s->source[c]!=INSTALL_CHUNK_DOWNLOAD){
  total+=s->t->chunks[c].size_original;if(s->t->chunks[c].size_original>largest)largest=s->t->chunks[c].size_original;}
 if(!largest)return 0;
 unsigned char *buf=memory_alloc(largest);if(!buf)return -1;
 if(s->progress)s->progress(s->progress_ctx,INSTALL_PROGRESS_REUSE,0,total);
 int src=-1,rc=0;uint32_t src_file=UINT32_MAX,converted=0;
 for(uint32_t c=0;c<s->t->chunk_count;++c){
  if(!bit(s->need,c)||bit(s->done,c)||s->source[c]==INSTALL_CHUNK_DOWNLOAD)continue;
  if(cancelled&&atomic_load(cancelled)){errno=ECANCELED;rc=-1;break;}
  uint32_t pc=s->source[c],pf=owner(prev,s->plan->previous_by_chunk,s->plan->previous_by_chunk_count,pc);
  const SteamChunkRef *want=&s->t->chunks[c],*have=pc<prev->chunk_count?&prev->chunks[pc]:NULL;int ok=0;
  if(pf!=UINT32_MAX&&have&&have->size_original==want->size_original){
   if(pf!=src_file){if(src>=0)close(src);src_file=pf;char p[PATHBUF];src=join(p,s->game,prev->files[pf].name)?-1:io_open(p,O_RDONLY|O_NOFOLLOW,0);}
   unsigned char d[20];
   if(src>=0&&!io_pread(src,buf,want->size_original,have->offset)){sha1(buf,want->size_original,d);ok=!memcmp(d,want->sha,20);}
  }
  /* The copy was hashed in memory right before the write: verified like a download. */
  if(ok){if(store_chunk(s,c,buf,1)){rc=-1;break;}}
  else{s->source[c]=INSTALL_CHUNK_DOWNLOAD;if(s->reuse_left)--s->reuse_left;++s->download_left;s->download_bytes_left+=want->size_compressed;++converted;}
  done+=want->size_original;
  if(s->progress&&(done-shown>=VERIFY_BUF||done==total)){shown=done;s->progress(s->progress_ctx,INSTALL_PROGRESS_REUSE,done,total);}
 }
 {int e=errno;if(src>=0)close(src);memory_free(buf);errno=e;}
 if(rc){int e=errno;if(e!=ECANCELED)failure(ST_REUSE,e);errno=e;return -1;}
 stage(ST_REUSE,converted);
 return 0;
}
/* The verified sidecar is written before the journal: see sidecar_save. */
static int state_save(InstallSession *s){return sidecar_save(s)||journal_save(s)?-1:0;}
static int session_sync(InstallSession *s){
 if(same_game(s)||sync_staged(s)||state_save(s)){int e=errno;failure(ST_SESSION,e);errno=e;return -1;}
 s->since_flush=0;s->since_bytes=0;s->flushed_at=mono_ms();return 0;
}
int install_session_flush(InstallSession *s){
 if(!s){errno=EINVAL;return -1;}
 if(session_sync(s))return -1;
 return space_left(s);
}
void install_session_progress(const InstallSession *s,InstallProgress *o){
 if(!o)return;memset(o,0,sizeof(*o));if(!s)return;
 o->chunks_total=s->chunks_total;o->chunks_done=s->chunks_done;o->chunks_download_left=s->download_left;o->chunks_reuse_left=s->reuse_left;
 o->bytes_total=s->bytes_total;o->bytes_done=s->bytes_done;o->download_bytes_left=s->download_bytes_left;
 o->chunks_verified=s->verified_count;
 for(uint32_t c=0;c<s->t->chunk_count;++c)if(bit(s->need,c)&&bit(s->done,c)&&!bit(s->verified,c))o->verify_bytes_left+=s->t->chunks[c].size_original;
}
/* Removes a directory tree without following links or leaving the file system.
 * path is modified in place (shared buffer) and restored. */
static int remove_tree(char *path,dev_t dev,unsigned depth,atomic_int *cancelled,const char *keep){
 if(depth>INSTALL_TREE_MAX_DEPTH){errno=ELOOP;return -1;}
 size_t n=strlen(path);
 for(unsigned pass=0;pass<REMOVE_PASSES;++pass){
  int fd=open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return errno==ENOENT?0:-1;
  struct stat st;if(fstat(fd,&st)){int e=errno;close(fd);errno=e;return -1;}
  if(!S_ISDIR(st.st_mode)||st.st_dev!=dev){close(fd);errno=S_ISDIR(st.st_mode)?EXDEV:ENOTDIR;return -1;}
  DIR *d=fdopendir(fd);if(!d){int e=errno;close(fd);errno=e;return -1;}
  unsigned removed=0;struct dirent *e;int rc=0;
  for(;;){
   errno=0;if(!(e=readdir(d))){if(errno)rc=-1;break;}   /* a read error is not the end of the directory */
   if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
   if(keep&&!strcmp(e->d_name,keep))continue;
   if(cancelled&&atomic_load(cancelled)){errno=ECANCELED;rc=-1;break;}
   size_t k=strlen(e->d_name);if(n+1+k>=PATHBUF){errno=ENAMETOOLONG;rc=-1;break;}
   path[n]='/';memcpy(path+n+1,e->d_name,k+1);
   struct stat c;
   if(lstat(path,&c)){if(errno!=ENOENT)rc=-1;}
   else if(S_ISDIR(c.st_mode)){if(c.st_dev!=dev){errno=EXDEV;rc=-1;}else if(remove_tree(path,dev,depth+1,cancelled,NULL)||(io_rmdir(path)&&errno!=ENOENT))rc=-1;}
   else if(io_unlink(path)&&errno!=ENOENT)rc=-1;
   path[n]=0;if(rc)break;++removed;
  }
  {int x=errno;closedir(d);errno=x;}
  path[n]=0;if(rc)return -1;
  if(!removed)return 0;
 }
 errno=EAGAIN;return -1;
}
/* Removes a file or directory entry at path (no links followed). */
static int remove_entry(const char *path,dev_t dev){
 struct stat st;if(lstat(path,&st))return errno==ENOENT?0:-1;
 if(!S_ISDIR(st.st_mode))return io_unlink(path)&&errno!=ENOENT?-1:0;
 if(st.st_dev!=dev){errno=EXDEV;return -1;}
 char p[PATHBUF];memcpy(p,path,strlen(path)+1);
 if(remove_tree(p,dev,0,NULL,NULL))return -1;
 return io_rmdir(path)&&errno!=ENOENT?-1:0;
}
static int copy_link(InstallSession *s,uint32_t i,uint32_t from,dev_t dev,Pass *v){
 const SteamManifest *t=s->t;char src[PATHBUF],tmp[PATHBUF],dst[PATHBUF];
 if(join(src,s->game,t->files[from].name)||staging_path(tmp,s->game,s->plan->depot_id,i,".link")||join(dst,s->game,t->files[i].name))return -1;
 unsigned char *buf=memory_alloc(IOBUF);if(!buf)return -1;
 int in=io_open(src,O_RDONLY|O_NOFOLLOW,0),o=-1,rc=-1;
 if(in<0)goto done;
 if(unlink_regular(tmp))goto done;
 o=io_open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0644);if(o<0)goto done;
 for(;;){if(pass_stop(v))goto done;ssize_t n=read(in,buf,IOBUF);if(n<0&&errno==EINTR)continue;if(n<0)goto done;if(!n)break;if(io_write(o,buf,(size_t)n))goto done;
  v->done+=(uint64_t)n;pass_show(v,0);}
 if(io_fsync(o))goto done;
 if(close(o)){o=-1;goto done;}o=-1;
 if(make_parents(s->game,t->files[i].name)||remove_entry(dst,dev)||io_rename(tmp,dst))goto done;
 rc=0;
 done:{int e=errno;if(in>=0)close(in);if(o>=0)close(o);if(rc)(void)unlink(tmp);memory_free(buf);errno=e;}
 return rc;
}
static int path_depth_cmp(const void *ctx,uint32_t a,uint32_t b){
 const SteamManifest *m=ctx;size_t x=strlen(m->files[a].name),y=strlen(m->files[b].name);
 return x!=y?(x>y?-1:1):(a<b?-1:a>b); /* longest (deepest) first */
}
int install_session_finish(InstallSession *s,atomic_int *cancelled){
 if(!s){errno=EINVAL;return -1;}
 const SteamManifest *t=s->t;const InstallPlan *plan=s->plan;
 if(session_sync(s))return -1;
 if(s->chunks_done<s->chunks_total)return 1;
 InstallRecord r;int rc=install_record_load(s->game,&r);
 if(rc){if(rc==1)errno=ENOENT;failure(ST_VERIFYING,errno);return -1;}
 uint32_t d=0;while(d<r.depot_count&&r.depots[d].depot_id!=plan->depot_id)++d;
 if(d==r.depot_count||r.depots[d].target_gid!=plan->target_gid){errno=ESTALE;return -1;}
 r.state=INSTALL_VERIFYING;r.updated_utc=now_utc();
 if(install_record_save(s->game,&r)){failure(ST_VERIFYING,errno);return -1;}
 stage(ST_VERIFYING,s->chunks_total);
 close_slots(s);
 struct stat gs;if(lstat(s->game,&gs)||!S_ISDIR(gs.st_mode)){int e=errno?errno:ENOTDIR;failure(ST_VERIFYING,e);errno=e;return -1;}
 /* A commit marker of this depot: an earlier finish verified everything and began renaming. */
 int pending=0;{char cp[PATHBUF];struct stat ms;pending=!commit_path(cp,s->game,plan->depot_id)&&!lstat(cp,&ms);}
 Pass v;unsigned char *committed=memory_calloc(bitmap_bytes(t->file_count)+1,1),*marks=memory_calloc(bitmap_bytes(t->chunk_count)+1,1);
 uint32_t *order=NULL;int popen=pass_open(&v,cancelled,s->progress,s->progress_ctx,INSTALL_PROGRESS_VERIFY);
 if(popen||!committed||!marks){int e=errno;if(!popen)pass_close(&v);memory_free(committed);memory_free(marks);errno=e;return -1;}
 uint32_t redo=0,hashed=0;int err=0;uint64_t since=0;
 /* 1. Verify. Only bytes not verified before are read: chunks without the verified bit (written by
  * install_session_write_chunk, or verified bits lost), bytes outside chunks, and chunks the staged
  * copy no longer covers. The rule and why it is crash-safe: docs/INSTALL_STORE.md. */
 for(uint32_t i=0;i<t->file_count;++i){if(plan->file_action[i]!=INSTALL_FILE_WRITE)continue;const SteamManifestFile *f=&t->files[i];uint64_t data=0;
  for(uint32_t k=0;k<f->chunk_count;++k){const SteamChunkRef *c=&t->chunks[f->chunk_first+k];data+=c->size_original;if(!bit(s->verified,f->chunk_first+k)){v.total+=c->size_original;++hashed;}}
  if(f->size>data)v.total+=f->size-data;}
 stage(ST_HASHING,hashed);pass_show(&v,1);
 for(uint32_t i=0;i<t->file_count&&!err;++i){
  if(plan->file_action[i]!=INSTALL_FILE_WRITE)continue;
  const SteamManifestFile *f=&t->files[i];char sp[PATHBUF],fp[PATHBUF];
  if(staging_path(sp,s->game,plan->depot_id,i,"")||join(fp,s->game,f->name)){err=errno;break;}
  struct stat st;int staged=!lstat(sp,&st)&&S_ISREG(st.st_mode);
  if(!staged&&!f->chunk_count&&!bit(committed,i)){
   /* Nothing to download: the staged copy is the (possibly sparse) file itself. */
   int fd=io_open(sp,O_WRONLY|O_CREAT|O_NOFOLLOW,0644);if(fd<0){err=errno;break;}close(fd);
   if(lstat(sp,&st)){err=errno;break;}staged=1;}
  /* Trusted: verified chunks inside the staged copy as it was before this finish (a copy that lost
   * its tail, e.g. a size not made durable, cannot vouch for chunks past its end), or - after an
   * interrupted commit - inside the file this depot's commit already renamed into place. */
  uint64_t trust_end=0;int trust=0;struct stat fs;
  if(staged){trust=1;trust_end=(uint64_t)st.st_size;}
  else if(pending&&!lstat(fp,&fs)&&S_ISREG(fs.st_mode)){trust=1;trust_end=(uint64_t)fs.st_size;}
  if(staged&&(uint64_t)st.st_size!=f->size){
   int fd=io_open(sp,O_WRONLY|O_NOFOLLOW,0);if(fd<0){err=errno;break;}
   if(ftruncate(fd,(off_t)f->size)||io_fsync(fd)){err=errno;close(fd);break;}close(fd);}
  for(uint32_t k=0;k<f->chunk_count;++k){uint32_t x=f->chunk_first+k;const SteamChunkRef *c=&t->chunks[x];clear_bit(marks,x);
   if(bit(s->verified,x)&&!(trust&&c->offset+c->size_original<=trust_end))v.total+=c->size_original;}  /* read after all */
  uint32_t bad=0,newly=0;int whole=0;uint64_t before=v.read;
  /* Chunks read and found good are verified from now on (the checkpoint of an interrupted finish). */
  int c=check_file(staged?sp:fp,t,f,&v,marks,&bad,&whole,s->verified,trust?trust_end:0,&newly);
  s->verified_count+=newly;
  if(c<0){err=errno;break;}
  since+=v.read-before;
  if(since>=INSTALL_CHECKPOINT_BYTES){since=0;if(sidecar_save(s)){err=errno;break;}}
  if(!c){if(!staged)set_bit(committed,i);continue;}
  /* Damaged or lost data is downloaded again: only the bad chunks of an
   * intact staging copy, every chunk otherwise (stale bytes outside chunks,
   * missing copy, or an uncommitted/damaged final file). */
  int all=!staged||c==2||whole;
  if(staged&&whole)(void)unlink(sp);
  for(uint32_t k=0;k<f->chunk_count;++k){uint32_t x=f->chunk_first+k;
   if(all||bit(marks,x)){if(bit(s->verified,x)){clear_bit(s->verified,x);--s->verified_count;}
    if(bit(s->done,x)){clear_bit(s->done,x);++redo;}}}
  if(!f->chunk_count)++redo; /* recreated on the next finish */
 }
 pass_close(&v);
 if(!err&&redo){
  for(uint32_t c=0;c<t->chunk_count;++c)if(bit(s->need,c)&&!bit(s->done,c))s->source[c]=INSTALL_CHUNK_DOWNLOAD;
  count_left(s);count_space(s);
  if(state_save(s))err=errno;
  r.state=(uint32_t)s->resume_state;r.updated_utc=now_utc();
  if(!err&&install_record_save(s->game,&r))err=errno;
  memory_free(committed);memory_free(marks);
  if(err){failure(ST_VERIFYING,err);errno=err;return -1;}
  stage(ST_VERIFYING,redo);return 1;
 }
 memory_free(marks);marks=NULL;
 /* The verification result is kept (also when interrupted): the next finish reads only the rest. */
 if(!err&&sidecar_save(s))err=errno;
 else if(err==ECANCELED){int e=err;if(!sidecar_save(s))stage(ST_CHECKPOINT,s->verified_count);err=e;}
 if(err){memory_free(committed);r.state=(uint32_t)s->resume_state;(void)install_record_save(s->game,&r);if(err!=ECANCELED)failure(ST_VERIFYING,err);errno=err;return -1;}
 if(cancelled&&atomic_load(cancelled)){memory_free(committed);r.state=(uint32_t)s->resume_state;(void)install_record_save(s->game,&r);errno=ECANCELED;return -1;}
 /* 2. Commit: removals, staged files, directories, link copies. */
 if(commit_mark(s->game,plan->depot_id)){err=errno;memory_free(committed);r.state=(uint32_t)s->resume_state;(void)install_record_save(s->game,&r);failure(ST_COMMIT,err);errno=err;return -1;}
 stage(ST_COMMIT,plan->files_write);
 Pass cp;memset(&cp,0,sizeof(cp));cp.cancelled=cancelled;cp.fn=s->progress;cp.ctx=s->progress_ctx;cp.phase=INSTALL_PROGRESS_COMMIT;
 for(uint32_t i=0;i<t->file_count;++i){
  if(plan->file_action[i]==INSTALL_FILE_WRITE&&!bit(committed,i))cp.total+=t->files[i].size;
  else if(plan->file_action[i]==INSTALL_FILE_LINK_COPY&&plan->link_target[i]<t->file_count)cp.total+=t->files[plan->link_target[i]].size;}
 pass_show(&cp,1);
 const SteamManifest *prev=plan->previous;
 uint32_t *names=NULL;
 if(prev&&plan->removed_count){
  names=memory_alloc(((size_t)t->file_count+1)*sizeof(uint32_t));if(!names)err=errno?errno:ENOMEM;
  else{for(uint32_t i=0;i<t->file_count;++i)names[i]=i;heap_sort(names,t->file_count,by_name,t);}
 }
 for(uint32_t k=0;!err&&prev&&k<plan->removed_count;++k){
  const SteamManifestFile *f=&prev->files[plan->removed[k]];if(f->flags&STEAM_FILE_DIRECTORY)continue;
  char p[PATHBUF];struct stat st,nt;
  if(join(p,s->game,f->name)){err=errno;break;}
  if(lstat(p,&st)||S_ISDIR(st.st_mode))continue;
  /* Case-only rename on a case-insensitive file system: the old spelling may
   * already name the new (committed) file. Never delete through it. */
  uint32_t j=find_name(t,names,t->file_count,f->name,1);char q[PATHBUF];
  if(j!=UINT32_MAX&&!join(q,s->game,t->files[j].name)&&!lstat(q,&nt)&&nt.st_dev==st.st_dev&&nt.st_ino==st.st_ino)continue;
  if(io_unlink(p)&&errno!=ENOENT)err=errno;
 }
 memory_free(names);
 if(!err&&prev&&plan->removed_count){
  order=memory_alloc((size_t)plan->removed_count*sizeof(uint32_t));
  if(!order)err=errno?errno:ENOMEM;
  else{uint32_t n=0;for(uint32_t k=0;k<plan->removed_count;++k)if(prev->files[plan->removed[k]].flags&STEAM_FILE_DIRECTORY)order[n++]=plan->removed[k];
   heap_sort(order,n,path_depth_cmp,prev);
   for(uint32_t k=0;k<n;++k){char p[PATHBUF];struct stat st;if(join(p,s->game,prev->files[order[k]].name))continue;
    if(!lstat(p,&st)&&S_ISDIR(st.st_mode)&&io_rmdir(p)&&errno!=ENOTEMPTY&&errno!=EEXIST&&errno!=ENOENT){err=errno;break;}}}
  /* Parents left empty by removals go too (also lets a case-only rename of
   * a directory take the new spelling on case-insensitive file systems). */
  for(uint32_t k=0;!err&&k<plan->removed_count;++k){
   const char *name=prev->files[plan->removed[k]].name;char p[PATHBUF];if(join(p,s->game,name))continue;
   size_t floor=strlen(s->game);
   for(size_t n=strlen(p);n>floor;){while(n>floor&&p[n-1]!='/')--n;if(n<=floor+1)break;p[--n]=0;
    struct stat st;if(lstat(p,&st)||!S_ISDIR(st.st_mode))break;
    if(io_rmdir(p)){if(errno!=ENOTEMPTY&&errno!=EEXIST&&errno!=ENOENT)err=errno;break;}}
  }
 }
 for(uint32_t i=0;!err&&i<t->file_count;++i){
  if(plan->file_action[i]!=INSTALL_FILE_WRITE||bit(committed,i))continue;
  if(pass_stop(&cp)){err=errno;break;}
  char sp[PATHBUF],fp[PATHBUF];
  if(staging_path(sp,s->game,plan->depot_id,i,"")||join(fp,s->game,t->files[i].name)||make_parents(s->game,t->files[i].name)){err=errno;break;}
  struct stat st;
  if(!lstat(fp,&st)&&(S_ISDIR(st.st_mode)||S_ISLNK(st.st_mode))&&remove_entry(fp,gs.st_dev)){err=errno;break;}
  if(replace_file(sp,fp,NULL)){err=errno;break;}
  cp.done+=t->files[i].size;pass_show(&cp,1);
 }
 for(uint32_t i=0;!err&&i<t->file_count;++i){
  if(plan->file_action[i]!=INSTALL_FILE_DIRECTORY)continue;
  char p[PATHBUF];if(join(p,s->game,t->files[i].name)||make_parents(s->game,t->files[i].name)||ensure_dir(p))err=errno;
 }
 for(uint32_t i=0;!err&&i<t->file_count;++i)
  if(plan->file_action[i]==INSTALL_FILE_LINK_COPY&&(pass_stop(&cp)||copy_link(s,i,plan->link_target[i],gs.st_dev,&cp)))err=errno;
 memory_free(order);memory_free(committed);
 if(err==ECANCELED){
  /* Paused or cancelled between two files: nothing is inconsistent beyond an interrupted commit
   * (marker kept, journal and sidecar kept); the next finish skips the verified data and goes on. */
  r.state=(uint32_t)s->resume_state;r.updated_utc=now_utc();(void)install_record_save(s->game,&r);errno=ECANCELED;return -1;}
 if(err){r.state=INSTALL_BROKEN;r.last_error=(uint32_t)err;r.updated_utc=now_utc();(void)install_record_save(s->game,&r);failure(ST_COMMIT,err);errno=err;return -1;}
 pass_show(&cp,1);
 sync_dir(s->game);
 /* 3. Metadata: stored manifest, journal, sidecar and staging cleanup, record. */
 char mp[PATHBUF];
 if(plan->target_gid){if(install_manifest_save(s->game,t)){err=errno;}}
 else if(!manifest_name(mp,s->game,plan->depot_id,""))(void)unlink_regular(mp);
 if(!err){char jp[PATHBUF];if(!journal_path(jp,s->game,plan->depot_id,""))(void)unlink_regular(jp);
  if(!sidecar_path(jp,s->game,plan->depot_id,""))(void)unlink_regular(jp);s->sidecar_disk=0;(void)clear_staging(s->game,plan->depot_id);}
 if(err){r.state=INSTALL_BROKEN;r.last_error=(uint32_t)err;(void)install_record_save(s->game,&r);failure(ST_COMMIT,err);errno=err;return -1;}
 uint64_t size=0;for(uint32_t i=0;i<t->file_count;++i)if(plan->file_action[i]!=INSTALL_FILE_SHADOWED&&(!(t->files[i].flags&(STEAM_FILE_DIRECTORY|STEAM_FILE_SYMLINK))||plan->file_action[i]==INSTALL_FILE_LINK_COPY))
  size=add_sat(size,plan->file_action[i]==INSTALL_FILE_LINK_COPY?t->files[plan->link_target[i]].size:t->files[i].size);
 if(plan->target_gid){r.depots[d].manifest_gid=plan->target_gid;r.depots[d].size=size;}
 else{for(uint32_t i=d;i+1<r.depot_count;++i)r.depots[i]=r.depots[i+1];memset(&r.depots[--r.depot_count],0,sizeof(InstallDepot));}
 r.size_on_disk=0;for(uint32_t i=0;i<r.depot_count;++i)r.size_on_disk=add_sat(r.size_on_disk,r.depots[i].size);
 int complete=install_record_complete(&r);
 r.state=complete?INSTALL_INSTALLED:(uint32_t)s->resume_state;r.last_error=0;r.updated_utc=now_utc();
 if(complete)r.flags&=~INSTALL_FLAG_FRESH;
 if(install_record_save(s->game,&r)){failure(ST_DEPOT_DONE,errno);return -1;}
 {char cp[PATHBUF];if(!commit_path(cp,s->game,plan->depot_id))(void)unlink_regular(cp);}
 stage(complete?ST_INSTALLED:ST_DEPOT_DONE,r.depot_count);
 return 0;
}
void install_session_close(InstallSession *s){
 if(!s)return;int e=errno;
 if(s->since_flush)(void)session_sync(s);
 session_free(s);errno=e;
}

/* ---- removal ---- */
static int remove_game(const char *game,atomic_int *cancelled,uint32_t appid){
 struct stat st;if(lstat(game,&st))return errno==ENOENT?1:-1;
 if(S_ISLNK(st.st_mode))return io_unlink(game)?-1:0; /* never follow: drop only the link */
 if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
 char m[PATHBUF];if(join(m,game,INSTALL_META)||ensure_dir(m))return -1;
 InstallRecord r;int rc=install_record_load(game,&r);
 if(rc<0&&errno==ENOTSUP)return -1;
 if(rc){memset(&r,0,sizeof(r));r.appid=appid;r.created_utc=now_utc();}
 if(r.state!=INSTALL_REMOVING){r.state=INSTALL_REMOVING;r.updated_utc=now_utc();
  if(install_record_save(game,&r)&&(errno!=ENOSPC||record_save_in_place(game,&r)))return -1;}
 stage(ST_REMOVE,0);
 char p[PATHBUF];memcpy(p,game,strlen(game)+1);
 if(remove_tree(p,st.st_dev,0,cancelled,INSTALL_META))return -1;
 /* Metadata last; the record goes away right before its directory. */
 memcpy(p,m,strlen(m)+1);
 if(remove_tree(p,st.st_dev,1,cancelled,"install.rec"))return -1;
 char rec[PATHBUF];if(meta(rec,game,"install.rec"))return -1;
 if(io_unlink(rec)&&errno!=ENOENT)return -1;
 if(io_rmdir(m)&&errno!=ENOENT)return -1;
 if(io_rmdir(game)&&errno!=ENOENT)return -1;
 return 0;
}
int install_remove(const char *root,uint32_t appid,atomic_int *cancelled){
 char game[PATHBUF];if(install_game_dir(root,appid,game,sizeof(game)))return -1;
 if(root_safe(root)){int e=errno;failure(ST_REMOVE,e);errno=e;return -1;}
 int rc=remove_game(game,cancelled,appid);
 if(rc<0){int e=errno;failure(ST_REMOVE,e);errno=e;return -1;}
 if(!rc){sync_dir(root);stage(ST_REMOVED,0);}
 return rc;
}

/* ---- move ---- */
/* Move progress counts each byte half when copied and half when read back (units = game bytes). */
static void move_note(Pass *v,uint64_t n){if(!v)return;v->read+=n;v->done=v->read/2;pass_show(v,0);}
static int hash_file(int fd,unsigned char *buf,size_t cap,unsigned char d[20],uint64_t *size,Pass *v){
 Sha1 c;sha1_init(&c);*size=0;
 for(;;){if(v&&pass_stop(v))return -1;ssize_t n=read(fd,buf,cap);if(n<0&&errno==EINTR)continue;if(n<0)return -1;if(!n)break;sha1_update(&c,buf,(size_t)n);*size+=(uint64_t)n;move_note(v,(uint64_t)n);}
 sha1_final(&c,d);return 0;
}
static int copy_verified(const char *src,const char *dst,unsigned char *buf,size_t cap,Pass *v){
 int in=io_open(src,O_RDONLY|O_NOFOLLOW,0),out=-1,rc=-1;unsigned char a[20],b[20];uint64_t na=0,nb=0;
 Sha1 c;sha1_init(&c);
 if(in<0)goto done;
 if(unlink_regular(dst))goto done;
 out=io_open(dst,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0644);if(out<0)goto done;
 for(;;){if(v&&pass_stop(v))goto done;ssize_t n=read(in,buf,cap);if(n<0&&errno==EINTR)continue;if(n<0)goto done;if(!n)break;
  sha1_update(&c,buf,(size_t)n);if(io_write(out,buf,(size_t)n))goto done;na+=(uint64_t)n;move_note(v,(uint64_t)n);}
 sha1_final(&c,a);
 if(io_fsync(out))goto done;
 if(close(out)){out=-1;goto done;}
 out=io_open(dst,O_RDONLY|O_NOFOLLOW,0);if(out<0||hash_file(out,buf,cap,b,&nb,v))goto done;
 if(na!=nb||memcmp(a,b,20)){errno=EIO;goto done;}
 rc=0;
 done:{int e=errno;if(in>=0)close(in);if(out>=0)close(out);errno=e;}
 return rc;
}
/* The metadata a move leaves behind: the install record (written for the copy by the move itself) and the state of an
 * install/update session (Steam journals, verification state and checkpoints, staging; Epic/GOG journals, staging and
 * direct-write marks; commit marks; temporaries). Everything else moves with the game - the stored manifests of every
 * provider, epic-game.bin / gog-game.bin (launch records), skipped.bin, options.bin, languages, launch caches - so a moved
 * game launches like before (1.4.2 review: the old allowlist kept only Steam's files and left Epic/GOG games unlaunchable). */
static int skip_meta(const char *name){
 static const char *const exact[]={"install.rec","install.rec.tmp","install.rec.bak","staging"};
 static const char *const prefix[]={"journal-","verified-","check-","commit-","epic-journal-","gog-journal-","epic-stage-","gog-stage-",
  "epic-direct-","gog-direct-"};
 size_t n=strlen(name);
 for(unsigned i=0;i<sizeof(exact)/sizeof(exact[0]);++i)if(!strcmp(name,exact[i]))return 1;
 for(unsigned i=0;i<sizeof(prefix)/sizeof(prefix[0]);++i)if(!strncmp(name,prefix[i],strlen(prefix[i])))return 1;
 return n>4&&!strcmp(name+n-4,".tmp");
}
typedef struct {uint64_t total,raw,files;} Tally;   /* allocation (block-rounded), file bytes, regular files */
/* Walks src; with dst copies (directories created, files verified), else sums sizes. A directory read error fails the walk
 * (never taken for the end of a directory: the copy would be incomplete). */
static int walk_copy(char *src,char *dst,dev_t dev,unsigned depth,int in_meta,uint32_t block,Tally *t,Pass *v,atomic_int *cancelled){
 if(depth>INSTALL_TREE_MAX_DEPTH){errno=ELOOP;return -1;}
 size_t ns=strlen(src),nd=dst?strlen(dst):0;
 int fd=open(src,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return -1;
 DIR *d=fdopendir(fd);if(!d){int e=errno;close(fd);errno=e;return -1;}
 struct dirent *e;int rc=0;unsigned long count=0;
 while(!rc){
  errno=0;if(!(e=readdir(d))){if(errno)rc=-1;break;}
  if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
  if(++count>INSTALL_SCAN_MAX_ENTRIES*10ul){errno=E2BIG;rc=-1;break;}
  if(cancelled&&atomic_load(cancelled)){errno=ECANCELED;rc=-1;break;}
  if(in_meta&&skip_meta(e->d_name))continue;
  size_t k=strlen(e->d_name);if(ns+1+k>=PATHBUF||(dst&&nd+1+k>=PATHBUF)){errno=ENAMETOOLONG;rc=-1;break;}
  src[ns]='/';memcpy(src+ns+1,e->d_name,k+1);if(dst){dst[nd]='/';memcpy(dst+nd+1,e->d_name,k+1);}
  struct stat st;
  if(lstat(src,&st))rc=-1;
  else if(S_ISDIR(st.st_mode)){
   if(st.st_dev!=dev){errno=EXDEV;rc=-1;}
   else{int meta_dir=depth==0&&!strcmp(e->d_name,INSTALL_META);
    if(dst&&ensure_dir(dst))rc=-1;
    else{t->total=add_sat(t->total,block?block:4096);rc=walk_copy(src,dst,dev,depth+1,meta_dir,block,t,v,cancelled);}}
  }
  else if(S_ISREG(st.st_mode)){
   t->total=add_sat(t->total,round_up((uint64_t)st.st_size,block));t->raw=add_sat(t->raw,(uint64_t)st.st_size);++t->files;
   if(dst&&copy_verified(src,dst,v->buf,v->cap,v))rc=-1;
  }
  src[ns]=0;if(dst)dst[nd]=0;
 }
 {int x=errno;closedir(d);errno=x;}
 return rc;
}
/* Move transactions (1.4.2 review): "<private>/move-<id>.txn" in the launcher's private storage on /data, written after the
 * copy was verified and before the copy is switched to INSTALLED+MOVED. Recovery removes a source only on such a record that
 * names both targets and matches the copy's inventory - a record on a drive (untrusted: it can be prepared on a PC) never
 * authorizes deleting a game on another drive. Off (no private dir): switched moves are not completed by recovery. */
enum {TXN_SIZE=36};
static char txn_dir[PATHBUF];
void install_store_set_private_dir(const char *dir){
 size_t n=dir?strlen(dir):0;if(n>=sizeof(txn_dir))n=0;memcpy(txn_dir,dir?dir:"",n);txn_dir[n]=0;
}
static int txn_path(char out[PATHBUF],uint32_t appid,const char *suffix){
 if(!txn_dir[0]){errno=ENOTSUP;return -1;}
 char name[40];snprintf(name,sizeof(name),"move-%08x.txn%s",(unsigned)appid,suffix);return join(out,txn_dir,name);
}
typedef struct {uint32_t appid,from,to;uint64_t files,raw;} MoveTxn;
static int txn_save(const MoveTxn *x){
 char tmp[PATHBUF],final[PATHBUF];if(txn_path(tmp,x->appid,".tmp")||txn_path(final,x->appid,"")||ensure_dir(txn_dir))return -1;
 unsigned char b[TXN_SIZE-4];memcpy(b,"PMV1",4);put(b+4,x->appid,4);put(b+8,x->from,4);put(b+12,x->to,4);put(b+16,x->files,8);put(b+24,x->raw,8);
 Out o;if(out_open(&o,tmp))return -1;out_put(&o,b,sizeof(b));return out_commit(&o,tmp,final,NULL,txn_dir);
}
/* 0 loaded, 1 none, -1 unreadable or corrupt. */
static int txn_load(uint32_t appid,MoveTxn *x){
 char p[PATHBUF];if(txn_path(p,appid,""))return 1;
 int fd=open(p,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT?1:-1;
 unsigned char b[TXN_SIZE+1];ssize_t n;do n=read(fd,b,sizeof(b));while(n<0&&errno==EINTR);close(fd);
 if(n!=TXN_SIZE||memcmp(b,"PMV1",4)||crc32_update(0,b,TXN_SIZE-4)!=(uint32_t)get(b+TXN_SIZE-4,4)){errno=EBADMSG;return -1;}
 x->appid=(uint32_t)get(b+4,4);x->from=(uint32_t)get(b+8,4);x->to=(uint32_t)get(b+12,4);x->files=get(b+16,8);x->raw=get(b+24,8);
 if(x->appid!=appid){errno=EBADMSG;return -1;}
 return 0;
}
static void txn_drop(uint32_t appid){char p[PATHBUF];if(!txn_path(p,appid,"")&&!unlink_regular(p))sync_dir(txn_dir);}
/* Inventory of an installed game folder (what a move copies): 0 and *t, or -1 errno. */
static int inventory(const char *game,Tally *t){
 char p[PATHBUF];struct stat st;memset(t,0,sizeof(*t));
 if(lstat(game,&st))return -1;if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
 memcpy(p,game,strlen(game)+1);return walk_copy(p,NULL,st.st_dev,0,0,4096,t,NULL,NULL);
}
int install_move(const StorageTarget *from,const StorageTarget *to,uint32_t appid,uint64_t keep_free,atomic_int *cancelled){
 return install_move_ex(from,to,appid,keep_free,cancelled,NULL,NULL);
}
int install_move_ex(const StorageTarget *from,const StorageTarget *to,uint32_t appid,uint64_t keep_free,atomic_int *cancelled,InstallProgressFn progress,void *ctx){
 if(!from||!to||from->id==to->id||(from->status!=STORAGE_STATUS_READY&&from->status!=STORAGE_STATUS_FULL)||to->status!=STORAGE_STATUS_READY){errno=EINVAL;return -1;}
 char sg[PATHBUF],dg[PATHBUF];
 if(install_game_dir(from->games,appid,sg,sizeof(sg))||install_game_dir(to->games,appid,dg,sizeof(dg)))return -1;
 if(root_safe(from->games)||root_safe(to->games))return -1;
 InstallRecord r;int rc=install_record_load(sg,&r);
 if(rc){if(rc==1)errno=ENOENT;return -1;}
 if(r.state!=INSTALL_INSTALLED){errno=EBUSY;return -1;}
 struct stat st;if(lstat(sg,&st)||!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
 if(!lstat(dg,&st)){
  InstallRecord x;int have=install_record_load(dg,&x);
  if(have||x.state!=INSTALL_STAGING||!(x.flags&INSTALL_FLAG_MOVING)){errno=EEXIST;return -1;}
  if(remove_game(dg,cancelled,appid)<0)return -1;
 }
 stage(ST_MOVE,0);
 Pass v;if(pass_open(&v,cancelled,progress,ctx,INSTALL_PROGRESS_MOVE))return -1;
 char a[PATHBUF],b[PATHBUF];Tally size={0,0,0};memcpy(a,sg,strlen(sg)+1);
 struct stat ss;if(lstat(sg,&ss)){pass_close(&v);return -1;}
 if(walk_copy(a,NULL,ss.st_dev,0,0,to->block_size,&size,&v,cancelled)){int e=errno;pass_close(&v);failure(ST_MOVE,e);errno=e;return -1;}
 uint64_t avail=0,total=size.total;int space=total>UINT64_MAX-keep_free?(errno=ENOSPC,1):install_space_check(to->mount,total+keep_free,&avail);
 if(space){int e=space==1?ENOSPC:errno;pass_close(&v);failure(ST_MOVE,e);errno=e;return -1;}
 v.total=size.raw;pass_show(&v,1);
 InstallRecord x=r;x.state=INSTALL_STAGING;x.flags=INSTALL_FLAG_MOVING;x.target_id=to->id;x.moved_from=from->id;x.updated_utc=now_utc();
 int err=0;char m[PATHBUF];
 if(ensure_root(to->games)||ensure_dir(dg)||join(m,dg,INSTALL_META)||ensure_dir(m)||install_record_save(dg,&x))err=errno;
 Tally copied={0,0,0},check;
 if(!err){memcpy(a,sg,strlen(sg)+1);memcpy(b,dg,strlen(dg)+1);if(walk_copy(a,b,ss.st_dev,0,0,to->block_size,&copied,&v,cancelled))err=errno;}
 pass_close(&v);
 /* The copy's own inventory (read from the destination) must be what was copied before the source may go. */
 if(!err){if(inventory(dg,&check))err=errno?errno:EIO;else if(check.files!=copied.files||check.raw!=copied.raw)err=EIO;}
 MoveTxn txn={appid,from->id,to->id,copied.files,copied.raw};
 if(!err&&txn_dir[0]&&txn_save(&txn))err=errno;
 if(!err){x.state=INSTALL_INSTALLED;x.flags=INSTALL_FLAG_MOVED;x.updated_utc=now_utc();if(install_record_save(dg,&x))err=errno;}
 if(err&&txn_dir[0])txn_drop(appid);
 if(err){(void)remove_game(dg,NULL,appid);failure(ST_MOVE,err);errno=err;return -1;}
 sync_dir(to->games);
 /* Switched: the copy is authoritative. Source removal failures are recovered later. */
 if(remove_game(sg,cancelled,appid)<0){failure(ST_REMOVE,errno);stage(ST_MOVED,1);return 0;}
 x.flags=0;x.updated_utc=now_utc();if(!install_record_save(dg,&x))txn_drop(appid);
 sync_dir(from->games);stage(ST_MOVED,0);
 return 0;
}

/* ---- scan and recovery ---- */
/* Game folder "<key>-<local>" (game_id.h): steam-<appid>, epic-<n>, ... nothing may follow the number. */
static int parse_appid(const char *name,uint32_t *appid){
 uint32_t id=0;size_t n=game_id_parse_stem(name,&id);if(!n||name[n])return 0;
 *appid=id;return 1;
}
static int unverified(const StorageTarget *t){return t->kind!=STORAGE_KIND_INTERNAL&&t->status==STORAGE_STATUS_NOT_WRITABLE;}
int install_scan(const StorageTarget *targets,unsigned target_count,InstallScanEntry *out,unsigned capacity,unsigned *count){
 if((!targets&&target_count)||(!out&&capacity)||!count){errno=EINVAL;return -1;}
 *count=0;int truncated=0;
 for(unsigned t=0;t<target_count;++t){
  const StorageTarget *g=&targets[t];
  if(!storage_target_listable(g))continue;   /* never only READY: a failed write probe must not hide installed games */
  if(root_safe(g->games))continue;   /* a link as the games folder of a drive: nothing listed through it */
  DIR *d=opendir(g->games);if(!d)continue;
  struct dirent *e;unsigned seen=0;
  while((e=readdir(d))&&seen++<INSTALL_SCAN_MAX_ENTRIES){
   uint32_t appid;if(!parse_appid(e->d_name,&appid))continue;
   char game[PATHBUF];struct stat st;
   if(install_game_dir(g->games,appid,game,sizeof(game))||lstat(game,&st)||!S_ISDIR(st.st_mode))continue;
   if(*count>=capacity){truncated=1;continue;}
   InstallScanEntry *x=&out[(*count)++];memset(x,0,sizeof(*x));x->appid=appid;x->target_id=g->id;
   InstallRecord r;int rc=install_record_load(game,&r);
   x->record=rc==0?0:(rc==1?1:-1);
   if(!rc&&r.appid==appid){x->state=r.state;x->flags=r.flags;x->moved_from=r.moved_from;x->depot_count=r.depot_count;x->build_id=r.build_id;x->size_on_disk=r.size_on_disk;x->updated_utc=r.updated_utc;}
   else{x->state=INSTALL_BROKEN;if(!rc)x->record=-1;}
  }
  closedir(d);
 }
 /* A drive listed only through the read checks (NOT_WRITABLE: its writability unverified) never shadows the same game on a
  * verified target (READY, READ_ONLY, FULL) or on the internal drive: its duplicate is dropped here, so the UI table and the
  * download manager's selection (details, launch) both keep the verified copy; a USB copy is used only while it is the
  * only one. */
 unsigned k=0;
 for(unsigned i=0;i<*count;++i){
  int drop=0;const StorageTarget *g=NULL;
  for(unsigned t=0;t<target_count&&!g;++t)if(targets[t].id==out[i].target_id)g=&targets[t];
  if(g&&unverified(g))for(unsigned j=0;j<*count&&!drop;++j){
   if(j==i||out[j].appid!=out[i].appid)continue;
   for(unsigned t=0;t<target_count;++t)if(targets[t].id==out[j].target_id){drop=!unverified(&targets[t]);break;}
  }
  if(!drop)out[k++]=out[i];
 }
 *count=k;
 stage(ST_SCAN,*count);
 return truncated;
}
static const StorageTarget *target_by_id(const StorageTarget *t,unsigned n,uint32_t id){
 for(unsigned i=0;i<n;++i)if(t[i].id==id)return &t[i];return NULL;
}
int install_recover(const StorageTarget *targets,unsigned target_count,atomic_int *cancelled,unsigned *actions){
 if(!targets&&target_count){errno=EINVAL;return -1;}
 if(actions)*actions=0;
 InstallScanEntry *v=memory_alloc(RECOVER_ENTRIES*sizeof(InstallScanEntry));if(!v)return -1;
 unsigned n=0,done=0;int rc=0;
 if(install_scan(targets,target_count,v,RECOVER_ENTRIES,&n)<0){int e=errno;memory_free(v);errno=e;return -1;}
 for(unsigned i=0;i<n&&!rc;++i){
  InstallScanEntry *x=&v[i];const StorageTarget *g=target_by_id(targets,target_count,x->target_id);
  if(!g||g->status!=STORAGE_STATUS_READY||x->record)continue;
  if(x->state==INSTALL_REMOVING||(x->state==INSTALL_STAGING&&(x->flags&INSTALL_FLAG_MOVING))){
   if(install_remove(g->games,x->appid,cancelled)<0){if(errno==ECANCELED)rc=-1;}else{++done;x->state=INSTALL_NONE;}
  }
 }
 for(unsigned i=0;i<n&&!rc;++i){
  InstallScanEntry *x=&v[i];if(x->record||x->state!=INSTALL_INSTALLED||!(x->flags&INSTALL_FLAG_MOVED))continue;
  const StorageTarget *g=target_by_id(targets,target_count,x->target_id);if(!g||g->status!=STORAGE_STATUS_READY)continue;
  /* Only a move of ours completes: its private record names both targets and the copy still holds what was copied. */
  char game[PATHBUF];MoveTxn txn;Tally have;
  if(install_game_dir(g->games,x->appid,game,sizeof(game)))continue;
  if(txn_load(x->appid,&txn)||txn.from!=x->moved_from||txn.to!=x->target_id){failure(ST_RECOVER,EPERM);continue;}
  if(inventory(game,&have)||have.files!=txn.files||have.raw!=txn.raw){failure(ST_RECOVER,EIO);continue;}
  for(unsigned j=0;j<n;++j){
   InstallScanEntry *y=&v[j];if(j==i||y->appid!=x->appid||y->target_id!=x->moved_from||y->state==INSTALL_NONE)continue;
   const StorageTarget *s=target_by_id(targets,target_count,y->target_id);if(!s||s->status!=STORAGE_STATUS_READY)continue;
   if(install_remove(s->games,y->appid,cancelled)<0){if(errno==ECANCELED)rc=-1;break;}
   y->state=INSTALL_NONE;++done;
  }
  if(rc)break;
  InstallRecord r;
  if(!install_record_load(game,&r)){r.flags&=~INSTALL_FLAG_MOVED;r.updated_utc=now_utc();if(!install_record_save(game,&r)){++done;txn_drop(x->appid);}}
 }
 memory_free(v);
 stage(ST_RECOVER,done);
 if(actions)*actions=done;
 return rc;
}
