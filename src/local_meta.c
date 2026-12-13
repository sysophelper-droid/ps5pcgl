/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(local): Player and automatic metadata of local games (local-meta.bin) | Metadane gier lokalnych od gracza i automatyczne (local-meta.bin) */
/* local-meta.bin (local_meta.h, docs/LOCAL_GAMES.md section 11). Nothing here logs names or keys. */
#include "local_meta.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "private_store.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define META_MAGIC "LCMD"
#define META_VERSION 1u
static void put16(unsigned char *p,uint32_t v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);}
static void put32(unsigned char *p,uint32_t v){for(int i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static void put64(unsigned char *p,uint64_t v){for(int i=0;i<8;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint32_t get16(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8;}
static uint32_t get32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t get64(const unsigned char *p){return (uint64_t)get32(p)|(uint64_t)get32(p+4)<<32;}
static uint32_t crc32_of(const unsigned char *p,size_t n){uint32_t c=0xFFFFFFFFu;while(n--){c^=*p++;for(unsigned k=0;k<8;++k)c=c&1?(c>>1)^0xEDB88320u:c>>1;}return ~c;}
/* Valid UTF-8 without control bytes, 1..max-1 bytes (0 allowed when empty_ok). */
static int text_ok(const unsigned char *s,size_t n,size_t max,int empty_ok){
    if(n>=max||(!n&&!empty_ok))return 0;
    for(size_t i=0;i<n;){unsigned char c=s[i];size_t k=c<0x80?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:(c&0xf8)==0xf0?4:0;
        if(!k||k>n-i||(k==1&&(c<0x20||c==0x7f)))return 0;for(size_t j=1;j<k;++j)if((s[i+j]&0xc0)!=0x80)return 0;
        if(k==2&&c<0xc2)return 0;i+=k;}
    return 1;}
static int key_ok(const char *key){
    size_t n=strlen(key);if(!text_ok((const unsigned char *)key,n,LOCAL_KEY_MAX,0))return 0;
    if(!strncmp(key,"data/",5)||!strncmp(key,"usb/",4))return 1;
    const char *folder=!strncmp(key,"offline-data/",13)?key+13:!strncmp(key,"offline-usb/",12)?key+12:NULL;
    return folder&&!storage_name_component_check(folder,strlen(folder));
}
void local_meta_free(LocalMeta *m){if(!m)return;if(m->entries){memset(m->entries,0,LOCAL_META_MAX*sizeof(*m->entries));memory_free(m->entries);}memset(m,0,sizeof(*m));}
LocalMetaEntry *local_meta_find(LocalMeta *m,const char *key){
    if(!m||!key)return NULL;for(uint32_t i=0;i<m->count;++i)if(!storage_name_compare_fold(m->entries[i].key,key))return &m->entries[i];return NULL;}
static int field(const unsigned char *b,size_t size,size_t *at,char *out,size_t max,int empty_ok){
    if(size-*at<2)return -1;size_t n=get16(b+*at);*at+=2;if(size-*at<n||!text_ok(b+*at,n,max,empty_ok))return -1;
    memcpy(out,b+*at,n);out[n]=0;*at+=n;return 0;}
int local_meta_decode(LocalMeta *m,const unsigned char *b,size_t size){
    if(!m||!m->entries||size<16||memcmp(b,META_MAGIC,4)||get32(b+4)!=META_VERSION)return -1;
    if(get32(b+size-4)!=crc32_of(b,size-4))return -1;
    uint32_t count=get32(b+8);if(count>LOCAL_META_MAX)return -1;size_t at=12,end=size-4;m->count=0;
    for(uint32_t i=0;i<count;++i){LocalMetaEntry e;memset(&e,0,sizeof(e));
        if(field(b,end,&at,e.key,LOCAL_KEY_MAX,0)||!key_ok(e.key)||end-at<22)goto bad;
        e.appid=get32(b+at);e.source=b[at+4];e.flags=b[at+5];e.checked_utc=get64(b+at+6);e.updated_utc=get64(b+at+14);at+=22;
        if(e.appid>GAME_ID_LOCAL_MAX||e.source>=LOCAL_MATCH_COUNT||(e.appid!=0)!=(e.source!=0)||e.flags>LOCAL_META_NO_MATCH)goto bad;
        if(field(b,end,&at,e.name,LOCAL_NAME_MAX+1,1)||field(b,end,&at,e.steam_name,LOCAL_NAME_MAX+1,1))goto bad;
        if(local_meta_find(m,e.key))goto bad;
        m->entries[m->count++]=e;}
    if(at!=end)goto bad;return 0;
 bad:memset(m->entries,0,LOCAL_META_MAX*sizeof(*m->entries));m->count=0;return -1;
}
int local_meta_load(LocalMeta *m,const char *dir){
    if(!m){errno=EINVAL;return -1;}memset(m,0,sizeof(*m));
    m->entries=memory_calloc(LOCAL_META_MAX,sizeof(*m->entries));if(!m->entries){errno=ENOMEM;return -1;}
    if(!dir){m->ram_only=1;return 0;}
    if(strlen(dir)>=sizeof(m->directory)){local_meta_free(m);errno=EINVAL;return -1;}
    memcpy(m->directory,dir,strlen(dir)+1);
    PrivateStore st;if(private_store_open(&st,dir,LOCAL_META_LOCK)){m->ram_only=1;diag_emit(DIAG_LOCAL_SCAN,15,errno);return 0;}
    unsigned char *b=memory_alloc(LOCAL_META_FILE_MAX);if(!b){private_store_close(&st);local_meta_free(m);errno=ENOMEM;return -1;}
    size_t n=0;int rc=private_store_read(&st,LOCAL_META_FILE,b,LOCAL_META_FILE_MAX,&n),e=errno;
    if(rc==0&&local_meta_decode(m,b,n)){rc=-1;e=EBADMSG;}
    if(rc<0){m->corrupt=1;char from[STORAGE_PATH_MAX+32],to[STORAGE_PATH_MAX+40];
        snprintf(from,sizeof(from),"%s/" LOCAL_META_FILE,dir);snprintf(to,sizeof(to),"%s/" LOCAL_META_FILE ".bad",dir);
        if(rename(from,to))m->ram_only=1;diag_emit(DIAG_LOCAL_SCAN,15,e?e:EBADMSG);}
    memset(b,0,n<LOCAL_META_FILE_MAX?n:LOCAL_META_FILE_MAX);memory_free(b);private_store_close(&st);return 0;
}
int local_meta_save(LocalMeta *m){
    if(!m){errno=EINVAL;return -1;}if(!m->dirty||m->ram_only||!m->directory[0])return 0;
    size_t size=16;for(uint32_t i=0;i<m->count;++i)size+=2+strlen(m->entries[i].key)+22+2+strlen(m->entries[i].name)+2+strlen(m->entries[i].steam_name);
    unsigned char *b=memory_alloc(size);if(!b){errno=ENOMEM;diag_emit(DIAG_LOCAL_SCAN,16,ENOMEM);return -1;}
    memcpy(b,META_MAGIC,4);put32(b+4,META_VERSION);put32(b+8,m->count);size_t at=12;
    for(uint32_t i=0;i<m->count;++i){const LocalMetaEntry *e=&m->entries[i];const char *t[3]={e->key,e->name,e->steam_name};
        for(int k=0;k<3;++k){size_t n=strlen(t[k]);put16(b+at,(uint32_t)n);memcpy(b+at+2,t[k],n);at+=2+n;
            if(!k){put32(b+at,e->appid);b[at+4]=e->source;b[at+5]=e->flags;put64(b+at+6,e->checked_utc);put64(b+at+14,e->updated_utc);at+=22;}}}
    put32(b+at,crc32_of(b,at));at+=4;
    PrivateStore st;int rc=-1,e=0;
    if(!private_store_open(&st,m->directory,LOCAL_META_LOCK)){rc=private_store_write(&st,LOCAL_META_FILE,b,at);e=errno;private_store_close(&st);}else e=errno;
    memset(b,0,size);memory_free(b);if(rc){diag_emit(DIAG_LOCAL_SCAN,16,e);errno=e;return -1;}m->dirty=0;return 0;
}
static int chosen(const LocalMetaEntry *e){return e->name[0]||e->source==LOCAL_MATCH_MANUAL||(e->flags&LOCAL_META_NO_MATCH);}
LocalMetaEntry *local_meta_get(LocalMeta *m,const char *key,uint64_t now){
    if(!m||!m->entries||!key||!key_ok(key)){errno=EINVAL;return NULL;}
    LocalMetaEntry *e=local_meta_find(m,key);if(e)return e;
    if(m->count>=LOCAL_META_MAX){
        /* Eviction: the oldest entry that holds no choice of the player (automatic matches and negative lookups come back). */
        int victim=-1;for(uint32_t i=0;i<m->count;++i)if(!chosen(&m->entries[i])&&(victim<0||m->entries[i].updated_utc<m->entries[victim].updated_utc))victim=(int)i;
        if(victim<0){errno=ENOSPC;return NULL;}
        m->entries[victim]=m->entries[--m->count];m->dirty=1;}
    e=&m->entries[m->count++];memset(e,0,sizeof(*e));memcpy(e->key,key,strlen(key)+1);e->updated_utc=now;m->dirty=1;return e;
}
int local_meta_rekey(LocalMeta *m,const char *old_key,const char *new_key){
    if(!m||!old_key||!new_key||!key_ok(new_key)){errno=EINVAL;return -1;}
    LocalMetaEntry *e=local_meta_find(m,old_key);if(!e)return 0;
    LocalMetaEntry *d=local_meta_find(m,new_key);
    if(d&&d!=e){*d=*e;memcpy(d->key,new_key,strlen(new_key)+1);*e=m->entries[--m->count];}
    else memcpy(e->key,new_key,strlen(new_key)+1);
    m->dirty=1;return 0;
}
int local_meta_copy(LocalMeta *m,const char *from_key,const char *to_key,uint64_t now){
    if(!m||!from_key||!to_key){errno=EINVAL;return -1;}
    LocalMetaEntry *f=local_meta_find(m,from_key);if(!f||!chosen(f))return 0;
    LocalMetaEntry src=*f,*d=local_meta_get(m,to_key,now);if(!d)return -1;
    memcpy(d->name,src.name,sizeof(d->name));d->flags=src.flags;
    if(src.source==LOCAL_MATCH_MANUAL){d->appid=src.appid;d->source=src.source;memcpy(d->steam_name,src.steam_name,sizeof(d->steam_name));}
    d->updated_utc=now;m->dirty=1;return 0;
}
