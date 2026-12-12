/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): libcef.dll proxy in a CEF game folder: export table of the real library, install and rollback | Pośrednik libcef.dll w folderze gry CEF: tablica eksportów prawdziwej biblioteki, instalacja i wycofanie */
#include "cef_proxy.h"
#include "cef_proxy_data.h"
#include "memory_budget.h"
#include "../pe_helpers/cef/cef_rule.h"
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
#define SECTION_CHARS 0x40000040u   /* initialized data, read */
static int fail(int e){errno=e;return -1;}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint16_t le16(const unsigned char *p){return (uint16_t)(p[0]|p[1]<<8);}
static void put32(unsigned char *p,uint32_t v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);p[2]=(unsigned char)(v>>16);p[3]=(unsigned char)(v>>24);}
static void put16(unsigned char *p,uint16_t v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);}
static uint64_t align_up(uint64_t v,uint32_t a){return a?(v+a-1u)/a*a:v;}

/* ---------- export table of a PE (the real library through a reader, the proxy in memory) ---------- */
typedef struct {const char *name;uint32_t index;} Name;   /* index into the address table */
typedef struct {
    uint32_t base,functions,names,dir_rva,dir_size;
    uint32_t *eat;Name *name;char *blob;size_t blob_used,blob_size;
} Exports;
static void exports_free(Exports *e){memory_free(e->eat);memory_free(e->name);memory_free(e->blob);memset(e,0,sizeof(*e));}
/* An export name we can forward: printable ASCII without '.' (the forwarder's separator) and not starting with '#' (an
 * ordinal forwarder), 1..CEF_PROXY_NAME_MAX bytes. */
static int name_ok(const char *s,size_t n)
{
    if(!n||n>CEF_PROXY_NAME_MAX||s[0]=='#') return 0;
    for(size_t i=0;i<n;++i) if(s[i]<0x21||s[i]>0x7e||s[i]=='.') return 0;
    return 1;
}
static int read_name(const PeReader *r,const PeImage *o,const unsigned char *dir,const Exports *e,uint32_t rva,char *out)
{
    for(uint32_t k=0;k<=CEF_PROXY_NAME_MAX;++k) {
        if(rva>UINT32_MAX-k) return fail(EINVAL);
        uint32_t at=rva+k;unsigned char c;
        if(at>=e->dir_rva&&at-e->dir_rva<e->dir_size) c=dir[at-e->dir_rva];
        else if(pe_read_rva(r,o,at,&c,1)) return -1;
        out[k]=(char)c;if(!c) return name_ok(out,k)?0:fail(EINVAL);
    }
    return fail(EINVAL);
}
static int by_name(const void *a,const void *b){return strcmp(((const Name *)a)->name,((const Name *)b)->name);}
static int exports_read(const PeReader *r,const PeImage *o,Exports *e)
{
    memset(e,0,sizeof(*e));
    if(o->directory_count<=PE_DIR_EXPORT||!o->directories[PE_DIR_EXPORT].rva||o->directories[PE_DIR_EXPORT].size<40u) return fail(EINVAL);
    e->dir_rva=o->directories[PE_DIR_EXPORT].rva;e->dir_size=o->directories[PE_DIR_EXPORT].size;
    if(e->dir_size>CEF_PROXY_TABLE_MAX) return fail(EINVAL);
    unsigned char *dir=memory_alloc(e->dir_size);if(!dir) return fail(ENOMEM);
    if(pe_read_rva(r,o,e->dir_rva,dir,e->dir_size)){int er=errno;memory_free(dir);return fail(er);}
    e->base=le32(dir+16);e->functions=le32(dir+20);e->names=le32(dir+24);
    uint32_t eat=le32(dir+28),names=le32(dir+32),ords=le32(dir+36);
    int rc=-1,er=EINVAL;
    if(!e->functions||e->functions>CEF_PROXY_MAX_FUNCTIONS||e->names>e->functions||e->base>65535u||e->functions-1u>65535u-e->base) goto out;
    e->blob_size=(size_t)e->names*(CEF_PROXY_NAME_MAX+1u);
    if(!(e->eat=memory_calloc(e->functions,4))||!(e->name=memory_calloc(e->names?e->names:1u,sizeof(Name)))||!(e->blob=memory_alloc(e->blob_size?e->blob_size:1u))){er=ENOMEM;goto out;}
    unsigned char *tab=memory_alloc((size_t)e->functions*4u);if(!tab){er=ENOMEM;goto out;}
    if(pe_read_rva(r,o,eat,tab,(size_t)e->functions*4u)){er=errno;memory_free(tab);goto out;}
    for(uint32_t i=0;i<e->functions;++i) e->eat[i]=le32(tab+4u*i);
    memory_free(tab);
    if(e->names) {
        unsigned char *np=memory_alloc((size_t)e->names*4u),*op=memory_alloc((size_t)e->names*2u);
        if(!np||!op){memory_free(np);memory_free(op);er=ENOMEM;goto out;}
        if(pe_read_rva(r,o,names,np,(size_t)e->names*4u)||pe_read_rva(r,o,ords,op,(size_t)e->names*2u)){er=errno;memory_free(np);memory_free(op);goto out;}
        for(uint32_t i=0;i<e->names;++i) {
            char *s=e->blob+e->blob_used;uint16_t index=le16(op+2u*i);
            if(index>=e->functions||read_name(r,o,dir,e,le32(np+4u*i),s)){er=errno?errno:EINVAL;memory_free(np);memory_free(op);goto out;}
            e->name[i].name=s;e->name[i].index=index;e->blob_used+=strlen(s)+1u;
        }
        memory_free(np);memory_free(op);
        qsort(e->name,e->names,sizeof(Name),by_name);
        for(uint32_t i=1;i<e->names;++i) if(!strcmp(e->name[i-1u].name,e->name[i].name)) goto out;   /* duplicates */
    }
    rc=0;
out:
    memory_free(dir);
    if(rc) exports_free(e);
    errno=rc?er:0;return rc;
}
static const Name *find(const Exports *e,const char *name)
{
    size_t lo=0,hi=e->names;
    while(lo<hi){size_t mid=(lo+hi)/2;int c=strcmp(e->name[mid].name,name);if(!c)return &e->name[mid];if(c<0)lo=mid+1;else hi=mid;}
    return NULL;
}

