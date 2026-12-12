/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Steam Input map of a game for gbe_fork (action manifest to controller files) | Mapa Steam Input gry dla gbe_fork (manifest akcji na pliki kontrolera)
 * Item 33a of docs/research/PEERS_2026-11-16.md. The approach (manifest -> Xbox configuration -> one gbe_fork action
 * set file per preset, Full_Press game actions only, a map that loses a stick or trigger left out unless asked for)
 * follows Playden src/runtime/steam_input.cpp (leolobato/playden-ps5 98cb2d9, GPL-3.0); this is an independent C
 * implementation over steam_vdf_walk. gbe_fork button/analog names and the line format: gbe_fork release-2026_09_27
 * README.release.md "Controller" and steam_settings.EXAMPLE/controller.EXAMPLE (LGPL-3.0, facts only). */
#include "steam_input.h"
#include "steam_vdf.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__PROSPERO__)
#include <sys/dirent.h>
int getdents(int,char *,int);
#else
#include <dirent.h>
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
#ifndef EFTYPE
#define EFTYPE EINVAL
#endif
#define N STEAM_INPUT_NAME_MAX
#define PATH_MAX_ 1024u
#define BLOCK 65536u
enum {STAGE_INPUT=5110};   /* + STEAM_INPUT_R_*: 5110 map (sets), 5111 none, 5112 lost (actions), 5113 bad (errno) */
/* Model bounds of one configuration (over: E2BIG, nothing written). */
#define GROUPS 1024u
#define BINDS 4096u
#define ACTS 2048u
#define SRCS 4096u
#define PRESETS 128u
#define SETS 128u
#define ENTRIES 256u      /* actions per set */
#define BUTTONS 8u        /* buttons per action */

static int fail_errno(int e){errno=e;return -1;}
static char lower(char c){return c>='A'&&c<='Z'?(char)(c-'A'+'a'):c;}
static int ieq(const char *a,const char *b){while(*a&&*b)if(lower(*a++)!=lower(*b++))return 0;return !*a&&!*b;}
static int copy_str(char *out,size_t cap,const char *s){size_t n=strlen(s);if(n>=cap)return -1;memcpy(out,s,n+1);return 0;}
static void lower_copy(char *out,size_t cap,const char *s){size_t i=0;for(;s[i]&&i+1<cap;++i)out[i]=lower(s[i]);out[i]=0;}
int steam_input_policy(uint32_t appid,const char *v){
 if(v){if(ieq(v,"off")||!strcmp(v,"0"))return STEAM_INPUT_OFF;if(ieq(v,"auto")||!strcmp(v,"1"))return STEAM_INPUT_AUTO;if(ieq(v,"full")||!strcmp(v,"2"))return STEAM_INPUT_FULL;}
 /* Built-in: games that read their pad only through Steam Input and whose map converts in full. */
 static const uint32_t AUTO_APPS[]={275850 /* No Man's Sky */};
 for(size_t i=0;i<sizeof(AUTO_APPS)/sizeof(AUTO_APPS[0]);++i)if(AUTO_APPS[i]==appid)return STEAM_INPUT_AUTO;
 return STEAM_INPUT_OFF;
}

