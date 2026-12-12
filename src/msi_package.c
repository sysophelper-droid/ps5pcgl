/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Windows Installer packages installed into the prefix without running msiexec | Pakiety Instalatora Windows instalowane w prefiksie bez uruchamiania msiexec
 * Windows Installer packages into a game's prefix without the installer (msi_package.h, docs/MSI_PACKAGE.md). The idea and the
 * rules (standard folders of 64-bit Windows 7 for all users, conditions, formatted text, the 32-bit registry view of a
 * component without msidbComponentAttributes64bit) follow Playden's msi_package.cpp (leolobato/playden-ps5 98cb2d9,
 * GPL-3.0-only); this is a new implementation in C over file descriptors and memory_budget, with libmspack for cabinets. */
#include "msi_package.h"
#include "app_paths.h"
#include "cab_view.h"
#include "memory_budget.h"
#include "runtime_prospero.h"
#include <mspack.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH 1024
#define ENDCHAIN 0xfffffffeu
#define NOSTREAM 0xffffffffu
#define NONE 0xffffffffu
#define CFB_SIG "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1"

static uint16_t le16(const unsigned char *p){return (uint16_t)(p[0]|p[1]<<8);}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static int read_at(int fd,void *buf,size_t n,off_t at){
 size_t done=0;
 while(done<n){ssize_t r=pread(fd,(char *)buf+done,n-done,at+(off_t)done);if(r<0&&errno==EINTR)continue;if(r<=0){errno=r?errno:EINVAL;return -1;}done+=(size_t)r;}
 return 0;}
static int write_all(int fd,const void *buf,size_t n){
 size_t done=0;
 while(done<n){ssize_t w=write(fd,(const char *)buf+done,n-done);if(w<0&&errno==EINTR)continue;if(w<=0)return -1;done+=(size_t)w;}
 return 0;}
static int join(char *out,size_t cap,const char *a,const char *b){
 int n=snprintf(out,cap,"%s/%s",a,b);if(n<0||(size_t)n>=cap){errno=ENAMETOOLONG;return -1;}return 0;}
static int ascii_lower(int c){return c>='A'&&c<='Z'?c+32:c;}
static int same_ci(const char *a,size_t an,const char *b,size_t bn){
 if(an!=bn)return 0;for(size_t i=0;i<an;++i)if(ascii_lower((unsigned char)a[i])!=ascii_lower((unsigned char)b[i]))return 0;return 1;}
static int same(const char *a,size_t an,const char *b){size_t bn=strlen(b);return an==bn&&!memcmp(a,b,an);}

/* ===================================================================== compound file */
typedef struct {char name[MSI_STREAM_NAME];uint32_t start;uint64_t size;} Stream;
struct MsiCfb {int fd;off_t base;uint64_t size;uint32_t ss,cutoff,nsec,nfat,nmfat;uint32_t *fat,*mfat;unsigned char *mini;uint64_t mini_size;Stream *st;unsigned count;};

/* MSI packs stream names: 0x3800-0x47ff two characters, 0x4800-0x483f one, 0x4840 the table mark "!". */
static void decode_name(const unsigned char *raw,unsigned units,char *out){
 static const char a[]="0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._";
 size_t o=0;
 for(unsigned i=0;i<units&&o+3<MSI_STREAM_NAME;++i){
  unsigned u=le16(raw+2*i);if(!u)break;
  if(u>=0x3800&&u<0x4800){u-=0x3800;out[o++]=a[u&0x3f];out[o++]=a[(u>>6)&0x3f];}
  else if(u>=0x4800&&u<0x4840)out[o++]=a[u-0x4800];
  else if(u==0x4840)out[o++]='!';
  else out[o++]=u>=0x20&&u<0x7f?(char)u:'?';
 }
 out[o]=0;}
static int sector_ok(const MsiCfb *c,uint32_t s){return s<c->nsec&&s<c->nfat;}
static off_t sector_at(const MsiCfb *c,uint32_t s){return c->base+(off_t)(((uint64_t)s+1u)*c->ss);}
/* Every byte of a stream through put(ctx, bytes, n); regular sectors (FAT) or mini sectors (mini FAT, mini stream). */
typedef int (*Put)(void *,const unsigned char *,size_t);
static int walk(const MsiCfb *c,uint32_t start,uint64_t size,Put put,void *ctx){
 int mini=size<c->cutoff;uint32_t unit=mini?64u:c->ss,s=start;uint64_t left=size,limit=mini?c->nmfat:c->nfat;
 unsigned char *buf=mini?NULL:memory_alloc(c->ss);if(!mini&&!buf){errno=ENOMEM;return -1;}
 int rc=0;
 for(uint64_t steps=0;left;++steps){
  size_t take=left<unit?(size_t)left:unit;
  if(steps>limit||s>=limit){errno=EINVAL;rc=-1;break;}
  if(mini){uint64_t at=(uint64_t)s*64u;if(at+take>c->mini_size){errno=EINVAL;rc=-1;break;}if(put(ctx,c->mini+at,take)){rc=-1;break;}s=c->mfat[s];}
  else{if(!sector_ok(c,s)||(uint64_t)sector_at(c,s)+take>(uint64_t)c->base+c->size||read_at(c->fd,buf,take,sector_at(c,s))){errno=EINVAL;rc=-1;break;}
   if(put(ctx,buf,take)){rc=-1;break;}s=c->fat[s];}
  left-=take;
 }
 memory_free(buf);return rc;}
typedef struct {unsigned char *p;size_t n;} Mem;
static int put_mem(void *ctx,const unsigned char *b,size_t n){Mem *m=ctx;memcpy(m->p+m->n,b,n);m->n+=n;return 0;}
static int put_fd(void *ctx,const unsigned char *b,size_t n){return write_all(*(int *)ctx,b,n);}
/* A chain of unknown length (directory, mini FAT, DIFAT is separate): sector numbers into ids, at most max. */
static int chain(const MsiCfb *c,uint32_t start,uint32_t *ids,uint32_t max,uint32_t *count){
 uint32_t n=0;
 for(uint32_t s=start;s!=ENDCHAIN;s=c->fat[s]){if(n>=max||!sector_ok(c,s)){errno=n>=max?EFBIG:EINVAL;return -1;}ids[n++]=s;}
 *count=n;return 0;}
int msi_cfb_header_at(int fd,off_t base){
 unsigned char h[34];
 return !read_at(fd,h,sizeof(h),base)&&!memcmp(h,CFB_SIG,8)&&(le16(h+30)==9||le16(h+30)==12)&&le16(h+32)==6;}
void msi_cfb_close(MsiCfb *c){if(!c)return;memory_free(c->fat);memory_free(c->mfat);memory_free(c->mini);memory_free(c->st);memory_free(c);}
int msi_cfb_open(MsiCfb **out,int fd,off_t base,uint64_t size){
 if(!out){errno=EINVAL;return -1;}*out=NULL;
 if(fd<0||base<0||size<1024){errno=EINVAL;return -1;}
 if(size>MSI_PACKAGE_MAX){errno=EFBIG;return -1;}
 unsigned char h[512];if(read_at(fd,h,sizeof(h),base))return -1;
 if(memcmp(h,CFB_SIG,8)||(le16(h+30)!=9&&le16(h+30)!=12)||le16(h+32)!=6){errno=EINVAL;return -1;}
 MsiCfb *c=memory_calloc(1,sizeof(*c));uint32_t *ids=NULL,*dirs=NULL;unsigned char *sec=NULL;
 if(!c){errno=ENOMEM;return -1;}
 c->fd=fd;c->base=base;c->size=size;c->ss=1u<<le16(h+30);c->cutoff=le32(h+56);
 uint64_t nsec=(size+c->ss-1)/c->ss-1u;uint32_t per=c->ss/4u,nfat=le32(h+44);
 if(c->cutoff<64||c->cutoff>(1u<<20)||!nfat||nsec<1){errno=EINVAL;goto fail;}
 if(nsec>MSI_SECTORS_MAX||(uint64_t)nfat*per>(uint64_t)MSI_SECTORS_MAX+per){errno=EFBIG;goto fail;}
 if(nfat>nsec){errno=EINVAL;goto fail;}
 c->nsec=(uint32_t)nsec;
 if(!(ids=memory_alloc((size_t)nfat*4u))||!(sec=memory_alloc(c->ss))||!(c->fat=memory_alloc((size_t)nfat*c->ss))){errno=ENOMEM;goto fail;}
 uint32_t got=0;
 for(uint32_t i=0;i<109&&got<nfat;++i)ids[got++]=le32(h+76+i*4);
 uint32_t next=le32(h+68);
 for(uint32_t steps=0;got<nfat;++steps){
  if(steps>c->nsec||next>=c->nsec||read_at(fd,sec,c->ss,base+(off_t)(((uint64_t)next+1u)*c->ss))){errno=EINVAL;goto fail;}
  for(uint32_t i=0;i+1<per&&got<nfat;++i)ids[got++]=le32(sec+i*4);
  next=le32(sec+(per-1)*4);
 }
 for(uint32_t i=0;i<nfat;++i){
  if(ids[i]>=c->nsec||read_at(fd,sec,c->ss,base+(off_t)(((uint64_t)ids[i]+1u)*c->ss))){errno=EINVAL;goto fail;}
  for(uint32_t k=0;k<per;++k)c->fat[(size_t)i*per+k]=le32(sec+k*4);
 }
 c->nfat=nfat*per;
 /* Directory: 128-byte entries; type 2 stream, 5 root (the mini stream); name length @64, type @66, start @116, size @120. */
 uint32_t maxdir=MSI_DIR_ENTRIES*128u/c->ss+1u,ndir=0;
 if(!(dirs=memory_alloc((size_t)maxdir*4u))||!(c->st=memory_alloc((size_t)MSI_DIR_ENTRIES*sizeof(Stream)))){errno=ENOMEM;goto fail;}
 if(chain(c,le32(h+48),dirs,maxdir,&ndir))goto fail;
 if(!ndir){errno=EINVAL;goto fail;}
 uint32_t mini_start=ENDCHAIN;uint64_t mini_size=0;int root=0;
 for(uint32_t d=0;d<ndir;++d){
  if(read_at(fd,sec,c->ss,sector_at(c,dirs[d]))){errno=EINVAL;goto fail;}
  for(uint32_t e=0;e<c->ss/128u;++e){
   const unsigned char *x=sec+e*128u;unsigned type=x[66];uint64_t len=le32(x+120);
   if(c->ss==4096)len|=(uint64_t)le32(x+124)<<32;
   if(type==5&&!root&&!d&&!e){root=1;mini_start=le32(x+116);mini_size=len;continue;}
   if(type!=2)continue;
   if(c->count>=MSI_DIR_ENTRIES){errno=EFBIG;goto fail;}
   unsigned bytes=le16(x+64);Stream *s=&c->st[c->count++];
   decode_name(x,bytes>=2&&bytes<=64?bytes/2u-1u:0,s->name);s->start=le32(x+116);s->size=len;
  }
 }
 if(!root){errno=EINVAL;goto fail;}
 /* The mini FAT and the mini stream (small streams: _StringPool, most tables). */
 uint32_t mfat_count=le32(h+64);
 if(mfat_count&&mini_size){
  if(mini_size>MSI_MINI_MAX||(uint64_t)mfat_count*c->ss>MSI_MINI_MAX){errno=EFBIG;goto fail;}
  uint32_t n=0,*mids=memory_alloc((size_t)mfat_count*4u);if(!mids){errno=ENOMEM;goto fail;}
  if(chain(c,le32(h+60),mids,mfat_count,&n)){memory_free(mids);goto fail;}
  if(!(c->mfat=memory_alloc((size_t)n*c->ss+4u))){memory_free(mids);errno=ENOMEM;goto fail;}
  for(uint32_t i=0;i<n;++i){
   if(read_at(fd,sec,c->ss,sector_at(c,mids[i]))){memory_free(mids);errno=EINVAL;goto fail;}
   for(uint32_t k=0;k<per;++k)c->mfat[(size_t)i*per+k]=le32(sec+k*4);
  }
  memory_free(mids);c->nmfat=n*per;
  if(!(c->mini=memory_alloc((size_t)mini_size))){errno=ENOMEM;goto fail;}
  Mem m={c->mini,0};uint32_t cut=c->cutoff;c->cutoff=0;   /* the mini stream itself lives in regular sectors */
  int r=walk(c,mini_start,mini_size,put_mem,&m);c->cutoff=cut;
  if(r)goto fail;
  c->mini_size=mini_size;
 }
 memory_free(ids);memory_free(dirs);memory_free(sec);*out=c;return 0;
 fail:{int e=errno?errno:EINVAL;memory_free(ids);memory_free(dirs);memory_free(sec);msi_cfb_close(c);errno=e;return -1;}
}
unsigned msi_cfb_count(const MsiCfb *c){return c?c->count:0;}
const char *msi_cfb_name(const MsiCfb *c,unsigned i){return c&&i<c->count?c->st[i].name:NULL;}
uint64_t msi_cfb_size(const MsiCfb *c,unsigned i){return c&&i<c->count?c->st[i].size:0;}
int msi_cfb_find(const MsiCfb *c,const char *name){
 if(!c||!name)return -1;for(unsigned i=0;i<c->count;++i)if(!strcmp(c->st[i].name,name))return (int)i;return -1;}