/* ---------- the new image ---------- */
int cef_proxy_build_with(const PeReader *real,const unsigned char *proxy,size_t proxy_size,unsigned char **out,size_t *out_size)
{
    if(!real||!proxy||!out||!out_size) return fail(EINVAL);
    *out=NULL;*out_size=0;
    PeImage *ri=memory_alloc(sizeof(PeImage)),*pi=memory_alloc(sizeof(PeImage));
    Exports re,pe;memset(&re,0,sizeof(re));memset(&pe,0,sizeof(pe));
    unsigned char *img=NULL;size_t total=0;int rc=-1,er=EINVAL;
    const char **fwd=NULL;Name *all=NULL;
    if(!ri||!pi){er=ENOMEM;goto out;}
    PeReader pr;pe_reader_memory(&pr,proxy,proxy_size);
    if(pe_parse(real,ri)||pe_parse(&pr,pi)){er=errno?errno:EINVAL;goto out;}
    if(!ri->is_dll||(ri->machine!=PE_MACHINE_I386&&ri->machine!=PE_MACHINE_AMD64)){er=EINVAL;goto out;}
    if(ri->machine!=pi->machine){er=ENOTSUP;goto out;}
    if(exports_read(real,ri,&re)||exports_read(&pr,pi,&pe)){er=errno?errno:EINVAL;goto out;}
    /* CEF 3 or later only: CEF 1 (no cef_execute_process, cef_initialize(settings, app)) would hand our cef_initialize two
     * arguments - its third would be read from the caller's stack (review 2026-11-16) */
    if(!find(&re,"cef_initialize")||!find(&re,"cef_execute_process")){er=EINVAL;goto out;}
    /* the proxy's own exports: wrapped in place when the real library has the name, else added after its functions */
    uint32_t extra=0;
    for(uint32_t i=0;i<pe.names;++i) if(!find(&re,pe.name[i].name)) ++extra;
    uint32_t nf=re.functions+extra,nn=re.names+extra;
    if(nf>CEF_PROXY_MAX_FUNCTIONS+64u||nf-1u>65535u-re.base){er=EINVAL;goto out;}
    if(!(fwd=memory_calloc(nf,sizeof(*fwd)))||!(all=memory_calloc(nn?nn:1u,sizeof(Name)))){er=ENOMEM;goto out;}
    /* sizes: directory, address table, name pointers, ordinals, module name, names, forwarder strings */
    static const char module[]=CEF_PROXY_LIBRARY;
    const size_t stem=sizeof(CEF_PROXY_REAL_STEM)-1u;
    uint64_t strings=sizeof(module);
    for(uint32_t i=0;i<re.names;++i){all[i]=re.name[i];strings+=strlen(re.name[i].name)+1u;}
    for(uint32_t i=0,k=0;i<pe.names;++i) if(!find(&re,pe.name[i].name)){all[re.names+k].name=pe.name[i].name;all[re.names+k].index=re.functions+k;++k;strings+=strlen(pe.name[i].name)+1u;}
    qsort(all,nn,sizeof(Name),by_name);
    for(uint32_t k=0;k<re.names;++k) if(!fwd[re.name[k].index]) fwd[re.name[k].index]=re.name[k].name;   /* first name of each */
    for(uint32_t i=0;i<re.functions;++i) {
        const char *named=fwd[i];fwd[i]=NULL;
        if(!re.eat[i]||(named&&find(&pe,named))) continue;   /* none, or ours */
        strings+=stem+1u+(named?strlen(named):6u)+1u;        /* "<stem>.<name>" or "<stem>.#65535" */
        fwd[i]=named?named:"";
    }
    uint64_t eat_at=40u,names_at=eat_at+4ull*nf,ords_at=names_at+4ull*nn,str_at=align_up(ords_at+2ull*nn,4u),size=str_at+strings;
    if(size>CEF_PROXY_TABLE_MAX){er=EINVAL;goto out;}
    /* the proxy's headers: room for one more section header */
    uint32_t peo=pi->pe_offset,opt=pi->optional_offset,nsec=pi->section_count,falign=pi->file_alignment,salign=pi->section_alignment;
    uint64_t sh=(uint64_t)opt+pi->optional_size+40ull*nsec,raw_end=proxy_size,first_raw=pi->size_of_headers;
    for(uint32_t i=0;i<nsec;++i){const PeSection *s=&pi->sections[i];
        if(s->raw_size){if(s->raw_offset<first_raw)first_raw=s->raw_offset;if((uint64_t)s->raw_offset+s->raw_size>raw_end)raw_end=(uint64_t)s->raw_offset+s->raw_size;}}
    if(!falign||!salign||sh+40u>first_raw||nsec>=PE_MAX_SECTIONS){er=EINVAL;goto out;}
    uint64_t va=align_up(pi->size_of_image,salign),raw_at=align_up(raw_end,falign),raw_size=align_up(size,falign);
    total=(size_t)(raw_at+raw_size);
    if(va+align_up(size,salign)>UINT32_MAX||total>CEF_PROXY_LIMIT){er=EINVAL;goto out;}
    if(!(img=memory_calloc(total,1))){er=ENOMEM;goto out;}
    memcpy(img,proxy,proxy_size);
    unsigned char *t=img+raw_at;uint32_t base_rva=(uint32_t)va;
    /* the table */
    put32(t+12,base_rva+(uint32_t)str_at);put32(t+16,re.base);put32(t+20,nf);put32(t+24,nn);
    put32(t+28,base_rva+(uint32_t)eat_at);put32(t+32,base_rva+(uint32_t)names_at);put32(t+36,base_rva+(uint32_t)ords_at);
    uint64_t at=str_at;memcpy(t+at,module,sizeof(module));at+=sizeof(module);
    for(uint32_t i=0;i<nn;++i) {
        size_t n=strlen(all[i].name)+1u;memcpy(t+at,all[i].name,n);
        put32(t+names_at+4u*i,base_rva+(uint32_t)at);put16(t+ords_at+2u*i,(uint16_t)all[i].index);at+=n;
        const Name *own=find(&pe,all[i].name);
        if(own) put32(t+eat_at+4u*all[i].index,pe.eat[own->index]);   /* our function or data */
    }
    for(uint32_t i=0;i<re.functions;++i) {
        if(!fwd[i]) continue;
        char s[sizeof(CEF_PROXY_REAL_STEM)+1u+CEF_PROXY_NAME_MAX+1u];
        int n=fwd[i][0]?snprintf(s,sizeof(s),"%s.%s",CEF_PROXY_REAL_STEM,fwd[i]):snprintf(s,sizeof(s),"%s.#%u",CEF_PROXY_REAL_STEM,(unsigned)(re.base+i));
        if(n<0||(size_t)n>=sizeof(s)||at+(uint64_t)n+1u>size){er=EINVAL;goto out;}
        memcpy(t+at,s,(size_t)n+1u);put32(t+eat_at+4u*i,base_rva+(uint32_t)at);at+=(uint64_t)n+1u;
    }
    /* headers: one more section, image size, initialized data, no checksum, the export directory */
    unsigned char *h=img+sh;memcpy(h,".edata\0\0",8);put32(h+8,(uint32_t)size);put32(h+12,base_rva);put32(h+16,(uint32_t)raw_size);
    put32(h+20,(uint32_t)raw_at);put32(h+36,SECTION_CHARS);
    put16(img+peo+6,(uint16_t)(nsec+1u));
    put32(img+opt+56,(uint32_t)(va+align_up(size,salign)));
    put32(img+opt+8,le32(img+opt+8)+(uint32_t)raw_size);
    put32(img+opt+64,0);
    {uint32_t dirs=pi->optional_magic==0x20bu?112u:96u;put32(img+opt+dirs,base_rva);put32(img+opt+dirs+4u,(uint32_t)size);}
    rc=0;
out:
    exports_free(&re);exports_free(&pe);memory_free(fwd);memory_free(all);memory_free(ri);memory_free(pi);
    if(rc){memory_free(img);errno=er;return -1;}
    *out=img;*out_size=total;return 0;
}
int cef_proxy_build(const PeReader *real,unsigned char **out,size_t *out_size)
{
    PeImage *o=memory_alloc(sizeof(PeImage));if(!o) return fail(ENOMEM);
    int rc=pe_parse(real,o),machine=o->machine;memory_free(o);
    if(rc) return -1;
    if(machine==PE_MACHINE_I386) return cef_proxy_build_with(real,cef_proxy_x86_dll,CEF_PROXY_X86_SIZE,out,out_size);
    if(machine==PE_MACHINE_AMD64) return cef_proxy_build_with(real,cef_proxy_x64_dll,CEF_PROXY_X64_SIZE,out,out_size);
    return fail(ENOTSUP);
}