/* ---- the manifest: which configuration ---- */
static const char *const PAD_TYPES[]={"controller_xboxone","controller_xbox360","controller_ps5","controller_ps4"};
#define PAD_TYPE_COUNT (sizeof(PAD_TYPES)/sizeof(PAD_TYPES[0]))
typedef struct {char path[PAD_TYPE_COUNT][512];} Manifest;
static int manifest_visit(void *ctx,int ev,const SteamVdfNode *n){
 Manifest *m=ctx;if(ev!=STEAM_VDF_VALUE||n->depth!=4||n->truncated||!steam_vdf_key(n->path[1],"configurations")||!steam_vdf_key(n->key,"path")||!n->value[0])return 0;
 for(unsigned t=0;t<PAD_TYPE_COUNT;++t)if(steam_vdf_key(n->path[2],PAD_TYPES[t])&&!m->path[t][0])(void)copy_str(m->path[t],sizeof(m->path[t]),n->value);
 return 0;
}
int steam_input_config_path(const char *text,size_t size,char *out,size_t cap){
 if(!text||!out||!cap)return fail_errno(EINVAL);out[0]=0;if(!size||size>STEAM_INPUT_FILE_MAX)return fail_errno(EINVAL);
 /* Steam names its files with '\' too: "a\b.vdf" would lose the '\' to the escape rules of the walker. A '\' that does not
  * start a VDF escape (\" \\ \n \t \r) becomes '/' first. A UTF-8 BOM is skipped. */
 char *copy=memory_alloc(size);if(!copy)return fail_errno(ENOMEM);memcpy(copy,text,size);
 for(size_t i=0;i+1<size;++i)if(copy[i]=='\\'){char c=copy[i+1];if(c=='\\'||c=='"'||c=='n'||c=='t'||c=='r'){++i;continue;}copy[i]='/';}
 size_t at=size>=3&&(unsigned char)copy[0]==0xef&&(unsigned char)copy[1]==0xbb&&(unsigned char)copy[2]==0xbf?3:0;
 Manifest *m=memory_calloc(1,sizeof(*m));int rc=-1;
 if(m&&!steam_vdf_walk((SteamSlice){(const unsigned char *)copy+at,size-at},1024,manifest_visit,m)){
  rc=1;for(unsigned t=0;t<PAD_TYPE_COUNT&&rc==1;++t)if(m->path[t][0]){if(copy_str(out,cap,m->path[t])){rc=-1;errno=ENAMETOOLONG;break;}for(char *p=out;*p;++p)if(*p=='\\')*p='/';rc=0;}
 }else errno=m?EINVAL:ENOMEM;
 {int e=errno;memory_free(m);memory_free(copy);errno=e;}return rc;
}