static int stream_ok(const MsiCfb *c,unsigned i){
 const Stream *s=&c->st[i];
 if(s->size<c->cutoff)return !s->size||(c->mini&&s->size<=c->mini_size);
 return s->size<=c->size;}
int msi_cfb_read(const MsiCfb *c,unsigned i,size_t limit,unsigned char **data,size_t *size){
 if(!c||i>=c->count||!data||!size){errno=EINVAL;return -1;}
 *data=NULL;*size=0;
 if(c->st[i].size>limit){errno=EFBIG;return -1;}
 if(!stream_ok(c,i)){errno=EINVAL;return -1;}
 Mem m={memory_alloc((size_t)c->st[i].size+1u),0};if(!m.p){errno=ENOMEM;return -1;}
 if(walk(c,c->st[i].start,c->st[i].size,put_mem,&m)){int e=errno;memory_free(m.p);errno=e;return -1;}
 *data=m.p;*size=m.n;return 0;}
int msi_cfb_extent(const MsiCfb *c,unsigned i,off_t *offset){
 if(!c||i>=c->count||!offset)return -1;
 const Stream *s=&c->st[i];
 if(!s->size||s->size<c->cutoff)return -1;
 uint64_t n=(s->size+c->ss-1)/c->ss;
 if((uint64_t)s->start+n>c->nsec||(uint64_t)s->start+n>c->nfat)return -1;
 for(uint64_t k=0;k+1<n;++k)if(c->fat[s->start+k]!=s->start+k+1u)return -1;
 off_t at=sector_at(c,s->start);
 if((uint64_t)(at-c->base)+s->size>c->size)return -1;
 *offset=at;return 0;}
int msi_cfb_copy(const MsiCfb *c,unsigned i,const char *path){
 if(!c||i>=c->count||!path){errno=EINVAL;return -1;}
 if(!stream_ok(c,i)){errno=EINVAL;return -1;}
 int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600);if(fd<0)return -1;
 int rc=walk(c,c->st[i].start,c->st[i].size,put_fd,&fd),e=errno;
 if(close(fd)&&!rc){rc=-1;e=errno;}
 if(rc){unlink(path);errno=e;}
 return rc;}

/* ===================================================================== installer database */
typedef struct {uint32_t table,name;unsigned number,type;} Column;
struct MsiDb {MsiCfb *cfb;unsigned char *pool,*text;size_t pool_size,text_size;uint32_t *off,*len;uint32_t nstr;unsigned sref;Column *col;unsigned ncol;};
enum {T_STRING=0x0800,T_VALID=0x0100,T_NULLABLE=0x1000,T_TEMPORARY=0x4000};
static const char *string_of(const MsiDb *db,uint32_t id,size_t *n){
 if(!id||id>=db->nstr){*n=0;return NULL;}*n=db->len[id];return (const char *)db->text+db->off[id];}
static int string_is(const MsiDb *db,uint32_t id,const char *s){size_t n;const char *p=string_of(db,id,&n);return p&&same(p,n,s);}
void msi_db_close(MsiDb *db){
 if(!db)return;msi_cfb_close(db->cfb);memory_free(db->pool);memory_free(db->text);memory_free(db->off);memory_free(db->len);memory_free(db->col);memory_free(db);}
const MsiCfb *msi_db_cfb(const MsiDb *db){return db?db->cfb:NULL;}
static uint32_t ref_at(const unsigned char *p,unsigned w){return w==3?(uint32_t)le16(p)|(uint32_t)p[2]<<16:le16(p);}
int msi_db_open(MsiDb **out,int fd,off_t base,uint64_t size){
 if(!out){errno=EINVAL;return -1;}*out=NULL;
 MsiDb *db=memory_calloc(1,sizeof(*db));unsigned char *cols=NULL;size_t ncols=0;
 if(!db){errno=ENOMEM;return -1;}
 if(msi_cfb_open(&db->cfb,fd,base,size))goto fail;
 int ip=msi_cfb_find(db->cfb,"!_StringPool"),id=msi_cfb_find(db->cfb,"!_StringData"),ic=msi_cfb_find(db->cfb,"!_Columns");
 if(ip<0||id<0||ic<0){errno=EINVAL;goto fail;}
 if(msi_cfb_read(db->cfb,(unsigned)ip,MSI_STREAM_MAX,&db->pool,&db->pool_size)||msi_cfb_read(db->cfb,(unsigned)id,MSI_STREAM_MAX,&db->text,&db->text_size))goto fail;
 if(db->pool_size<4){errno=EINVAL;goto fail;}
 /* The code page word's top bit: string references take three bytes. Entries: length, reference count; a zero length with
  * references is a long string whose length is the next entry (low word, high word). Ids start at 1 (0 = null). */
 db->sref=le32(db->pool)&0x80000000u?3u:2u;
 size_t entries=(db->pool_size-4)/4;
 if(entries+1>MSI_STRINGS_MAX){errno=EFBIG;goto fail;}
 if(!(db->off=memory_alloc((entries+1)*4u))||!(db->len=memory_alloc((entries+1)*4u))){errno=ENOMEM;goto fail;}
 db->off[0]=db->len[0]=0;db->nstr=1;
 size_t at=4,offset=0;
 while(at+4<=db->pool_size){
  uint32_t n=le16(db->pool+at),refs=le16(db->pool+at+2);
  if(!n&&refs){if(at+8>db->pool_size){errno=EINVAL;goto fail;}n=(uint32_t)le16(db->pool+at+6)<<16|le16(db->pool+at+4);at+=8;}
  else at+=4;
  if(offset+n>db->text_size){errno=EINVAL;goto fail;}
  db->off[db->nstr]=(uint32_t)offset;db->len[db->nstr]=n;++db->nstr;offset+=n;
 }
 /* _Columns: Table (string), Number (i2), Name (string), Type (i2), column-major. */
 if(msi_cfb_read(db->cfb,(unsigned)ic,MSI_STREAM_MAX,&cols,&ncols))goto fail;
 {unsigned w=db->sref,row=w*2u+4u;size_t n=ncols/row;
  if(n>MSI_COLUMNS_MAX){errno=EFBIG;goto fail;}
  if(!(db->col=memory_alloc((n?n:1)*sizeof(Column)))){errno=ENOMEM;goto fail;}
  for(size_t i=0;i<n;++i){Column *c=&db->col[i];
   c->table=ref_at(cols+i*w,w);c->number=le16(cols+n*w+i*2)^0x8000u;c->name=ref_at(cols+n*(w+2)+i*w,w);c->type=le16(cols+n*(2*w+2)+i*2)^0x8000u;}
  db->ncol=(unsigned)n;}
 memory_free(cols);*out=db;return 0;
 fail:{int e=errno?errno:EINVAL;memory_free(cols);msi_db_close(db);errno=e;return -1;}
}
int msi_table_read(const MsiDb *db,const char *name,MsiTable *t){
 if(!db||!name||!t){errno=EINVAL;return -1;}
 memset(t,0,sizeof(*t));t->db=db;t->name=name;
 /* the table's stored columns by Number */
 unsigned order[MSI_TABLE_COLUMNS];unsigned n=0;
 for(unsigned i=0;i<db->ncol;++i){
  if(!string_is(db,db->col[i].table,name))continue;
  if(db->col[i].type&T_TEMPORARY)continue;
  if(n>=MSI_TABLE_COLUMNS){errno=EFBIG;return -1;}
  unsigned k=n++;while(k&&db->col[order[k-1]].number>db->col[i].number){order[k]=order[k-1];--k;}order[k]=i;
 }
 if(!n)return 0;                         /* the package does not have the table */
 unsigned row=0;
 for(unsigned k=0;k<n;++k){
  const Column *c=&db->col[order[k]];size_t ln;const char *cn=string_of(db,c->name,&ln);
  int binary=(c->type&~(unsigned)T_NULLABLE)==(T_STRING|T_VALID);
  t->width[k]=(unsigned char)(binary?2:(c->type&T_STRING)?db->sref:(c->type&0xff)<=2?2:4);
  t->string[k]=(unsigned char)(binary?2:(c->type&T_STRING)?1:0);
  snprintf(t->column[k],sizeof(t->column[k]),"%.*s",cn&&ln<64?(int)ln:0,cn?cn:"");
  row+=t->width[k];
 }
 t->count=n;
 char sname[MSI_STREAM_NAME];snprintf(sname,sizeof(sname),"!%s",name);
 int s=msi_cfb_find(db->cfb,sname);
 if(s<0)return 0;                        /* an empty table has no stream */
 if(msi_cfb_read(db->cfb,(unsigned)s,MSI_STREAM_MAX,&t->data,&t->size))return -1;
 size_t rows=t->size/row;
 if(rows>MSI_ROWS_MAX){msi_table_free(t);errno=EFBIG;return -1;}
 t->rows=(unsigned)rows;return 0;}