/* ---------- version resource ---------- */
#define RES_ENTRIES 4096u
/* Offset (in the resource directory) of the first entry with id (or of the first entry at all, id < 0) of the directory at
 * dir; its value in *value. 0 or -1. */
static int res_entry(const PeReader *r,const PeImage *o,uint32_t root,uint32_t dir,long id,uint32_t *value)
{
    unsigned char d[16];if(dir>UINT32_MAX-root-16u||pe_read_rva(r,o,root+dir,d,16)) return -1;
    uint32_t n=(uint32_t)le16(d+12)+le16(d+14);if(n>RES_ENTRIES) return fail(EINVAL);
    for(uint32_t i=0;i<n;++i) {
        unsigned char e[8];if(pe_read_rva(r,o,root+dir+16u+8u*i,e,8)) return -1;
        uint32_t name=le32(e);
        if(id<0||(!(name>>31)&&name==(uint32_t)id)){*value=le32(e+4);return 0;}
    }
    return fail(ENOENT);
}
unsigned cef_proxy_file_major(const char *path)
{
    PeReader r;if(pe_reader_file(&r,path)) return 0;
    PeImage *o=memory_alloc(sizeof(PeImage));unsigned major=0;
    if(o&&!pe_parse(&r,o)&&o->directory_count>2&&o->directories[2].rva) {
        uint32_t root=o->directories[2].rva,v1,v2,v3;
        if(!res_entry(&r,o,root,0,16,&v1)&&(v1>>31)&&!res_entry(&r,o,root,v1&0x7fffffffu,-1,&v2)&&(v2>>31)&&
           !res_entry(&r,o,root,v2&0x7fffffffu,-1,&v3)&&!(v3>>31)) {
            unsigned char data[16],info[256];
            if(v3<=UINT32_MAX-root-16u&&!pe_read_rva(&r,o,root+v3,data,16)) {
                uint32_t rva=le32(data),size=le32(data+4);if(size>sizeof(info))size=sizeof(info);
                if(size>=56u&&!pe_read_rva(&r,o,rva,info,size))
                    for(uint32_t at=0;at+16u<=size;at+=4u) if(le32(info+at)==0xfeef04bdu){major=cef_rule_file_major(le32(info+at+8u));break;}
            }
        }
    }
    memory_free(o);pe_reader_close(&r);return major;
}