/* ---- the configuration model (streamed out of steam_vdf_walk) ---- */
typedef struct {char id[16];char mode[24];} Group;
typedef struct {uint16_t group;char input[24];char action[N];} Bind;     /* Full_Press "game_action <set> <action>" */
typedef struct {uint16_t group;char set[N];char action[N];} Act;         /* group "gameactions" { "<set>" "<action>" } */
typedef struct {uint16_t preset;char group[16];char source[24];} Src;    /* preset "<group id>" "<source> active" */
typedef struct {char name[N];} Name;
typedef struct {
 Group g[GROUPS];unsigned ng;Bind b[BINDS];unsigned nb;Act a[ACTS];unsigned na;Src s[SRCS];unsigned ns;
 Name preset[PRESETS];unsigned np;Name set[SETS];unsigned nset;int overflow,root_ok;
} Model;
/* "game_action <set> <action>[,] <label...>": the action (plain) into out, else "". */
static void game_action(const char *v,char out[N]){
 out[0]=0;char tok[3][N];unsigned k=0;const char *p=v;
 while(*p&&k<3){while(*p==' '||*p=='\t')++p;if(!*p)break;const char *s=p;while(*p&&*p!=' '&&*p!='\t')++p;size_t n=(size_t)(p-s);if(k==2&&n&&s[n-1]==',')--n;if(n>=N)return;memcpy(tok[k],s,n);tok[k][n]=0;++k;}
 if(k==3&&ieq(tok[0],"game_action")&&steam_input_name_ok(tok[2]))memcpy(out,tok[2],strlen(tok[2])+1);
}
static int model_visit(void *ctx,int ev,const SteamVdfNode *n){
 Model *m=ctx;unsigned d=n->depth;
 if(ev==STEAM_VDF_OPEN){
  if(!d)m->root_ok=steam_vdf_key(n->key,"controller_mappings");
  else if(d==1&&steam_vdf_key(n->key,"group")){if(m->ng==GROUPS){m->overflow=1;return 1;}memset(&m->g[m->ng++],0,sizeof(Group));}
  else if(d==1&&steam_vdf_key(n->key,"preset")){if(m->np==PRESETS){m->overflow=1;return 1;}m->preset[m->np++].name[0]=0;}
  else if(d==2&&steam_vdf_key(n->path[1],"actions")&&steam_input_name_ok(n->key)){
   for(unsigned i=0;i<m->nset;++i)if(ieq(m->set[i].name,n->key))return 0;if(m->nset==SETS){m->overflow=1;return 1;}memcpy(m->set[m->nset++].name,n->key,strlen(n->key)+1);}
  return 0;
 }
 if(ev!=STEAM_VDF_VALUE||n->truncated||d<2)return 0;
 if(steam_vdf_key(n->path[1],"group")&&m->ng){unsigned gi=m->ng-1;Group *g=&m->g[gi];
  if(d==2&&steam_vdf_key(n->key,"id")){if(copy_str(g->id,sizeof(g->id),n->value))g->id[0]=0;}
  else if(d==2&&steam_vdf_key(n->key,"mode"))lower_copy(g->mode,sizeof(g->mode),n->value);
  else if(d==3&&steam_vdf_key(n->path[2],"gameactions")&&steam_input_name_ok(n->key)&&steam_input_name_ok(n->value)){
   if(m->na==ACTS){m->overflow=1;return 1;}Act *a=&m->a[m->na++];a->group=(uint16_t)gi;memcpy(a->set,n->key,strlen(n->key)+1);memcpy(a->action,n->value,strlen(n->value)+1);}
  else if(d==7&&steam_vdf_key(n->path[2],"inputs")&&steam_vdf_key(n->path[4],"activators")&&steam_vdf_key(n->path[5],"Full_Press")&&steam_vdf_key(n->path[6],"bindings")&&steam_vdf_key(n->key,"binding")){
   /* Long, double, start/release presses stay out: gbe has only the plain button, a hold action would fire on every tap. */
   char action[N];game_action(n->value,action);if(!action[0]||strlen(n->path[3])>=sizeof(m->b[0].input))return 0;
   if(m->nb==BINDS){m->overflow=1;return 1;}Bind *b=&m->b[m->nb++];b->group=(uint16_t)gi;lower_copy(b->input,sizeof(b->input),n->path[3]);memcpy(b->action,action,strlen(action)+1);}
  return 0;}
 if(steam_vdf_key(n->path[1],"preset")&&m->np){unsigned pi=m->np-1;
  if(d==2&&steam_vdf_key(n->key,"name")){if(!steam_input_name_ok(n->value)||copy_str(m->preset[pi].name,N,n->value))m->preset[pi].name[0]=0;}
  else if(d==3&&steam_vdf_key(n->path[2],"group_source_bindings")){
   /* "<source> active": the group in use; "inactive" and "active modeshift" take over only on demand. */
   char src[24],state[16];const char *p=n->value;size_t a=strcspn(p," \t");if(!a||a>=sizeof(src))return 0;memcpy(src,p,a);src[a]=0;p+=a;while(*p==' '||*p=='\t')++p;
   size_t b=strcspn(p," \t");if(!b||b>=sizeof(state))return 0;memcpy(state,p,b);state[b]=0;p+=b;while(*p==' '||*p=='\t')++p;if(*p||!ieq(state,"active")||strlen(n->key)>=16)return 0;
   if(m->ns==SRCS){m->overflow=1;return 1;}Src *s=&m->s[m->ns++];s->preset=(uint16_t)pi;memcpy(s->group,n->key,strlen(n->key)+1);lower_copy(s->source,sizeof(s->source),src);}
 }
 return 0;
}

