/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): PS5 Forwarder Format Home tiles per game and launcher-payload client | Kafelki Home gier w formacie PS5 Forwarder i klient payloadu launchera
 * PS5 Forwarder Format v1 writer for PS5 PC Game Launcher tiles and launcher-payload
 * client. Formats per third_party/ps5-forwarder-format/SPEC.md (heydemoura,
 * GPL-3.0-or-later); this is an independent implementation. */
#include "psfwd_tile.h"
#include "app_paths.h"
#include "game_id.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "runtime_prospero.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { PATH=APP_PATHS_MAX, COPY_BUFFER=64*1024, DEPTH=4 };
static const char *const reserved_ids[]={"PPSA99008","PPSA99764","PPSA99203","PPSA50011","PPSA00000","PPSA99100",
                                         APP_PATHS_TITLE_ID,APP_PATHS_RUNTIME_TITLE_ID};

int psfwd_title_valid(const char *t)
{
    if(!t||strlen(t)!=9||(memcmp(t,"PPSA",4)&&memcmp(t,"CUSA",4)&&memcmp(t,"LAPY",4))) return 0;
    for(unsigned i=4;i<9;++i) if(t[i]<'0'||t[i]>'9') return 0;
    return 1;
}
int psfwd_title_reserved(const char *t)
{
    for(size_t i=0;t&&i<sizeof(reserved_ids)/sizeof(reserved_ids[0]);++i) if(!strcmp(t,reserved_ids[i])) return 1;
    return 0;
}
static int tile_id(const char *t)
{
    if(!psfwd_title_valid(t)||memcmp(t,"PPSA",4)) return 0;
    unsigned v=0;for(unsigned i=4;i<9;++i) v=v*10+(unsigned)(t[i]-'0');
    return v>=PSFWD_FIRST_ID&&v<=PSFWD_LAST_ID&&!psfwd_title_reserved(t);
}
static int put_string(char *out,size_t capacity,size_t *used,const char *text)
{return runtime_json_put_string(out,capacity,used,text);}
static int put_text(char *out,size_t capacity,size_t *used,const char *text)
{size_t n=strlen(text);if(*used+n>=capacity)return -1;memcpy(out+*used,text,n+1);*used+=n;return 0;}
int psfwd_forwarder_json(uint32_t appid,char *out,size_t capacity,size_t *length)
{
    char game[32];size_t used=0;
    /* "<key>:<local id>" of any provider (steam:<appid> as before; epic:/gog:/local: since 2026-12-13, DESIGN_H 1.4 step 7). */
    if(!game_id_valid(appid)||!out||!capacity){errno=EINVAL;return -1;}
    snprintf(game,sizeof(game),"%s:%u",game_id_provider_key(GAME_ID_PROVIDER(appid)),(unsigned)GAME_ID_LOCAL(appid));
    if(put_text(out,capacity,&used,"{\n  \"format\": ")||put_string(out,capacity,&used,"ps5-forwarder/1")||
       put_text(out,capacity,&used,",\n  \"target\": ")||put_string(out,capacity,&used,APP_PATHS_TITLE_ID)||
       put_text(out,capacity,&used,",\n  \"args\": [\n    ")||put_string(out,capacity,&used,"--launch")||
       put_text(out,capacity,&used,",\n    ")||put_string(out,capacity,&used,game)||
       put_text(out,capacity,&used,",\n    ")||put_string(out,capacity,&used,"--exit-after-game")||
       put_text(out,capacity,&used,"\n  ],\n  \"creator\": ")||put_string(out,capacity,&used,"PS5 PC Game Launcher")||
       put_text(out,capacity,&used,"\n}\n")) return -1;
    if(length)*length=used;
    return 0;
}
/* Control characters dropped, invalid UTF-8 -> '?', at most 255 bytes on a character boundary. */
static void clean_name(const char *in,uint32_t appid,char out[256])
{
    size_t used=0;const unsigned char *p=(const unsigned char *)(in?in:"");
    while(*p&&used<255) {
        unsigned c=*p,k=c<0x80?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:(c&0xf8)==0xf0?4:0;int ok=k!=0&&!(k==2&&c<0xc2);
        for(unsigned i=1;ok&&i<k;++i) ok=(p[i]&0xc0)==0x80;
        if(!ok){out[used++]='?';++p;continue;}
        if(used+k>255) break;
        if(k==1&&(c<0x20||c==0x7f)){++p;continue;}
        memcpy(out+used,p,k);used+=k;p+=k;
    }
    out[used]=0;
    while(used&&out[used-1]==' ') out[--used]=0;
    size_t b=0;while(out[b]==' ')++b;
    if(b) memmove(out,out+b,used-b+1);
    if(!out[0]) snprintf(out,256,"Steam %u",appid);
}
int psfwd_param_json(const char *id,const char *name,char *out,size_t capacity,size_t *length)
{
    size_t used=0;char line[160];
    if(!psfwd_title_valid(id)||!out||!capacity) return -1;
    const char *title=name&&name[0]?name:"PS5 App";
    if(put_text(out,capacity,&used,"{\n  \"ageLevel\": {\n    \"default\": 0\n  },\n")||
       put_text(out,capacity,&used,"  \"applicationCategoryType\": 0,\n  \"applicationDrmType\": \"free\",\n")||
       put_text(out,capacity,&used,"  \"attribute\": 0,\n  \"attribute2\": 0,\n  \"attribute3\": 0,\n")||
       put_text(out,capacity,&used,"  \"conceptId\": ")||put_string(out,capacity,&used,id+4)||
       put_text(out,capacity,&used,",\n  \"contentBadgeType\": 1,\n")) return -1;
    snprintf(line,sizeof(line),"  \"contentId\": \"UP9000-%s_00-PS5FORWARDER0000\",\n",id);
    if(put_text(out,capacity,&used,line)||
       put_text(out,capacity,&used,"  \"contentVersion\": \"01.000.000\",\n  \"downloadDataSize\": 256,\n")||
       put_text(out,capacity,&used,"  \"gameIntent\": {\n    \"permittedIntents\": [\n      {\n        \"intentType\": \"launchActivity\"\n      }\n    ]\n  },\n")||
       put_text(out,capacity,&used,"  \"localizedParameters\": {\n    \"defaultLanguage\": \"en-US\",\n    \"en-US\": {\n      \"titleName\": ")||
       put_string(out,capacity,&used,title)||put_text(out,capacity,&used,"\n    }\n  },\n")||
       put_text(out,capacity,&used,"  \"masterVersion\": \"01.00\",\n")||
       put_text(out,capacity,&used,"  \"pubtools\": {\n    \"creationDate\": \"2026-08-22 00:00:00\",\n    \"loudnessSnd0\": \"-28.00\",\n    \"toolVersion\": \"2.00\"\n  },\n")||
       put_text(out,capacity,&used,"  \"requiredSystemSoftwareVersion\": \"0x0000000000000000\",\n")||
       put_text(out,capacity,&used,"  \"sdkVersion\": \"0x0000000000000000\",\n  \"titleId\": ")||put_string(out,capacity,&used,id)||
       put_text(out,capacity,&used,",\n  \"versionFileUri\": \"\"\n}\n")) return -1;
    if(length)*length=used;
    return 0;
}

