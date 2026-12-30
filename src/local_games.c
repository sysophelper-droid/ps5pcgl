/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(local): Local games: drive scan, bounded walk, .exe ranking, id registry | Gry lokalne: skan nośników, ograniczony przegląd, ranking .exe, rejestr id */
/* Local games: scan, bounded walk, .exe ranking, id registry (local_games.h, docs/LOCAL_GAMES.md).
 * Heurystyka wyboru programu inspirowana PC5 (bornaradusin/PC5, LGPL-2.1-or-later), napisana od nowa: the rules
 * (Games/ folder on a drive, "-shipping" preferred, small stubs and helper programs demoted) were rewritten from a
 * description of PC5's behaviour; no PC5 code is copied. Nothing here logs names or paths - only counts and errno. */
#include "local_games.h"
#include "local_batch.h"
#include "offline_install.h"
#include "app_paths.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "private_store.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define REG_MAGIC "LCID"
#define REG_VERSION 1u
#define REG_LOCK "local-ids.lock"
#define REG_PROBES 16u
static uint32_t default_hash(const char *key){return storage_name_hash_fold(key);}
static uint32_t (*key_hash)(const char *)=default_hash;
static void (*folder_hook)(const char *)=NULL;
static unsigned readdir_fail_after;   /* test: readdir of the walk fails with EIO after this many entries (0 never) */
static struct dirent *next_entry(DIR *d){
    if(readdir_fail_after&&!--readdir_fail_after){errno=EIO;return NULL;}return readdir(d);}
#ifdef LOCAL_GAMES_TEST
void local_games_set_readdir_fail_for_test(unsigned after){readdir_fail_after=after;}
void local_games_set_hash_for_test(uint32_t (*hash)(const char *)){key_hash=hash?hash:default_hash;}
void local_games_set_folder_hook_for_test(void (*hook)(const char *)){folder_hook=hook;}
#endif
static int cancelled_now(atomic_int *c){return c&&atomic_load(c);}
static uint32_t clamp_count(uint32_t v){return v>99999u?99999u:v;}

/* ---------------- names ---------------- */
static size_t utf8_len(const unsigned char *s,size_t left){
    unsigned char c=s[0];size_t n=c<0x80?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:(c&0xf8)==0xf0?4:0;
    if(!n||n>left)return 0;for(size_t i=1;i<n;++i)if((s[i]&0xc0)!=0x80)return 0;
    if(n==2&&c<0xc2)return 0;if(n==3&&c==0xe0&&s[1]<0xa0)return 0;if(n==3&&c==0xed&&s[1]>=0xa0)return 0;
    if(n==4&&(c>0xf4||(c==0xf0&&s[1]<0x90)||(c==0xf4&&s[1]>=0x90)))return 0;return n;}
void local_games_clean_name(const char *in,char *out,size_t capacity){
    if(!out||!capacity)return;out[0]=0;if(!in)return;
    const unsigned char *s=(const unsigned char *)in;size_t left=strlen(in),at=0,o=0;
    while(at<left){size_t n=utf8_len(s+at,left-at);const char *piece;char one;size_t len;
        if(!n){one='?';piece=&one;len=1;n=1;}else if(n==1&&(s[at]<0x20||s[at]==0x7f)){one=' ';piece=&one;len=1;}else{piece=(const char *)s+at;len=n;}
        if(o+len>=capacity)break;memcpy(out+o,piece,len);o+=len;at+=n;}
    out[o]=0;size_t b=0;while(out[b]==' ')++b;if(b)memmove(out,out+b,o-b+1),o-=b;while(o&&out[o-1]==' ')out[--o]=0;
    if(!out[0]&&capacity>1){out[0]='?';out[1]=0;}
}
int local_games_key(int root_kind,const char *folder,char *out,size_t capacity){
    if(!out||!capacity||!folder)return -1;int n=snprintf(out,capacity,"%s/%s",root_kind==LOCAL_ROOT_DATA?"data":"usb",folder);
    if(n<0||(size_t)n>=capacity||(size_t)n>=LOCAL_KEY_MAX){out[0]=0;return -1;}return 0;}