/* ---- one set's lines ---- */
typedef struct {char action[N];char button[BUTTONS][12];unsigned nbutton;char mode[24];} Entry;
typedef struct {Entry e[ENTRIES];unsigned n;int overflow;} Lines;
static void add(Lines *l,const char *action,const char *button,const char *mode){
 if(!action||!steam_input_name_ok(action)||!button||!*button)return;Entry *e=NULL;
 for(unsigned i=0;i<l->n&&!e;++i)if(ieq(l->e[i].action,action))e=&l->e[i];   /* gbe keys actions in upper case */
 if(!e){if(l->n==ENTRIES){l->overflow=1;return;}e=&l->e[l->n++];memset(e,0,sizeof(*e));memcpy(e->action,action,strlen(action)+1);}
 int seen=0;for(unsigned i=0;i<e->nbutton;++i)seen|=!strcmp(e->button[i],button);
 if(!seen){if(e->nbutton==BUTTONS){l->overflow=1;return;}(void)copy_str(e->button[e->nbutton++],12,button);}
 if(!e->mode[0]&&mode&&*mode)(void)copy_str(e->mode,sizeof(e->mode),mode);
}
typedef struct {const char *input,*button;} Key;
static const Key BUTTON_KEYS[]={{"button_a","A"},{"button_b","B"},{"button_x","X"},{"button_y","Y"},{"dpad_north","DUP"},{"dpad_south","DDOWN"},
 {"dpad_east","DRIGHT"},{"dpad_west","DLEFT"},{"button_escape","START"},{"button_menu","BACK"},{"left_bumper","LBUMPER"},{"right_bumper","RBUMPER"},{NULL,NULL}};