void msi_table_free(MsiTable *t){if(t){memory_free(t->data);t->data=NULL;t->rows=0;}}
int msi_table_column(const MsiTable *t,const char *name){
 if(!t||!name)return -1;for(unsigned i=0;i<t->count;++i)if(!strcmp(t->column[i],name))return (int)i;return -1;}
static const unsigned char *cell(const MsiTable *t,unsigned row,int col){
 if(col<0||(unsigned)col>=t->count||row>=t->rows)return NULL;
 size_t start=0;for(int k=0;k<col;++k)start+=t->width[k];
 return t->data+start*t->rows+(size_t)row*t->width[col];}
const char *msi_cell_text(const MsiTable *t,unsigned row,int col,size_t *n){
 size_t dummy;if(!n)n=&dummy;*n=0;
 const unsigned char *p=t?cell(t,row,col):NULL;if(!p||t->string[col]!=1)return NULL;
 return string_of(t->db,ref_at(p,t->width[col]),n);}
int msi_cell_int(const MsiTable *t,unsigned row,int col,long long *v){
 const unsigned char *p=t?cell(t,row,col):NULL;if(!p||t->string[col])return 0;
 if(t->width[col]==2){uint16_t r=le16(p);if(!r)return 0;if(v)*v=(long long)r-0x8000;return 1;}
 uint32_t r=le32(p);if(!r)return 0;if(v)*v=(long long)r-0x80000000ll;return 1;}

/* ===================================================================== conditions */
typedef struct {const char *s;size_t n,at;unsigned depth;MsiPropertyFn prop;void *ctx;} Cond;
typedef struct {const char *text;size_t len;int integer,literal;long long num;} Operand;
static int idch(int c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='.';}
static void space(Cond *c){while(c->at<c->n&&(c->s[c->at]==' '||c->s[c->at]=='\t'||c->s[c->at]=='\r'||c->s[c->at]=='\n'))++c->at;}
static int keyword(Cond *c,const char *w){
 space(c);size_t k=strlen(w);
 if(c->at+k>c->n||!same_ci(c->s+c->at,k,w,k)||(c->at+k<c->n&&idch((unsigned char)c->s[c->at+k])))return 0;
 c->at+=k;return 1;}
static void classify(Operand *o,int quoted){
 o->integer=0;o->num=0;
 if(quoted||!o->len||o->len>18)return;
 size_t i=o->text[0]=='-'?1:0;if(i==o->len)return;
 long long v=0;for(size_t k=i;k<o->len;++k){if(o->text[k]<'0'||o->text[k]>'9')return;v=v*10+(o->text[k]-'0');}
 o->integer=1;o->num=i?-v:v;}
static int version_literal(const char *s,size_t n,long long *num){
 if(n<4||(s[0]!='v'&&s[0]!='V'))return 0;
 long long part[2]={0,0};unsigned k=0;size_t digits=0;
 for(size_t i=1;i<n;++i){
  if(s[i]=='.'){if(!digits)return 0;digits=0;++k;continue;}
  if(s[i]<'0'||s[i]>'9'||++digits>5)return 0;
  if(k<2)part[k]=part[k]*10+(s[i]-'0');
 }
 if(!digits||k<1)return 0;
 *num=part[0]*100+(part[1]<100?part[1]:99);return 1;}
static int value(Cond *c,Operand *o){
 space(c);memset(o,0,sizeof(*o));
 if(c->at>=c->n)return -1;
 char f=c->s[c->at];
 if(f=='"'){size_t e=c->at+1;while(e<c->n&&c->s[e]!='"')++e;if(e>=c->n)return -1;o->text=c->s+c->at+1;o->len=e-c->at-1;classify(o,1);c->at=e+1;return 0;}
 if(f=='-'||(f>='0'&&f<='9')){size_t e=c->at+1;while(e<c->n&&c->s[e]>='0'&&c->s[e]<='9')++e;o->text=c->s+c->at;o->len=e-c->at;classify(o,0);
  if(!o->integer)return -1;o->literal=1;c->at=e;return 0;}
 int state=0;
 if(f=='%'||f=='$'||f=='&'||f=='?'||f=='!'){state=1;++c->at;}   /* environment, component and feature states: unknown, empty */
 size_t e=c->at;while(e<c->n&&idch((unsigned char)c->s[e]))++e;
 if(e==c->at)return -1;
 if(!state&&c->prop){size_t len=0;const char *v=c->prop(c->ctx,c->s+c->at,e-c->at,&len);if(v){o->text=v;o->len=len;}}
 /* Burn's version literal ("VersionNT >= v6.1", WiX bundles): an unset name v<major>.<minor>[.x...] is the integer
  * major*100+minor, the form VersionNT/VersionNT64 have here (601). */
 if(!o->text&&!state&&version_literal(c->s+c->at,e-c->at,&o->num)){o->text=c->s+c->at;o->len=e-c->at;o->integer=1;o->literal=1;c->at=e;return 0;}
 if(!o->text){o->text="";o->len=0;}
 classify(o,0);c->at=e;return 0;}
static int implication(Cond *c,int *v);
static int truth(const Operand *o){return o->literal?o->num!=0:o->len!=0;}
static int contains(const char *a,size_t an,const char *b,size_t bn,int fold){
 if(bn>an)return 0;for(size_t i=0;i+bn<=an;++i)if(fold?same_ci(a+i,bn,b,bn):!memcmp(a+i,b,bn))return 1;return 0;}
static int textcmp(const char *a,size_t an,const char *b,size_t bn,int fold){
 size_t n=an<bn?an:bn;
 for(size_t i=0;i<n;++i){int x=(unsigned char)a[i],y=(unsigned char)b[i];if(fold){x=ascii_lower(x);y=ascii_lower(y);}if(x!=y)return x<y?-1:1;}
 return an<bn?-1:an>bn;}
static int comparison(Cond *c,int *v){
 space(c);
 if(c->at<c->n&&c->s[c->at]=='('){
  ++c->at;if(++c->depth>MSI_CONDITION_DEPTH)return -1;
  if(implication(c,v))return -1;--c->depth;space(c);
  if(c->at>=c->n||c->s[c->at]!=')')return -1;++c->at;return 0;
 }
 Operand l,r;if(value(c,&l))return -1;space(c);
 static const char *const ops[]={"<>","><","<<",">>","<=",">=","=","<",">"};
 size_t p=c->at;int fold=0;if(p<c->n&&c->s[p]=='~'){fold=1;++p;}
 int op=-1;for(int i=0;i<9&&op<0;++i){size_t k=strlen(ops[i]);if(p+k<=c->n&&!memcmp(c->s+p,ops[i],k))op=i;}
 if(op<0){if(fold)return -1;*v=truth(&l);return 0;}
 c->at=p+strlen(ops[op]);
 if(value(c,&r))return -1;
 if((l.literal&&!r.integer)||(r.literal&&!l.integer)){*v=op==0;return 0;}
 if(l.integer&&r.integer){long long a=l.num,b=r.num;
  *v=op==0?a!=b:op==1?(a&b)!=0:op==2?((a>>16)&0xffff)==b:op==3?(a&0xffff)==b:op==4?a<=b:op==5?a>=b:op==6?a==b:op==7?a<b:a>b;return 0;}
 int k=textcmp(l.text,l.len,r.text,r.len,fold);
 *v=op==0?k!=0:op==1?contains(l.text,l.len,r.text,r.len,fold):
    op==2?(r.len<=l.len&&!textcmp(l.text,r.len,r.text,r.len,fold)):
    op==3?(r.len<=l.len&&!textcmp(l.text+l.len-r.len,r.len,r.text,r.len,fold)):
    op==4?k<=0:op==5?k>=0:op==6?k==0:op==7?k<0:k>0;
 return 0;}
static int negation(Cond *c,int *v){
 if(keyword(c,"NOT")){if(++c->depth>MSI_CONDITION_DEPTH||negation(c,v))return -1;--c->depth;*v=!*v;return 0;}
 return comparison(c,v);}
#define BINARY(fn,next,word,expr) static int fn(Cond *c,int *v){if(next(c,v))return -1;while(keyword(c,word)){int r;if(next(c,&r))return -1;*v=(expr);}return 0;}
BINARY(conjunction,negation,"AND",*v&&r)
BINARY(disjunction,conjunction,"OR",*v||r)
BINARY(exclusive,disjunction,"XOR",*v!=r)
BINARY(equivalence,exclusive,"EQV",*v==r)
BINARY(implication,equivalence,"IMP",!*v||r)
int msi_condition(const char *text,size_t length,MsiPropertyFn prop,void *ctx){
 if(!text)return 1;
 Cond c={text,length,0,0,prop,ctx};space(&c);if(c.at==c.n)return 1;
 int v=0;if(implication(&c,&v))return -1;space(&c);return c.at==c.n?(v!=0):-1;}

/* ===================================================================== the plan */
typedef struct {const char *key;size_t key_len;uint32_t target,source;unsigned cab;uint32_t size;unsigned char done;} PFile;
typedef struct {const char *name;size_t len;int embedded;} PCab;
typedef struct {unsigned char hive;uint32_t key,name,data;} PReg;   /* name NONE: the key alone */
typedef struct {
 const MsiDb *db;MsiTable prop,dir,comp,feat,cond,fc,file,media,reg,env,ca,selfreg,assembly;
 char *arena;size_t used,cap;
 unsigned *prop_ix,*dir_ix,*comp_ix,*feat_ix,*file_ix;   /* rows sorted by key */
 uint32_t *dir_path;unsigned char *dir_state;            /* resolved Directory rows (arena offsets) */
 unsigned char *comp_sel,*feat_sel;uint32_t *comp_path;
 PFile *files;unsigned nfiles;PCab cabs[MSI_CABINETS_MAX];unsigned ncabs;PReg *regs;unsigned nregs;
 uint32_t path_add[16];unsigned char path_prepend[16];unsigned npath;
 int any64;MsiInstallReport *r;int error;char pbuf[2][MSI_PATH_MAX+8];int pturn;   /* directory properties as text */
} Plan;
static uint32_t arena_put(Plan *p,const char *s,size_t n){
 if(p->used+n+1>p->cap){size_t cap=p->cap?p->cap*2:65536;while(cap<p->used+n+1)cap*=2;
  if(cap>(8u<<20)){p->error=EFBIG;return NONE;}
  char *a=memory_realloc(p->arena,cap);if(!a){p->error=ENOMEM;return NONE;}p->arena=a;p->cap=cap;}
 uint32_t at=(uint32_t)p->used;memcpy(p->arena+at,s,n);p->arena[at+n]=0;p->used+=n+1;return at;}
