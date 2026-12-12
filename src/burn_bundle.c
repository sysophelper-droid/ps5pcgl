/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): WiX Burn bundles unpacked into their MSI packages without running them | Pakiety WiX Burn rozpakowywane do pakietów MSI bez uruchamiania
 * WiX Burn bundles (burn_bundle.h, docs/MSI_PACKAGE.md). The layout (".wixburn" section: magic 0x00f14300, stub size @24,
 * original signature @32/@36, container format @40, count @44, sizes @48; attached containers after the original signature
 * or right after the UX container) and the manifest rules follow Playden's burn_bundle.cpp (leolobato/playden-ps5 98cb2d9,
 * GPL-3.0-only); this is a new implementation in C over file views (cab_view.c, libmspack) and memory_budget. */
#include "burn_bundle.h"
#include "cab_view.h"
#include "memory_budget.h"
#include "msi_package.h"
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
#define MAGIC 0x00f14300u
#define NONE 0xffffffffu

static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint16_t le16(const unsigned char *p){return (uint16_t)(p[0]|p[1]<<8);}
static int read_at(int fd,void *buf,size_t n,off_t at){
 size_t done=0;
 while(done<n){ssize_t r=pread(fd,(char *)buf+done,n-done,at+(off_t)done);if(r<0&&errno==EINTR)continue;if(r<=0){errno=r?errno:EINVAL;return -1;}done+=(size_t)r;}
 return 0;}
static int join(char *out,size_t cap,const char *a,const char *b){
 int n=snprintf(out,cap,"%s/%s",a,b);if(n<0||(size_t)n>=cap){errno=ENAMETOOLONG;return -1;}return 0;}

/* ---- containers ---- */
typedef struct {off_t at[BURN_CONTAINERS_MAX],len[BURN_CONTAINERS_MAX];unsigned count;} Containers;
/* A cabinet that starts at `at` and is exactly len bytes long (its header says so). */
static int cabinet_at(int fd,off_t size,off_t at,uint64_t len){
 unsigned char h[36];
 return len>=36&&at>=0&&at<size&&len<=(uint64_t)(size-at)&&!read_at(fd,h,sizeof(h),at)&&!memcmp(h,"MSCF\0\0\0\0",8)&&le32(h+8)==len&&h[24]==3&&h[25]==1;}
/* From the ".wixburn" section: 1 found (c filled), 0 no section, -1 a section this reader cannot use. */
static int section_containers(int fd,off_t size,Containers *c){
 unsigned char dos[64],pe[24],row[40],sec[48+4*BURN_CONTAINERS_MAX];
 if(size<512||read_at(fd,dos,sizeof(dos),0)||dos[0]!='M'||dos[1]!='Z')return 0;
 uint32_t at=le32(dos+0x3c);
 if((off_t)at+24>size||read_at(fd,pe,sizeof(pe),at)||memcmp(pe,"PE\0\0",4))return 0;
 unsigned n=le16(pe+6),opt=le16(pe+20);uint64_t table=(uint64_t)at+24u+opt;
 if(n>96||table+n*40ull>(uint64_t)size)return 0;
 for(unsigned i=0;i<n;++i){
  if(read_at(fd,row,sizeof(row),(off_t)(table+i*40ull)))return 0;
  if(memcmp(row,".wixburn",8))continue;
  uint64_t raw=le32(row+20),len=le32(row+16);
  if(len<48||raw+len>(uint64_t)size)return -1;
  size_t take=len<sizeof(sec)?(size_t)len:sizeof(sec);
  if(read_at(fd,sec,take,(off_t)raw)||le32(sec)!=MAGIC||le32(sec+40)!=1)return -1;   /* 1: cabinet containers */
  uint32_t count=le32(sec+44);uint64_t stub=le32(sec+24),sig=le32(sec+32),sig_len=le32(sec+36);
  if(!count||count>BURN_CONTAINERS_MAX||48u+count*4u>take)return -1;
  uint64_t sizes[BURN_CONTAINERS_MAX];for(uint32_t k=0;k<count;++k)sizes[k]=le32(sec+48+k*4);
  if(!cabinet_at(fd,size,(off_t)stub,sizes[0]))return -1;
  c->at[0]=(off_t)stub;c->len[0]=(off_t)sizes[0];c->count=1;
  if(count==1)return 1;
  /* Attached containers follow the engine: after the original signature when the bundle was signed before they were
   * attached, right after the UX container otherwise. */
  uint64_t firsts[2]={sig?sig+sig_len:0,stub+sizes[0]};
  for(int f=0;f<2;++f){
   if(!firsts[f])continue;
   uint64_t pos=firsts[f];uint32_t k=1;
   for(;k<count&&cabinet_at(fd,size,(off_t)pos,sizes[k]);++k){c->at[k]=(off_t)pos;c->len[k]=(off_t)sizes[k];pos+=sizes[k];}
   if(k==count){c->count=count;return 1;}
  }
  return -1;
 }
 return 0;}
