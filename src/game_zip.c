/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(install): Local ZIP game recognition, path checks and staged extraction | Wykrywanie gier w ZIP, kontrola ścieżek i rozpakowanie do katalogu tymczasowego */
#include "game_zip.h"
#include "app_paths.h"
#include "local_batch.h"
#include "local_games.h"
#include "memory_budget.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define ZIP_GAME_BYTES (UINT64_C(512)<<30)
#define ZIP_GAME_RATIO 500u

static InnoResult result(int rc){
    switch(rc){
    case 0:return INNO_OK;
    case RELEASE_FETCH_E_MEMORY:return INNO_MEMORY;
    case RELEASE_FETCH_E_CANCELLED:return INNO_CANCELLED;
    case RELEASE_FETCH_E_IO:return INNO_IO;
    case RELEASE_FETCH_E_SPACE:return INNO_SPACE;
    case RELEASE_FETCH_E_LIMIT:return OFFLINE_ZIP_LIMIT;
    case RELEASE_FETCH_E_DIGEST:return OFFLINE_ZIP_CRC;
    case RELEASE_FETCH_E_PATH:return OFFLINE_ZIP_PATH;
    case ZIP_ENCRYPTED:return INNO_ENCRYPTED;
    case ZIP_METHOD:return OFFLINE_ZIP_METHOD;
    case ZIP_SPLIT:return OFFLINE_ZIP_SPLIT;
    default:return OFFLINE_ZIP_INVALID;
    }
}

/* Sort by components, so even implicit parents are adjacent (a, a/b, a.txt).
 * Count shared parents and reject two spellings of any one component. */
static int compare(const ZipEntry *a,const ZipEntry *b,unsigned *shared,int *conflict){
    const char *x=a->name,*y=b->name;
    for(;;){
        size_t n=strcspn(x,"/"),m=strcspn(y,"/");
        if(n!=m||memcmp(x,y,n)){
            char l[RELEASE_ZIP_NAME_MAX+1],r[RELEASE_ZIP_NAME_MAX+1];
            memcpy(l,x,n);l[n]=0;memcpy(r,y,m);r[m]=0;
            int order=storage_name_compare_fold(l,r);
            if(order)return order;
            if(conflict)*conflict=1;
        }
        x+=n;y+=m;if(*x)++x;if(*y)++y;
        if(!*x||!*y){
            if(conflict&&((!*x&&!*y)||(!*x&&!a->dir)||(!*y&&!b->dir)))*conflict=1;
            if(shared&&!*x&&a->dir)++*shared;
            return (*x!=0)-(*y!=0);
        }
        if(shared)++*shared;
    }
}
static int path_order(const void *a,const void *b){
    return compare(*(const ZipEntry *const *)a,*(const ZipEntry *const *)b,NULL,NULL);
}
static unsigned levels(const char *p){
    unsigned n=0;for(;*p;++p)n+=*p=='/';return n;
}
static int excluded(const char *p){
    static const char *const names[]={"mods","mod","saves","save","savegames","__MACOSX","drive_c"};
    while(*p){
        size_t n=strcspn(p,"/");
        for(unsigned i=0;i<sizeof(names)/sizeof(*names);++i)
            if(n==strlen(names[i])&&!strncasecmp(p,names[i],n))return 1;
        p+=n;if(*p)++p;
    }
    return 0;
}
static int release_file(const char *p){
    const char *base=strrchr(p,'/');base=base?base+1:p;
    return !strncasecmp(p,APP_PATHS_TITLE_ID "/",sizeof(APP_PATHS_TITLE_ID))||
           !strncasecmp(p,"ps5pcgl/runtime/",16)||!strncasecmp(p,"ps5steam/runtime/",17)||
           !strncasecmp(p,APP_PATHS_NAME "/runtime/",sizeof(APP_PATHS_NAME "/runtime/")-1)||
           !strcasecmp(base,"eboot.bin")||!strcasecmp(base,"ps5pcgl-runtime.json")||!strcasecmp(base,"ps5steam-runtime.json");
}
/* The Finder adds a second tree of resource forks and its view files: neither the game's nor a reason to keep the outer
 * folder (PS5 2026-12-30: "Game/Game/..." beside "__MACOSX"). Left out of the plan, the sizes and the extraction. */