/* ---------------- registry ---------------- */
static void put32(unsigned char *p,uint32_t v){for(int i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint32_t get32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static const char *reg_key(const LocalRegistry *r,uint32_t i){return r->pool+r->entries[i].offset;}
static int reg_number_used(const LocalRegistry *r,uint32_t n){for(uint32_t i=0;i<r->count;++i)if(r->entries[i].n==n)return 1;return 0;}
static int reg_add(LocalRegistry *r,const char *key,size_t len,uint32_t n){
    if(r->count>=LOCAL_REGISTRY_MAX){errno=ENOSPC;return -1;}
    if(r->count==r->capacity){uint32_t c=r->capacity?r->capacity*2:64;if(c>LOCAL_REGISTRY_MAX)c=LOCAL_REGISTRY_MAX;
        LocalRegistryEntry *e=memory_realloc(r->entries,(size_t)c*sizeof(*e));if(!e){errno=ENOMEM;return -1;}r->entries=e;r->capacity=c;}
    if(r->pool_size+len+1>r->pool_capacity){uint32_t c=r->pool_capacity?r->pool_capacity:4096;while(c<r->pool_size+len+1)c*=2;
        char *p=memory_realloc(r->pool,c);if(!p){errno=ENOMEM;return -1;}r->pool=p;r->pool_capacity=c;}
    memcpy(r->pool+r->pool_size,key,len);r->pool[r->pool_size+len]=0;
    r->entries[r->count++]=(LocalRegistryEntry){n,r->pool_size,(uint16_t)len};r->pool_size+=(uint32_t)len+1;return 0;}
void local_registry_free(LocalRegistry *r){if(!r)return;memory_free(r->entries);memory_free(r->pool);memset(r,0,sizeof(*r));}
static int reg_decode(LocalRegistry *r,const unsigned char *b,size_t size,const char *find,atomic_int *cancel){
    if(size<12||memcmp(b,REG_MAGIC,4)||get32(b+4)!=REG_VERSION)return -1;uint32_t count=get32(b+8);if(count>LOCAL_REGISTRY_MAX)return -1;
    size_t at=12;int found=0;
    for(uint32_t i=0;i<count;++i){
        if(cancelled_now(cancel))return -3;
        if(size-at<6)return -1;uint32_t n=get32(b+at);size_t len=(size_t)b[at+4]|(size_t)b[at+5]<<8;at+=6;
        if(!n||n>GAME_ID_LOCAL_MAX||!len||len>=LOCAL_KEY_MAX||size-at<len||memchr(b+at,0,len))return -1;
        char key[LOCAL_KEY_MAX];memcpy(key,b+at,len);key[len]=0;at+=len;
        size_t k=0;while(k<len){size_t c=utf8_len((const unsigned char *)key+k,len-k);if(!c)return -1;k+=c;}
        if(find){found|=!storage_name_compare_fold(find,key);continue;}
        if(reg_number_used(r,n))return -1;for(uint32_t j=0;j<r->count;++j)if(!storage_name_compare_fold(reg_key(r,j),key))return -1;
        if(reg_add(r,key,len,n))return -2;
    }
    return at==size?found:-1;
}
int local_registry_contains_fd(int fd,const char *key,atomic_int *cancel){
    if(!key||!key[0]){errno=EINVAL;return -1;}
    struct stat st;if(fstat(fd,&st))return -1;
    if(!S_ISREG(st.st_mode)||st.st_size<12||st.st_size>LOCAL_REGISTRY_FILE_MAX){errno=EBADMSG;return -1;}
    size_t size=(size_t)st.st_size,at=0;unsigned char *b=memory_alloc(size);
    if(!b){errno=ENOMEM;return -1;}
    int rc=-1;
    while(at<size&&!cancelled_now(cancel)){
        ssize_t n=read(fd,b+at,size-at>65536u?65536u:size-at);if(n<0&&errno==EINTR)continue;
        if(n<=0)break;at+=(size_t)n;
    }
    if(at==size)rc=reg_decode(NULL,b,size,key,cancel);
    memory_free(b);if(rc<0)errno=cancelled_now(cancel)?ECANCELED:EBADMSG;return rc<0?-1:rc;
}
int local_registry_load(LocalRegistry *r,const char *dir){
    if(!r){errno=EINVAL;return -1;}memset(r,0,sizeof(*r));
    if(!dir){r->ram_only=1;return 0;}
    if(strlen(dir)>=sizeof(r->directory)){errno=EINVAL;return -1;}
    memcpy(r->directory,dir,strlen(dir)+1);
    PrivateStore st;if(private_store_open(&st,dir,REG_LOCK)){int e=errno;r->ram_only=1;diag_emit(DIAG_LOCAL_SCAN,7,e);return 0;}
    unsigned char *b=memory_alloc(LOCAL_REGISTRY_FILE_MAX);if(!b){private_store_close(&st);local_registry_free(r);errno=ENOMEM;return -1;}
    size_t n=0;int rc=private_store_read(&st,LOCAL_REGISTRY_FILE,b,LOCAL_REGISTRY_FILE_MAX,&n),e=errno;
    if(rc==0){int d=reg_decode(r,b,n,NULL,NULL);
        if(d==-2){memory_free(b);private_store_close(&st);local_registry_free(r);errno=ENOMEM;return -1;}
        if(d){memory_free(r->entries);memory_free(r->pool);r->entries=NULL;r->pool=NULL;r->count=r->capacity=r->pool_size=r->pool_capacity=0;rc=-1;e=EBADMSG;}}
    if(rc<0){ /* corrupt or unreadable: keep it as .bad, work on an empty registry */
        r->corrupt=1;char from[STORAGE_PATH_MAX+32],to[STORAGE_PATH_MAX+40];
        snprintf(from,sizeof(from),"%s/" LOCAL_REGISTRY_FILE,dir);snprintf(to,sizeof(to),"%s/" LOCAL_REGISTRY_FILE ".bad",dir);
        if(rename(from,to))r->ram_only=1;
        diag_emit(DIAG_LOCAL_SCAN,7,e?e:EBADMSG);}
    memory_free(b);private_store_close(&st);return 0;
}
/* Read-only copy of the numbers (docs/GAME_DATA_CLEANUP.md): no rename of a damaged file, no write. */
int local_registry_numbers(const char *dir,uint32_t *ids,unsigned capacity,unsigned *count){
    if(!dir||!count||(capacity&&!ids)){errno=EINVAL;return -1;}*count=0;
    PrivateStore st;if(private_store_open(&st,dir,REG_LOCK))return -1;
    unsigned char *b=memory_alloc(LOCAL_REGISTRY_FILE_MAX);if(!b){private_store_close(&st);errno=ENOMEM;return -1;}
    size_t n=0;int rc=private_store_read(&st,LOCAL_REGISTRY_FILE,b,LOCAL_REGISTRY_FILE_MAX,&n),e=errno;private_store_close(&st);
    if(rc){memory_free(b);if(rc>0)return 1;errno=e?e:EIO;return -1;}
    LocalRegistry r;memset(&r,0,sizeof(r));r.ram_only=1;int d=reg_decode(&r,b,n,NULL,NULL);memory_free(b);
    if(d){local_registry_free(&r);errno=d==-2?ENOMEM:EBADMSG;return -1;}
    if(r.count>capacity){local_registry_free(&r);errno=ENOSPC;return -1;}
    for(uint32_t i=0;i<r.count;++i)ids[i]=r.entries[i].n;
    *count=r.count;local_registry_free(&r);return 0;
}
int local_registry_save(LocalRegistry *r){
    if(!r){errno=EINVAL;return -1;}if(!r->dirty||r->ram_only||!r->directory[0])return 0;
    size_t size=12;for(uint32_t i=0;i<r->count;++i)size+=6u+r->entries[i].length;
    unsigned char *b=memory_alloc(size);if(!b){errno=ENOMEM;diag_emit(DIAG_LOCAL_SCAN,8,ENOMEM);return -1;}
    memcpy(b,REG_MAGIC,4);put32(b+4,REG_VERSION);put32(b+8,r->count);size_t at=12;
    for(uint32_t i=0;i<r->count;++i){const LocalRegistryEntry *e=&r->entries[i];put32(b+at,e->n);b[at+4]=(unsigned char)e->length;b[at+5]=(unsigned char)(e->length>>8);
        memcpy(b+at+6,reg_key(r,i),e->length);at+=6u+e->length;}
    PrivateStore st;int rc=-1,e=0;
    if(!private_store_open(&st,r->directory,REG_LOCK)){rc=private_store_write(&st,LOCAL_REGISTRY_FILE,b,size);e=errno;private_store_close(&st);}else e=errno;
    memory_free(b);if(rc){diag_emit(DIAG_LOCAL_SCAN,8,e);errno=e;return -1;}r->dirty=0;return 0;
}
int local_registry_rekey(LocalRegistry *r,const char *old_key,const char *new_key){
    size_t len=new_key?strlen(new_key):0;if(!r||!old_key||!len||len>=LOCAL_KEY_MAX){errno=EINVAL;return -1;}
    int from=-1,to=-1;for(uint32_t i=0;i<r->count;++i){if(!storage_name_compare_fold(reg_key(r,i),old_key))from=(int)i;if(!storage_name_compare_fold(reg_key(r,i),new_key))to=(int)i;}
    if(from<0){errno=ENOENT;return -1;}if(from==to&&!strcmp(reg_key(r,(uint32_t)from),new_key))return 0;
    /* New keys go to the end of the pool (the save writes every key afresh, so the old bytes are dropped there). */
    char retired[32];uint32_t need=(uint32_t)len+1+(to>=0&&to!=from?(uint32_t)sizeof(retired):0u);
    if(r->pool_size+need>r->pool_capacity){uint32_t c=r->pool_capacity?r->pool_capacity:4096;while(c<r->pool_size+need)c*=2;
        char *p=memory_realloc(r->pool,c);if(!p){errno=ENOMEM;return -1;}r->pool=p;r->pool_capacity=c;}
    if(to>=0&&to!=from){int n=snprintf(retired,sizeof(retired),"retired/%u",(unsigned)r->entries[to].n);
        memcpy(r->pool+r->pool_size,retired,(size_t)n+1);r->entries[to].offset=r->pool_size;r->entries[to].length=(uint16_t)n;r->pool_size+=(uint32_t)n+1;}
    memcpy(r->pool+r->pool_size,new_key,len+1);r->entries[from].offset=r->pool_size;r->entries[from].length=(uint16_t)len;r->pool_size+=(uint32_t)len+1;
    r->dirty=1;return 0;
}
static uint32_t number_of(uint32_t h){h&=GAME_ID_LOCAL_MAX;return h?h:1;}
int local_registry_assign(LocalRegistry *r,const char *key,uint32_t *number,int *collided){
    if(collided)*collided=0;size_t len=key?strlen(key):0;
    if(!r||!number||!len||len>=LOCAL_KEY_MAX){errno=EINVAL;return -1;}
    for(uint32_t i=0;i<r->count;++i)if(!storage_name_compare_fold(reg_key(r,i),key)){*number=r->entries[i].n;return 0;}
    if(r->count>=LOCAL_REGISTRY_MAX){errno=ENOSPC;return -1;}
    uint32_t n=number_of(key_hash(key));
    if(reg_number_used(r,n)){if(collided)*collided=1;char probe[LOCAL_KEY_MAX+8];int found=0;
        for(unsigned k=1;k<=REG_PROBES&&!found;++k){snprintf(probe,sizeof(probe),"%s#%u",key,k);n=number_of(key_hash(probe));found=!reg_number_used(r,n);}
        while(!found){n=n>=GAME_ID_LOCAL_MAX?1:n+1;found=!reg_number_used(r,n);}}
    if(reg_add(r,key,len,n))return -1;r->dirty=1;*number=n;return 0;
}

/* ---------------- walk ---------------- */
typedef struct {char abs[STORAGE_PATH_MAX];size_t root_len;LocalVisit visit;void *ctx;atomic_int *cancelled;uint32_t entries;int truncated,stopped;} Walk;
static int walk_dir(Walk *w,size_t len,unsigned depth){
    if(cancelled_now(w->cancelled)){errno=ECANCELED;return -1;}
    DIR *d=opendir(w->abs);if(!d){if(!depth)return -1;return 0;} /* a subfolder vanished or unreadable: skipped */
    struct dirent *e;int rc=0;
    for(;;){errno=0;e=next_entry(d);
        /* End of the listing or a read error (drive pulled mid-walk): a cut listing gives neither a size nor a "no program"
         * verdict - the folder fails this scan (scan_root skips it) instead of being published with partial facts. */
        if(!e){if(errno)rc=-1;break;}
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
        if(++w->entries>LOCAL_WALK_ENTRIES_MAX){w->truncated=1;break;}
        size_t n=strlen(e->d_name);if(len+1+n>=sizeof(w->abs)||(len-w->root_len)+1+n>=PE_PATH_MAX){w->truncated=1;continue;}
        w->abs[len]='/';memcpy(w->abs+len+1,e->d_name,n+1);
        struct stat st;if(lstat(w->abs,&st)){w->abs[len]=0;continue;}
        if(S_ISDIR(st.st_mode)){
            if(depth>=LOCAL_DEPTH_MAX)w->truncated=1;
            else if(walk_dir(w,len+1+n,depth+1)){rc=-1;w->abs[len]=0;break;}
        }else if(S_ISREG(st.st_mode)&&w->visit){
            if(w->visit(w->ctx,w->abs+w->root_len+1,depth,(uint64_t)st.st_size)){w->stopped=1;rc=-1;errno=EINTR;w->abs[len]=0;break;}
        }
        w->abs[len]=0;
        if(cancelled_now(w->cancelled)){errno=ECANCELED;rc=-1;break;}
    }
    int e2=errno;closedir(d);errno=e2;return rc;
}
int local_games_walk(const char *dir,LocalVisit visit,void *ctx,atomic_int *cancelled){
    if(!dir){errno=EINVAL;return -1;}
    Walk *w=memory_calloc(1,sizeof(*w));if(!w){errno=ENOMEM;return -1;}
    size_t n=strlen(dir);while(n>1&&dir[n-1]=='/')--n;
    if(!n||n>=sizeof(w->abs)){memory_free(w);errno=ENAMETOOLONG;return -1;}
    memcpy(w->abs,dir,n);w->abs[n]=0;w->root_len=n;w->visit=visit;w->ctx=ctx;w->cancelled=cancelled;
    struct stat st;int rc;
    if(lstat(w->abs,&st))rc=-1;else if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;rc=-1;}
    else{rc=walk_dir(w,n,0);if(!rc)rc=w->truncated?1:0;}
    int e=errno;memory_free(w);errno=e;return rc;
}

int local_games_read_appid(const char *dir,uint32_t *appid){
    if(appid)*appid=0;if(!dir||!appid)return 1;char path[STORAGE_PATH_MAX+24];
    if(snprintf(path,sizeof(path),"%s/" LOCAL_APPID_FILE,dir)>=(int)sizeof(path))return 1;
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return 1;struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||(uint64_t)st.st_size>LOCAL_APPID_FILE_MAX){close(fd);return 1;}
    char b[LOCAL_APPID_FILE_MAX+1];size_t n=0;
    while(n<(size_t)st.st_size){ssize_t r=read(fd,b+n,(size_t)st.st_size-n);if(r<0&&errno==EINTR)continue;if(r<=0)break;n+=(size_t)r;}
    close(fd);b[n]=0;size_t a=0;
    if(n>=3&&(unsigned char)b[0]==0xef&&(unsigned char)b[1]==0xbb&&(unsigned char)b[2]==0xbf)a=3;
    while(a<n&&(b[a]==' '||b[a]=='\t'||b[a]=='\r'||b[a]=='\n'))++a;
    while(n>a&&(b[n-1]==' '||b[n-1]=='\t'||b[n-1]=='\r'||b[n-1]=='\n'))--n;
    if(n==a||n-a>9)return 1;uint32_t v=0;for(size_t i=a;i<n;++i){if(b[i]<'0'||b[i]>'9')return 1;v=v*10u+(uint32_t)(b[i]-'0');}
    if(!v||v>GAME_ID_LOCAL_MAX)return 1;*appid=v;return 0;
}

