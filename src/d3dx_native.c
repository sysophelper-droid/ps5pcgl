/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Native D3DX from owned games' DirectX cabinets into a prefix | Natywny D3DX z kabinetów DirectX posiadanych gier do prefiksu */
/* Native D3DX (d3dx_native.h, docs/D3DX_NATIVE.md). */
#include "d3dx_native.h"
#include "app_paths.h"
#include "cab_view.h"
#include "memory_budget.h"
#include "pe_image.h"
#include <mspack.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH_CAP 1024u
static const char *folder_of_arch(int arch){return arch==64?"system32":"syswow64";}
static int two_digits(const char *s,unsigned lo,unsigned hi){
    return s[0]>='0'&&s[0]<='9'&&s[1]>='0'&&s[1]<='9'&&!s[2]&&(unsigned)((s[0]-'0')*10+(s[1]-'0'))>=lo&&(unsigned)((s[0]-'0')*10+(s[1]-'0'))<=hi;}
int d3dx_native_name(const char *dll,char out[D3DX_NATIVE_NAME]){
    if(!dll||!out)return -1;size_t n=strlen(dll);
    if(n>4&&!strcasecmp(dll+n-4,".dll"))n-=4;
    if(!n||n>=D3DX_NATIVE_NAME)return -1;
    for(size_t i=0;i<n;++i){char c=dll[i];if(c>='A'&&c<='Z')c=(char)(c-'A'+'a');out[i]=c;}out[n]=0;
    int ok=(!strncmp(out,"d3dx9_",6)&&two_digits(out+6,24,43))||!strcmp(out,"d3dx10")||(!strncmp(out,"d3dx10_",7)&&two_digits(out+7,33,43))||
           (!strncmp(out,"d3dx11_",7)&&two_digits(out+7,42,43))||(!strncmp(out,"d3dcompiler_",12)&&two_digits(out+12,33,43));
    if(!ok){out[0]=0;return -1;}return 0;
}
static int add_one(D3dxNativeSet *s,const char *name){
    for(unsigned i=0;i<s->count;++i)if(!strcmp(s->names[i],name))return 0;
    if(s->count>=D3DX_NATIVE_MAX)return -1;
    snprintf(s->names[s->count++],D3DX_NATIVE_NAME,"%s",name);return 0;
}
int d3dx_native_add(D3dxNativeSet *s,const char *dll){
    char name[D3DX_NATIVE_NAME];if(!s||d3dx_native_name(dll,name))return -1;
    if(add_one(s,name))return -1;
    /* d3dx9/10/11 from version 40 on load D3DCompiler_NN themselves */
    const char *u=strrchr(name,'_');
    if(strncmp(name,"d3dcompiler_",12)&&u&&two_digits(u+1,40,43)){char c[D3DX_NATIVE_NAME];snprintf(c,sizeof(c),"d3dcompiler_%s",u+1);if(add_one(s,c))return -1;}
    return 0;
}
static int ends_with(const char *s,const char *tail){size_t a=strlen(s),b=strlen(tail);return a>=b&&!strcasecmp(s+a-b,tail);}
static int join(char *out,size_t cap,const char *a,const char *b){int n=snprintf(out,cap,"%s/%s",a,b);return n<0||(size_t)n>=cap?-1:0;}
typedef struct {D3dxNativeSet *set;} ImportCtx;
static int on_import(void *ctx,const char *dll,int delay){(void)delay;char name[D3DX_NATIVE_NAME];if(!d3dx_native_name(dll,name))(void)d3dx_native_add(((ImportCtx *)ctx)->set,name);return 0;}
int d3dx_native_imports(const char *dir,D3dxNativeSet *s){
    if(!dir||!s){errno=EINVAL;return -1;}
    AppDir *d=app_dir_open(dir);if(!d)return -1;
    const char *e;unsigned type,read=0;
    while(read<D3DX_NATIVE_SCAN_FILES&&(e=app_dir_next(d,&type))!=NULL){
        if(!ends_with(e,".exe")&&!ends_with(e,".dll"))continue;
        char p[PATH_CAP];struct stat st;if(join(p,sizeof(p),dir,e)||lstat(p,&st)||!S_ISREG(st.st_mode))continue;
        PeReader r;PeImage img;if(pe_reader_file(&r,p))continue;
        if(!pe_parse(&r,&img)&&img.arch==s->arch){ImportCtx c={s};(void)pe_import_names(&r,&img,on_import,&c);++read;}
        pe_reader_close(&r);
    }
    app_dir_close(d);return (int)read;
}
/* A folder worth looking into for redistributables. */
static int redist_dir(const char *name){
    static const char *const words[]={"redist","directx","support","dx9","dxsetup","installer","_commonredist","prereq","3rdparty","thirdparty"};
    char low[256];size_t n=strlen(name);if(n>=sizeof(low))return 0;for(size_t i=0;i<=n;++i)low[i]=(name[i]>='A'&&name[i]<='Z')?(char)(name[i]-'A'+'a'):name[i];
    for(size_t i=0;i<sizeof(words)/sizeof(words[0]);++i)if(strstr(low,words[i]))return 1;
    return !strncmp(low,"jun20",5)||!strncmp(low,"aug20",5)||!strncmp(low,"feb20",5)||!strncmp(low,"mar20",5)||!strncmp(low,"nov20",5);
}
typedef struct {const char *tail;char found[PATH_CAP];unsigned dirs;} Search;
/* *_<name>_x86.cab under dir: files here, then folders named like redistributables (any name at the top: dir is a game). */
static int search(Search *q,const char *dir,unsigned depth){
    if(q->found[0]||depth>D3DX_NATIVE_DEPTH||++q->dirs>D3DX_NATIVE_DIRS)return 0;
    AppDir *d=app_dir_open(dir);if(!d)return 0;
    char subs[16][256];unsigned ns=0;const char *e;unsigned type;
    while(!q->found[0]&&(e=app_dir_next(d,&type))!=NULL){
        if(e[0]=='.')continue;
        char p[PATH_CAP];struct stat st;if(join(p,sizeof(p),dir,e)||lstat(p,&st))continue;
        if(S_ISREG(st.st_mode)&&ends_with(e,q->tail))snprintf(q->found,sizeof(q->found),"%s",p);
        else if(S_ISDIR(st.st_mode)&&ns<16&&strlen(e)<sizeof(subs[0])&&redist_dir(e))snprintf(subs[ns++],sizeof(subs[0]),"%s",e);
    }
    app_dir_close(d);
    for(unsigned i=0;i<ns&&!q->found[0];++i){char p[PATH_CAP];if(!join(p,sizeof(p),dir,subs[i]))search(q,p,depth+1);}
    return q->found[0]?1:0;
}
/* Each game folder inside root (at most D3DX_NATIVE_GAMES, names listed first: the search opens folders of its own). */
static void search_siblings(Search *q,const char *root){
    AppDir *d=app_dir_open(root);if(!d)return;
    char (*list)[256]=memory_alloc(D3DX_NATIVE_GAMES*256u);unsigned n=0;const char *e;unsigned type;
    while(list&&n<D3DX_NATIVE_GAMES&&(e=app_dir_next(d,&type))!=NULL)if(e[0]!='.'&&strlen(e)<256)snprintf(list[n++],256,"%s",e);
    app_dir_close(d);
    for(unsigned i=0;i<n&&!q->found[0];++i){char g[PATH_CAP];struct stat st;if(!join(g,sizeof(g),root,list[i])&&!lstat(g,&st)&&S_ISDIR(st.st_mode))search(q,g,0);}
    memory_free(list);
}
static int pe_dll_of(const char *path,int arch){
    PeReader r;PeImage img;if(pe_reader_file(&r,path))return 0;int ok=!pe_parse(&r,&img)&&img.is_dll&&img.arch==arch;pe_reader_close(&r);return ok;}