/* ---- icon ---------------------------------------------------------------------- */
static uint32_t crc_update(uint32_t c,const unsigned char *p,size_t n)
{for(size_t i=0;i<n;++i){c^=p[i];for(int k=0;k<8;++k)c=(c>>1)^(0xedb88320u&(0u-(c&1u)));}return c;}
static void be32(unsigned char *p,uint32_t v){p[0]=(unsigned char)(v>>24);p[1]=(unsigned char)(v>>16);p[2]=(unsigned char)(v>>8);p[3]=(unsigned char)v;}
static size_t chunk(unsigned char *out,const char type[4],const unsigned char *data,size_t n)
{
    be32(out,(uint32_t)n);memcpy(out+4,type,4);
    if(n&&data!=out+8) memmove(out+8,data,n);
    uint32_t c=crc_update(0xffffffffu,out+4,4+n);be32(out+8+n,~c);
    return 12+n;
}
static uint32_t sample(const uint32_t *px,unsigned w,unsigned h,double x,double y)
{
    if(x<0)x=0;if(y<0)y=0;
    unsigned x0=(unsigned)x,y0=(unsigned)y,x1=x0+1<w?x0+1:x0,y1=y0+1<h?y0+1:y0;
    if(x0>=w)x0=x1=w-1;if(y0>=h)y0=y1=h-1;
    double fx=x-x0,fy=y-y0;uint32_t out=0;
    for(int s=16;s>=0;s-=8) {
        double a=(px[y0*w+x0]>>s&255)*(1-fx)+(px[y0*w+x1]>>s&255)*fx,b=(px[y1*w+x0]>>s&255)*(1-fx)+(px[y1*w+x1]>>s&255)*fx;
        unsigned v=(unsigned)(a*(1-fy)+b*fy+0.5);if(v>255)v=255;out|=v<<s;
    }
    return out;
}
int psfwd_icon_png(const uint32_t *pixels,unsigned width,unsigned height,unsigned char **png,size_t *size)
{
    enum { S=PSFWD_ICON_SIZE, ROW=1+3*S, RAW=S*ROW, BLOCKS=(RAW+65534)/65535 };
    if(!png||!size||(pixels&&(!width||!height||width>4096||height>4096))){errno=EINVAL;return -1;}
    *png=NULL;*size=0;
    size_t idat=2+RAW+5*BLOCKS+4,total=8+25+(12+idat)+12;
    unsigned char *o=memory_alloc(total),*raw=memory_alloc(RAW);
    if(!o||!raw){memory_free(o);memory_free(raw);return -1;}
    const uint32_t background=0x172638u,spine=0x23374cu;
    unsigned bw=S,bh=S;
    if(pixels){if(height>=width){bh=S;bw=(unsigned)((uint64_t)S*width/height);}else{bw=S;bh=(unsigned)((uint64_t)S*height/width);}if(!bw)bw=1;if(!bh)bh=1;}
    else {bw=S*2/3;bh=S;}
    unsigned ox=(S-bw)/2,oy=(S-bh)/2;
    for(unsigned y=0;y<S;++y) {
        unsigned char *row=raw+(size_t)y*ROW;row[0]=0;
        for(unsigned x=0;x<S;++x) {
            uint32_t c=background;
            if(x>=ox&&x<ox+bw&&y>=oy&&y<oy+bh) {
                if(pixels) c=sample(pixels,width,height,((x-ox)+0.5)*width/bw-0.5,((y-oy)+0.5)*height/bh-0.5);
                else c=(x-ox<12||ox+bw-x<=12)?0x7eccefu:spine;
            }
            row[1+3*x]=(unsigned char)(c>>16);row[2+3*x]=(unsigned char)(c>>8);row[3+3*x]=(unsigned char)c;
        }
    }
    size_t at=0;
    memcpy(o,"\x89PNG\r\n\x1a\n",8);at=8;
    unsigned char ihdr[13];be32(ihdr,S);be32(ihdr+4,S);ihdr[8]=8;ihdr[9]=2;ihdr[10]=ihdr[11]=ihdr[12]=0;
    at+=chunk(o+at,"IHDR",ihdr,13);
    unsigned char *d=o+at+8;size_t k=0;uint32_t a=1,b=0;
    d[k++]=0x78;d[k++]=0x01;
    for(size_t off=0;off<RAW;) {
        size_t n=RAW-off>65535?65535:RAW-off;
        d[k++]=off+n==RAW?1:0;d[k++]=(unsigned char)n;d[k++]=(unsigned char)(n>>8);d[k++]=(unsigned char)~n;d[k++]=(unsigned char)(~n>>8);
        memcpy(d+k,raw+off,n);k+=n;
        for(size_t i=0;i<n;++i){a=(a+raw[off+i])%65521u;b=(b+a)%65521u;}
        off+=n;
    }
    be32(d+k,(b<<16)|a);k+=4;
    at+=chunk(o+at,"IDAT",d,k);
    at+=chunk(o+at,"IEND",NULL,0);
    memory_free(raw);
    *png=o;*size=at;return 0;
}

