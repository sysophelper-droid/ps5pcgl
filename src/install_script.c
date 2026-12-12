/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Registry section of Steam install scripts merged into the prefix | Sekcja Registry skryptów instalacyjnych Steam scalana z prefiksem
 * The Registry section of Steam install scripts into the prefix (install_script.h). The rules follow Playden's
 * install_script.cpp (leolobato/playden-ps5, GPL-3.0); the merge is runtime_prefix_registry's. Language subkeys, one value per
 * name and the sorted script order (item 23c, PEERS_2026-11-16) follow the same file at 98cb2d9, reimplemented. */
#include "install_script.h"
#include "memory_budget.h"
#include "runtime_prospero.h"
#include "steam_vdf.h"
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
#define KEY_MAX 240
#define VALUE_MAX 512

typedef struct {char key[KEY_MAX],name[128],value[VALUE_MAX];int dword;unsigned number,script,seq,block;unsigned char rank;} RegValue;
typedef struct {RegValue *v;unsigned count;const char *dir,*language;InstallScriptReport *r;int error;unsigned script,seq,block;unsigned char *wanted;} Collect;

static int printable(const char *s){for(;*s;++s)if((unsigned char)*s<0x20||(unsigned char)*s>0x7e)return 0;return 1;}
/* "%INSTALLDIR%" (any case) replaced; another %TOKEN% refuses the value. 0 ok, -1 refused. */
static int expand(const char *in,const char *dir,char *out,size_t cap){
 size_t o=0;
 for(const char *p=in;*p;){
  if(*p=='%'){
   if(!strncasecmp(p,"%INSTALLDIR%",12)){size_t n=strlen(dir);if(o+n>=cap)return -1;memcpy(out+o,dir,n);o+=n;p+=12;continue;}
   return -1;
  }
  if(o+1>=cap)return -1;out[o++]=*p++;
 }
 out[o]=0;return 0;
}
static int registry_path(const SteamVdfNode *n){return n->depth>=2&&steam_vdf_key(n->path[0],"InstallScript")&&steam_vdf_key(n->path[1],"Registry");}
static int visit(void *ctx,int event,const SteamVdfNode *n){
 Collect *c=ctx;
 /* A value block ("string", "dword", ...) of one registry key; a language subkey inside it marks the block. */
 if(event==STEAM_VDF_OPEN&&n->depth==3&&registry_path(n)){if(++c->block>=INSTALL_SCRIPT_BLOCKS){c->error=E2BIG;return 1;}return 0;}
 if(event==STEAM_VDF_OPEN&&n->depth==4&&registry_path(n)){if(steam_vdf_key(n->key,c->language))c->wanted[c->block]=1;return 0;}
 if(event!=STEAM_VDF_VALUE||(n->depth!=4&&n->depth!=5)||!registry_path(n))return 0;
 /* "string" { "english" { "Language" "1" } "polish" { ... } }: the game language's subkey, else English's; others unused. */
 unsigned char rank=0;
 if(n->depth==5){if(steam_vdf_key(n->path[4],c->language))rank=2;else if(steam_vdf_key(n->path[4],"english"))rank=1;else return 0;}
 int dword=steam_vdf_key(n->path[3],"dword");
 if(!dword&&!steam_vdf_key(n->path[3],"string")){++c->r->skipped;return 0;}
 const char *key=n->path[2];
 if(n->truncated||!strcmp(key,"?")||strncasecmp(key,"HKEY_LOCAL_MACHINE\\Software\\",28)||!printable(key)||!printable(n->key)||!printable(n->value)||
    strlen(key)-18>=KEY_MAX||strlen(n->key)>=sizeof(c->v[0].name)){++c->r->skipped;return 0;}
 if(c->count>=INSTALL_SCRIPT_VALUES){c->error=E2BIG;return 1;}
 RegValue *v=&c->v[c->count];memset(v,0,sizeof(*v));
 snprintf(v->key,sizeof(v->key),"%s",key+19);   /* "Software\..." */
 snprintf(v->name,sizeof(v->name),"%s",n->key);
 if(dword){char *end;unsigned long x=strtoul(n->value,&end,0);if(!n->value[0]||*end||x>0xffffffffUL){++c->r->skipped;return 0;}v->dword=1;v->number=(unsigned)x;}
 else if(expand(n->value,c->dir,v->value,sizeof(v->value))){++c->r->skipped;return 0;}
 v->script=c->script;v->seq=c->seq++;v->block=c->block;v->rank=rank;
 ++c->count;return 0;
}
/* Wine registry text: a key path with "\\" between names; a string value with \\ and \" escaped. */
static int put(char *out,size_t cap,size_t *o,const char *fmt,const char *s){
 int n=snprintf(out+*o,cap-*o,fmt,s);if(n<0||(size_t)n>=cap-*o){errno=E2BIG;return -1;}*o+=(size_t)n;return 0;}