int cef_proxy_single_process(unsigned chrome){return (cef_rule_switches(chrome)&CEF_RULE_SINGLE_PROCESS)!=0;}

/* ---------- the folder ---------- */
static int has_marker(const unsigned char *d,size_t n)
{
    const size_t k=sizeof(CEF_PROXY_MARKER)-1u;
    for(size_t i=0;i+k<=n;++i) if(d[i]==CEF_PROXY_MARKER[0]&&!memcmp(d+i,CEF_PROXY_MARKER,k)) return 1;
    return 0;
}
/* A regular file of at most CEF_PROXY_LIMIT bytes into memory: 0, 1 larger (not read), -1 errno. */
static int read_small(const char *path,unsigned char **data,size_t *size)
{
    *data=NULL;*size=0;
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0) return -1;
    struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)){close(fd);return fail(EINVAL);}
    if((uint64_t)st.st_size>CEF_PROXY_LIMIT){close(fd);return 1;}
    unsigned char *d=memory_alloc(st.st_size?(size_t)st.st_size:1u);if(!d){close(fd);return fail(ENOMEM);}
    size_t got=0;
    while(got<(size_t)st.st_size){ssize_t n=read(fd,d+got,(size_t)st.st_size-got);if(n<0&&errno==EINTR)continue;if(n<=0){int e=n?errno:EIO;memory_free(d);close(fd);return fail(e);}got+=(size_t)n;}
    close(fd);*data=d;*size=got;return 0;
}
int cef_proxy_is_ours(const char *path)
{
    unsigned char *d;size_t n;int rc=read_small(path,&d,&n);
    if(rc) return rc>0?0:-1;
    int ours=has_marker(d,n);memory_free(d);return ours;
}
static int join(char *out,const char *dir,const char *name){int n=snprintf(out,PATH,"%s/%s",dir,name);return n<0||n>=PATH?fail(ENAMETOOLONG):0;}
/* libcef.dll in dir in any letter case: 1 found (*name), 0 none, -1 errno (EEXIST: two spellings). */
static int find_library(const char *dir,char *name,size_t capacity)
{
    DIR *d=opendir(dir);if(!d) return -1;
    int found=0;struct dirent *e;
    while((e=readdir(d))) {
        if(strcasecmp(e->d_name,CEF_PROXY_LIBRARY)) continue;
        if(found){closedir(d);return fail(EEXIST);}
        if(strlen(e->d_name)>=capacity){closedir(d);return fail(ENAMETOOLONG);}
        strcpy(name,e->d_name);found=1;
    }
    closedir(d);return found;
}
/* tmp + fsync + rename; 1 when the same bytes are already there. */
static int write_atomic(const char *dir,const char *path,const unsigned char *data,size_t size)
{
    unsigned char *old;size_t n;
    if(!read_small(path,&old,&n)){int same=n==size&&!memcmp(old,data,size);memory_free(old);if(same)return 1;}
    char tmp[PATH];if(join(tmp,dir,".libcef.dll.ps5pcgl-tmp")) return -1;
    (void)unlink(tmp);
    int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0644);if(fd<0) return -1;
    size_t put=0;
    while(put<size){ssize_t w=write(fd,data+put,size-put);if(w<0&&errno==EINTR)continue;if(w<=0){int e=w?errno:EIO;close(fd);unlink(tmp);return fail(e);}put+=(size_t)w;}
    if(fsync(fd)){int e=errno;close(fd);unlink(tmp);return fail(e);}
    if(close(fd)||rename(tmp,path)){int e=errno;unlink(tmp);return fail(e);}
    return 0;
}
static int regular(const char *path){struct stat st;return !lstat(path,&st)&&S_ISREG(st.st_mode);}
int cef_proxy_sync(const char *dir,int enable,unsigned *chrome)
{
    char name[256],lib[PATH],real[PATH];
    if(chrome)*chrome=0;
    if(!dir) return fail(EINVAL);
    int found=find_library(dir,name,sizeof(name));
    if(found<0) return errno==EEXIST?CEF_PROXY_FOREIGN:-1;
    if(join(lib,dir,found?name:CEF_PROXY_LIBRARY)||join(real,dir,CEF_PROXY_REAL_NAME)) return -1;
    int has_lib=found&&regular(lib),has_real=regular(real);
    if(found&&!has_lib) return CEF_PROXY_FOREIGN;                 /* a link or folder: not ours to touch */
    int lib_ours=has_lib?cef_proxy_is_ours(lib):0,real_ours=has_real?cef_proxy_is_ours(real):0;
    if(lib_ours<0||real_ours<0) return -1;
    if(real_ours) return CEF_PROXY_FOREIGN;                       /* our proxy under the real library's name: leave it */
    if(!enable) {
        int rc=CEF_PROXY_UNCHANGED;
        if(has_real&&(lib_ours||!has_lib)){if(rename(real,lib))return -1;rc=CEF_PROXY_RESTORED;}
        else if(has_real){if(unlink(real))return -1;rc=CEF_PROXY_REMOVED_STALE;}   /* a game update brought a new libcef.dll */
        else if(lib_ours){if(unlink(lib))return -1;return fail(ENOENT);}           /* our proxy alone: no library left */
        if(chrome&&(has_lib||rc==CEF_PROXY_RESTORED)) *chrome=cef_proxy_file_major(lib);
        return rc;
    }
    int moved=0;
    if(has_lib&&!lib_ours){if(rename(lib,real))return -1;moved=1;has_real=1;}   /* first time, or a game update's new library */
    else if(!has_real){if(lib_ours&&unlink(lib))return -1;return lib_ours?fail(ENOENT):CEF_PROXY_ABSENT;}
    PeReader r;unsigned char *img=NULL;size_t size=0;int rc=-1,er=0;
    if(pe_reader_file(&r,real)) er=errno;
    else {if(cef_proxy_build(&r,&img,&size))er=errno;pe_reader_close(&r);}
    if(!er) {
        int w=write_atomic(dir,lib,img,size);
        if(w<0) er=errno;else rc=moved?CEF_PROXY_INSTALLED:w?CEF_PROXY_UNCHANGED:CEF_PROXY_UPDATED;
    }
    memory_free(img);
    if(er) {   /* the real library back under its name (also when a cut-short sync had left it alone under ours) */
        (void)rename(real,lib);
        return fail(er);
    }
    if(chrome) *chrome=cef_proxy_file_major(real);
    return rc;
}