/* ---- files ---------------------------------------------------------------------- */
static int join(char *out,const char *a,const char *b)
{int n=snprintf(out,PATH,"%s/%s",a,b);if(n<0||n>=PATH){errno=ENAMETOOLONG;return -1;}return 0;}
static int remove_tree(const char *path,unsigned depth)
{
    struct stat st;
    if(lstat(path,&st)) return errno==ENOENT?0:-1;
    if(!S_ISDIR(st.st_mode)) return unlink(path);
    if(depth>DEPTH){errno=ELOOP;return -1;}
    AppDir *d=app_dir_open(path);if(!d) return -1;
    /* failed keeps the first errno: listing the rest resets errno. */
    const char *e;int failed=0;
    while((e=app_dir_next(d,NULL))) {
        if(!strcmp(e,".")||!strcmp(e,"..")) continue;
        char child[PATH];
        if((join(child,path,e)||remove_tree(child,depth+1))&&!failed) failed=errno?errno:EIO;
    }
    if(errno&&!failed) failed=errno;
    app_dir_close(d);
    if(failed){errno=failed;return -1;}
    return rmdir(path)?-1:0;
}
static int write_all(int fd,const unsigned char *p,size_t n)
{while(n){ssize_t w=write(fd,p,n);if(w<0&&errno==EINTR)continue;if(w<=0){if(!w)errno=EIO;return -1;}p+=w;n-=(size_t)w;}return 0;}
static int write_file(const char *path,const void *data,size_t n,unsigned mode)
{
    int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,(mode_t)mode);
    if(fd<0) return -1;
    int rc=fchmod(fd,(mode_t)mode)||write_all(fd,data,n)||fsync(fd)?-1:0,error=errno;
    if(close(fd)&&!rc){rc=-1;error=errno;}
    errno=error;return rc;
}
/* Copy with SHA-256; expected NULL = no check. */
static int copy_file(const char *from,const char *to,unsigned mode,const char *expected)
{
    int in=open(from,O_RDONLY|O_NOFOLLOW),out=-1,rc=-1;unsigned char *buffer=NULL;struct stat st;
    if(in<0||fstat(in,&st)) goto done;
    if(!S_ISREG(st.st_mode)){errno=EINVAL;goto done;}
    if(!(buffer=memory_alloc(COPY_BUFFER))) goto done;
    out=open(to,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,(mode_t)mode);
    if(out<0||fchmod(out,(mode_t)mode)) goto done;
    RuntimeSha256 c;runtime_sha256_init(&c);
    for(;;){ssize_t r=read(in,buffer,COPY_BUFFER);if(r<0&&errno==EINTR)continue;if(r<0)goto done;if(!r)break;runtime_sha256_update(&c,buffer,(size_t)r);if(write_all(out,buffer,(size_t)r))goto done;}
    unsigned char d[32];char hex[65];runtime_sha256_final(&c,d);runtime_sha256_hex(d,hex);
    if(expected&&strcmp(hex,expected)){errno=EBADMSG;goto done;}
    if(fsync(out)) goto done;
    rc=0;
    done:{int error=errno;if(in>=0)close(in);if(out>=0&&close(out)&&!rc){rc=-1;error=errno;}memory_free(buffer);errno=error;}
    return rc;
}
static int file_hash_is(const char *path,const char *expected)
{
    char *data=NULL;size_t n=0;unsigned char d[32];char hex[65];
    int rc=runtime_read_file(path,4u*1024u*1024u,&data,&n);
    if(rc){if(rc==1)errno=ENOENT;return -1;}
    runtime_sha256(data,n,d);runtime_sha256_hex(d,hex);memory_free(data);
    if(strcmp(hex,expected)){errno=EBADMSG;return -1;}
    return 0;
}
int psfwd_template_verify(const char *dir)
{
    char p[PATH];
    if(!dir){errno=EINVAL;return -1;}
    if(join(p,dir,"eboot.bin")||file_hash_is(p,PSFWD_EBOOT_SHA256)) return -1;
    if(join(p,dir,"sce_module/libc.prx")||file_hash_is(p,PSFWD_LIBC_SHA256)) return -1;
    return 0;
}
static int tag_json(uint32_t appid,const char *id,char *out,size_t capacity,size_t *length)
{
    time_t now=time(NULL);
    int n=snprintf(out,capacity,"{\"format\":\"ps5steam-tile/1\",\"appid\":%u,\"title_id\":\"%s\",\"created_at\":%llu}\n",
                   appid,id,(unsigned long long)(now>0?now:0));
    if(n<0||(size_t)n>=capacity) return -1;
    *length=(size_t)n;return 0;
}
/* appid of our tile in dir (tag + forwarder.json), 0 if not ours. */
static uint32_t tile_owner(const char *dir,const char *id)
{
    char p[PATH],*doc=NULL;size_t n=0,v;uint64_t appid=0;char title[16];struct stat st;
    if(join(p,dir,"forwarder.json")||lstat(p,&st)||!S_ISREG(st.st_mode)) return 0;
    if(join(p,dir,PSFWD_TAG_FILE)||runtime_read_file(p,4096,&doc,&n)) return 0;
    if(!runtime_json_validate(doc,n)&&!runtime_json_find(doc,n,0,"appid",&v)&&!runtime_json_u64(doc,n,v,&appid)&&
       !runtime_json_find(doc,n,0,"title_id",&v)&&!runtime_json_string(doc,n,v,title,sizeof(title))&&!strcmp(title,id)&&appid<=0xffffffffu) {
        memory_free(doc);return (uint32_t)appid;
    }
    memory_free(doc);return 0;
}
int psfwd_tile_find(uint32_t appid,char title_id[16])
{
    char root[PATH];
    if(!appid||!title_id){errno=EINVAL;return -1;}
    title_id[0]=0;
    if(app_paths_build(APP_PATH_HOMEBREW,0,NULL,root,sizeof(root))) return -1;
    AppDir *d=app_dir_open(root);
    if(!d) return errno==ENOENT?1:-1;
    const char *e;int found=1;
    while(found==1&&(e=app_dir_next(d,NULL))) {
        char dir[PATH];
        if(!strncmp(e,".old-",5)&&tile_id(e+5)) {
            /* A replace interrupted between its two renames left our tile only
             * as .old-<ID>: put it back (the new copy was never published). */
            char final[PATH];struct stat st;
            if(join(dir,root,e)||join(final,root,e+5)||!lstat(final,&st)||errno!=ENOENT||tile_owner(dir,e+5)!=appid) continue;
            if(!rename(dir,final)){memcpy(title_id,e+5,10);found=0;}
            continue;
        }
        if(!tile_id(e)||join(dir,root,e)) continue;
        if(tile_owner(dir,e)==appid){memcpy(title_id,e,10);found=0;}
    }
    app_dir_close(d);return found;
}
static int allocate_from(unsigned first,char out[16])
{
    char root[PATH],p[PATH],id[16];
    if(app_paths_build(APP_PATH_HOMEBREW,0,NULL,root,sizeof(root))) return -1;
    for(unsigned v=first;v<=PSFWD_LAST_ID;++v) {
        struct stat st;snprintf(id,sizeof(id),"PPSA%05u",v);
        if(!tile_id(id)) continue;
        if(join(p,root,id)||!lstat(p,&st)||errno!=ENOENT) continue;
        char side[32];snprintf(side,sizeof(side),".staging-%s",id);
        if(join(p,root,side)||!lstat(p,&st)) continue;
        memcpy(out,id,10);return 0;
    }
    errno=ENOSPC;return -1;
}
/* Our tiles get the current forwarder program (SPEC "Upgrading"): eboot.bin and sce_module/libc.prx of every tile
 * whose tag names it ours are replaced when they differ from the verified template (copy with its digest, then a rename
 * over the old file); forwarder.json, the picture and the registration stay. 2026-12-13: the program asks the launcher
 * for SkipLaunchCheck (our title is refused without it once it has root), so tiles made earlier must be upgraded.
 * runtime.stage 716: tiles updated; runtime.failed 716: errno of the first failure. */