static const char *A(const Plan *p,uint32_t at){return at==NONE?NULL:p->arena+at;}
/* "<base>/<name>" (base "" = name alone) as a new arena string; NONE over MSI_PATH_MAX or the arena's limit. */
static uint32_t arena_join(Plan *p,uint32_t base,const char *name,size_t nn){
 size_t bl=strlen(p->arena+base),n=bl+(bl?1:0)+nn;
 if(n+1>MSI_PATH_MAX)return NONE;
 uint32_t at=arena_put(p,"",0);if(at==NONE)return NONE;     /* room is made below; base stays valid as an offset */
 p->used=at;
 if(p->used+n+1>p->cap){size_t cap=p->cap*2;while(cap<p->used+n+1)cap*=2;if(cap>(8u<<20)){p->error=EFBIG;return NONE;}
  char *a=memory_realloc(p->arena,cap);if(!a){p->error=ENOMEM;return NONE;}p->arena=a;p->cap=cap;}
 char *o=p->arena+at;memcpy(o,p->arena+base,bl);if(bl)o[bl]='/';memcpy(o+bl+(bl?1:0),name,nn);o[n]=0;p->used+=n+1;return at;}
/* Sorted row index of a table by a string column (bsearch with the same order). */
static const MsiTable *sort_t;static int sort_c;
static int cmp_rows(const void *a,const void *b){
 size_t an,bn;const char *x=msi_cell_text(sort_t,*(const unsigned *)a,sort_c,&an),*y=msi_cell_text(sort_t,*(const unsigned *)b,sort_c,&bn);
 if(!x||!y)return x?1:y?-1:0;size_t n=an<bn?an:bn;int k=memcmp(x,y,n);return k?k:(an<bn?-1:an>bn);}
static unsigned *index_by(Plan *p,const MsiTable *t,const char *column){
 unsigned *ix=memory_alloc((t->rows?t->rows:1)*sizeof(unsigned));if(!ix){p->error=ENOMEM;return NULL;}
 for(unsigned i=0;i<t->rows;++i)ix[i]=i;
 sort_t=t;sort_c=msi_table_column(t,column);qsort(ix,t->rows,sizeof(unsigned),cmp_rows);return ix;}
static long find_row(const MsiTable *t,const unsigned *ix,const char *column,const char *key,size_t n){
 int c=msi_table_column(t,column);if(c<0||!ix||!key)return -1;
 size_t lo=0,hi=t->rows;
 while(lo<hi){size_t mid=(lo+hi)/2,m;const char *x=msi_cell_text(t,ix[mid],c,&m);
  int k;if(!x)k=-1;else{size_t q=m<n?m:n;k=memcmp(x,key,q);if(!k)k=m<n?-1:m>n;}
  if(!k)return (long)ix[mid];if(k<0)lo=mid+1;else hi=mid;}
 return -1;}
#define TEXT(t,row,col,n) msi_cell_text(&(t),(row),msi_table_column(&(t),(col)),(n))
static long long INT(const MsiTable *t,unsigned row,const char *col,long long dflt){long long v;return msi_cell_int(t,row,msi_table_column(t,col),&v)?v:dflt;}
/* Folders of 64-bit Windows for all users (paths below drive_c); per-user folders are left alone. */
static const char *const standard[][2]={{"TARGETDIR",""},{"ProgramFilesFolder","Program Files (x86)"},{"ProgramFiles64Folder","Program Files"},
 {"CommonFilesFolder","Program Files (x86)/Common Files"},{"CommonFiles64Folder","Program Files/Common Files"},{"SystemFolder","windows/syswow64"},
 {"System64Folder","windows/system32"},{"System16Folder","windows/system"},{"WindowsFolder","windows"},{"WindowsVolume",""},
 {"CommonAppDataFolder","ProgramData"},{"FontsFolder","windows/Fonts"}};
static const char *const per_user[]={"AppDataFolder","LocalAppDataFolder","PersonalFolder","DesktopFolder","ProgramMenuFolder","StartMenuFolder",
 "StartupFolder","SendToFolder","TemplateFolder","FavoritesFolder","NetHoodFolder","PrintHoodFolder","RecentFolder","MyPicturesFolder",
 "AdminToolsFolder","TempFolder"};
/* A path part a prefix can hold: printable ASCII, no separators or wildcards, not "." or "..". */
static int part_ok(const char *s,size_t n){
 if(!n||n>255||(n==1&&s[0]=='.')||(n==2&&s[0]=='.'&&s[1]=='.'))return 0;
 for(size_t i=0;i<n;++i){unsigned char c=(unsigned char)s[i];if(c<0x20||c>0x7e||strchr("/\\:*?\"<>|",c))return 0;}
 return 1;}
/* "short|long" -> long; "target:source" -> which (0 target, 1 source; no source part = the target). */
static void long_name(const char *s,size_t n,int which,const char **out,size_t *on){
 const char *colon=memchr(s,':',n);
 if(colon){if(which){n-=(size_t)(colon+1-s);s=colon+1;}else n=(size_t)(colon-s);}
 const char *bar=memchr(s,'|',n);if(bar){n-=(size_t)(bar+1-s);s=bar+1;}
 *out=s;*on=n;}
/* "C:\a\b\" (a property that places a directory) -> "a/b"; NONE for another drive or a ".." part. */
static uint32_t drive_path(Plan *p,const char *v,size_t n){
 if(n<3||(v[0]!='C'&&v[0]!='c')||v[1]!=':'||v[2]!='\\')return NONE;
 char out[MSI_PATH_MAX];size_t o=0;
 for(size_t at=3;at<n;){
  size_t e=at;while(e<n&&v[e]!='\\')++e;
  if(e>at&&!(e-at==1&&v[at]=='.')){if(!part_ok(v+at,e-at)||o+(e-at)+2>=sizeof(out))return NONE;if(o)out[o++]='/';memcpy(out+o,v+at,e-at);o+=e-at;}
  at=e+1;
 }
 return arena_put(p,out,o);}
static const char *property(void *ctx,const char *name,size_t n,size_t *len);
/* Target (which 0) or source (1) folder of a Directory row: arena offset of its path below drive_c ("" = C:\), NONE when
 * it is a per-user folder or cannot be placed. */
static uint32_t dir_resolve(Plan *p,long row,int which,unsigned depth){
 if(row<0||depth>MSI_DEPTH_MAX)return NONE;
 uint32_t *memo=which?NULL:&p->dir_path[row];unsigned char *st=which?NULL:&p->dir_state[row];
 if(st&&*st==2)return *memo;if(st&&*st)return NONE;     /* 1: being resolved (a loop), 3: none */
 if(st)*st=1;
 size_t kn;const char *key=TEXT(p->dir,(unsigned)row,"Directory",&kn);uint32_t res=NONE;
 if(!key)goto done;
 if(!which){   /* placed by a property ("INSTALLDIR" = "C:\Vendor\") */
  long pr=find_row(&p->prop,p->prop_ix,"Property",key,kn);size_t vn;const char *v=pr>=0?TEXT(p->prop,(unsigned)pr,"Value",&vn):NULL;
  if(v&&(res=drive_path(p,v,vn))!=NONE)goto done;
  for(size_t i=0;i<sizeof(standard)/sizeof(standard[0]);++i)if(same(key,kn,standard[i][0])){res=arena_put(p,standard[i][1],strlen(standard[i][1]));goto done;}
  for(size_t i=0;i<sizeof(per_user)/sizeof(per_user[0]);++i)if(same(key,kn,per_user[i]))goto done;
 }
 size_t pn,dn;const char *parent=TEXT(p->dir,(unsigned)row,"Directory_Parent",&pn),*def=TEXT(p->dir,(unsigned)row,"DefaultDir",&dn);
 if(!parent||!pn||(pn==kn&&!memcmp(parent,key,kn))){res=arena_put(p,"",0);goto done;}   /* a root: the system drive (or SourceDir) */
 uint32_t base=dir_resolve(p,find_row(&p->dir,p->dir_ix,"Directory",parent,pn),which,depth+1);
 if(base==NONE)goto done;
 const char *name;size_t nn;long_name(def?def:".",def?dn:1,which,&name,&nn);
 if(!nn||(nn==1&&name[0]=='.')){res=base;goto done;}
 if(!part_ok(name,nn))goto done;
 res=arena_join(p,base,name,nn);   /* no path buffer on the stack: this recursion runs MSI_DEPTH_MAX deep */
 done:
 if(st){*st=res==NONE?3:2;*memo=res;}
 return res;}
static uint32_t dir_of(Plan *p,const char *key,size_t n){return dir_resolve(p,find_row(&p->dir,p->dir_ix,"Directory",key,n),0,0);}
/* "a/b" -> "C:\a\b" (+ "\" when slash). */
static void windows_path(const char *rel,int slash,char *out,size_t cap){
 size_t o=0;if(cap<4){if(cap)out[0]=0;return;}
 out[o++]='C';out[o++]=':';out[o++]='\\';
 for(const char *s=rel;*s&&o+2<cap;++s)out[o++]=*s=='/'?'\\':*s;
 if(slash&&rel[0]&&o+2<cap)out[o++]='\\';
 out[o]=0;}
/* A quiet per-machine install on 64-bit Windows 7. */
static const char *const builtin_props[][2]={{"VersionNT","601"},{"VersionNT64","601"},{"WindowsBuild","7601"},{"ServicePackLevel","1"},
 {"Intel","6"},{"Msix64","6"},{"Privileged","1"},{"AdminUser","1"},{"INSTALLLEVEL","1"},{"UILevel","2"},{"ALLUSERS","1"}};
static const char *property(void *ctx,const char *name,size_t n,size_t *len){
 Plan *p=ctx;
 if(same(name,n,"ALLUSERS")){*len=1;return "1";}
 long pr=find_row(&p->prop,p->prop_ix,"Property",name,n);
 if(pr>=0){size_t vn;const char *v=TEXT(p->prop,(unsigned)pr,"Value",&vn);if(v){*len=vn;return v;}}
 long dr=p->dir_ix?find_row(&p->dir,p->dir_ix,"Directory",name,n):-1;
 if(dr>=0){uint32_t d=dir_resolve(p,dr,0,0);if(d!=NONE){char *b=p->pbuf[p->pturn^=1];windows_path(A(p,d),1,b,sizeof(p->pbuf[0]));*len=strlen(b);return b;}}
 for(size_t i=0;i<sizeof(builtin_props)/sizeof(builtin_props[0]);++i)if(same(name,n,builtin_props[i][0])){*len=strlen(builtin_props[i][1]);return builtin_props[i][1];}
 return NULL;}
/* Formatted text: [Property], [#File] / [!File] (the file's path), [$Component] (its folder), [\x], [~] (multi: refused),
 * [%ENV] (empty). 0, -1 too long / [~]. */