/* ---------------- ranking ---------------- */
typedef struct {char path[PE_PATH_MAX];unsigned depth;uint64_t size;int score,rejected,unsupported;uint8_t arch;} Candidate;
typedef struct {Candidate *c;uint32_t count;uint64_t size;uint32_t exe_dropped,batches;char batch[PE_PATH_MAX];} Collect;
static int ends_exe(const char *s){size_t n=strlen(s);return n>4&&s[n-4]=='.'&&(s[n-3]|32)=='e'&&(s[n-2]|32)=='x'&&(s[n-1]|32)=='e';}
static int collect_visit(void *ctx,const char *rel,unsigned depth,uint64_t size){
    Collect *c=ctx;c->size+=size;
    if(local_batch_name(rel)&&strlen(rel)<sizeof(c->batch)){++c->batches;if(c->batches==1)strcpy(c->batch,rel);}
    if(ends_exe(rel)){if(c->count>=LOCAL_EXE_MAX){++c->exe_dropped;return 0;}
        Candidate *k=&c->c[c->count++];memset(k,0,sizeof(*k));snprintf(k->path,sizeof(k->path),"%s",rel);k->depth=depth;k->size=size;}
    return 0;}
static void normalized(const char *in,size_t n,char *out,size_t cap){size_t o=0;
    for(size_t i=0;i<n&&o+1<cap;++i){char ch=in[i];if(ch>='A'&&ch<='Z')ch=(char)(ch+32);if((ch>='a'&&ch<='z')||(ch>='0'&&ch<='9'))out[o++]=ch;}out[o]=0;}