static int finder_file(const char *p){
    const char *base=strrchr(p,'/');base=base?base+1:p;
    return !strncmp(p,"__MACOSX/",9)||!strcmp(base,".DS_Store");
}
static void drop_finder_files(ReleaseZip *z){
    unsigned kept=0;
    for(unsigned i=0;i<z->count;++i){
        if(finder_file(z->list[i].name)){z->total-=z->list[i].usize;continue;}
        z->list[kept++]=z->list[i];
    }
    z->count=kept;
}
static InnoResult inspect(GameZip *g,InnoResult status,atomic_int *cancel){
    ReleaseZip *z=&g->zip;
    if(!status)drop_finder_files(z);
    if(!z->count)return status?status:OFFLINE_ZIP_NOT_GAME;
    const char *first=z->list[0].name,*slash=strchr(first,'/');
    unsigned strip=slash?(unsigned)(slash-first)+1:0;
    for(unsigned i=0;i<z->count;++i){
        ZipEntry *e=&z->list[i];
        if(release_file(e->name))return OFFLINE_ZIP_NOT_GAME;
        if(strip&&strncmp(first,e->name,strip))strip=0;
    }
    unsigned exe=0,batch=0;
    for(unsigned i=0;i<z->count;++i){
        const ZipEntry *e=&z->list[i];const char *p=e->name+strip;
        if(e->dir||!e->usize||strlen(p)+1>=PE_PATH_MAX||levels(p)>LOCAL_DEPTH_MAX||excluded(e->name))continue;
        const char *base=strrchr(p,'/');base=base?base+1:p;
        if(!strncasecmp(base,"setup_",6)||!strncasecmp(base,"modmanager",10))continue;
        if(local_games_start_role(p)>=0&&(!strip||strlen(e->name)>=PE_PATH_MAX||local_games_start_role(e->name)>=0))++exe;
        if(local_batch_name(p)&&strncasecmp(base,"install.",8)&&strncasecmp(base,"uninstall.",10)&&
           strncasecmp(base,"setup.",6)&&strncasecmp(base,"update.",7))++batch;
    }
    if(!exe&&batch!=1)return OFFLINE_ZIP_NOT_GAME;
    if(status)return status;
    /* Over the whole archive: one zero-filled file of a real game packs about 1000:1 (output is bounded by the declared sizes). */
    if(z->total/ZIP_GAME_RATIO>=g->row.packed)return OFFLINE_ZIP_LIMIT;
    g->strip=strip;
    const ZipEntry **sorted=memory_alloc(z->count*sizeof(*sorted));if(!sorted)return INNO_MEMORY;
    for(unsigned i=0;i<z->count;++i){
        const ZipEntry *e=&z->list[i];char name[RELEASE_ZIP_NAME_MAX+1];
        size_t n=e->name_len-e->dir;
        if(n>RELEASE_ZIP_NAME_MAX){status=OFFLINE_ZIP_LIMIT;break;}
        memcpy(name,e->name,n);name[n]=0;
        if(storage_relative_path_check(name)){status=OFFLINE_ZIP_PATH;break;}
        const char *p=name+(n<strip?0:strip);
        if(!strncasecmp(p,OFFLINE_MARKER,strlen(OFFLINE_MARKER))||!strncasecmp(p,".ps5steam",9)){
            status=OFFLINE_ZIP_PATH;break;
        }
        if(levels(p)>=INNO_PATH_DEPTH_MAX){status=OFFLINE_ZIP_LIMIT;break;}
        sorted[i]=e;
    }
    if(!status){
        /* Keep the main list in physical order for streaming from USB. */
        qsort(sorted,z->count,sizeof(*sorted),path_order);
        for(unsigned i=0;i<z->count;++i){
            if(cancel&&atomic_load(cancel)){status=INNO_CANCELLED;break;}
            unsigned shared=0;int conflict=0;
            if(i)compare(sorted[i-1],sorted[i],&shared,&conflict);
            if(conflict){status=OFFLINE_ZIP_PATH;break;}
            g->row.dirs+=levels(sorted[i]->name)-shared;
            g->row.files+=!sorted[i]->dir;
        }
    }
    memory_free(sorted);
    if(!status){
        if(strip)--g->row.dirs;
        g->row.bytes=z->total;g->row.sized=1;
    }
    return status;
}
InnoResult game_zip_open(GameZip *g,int dir,const char *leaf,const OfflineSource *s,atomic_int *cancel){
    memset(g,0,sizeof(*g));g->zip.fd=-1;g->row.packed=s->size;
    size_t len=strlen(leaf);
    if(len<=4||len>=STORAGE_PATH_MAX||strcasecmp(leaf+len-4,".zip")||storage_name_component_check(leaf,len))return OFFLINE_ZIP_PATH;
    char stem[STORAGE_PATH_MAX];memcpy(stem,leaf,len-4);stem[len-4]=0;
    if(excluded(stem))return OFFLINE_ZIP_NOT_GAME;
    local_games_clean_name(stem,g->row.name,sizeof(g->row.name));
    if(s->size>2*ZIP_GAME_BYTES)return OFFLINE_ZIP_LIMIT;
    int fd=openat(dir,leaf,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);if(fd<0)return INNO_IO;
    struct stat st;g->zip.fd=fd;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_nlink!=1||(uint64_t)st.st_dev!=s->dev||
       (uint64_t)st.st_ino!=s->ino||(uint64_t)st.st_size!=s->size||st.st_mtime!=s->mtime)return INNO_IO;
    int rc=release_zip_read(&g->zip,fd,ZIP_GAME_BYTES,INNO_TABLE_MAX,1,cancel);
    InnoResult status=inspect(g,result(rc),cancel);
    if(status)return status;
    if(s->row.packed&&g->zip.directory_crc!=s->directory_crc)return INNO_IO;
    if(local_games_skip_folder(stem)||storage_name_component_check(stem,len-4))return OFFLINE_ZIP_PATH;
    for(char *p=stem;*p;++p)if(*p>='A'&&*p<='Z')*p+=32;
    if(game_id_parse_stem(stem,NULL)==len-4)return OFFLINE_ZIP_PATH;
    return INNO_OK;
}
void game_zip_close(GameZip *g){
    if(g->zip.fd>=0)close(g->zip.fd);
    release_zip_free(&g->zip);
}