static int template_of(const char *template_dir,char out[PATH]);
int psfwd_tile_refresh(const char *template_dir,unsigned *updated)
{
    char tpl[PATH],root[PATH];unsigned count=0;int failed=0;
    if(updated)*updated=0;
    if(template_of(template_dir,tpl)||psfwd_template_verify(tpl)) return -1;
    if(app_paths_build(APP_PATH_HOMEBREW,0,NULL,root,sizeof(root))) return -1;
    AppDir *d=app_dir_open(root);if(!d) return errno==ENOENT?0:-1;
    const char *e;
    while((e=app_dir_next(d,NULL))) {
        char dir[PATH];
        if(!tile_id(e)||join(dir,root,e)||!tile_owner(dir,e)) continue;
        static const char *const files[2][2]={{"eboot.bin",PSFWD_EBOOT_SHA256},{"sce_module/libc.prx",PSFWD_LIBC_SHA256}};
        int changed=0;
        for(unsigned i=0;i<2&&!failed;++i) {
            char from[PATH],to[PATH],next[PATH];
            if(join(to,dir,files[i][0])) {failed=errno;break;}
            if(!file_hash_is(to,files[i][1])) continue;
            if(join(from,tpl,files[i][0])||snprintf(next,sizeof(next),"%s.new",to)>=(int)sizeof(next)) {failed=ENAMETOOLONG;break;}
            if(copy_file(from,next,0777,files[i][1])||rename(next,to)) {failed=errno?errno:EIO;(void)unlink(next);break;}
            changed=1;
        }
        if(failed) break;
        count+=(unsigned)changed;
    }
    app_dir_close(d);
    if(count) diag_emit(DIAG_RUNTIME_STAGE,716,(int)count);
    if(failed) {diag_emit(DIAG_RUNTIME_FAILED,716,failed);errno=failed;}
    if(updated)*updated=count;
    return failed?-1:0;
}
int psfwd_tile_allocate(char title_id[16]){if(!title_id){errno=EINVAL;return -1;}return allocate_from(PSFWD_FIRST_ID,title_id);}
static int create_at(const PsfwdTileSpec *spec,const char *template_dir,const char *id,int replace)
{
    char root[PATH],final[PATH],stage[PATH],old[PATH],p[PATH],from[PATH],name[256],side[48];
    char *text=NULL;unsigned char *png=NULL;size_t n=0;int rc=-1,step=0;   /* step: runtime.failed 713 (which one failed) */
    if(app_paths_build(APP_PATH_HOMEBREW,0,NULL,root,sizeof(root))||app_paths_mkdirs(root,0777)||join(final,root,id)) return -1;
    snprintf(side,sizeof(side),".staging-%s",id);if(join(stage,root,side)) return -1;
    snprintf(side,sizeof(side),".old-%s",id);if(join(old,root,side)) return -1;
    if(remove_tree(stage,0)||remove_tree(old,0)) return -1;
    /* Best effort: a folder psfwd_tile_remove retired but could not delete. */
    snprintf(side,sizeof(side),".removing-%s",id);if(!join(p,root,side)) (void)remove_tree(p,0);
    step=1;if(mkdir(stage,0777)||chmod(stage,0777)||(step=2,join(p,stage,"sce_sys"))||mkdir(p,0777)||chmod(p,0777)||
       (step=3,join(p,stage,"sce_module"))||mkdir(p,0777)||chmod(p,0777)) goto done;
    step=4;if(join(from,template_dir,"eboot.bin")||join(p,stage,"eboot.bin")||copy_file(from,p,0777,PSFWD_EBOOT_SHA256)) goto done;
    step=5;if(join(from,template_dir,"sce_module/libc.prx")||join(p,stage,"sce_module/libc.prx")||copy_file(from,p,0777,PSFWD_LIBC_SHA256)) goto done;
    if(!(text=memory_alloc(8192))) goto done;
    step=6;if(psfwd_forwarder_json(spec->appid,text,8192,&n)||join(p,stage,"forwarder.json")||write_file(p,text,n,0666)) goto done;
    clean_name(spec->name,spec->appid,name);
    step=7;if(psfwd_param_json(id,name,text,8192,&n)||join(p,stage,"sce_sys/param.json")||write_file(p,text,n,0666)) goto done;
    step=8;if(join(p,stage,"sce_sys/icon0.png")) goto done;
    if(!spec->cover&&replace&&!join(from,final,"sce_sys/icon0.png")&&!access(from,R_OK)) {
        /* No new picture: keep the one the tile already has (SPEC §4). */
        if(copy_file(from,p,0666,NULL)) goto done;
    } else {
        if(psfwd_icon_png(spec->cover,spec->cover_width,spec->cover_height,&png,&n)||write_file(p,png,n,0666)) goto done;
    }
    step=9;if(tag_json(spec->appid,id,text,8192,&n)||join(p,stage,PSFWD_TAG_FILE)||write_file(p,text,n,0666)) goto done;
    step=10;if(replace&&rename(final,old)) goto done;
    step=11;if(rename(stage,final)) {int error=errno;if(replace)(void)rename(old,final);errno=error;goto done;}
    if(replace) (void)remove_tree(old,0);
    {int fd=open(root,O_RDONLY|O_DIRECTORY);if(fd>=0){(void)fsync(fd);close(fd);}}
    rc=0;
    done:{int error=errno;memory_free(text);memory_free(png);if(rc){diag_emit(DIAG_RUNTIME_FAILED,713,step);(void)remove_tree(stage,0);}errno=error;}
    return rc;
}
static int template_of(const char *template_dir,char out[PATH])
{
    if(template_dir){if(strlen(template_dir)>=PATH){errno=ENAMETOOLONG;return -1;}strcpy(out,template_dir);return 0;}
    char app0[PATH];
    if(app_paths_app0(app0,sizeof(app0))) return -1;
    return join(out,app0,"psfwd");
}
/* The user asked for this tile again: forget "Usuń kafelek" (the tile exists either way). */
static void optout_clear(const PsfwdTileSpec *spec)
{if(spec->user_request&&psfwd_tile_optout_get(spec->appid,NULL)&&psfwd_tile_optout_set(spec->appid,0,NULL))diag_emit(DIAG_RUNTIME_FAILED,714,errno);}
static int tile_prepare(const PsfwdTileSpec *spec,const char *template_dir,char tpl[PATH],PsfwdTileReport *r)
{
    memset(r,0,sizeof(*r));r->smp_state=-1;
    if(!spec||!spec->appid||!memchr(spec->name,0,sizeof(spec->name))||(spec->cover&&(!spec->cover_width||!spec->cover_height))){errno=EINVAL;return -1;}
    /* Automatic creation never overrides "Usuń kafelek"; an unreadable list counts as opted out. */
    if(!spec->user_request){int o=psfwd_tile_optout_get(spec->appid,NULL);if(o){diag_emit(DIAG_RUNTIME_STAGE,714,o<0?errno:0);errno=ECANCELED;return -1;}}
    if(template_of(template_dir,tpl)||psfwd_template_verify(tpl)) return -1;
    int found=psfwd_tile_find(spec->appid,r->title_id);
    if(found<0) return -1;
    r->replaced=!found;
    return 0;
}
int psfwd_tile_create(const PsfwdTileSpec *spec,const char *template_dir,PsfwdTileReport *report)
{
    PsfwdTileReport local;PsfwdTileReport *r=report?report:&local;char tpl[PATH];
    if(tile_prepare(spec,template_dir,tpl,r)) {int error=errno;diag_emit(DIAG_RUNTIME_FAILED,710,error);errno=error;return -1;}
    if(!r->replaced&&psfwd_tile_allocate(r->title_id)) {diag_emit(DIAG_RUNTIME_FAILED,711,errno);return -1;}
    if(create_at(spec,tpl,r->title_id,r->replaced)) {int error=errno;diag_emit(DIAG_RUNTIME_FAILED,712,error);errno=error;return -1;}
    diag_emit(DIAG_RUNTIME_STAGE,710,r->replaced);
    optout_clear(spec);
    return 0;
}
int psfwd_tile_install(const PsfwdTileSpec *spec,const char *template_dir,const SmpClient *smp,PsfwdTileReport *report)
{
    PsfwdTileReport local;PsfwdTileReport *r=report?report:&local;char tpl[PATH];
    if(tile_prepare(spec,template_dir,tpl,r)) {int error=errno;diag_emit(DIAG_RUNTIME_FAILED,710,error);errno=error;return -1;}
    if(!r->replaced) {
        /* A free folder name is not enough: the ID must not belong to another
         * installed app, which only ShadowMountPlus can tell. */
        unsigned start=PSFWD_FIRST_ID;
        for(;;) {
            if(allocate_from(start,r->title_id)) {diag_emit(DIAG_RUNTIME_FAILED,711,errno);return -1;}
            int state=SMP_UNAVAILABLE;
            if(!smp||smp_query(smp,r->title_id,&state)||state==SMP_ABSENT) break;
            start=(unsigned)(r->title_id[4]-'0')*10000u+(unsigned)(r->title_id[5]-'0')*1000u+(unsigned)(r->title_id[6]-'0')*100u+
                  (unsigned)(r->title_id[7]-'0')*10u+(unsigned)(r->title_id[8]-'0')+1u;
        }
    }
    if(create_at(spec,tpl,r->title_id,r->replaced)) {int error=errno;diag_emit(DIAG_RUNTIME_FAILED,712,error);errno=error;return -1;}
    diag_emit(DIAG_RUNTIME_STAGE,710,r->replaced);
    optout_clear(spec);
    if(smp) {
        SmpResult s;
        (void)smp_register(smp,r->title_id,&s);
        r->smp_state=s.stage;r->smp_code=s.code;
    }
    return 0;
}
/* SMP refuses games/uninstall while a title runs (always, for the app): the remover payload unregisters the ID. */
static int unregister_refused(const SmpClient *smp,const char *id,SmpResult *s)
{
    uint32_t stage=PSFWD_REMOVER_NO_PAYLOAD,code=0;
    if(s->stage!=SMP_STAGE_REFUSED||!smp->net) return -1;
    int rc=psfwd_tile_unregister(smp->net,id,&stage,&code);
    if(rc){diag_emit(DIAG_RUNTIME_FAILED,718,(int)(stage*1000u+(code&0xfffu)));return -1;}
    diag_emit(DIAG_RUNTIME_STAGE,717,0);return 0;
}
int psfwd_tile_remove(uint32_t appid,const SmpClient *smp,PsfwdTileReport *report)
{
    PsfwdTileReport local;PsfwdTileReport *r=report?report:&local;memset(r,0,sizeof(*r));r->smp_state=-1;
    char root[PATH],final[PATH],gone[PATH],side[48];
    int found=psfwd_tile_find(appid,r->title_id);
    if(found) return found<0?-1:1;
    if(app_paths_build(APP_PATH_HOMEBREW,0,NULL,root,sizeof(root))||join(final,root,r->title_id)) return -1;
    snprintf(side,sizeof(side),".removing-%s",r->title_id);
    if(join(gone,root,side)||remove_tree(gone,0)) return -1;
    /* Retire the folder first, or the SMP scanner registers it again. */
    if(rename(final,gone)) {int error=errno;diag_emit(DIAG_RUNTIME_FAILED,713,error);errno=error;return -1;}
    /* From here the tile is gone for psfwd_tile_find: deregister even when the
     * retired folder cannot be deleted now (it is retried by the next remove
     * of this ID), or the registration would never be cleaned up. */
    int removed=remove_tree(gone,0),remove_error=removed?errno:0;
    if(smp) {
        SmpResult s;
        (void)smp_remove_source(smp,r->title_id,&s);
        int ok=!smp_uninstall(smp,r->title_id,&s)||!unregister_refused(smp,r->title_id,&s);
        r->smp_state=ok?SMP_STAGE_DONE:s.stage;r->smp_code=s.code;
    }
    if(removed) {diag_emit(DIAG_RUNTIME_FAILED,713,remove_error);errno=remove_error;return -1;}
    diag_emit(DIAG_RUNTIME_STAGE,711,r->smp_state);
    return 0;
}