static int contains_ci(const char *hay,const char *needle){size_t n=strlen(needle);
    for(;*hay;++hay){size_t i=0;while(i<n&&hay[i]&&(hay[i]|32)==(needle[i]|32))++i;if(i==n)return 1;}return 0;}
static int floor_log2(uint64_t v){int r=0;while(v>1){v>>=1;++r;}return r;}
int local_games_start_role(const char *rel){
    if(!ends_exe(rel))return -1;
    int role=pe_classify_path(rel);return role==PE_ROLE_GAME||role==PE_ROLE_LAUNCHER?role:-1;
}
static int prescore(const Candidate *k,const char *folder){
    int role=local_games_start_role(k->path);if(role<0)return -1000;
    int s=role==PE_ROLE_LAUNCHER?-40:0;const char *base=strrchr(k->path,'/');base=base?base+1:k->path;
    if(contains_ci(base,"-shipping"))s+=60;
    char a[PE_PATH_MAX],b[LOCAL_KEY_MAX];normalized(base,strlen(base)-4,a,sizeof(a));normalized(folder,strlen(folder),b,sizeof(b));
    if(a[0]&&b[0]){if(!strcmp(a,b))s+=40;else if(strstr(a,b)||strstr(b,a))s+=20;}
    s-=5*(int)k->depth;
    if(k->size>1024u*1024u)s+=6*floor_log2(k->size/(1024u*1024u));else s-=20;
    return s;}