/* <name>.dll out of the cabinet into dst (temporary name, PE check, rename). 0, -1. */
static int take_out(const char *cab_path,const char *name,int arch,const char *dst){
    char want[D3DX_NATIVE_NAME+8],tmp[PATH_CAP+16];snprintf(want,sizeof(want),"%s.dll",name);
    if(snprintf(tmp,sizeof(tmp),"%s.tmp%d",dst,(int)getpid())>=(int)sizeof(tmp)){errno=ENAMETOOLONG;return -1;}
    struct stat cs;char view[CAB_VIEW_NAME_MAX];   /* cab_view reads "<path>|<offset>|<length>" */
    if(stat(cab_path,&cs)||cab_view_name(view,sizeof(view),cab_path,0,cs.st_size))return -1;
    struct mscab_decompressor *cabd=mspack_create_cab_decompressor(&cab_view_system);if(!cabd){errno=ENOMEM;return -1;}
    struct mscabd_cabinet *cab=cabd->open(cabd,view);int rc=-1;errno=ENOENT;
    for(struct mscabd_file *f=cab?cab->files:NULL;f;f=f->next){
        const char *leaf=strrchr(f->filename,'\\');leaf=leaf?leaf+1:f->filename;
        if(strcasecmp(leaf,want)||(uint64_t)f->length>D3DX_NATIVE_DLL_MAX)continue;
        if(cabd->extract(cabd,f,tmp)!=MSPACK_ERR_OK){unlink(tmp);errno=EIO;break;}
        if(!pe_dll_of(tmp,arch)){unlink(tmp);errno=EINVAL;break;}
        chmod(tmp,0666);if(rename(tmp,dst)){unlink(tmp);break;}
        rc=0;break;
    }
    if(cab)cabd->close(cabd,cab);mspack_destroy_cab_decompressor(cabd);return rc;
}
/* Copy src -> dst when they differ (temporary name, fsync, rename). 1 copied, 0 same, -1. */
static int copy_if_differs(const char *src,const char *dst){
    int in=open(src,O_RDONLY|O_NOFOLLOW);if(in<0)return -1;
    struct stat a,b;if(fstat(in,&a)){close(in);return -1;}
    int same=!lstat(dst,&b)&&S_ISREG(b.st_mode)&&b.st_size==a.st_size;
    if(same){int o=open(dst,O_RDONLY|O_NOFOLLOW);char x[8192],y[8192];ssize_t n;
        if(o<0)same=0;else{while(same&&(n=read(in,x,sizeof(x)))>0){if(read(o,y,(size_t)n)!=n||memcmp(x,y,(size_t)n))same=0;}if(n<0)same=0;close(o);}
        if(same){close(in);return 0;}if(lseek(in,0,SEEK_SET)<0){close(in);return -1;}}
    char tmp[PATH_CAP+16];if(snprintf(tmp,sizeof(tmp),"%s.tmp%d",dst,(int)getpid())>=(int)sizeof(tmp)){close(in);errno=ENAMETOOLONG;return -1;}
    int out=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0666);if(out<0){close(in);return -1;}
    char buf[16384];ssize_t n;int ok=1;
    while((n=read(in,buf,sizeof(buf)))>0){ssize_t at=0;while(at<n){ssize_t w=write(out,buf+at,(size_t)(n-at));if(w<=0){ok=0;break;}at+=w;}if(!ok)break;}
    if(n<0)ok=0;int e=errno;close(in);if(ok&&fsync(out))ok=0;if(close(out))ok=0;
    if(!ok||rename(tmp,dst)){e=errno?errno:e;unlink(tmp);errno=e?e:EIO;return -1;}
    chmod(dst,0666);return 1;
}
/* The marker's names (one per line) into list; count. */
static unsigned marker_read(const char *path,char list[][D3DX_NATIVE_NAME],unsigned max){
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return 0;char t[1024];ssize_t n=read(fd,t,sizeof(t)-1);close(fd);if(n<=0)return 0;t[n]=0;
    unsigned c=0;for(char *l=strtok(t,"\n");l&&c<max;l=strtok(NULL,"\n")){char nm[D3DX_NATIVE_NAME];if(!d3dx_native_name(l,nm))snprintf(list[c++],D3DX_NATIVE_NAME,"%s",nm);}
    return c;
}
static int marker_write(const char *path,const D3dxNativeSet *s,uint32_t present){
    char t[D3DX_NATIVE_MAX*D3DX_NATIVE_NAME+8];size_t o=0;t[0]=0;
    for(unsigned i=0;i<s->count;++i)if(present&(1u<<i))o+=(size_t)snprintf(t+o,sizeof(t)-o,"%s\n",s->names[i]);
    if(!o){if(unlink(path)&&errno!=ENOENT)return -1;return 0;}
    char tmp[PATH_CAP+16];snprintf(tmp,sizeof(tmp),"%s.tmp",path);
    int fd=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0666);if(fd<0)return -1;
    int ok=write(fd,t,o)==(ssize_t)o&&!fsync(fd);if(close(fd))ok=0;if(!ok||rename(tmp,path)){unlink(tmp);return -1;}return 0;
}
int d3dx_native_sync(const char *cache_root,const char *const *roots,unsigned nroots,const char *const *siblings,unsigned nsib,
                     const char *prefix,const D3dxNativeSet *s,uint32_t *present,D3dxNativeReport *rep){
    D3dxNativeReport r={0};uint32_t got=0;if(present)*present=0;if(rep)*rep=r;
    if(!cache_root||!prefix||!s||(s->arch!=32&&s->arch!=64)||s->count>D3DX_NATIVE_MAX||(nroots&&!roots)||(nsib&&!siblings)){errno=EINVAL;return -1;}
    const char *folder=folder_of_arch(s->arch);
    char cache[PATH_CAP],sys[PATH_CAP],marker[PATH_CAP];int rc=0,first=0;
    if(snprintf(cache,sizeof(cache),"%s/%s",cache_root,folder)>=(int)sizeof(cache)||snprintf(sys,sizeof(sys),"%s/drive_c/windows/%s",prefix,folder)>=(int)sizeof(sys)||
       join(marker,sizeof(marker),prefix,D3DX_NATIVE_MARKER)){errno=ENAMETOOLONG;return -1;}
    /* names placed earlier and no longer wanted go away */
    char old[D3DX_NATIVE_MAX*2][D3DX_NATIVE_NAME];unsigned nold=marker_read(marker,old,D3DX_NATIVE_MAX*2);
    for(unsigned i=0;i<nold;++i){int keep=0;for(unsigned k=0;k<s->count;++k)keep|=!strcmp(old[i],s->names[k]);
        char p[PATH_CAP];if(!keep&&snprintf(p,sizeof(p),"%s/%s.dll",sys,old[i])<(int)sizeof(p)&&!unlink(p))++r.removed;}
    r.wanted=s->count;
    int ready=1;
    if(s->count&&(app_paths_mkdirs(cache,0777)||app_paths_mkdirs(sys,0755))){rc=-1;first=errno;ready=0;}
    for(unsigned i=0;ready&&i<s->count;++i){
        char c[PATH_CAP],dst[PATH_CAP];
        if(snprintf(c,sizeof(c),"%s/%s.dll",cache,s->names[i])>=(int)sizeof(c)||snprintf(dst,sizeof(dst),"%s/%s.dll",sys,s->names[i])>=(int)sizeof(dst))continue;
        struct stat st;int have=!lstat(c,&st)&&S_ISREG(st.st_mode)&&pe_dll_of(c,s->arch);
        if(have)++r.cached;
        else{
            Search q;memset(&q,0,sizeof(q));char tail[D3DX_NATIVE_NAME+16];snprintf(tail,sizeof(tail),"_%s_%s.cab",s->names[i],s->arch==64?"x64":"x86");q.tail=tail;
            for(unsigned k=0;k<nroots&&!q.found[0];++k)search(&q,roots[k],0);
            for(unsigned k=0;k<nsib&&!q.found[0];++k)search_siblings(&q,siblings[k]);   /* the game folders beside this one */
            if(q.found[0]&&!take_out(q.found,s->names[i],s->arch,c)){have=1;++r.extracted;}
        }
        if(!have){++r.missing;continue;}
        int cp=copy_if_differs(c,dst);
        if(cp<0){if(!rc){rc=-1;first=errno;}continue;}
        if(cp)++r.copied;
        got|=1u<<i;++r.present;
    }
    if(marker_write(marker,s,got)&&!rc){rc=-1;first=errno;}
    if(present)*present=got;if(rep)*rep=r;
    if(rc)errno=first;return rc;
}