typedef struct {int stage;unsigned strip;dev_t device;} Destination;
static int output(void *ctx,const ZipEntry *e,int *out){
    Destination *d=ctx;int dir=d->stage;
    char path[RELEASE_ZIP_NAME_MAX+1];strcpy(path,e->name+d->strip);
    for(char *part=path;*part;){
        char *next=strchr(part,'/');
        if(next)*next++=0;
        int fd;
        if(!next)fd=openat(dir,part,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0644);
        else if(mkdirat(dir,part,0755)&&errno!=EEXIST)fd=-1;
        else fd=openat(dir,part,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
        int error=errno;if(dir!=d->stage)close(dir);
        if(fd<0)return error==ENOSPC?RELEASE_FETCH_E_SPACE:error==EEXIST||error==ENOTDIR||error==ELOOP?RELEASE_FETCH_E_PATH:RELEASE_FETCH_E_IO;
        struct stat st;
        if(fstat(fd,&st)||st.st_dev!=d->device||(!next&&(!S_ISREG(st.st_mode)||st.st_nlink!=1))){
            close(fd);return RELEASE_FETCH_E_IO;
        }
        if(!next){*out=fd;return 0;}
        dir=fd;part=next;
    }
    if(dir!=d->stage)close(dir);
    return 0;
}
InnoResult game_zip_extract(GameZip *g,int stage,atomic_int *cancel,InnoProgress progress,void *ctx){
    struct stat st;if(fstat(stage,&st))return INNO_IO;
    Destination dest={stage,g->strip,st.st_dev};
    return result(release_zip_extract(&g->zip,output,&dest,cancel,progress,ctx,NULL));
}