static int escaped(char *out,size_t cap,size_t *o,const char *s,int key){
 for(;*s;++s){
  if(*o+3>=cap){errno=E2BIG;return -1;}
  if(*s=='\\'){out[(*o)++]='\\';out[(*o)++]='\\';}
  else if(*s=='"'&&!key){out[(*o)++]='\\';out[(*o)++]='"';}
  else out[(*o)++]=*s;
 }
 out[*o]=0;return 0;
}
/* Key, name (any case: a registry key holds one value of a name), then precedence: a later script over an earlier one,
 * a language's value over the plain one in the same script, the later one in the text; the last of a run is kept. */
static int cmp_value(const void *a,const void *b){
 const RegValue *x=a,*y=b;int c=strcasecmp(x->key,y->key);if(!c)c=strcasecmp(x->name,y->name);if(c)return c;
 if(x->script!=y->script)return x->script<y->script?-1:1;if(x->rank!=y->rank)return x->rank<y->rank?-1:1;return x->seq<y->seq?-1:x->seq>y->seq;}
int install_script_fragment_language(const char *const *texts,const size_t *sizes,unsigned count,const char *dir,const char *language,
                                     char *out,size_t cap,size_t *size,InstallScriptReport *report){
 InstallScriptReport r={0};if(size)*size=0;
 if(!texts||!sizes||!dir||!out||cap<64||!size){errno=EINVAL;return -1;}
 if(!language||!language[0]||strlen(language)>=32||!printable(language))language="english";
 RegValue *v=memory_alloc(INSTALL_SCRIPT_VALUES*sizeof(RegValue));unsigned char *wanted=memory_calloc(1,INSTALL_SCRIPT_BLOCKS);
 if(!v||!wanted){memory_free(v);memory_free(wanted);errno=ENOMEM;return -1;}
 Collect c={.v=v,.dir=dir,.language=language,.r=&r,.wanted=wanted};int rc=0;
 for(unsigned i=0;i<count;++i){
  ++r.scripts;c.script=i;
  /* Steam's own scripts end with a second root object, "kvsignatures" (the script's signature), which one walk refuses:
   * the script is what comes before it (The Witcher: Enhanced Edition's InstallFolder never reached the registry). */
  size_t len=sizes[i];
  for(size_t k=0;k+14<=sizes[i];++k)if(texts[i][k]=='"'&&!strncasecmp(texts[i]+k,"\"kvsignatures\"",14)){len=k;break;}
  if(steam_vdf_walk((SteamSlice){(const unsigned char *)texts[i],len},VALUE_MAX,visit,&c)&&!c.error){errno=EINVAL;rc=-1;goto done;}
  if(c.error){errno=c.error;rc=-1;goto done;}
 }
 /* English values of a block that has the game language's subkey are not used (Steam takes one language's subkey). */
 {unsigned k=0;for(unsigned i=0;i<c.count;++i)if(!(v[i].rank==1&&wanted[v[i].block]))v[k++]=v[i];c.count=k;}
 /* One value per key and name, the one that wins (cmp_value): the order was readdir's and qsort's before (Far Cry 3's
  * duplicate values reached the hive twice, in no fixed order). */
 qsort(v,c.count,sizeof(*v),cmp_value);
 {unsigned k=0;for(unsigned i=0;i<c.count;++i){if(i+1<c.count&&!strcasecmp(v[i].key,v[i+1].key)&&!strcasecmp(v[i].name,v[i+1].name))continue;v[k++]=v[i];}c.count=k;}
 size_t o=0;out[0]=0;
 for(int view=0;view<2;++view)
  for(unsigned i=0;i<c.count;++i){
   int first=!i||strcasecmp(v[i].key,v[i-1].key);
   if(first){
    if(put(out,cap,&o,"%s","\n[")){rc=-1;goto done;}
    /* the 32-bit view: Software\Wow6432Node\<the rest> */
    if(view){if(put(out,cap,&o,"%s","Software\\\\Wow6432Node\\\\")||escaped(out,cap,&o,v[i].key+9,1)){rc=-1;goto done;}}
    else if(escaped(out,cap,&o,v[i].key,1)){rc=-1;goto done;}
    if(put(out,cap,&o,"%s","] 1700000000\n")){rc=-1;goto done;}
   }
   if(put(out,cap,&o,"%s","\"")||escaped(out,cap,&o,v[i].name,0)){rc=-1;goto done;}
   if(v[i].dword){char d[32];snprintf(d,sizeof(d),"\"=dword:%08x\n",v[i].number);if(put(out,cap,&o,"%s",d)){rc=-1;goto done;}}
   else if(put(out,cap,&o,"%s","\"=\"")||escaped(out,cap,&o,v[i].value,0)||put(out,cap,&o,"%s","\"\n")){rc=-1;goto done;}
  }
 r.values=c.count;*size=o;
 done:{int e=errno;memory_free(v);memory_free(wanted);if(report)*report=r;errno=e;}
 return rc;
}
int install_script_fragment(const char *const *texts,const size_t *sizes,unsigned count,const char *dir,
                            char *out,size_t cap,size_t *size,InstallScriptReport *report){
 return install_script_fragment_language(texts,sizes,count,dir,NULL,out,cap,size,report);}
