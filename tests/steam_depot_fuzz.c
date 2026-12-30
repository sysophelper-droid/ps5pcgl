/* SPDX-License-Identifier: GPL-3.0-or-later
 * Deterministic malformed-input corpus (ASan/UBSan) for the appinfo walker,
 * install-info parser, depot selection and package depotids parser. */
#include "steam_depot.h"
#include "steam_native_internal.h"
#include "steam_vdf.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void diag_emit(diag_event e,int r,int x){(void)e;(void)r;(void)x;}
uint64_t np_milliseconds(void){return 0;}
void steam_secure_zero(void *p,size_t n){memset(p,0,n);}
void steam_native_interrupt(SteamNative *s){(void)s;}
int steam_family_refresh(SteamNative *s){(void)s;return STEAM_IO_PROTOCOL;}
int steam_native_ready(SteamNative *s){(void)s;return STEAM_IO_PROTOCOL;}
int steam_native_keepalive(SteamNative *s){(void)s;return STEAM_IO_PROTOCOL;}
int steam_native_wait_licenses(SteamNative *s,unsigned t){(void)s;(void)t;return STEAM_IO_PROTOCOL;}
int steam_pics_access_tokens(SteamNative *s,const uint32_t *a,size_t n,uint64_t *t,unsigned char *d){(void)s;(void)a;(void)n;(void)t;(void)d;return STEAM_IO_PROTOCOL;}
int steam_pics_product(SteamNative *s,int p,const uint32_t *i,const uint64_t *t,size_t n,SteamPicsVisitor v,void *c){(void)s;(void)p;(void)i;(void)t;(void)n;(void)v;(void)c;return STEAM_IO_PROTOCOL;}
int steam_cm_request(SteamCM *c,unsigned k,SteamSlice b,const char *m,unsigned t,SteamSlice *r,int *x){(void)c;(void)k;(void)b;(void)m;(void)t;(void)r;(void)x;return STEAM_IO_PROTOCOL;}
void steam_cm_forget_reply(SteamCM *c){(void)c;}
int steam_cm_broken(const SteamCM *c){(void)c;return 1;}
static uint32_t rng=0x0dd5eed1u;
static uint32_t next(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static int count_visit(void *ctx,int event,const SteamVdfNode *n){(void)event;size_t *k=ctx;++*k;return n->depth>STEAM_VDF_DEPTH?-1:0;}
static int owned(void *ctx,uint32_t id){(void)ctx;return id&1;}
static unsigned char *load(const char *path,size_t *n){FILE *f=fopen(path,"rb");if(!f)return NULL;unsigned char *b=malloc(1<<20);*n=fread(b,1,1<<20,f);fclose(f);return b;}
int main(int argc,char **argv){
 if(argc!=3)return 2;size_t an=0,kn=0;unsigned char *app=load(argv[1],&an),*kv=load(argv[2],&kn);if(!app||!kv)return 2;
 static const char pool[]="{}\"\\/ \n\t0123456789aZ\0";
 unsigned char *buf=malloc((an>kn?an:kn)+256);SteamAppInstallInfo *info=malloc(sizeof(*info));uint32_t apps[64],depots[64],picked[64];unsigned long parsed=0,runs=0;
 for(unsigned i=0;i<40000;++i){
  int which=i&1;const unsigned char *seed=which?kv:app;size_t n=which?kn:an,m=n;memcpy(buf,seed,n);unsigned mode=next()%4;
  if(mode==0)for(unsigned j=0;j<1+next()%6;++j)buf[next()%m]=(unsigned char)pool[next()%(sizeof(pool)-1)];
  else if(mode==1)m=next()%(n+1);
  else if(mode==2)for(unsigned j=0;j<1+next()%4;++j)buf[next()%m]=(unsigned char)next();
  else{size_t at=next()%m,len=1+next()%64;if(m+len>n+256)len=n+256-m;memmove(buf+at+len,buf+at,m-at);for(size_t j=0;j<len;++j)buf[at+j]=(unsigned char)pool[next()%(sizeof(pool)-1)];m+=len;}
  ++runs;
  if(!which){
   size_t nodes=0;(void)steam_vdf_walk((SteamSlice){buf,m},64+next()%4096,count_visit,&nodes);
   SteamBranchList list={0};(void)steam_appinfo_branch(buf,m,4000,info,"beta",&list);if(list.count>STEAM_BRANCH_MAX)return 1;
   if(!steam_appinfo_parse(buf,m,4000,info)){++parsed;if(info->depot_count>STEAM_APPINFO_DEPOTS||info->launch_count>STEAM_APPINFO_LAUNCH||info->cloud_count>STEAM_APPINFO_CLOUD)return 1;
    if(!memchr(info->name,0,sizeof(info->name))||!memchr(info->install_dir,0,sizeof(info->install_dir)))return 1;
    int k=steam_depot_select(info,(i&2)?"polish":NULL,(i&4)?owned:NULL,NULL,picked,64);if(k>(int)info->depot_count)return 1;}
  }else{size_t a=0,d=0;(void)steam_kv_package_ids((SteamSlice){buf,m},10,apps,64,&a,depots,64,&d);}
  MemoryStats s;memory_stats(&s);if(s.current)return 1;
 }
 printf("{\"runs\":%lu,\"parsed\":%lu}\n",runs,parsed);free(buf);free(info);free(app);free(kv);return 0;
}