static int format(Plan *p,const char *in,size_t n,char *out,size_t cap){
 size_t o=0;
 for(size_t at=0;at<n;){
  if(in[at]!='['){if(o+1>=cap)return -1;out[o++]=in[at++];continue;}
  const char *e=memchr(in+at+1,']',n-at-1);
  if(!e){size_t k=n-at;if(o+k>=cap)return -1;memcpy(out+o,in+at,k);o+=k;break;}
  const char *t=in+at+1;size_t tn=(size_t)(e-t);at=(size_t)(e-in)+1;
  const char *v=NULL;size_t vn=0;char path[MSI_PATH_MAX+8];
  if(tn==1&&t[0]=='~')return -1;
  if(tn==2&&t[0]=='\\'){v=t+1;vn=1;}
  else if(tn>1&&(t[0]=='#'||t[0]=='!')){long fr=find_row(&p->file,p->file_ix,"File",t+1,tn-1);
   if(fr>=0){for(unsigned i=0;i<p->nfiles;++i)if(p->files[i].key_len==tn-1&&!memcmp(p->files[i].key,t+1,tn-1)){windows_path(A(p,p->files[i].target),0,path,sizeof(path));v=path;vn=strlen(path);break;}}}
  else if(tn>1&&t[0]=='$'){long cr=find_row(&p->comp,p->comp_ix,"Component",t+1,tn-1);
   if(cr>=0&&p->comp_path[cr]!=NONE){windows_path(A(p,p->comp_path[cr]),1,path,sizeof(path));v=path;vn=strlen(path);}}
  else if(tn&&t[0]=='%'){}
  else if(tn)v=property(p,t,tn,&vn);
  if(v){if(o+vn>=cap)return -1;memcpy(out+o,v,vn);o+=vn;}
 }
 out[o]=0;return 0;}
static int printable(const char *s){for(;*s;++s)if((unsigned char)*s<0x20||(unsigned char)*s>0x7e)return 0;return 1;}
/* Key text as a hive spells it (each '\' doubled). */
static int hive_key(const char *k,char *out,size_t cap){
 size_t o=0;for(;*k;++k){if(o+3>=cap)return -1;if(*k=='\\')out[o++]='\\';out[o++]=*k;}out[o]=0;return 0;}
static int add_reg(Plan *p,int hive,const char *key,const char *name,const char *data){
 char hk[RUNTIME_REG_KEY_LIMIT];
 if(!key[0]||!printable(key)||strpbrk(key,"[]\"")||hive_key(key,hk,sizeof(hk))||(name&&(!name[0]||!printable(name)||strpbrk(name,"\"\\=")||strlen(name)+1>=RUNTIME_REG_NAME_LIMIT))||
    (data&&(!data[0]||!printable(data)||strlen(data)+1>=RUNTIME_REG_DATA_LIMIT))){++p->r->skipped_registry;return 0;}   /* runtime_prefix_reg_set's own limits */
 /* a later row of the same key and name wins, as when the installer writes both */
 for(unsigned i=0;i<p->nregs;++i){PReg *g=&p->regs[i];
  if(g->hive==hive&&!strcasecmp(A(p,g->key),hk)&&((g->name==NONE&&!name)||(g->name!=NONE&&name&&!strcasecmp(A(p,g->name),name)))){
   if(data){g->data=arena_put(p,data,strlen(data));}return 0;}}
 if(p->nregs>=MSI_REGISTRY_MAX){++p->r->skipped_registry;return 0;}
 PReg *g=&p->regs[p->nregs++];g->hive=(unsigned char)hive;g->key=arena_put(p,hk,strlen(hk));
 g->name=name?arena_put(p,name,strlen(name)):NONE;g->data=data?arena_put(p,data,strlen(data)):NONE;
 return p->error?-1:0;}
static int reg_string(const char *text,const char *type,char *out,size_t cap){
 char q[RUNTIME_REG_DATA_LIMIT];if(runtime_reg_sz(q,sizeof(q),text))return -1;
 int n=snprintf(out,cap,"%s%s",type,q);return n<0||(size_t)n>=cap?-1:0;}
static void plan_registry(Plan *p){
 int cK=msi_table_column(&p->reg,"Key"),cN=msi_table_column(&p->reg,"Name"),cV=msi_table_column(&p->reg,"Value"),cC=msi_table_column(&p->reg,"Component_");
 for(unsigned i=0;i<p->reg.rows&&!p->error;++i){
  size_t cn,kn,nn,vn;const char *comp=msi_cell_text(&p->reg,i,cC,&cn);
  long cr=comp?find_row(&p->comp,p->comp_ix,"Component",comp,cn):-1;
  if(cr<0||!p->comp_sel[cr])continue;
  int wide=p->comp_sel[cr]==2;long long root=INT(&p->reg,i,"Root",-2);
  const char *k=msi_cell_text(&p->reg,i,cK,&kn),*nm=msi_cell_text(&p->reg,i,cN,&nn),*v=msi_cell_text(&p->reg,i,cV,&vn);
  char key[MSI_TEXT_MAX],name[MSI_TEXT_MAX],raw[MSI_TEXT_MAX],data[RUNTIME_REG_DATA_LIMIT];
  if(!k||format(p,k,kn,key,sizeof(key))){++p->r->skipped_registry;continue;}
  int key_only=!v&&(!nm||(nn==1&&(nm[0]=='+'||nm[0]=='*')));
  if(!v&&!key_only)continue;                       /* "-" (removal) or a name without a value */
  if(nm&&nn==1&&nm[0]=='-')continue;
  name[0]=0;if(nm&&!key_only&&format(p,nm,nn,name,sizeof(name))){++p->r->skipped_registry;continue;}
  /* the root: 0 HKCR (per-machine classes), 1 HKCU, 2 HKLM, -1 per-machine (ALLUSERS=1); HKU and others are skipped */
  int hive=0;char full[MSI_TEXT_MAX+40];
  if(root==1)hive=1,snprintf(full,sizeof(full),"%s",key);
  else if(root==0)snprintf(full,sizeof(full),"Software\\Classes\\%s%s",wide?"":"Wow6432Node\\",key);
  else if(root==2||root==-1){
   if(!wide&&!strncasecmp(key,"Software\\",9)&&strncasecmp(key,"Software\\Wow6432Node\\",21)&&strncasecmp(key,"Software\\Classes\\",17))
    snprintf(full,sizeof(full),"Software\\Wow6432Node\\%s",key+9);
   else snprintf(full,sizeof(full),"%s",key);
  } else {++p->r->skipped_registry;continue;}
  if(key_only){add_reg(p,hive,full,NULL,NULL);continue;}
  if(!v||vn>=sizeof(raw)){++p->r->skipped_registry;continue;}
  memcpy(raw,v,vn);raw[vn]=0;
  char text[MSI_TEXT_MAX];int ok=0;
  if(raw[0]=='#'&&(raw[1]=='x'||raw[1]=='X')){    /* binary: hex:aa,bb */
   size_t o=0,h=strlen(raw+2);ok=h%2==0&&h/2*3+8<sizeof(data);
   if(ok){o=(size_t)snprintf(data,sizeof(data),"hex:");for(size_t j=0;j<h&&ok;j+=2){
    if(!strchr("0123456789abcdefABCDEF",raw[2+j])||!strchr("0123456789abcdefABCDEF",raw[3+j])||!raw[2+j]||!raw[3+j]){ok=0;break;}
    data[o++]=(char)ascii_lower((unsigned char)raw[2+j]);data[o++]=(char)ascii_lower((unsigned char)raw[3+j]);if(j+2<h)data[o++]=',';}data[o]=0;}
  } else if(raw[0]=='#'&&raw[1]=='%')ok=!format(p,raw+2,strlen(raw+2),text,sizeof(text))&&!reg_string(text,"str(2):",data,sizeof(data));
  else if(raw[0]=='#'&&raw[1]=='#')ok=!format(p,raw+1,strlen(raw+1),text,sizeof(text))&&!reg_string(text,"",data,sizeof(data));
  else if(raw[0]=='#'){
   ok=!format(p,raw+1,strlen(raw+1),text,sizeof(text))&&text[0];
   if(ok){char *e;errno=0;long long x=strtoll(text,&e,10);ok=!errno&&!*e&&x>=-2147483648ll&&x<=0xffffffffll;
    if(ok)snprintf(data,sizeof(data),"dword:%08x",(unsigned)(uint32_t)x);}
  } else ok=!format(p,raw,vn,text,sizeof(text))&&!reg_string(text,"",data,sizeof(data));
  if(!ok){++p->r->skipped_registry;continue;}
  /* the default value (no name): written as "@" when the runtime's hive writer knows it, else skipped */
  if(!name[0]){
#ifdef RUNTIME_REG_DEFAULT_VALUE
   add_reg(p,hive,full,RUNTIME_REG_DEFAULT_VALUE,data);
#else
   ++p->r->skipped_registry;
#endif
   continue;}
#ifdef RUNTIME_REG_DEFAULT_VALUE
  if(!strcmp(name,RUNTIME_REG_DEFAULT_VALUE)){++p->r->skipped_registry;continue;}   /* "@" names the default value there */
#endif
  add_reg(p,hive,full,name,data);
 }}
/* Environment rows: folders the package adds to the machine-wide PATH ("*=-PATH" "[~];[dir]" / "[dir];[~]"). */
static void plan_environment(Plan *p){
 for(unsigned i=0;i<p->env.rows&&!p->error;++i){
  size_t cn,nn,vn;const char *comp=TEXT(p->env,i,"Component_",&cn),*nm=TEXT(p->env,i,"Name",&nn),*v=TEXT(p->env,i,"Value",&vn);
  long cr=comp?find_row(&p->comp,p->comp_ix,"Component",comp,cn):-1;
  if(cr<0||!p->comp_sel[cr]||!nm)continue;
  int system=0,remove=0;while(nn&&strchr("=+-!*",nm[0])){system|=nm[0]=='*';remove|=nm[0]=='!';++nm;--nn;}
  int append=v&&vn>4&&!memcmp(v,"[~];",4),prepend=v&&vn>4&&!memcmp(v+vn-4,";[~]",4);
  char text[MSI_TEXT_MAX];
  if(!system||remove||!same_ci(nm,nn,"PATH",4)||(!append&&!prepend)||p->npath>=16||format(p,append?v+4:v,vn-4,text,sizeof(text))||!text[0]||strchr(text,';')||!printable(text)){
   ++p->r->skipped_registry;continue;}
  p->path_prepend[p->npath]=(unsigned char)prepend;p->path_add[p->npath++]=arena_put(p,text,strlen(text));
 }}
static void plan_free(Plan *p){
 MsiTable *t[]={&p->prop,&p->dir,&p->comp,&p->feat,&p->cond,&p->fc,&p->file,&p->media,&p->reg,&p->env,&p->ca,&p->selfreg,&p->assembly};
 for(size_t i=0;i<sizeof(t)/sizeof(t[0]);++i)msi_table_free(t[i]);
 memory_free(p->arena);memory_free(p->prop_ix);memory_free(p->dir_ix);memory_free(p->comp_ix);memory_free(p->feat_ix);memory_free(p->file_ix);
 memory_free(p->dir_path);memory_free(p->dir_state);memory_free(p->comp_sel);memory_free(p->feat_sel);memory_free(p->comp_path);
 memory_free(p->files);memory_free(p->regs);}