static int read_small(const char *path,char **text,size_t *size){
 int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return -1;
 struct stat st;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||st.st_size>(off_t)INSTALL_SCRIPT_MAX){close(fd);errno=EFBIG;return -1;}
 char *b=memory_alloc((size_t)st.st_size+1);if(!b){close(fd);errno=ENOMEM;return -1;}
 size_t done=0;while(done<(size_t)st.st_size){ssize_t n=read(fd,b+done,(size_t)st.st_size-done);if(n<0&&errno==EINTR)continue;if(n<=0)break;done+=(size_t)n;}
 close(fd);if(done!=(size_t)st.st_size){memory_free(b);errno=EIO;return -1;}
 b[done]=0;*text=b;*size=done;return 0;}
static int cmp_name(const void *a,const void *b){return strcmp((const char *)a,(const char *)b);}
int install_script_apply_language(const char *root,const char *dir,const char *language,const char *prefix,InstallScriptReport *report){
 InstallScriptReport r={0};if(report)*report=r;
 if(!root||!dir||!prefix){errno=EINVAL;return -1;}
 char *texts[INSTALL_SCRIPT_FILES]={0};size_t sizes[INSTALL_SCRIPT_FILES];unsigned n=0,found=0;int rc=1;char *frag=NULL;
 char (*names)[256]=memory_alloc(INSTALL_SCRIPT_NAMES*sizeof(*names));if(!names){errno=ENOMEM;return -1;}
 DIR *d=opendir(root);
 if(d){struct dirent *e;
  while((e=readdir(d))&&found<INSTALL_SCRIPT_NAMES){
   size_t len=strlen(e->d_name);
   if(len<17||len>=sizeof(names[0])||strncasecmp(e->d_name,"installscript",13)||strcasecmp(e->d_name+len-4,".vdf"))continue;
   memcpy(names[found++],e->d_name,len+1);
  }
  closedir(d);}
 /* The scripts in one fixed order (file names byte by byte, like Playden): a later script's value wins. */
 qsort(names,found,sizeof(names[0]),cmp_name);
 for(unsigned i=0;i<found&&n<INSTALL_SCRIPT_FILES;++i){
  char p[PATH];if(snprintf(p,sizeof(p),"%s/%s",root,names[i])>=(int)sizeof(p))continue;
  if(!read_small(p,&texts[n],&sizes[n]))++n;
 }
 if(!n)goto done;
 frag=memory_alloc(INSTALL_SCRIPT_FRAGMENT);if(!frag){errno=ENOMEM;rc=-1;goto done;}
 size_t size=0;
 if(install_script_fragment_language((const char *const *)texts,sizes,n,dir,language,frag,INSTALL_SCRIPT_FRAGMENT,&size,&r)){rc=-1;goto done;}
 if(!size)goto done;
 char path[PATH];if(snprintf(path,sizeof(path),"%s/.ps5steam-installscript.reg",prefix)>=(int)sizeof(path)){errno=ENAMETOOLONG;rc=-1;goto done;}
 if(runtime_write_atomic(path,frag,size,0644)<0){rc=-1;goto done;}
 rc=runtime_prefix_registry(prefix,path,"installscript");
 done:{int e=errno;for(unsigned i=0;i<n;++i)memory_free(texts[i]);memory_free(frag);memory_free(names);if(report)*report=r;errno=e;}
 return rc;
}
int install_script_apply(const char *root,const char *dir,const char *prefix,InstallScriptReport *report){
 return install_script_apply_language(root,dir,NULL,prefix,report);}