static int better(const Candidate *a,const Candidate *b){ /* 1 when a ranks before b */
    if(a->score!=b->score)return a->score>b->score;if(a->depth!=b->depth)return a->depth<b->depth;
    if(a->size!=b->size)return a->size>b->size;return strcmp(a->path,b->path)<0;}
int local_games_inspect(const char *dir,const char *folder,atomic_int *cancelled,LocalGame *out,LocalScanStats *st){
    if(!dir||!folder||!out){errno=EINVAL;return -1;}
    memset(out,0,sizeof(*out));size_t dl=strlen(dir);if(dl>=sizeof(out->dir)){errno=ENAMETOOLONG;return -1;}
    Collect c={0};c.c=memory_alloc(LOCAL_EXE_MAX*sizeof(*c.c));if(!c.c){errno=ENOMEM;return -1;}
    int rc=local_games_walk(dir,collect_visit,&c,cancelled);
    if(rc<0){int e=errno;memory_free(c.c);errno=e;return -1;}
    memcpy(out->dir,dir,dl+1);local_games_clean_name(folder,out->name,sizeof(out->name));memcpy(out->folder,out->name,sizeof(out->folder));
    (void)local_games_read_appid(dir,&out->file_appid);
    out->size_bytes=c.size;out->size_complete=rc==0;
    if(st){if(rc==1)++st->limit_entries;if(c.exe_dropped)++st->limit_exe;}
    for(uint32_t i=0;i<c.count;++i){c.c[i].score=prescore(&c.c[i],folder);c.c[i].rejected=c.c[i].score<=-1000;}
    /* order by pre-score (selection sort over <= 64) */
    for(uint32_t i=0;i<c.count;++i){uint32_t best=i;for(uint32_t j=i+1;j<c.count;++j)if(better(&c.c[j],&c.c[best]))best=j;
        if(best!=i){Candidate t=c.c[i];c.c[i]=c.c[best];c.c[best]=t;}}
    int best=-1,unsupported_score=-100000;unsigned parsed=0;
    PeImage *img=memory_alloc(sizeof(*img));if(!img){memory_free(c.c);errno=ENOMEM;return -1;}
    char path[STORAGE_PATH_MAX];
    for(uint32_t i=0;i<c.count&&parsed<LOCAL_PE_PARSE_MAX;++i){Candidate *k=&c.c[i];if(k->rejected)continue;++parsed;
        if(cancelled_now(cancelled)){memory_free(img);memory_free(c.c);errno=ECANCELED;return -1;}
        int pre=k->score;k->rejected=1;
        if(snprintf(path,sizeof(path),"%s/%s",dir,k->path)>=(int)sizeof(path))continue;
        PeReader rd;if(pe_reader_file(&rd,path))continue;int p=pe_parse(&rd,img);pe_reader_close(&rd);
        if(p||img->is_dll||(img->arch!=32&&img->arch!=64))continue;
        if(img->import_flags&(PE_IMPORT_ANTICHEAT|PE_IMPORT_UBISOFT)){if(pre>unsupported_score)unsupported_score=pre;continue;}
        k->rejected=0;k->arch=img->arch;if(img->subsystem==PE_SUBSYSTEM_CONSOLE)k->score-=30;if(img->arch==64)k->score+=10;
        if(best<0||better(k,&c.c[best]))best=(int)i;
    }
    memory_free(img);
    if(best>=0){Candidate *k=&c.c[best];memcpy(out->exe,k->path,strlen(k->path)+1);out->arch=k->arch;
        int pre=prescore(k,folder);if(unsupported_score>pre)out->problem=LOCAL_PROBLEM_UNSUPPORTED;}
    else if(c.batches==1)strcpy(out->exe,c.batch);
    else out->problem=unsupported_score>-100000?LOCAL_PROBLEM_UNSUPPORTED:LOCAL_PROBLEM_NO_EXE;
    memory_free(c.c);return 0;
}