static int cmp_media(const void *a,const void *b){const long long *x=a,*y=b;return x[0]<y[0]?-1:x[0]>y[0];}
static int cmp_pfile(const void *a,const void *b){
 const PFile *x=a,*y=b;size_t n=x->key_len<y->key_len?x->key_len:y->key_len;int k=memcmp(x->key,y->key,n);return k?k:(x->key_len<y->key_len?-1:x->key_len>y->key_len);}
static int plan_build(Plan *p,const MsiDb *db,MsiInstallReport *r){
 memset(p,0,sizeof(*p));p->db=db;p->r=r;
 struct {MsiTable *t;const char *n;} tabs[]={{&p->prop,"Property"},{&p->dir,"Directory"},{&p->comp,"Component"},{&p->feat,"Feature"},
  {&p->cond,"Condition"},{&p->fc,"FeatureComponents"},{&p->file,"File"},{&p->media,"Media"},{&p->reg,"Registry"},{&p->env,"Environment"},
  {&p->ca,"CustomAction"},{&p->selfreg,"SelfReg"},{&p->assembly,"MsiAssembly"}};
 for(size_t i=0;i<sizeof(tabs)/sizeof(tabs[0]);++i)if(msi_table_read(db,tabs[i].n,tabs[i].t))return -1;
 r->custom_actions=p->ca.rows;r->self_reg=p->selfreg.rows;
 if(!(p->prop_ix=index_by(p,&p->prop,"Property"))||!(p->dir_ix=index_by(p,&p->dir,"Directory"))||!(p->comp_ix=index_by(p,&p->comp,"Component"))||
    !(p->feat_ix=index_by(p,&p->feat,"Feature"))||!(p->file_ix=index_by(p,&p->file,"File")))goto fail;
 size_t nd=p->dir.rows?p->dir.rows:1,nc=p->comp.rows?p->comp.rows:1,nf=p->feat.rows?p->feat.rows:1;
 if(!(p->dir_path=memory_alloc(nd*4))||!(p->dir_state=memory_calloc(nd,1))||!(p->comp_sel=memory_calloc(nc,1))||!(p->feat_sel=memory_calloc(nf,1))||
    !(p->comp_path=memory_alloc(nc*4))||!(p->files=memory_alloc(MSI_FILES_MAX*sizeof(PFile)))||!(p->regs=memory_alloc(MSI_REGISTRY_MAX*sizeof(PReg)))){p->error=ENOMEM;goto fail;}
 for(size_t i=0;i<nc;++i)p->comp_path[i]=NONE;
 /* Features at a level from 1 to INSTALLLEVEL (after their Condition rows) whose parents are selected too. */
 long long level=1;{size_t n;const char *v=property(p,"INSTALLLEVEL",12,&n);char b[24];if(v&&n<sizeof(b)){memcpy(b,v,n);b[n]=0;level=strtoll(b,NULL,10);}}
 long long *flevel=memory_alloc(nf*sizeof(long long));if(!flevel){p->error=ENOMEM;goto fail;}
 for(unsigned i=0;i<p->feat.rows;++i)flevel[i]=INT(&p->feat,i,"Level",0);
 for(unsigned i=0;i<p->cond.rows;++i){
  size_t fn,cn;const char *f=TEXT(p->cond,i,"Feature_",&fn),*c=TEXT(p->cond,i,"Condition",&cn);
  long fr=f?find_row(&p->feat,p->feat_ix,"Feature",f,fn):-1;
  if(fr>=0&&c&&msi_condition(c,cn,property,p)==1)flevel[fr]=INT(&p->cond,i,"Level",0);
 }
 for(unsigned i=0;i<p->feat.rows;++i){
  long cur=(long)i;int sel=1;
  for(unsigned d=0;sel&&cur>=0&&d<MSI_DEPTH_MAX;++d){
   sel=flevel[cur]>=1&&flevel[cur]<=level;
   size_t pn,kn;const char *par=TEXT(p->feat,(unsigned)cur,"Feature_Parent",&pn),*key=TEXT(p->feat,(unsigned)cur,"Feature",&kn);
   if(!par||!pn||(key&&pn==kn&&!memcmp(par,key,kn)))break;
   cur=find_row(&p->feat,p->feat_ix,"Feature",par,pn);
  }
  p->feat_sel[i]=(unsigned char)sel;
 }
 memory_free(flevel);
 for(unsigned i=0;i<p->fc.rows;++i){
  size_t fn,cn;const char *f=TEXT(p->fc,i,"Feature_",&fn),*c=TEXT(p->fc,i,"Component_",&cn);
  long fr=f?find_row(&p->feat,p->feat_ix,"Feature",f,fn):-1,cr=c?find_row(&p->comp,p->comp_ix,"Component",c,cn):-1;
  if(fr>=0&&cr>=0&&p->feat_sel[fr])p->comp_sel[cr]=1;
 }
 /* Components: their condition (one this reader cannot parse does not keep the component out); 2 = 64-bit. */
 for(unsigned i=0;i<p->comp.rows;++i){
  if(!p->comp_sel[i])continue;
  size_t cn,dn;const char *c=TEXT(p->comp,i,"Condition",&cn),*d=TEXT(p->comp,i,"Directory_",&dn);
  if(c&&cn&&msi_condition(c,cn,property,p)==0){p->comp_sel[i]=0;continue;}
  if(INT(&p->comp,i,"Attributes",0)&0x100){p->comp_sel[i]=2;p->any64=1;}
  if(d)p->comp_path[i]=dir_of(p,d,dn);
 }
 /* Files, each from the cabinet of the first Media row whose LastSequence reaches it. */
 long long (*media)[2]=memory_alloc((p->media.rows?p->media.rows:1)*sizeof(*media));if(!media){p->error=ENOMEM;goto fail;}
 int mcab=msi_table_column(&p->media,"Cabinet");
 for(unsigned i=0;i<p->media.rows;++i){media[i][0]=INT(&p->media,i,"LastSequence",0);media[i][1]=i;}
 qsort(media,p->media.rows,sizeof(*media),cmp_media);
 for(unsigned i=0;i<p->file.rows&&!p->error;++i){
  size_t kn,cn,fnl;const char *key=TEXT(p->file,i,"File",&kn),*comp=TEXT(p->file,i,"Component_",&cn),*fname=TEXT(p->file,i,"FileName",&fnl);
  long cr=comp?find_row(&p->comp,p->comp_ix,"Component",comp,cn):-1;
  if(cr<0||!p->comp_sel[cr]||!key)continue;
  {size_t an;int gac=0;for(unsigned a=0;a<p->assembly.rows;++a){const char *ac=TEXT(p->assembly,a,"Component_",&an);size_t fa;
    if(ac&&an==cn&&!memcmp(ac,comp,cn)&&!TEXT(p->assembly,a,"File_Application",&fa)){gac=1;break;}}
   if(gac){++r->assembly_files;continue;}}
  if(p->comp_path[cr]==NONE){++r->per_user_files;continue;}
  const char *name;size_t nn;long_name(fname?fname:"",fname?fnl:0,0,&name,&nn);
  long long seq=INT(&p->file,i,"Sequence",0),attr=INT(&p->file,i,"Attributes",0),size=INT(&p->file,i,"FileSize",-1);
  long m=-1;for(unsigned k=0;k<p->media.rows;++k)if(media[k][0]>=seq){m=(long)media[k][1];break;}
  size_t cabn=0;const char *cab=m>=0?msi_cell_text(&p->media,(unsigned)m,mcab,&cabn):NULL;
  int compressed=attr&0x2000?0:attr&0x4000?1:cab&&cabn;
  if(!part_ok(name,nn)||size<0||size>0xffffffffll||(compressed&&(!cab||!cabn||(cab[0]=='#'&&cabn==1)))){++r->unsupported_files;continue;}
  if(p->nfiles>=MSI_FILES_MAX){++r->skipped_files;continue;}
  char path[MSI_PATH_MAX];const char *d=A(p,p->comp_path[cr]);
  if(strlen(d)+nn+2>sizeof(path)){++r->unsupported_files;continue;}
  snprintf(path,sizeof(path),"%s%s%.*s",d,d[0]?"/":"",(int)nn,name);
  PFile *f=&p->files[p->nfiles];memset(f,0,sizeof(*f));
  f->key=key;f->key_len=kn;f->target=arena_put(p,path,strlen(path));f->size=(uint32_t)size;f->source=NONE;f->cab=NONE;
  if(compressed){
   int emb=cab[0]=='#';const char *cn2=emb?cab+1:cab;size_t cl=emb?cabn-1:cabn;unsigned c=0;
   while(c<p->ncabs&&!(p->cabs[c].len==cl&&!memcmp(p->cabs[c].name,cn2,cl)&&p->cabs[c].embedded==emb))++c;
   if(c==p->ncabs){if(c>=MSI_CABINETS_MAX){++r->unsupported_files;continue;}p->cabs[c].name=cn2;p->cabs[c].len=cl;p->cabs[c].embedded=emb;++p->ncabs;}
   f->cab=c;
  } else {   /* uncompressed: beside the package, under the source folders of the Directory table */
   size_t dn;const char *dk=TEXT(p->comp,(unsigned)cr,"Directory_",&dn);
   uint32_t src=dk?dir_resolve(p,find_row(&p->dir,p->dir_ix,"Directory",dk,dn),1,0):NONE;
   const char *sn;size_t snl;long_name(fname?fname:"",fname?fnl:0,1,&sn,&snl);
   if(src==NONE||!part_ok(sn,snl)){++r->unsupported_files;continue;}
   const char *sd=A(p,src);char spath[MSI_PATH_MAX];
   if(strlen(sd)+snl+2>sizeof(spath)){++r->unsupported_files;continue;}
   snprintf(spath,sizeof(spath),"%s%s%.*s",sd,sd[0]?"/":"",(int)snl,sn);f->source=arena_put(p,spath,strlen(spath));
  }
  ++p->nfiles;r->planned_bytes+=(uint64_t)size;
 }
 memory_free(media);
 if(p->error)goto fail;
 qsort(p->files,p->nfiles,sizeof(PFile),cmp_pfile);
 r->planned_files=p->nfiles;
 plan_registry(p);plan_environment(p);
 /* Programs and Features: the product's Uninstall key (games and launchers look for an installed redistributable there). */
 {size_t cn,nn,vn,mn;const char *code=property(p,"ProductCode",11,&cn);char c[64],n[256],v[64],m[256],k[160],d[RUNTIME_REG_DATA_LIMIT];
  const char *name=property(p,"ProductName",11,&nn),*ver=property(p,"ProductVersion",14,&vn),*man=property(p,"Manufacturer",12,&mn);
  if(code&&cn==38&&code[0]=='{'){snprintf(c,sizeof(c),"%.*s",(int)cn,code);
   snprintf(k,sizeof(k),"Software\\%sMicrosoft\\Windows\\CurrentVersion\\Uninstall\\%s",p->any64?"":"Wow6432Node\\",c);
   if(name&&nn<sizeof(n)){snprintf(n,sizeof(n),"%.*s",(int)nn,name);if(printable(n)&&!reg_string(n,"",d,sizeof(d)))add_reg(p,0,k,"DisplayName",d);}
   if(ver&&vn<sizeof(v)){snprintf(v,sizeof(v),"%.*s",(int)vn,ver);if(printable(v)&&!reg_string(v,"",d,sizeof(d)))add_reg(p,0,k,"DisplayVersion",d);}
   if(man&&mn<sizeof(m)){snprintf(m,sizeof(m),"%.*s",(int)mn,man);if(printable(m)&&!reg_string(m,"",d,sizeof(d)))add_reg(p,0,k,"Publisher",d);}
  }}
 if(p->error)goto fail;
 return 0;
 fail:errno=p->error?p->error:errno?errno:EINVAL;return -1;}