typedef struct {const char *source;char dest[PATH];uint64_t size;int done;unsigned container;} Want;
/* The wanted members (by name) of container `only` (cabinet `view`) into their dest paths; a member of another size than
 * wanted (size 0: any up to BURN_MANIFEST_MAX) fails. 0, -1 errno. */
static int cab_extract(const char *view,Want *w,unsigned n,unsigned only){
 struct mscab_decompressor *d=mspack_create_cab_decompressor(&cab_view_system);
 if(!d){errno=ENOMEM;return -1;}
 struct mscabd_cabinet *cab=d->open(d,view);
 if(!cab){mspack_destroy_cab_decompressor(d);errno=EINVAL;return -1;}
 int rc=0;
 for(struct mscabd_file *f=cab->files;f&&!rc;f=f->next)
  for(unsigned i=0;i<n;++i){
   if(w[i].done||w[i].container!=only||!w[i].source||strcmp(w[i].source,f->filename))continue;
   if(w[i].size?(uint64_t)f->length!=w[i].size:(uint64_t)f->length>BURN_MANIFEST_MAX){errno=EINVAL;rc=-1;break;}
   if((uint64_t)f->length>BURN_PAYLOAD_MAX){errno=EFBIG;rc=-1;break;}
   if(d->extract(d,f,w[i].dest)!=MSPACK_ERR_OK){unlink(w[i].dest);errno=EIO;rc=-1;break;}
   w[i].done=1;break;
  }
 int e=errno;d->close(d,cab);mspack_destroy_cab_decompressor(d);errno=e;return rc;}
static int view_of(char *out,size_t cap,const char *path,const Containers *c,unsigned i){return cab_view_name(out,cap,path,c->at[i],c->len[i]);}
static int read_small(const char *path,char **text,size_t *size){
 int fd=open(path,O_RDONLY|O_NOFOLLOW);struct stat st;if(fd<0)return -1;
 if(fstat(fd,&st)||st.st_size<=0||(uint64_t)st.st_size>BURN_MANIFEST_MAX){close(fd);errno=EINVAL;return -1;}
 char *b=memory_alloc((size_t)st.st_size+1);if(!b){close(fd);errno=ENOMEM;return -1;}
 int rc=read_at(fd,b,(size_t)st.st_size,0);close(fd);
 if(rc){memory_free(b);return -1;}
 b[st.st_size]=0;*text=b;*size=(size_t)st.st_size;return 0;}
/* The manifest (file "0" of the UX container): 0 and *xml, -1. */
static int manifest_of(const char *bundle,const Containers *c,unsigned ux,const char *work,char **xml,size_t *n){
 char view[CAB_VIEW_NAME_MAX];Want w={.source="0"};
 if(view_of(view,sizeof(view),bundle,c,ux)||join(w.dest,sizeof(w.dest),work,"burn-manifest.tmp"))return -1;
 int rc=cab_extract(view,&w,1,0);
 if(!rc&&!w.done){errno=EINVAL;rc=-1;}
 if(!rc)rc=read_small(w.dest,xml,n);
 int e=errno;unlink(w.dest);errno=e;
 if(!rc&&!strstr(*xml,"<BurnManifest")){memory_free(*xml);*xml=NULL;errno=EINVAL;return -1;}
 return rc;}
/* Without a usable section: the cabinets the bundle holds, in file order, from the first whose "0" is a manifest. */
static int scanned_containers(int fd,off_t size,const char *bundle,const char *work,Containers *c,char **xml,size_t *n){
 Containers all;memset(&all,0,sizeof(all));
 all.count=cab_view_find(fd,size,all.at,all.len,BURN_CONTAINERS_MAX);
 for(unsigned i=0;i<all.count;++i){
  if(!manifest_of(bundle,&all,i,work,xml,n)){
   c->count=0;for(unsigned k=i;k<all.count;++k){c->at[c->count]=all.at[k];c->len[c->count]=all.len[k];++c->count;}
   return 0;}
 }
 errno=EINVAL;return -1;}