/* ---------------- scan ---------------- */
int local_games_skip_folder(const char *n){
    static const char *const own[]={"$RECYCLE.BIN","System Volume Information","ps5pcgamelauncher","ps5steam"};
    if(n[0]=='.')return 1;for(size_t i=0;i<sizeof(own)/sizeof(own[0]);++i)if(!storage_name_compare_fold(n,own[i]))return 1;return 0;}
static int name_cmp(const void *a,const void *b){return strcmp(*(char *const *)a,*(char *const *)b);}
static int id_cmp(const void *a,const void *b){uint32_t x=((const LocalGame *)a)->id,y=((const LocalGame *)b)->id;return x<y?-1:x>y;}
typedef struct {char *names;char **list;size_t *offsets;uint32_t count;} Names;
static void names_free(Names *n){memory_free(n->names);memory_free(n->list);memory_free(n->offsets);memset(n,0,sizeof(*n));}
/* Reads up to LOCAL_ROOT_ENTRIES_MAX names of dir, sorted bytewise. 0 or -1 errno. */
static int read_names(const char *dir,Names *out,uint32_t *dropped){
    memset(out,0,sizeof(*out));DIR *d=opendir(dir);if(!d)return -1;
    size_t cap=64u*1024u,used=0;out->names=memory_alloc(cap);out->list=memory_alloc(LOCAL_ROOT_ENTRIES_MAX*sizeof(char *));
    out->offsets=memory_alloc(LOCAL_ROOT_ENTRIES_MAX*sizeof(size_t));
    if(!out->names||!out->list||!out->offsets){closedir(d);names_free(out);errno=ENOMEM;return -1;}
    struct dirent *e;   /* offsets while the buffer may still move, pointers once it is complete */
    while((e=readdir(d))){if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
        if(out->count>=LOCAL_ROOT_ENTRIES_MAX){if(dropped)++*dropped;continue;}
        size_t n=strlen(e->d_name)+1;if(used+n>cap){size_t c2=cap*2;char *p=memory_realloc(out->names,c2);if(!p){closedir(d);names_free(out);errno=ENOMEM;return -1;}out->names=p;cap=c2;}
        memcpy(out->names+used,e->d_name,n);out->offsets[out->count++]=used;used+=n;}
    closedir(d);for(uint32_t i=0;i<out->count;++i)out->list[i]=out->names+out->offsets[i];
    qsort(out->list,out->count,sizeof(char *),name_cmp);return 0;}