/* ---- opt-out list and detection --------------------------------------------------------- */
#define OPTOUT_HEADER "ps5pcgl-tile-optout/1\n"
enum { OPTOUT_LINE=24 };   /* "4294967295 PPSA99899\n" = 21 */
typedef struct {uint32_t appid;char title[10];} OptoutEntry;
static int optout_path(char out[PATH]){char root[PATH];return app_paths_build(APP_PATH_PRIVATE_ROOT,0,NULL,root,sizeof(root))||join(out,root,PSFWD_OPTOUT_FILE)?-1:0;}
/* Parse the list into e (capacity PSFWD_OPTOUT_LIMIT); absent = empty. Malformed lines are dropped
 * (*dropped counts them); a foreign header or an over-long file is -1 EBADMSG/EFBIG. */
static int optout_load(OptoutEntry *e,unsigned *count,unsigned *dropped)
{
    char p[PATH],*doc=NULL;size_t n=0;*count=0;if(dropped)*dropped=0;
    if(optout_path(p)) return -1;
    int rc=runtime_read_file(p,sizeof(OPTOUT_HEADER)+(size_t)PSFWD_OPTOUT_LIMIT*OPTOUT_LINE,&doc,&n);
    if(rc) return rc==1?0:-1;
    size_t h=sizeof(OPTOUT_HEADER)-1;
    if(n<h||memcmp(doc,OPTOUT_HEADER,h)){memory_free(doc);errno=EBADMSG;return -1;}
    for(size_t at=h;at<n;) {
        size_t end=at;while(end<n&&doc[end]!='\n')++end;
        const char *l=doc+at;size_t k=end-at;at=end+1;
        uint64_t v=0;size_t i=0;
        while(i<k&&i<11&&l[i]>='0'&&l[i]<='9') v=v*10+(uint64_t)(l[i++]-'0');
        char title[16]={0};int ok=i>0&&i<11&&v&&v<=0xffffffffu&&i<k&&l[i]==' '&&k-i-1<sizeof(title);
        if(ok){memcpy(title,l+i+1,k-i-1);ok=!strcmp(title,"-")||tile_id(title);}
        if(!ok){if(k&&dropped)++*dropped;continue;}
        unsigned j=0;while(j<*count&&e[j].appid!=(uint32_t)v)++j;
        if(j==*count){if(*count>=PSFWD_OPTOUT_LIMIT){memory_free(doc);errno=EFBIG;return -1;}++*count;}
        e[j].appid=(uint32_t)v;memset(e[j].title,0,sizeof(e[j].title));if(strcmp(title,"-"))memcpy(e[j].title,title,9);
    }
    memory_free(doc);return 0;
}
int psfwd_tile_optout_get(uint32_t appid,char title_id[16])
{
    if(title_id) title_id[0]=0;
    if(!appid){errno=EINVAL;return -1;}
    OptoutEntry *e=memory_alloc(sizeof(OptoutEntry)*PSFWD_OPTOUT_LIMIT);unsigned n=0;
    if(!e) return -1;
    int rc=optout_load(e,&n,NULL),error=errno;
    if(!rc) for(unsigned i=0;i<n;++i) if(e[i].appid==appid){rc=1;if(title_id)memcpy(title_id,e[i].title,10);break;}
    memory_free(e);errno=error;return rc;
}
int psfwd_tile_optout_set(uint32_t appid,int removed,const char *title_id)
{
    if(!appid||(removed&&title_id&&title_id[0]&&!tile_id(title_id))){errno=EINVAL;return -1;}
    char p[PATH],tmp[PATH],root[PATH];unsigned n=0,dropped=0;int rc=-1;char *text=NULL;
    OptoutEntry *e=memory_alloc(sizeof(OptoutEntry)*PSFWD_OPTOUT_LIMIT);
    if(!e) return -1;
    if(optout_path(p)||app_paths_build(APP_PATH_PRIVATE_ROOT,0,NULL,root,sizeof(root))||join(tmp,root,"." PSFWD_OPTOUT_FILE ".tmp")) goto done;
    /* A foreign/damaged list is replaced (its entries are lost, the new choice is kept). */
    if(optout_load(e,&n,&dropped)){if(errno!=EBADMSG)goto done;diag_emit(DIAG_RUNTIME_FAILED,715,EBADMSG);n=0;}
    if(dropped) diag_emit(DIAG_RUNTIME_STAGE,715,(int)(dropped>1000u?1000u:dropped));
    unsigned j=0;while(j<n&&e[j].appid!=appid)++j;
    if(!removed) {if(j==n){rc=0;goto done;}e[j]=e[--n];}
    else {
        if(j==n){if(n>=PSFWD_OPTOUT_LIMIT){errno=ENOSPC;goto done;}++n;}
        e[j].appid=appid;memset(e[j].title,0,sizeof(e[j].title));if(title_id&&title_id[0])memcpy(e[j].title,title_id,9);
    }
    size_t cap=sizeof(OPTOUT_HEADER)+(size_t)n*OPTOUT_LINE,used=sizeof(OPTOUT_HEADER)-1;
    if(!(text=memory_alloc(cap))) goto done;
    memcpy(text,OPTOUT_HEADER,used);
    for(unsigned i=0;i<n;++i) used+=(size_t)snprintf(text+used,cap-used,"%u %s\n",e[i].appid,e[i].title[0]?e[i].title:"-");
    if(app_paths_mkdirs(root,0700)||write_file(tmp,text,used,0600)) goto done;
    if(rename(tmp,p)){int error=errno;(void)unlink(tmp);errno=error;goto done;}
    {int fd=open(root,O_RDONLY|O_DIRECTORY);if(fd>=0){(void)fsync(fd);close(fd);}}
    rc=0;
    done:{int error=errno;memory_free(e);memory_free(text);if(rc)diag_emit(DIAG_RUNTIME_FAILED,714,error);errno=error;}
    return rc;
}
/* Nothing at <homebrew>/<id>: no folder (ours or another app's) holds the ID. */
static int id_free_on_disk(const char *id)
{
    char root[PATH],p[PATH];struct stat st;
    if(app_paths_build(APP_PATH_HOMEBREW,0,NULL,root,sizeof(root))||join(p,root,id)) return 0;
    return lstat(p,&st)&&errno==ENOENT;
}
int psfwd_tile_status(uint32_t appid,const SmpClient *smp,PsfwdTileStatus *out)
{
    if(!appid||!out){errno=EINVAL;return -1;}
    memset(out,0,sizeof(*out));out->state=PSFWD_TILE_NONE;out->smp=SMP_UNAVAILABLE;
    char recorded[16];
    out->user_removed=psfwd_tile_optout_get(appid,recorded);
    if(out->user_removed<0) recorded[0]=0;
    int found=psfwd_tile_find(appid,out->title_id);
    if(found<0) return -1;
    if(!found) {
        out->state=PSFWD_TILE_UNKNOWN;
        if(!smp||smp_query(smp,out->title_id,&out->smp)) {out->smp=SMP_UNAVAILABLE;return 0;}
        out->state=out->smp==SMP_READY?PSFWD_TILE_READY:out->smp==SMP_PENDING?PSFWD_TILE_PENDING:
                   out->smp==SMP_ABSENT?PSFWD_TILE_UNREGISTERED:PSFWD_TILE_COLLISION;
        return 0;
    }
    /* No folder: only the ID recorded by "Usuń kafelek" can still be registered as ours. */
    if(out->user_removed==1&&recorded[0]&&smp&&id_free_on_disk(recorded)) {
        int st=SMP_UNAVAILABLE;
        if(!smp_query(smp,recorded,&st)) {
            out->smp=st;
            if(st==SMP_READY||st==SMP_PENDING){out->state=PSFWD_TILE_LEFTOVER;memcpy(out->title_id,recorded,10);}
        }
    }
    return 0;
}
int psfwd_tile_remove_user(uint32_t appid,const SmpClient *smp,PsfwdTileReport *report)
{
    PsfwdTileReport local;PsfwdTileReport *r=report?report:&local;memset(r,0,sizeof(*r));r->smp_state=-1;
    char id[16],recorded[16];
    if(!appid){errno=EINVAL;return -1;}
    int found=psfwd_tile_find(appid,id);
    if(found<0) return -1;
    int had=psfwd_tile_optout_get(appid,recorded);
    if(had<0) recorded[0]=0;
    /* Opt out first: from here no automatic path recreates the tile, even after a crash. */
    if(psfwd_tile_optout_set(appid,1,!found?id:recorded[0]?recorded:NULL)) return -1;
    if(!found) {
        int rc=psfwd_tile_remove(appid,smp,r);
        if(rc<=0) return rc;
        /* Removed by another thread in between: fall through to the leftover check. */
        if(!recorded[0]) memcpy(recorded,id,10);
    }
    memset(r,0,sizeof(*r));r->smp_state=-1;
    if(!recorded[0]||!tile_id(recorded)||!id_free_on_disk(recorded)) return 1;
    {   /* best effort: a folder an earlier remove retired but could not delete */
        char root[PATH],p[PATH],side[48];snprintf(side,sizeof(side),".removing-%s",recorded);
        if(!app_paths_build(APP_PATH_HOMEBREW,0,NULL,root,sizeof(root))&&!join(p,root,side)) (void)remove_tree(p,0);
    }
    int st=SMP_UNAVAILABLE;
    if(!smp||smp_query(smp,recorded,&st)||(st!=SMP_READY&&st!=SMP_PENDING)) return 1;
    memcpy(r->title_id,recorded,10);
    SmpResult s;
    (void)smp_remove_source(smp,recorded,&s);
    int ok=!smp_uninstall(smp,recorded,&s)||!unregister_refused(smp,recorded,&s);
    r->smp_state=ok?SMP_STAGE_DONE:s.stage;r->smp_code=s.code;
    diag_emit(DIAG_RUNTIME_STAGE,711,r->smp_state);
    return 0;
}