/* ===================================================================== the install */
static int in_dir(const char *dir,const char *name,char *actual,size_t cap){
 DIR *d=opendir(dir);if(!d)return -1;
 struct dirent *e;int found=0;
 while(!found&&(e=readdir(d)))if(!strcasecmp(e->d_name,name)){found=1;if(actual)snprintf(actual,cap,"%s",e->d_name);}
 closedir(d);return found;}
/* <root>/<rel> with existing parts matched without case (Windows does), missing ones made (create) or ENOENT. */
static int resolve(const char *root,const char *rel,int create,char *out,size_t cap){
 if(snprintf(out,cap,"%s",root)>=(int)cap){errno=ENAMETOOLONG;return -1;}
 for(const char *s=rel;*s;){
  const char *e=strchr(s,'/');size_t n=e?(size_t)(e-s):strlen(s);char part[256],actual[256];
  if(!n||n>=sizeof(part)){errno=EINVAL;return -1;}
  memcpy(part,s,n);part[n]=0;s+=n+(e?1:0);
  int f=in_dir(out,part,actual,sizeof(actual));
  if(f<0)return -1;
  size_t o=strlen(out);if(o+strlen(f?actual:part)+2>cap){errno=ENAMETOOLONG;return -1;}
  snprintf(out+o,cap-o,"/%s",f?actual:part);
  struct stat st;
  if(f){if(lstat(out,&st))return -1;if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}}
  else if(!create){errno=ENOENT;return -1;}
  else if((mkdir(out,0777)&&errno!=EEXIST)||chmod(out,0777))return -1;
 }
 return 0;}
typedef struct {const MsiInstallOptions *o;Plan *p;MsiInstallReport *r;MsiTargetList *list;char drive[PATH];uint64_t budget;int error;} Inst;
static void list_add(MsiTargetList *l,const char *rel){
 if(!l)return;size_t n=strlen(rel);
 if(l->size+n+2>l->capacity){size_t cap=l->capacity?l->capacity*2:4096;while(cap<l->size+n+2)cap*=2;
  if(cap>(4u<<20))return;char *t=memory_realloc(l->text,cap);if(!t)return;l->text=t;l->capacity=cap;}
 memcpy(l->text+l->size,rel,n);l->size+=n;l->text[l->size++]='\n';l->text[l->size]=0;}
/* Where a planned file goes: 1 ready (dir, name), 0 left out (kept / builtin; counted), -1 errno. */
static int target_of(Inst *x,PFile *f,char *dir,size_t cap,const char **leaf){
 const char *t=A(x->p,f->target),*slash=strrchr(t,'/');char rel[MSI_PATH_MAX];
 size_t dl=slash?(size_t)(slash-t):0;memcpy(rel,t,dl);rel[dl]=0;*leaf=slash?slash+1:t;
 const char *builtin=!strcasecmp(rel,"windows/system32")?x->o->builtin64:!strcasecmp(rel,"windows/syswow64")?x->o->builtin32:NULL;
 if(builtin&&in_dir(builtin,*leaf,NULL,0)==1){++x->r->builtin;f->done=1;return 0;}
 if(resolve(x->drive,rel,!(x->o->flags&MSI_INSTALL_DRY_RUN),dir,cap)){if(x->o->flags&MSI_INSTALL_DRY_RUN&&errno==ENOENT)return 1;return -1;}
 if(in_dir(dir,*leaf,NULL,0)==1){++x->r->kept;f->done=1;list_add(x->list,t);return 0;}
 return 1;}
static int finish(Inst *x,PFile *f,const char *tmp,const char *dir,const char *leaf){
 struct stat st;char final[PATH];
 if(lstat(tmp,&st)||!S_ISREG(st.st_mode)||(uint64_t)st.st_size!=f->size){unlink(tmp);++x->r->size_mismatch;return 0;}
 if(chmod(tmp,0666)||join(final,sizeof(final),dir,leaf)||rename(tmp,final)){int e=errno;unlink(tmp);errno=e;return -1;}
 ++x->r->files;x->r->written_bytes+=f->size;f->done=1;list_add(x->list,A(x->p,f->target));return 0;}
static int tmp_name(char *out,size_t cap,const char *dir,const char *leaf){
 int n=snprintf(out,cap,"%s/.%s.ps5pcgl-tmp",dir,leaf);if(n<0||(size_t)n>=cap){errno=ENAMETOOLONG;return -1;}return 0;}
static int install_cab(Inst *x,const char *view,unsigned index){
 struct mscab_decompressor *d=mspack_create_cab_decompressor(&cab_view_system);
 if(!d){errno=ENOMEM;return -1;}
 struct mscabd_cabinet *cab=d->open(d,view);
 if(!cab){mspack_destroy_cab_decompressor(d);errno=EINVAL;return -1;}
 ++x->r->cabinets;int rc=0;
 for(struct mscabd_file *cf=cab->files;cf&&!rc;cf=cf->next){
  PFile want={.key=cf->filename,.key_len=strlen(cf->filename)};
  PFile *f=bsearch(&want,x->p->files,x->p->nfiles,sizeof(PFile),cmp_pfile);
  if(!f||f->done||f->cab!=index)continue;
  if((uint64_t)cf->length!=f->size){++x->r->size_mismatch;f->done=2;continue;}
  char dir[PATH],tmp[PATH];const char *leaf;
  int t=target_of(x,f,dir,sizeof(dir),&leaf);
  if(t<0){rc=-1;break;}if(!t)continue;
  if(x->r->written_bytes+f->size>x->budget){errno=EFBIG;rc=-1;break;}
  if(tmp_name(tmp,sizeof(tmp),dir,leaf)){rc=-1;break;}
  if(d->extract(d,cf,tmp)!=MSPACK_ERR_OK){unlink(tmp);errno=EIO;rc=-1;break;}
  if(finish(x,f,tmp,dir,leaf)){rc=-1;break;}
 }
 int e=errno;d->close(d,cab);mspack_destroy_cab_decompressor(d);errno=e;return rc;}
static int copy_plain(const char *src,const char *dst){
 int in=open(src,O_RDONLY|O_NOFOLLOW),out=in<0?-1:open(dst,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0644),rc=-1;
 unsigned char *buf=out<0?NULL:memory_alloc(1u<<20);
 if(buf)for(rc=0;;){ssize_t n=read(in,buf,1u<<20);if(n<0&&errno==EINTR)continue;if(n<0){rc=-1;break;}if(!n)break;if(write_all(out,buf,(size_t)n)){rc=-1;break;}}
 if(!rc&&fsync(out))rc=-1;
 int e=errno;memory_free(buf);if(out>=0)close(out);if(in>=0)close(in);if(rc&&out>=0)unlink(dst);errno=e;return rc;}
/* The machine PATH as system.reg holds it (REG_EXPAND_SZ text unescaped), else Wine's default. 0, -1 a value this reader
 * cannot give back whole (another escape, too long): PATH is then left alone. */
#define ENV_KEY "System\\\\CurrentControlSet\\\\Control\\\\Session Manager\\\\Environment"
static int machine_path(const char *prefix,char *out,size_t cap){
 static const char dflt[]="%SystemRoot%\\system32;%SystemRoot%;%SystemRoot%\\system32\\wbem;%SystemRoot%\\system32\\WindowsPowershell\\v1.0";
 char path[PATH],*hive=NULL;size_t n=0;int rc=0;snprintf(out,cap,"%s",dflt);
 if(join(path,sizeof(path),prefix,"system.reg")||runtime_read_file(path,RUNTIME_REG_HIVE_LIMIT,&hive,&n))return 0;
 const char *head="[" ENV_KEY "]";size_t hl=strlen(head);
 for(size_t at=0;at<n;){
  size_t e=at;while(e<n&&hive[e]!='\n')++e;
  if(e-at>=hl&&!strncasecmp(hive+at,head,hl)){
   for(size_t a=e+1;a<n&&hive[a]!='[';){size_t b=a;while(b<n&&hive[b]!='\n')++b;
    if(b-a>8&&!strncasecmp(hive+a,"\"PATH\"=",7)){const char *v=hive+a+7;size_t vl=b-a-7,o=0;
     if(vl&&v[vl-1]=='\r')--vl;
     if(vl>7&&!strncmp(v,"str(2):",7)){v+=7;vl-=7;}
     if(vl<2||v[0]!='"'||v[vl-1]!='"'){rc=-1;break;}
     for(size_t i=1;i+1<vl;++i){if(o+1>=cap){rc=-1;break;}if(v[i]=='\\'){if(i+2>=vl||(v[i+1]!='\\'&&v[i+1]!='"')){rc=-1;break;}++i;}out[o++]=v[i];}
     if(!rc)out[o]=0;
     break;}
    a=b+1;}
   break;}
  at=e+1;
 }
 memory_free(hive);if(rc)out[0]=0;return rc;}