static const Key LEFT_CLICK[]={{"click","LSTICK"},{NULL,NULL}},RIGHT_CLICK[]={{"click","RSTICK"},{NULL,NULL}};
static const Key LEFT_DPAD[]={{"dpad_north","DLJOYUP"},{"dpad_south","DLJOYDOWN"},{"dpad_west","DLJOYLEFT"},{"dpad_east","DLJOYRIGHT"},{"click","LSTICK"},{NULL,NULL}};
static const Key RIGHT_DPAD[]={{"dpad_north","DRJOYUP"},{"dpad_south","DRJOYDOWN"},{"dpad_west","DRJOYLEFT"},{"dpad_east","DRJOYRIGHT"},{"click","RSTICK"},{NULL,NULL}};
/* Each Full_Press action of group gi through keys, or every one to forced. */
static void add_inputs(const Model *m,unsigned gi,const Key *keys,const char *forced,Lines *l){
 for(unsigned i=0;i<m->nb;++i){if(m->b[i].group!=gi)continue;const char *button=forced;
  for(const Key *k=keys;!button&&k&&k->input;++k)if(!strcmp(k->input,m->b[i].input))button=k->button;
  if(button)add(l,m->b[i].action,button,NULL);}
}
static const char *group_action(const Model *m,unsigned gi,const char *set){for(unsigned i=0;i<m->na;++i)if(m->a[i].group==gi&&ieq(m->a[i].set,set))return m->a[i].action;return "";}
static int button_mode(const char *mode){static const char *const M[]={"dpad","four_buttons","switches","single_button","touch_menu","radial_menu"};for(size_t i=0;i<sizeof(M)/sizeof(M[0]);++i)if(!strcmp(mode,M[i]))return 1;return 0;}
static void add_group(const Model *m,unsigned gi,const char *source,const char *set,Lines *l,SteamInputMap *out){
 const char *mode=m->g[gi].mode;int trigger=!strcmp(source,"left_trigger")||!strcmp(source,"right_trigger");
 int stick=!strcmp(source,"joystick")||!strcmp(source,"right_joystick")||!strcmp(source,"dpad"),left=!strcmp(source,"joystick")||!strcmp(source,"left_trigger"),pad=!strcmp(source,"dpad");
 int moves=!strcmp(mode,"joystick_move")||!strcmp(mode,"joystick_camera");
 if(!strcmp(source,"switch")||!strcmp(source,"button_diamond"))add_inputs(m,gi,BUTTON_KEYS,NULL,l);
 else if(trigger){if(!strcmp(mode,"trigger"))add(l,group_action(m,gi,set),left?"LTRIGGER":"RTRIGGER","trigger");add_inputs(m,gi,NULL,left?"DLTRIGGER":"DRTRIGGER",l);}
 else if(stick){
  if(moves){add(l,group_action(m,gi,set),pad?"DPAD":left?"LJOY":"RJOY",mode);if(!pad)add_inputs(m,gi,left?LEFT_CLICK:RIGHT_CLICK,NULL,l);}
  else if(!strcmp(mode,"dpad"))add_inputs(m,gi,pad?BUTTON_KEYS:left?LEFT_DPAD:RIGHT_DPAD,NULL,l);
 }
 /* A stick or trigger gbe cannot drive (a mouse mode, a flick stick): lost, even when another group binds the same action.
  * Gyro, touchpads and the Steam Controller's pads are no Xbox inputs and do not count. */
 if((!stick&&!trigger)||button_mode(mode))return;
 const char *analog=group_action(m,gi,set);int drives=trigger?!strcmp(mode,"trigger"):moves;
 if(drives&&(!analog[0]||steam_input_name_ok(analog)))return;
 if(out->lost<STEAM_INPUT_LOST_MAX)snprintf(out->lost_name[out->lost],sizeof(out->lost_name[0]),"%s/%s",set,analog[0]?analog:source);
 ++out->lost;
}
static int emit(const Lines *l,char *text,size_t cap){
 size_t at=0;text[0]=0;
 for(unsigned i=0;i<l->n;++i){const Entry *e=&l->e[i];char line[N+BUTTONS*12+32];size_t o=0;int k=snprintf(line,sizeof(line),"%s=",e->action);if(k<0)return -1;o=(size_t)k;
  for(unsigned b=0;b<e->nbutton;++b){k=snprintf(line+o,sizeof(line)-o,"%s%s",b?",":"",e->button[b]);if(k<0||(size_t)k>=sizeof(line)-o)return -1;o+=(size_t)k;}
  if(e->mode[0]){k=snprintf(line+o,sizeof(line)-o,"=%s",e->mode);if(k<0||(size_t)k>=sizeof(line)-o)return -1;o+=(size_t)k;}
  if(o+2>cap-at)return -1;memcpy(text+at,line,o);at+=o;text[at++]='\n';text[at]=0;}
 return 0;
}
int steam_input_convert(const char *vdf,size_t size,int full,SteamInputMap *out){
 if(!out)return fail_errno(EINVAL);memset(out,0,sizeof(*out));out->status=STEAM_INPUT_R_NONE;if(!vdf||!size||size>STEAM_INPUT_FILE_MAX)return fail_errno(EINVAL);
 while(size&&!vdf[size-1])--size;size_t at=size>=3&&(unsigned char)vdf[0]==0xef&&(unsigned char)vdf[1]==0xbb&&(unsigned char)vdf[2]==0xbf?3:0;
 if(at>=size)return fail_errno(EINVAL);
 Model *m=memory_calloc(1,sizeof(*m));Lines *l=memory_calloc(1,sizeof(*l));int rc=0;if(!m||!l){rc=fail_errno(ENOMEM);goto done;}
 int walked=steam_vdf_walk((SteamSlice){(const unsigned char *)vdf+at,size-at},1024,model_visit,m);
 if(m->overflow){rc=fail_errno(E2BIG);goto done;}if(walked){rc=fail_errno(EINVAL);goto done;}
 if(!m->root_ok)goto done;   /* the root must be controller_mappings: a manifest or another file converts to nothing */
 for(unsigned p=0;p<m->np;++p){
  const char *name=m->preset[p].name,*set=NULL;if(!name[0])continue;
  for(unsigned i=0;i<m->nset&&!set;++i)if(ieq(m->set[i].name,name))set=m->set[i].name;
  if(!set)continue;   /* an action layer, or the legacy "Default" preset without its set */
  int dup=0;for(unsigned i=0;i<out->count;++i)dup|=ieq(out->set[i].name,set);if(dup)continue;
  memset(l,0,sizeof(*l));
  for(unsigned i=0;i<m->ns;++i){if(m->s[i].preset!=p)continue;unsigned gi=GROUPS;
   for(unsigned g=0;g<m->ng&&gi==GROUPS;++g)if(m->g[g].id[0]&&!strcmp(m->g[g].id,m->s[i].group))gi=g;   /* the first group of an id */
   if(gi!=GROUPS)add_group(m,gi,m->s[i].source,set,l,out);}
  if(l->overflow){rc=fail_errno(E2BIG);goto done;}
  if(!l->n)continue;
  if(out->count==STEAM_INPUT_SETS_MAX){rc=fail_errno(E2BIG);goto done;}
  SteamInputSet *s=&out->set[out->count];memcpy(s->name,set,strlen(set)+1);if(emit(l,s->text,sizeof(s->text))){rc=fail_errno(E2BIG);goto done;}++out->count;
 }
 /* AUTO: a game that also reads its pad without Steam Input hides that pad once Steam Input reports one. */
 if(out->lost&&!full)out->count=0;
 out->status=out->count?STEAM_INPUT_R_MAP:out->lost?STEAM_INPUT_R_LOST:STEAM_INPUT_R_NONE;
 done:
 if(rc){int e=errno;unsigned lost=out->lost;memset(out,0,sizeof(*out));out->lost=lost;out->status=STEAM_INPUT_R_BAD;errno=e;}
 {int e=errno;memory_free(m);memory_free(l);errno=e;}return rc;
}