/* <mount>/<Games, any case>: 0 found, -1 errno ENOENT. */
static int find_games_dir(const char *mount,char *out,size_t cap){
    DIR *d=opendir(mount);if(!d)return -1;struct dirent *e;int found=0;char best[256]="";
    while((e=readdir(d))){if(storage_name_compare_fold(e->d_name,LOCAL_GAMES_DIR))continue;
        if(!found||strcmp(e->d_name,best)<0){snprintf(best,sizeof(best),"%s",e->d_name);found=1;}}
    closedir(d);if(!found){errno=ENOENT;return -1;}
    if(snprintf(out,cap,"%s/%s",mount,best)>=(int)cap){errno=ENAMETOOLONG;return -1;}
    struct stat st;if(lstat(out,&st))return -1;if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}return 0;}
typedef struct {LocalGame *games;uint32_t count;char (*keys)[LOCAL_KEY_MAX];} Acc;
static int read_offline_marker(const char *path,char name[LOCAL_NAME_MAX+1]){
    int fd=local_game_open(path,OFFLINE_MARKER,0);if(fd<0)return 0;
    char b[sizeof(OFFLINE_MARKER_MAGIC)+INNO_TEXT_MAX];ssize_t n=read(fd,b,sizeof(b));close(fd);
    size_t magic=sizeof(OFFLINE_MARKER_MAGIC)-1;
    if(n<(ssize_t)magic||(size_t)n>=sizeof(b)||memcmp(b,OFFLINE_MARKER_MAGIC,magic)||memchr(b+magic,0,(size_t)n-magic))return 0;
    b[n]=0;name[0]=0;if((size_t)n>magic)local_games_clean_name(b+magic,name,LOCAL_NAME_MAX+1);return 1;
}
static int scan_root(const char *root,int kind,uint32_t target_id,int managed,LocalRegistry *reg,atomic_int *cancelled,Acc *acc,LocalScanStats *st){
    Names names;uint32_t dropped=0;if(read_names(root,&names,&dropped)){int e=errno;if(e==ENOMEM)return -1;++st->roots_absent;diag_emit(DIAG_LOCAL_SCAN,3,e);return 0;}
    ++st->roots_scanned;st->limit_entries+=dropped?1:0;
    char path[STORAGE_PATH_MAX],key[LOCAL_KEY_MAX],title[LOCAL_NAME_MAX+1];int rc=0;
    for(uint32_t i=0;i<names.count;++i){const char *n=names.list[i];
        if(cancelled_now(cancelled)){errno=ECANCELED;rc=-1;break;}
        if(local_games_skip_folder(n))continue;
        if(snprintf(path,sizeof(path),"%s/%s",root,n)>=(int)sizeof(path)){++st->invalid_names;continue;}
        struct stat s;if(lstat(path,&s))continue;
        if(S_ISLNK(s.st_mode)){++st->skipped_symlinks;continue;}if(!S_ISDIR(s.st_mode))continue;
        if(storage_name_component_check(n,strlen(n))!=STORAGE_NAME_OK||local_games_key(kind,n,key,sizeof(key))){++st->invalid_names;continue;}
        title[0]=0;
        int marked=read_offline_marker(path,title);
        if(managed){
            if(!marked)continue;
            /* Slot-independent like "usb/<folder>": a drive in another port (usb0 -> usb1) keeps its games' IDs. */
            int len=snprintf(key,sizeof(key),"%s/%s",kind==LOCAL_ROOT_DATA?"offline-data":"offline-usb",n);
            if(len<0||(size_t)len>=sizeof(key)){++st->invalid_names;continue;}
        }
        ++st->folders;int dup=0;
        for(uint32_t k=0;k<acc->count&&!dup;++k)dup=!storage_name_compare_fold(acc->keys[k],key);
        if(dup){++st->duplicates;continue;}
        if(acc->count>=LOCAL_GAMES_MAX){++st->limit_games;continue;}
        if(folder_hook)folder_hook(path);
        LocalGame *g=&acc->games[acc->count];
        if(local_games_inspect(path,title[0]?title:n,cancelled,g,st)){if(errno==ECANCELED||errno==ENOMEM){rc=-1;break;}continue;}
        uint32_t number;int collided=0;
        if(local_registry_assign(reg,key,&number,&collided)){if(errno==ENOSPC){++st->registry_full;continue;}rc=-1;break;}
        st->collisions+=collided?1:0;
        g->id=GAME_ID(PROVIDER_LOCAL,number);g->target_id=target_id;g->root_kind=(uint8_t)kind;g->dev=(uint64_t)s.st_dev;
        memcpy(g->key,key,strlen(key)+1);
        st->no_exe+=g->problem==LOCAL_PROBLEM_NO_EXE;st->unsupported+=g->problem==LOCAL_PROBLEM_UNSUPPORTED;
        memcpy(acc->keys[acc->count],key,strlen(key)+1);++acc->count;
    }
    int e=errno;names_free(&names);errno=e;return rc;
}
int local_games_scan(const StorageTargetList *targets,const char *local_dir,LocalRegistry *reg,atomic_int *cancelled,LocalGameTable *out){
    if(!out||!reg){errno=EINVAL;return -1;}memset(out,0,sizeof(*out));
    LocalScanStats st;memset(&st,0,sizeof(st));uint32_t before=reg->count;
    Acc acc={0};acc.games=memory_alloc(LOCAL_GAMES_MAX*sizeof(*acc.games));acc.keys=memory_alloc(LOCAL_GAMES_MAX*sizeof(*acc.keys));
    if(!acc.games||!acc.keys){memory_free(acc.games);memory_free(acc.keys);errno=ENOMEM;return -1;}
    int rc=0;
    if(local_dir&&local_dir[0])rc=scan_root(local_dir,LOCAL_ROOT_DATA,STORAGE_ID_INTERNAL,0,reg,cancelled,&acc,&st);
    for(uint32_t t=0;!rc&&targets&&t<targets->count&&t<STORAGE_TARGET_MAX;++t){const StorageTarget *x=&targets->targets[t];
        if(!storage_target_listable(x))continue;
        char games[STORAGE_PATH_MAX];struct stat gs;int n=snprintf(games,sizeof(games),"%s/" APP_PATHS_NAME "/games",x->mount);
        if(n>0&&(size_t)n<sizeof(games)&&!lstat(games,&gs)&&S_ISDIR(gs.st_mode))
            rc=scan_root(games,x->kind==STORAGE_KIND_INTERNAL?LOCAL_ROOT_DATA:LOCAL_ROOT_USB,x->id,1,reg,cancelled,&acc,&st);
        if(rc||!storage_kind_drive(x->kind))continue;
        if(find_games_dir(x->mount,games,sizeof(games))){++st.roots_absent;diag_emit(DIAG_LOCAL_SCAN,3,errno);continue;}
        rc=scan_root(games,LOCAL_ROOT_USB,x->id,0,reg,cancelled,&acc,&st);}
    int e=errno;memory_free(acc.keys);
    if(rc){memory_free(acc.games);if(e==ECANCELED)diag_emit(DIAG_LOCAL_SCAN,13,0);errno=e;return -1;}
    st.games=acc.count;st.registry_new=reg->count-before;
    if(reg->dirty)(void)local_registry_save(reg);
    qsort(acc.games,acc.count,sizeof(*acc.games),id_cmp);
    if(!acc.count){memory_free(acc.games);acc.games=NULL;}
    out->games=acc.games;out->count=acc.count;out->stats=st;
    if(st.limit_games)diag_emit(DIAG_LOCAL_SCAN,4,(int)clamp_count(st.limit_games));
    if(st.limit_entries)diag_emit(DIAG_LOCAL_SCAN,5,(int)clamp_count(st.limit_entries));
    if(st.duplicates)diag_emit(DIAG_LOCAL_SCAN,6,(int)clamp_count(st.duplicates));
    if(st.registry_full)diag_emit(DIAG_LOCAL_SCAN,9,(int)clamp_count(st.registry_full));
    if(st.no_exe)diag_emit(DIAG_LOCAL_SCAN,10,(int)clamp_count(st.no_exe));
    if(st.invalid_names+st.skipped_symlinks)diag_emit(DIAG_LOCAL_SCAN,11,(int)clamp_count(st.invalid_names+st.skipped_symlinks));
    diag_emit(DIAG_LOCAL_SCAN,2,(int)acc.count);
    return 0;
}
void local_games_table_free(LocalGameTable *t){if(!t)return;memory_free(t->games);memset(t,0,sizeof(*t));}
const LocalGame *local_games_find(const LocalGameTable *t,uint32_t id){
    if(!t||!t->games)return NULL;uint32_t lo=0,hi=t->count;
    while(lo<hi){uint32_t m=lo+(hi-lo)/2;if(t->games[m].id<id)lo=m+1;else hi=m;}
    return lo<t->count&&t->games[lo].id==id?&t->games[lo]:NULL;}
int local_games_to_apps(const LocalGameTable *t,ContractApp **apps,uint32_t *count){
    if(!t||!apps||!count){errno=EINVAL;return -1;}*apps=NULL;*count=0;if(!t->count)return 0;
    ContractApp *a=memory_calloc(t->count,sizeof(*a));if(!a){errno=ENOMEM;return -1;}
    for(uint32_t i=0;i<t->count;++i){a[i].appid=t->games[i].id;a[i].app_type=0;a[i].has_playtime=0;
        snprintf(a[i].name,sizeof(a[i].name),"%s",t->games[i].name);snprintf(a[i].source_type,sizeof(a[i].source_type),"game");}
    *apps=a;*count=t->count;return 0;
}