int burn_bundle_detect(const char *path){
 int fd=open(path,O_RDONLY|O_NOFOLLOW);struct stat st;
 if(fd<0)return -1;
 Containers c;int r=fstat(fd,&st)||!S_ISREG(st.st_mode)?0:section_containers(fd,st.st_size,&c);
 close(fd);return r==1;}

/* ---- the manifest: just enough XML for its elements and their attributes ---- */
typedef struct {uint32_t id,file,source,container,packaging;uint64_t size;} Payload;
typedef struct {uint32_t id,cond;unsigned first,count;int msi;} Package;
typedef struct {uint32_t id;unsigned index;} Container;
typedef struct {
 char *arena;size_t used,cap;Payload *pay;unsigned npay;Package *pkg;unsigned npkg;Container con[BURN_CONTAINERS_MAX];unsigned ncon;
 uint32_t *refs;unsigned nrefs;BurnReport *r;
} Manifest;
typedef struct {const char *k;size_t kn;const char *v;size_t vn;} Attr;
static int space(char c){return c==' '||c=='\t'||c=='\r'||c=='\n';}
/* The attribute's value unescaped into the arena; NONE when absent. */
static uint32_t keep(Manifest *m,const Attr *a,unsigned na,const char *key){
 for(unsigned i=0;i<na;++i){
  if(a[i].kn!=strlen(key)||memcmp(a[i].k,key,a[i].kn))continue;
  if(m->used+a[i].vn+1>m->cap)return NONE;
  uint32_t at=(uint32_t)m->used;char *o=m->arena+at;size_t k=0;
  static const char *const ent[][2]={{"&quot;","\""},{"&apos;","'"},{"&lt;","<"},{"&gt;",">"},{"&amp;","&"}};
  for(size_t j=0;j<a[i].vn;){
   int done=0;
   if(a[i].v[j]=='&')for(int e=0;e<5&&!done;++e){size_t l=strlen(ent[e][0]);if(j+l<=a[i].vn&&!memcmp(a[i].v+j,ent[e][0],l)){o[k++]=ent[e][1][0];j+=l;done=1;}}
   if(!done)o[k++]=a[i].v[j++];
  }
  o[k]=0;m->used+=k+1;return at;
 }
 return NONE;}