static int apply_registry(Inst *x){
 Plan *p=x->p;
 RuntimeRegValue *v=memory_alloc(RUNTIME_REG_VALUES*sizeof(RuntimeRegValue));if(!v){errno=ENOMEM;return -1;}
 int rc=0;
 for(int hive=0;hive<2&&!rc;++hive){
  unsigned n=0;
  for(unsigned i=0;i<=p->nregs&&!rc;++i){
   if(i<p->nregs&&p->regs[i].hive==hive){v[n].key=A(p,p->regs[i].key);v[n].name=A(p,p->regs[i].name);v[n].data=v[n].name?A(p,p->regs[i].data):NULL;++n;
    if(v[n-1].name)++x->r->registry;else ++x->r->keys;}
   if(n&&(n==RUNTIME_REG_VALUES-16||i==p->nregs)){if(runtime_prefix_reg_set(x->o->prefix_dir,hive?"user.reg":"system.reg",v,n)<0)rc=-1;n=0;}
  }
 }
 if(!rc&&p->npath){   /* the machine PATH: entries not yet listed (case-insensitive), prepended or appended */
  char cur[RUNTIME_REG_DATA_LIMIT],next[RUNTIME_REG_DATA_LIMIT],data[RUNTIME_REG_DATA_LIMIT+16];int ok=!machine_path(x->o->prefix_dir,cur,sizeof(cur)),changed=0;
  snprintf(next,sizeof(next),"%s",cur);
  for(unsigned i=0;i<p->npath&&ok;++i){
   const char *add=A(p,p->path_add[i]);size_t an=strlen(add);int listed=0;
   for(const char *s=next;*s;){const char *e=strchr(s,';');size_t k=e?(size_t)(e-s):strlen(s);if(same_ci(s,k,add,an))listed=1;s+=k+(e?1:0);}
   if(listed)continue;
   char t[RUNTIME_REG_DATA_LIMIT];int w=p->path_prepend[i]?snprintf(t,sizeof(t),"%s;%s",add,next):snprintf(t,sizeof(t),"%s%s%s",next,next[0]?";":"",add);
   if(w<0||(size_t)w>=sizeof(t)-24){ok=0;break;}
   memcpy(next,t,(size_t)w+1);changed=1;++x->r->path_entries;
  }
  if(ok&&changed&&!reg_string(next,"str(2):",data,sizeof(data))&&strlen(data)+1<RUNTIME_REG_DATA_LIMIT){
   RuntimeRegValue pv={ENV_KEY,"PATH",data};if(runtime_prefix_reg_set(x->o->prefix_dir,"system.reg",&pv,1)<0)rc=-1;}
  else if(!ok){x->r->skipped_registry+=p->npath;x->r->path_entries=0;}
 }
 int e=errno;memory_free(v);errno=e;return rc;}
static int open_package(const char *path,off_t offset,uint64_t *size){
 int fd=open(path,O_RDONLY|O_NOFOLLOW);struct stat st;
 if(fd<0)return -1;
 if(fstat(fd,&st)||!S_ISREG(st.st_mode)||offset<0||offset>=st.st_size){close(fd);errno=EINVAL;return -1;}
 uint64_t rest=(uint64_t)(st.st_size-offset);if(!*size||*size>rest)*size=rest;
 if(*size>MSI_PACKAGE_MAX){close(fd);errno=EFBIG;return -1;}
 return fd;}
int msi_package_install(const char *path,off_t offset,uint64_t size,const MsiInstallOptions *o,MsiInstallReport *report,MsiTargetList *list){
 MsiInstallReport r;memset(&r,0,sizeof(r));
 if(report)*report=r;
 if(!path||!o||!o->prefix_dir||!o->work_dir){errno=EINVAL;return -1;}
 int fd=open_package(path,offset,&size);if(fd<0){r.error=errno;if(report)*report=r;return -1;}
 MsiDb *db=NULL;Plan *p=memory_calloc(1,sizeof(Plan));int rc=-1;
 Inst x;memset(&x,0,sizeof(x));x.o=o;x.r=&r;x.list=list;x.budget=MSI_UNPACKED_MAX;
 if(!p){errno=ENOMEM;goto done;}
 if(msi_db_open(&db,fd,offset,size)||plan_build(p,db,&r))goto done;
 x.p=p;
 if(join(x.drive,sizeof(x.drive),o->prefix_dir,"drive_c"))goto done;
 if(o->flags&MSI_INSTALL_DRY_RUN){rc=0;goto done;}
 {struct stat st;if(lstat(x.drive,&st)||!S_ISDIR(st.st_mode)){errno=ENOENT;goto done;}}
 if(mkdir(o->work_dir,0700)&&errno!=EEXIST)goto done;
 /* Room: the planned bytes plus the console's reserve on /data (statfs may promise more than the console grants). */
 {uint64_t avail=0;if(!app_paths_free_bytes(o->prefix_dir,&avail)){
   if(!strncmp(o->prefix_dir,"/data/",6))avail=avail>APP_PATHS_CONSOLE_RESERVE?avail-APP_PATHS_CONSOLE_RESERVE:0;
   if(avail<r.planned_bytes+(16u<<20)){errno=ENOSPC;goto done;}}}
 int failed=0,fail_errno=0;
 for(unsigned c=0;c<p->ncabs;++c){
  int used=0;for(unsigned i=0;i<p->nfiles&&!used;++i)used=p->files[i].cab==c&&!p->files[i].done;
  if(!used)continue;
  char view[CAB_VIEW_NAME_MAX],copy[PATH]="",cname[MSI_STREAM_NAME];const PCab *cb=&p->cabs[c];
  if(cb->len>=sizeof(cname)){failed=1;fail_errno=EINVAL;continue;}
  memcpy(cname,cb->name,cb->len);cname[cb->len]=0;
  if(cb->embedded){
   int s=msi_cfb_find(msi_db_cfb(db),cname);off_t at;
   if(s<0){failed=1;fail_errno=ENOENT;continue;}
   if(!msi_cfb_extent(msi_db_cfb(db),(unsigned)s,&at)){if(cab_view_name(view,sizeof(view),path,at,(off_t)msi_cfb_size(msi_db_cfb(db),(unsigned)s))){failed=1;fail_errno=errno;continue;}}
   else{char nm[32];snprintf(nm,sizeof(nm),"msi%u.tmp",c);
    if(join(copy,sizeof(copy),o->work_dir,nm)||msi_cfb_copy(msi_db_cfb(db),(unsigned)s,copy)){failed=1;fail_errno=errno;copy[0]=0;continue;}
    struct stat st;if(stat(copy,&st)||cab_view_name(view,sizeof(view),copy,0,st.st_size)){failed=1;fail_errno=errno;unlink(copy);continue;}}
  } else {
   char actual[256],ext[PATH];struct stat st;
   if(!o->beside_dir||!part_ok(cname,strlen(cname))||in_dir(o->beside_dir,cname,actual,sizeof(actual))!=1||join(ext,sizeof(ext),o->beside_dir,actual)||
      stat(ext,&st)||!S_ISREG(st.st_mode)||cab_view_name(view,sizeof(view),ext,0,st.st_size)){failed=1;fail_errno=ENOENT;continue;}
  }
  if(install_cab(&x,view,c)){failed=1;fail_errno=errno;if(fail_errno==ENOSPC||fail_errno==EFBIG){if(copy[0])unlink(copy);break;}}
  if(copy[0])unlink(copy);
 }
 /* Uncompressed files beside the package. */
 for(unsigned i=0;i<p->nfiles;++i){
  PFile *f=&p->files[i];if(f->done||f->source==NONE)continue;
  char src[PATH],sdir[PATH],sub[MSI_PATH_MAX],actual[256],dir[PATH],tmp[PATH];const char *leaf;struct stat st;
  snprintf(sub,sizeof(sub),"%s",A(p,f->source));char *sl=strrchr(sub,'/');const char *sleaf=sl?sl+1:sub;if(sl)*sl=0;else sub[0]=0;
  if(!o->beside_dir||resolve(o->beside_dir,sub,0,sdir,sizeof(sdir))||in_dir(sdir,sleaf,actual,sizeof(actual))!=1||join(src,sizeof(src),sdir,actual)||
     lstat(src,&st)||!S_ISREG(st.st_mode)){failed=1;fail_errno=ENOENT;continue;}
  if((uint64_t)st.st_size!=f->size){++r.size_mismatch;f->done=2;continue;}
  int t=target_of(&x,f,dir,sizeof(dir),&leaf);if(t<0){failed=1;fail_errno=errno;continue;}if(!t)continue;
  if(tmp_name(tmp,sizeof(tmp),dir,leaf)||copy_plain(src,tmp)||finish(&x,f,tmp,dir,leaf)){failed=1;fail_errno=errno;}
 }
 for(unsigned i=0;i<p->nfiles;++i)if(!p->files[i].done){failed=1;if(!fail_errno)fail_errno=EIO;}
 if(r.size_mismatch&&!fail_errno){failed=1;fail_errno=EIO;}
 /* The registry only when every file is in place (a half-installed package must not look installed). */
 if(!failed&&(p->nregs||p->npath)&&apply_registry(&x)){failed=1;fail_errno=errno;}
 if(failed){errno=fail_errno?fail_errno:EIO;goto done;}
 rc=0;
 done:{int e=errno;if(rc)r.error=e?e:EINVAL;
  if(p){plan_free(p);memory_free(p);}msi_db_close(db);close(fd);if(report)*report=r;errno=e;}
 return rc;}
int msi_target_exists(const char *prefix,const char *rel){
 char drive[PATH],dir[PATH],sub[MSI_PATH_MAX];struct stat st;
 if(!prefix||!rel||!rel[0]||strlen(rel)>=sizeof(sub)||join(drive,sizeof(drive),prefix,"drive_c"))return 0;
 snprintf(sub,sizeof(sub),"%s",rel);char *slash=strrchr(sub,'/');const char *leaf=slash?slash+1:sub;if(slash)*slash=0;else sub[0]=0;
 char actual[256],full[PATH];
 if(resolve(drive,sub,0,dir,sizeof(dir))||in_dir(dir,leaf,actual,sizeof(actual))!=1||join(full,sizeof(full),dir,actual)||lstat(full,&st))return 0;
 return S_ISREG(st.st_mode);}
int msi_package_has_files(int fd,off_t offset,uint64_t size){
 MsiDb *db=NULL;Plan *p=memory_calloc(1,sizeof(Plan));MsiInstallReport r;memset(&r,0,sizeof(r));int has=0;
 if(p&&!msi_db_open(&db,fd,offset,size)&&!plan_build(p,db,&r))has=r.planned_files>0;
 if(p){plan_free(p);memory_free(p);}msi_db_close(db);return has;}
int msi_package_product(const char *path,off_t offset,uint64_t size,char code[40],char version[32]){
 if(!path||!code||!version){errno=EINVAL;return -1;}
 code[0]=version[0]=0;
 int fd=open_package(path,offset,&size);if(fd<0)return -1;
 MsiDb *db=NULL;MsiTable t;int rc=-1;memset(&t,0,sizeof(t));
 if(!msi_db_open(&db,fd,offset,size)&&!msi_table_read(db,"Property",&t)){
  int cp=msi_table_column(&t,"Property"),cv=msi_table_column(&t,"Value");
  for(unsigned i=0;i<t.rows;++i){size_t kn,vn;const char *k=msi_cell_text(&t,i,cp,&kn),*v=msi_cell_text(&t,i,cv,&vn);if(!k||!v)continue;
   if(same(k,kn,"ProductCode")&&vn<40)snprintf(code,40,"%.*s",(int)vn,v);
   if(same(k,kn,"ProductVersion")&&vn<32)snprintf(version,32,"%.*s",(int)vn,v);}
  rc=0;}
 int e=errno;msi_table_free(&t);msi_db_close(db);close(fd);errno=e;return rc;}