/* ---- files ---- */
typedef int (*Visit)(void *ctx,const char *name);
static int list_dir(const char *path,Visit visit,void *ctx){
#if defined(__PROSPERO__)
 int fd=open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return errno==ELOOP||errno==EMLINK?fail_errno(ENOTDIR):-1;char *buf=memory_alloc(BLOCK);if(!buf){close(fd);return fail_errno(ENOMEM);}int rc=0;
 for(;;){int n=getdents(fd,buf,(int)BLOCK);if(n<0){rc=-1;break;}if(!n)break;for(int at=0;at<n;){struct dirent *d=(struct dirent *)(void *)(buf+at);if(d->d_reclen<8||d->d_reclen>n-at){rc=fail_errno(EIO);break;}
  if(d->d_fileno&&d->d_namlen&&offsetof(struct dirent,d_name)+d->d_namlen<=d->d_reclen){char name[256];memcpy(name,d->d_name,d->d_namlen);name[d->d_namlen]=0;if(strcmp(name,".")&&strcmp(name,"..")&&(rc=visit(ctx,name)))break;}at+=d->d_reclen;}if(rc)break;}
 {int e=errno;memory_free(buf);close(fd);errno=e;}return rc;
#else
 struct stat st;if(lstat(path,&st))return -1;if(!S_ISDIR(st.st_mode))return fail_errno(ENOTDIR);DIR *d=opendir(path);if(!d)return -1;int rc=0;struct dirent *e;errno=0;
 while((e=readdir(d))){if(strcmp(e->d_name,".")&&strcmp(e->d_name,"..")&&(rc=visit(ctx,e->d_name)))break;errno=0;}if(!rc&&errno)rc=-1;{int er=errno;closedir(d);errno=er;}return rc;
#endif
}
static int join(char *out,size_t cap,const char *a,const char *b){int n=snprintf(out,cap,"%s%s%s",a,*a&&a[strlen(a)-1]!='/'&&*b?"/":"",b);return n<0||(size_t)n>=cap?fail_errno(ENAMETOOLONG):0;}
/* Whole regular file (no links), at most STEAM_INPUT_FILE_MAX bytes, NUL-terminated managed buffer. */
static int read_file(const char *path,char **data,size_t *size){
 *data=NULL;*size=0;int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return errno==ELOOP||errno==EMLINK?fail_errno(ELOOP):-1;struct stat st;
 if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||(uint64_t)st.st_size>STEAM_INPUT_FILE_MAX){int e=errno;close(fd);return fail_errno(S_ISREG(st.st_mode)?(st.st_size<=0?EINVAL:EFBIG):e?e:EFTYPE);}
 size_t n=(size_t)st.st_size,done=0;char *b=memory_alloc(n+1);if(!b){close(fd);return fail_errno(ENOMEM);}
 while(done<n){ssize_t r=read(fd,b+done,n-done);if(r<0&&errno==EINTR)continue;if(r<=0)break;done+=(size_t)r;}close(fd);
 if(done!=n){memory_free(b);return fail_errno(EIO);}b[n]=0;*data=b;*size=n;return 0;
}
/* manifest search: a folder's own files first, then its subfolders in name order */
typedef struct {const char *root;char rel[PATH_MAX_];char *found;size_t cap;unsigned visited,depth;int hit;char **dirs;size_t ndirs,capdirs;} Find;
static int find_file(void *ctx,const char *name){
 Find *f=ctx;if(++f->visited>STEAM_INPUT_VISIT_MAX)return fail_errno(E2BIG);if(name[0]=='.'||!ieq(name,STEAM_INPUT_MANIFEST))return 0;
 char rel[PATH_MAX_],full[PATH_MAX_];struct stat st;if(join(rel,sizeof(rel),f->rel,name)||join(full,sizeof(full),f->root,rel))return -1;if(lstat(full,&st)||!S_ISREG(st.st_mode))return 0;
 if(copy_str(f->found,f->cap,rel))return fail_errno(ENAMETOOLONG);f->hit=1;return 1;
}
static int find_dirs(void *ctx,const char *name){
 Find *f=ctx;if(++f->visited>STEAM_INPUT_VISIT_MAX)return fail_errno(E2BIG);if(name[0]=='.')return 0;
 char rel[PATH_MAX_],full[PATH_MAX_];struct stat st;if(join(rel,sizeof(rel),f->rel,name)||join(full,sizeof(full),f->root,rel))return 0;if(lstat(full,&st)||!S_ISDIR(st.st_mode))return 0;
 if(f->ndirs==f->capdirs){size_t c=f->capdirs?f->capdirs*2:16;char **q=memory_realloc(f->dirs,c*sizeof(*q));if(!q)return fail_errno(ENOMEM);f->dirs=q;f->capdirs=c;}
 size_t n=strlen(name);char *s=memory_alloc(n+1);if(!s)return fail_errno(ENOMEM);memcpy(s,name,n+1);f->dirs[f->ndirs++]=s;return 0;
}
static int cmp_name(const void *a,const void *b){return strcmp(*(char *const *)a,*(char *const *)b);}
static int find_in(Find *f){
 char full[PATH_MAX_];if(join(full,sizeof(full),f->root,f->rel))return -1;
 int rc=list_dir(full,find_file,f);if(rc==1)return 1;if(rc)return f->depth&&(errno==EACCES||errno==ENOENT)?0:-1;
 if(f->depth>=STEAM_INPUT_DEPTH_MAX)return 0;
 size_t base=f->ndirs;rc=list_dir(full,find_dirs,f);if(rc){if(!(f->depth&&(errno==EACCES||errno==ENOENT)))return -1;rc=0;}
 size_t count=f->ndirs-base;qsort(f->dirs+base,count,sizeof(*f->dirs),cmp_name);size_t keep=strlen(f->rel);
 for(size_t i=0;i<count&&!rc;++i){char rel[PATH_MAX_];if(join(rel,sizeof(rel),f->rel,f->dirs[base+i])){rc=-1;break;}memcpy(f->rel,rel,strlen(rel)+1);++f->depth;rc=find_in(f);--f->depth;f->rel[keep]=0;}
 for(size_t i=base;i<f->ndirs;++i)memory_free(f->dirs[i]);f->ndirs=base;return rc;
}
int steam_input_find_manifest(const char *root,char *rel,size_t cap){
 if(!root||!*root||!rel||!cap)return fail_errno(EINVAL);rel[0]=0;struct stat st;if(lstat(root,&st))return -1;if(!S_ISDIR(st.st_mode))return fail_errno(ENOTDIR);
 Find *f=memory_calloc(1,sizeof(*f));if(!f)return fail_errno(ENOMEM);f->root=root;f->found=rel;f->cap=cap;
 int rc=find_in(f);{int e=errno;memory_free(f->dirs);memory_free(f);errno=e;}
 if(rc<0){rel[0]=0;return -1;}return rc==1?0:1;
}
/* the entry of dir named like part in any case (an exact match first); 0 found, -1 errno */
typedef struct {const char *want;char exact[256],any[256];} Pick;
static int pick_visit(void *ctx,const char *name){Pick *p=ctx;if(!strcmp(name,p->want)){(void)copy_str(p->exact,sizeof(p->exact),name);return 1;}if(!p->any[0]&&ieq(name,p->want))(void)copy_str(p->any,sizeof(p->any),name);return 0;}
static int resolve(const char *root,const char *manifest_rel,const char *config,char *out,size_t cap){
 char dir[PATH_MAX_];if(join(dir,sizeof(dir),root,manifest_rel))return -1;char *slash=strrchr(dir,'/');if(!slash)return fail_errno(EINVAL);*slash=0;
 if(!config[0]||config[0]=='/'||strchr(config,':'))return fail_errno(EINVAL);
 const char *c=config;int last=0;
 while(!last){const char *e=strchr(c,'/');size_t n=e?(size_t)(e-c):strlen(c);last=!e||!e[1];
  if(!n||(n==1&&c[0]=='.')){c+=n+(e?1:0);if(last&&!n)return fail_errno(EINVAL);continue;}
  if(n==2&&c[0]=='.'&&c[1]=='.')return fail_errno(EINVAL);if(n>=256)return fail_errno(ENAMETOOLONG);
  Pick p;memset(&p,0,sizeof(p));char want[256];memcpy(want,c,n);want[n]=0;p.want=want;
  int rc=list_dir(dir,pick_visit,&p);if(rc<0)return -1;const char *name=p.exact[0]?p.exact:p.any;if(!name[0])return fail_errno(ENOENT);
  char next[PATH_MAX_];struct stat st;if(join(next,sizeof(next),dir,name)||lstat(next,&st))return -1;
  if(last?!S_ISREG(st.st_mode):!S_ISDIR(st.st_mode))return fail_errno(last?EFTYPE:ENOTDIR);
  memcpy(dir,next,strlen(next)+1);c+=n+(e?1:0);}
 return copy_str(out,cap,dir)?fail_errno(ENAMETOOLONG):0;
}
int steam_input_load(const char *root,int policy,SteamInputMap *out){
 if(!out)return STEAM_INPUT_R_BAD;memset(out,0,sizeof(*out));out->status=STEAM_INPUT_R_NONE;int value=0;
 if(policy!=STEAM_INPUT_AUTO&&policy!=STEAM_INPUT_FULL)return STEAM_INPUT_R_NONE;   /* off: no line in the log */
 char rel[PATH_MAX_],config[512],path[PATH_MAX_];char *text=NULL;size_t size=0;int status=STEAM_INPUT_R_BAD;
 int f=root?steam_input_find_manifest(root,rel,sizeof(rel)):fail_errno(EINVAL);
 if(f==1)status=STEAM_INPUT_R_NONE;
 else if(f==0&&!join(path,sizeof(path),root,rel)&&!read_file(path,&text,&size)){
  int c=steam_input_config_path(text,size,config,sizeof(config));memory_free(text);text=NULL;
  if(c==1)status=STEAM_INPUT_R_NONE;
  else if(!c&&!resolve(root,rel,config,path,sizeof(path))&&!read_file(path,&text,&size)){
   if(!steam_input_convert(text,size,policy==STEAM_INPUT_FULL,out))status=out->status;}
 }
 if(status==STEAM_INPUT_R_BAD){value=errno?errno:EINVAL;unsigned lost=out->lost;memset(out,0,sizeof(*out));out->lost=lost;}
 else value=status==STEAM_INPUT_R_MAP?(int)out->count:status==STEAM_INPUT_R_LOST?(int)out->lost:0;
 memory_free(text);out->status=status;diag_emit(DIAG_RUNTIME_STAGE,STAGE_INPUT+status,value);return status;
}