static const char *S(const Manifest *m,uint32_t at){return at==NONE?"":m->arena+at;}
static int parse(Manifest *m,const char *x,size_t n){
 long cur=-1;   /* the package whose children are read (-2: not an MSI package) */
 for(size_t at=0;at<n;){
  const char *lt=memchr(x+at,'<',n-at);if(!lt)break;
  at=(size_t)(lt-x)+1;
  if(at+3<=n&&!memcmp(x+at,"!--",3)){const char *e=strstr(x+at,"-->");if(!e)return -1;at=(size_t)(e-x)+3;continue;}
  if(at<n&&(x[at]=='?'||x[at]=='!')){const char *e=memchr(x+at,'>',n-at);if(!e)return -1;at=(size_t)(e-x)+1;continue;}
  int closing=at<n&&x[at]=='/';if(closing)++at;
  size_t ns=at;while(at<n&&!space(x[at])&&x[at]!='>'&&x[at]!='/')++at;
  const char *name=x+ns;size_t nl=at-ns;if(!nl)return -1;
  Attr a[32];unsigned na=0;int closed=0;
  for(;;){
   while(at<n&&space(x[at]))++at;
   if(at>=n)return -1;
   if(x[at]=='>'){++at;break;}
   if(x[at]=='/'){closed=1;++at;continue;}
   size_t ks=at;while(at<n&&!space(x[at])&&x[at]!='='&&x[at]!='>'&&x[at]!='/')++at;
   size_t kn=at-ks;while(at<n&&space(x[at]))++at;
   if(!kn||at>=n||x[at]!='=')return -1;
   ++at;while(at<n&&space(x[at]))++at;
   if(at>=n||(x[at]!='"'&&x[at]!='\''))return -1;
   char q=x[at++];const char *e=memchr(x+at,q,n-at);if(!e)return -1;
   if(na<32){a[na].k=x+ks;a[na].kn=kn;a[na].v=x+at;a[na].vn=(size_t)(e-x)-at;++na;}
   at=(size_t)(e-x)+1;
  }
#define IS(s) (nl==sizeof(s)-1&&!memcmp(name,s,nl))
  if(closing){if(IS("MsiPackage")||IS("ExePackage")||IS("MspPackage")||IS("MsuPackage"))cur=-1;continue;}
  if(IS("Container")){
   uint32_t id=keep(m,a,na,"Id"),att=keep(m,a,na,"Attached"),ix=keep(m,a,na,"AttachedIndex");
   if(m->ncon<BURN_CONTAINERS_MAX&&id!=NONE&&!strcmp(S(m,att),"yes")&&ix!=NONE){m->con[m->ncon].id=id;m->con[m->ncon].index=(unsigned)strtoul(S(m,ix),NULL,10);++m->ncon;}
  } else if(IS("Payload")){
   if(m->npay>=BURN_PAYLOADS_MAX){errno=EFBIG;return -1;}
   Payload *p=&m->pay[m->npay++];uint32_t sz=keep(m,a,na,"FileSize");
   p->id=keep(m,a,na,"Id");p->file=keep(m,a,na,"FilePath");p->source=keep(m,a,na,"SourcePath");p->container=keep(m,a,na,"Container");
   p->packaging=keep(m,a,na,"Packaging");p->size=sz==NONE?0:strtoull(S(m,sz),NULL,10);
  } else if(IS("MsiPackage")||IS("ExePackage")||IS("MspPackage")||IS("MsuPackage")){
   ++m->r->packages;
   if(!IS("MsiPackage")){++m->r->other_packages;cur=closed?-1:-2;continue;}
   if(m->npkg>=BURN_PACKAGES_MAX){errno=EFBIG;return -1;}
   Package *k=&m->pkg[m->npkg];k->id=keep(m,a,na,"Id");k->cond=keep(m,a,na,"InstallCondition");k->first=m->nrefs;k->count=0;k->msi=1;
   uint32_t pp=keep(m,a,na,"PackagePayload");   /* WiX v4+ names the package's own payload here as well */
   if(pp!=NONE&&m->nrefs<BURN_PAYLOADS_MAX*2){m->refs[m->nrefs++]=pp;++k->count;}
   cur=closed?-1:(long)m->npkg;++m->npkg;++m->r->msi_packages;
  } else if(IS("PayloadRef")&&cur>=0){
   uint32_t id=keep(m,a,na,"Id");Package *k=&m->pkg[cur];
   if(id!=NONE&&m->nrefs<BURN_PAYLOADS_MAX*2&&k->count<BURN_PACKAGE_PAYLOADS){m->refs[m->nrefs++]=id;++k->count;}
  }
#undef IS
 }
 return 0;}
/* 64-bit Windows 7 for the bundle's InstallCondition (Burn variables). */
static const char *burn_var(void *ctx,const char *name,size_t n,size_t *len){
 (void)ctx;static const char *const v[][2]={{"VersionNT","601"},{"VersionNT64","601"},{"ProcessorArchitecture","9"},{"NativeMachine","34404"},
  {"Privileged","1"},{"AdminUser","1"},{"WindowsBuildNumber","7601"},{"ServicePackLevel","1"}};
 for(size_t i=0;i<sizeof(v)/sizeof(v[0]);++i)if(strlen(v[i][0])==n&&!memcmp(name,v[i][0],n)){*len=strlen(v[i][1]);return v[i][1];}
 return NULL;}
/* A payload's file name from FilePath ("packages\x86\cab1.cab" -> "cab1.cab"): printable, no separators, not "."/"..". */
static const char *leaf_of(const char *path){
 const char *s=strrchr(path,'\\'),*t=strrchr(path,'/');if(t>s)s=t;s=s?s+1:path;
 if(!*s||!strcmp(s,".")||!strcmp(s,".."))return NULL;
 for(const char *c=s;*c;++c)if((unsigned char)*c<0x20||(unsigned char)*c>0x7e||strchr(":*?\"<>|",*c))return NULL;
 return s;}
