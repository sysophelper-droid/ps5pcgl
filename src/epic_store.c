/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(epic): Stored Epic manifest model of an installed package (no network, no crypto) | Zapisany model manifestu Epic zainstalowanego pakietu (bez sieci i kryptografii) */
/* Stored Epic manifest model ".ps5steam/epic-manifest-<pkg>.bin" (epic_install.h): written after a package commit,
 * read by updates, "Sprawdź pliki", the launch pipeline (profile pickers) and the EOS scan. No network and no crypto:
 * linked by game_launch.c too. The file holds names, sizes, SHA-1s, chunk parts and the body SHA-1 - never keys. */
#include "epic_overlay.h"
#include "epic_install.h"
#include "game_id.h"
#include "install_store.h"
#include "memory_budget.h"
#include "storage_targets.h"
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATHBUF 1100u
#define STORED_MAGIC "EPMS"
#define STORED_VERSION 1u   /* Epic manifests (unchanged layout: an older app keeps reading them) */
#define STORED_VERSION_GOG 2u   /* format EPIC_MANIFEST_GOG (GOG_DESIGN §3.6.3): same layout, windows up to EPIC_MANIFEST_GOG_MAX_WINDOW;
                                 * an older app refuses it instead of checking MD5 files as SHA-1 */
static uint32_t crc32_update(uint32_t c,const unsigned char *p,size_t n){c=~c;while(n--){c^=*p++;for(int k=0;k<8;++k)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;}
static int fmt(char *out,size_t cap,const char *f,...) __attribute__((format(printf,3,4)));
static int fmt(char *out,size_t cap,const char *f,...){va_list a;va_start(a,f);int n=vsnprintf(out,cap,f,a);va_end(a);if(n<0||(size_t)n>=cap){if(cap)out[0]=0;errno=ENAMETOOLONG;return -1;}return 0;}
static int stored_path(char *out,const char *game,uint32_t pkg){return fmt(out,PATHBUF,"%s/" INSTALL_META "/%s-manifest-%u.bin",game,GAME_ID_PROVIDER(pkg)==PROVIDER_GOG?"gog":"epic",(unsigned)pkg);}
void epic_stored_free(EpicManifest *m){
    if(!m)return;
    if(m->strings){volatile char *v=m->strings;for(size_t i=0;i<m->strings_size;++i)v[i]=0;memory_free(m->strings);}
    memory_free(m->files);memory_free(m->chunks);memory_free(m->chunk_secrets);memory_free(m->parts);memory_free(m->fields);memset(m,0,sizeof(*m));
}
/* ---- buffered file IO ---- */
typedef struct {int fd,err;unsigned char *buf;size_t used,len,cap;uint32_t crc;} Io;
static void io_put(Io *o,const void *d,size_t n){
    const unsigned char *p=d;if(o->err)return;o->crc=crc32_update(o->crc,p,n);
    while(n){size_t k=o->cap-o->used;if(k>n)k=n;memcpy(o->buf+o->used,p,k);o->used+=k;p+=k;n-=k;
        if(o->used==o->cap){size_t at=0;while(at<o->used){ssize_t w=write(o->fd,o->buf+at,o->used-at);if(w<=0){o->err=errno?errno:EIO;return;}at+=(size_t)w;}o->used=0;}}
}
static int io_flush(Io *o){size_t at=0;while(!o->err&&at<o->used){ssize_t w=write(o->fd,o->buf+at,o->used-at);if(w<=0){o->err=errno?errno:EIO;break;}at+=(size_t)w;}o->used=0;return o->err;}
static void put8(Io *o,uint8_t v){io_put(o,&v,1);}
static void put32(Io *o,uint32_t v){unsigned char b[4];for(int i=0;i<4;++i)b[i]=(unsigned char)(v>>(8*i));io_put(o,b,4);}
static void put64(Io *o,uint64_t v){put32(o,(uint32_t)v);put32(o,(uint32_t)(v>>32));}
static void puts16(Io *o,const char *s){size_t n=s?strlen(s):0;if(n>65535){o->err=EINVAL;return;}unsigned char b[2]={(unsigned char)n,(unsigned char)(n>>8)};io_put(o,b,2);if(n)io_put(o,s,n);}
static int io_get(Io *i,void *d,size_t n){
    unsigned char *p=d;if(i->err)return -1;
    while(n){if(i->used==i->len){ssize_t r=read(i->fd,i->buf,i->cap);if(r<=0){i->err=r<0?errno:EBADMSG;return -1;}i->len=(size_t)r;i->used=0;}
        size_t k=i->len-i->used;if(k>n)k=n;memcpy(p,i->buf+i->used,k);i->crc=crc32_update(i->crc,p,k);i->used+=k;p+=k;n-=k;}
    return 0;
}
static uint8_t get8(Io *i){uint8_t v=0;io_get(i,&v,1);return v;}
static uint32_t get32(Io *i){unsigned char b[4]={0};io_get(i,b,4);return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
static uint64_t get64(Io *i){uint64_t lo=get32(i);return lo|(uint64_t)get32(i)<<32;}
/* Atomic file write: tmp + fsync + rename. */
static int atomic_open(const char *path,char *tmp,Io *o,unsigned char *buf,size_t cap){
    if(fmt(tmp,PATHBUF,"%s.tmp",path))return -1;memset(o,0,sizeof(*o));o->buf=buf;o->cap=cap;
    o->fd=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0644);return o->fd<0?-1:0;
}
static int atomic_close(Io *o,const char *tmp,const char *path){
    int e=io_flush(o);if(!e&&fsync(o->fd))e=errno;if(close(o->fd)&&!e)e=errno;o->fd=-1;
    if(!e&&rename(tmp,path))e=errno;if(e){unlink(tmp);errno=e;return -1;}return 0;
}

/* ------------------------------------------------------------------ stored manifest */
int epic_install_manifest_save(const char *game,uint32_t pkg,const EpicManifest *m){
    if(!game||!pkg||!m){errno=EINVAL;return -1;}
    char path[PATHBUF],tmp[PATHBUF];if(stored_path(path,game,pkg))return -1;
    unsigned char *buf=memory_alloc(65536);if(!buf){errno=ENOMEM;return -1;}
    Io o;if(atomic_open(path,tmp,&o,buf,65536)){int e=errno;memory_free(buf);errno=e;return -1;}
    io_put(&o,STORED_MAGIC,4);put32(&o,m->format==EPIC_MANIFEST_GOG?STORED_VERSION_GOG:STORED_VERSION);put32(&o,m->version);put32(&o,m->feature_level);put32(&o,m->app_id);
    io_put(&o,m->body_sha,20);put8(&o,(uint8_t)m->format);put8(&o,m->chunk_secrets?1:0);
    put32(&o,m->file_count);put32(&o,m->chunk_count);put32(&o,m->part_count);
    puts16(&o,m->app_name);puts16(&o,m->build_version);puts16(&o,m->launch_exe);puts16(&o,m->launch_command);
    for(uint32_t i=0;i<m->chunk_count;++i){const EpicManifestChunk *c=&m->chunks[i];
        for(int k=0;k<4;++k)put32(&o,c->guid.v[k]);put64(&o,c->hash);put64(&o,c->file_size);io_put(&o,c->sha,20);put32(&o,c->window_size);put8(&o,c->group);put8(&o,c->has_sha);
        if(m->chunk_secrets){const EpicManifestChunkSecret *s=&m->chunk_secrets[i];for(int k=0;k<4;++k)put32(&o,s->secret_guid.v[k]);io_put(&o,s->tag,16);put32(&o,s->window_size_compressed);}}
    for(uint32_t i=0;i<m->file_count;++i){const EpicManifestFile *f=&m->files[i];
        puts16(&o,f->name);puts16(&o,f->link_target?f->link_target:"");put64(&o,f->size);io_put(&o,f->sha,20);put8(&o,f->flags);put32(&o,f->part_count);
        for(uint32_t k=0;k<f->part_count;++k){const EpicManifestPart *p=&m->parts[f->part_first+k];put32(&o,p->chunk);put32(&o,p->offset);put32(&o,p->size);put64(&o,p->file_offset);}}
    uint32_t crc=o.crc;put32(&o,crc);
    int rc=atomic_close(&o,tmp,path),e=errno;memory_free(buf);errno=e;return rc;
}
static int guid_less(const EpicManifestGuid *a,const EpicManifestGuid *b){for(int i=0;i<4;++i)if(a->v[i]!=b->v[i])return a->v[i]<b->v[i];return 0;}
static int str_read(Io *in,char **arena,size_t *used,size_t cap,uint32_t *off){
    unsigned char b[2];if(io_get(in,b,2))return -1;size_t n=(size_t)b[0]|(size_t)b[1]<<8;
    if(n>=STORAGE_PATH_MAX||*used+n+1>cap){in->err=EBADMSG;return -1;}
    if(io_get(in,*arena+*used,n))return -1;(*arena)[*used+n]=0;*off=(uint32_t)*used;*used+=n+1;return 0;
}
int epic_install_manifest_load(const char *game,uint32_t pkg,EpicManifest *m){
    if(!game||!pkg||!m){errno=EINVAL;return -1;}memset(m,0,sizeof(*m));
    char path[PATHBUF];if(stored_path(path,game,pkg))return -1;
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT?1:-1;
    struct stat st;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<64||(uint64_t)st.st_size>EPIC_STORED_MAX){close(fd);errno=EBADMSG;return -1;}
    unsigned char *buf=memory_alloc(65536);if(!buf){close(fd);errno=ENOMEM;return -1;}
    Io in;memset(&in,0,sizeof(in));in.fd=fd;in.buf=buf;in.cap=65536;
    char magic[4];io_get(&in,magic,4);uint32_t ver=get32(&in);int bad=memcmp(magic,STORED_MAGIC,4)||(ver!=STORED_VERSION&&ver!=STORED_VERSION_GOG);
    m->version=get32(&in);m->feature_level=get32(&in);m->app_id=get32(&in);io_get(&in,m->body_sha,20);m->format=get8(&in);int secrets=get8(&in);
    m->file_count=get32(&in);m->chunk_count=get32(&in);m->part_count=get32(&in);m->stored_as=0;
    if(!bad&&(ver==STORED_VERSION_GOG)!=(m->format==EPIC_MANIFEST_GOG))bad=1;
    uint32_t max_window=m->format==EPIC_MANIFEST_GOG?EPIC_MANIFEST_GOG_MAX_WINDOW:EPIC_MANIFEST_MAX_WINDOW;
    if(bad||in.err||m->file_count>EPIC_MANIFEST_MAX_FILES||m->chunk_count>EPIC_MANIFEST_MAX_CHUNKS||m->part_count>EPIC_MANIFEST_MAX_PARTS||secrets>1){
        close(fd);memory_free(buf);memset(m,0,sizeof(*m));errno=EBADMSG;return -1;}
    /* Strings: four meta strings + names and link targets (each < STORAGE_PATH_MAX), bounded by the file size. */
    size_t cap=(size_t)st.st_size+4u*(m->file_count+8u)+64u,used=1;
    m->strings=memory_alloc(cap);m->files=memory_calloc(m->file_count?m->file_count:1,sizeof(EpicManifestFile));
    m->chunks=memory_calloc(m->chunk_count?m->chunk_count:1,sizeof(EpicManifestChunk));m->parts=memory_calloc(m->part_count?m->part_count:1,sizeof(EpicManifestPart));
    if(secrets)m->chunk_secrets=memory_calloc(m->chunk_count?m->chunk_count:1,sizeof(EpicManifestChunkSecret));
    uint32_t *noff=memory_alloc(((size_t)m->file_count*2u+1u)*sizeof(uint32_t));uint32_t meta_off[4]={0};
    int e=0;
    if(!m->strings||!m->files||!m->chunks||!m->parts||(secrets&&!m->chunk_secrets)||!noff)e=ENOMEM;
    else{
        m->strings[0]=0;m->strings_size=cap;
        for(int k=0;k<4&&!in.err;++k)str_read(&in,&m->strings,&used,cap,&meta_off[k]);
        for(uint32_t i=0;i<m->chunk_count&&!in.err;++i){EpicManifestChunk *c=&m->chunks[i];
            for(int k=0;k<4;++k)c->guid.v[k]=get32(&in);c->hash=get64(&in);c->file_size=get64(&in);io_get(&in,c->sha,20);c->window_size=get32(&in);c->group=get8(&in);c->has_sha=get8(&in);c->source=i;
            if(c->window_size>max_window||(i&&!guid_less(&m->chunks[i-1].guid,&c->guid)))in.err=EBADMSG;   /* sorted (chunk_find) */
            if(secrets){EpicManifestChunkSecret *s=&m->chunk_secrets[i];for(int k=0;k<4;++k)s->secret_guid.v[k]=get32(&in);io_get(&in,s->tag,16);s->window_size_compressed=get32(&in);}}
        uint32_t parts=0;
        for(uint32_t i=0;i<m->file_count&&!in.err;++i){EpicManifestFile *f=&m->files[i];
            str_read(&in,&m->strings,&used,cap,&noff[2*i]);str_read(&in,&m->strings,&used,cap,&noff[2*i+1]);
            f->size=get64(&in);io_get(&in,f->sha,20);f->flags=get8(&in);f->part_count=get32(&in);f->part_first=parts;
            if(f->part_count>m->part_count-parts){in.err=EBADMSG;break;}
            uint64_t sum=0;
            for(uint32_t k=0;k<f->part_count&&!in.err;++k){EpicManifestPart *p=&m->parts[parts+k];p->chunk=get32(&in);p->offset=get32(&in);p->size=get32(&in);p->file_offset=get64(&in);
                if(p->chunk>=m->chunk_count||p->offset>m->chunks[p->chunk].window_size||p->size>m->chunks[p->chunk].window_size-p->offset)in.err=EBADMSG;sum+=p->size;}
            if(sum!=f->size&&!in.err&&f->part_count)in.err=EBADMSG;
            parts+=f->part_count;m->install_size+=f->size;}
        if(!in.err&&parts!=m->part_count)in.err=EBADMSG;
        uint32_t expect=in.crc,crc=get32(&in);if(!in.err&&crc!=expect)in.err=EBADMSG;
        if(!in.err){unsigned char extra;if(read(fd,&extra,1)!=0||in.used!=in.len)in.err=EBADMSG;}
        e=in.err;
    }
    close(fd);memory_free(buf);
    if(!e){
        const char *S=m->strings;m->app_name=S+meta_off[0];m->build_version=S+meta_off[1];m->launch_exe=S+meta_off[2];m->launch_command=S+meta_off[3];
        m->prereq_ids=m->prereq_name=m->prereq_path=m->prereq_args=m->build_id=m->uninstall_path=m->uninstall_args=S;
        for(uint32_t i=0;i<m->file_count;++i){EpicManifestFile *f=&m->files[i];f->name=S+noff[2*i];f->link_target=S[noff[2*i+1]]?S+noff[2*i+1]:NULL;f->install_tags=S;
            if(storage_relative_path_check(f->name)||(i&&strcmp(m->files[i-1].name,f->name)>=0)){e=EBADMSG;break;}}
    }
    memory_free(noff);
    if(e){epic_stored_free(m);errno=e;return -1;}
    m->referenced_chunks=0;m->download_size=0;
    uint8_t *ref=memory_calloc(m->chunk_count?m->chunk_count:1,1);
    if(ref){for(uint32_t i=0;i<m->part_count;++i)ref[m->parts[i].chunk]=1;for(uint32_t i=0;i<m->chunk_count;++i)if(ref[i]){++m->referenced_chunks;m->download_size+=m->chunks[i].file_size;}memory_free(ref);}
    return 0;
}
int epic_install_manifest_remove(const char *game,uint32_t pkg){char p[PATHBUF];if(stored_path(p,game,pkg))return -1;return unlink(p)&&errno!=ENOENT?-1:0;}
/* epic_overlay.h: here (stored-model module) so that the launch code needs no installer engine. */
int epic_overlay_installed(const char *dir,char *build,size_t capacity){
    if(build&&capacity)build[0]=0;char p[1024];struct stat st;
    if(!dir||snprintf(p,sizeof(p),"%s/%s",dir,EPIC_OVERLAY_DLL)>=(int)sizeof(p)||stat(p,&st)||!S_ISREG(st.st_mode))return 0;
    EpicManifest m;memset(&m,0,sizeof(m));if(epic_install_manifest_load(dir,1u,&m))return 0;
    if(build&&capacity)snprintf(build,capacity,"%s",m.build_version?m.build_version:"");epic_stored_free(&m);return 1;
}