/* ---- launcher payload ---------------------------------------------------------------- */
static void le32(unsigned char *p,uint32_t v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);p[2]=(unsigned char)(v>>16);p[3]=(unsigned char)(v>>24);}
static uint32_t rd32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
/* ---- tile remover payload ---------------------------------------------------------------- */
#if defined(PS5PCGL_NATIVE_APP)&&__has_include("tile_remover_elf.h")
#include "tile_remover_elf.h"
static const unsigned char *remover_elf(size_t *size){*size=sizeof(tile_remover_elf);return tile_remover_elf;}
#else
static const unsigned char *remover_elf(size_t *size){*size=0;return NULL;}
#endif
int psfwd_tile_unregister(const LocalNetOps *net,const char *title_id,uint32_t *stage,uint32_t *code)
{
    uint32_t st_local,code_local;uint32_t *st=stage?stage:&st_local,*cd=code?code:&code_local;*st=PSFWD_REMOVER_BAD_REQUEST;*cd=0;
    if(!net||!psfwd_remover_title_ok(title_id)){errno=EINVAL;return -1;}
    size_t size=0;const unsigned char *elf=remover_elf(&size);
    if(!elf||!size||size>PSFWD_REMOVER_ELF_LIMIT){*st=PSFWD_REMOVER_NO_PAYLOAD;errno=ENOSYS;return -1;}
    *st=PSFWD_REMOVER_NO_PAYLOAD;
    if(elfldr_send_payload(net,elf,size,3000)) return -1;
    int fd=-1;
    for(unsigned waited=0;fd<0&&waited<=8000;waited+=100){fd=net->connect(net->context,PSFWD_REMOVER_PORT,500);if(fd<0) net->sleep_ms(net->context,100);}
    /* 6 = the payload never listened (not started, or ended); 7 = connected but no reply in time. */
    *st=PSFWD_REMOVER_NO_REPLY;
    if(fd<0){errno=ECONNREFUSED;return -1;}
    *st=PSFWD_REMOVER_NO_REPLY+1;
    unsigned char request[PSFWD_REMOVER_REQUEST_SIZE]={0},answer[PSFWD_REMOVER_REPLY_SIZE];
    le32(request,PSFWD_REMOVER_MAGIC);le32(request+4,1);memcpy(request+8,title_id,9);
    int rc=-1;
    if(!net->send(net->context,fd,request,sizeof(request),3000)&&!local_net_recv_all(net,fd,answer,sizeof(answer),20000)
       &&rd32(answer)==PSFWD_REMOVER_MAGIC&&rd32(answer+4)==1) {*st=rd32(answer+8);*cd=rd32(answer+12);rc=*st==PSFWD_REMOVER_DONE?0:-1;}
    net->close(net->context,fd);
    if(rc) errno=EIO;
    return rc;
}