/* An external payload's path beside the bundle (FilePath relative, '\' -> '/', no "..", printable). */
static int external_path(const char *bundle,const char *file,char *out,size_t cap){
 char dir[PATH];snprintf(dir,sizeof(dir),"%s",bundle);char *sl=strrchr(dir,'/');if(!sl){errno=EINVAL;return -1;}*sl=0;
 char rel[PATH];size_t o=0;
 for(const char *c=file;*c;++c){if(o+1>=sizeof(rel)||(unsigned char)*c<0x20||(unsigned char)*c>0x7e||*c==':'){errno=EINVAL;return -1;}rel[o++]=*c=='\\'?'/':*c;}
 rel[o]=0;
 if(!o||rel[0]=='/'||strstr(rel,"..")){errno=EINVAL;return -1;}
 return join(out,cap,dir,rel);}
static int copy_file(const char *src,const char *dst,uint64_t want){
 int in=open(src,O_RDONLY|O_NOFOLLOW),out=-1,rc=-1;struct stat st;unsigned char *buf=NULL;
 if(in<0||fstat(in,&st)||!S_ISREG(st.st_mode)||(uint64_t)st.st_size!=want||(uint64_t)st.st_size>BURN_PAYLOAD_MAX){if(in>=0)close(in);errno=EINVAL;return -1;}
 if((out=open(dst,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600))<0||!(buf=memory_alloc(1u<<20)))goto done;
 for(rc=0;;){ssize_t n=read(in,buf,1u<<20);if(n<0&&errno==EINTR)continue;if(n<0){rc=-1;break;}if(!n)break;
  for(ssize_t d=0;d<n;){ssize_t w=write(out,buf+d,(size_t)(n-d));if(w<0&&errno==EINTR)continue;if(w<=0){rc=-1;break;}d+=w;}if(rc)break;}
 done:{int e=errno;memory_free(buf);if(out>=0)close(out);close(in);if(rc)unlink(dst);errno=e;}
 return rc;}
static void clear_dir(const char *dir){
 DIR *d=opendir(dir);if(!d)return;struct dirent *e;char p[PATH];
 while((e=readdir(d)))if(e->d_name[0]!='.'||(e->d_name[1]&&(e->d_name[1]!='.'||e->d_name[2])))if(!join(p,sizeof(p),dir,e->d_name))unlink(p);
 closedir(d);rmdir(dir);}
/* Unpacks one package into dir: its .msi (msi_out) and the other payloads beside it. 0, -1 errno. */
static int unpack(Manifest *m,const Package *k,const char *bundle,const Containers *c,const char *dir,char *msi_out,size_t cap){
 Want *w=memory_calloc(BURN_PACKAGE_PAYLOADS,sizeof(Want));const Payload *used[BURN_PACKAGE_PAYLOADS];int rc=-1;unsigned nw=0,msis=0;
 if(!w){errno=ENOMEM;return -1;}
 msi_out[0]=0;
 for(unsigned i=0;i<k->count;++i){
  const char *id=S(m,m->refs[k->first+i]);const Payload *p=NULL;
  for(unsigned j=0;j<m->npay&&!p;++j)if(!strcmp(S(m,m->pay[j].id),id))p=&m->pay[j];
  if(!p){errno=EINVAL;goto done;}
  int dup=0;for(unsigned j=0;j<nw;++j)dup|=used[j]==p;
  if(dup)continue;   /* one payload referenced twice */
  const char *leaf=leaf_of(S(m,p->file));
  if(!leaf||!p->size||p->size>BURN_PAYLOAD_MAX||nw>=BURN_PACKAGE_PAYLOADS){errno=leaf?EFBIG:EINVAL;goto done;}
  for(unsigned j=0;j<nw;++j){const char *o=strrchr(w[j].dest,'/');if(o&&!strcasecmp(o+1,leaf)){errno=EINVAL;goto done;}}   /* two payloads, one name */
  if(join(w[nw].dest,sizeof(w[nw].dest),dir,leaf))goto done;
  w[nw].size=p->size;
  size_t ll=strlen(leaf);int is_msi=ll>4&&!strcasecmp(leaf+ll-4,".msi");
  if(is_msi){if(++msis>1){errno=EINVAL;goto done;}snprintf(msi_out,cap,"%s",w[nw].dest);}
  if(!strcmp(S(m,p->packaging),"embedded")){
   unsigned ix=NONE;for(unsigned j=0;j<m->ncon;++j)if(!strcmp(S(m,m->con[j].id),S(m,p->container)))ix=m->con[j].index;
   if(ix==NONE||!ix||ix>=c->count||!S(m,p->source)[0]){errno=EINVAL;goto done;}
   w[nw].source=S(m,p->source);w[nw].container=ix;
  } else {
   char src[PATH];if(external_path(bundle,S(m,p->file),src,sizeof(src))||copy_file(src,w[nw].dest,p->size))goto done;
   w[nw].done=1;w[nw].container=NONE;
  }
  used[nw++]=p;
 }
 if(!msis){errno=EINVAL;goto done;}
 for(unsigned ci=1;ci<c->count;++ci){
  int any=0;for(unsigned j=0;j<nw;++j)any|=w[j].container==ci&&!w[j].done;
  if(!any)continue;
  char view[CAB_VIEW_NAME_MAX];
  if(view_of(view,sizeof(view),bundle,c,ci)||cab_extract(view,w,nw,ci))goto done;
 }
 for(unsigned j=0;j<nw;++j)if(!w[j].done){errno=ENOENT;goto done;}
 rc=0;
 done:{int e=errno;memory_free(w);errno=e;}
 return rc;}
int burn_bundle_packages(const char *bundle,const char *work,BurnPackageFn fn,void *ctx,BurnReport *report){
 BurnReport r;memset(&r,0,sizeof(r));if(report)*report=r;
 if(!bundle||!work||!fn){errno=EINVAL;return -1;}
 int fd=open(bundle,O_RDONLY|O_NOFOLLOW);struct stat st;Containers c;memset(&c,0,sizeof(c));
 char *xml=NULL;size_t n=0;Manifest m;memset(&m,0,sizeof(m));m.r=&r;int rc=-1;
 if(fd<0){r.error=errno;if(report)*report=r;return -1;}
 if(fstat(fd,&st))goto done;
 if(!S_ISREG(st.st_mode)||(uint64_t)st.st_size>BURN_BUNDLE_MAX){errno=S_ISREG(st.st_mode)?EFBIG:EINVAL;goto done;}
 if(mkdir(work,0700)&&errno!=EEXIST)goto done;
 int s=section_containers(fd,st.st_size,&c);
 if(s==1){if(manifest_of(bundle,&c,0,work,&xml,&n))goto done;}
 else if(scanned_containers(fd,st.st_size,bundle,work,&c,&xml,&n))goto done;
 r.containers=c.count;
 if(!(m.arena=memory_alloc(n+1))||!(m.pay=memory_alloc(BURN_PAYLOADS_MAX*sizeof(Payload)))||!(m.pkg=memory_alloc(BURN_PACKAGES_MAX*sizeof(Package)))||
    !(m.refs=memory_alloc(BURN_PAYLOADS_MAX*2*sizeof(uint32_t)))){errno=ENOMEM;goto done;}
 m.cap=n+1;
 {const char *x=xml;size_t xn=n;if(xn>=3&&!memcmp(x,"\xEF\xBB\xBF",3)){x+=3;xn-=3;}
  if(parse(&m,x,xn)){if(!errno||errno==ENOENT)errno=EINVAL;goto done;}}
 rc=0;
 for(unsigned i=0;i<m.npkg;++i){
  const Package *k=&m.pkg[i];const char *cond=S(&m,k->cond);
  if(cond[0]&&msi_condition(cond,strlen(cond),burn_var,NULL)==0){++r.skipped;continue;}
  char dir[PATH],name[32],msi[PATH];snprintf(name,sizeof(name),"burn%u",i);
  if(join(dir,sizeof(dir),work,name)){r.error=errno;continue;}
  clear_dir(dir);
  if(mkdir(dir,0700)){r.error=errno;continue;}
  if(unpack(&m,k,bundle,&c,dir,msi,sizeof(msi))){r.error=errno;clear_dir(dir);continue;}
  const char *id=S(&m,k->id);int printable=1;for(const char *q=id;*q;++q)if((unsigned char)*q<0x20||(unsigned char)*q>0x7e)printable=0;
  int stop=fn(ctx,msi,dir,printable?id:"");
  ++r.delivered;++rc;clear_dir(dir);
  if(stop)break;
 }
 done:{int e=errno;if(rc<0)r.error=e?e:EINVAL;memory_free(xml);memory_free(m.arena);memory_free(m.pay);memory_free(m.pkg);memory_free(m.refs);
  close(fd);if(report)*report=r;errno=e;}
 return rc;}