int psfwd_launcher_encode(const char *target,int argc,const char *const *argv,unsigned char out[PSFWD_REQUEST_SIZE])
{
    if(!out||!psfwd_title_valid(target)||argc<0||argc>64||(argc&&!argv)) return -1;
    memset(out,0,PSFWD_REQUEST_SIZE);
    le32(out,PSFWD_MAGIC);le32(out+4,1);memcpy(out+8,target,strlen(target));
    size_t used=0;
    for(int i=0;i<argc;++i) {
        if(!argv[i]) return -1;
        size_t n=strlen(argv[i])+1;
        if(used+n>4096) return -1;
        memcpy(out+0x20+used,argv[i],n);used+=n;
    }
    le32(out+0x18,(uint32_t)argc);le32(out+0x1c,(uint32_t)used);
    return 0;
}
int psfwd_launcher_decode(const unsigned char in[PSFWD_REPLY_SIZE],PsfwdReply *r)
{
    if(!in||!r) return -1;
    memset(r,0,sizeof(*r));
    if(rd32(in)!=PSFWD_MAGIC||rd32(in+4)!=1){r->status=PSFWD_NO_REPLY;return -1;}
    r->received=1;r->stage=rd32(in+8);r->first_code=rd32(in+12);r->second_code=rd32(in+16);r->user=(int32_t)rd32(in+20);
    switch(r->stage) {
    case PSFWD_STAGE_STARTED: r->status=PSFWD_LAUNCHED;break;
    case PSFWD_STAGE_BAD_REQUEST: r->status=PSFWD_BAD_REQUEST;break;
    case PSFWD_STAGE_NO_USER: r->status=PSFWD_NO_USER;break;
    case PSFWD_STAGE_REFUSED:
        /* The caller is the running app: the system queues the launch and closes us. */
        r->status=r->first_code==0x80940010u&&r->second_code==0x80940010u?PSFWD_QUEUED:PSFWD_REFUSED;break;
    default: r->status=PSFWD_REFUSED;break;
    }
    return 0;
}
int psfwd_launcher_launch(const LocalNetOps *net,const char *target,int argc,const char *const *argv,
                          const unsigned char *elf,size_t elf_size,PsfwdReply *reply)
{
    PsfwdReply local;PsfwdReply *r=reply?reply:&local;memset(r,0,sizeof(*r));r->status=PSFWD_NO_LAUNCHER;
    unsigned char request[PSFWD_REQUEST_SIZE],answer[PSFWD_REPLY_SIZE];
    if(!net||psfwd_launcher_encode(target,argc,argv,request)){errno=EINVAL;return -1;}
    int fd=net->connect(net->context,PSFWD_LAUNCHER_PORT,500);
    if(fd<0&&elf&&elf_size) {
        if(!elfldr_send_payload(net,elf,elf_size,3000))
            for(unsigned waited=0;fd<0&&waited<3000;waited+=100){net->sleep_ms(net->context,100);fd=net->connect(net->context,PSFWD_LAUNCHER_PORT,500);}
    }
    if(fd<0){errno=ECONNREFUSED;return -1;}
    int rc=-1;
    r->status=PSFWD_NO_REPLY;
    if(!net->send(net->context,fd,request,sizeof(request),3000)&&!local_net_recv_all(net,fd,answer,sizeof(answer),5000)&&!psfwd_launcher_decode(answer,r))
        rc=r->status==PSFWD_LAUNCHED||r->status==PSFWD_QUEUED?0:-1;
    int error=rc?(errno?errno:EIO):0;
    net->close(net->context,fd);
    errno=error;return rc;
}
