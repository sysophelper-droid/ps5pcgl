/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(epic): Epic manifest parser (binary and legacy JSON) into a compact model | Parser manifestów Epic (binarny i dawny JSON) do zwartego modelu
 * Epic Games manifest parser (section H, docs/research/DESIGN_H.md §3). Layout facts
 * (header, ManifestMeta, column-wise ChunkDataList/FileManifestList, CustomFields,
 * v24 EncryptedData with AES-256-GCM, FString ANSI/UTF-16, chunk CDN paths, legacy
 * JSON "blob" numbers) follow docs/research/EPIC_RESEARCH.md §3 (Legendary
 * models/manifest.py, models/json_manifest.py); no code was copied.
 * Every section is bounded by its own size field: reading past it is an error,
 * unread trailing bytes (newer minor versions) are skipped. Model memory comes
 * from the managed budget; the legacy JSON tree uses cJSON's heap (≤ 32 MiB body).
 * Decrypted plaintext and secrets are wiped before release. Nothing is logged. */
#include "epic_manifest.h"
#include "steam_crypto.h"
#include "storage_targets.h"
#include "memory_budget.h"
#include "../third_party/cjson/cJSON.h"
#include <mbedtls/gcm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_STDIO
#include "../third_party/miniz/miniz_tinfl.h"

/* Test builds may lower the model limits to exercise them cheaply. */
#ifndef EPIC_MANIFEST_FILE_LIMIT
#define EPIC_MANIFEST_FILE_LIMIT EPIC_MANIFEST_MAX_FILES
#endif
#ifndef EPIC_MANIFEST_CHUNK_LIMIT
#define EPIC_MANIFEST_CHUNK_LIMIT EPIC_MANIFEST_MAX_CHUNKS
#endif
#define STRINGS_LIMIT (256u*1024u*1024u)
#define SCRATCH (EPIC_MANIFEST_MAX_STRING*3u+8u)
#define HEADER_V0 41u
#define HEADER_V22 73u
#define FILE_SIZE_LIMIT (UINT64_C(1)<<40)
#define CHUNK_FILE_LIMIT ((uint64_t)EPIC_MANIFEST_MAX_WINDOW*2u)
#define IV_LIMIT 64u
enum {S_APP,S_BUILD,S_EXE,S_CMD,S_PREREQ_IDS,S_PNAME,S_PPATH,S_PARGS,S_BUILD_ID,S_UPATH,S_UARGS,S_COUNT};

typedef struct {const unsigned char *d;size_t n,at;int bad;} Rd;
typedef struct {
    EpicManifest *m;size_t str_cap,part_cap;int err;
    uint32_t meta[S_COUNT];
    uint32_t *name_off,*link_off,*tag_off,*field_off;
    char scratch[SCRATCH];
} P;

static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static int fail(P *p,int e){if(!p->err)p->err=e;return p->err;}
static uint32_t le32(const unsigned char *b){return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
static int need(Rd *r,size_t k){if(r->bad||r->at>r->n||k>r->n-r->at){r->bad=1;return 0;}return 1;}
static uint8_t rd8(Rd *r){return need(r,1)?r->d[r->at++]:0;}
static uint32_t rd32(Rd *r){if(!need(r,4))return 0;uint32_t v=le32(r->d+r->at);r->at+=4;return v;}
static uint64_t rd64(Rd *r){uint64_t lo=rd32(r);return lo|(uint64_t)rd32(r)<<32;}
static void rdn(Rd *r,void *o,size_t k){if(!need(r,k)){memset(o,0,k);return;}memcpy(o,r->d+r->at,k);r->at+=k;}
static void skip(Rd *r,size_t k){if(need(r,k))r->at+=k;}
static size_t left(const Rd *r){return r->bad||r->at>r->n?0:r->n-r->at;}
static void rd_guid(Rd *r,EpicManifestGuid *g){for(int i=0;i<4;++i)g->v[i]=rd32(r);}
/* Opens a section that starts with its own uint32 size (counted from the size field). */
static int section(P *p,Rd *r,Rd *s,size_t min){
    size_t start=r->at;uint32_t size=rd32(r);
    if(r->bad||size<min||size>r->n-start)return fail(p,EPIC_MANIFEST_E_FORMAT);
    s->d=r->d;s->n=start+size;s->at=r->at;s->bad=0;r->at=start+size;return 0;
}
static int guid_cmp(const EpicManifestGuid *a,const EpicManifestGuid *b){for(int i=0;i<4;++i)if(a->v[i]!=b->v[i])return a->v[i]<b->v[i]?-1:1;return 0;}
static int guid_zero(const EpicManifestGuid *g){return !(g->v[0]|g->v[1]|g->v[2]|g->v[3]);}

/* ---------- string blob (offset 0 is the shared empty string) ---------- */
static int str_add(P *p,const char *s,size_t n,uint32_t *off){
    EpicManifest *m=p->m;if(!n){*off=0;return 0;}
    size_t want=m->strings_size+n+1;if(want>STRINGS_LIMIT)return fail(p,EPIC_MANIFEST_E_LIMIT);
    if(want>p->str_cap){size_t c=p->str_cap;while(c<want)c*=2;if(c>STRINGS_LIMIT)c=STRINGS_LIMIT;
        char *q=memory_alloc(c);if(!q)return fail(p,EPIC_MANIFEST_E_ALLOC);   /* no realloc: old copy is wiped */
        memcpy(q,m->strings,m->strings_size);wipe(m->strings,p->str_cap);memory_free(m->strings);m->strings=q;p->str_cap=c;}
    *off=(uint32_t)m->strings_size;memcpy(m->strings+m->strings_size,s,n);m->strings[m->strings_size+n]=0;m->strings_size+=n+1;return 0;
}
/* Appends ",s" to the string at *off, which must be the last one added. */
static int str_join(P *p,uint32_t *off,const char *s,size_t n){
    if(!n)return 0;if(!*off)return str_add(p,s,n,off);
    uint32_t t;p->m->strings_size--;if(str_add(p,",",1,&t))return p->err;p->m->strings_size--;return str_add(p,s,n,&t);
}
static size_t utf8_put(char *o,uint32_t c){
    if(c<0x80){o[0]=(char)c;return 1;}
    if(c<0x800){o[0]=(char)(0xC0|c>>6);o[1]=(char)(0x80|(c&63));return 2;}
    if(c<0x10000){o[0]=(char)(0xE0|c>>12);o[1]=(char)(0x80|((c>>6)&63));o[2]=(char)(0x80|(c&63));return 3;}
    o[0]=(char)(0xF0|c>>18);o[1]=(char)(0x80|((c>>12)&63));o[2]=(char)(0x80|((c>>6)&63));o[3]=(char)(0x80|(c&63));return 4;
}
/* FString into p->scratch as UTF-8: int32 length incl. terminator; > 0 single-byte
 * (Latin-1, normally ASCII), < 0 UTF-16LE code units. Embedded NUL is rejected. */
static int fstr(P *p,Rd *r,size_t *len){
    int32_t l=(int32_t)rd32(r);*len=0;if(r->bad)return fail(p,EPIC_MANIFEST_E_FORMAT);if(!l)return 0;
    if(l>0){
        size_t n=(size_t)l;if(n>EPIC_MANIFEST_MAX_STRING)return fail(p,EPIC_MANIFEST_E_LIMIT);if(!need(r,n))return fail(p,EPIC_MANIFEST_E_FORMAT);
        const unsigned char *s=r->d+r->at;if(s[n-1])return fail(p,EPIC_MANIFEST_E_FORMAT);size_t o=0;
        for(size_t i=0;i+1<n;++i){if(!s[i])return fail(p,EPIC_MANIFEST_E_FORMAT);o+=utf8_put(p->scratch+o,s[i]);}
        r->at+=n;*len=o;return 0;
    }
    int64_t chars=-(int64_t)l;if(chars>(int64_t)EPIC_MANIFEST_MAX_STRING)return fail(p,EPIC_MANIFEST_E_LIMIT);
    size_t bytes=(size_t)chars*2;if(!need(r,bytes))return fail(p,EPIC_MANIFEST_E_FORMAT);
    const unsigned char *s=r->d+r->at;if(s[bytes-1]||s[bytes-2])return fail(p,EPIC_MANIFEST_E_FORMAT);size_t o=0;
    for(size_t i=0;i+2<bytes;i+=2){
        uint32_t c=s[i]|(uint32_t)s[i+1]<<8;if(!c)return fail(p,EPIC_MANIFEST_E_FORMAT);
        if(c>=0xD800&&c<0xDC00){if(i+4>=bytes)return fail(p,EPIC_MANIFEST_E_FORMAT);uint32_t d=s[i+2]|(uint32_t)s[i+3]<<8;
            if(d<0xDC00||d>0xDFFF)return fail(p,EPIC_MANIFEST_E_FORMAT);c=0x10000+((c-0xD800)<<10)+(d-0xDC00);i+=2;}
        else if(c>=0xDC00&&c<=0xDFFF)return fail(p,EPIC_MANIFEST_E_FORMAT);
        o+=utf8_put(p->scratch+o,c);
    }
    r->at+=bytes;*len=o;return 0;
}
static int fstr_add(P *p,Rd *r,uint32_t *off){size_t n;if(fstr(p,r,&n))return p->err;return str_add(p,p->scratch,n,off);}
static int fstr_join(P *p,Rd *r,uint32_t *off){size_t n;if(fstr(p,r,&n))return p->err;return str_join(p,off,p->scratch,n);}
static int fstr_skip(P *p,Rd *r){size_t n;return fstr(p,r,&n);}

static int inflate_zlib(const unsigned char *in,size_t n,unsigned char *out,size_t expected){
    tinfl_decompressor st;tinfl_init(&st);size_t in_n=n,out_n=expected;
    tinfl_status rc=tinfl_decompress(&st,in,&in_n,out,out,&out_n,TINFL_FLAG_PARSE_ZLIB_HEADER|TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    return rc==TINFL_STATUS_DONE&&in_n==n&&out_n==expected?0:-1;
}
static uint32_t crc32_bytes(const unsigned char *d,size_t n){uint32_t c=~0u;while(n--){c^=*d++;for(int k=0;k<8;++k)c=(c>>1)^(0xEDB88320u&(0u-(c&1)));}return ~c;}
static uint8_t guid_group(const EpicManifestGuid *g){unsigned char b[16];for(int i=0;i<4;++i){b[4*i]=(unsigned char)g->v[i];b[4*i+1]=(unsigned char)(g->v[i]>>8);b[4*i+2]=(unsigned char)(g->v[i]>>16);b[4*i+3]=(unsigned char)(g->v[i]>>24);}return (uint8_t)(crc32_bytes(b,16)%100u);}

/* ---------- chunks ---------- */
static int chunk_cmp(const void *a,const void *b){return guid_cmp(&((const EpicManifestChunk *)a)->guid,&((const EpicManifestChunk *)b)->guid);}
static int sort_chunks(P *p){
    EpicManifest *m=p->m;if(m->chunk_count<2)return 0;
    qsort(m->chunks,m->chunk_count,sizeof(EpicManifestChunk),chunk_cmp);
    for(uint32_t i=1;i<m->chunk_count;++i)if(!guid_cmp(&m->chunks[i-1].guid,&m->chunks[i].guid))return fail(p,EPIC_MANIFEST_E_DUPLICATE);
    if(m->chunk_secrets){
        EpicManifestChunkSecret *s=memory_alloc((size_t)m->chunk_count*sizeof(*s));if(!s)return fail(p,EPIC_MANIFEST_E_ALLOC);
        for(uint32_t i=0;i<m->chunk_count;++i)s[i]=m->chunk_secrets[m->chunks[i].source];
        memory_free(m->chunk_secrets);m->chunk_secrets=s;
    }
    return 0;
}
long epic_manifest_chunk_find(const EpicManifest *m,const EpicManifestGuid *g){
    if(!m||!g)return -1;size_t lo=0,hi=m->chunk_count;
    while(lo<hi){size_t mid=lo+(hi-lo)/2;int c=guid_cmp(&m->chunks[mid].guid,g);if(!c)return (long)mid;if(c<0)lo=mid+1;else hi=mid;}
    return -1;
}
static int add_part(P *p,const EpicManifestGuid *g,uint32_t offset,uint32_t size,uint64_t file_offset){
    EpicManifest *m=p->m;long c=epic_manifest_chunk_find(m,g);
    if(c<0||(uint64_t)offset+size>m->chunks[c].window_size)return fail(p,EPIC_MANIFEST_E_CHUNK);
    if(m->part_count>=EPIC_MANIFEST_MAX_PARTS)return fail(p,EPIC_MANIFEST_E_LIMIT);
    if(m->part_count==p->part_cap){size_t cap=p->part_cap?p->part_cap*2:256;if(cap>EPIC_MANIFEST_MAX_PARTS)cap=EPIC_MANIFEST_MAX_PARTS;
        EpicManifestPart *q=memory_realloc(m->parts,cap*sizeof(*q));if(!q)return fail(p,EPIC_MANIFEST_E_ALLOC);m->parts=q;p->part_cap=cap;}
    EpicManifestPart *t=&m->parts[m->part_count++];t->chunk=(uint32_t)c;t->offset=offset;t->size=size;t->file_offset=file_offset;return 0;
}
static int alloc_files(P *p,uint32_t count){
    EpicManifest *m=p->m;size_t n=count?count:1;
    m->files=memory_calloc(n,sizeof(EpicManifestFile));p->name_off=memory_calloc(n*3,sizeof(uint32_t));
    if(!m->files||!p->name_off)return fail(p,EPIC_MANIFEST_E_ALLOC);
    p->link_off=p->name_off+n;p->tag_off=p->name_off+2*n;m->file_count=count;return 0;
}

/* ---------- binary sections ---------- */
static int read_meta(P *p,Rd *r){
    EpicManifest *m=p->m;Rd s;if(section(p,r,&s,10))return p->err;
    m->data_version=rd8(&s);m->feature_level=rd32(&s);m->is_file_data=rd8(&s);m->app_id=rd32(&s);
    if(s.bad)return fail(p,EPIC_MANIFEST_E_FORMAT);
    if(m->feature_level>EPIC_MANIFEST_MAX_VERSION||m->is_file_data)return fail(p,EPIC_MANIFEST_E_VERSION);
    for(int i=S_APP;i<=S_CMD;++i)if(fstr_add(p,&s,&p->meta[i]))return p->err;
    uint32_t n=rd32(&s);if(s.bad)return fail(p,EPIC_MANIFEST_E_FORMAT);if(n>EPIC_MANIFEST_MAX_FIELDS)return fail(p,EPIC_MANIFEST_E_LIMIT);
    for(uint32_t i=0;i<n;++i)if(fstr_join(p,&s,&p->meta[S_PREREQ_IDS]))return p->err;
    for(int i=S_PNAME;i<=S_PARGS;++i)if(fstr_add(p,&s,&p->meta[i]))return p->err;
    if(m->data_version>=1&&fstr_add(p,&s,&p->meta[S_BUILD_ID]))return p->err;
    if(m->data_version>=2&&(fstr_add(p,&s,&p->meta[S_UPATH])||fstr_add(p,&s,&p->meta[S_UARGS])))return p->err;
    return s.bad?fail(p,EPIC_MANIFEST_E_FORMAT):0;
}
static int read_cdl(P *p,Rd *r){
    EpicManifest *m=p->m;Rd s;if(section(p,r,&s,9))return p->err;
    rd8(&s);uint32_t count=rd32(&s);int v22=m->feature_level>=22;
    if(count>EPIC_MANIFEST_CHUNK_LIMIT)return fail(p,EPIC_MANIFEST_E_LIMIT);
    if((uint64_t)count*(57u+(v22?36u:0u))>left(&s))return fail(p,EPIC_MANIFEST_E_FORMAT);
    m->chunks=memory_calloc(count?count:1,sizeof(EpicManifestChunk));if(!m->chunks)return fail(p,EPIC_MANIFEST_E_ALLOC);m->chunk_count=count;
    if(v22&&!(m->chunk_secrets=memory_calloc(count?count:1,sizeof(EpicManifestChunkSecret))))return fail(p,EPIC_MANIFEST_E_ALLOC);
    EpicManifestChunk *c=m->chunks;
    for(uint32_t i=0;i<count;++i){rd_guid(&s,&c[i].guid);c[i].source=i;c[i].has_sha=1;}
    for(uint32_t i=0;i<count;++i)c[i].hash=rd64(&s);
    for(uint32_t i=0;i<count;++i)rdn(&s,c[i].sha,20);
    for(uint32_t i=0;i<count;++i)c[i].group=rd8(&s);
    for(uint32_t i=0;i<count;++i)if((c[i].window_size=rd32(&s))>EPIC_MANIFEST_MAX_WINDOW)return fail(p,EPIC_MANIFEST_E_LIMIT);
    for(uint32_t i=0;i<count;++i)if((c[i].file_size=rd64(&s))>CHUNK_FILE_LIMIT)return fail(p,EPIC_MANIFEST_E_LIMIT);
    if(v22){
        for(uint32_t i=0;i<count;++i)rd_guid(&s,&m->chunk_secrets[i].secret_guid);
        for(uint32_t i=0;i<count;++i)m->chunk_secrets[i].window_size_compressed=rd32(&s);
        for(uint32_t i=0;i<count;++i)rdn(&s,m->chunk_secrets[i].tag,16);
    }
    if(s.bad)return fail(p,EPIC_MANIFEST_E_FORMAT);
    return sort_chunks(p);
}
static int read_fml(P *p,Rd *r){
    EpicManifest *m=p->m;Rd s;if(section(p,r,&s,9))return p->err;
    uint8_t version=rd8(&s);uint32_t count=rd32(&s);
    if(count>EPIC_MANIFEST_FILE_LIMIT)return fail(p,EPIC_MANIFEST_E_LIMIT);
    if((uint64_t)count*(37u+(version>=1?8u:0u)+(version>=2?32u:0u))>left(&s))return fail(p,EPIC_MANIFEST_E_FORMAT);
    if(alloc_files(p,count))return p->err;EpicManifestFile *f=m->files;
    for(uint32_t i=0;i<count;++i)if(fstr_add(p,&s,&p->name_off[i]))return p->err;
    for(uint32_t i=0;i<count;++i)if(fstr_add(p,&s,&p->link_off[i]))return p->err;
    for(uint32_t i=0;i<count;++i)rdn(&s,f[i].sha,20);
    for(uint32_t i=0;i<count;++i)f[i].flags=rd8(&s);
    for(uint32_t i=0;i<count;++i){
        uint32_t n=rd32(&s);if(s.bad)return fail(p,EPIC_MANIFEST_E_FORMAT);if(n>EPIC_MANIFEST_MAX_TAGS)return fail(p,EPIC_MANIFEST_E_LIMIT);
        for(uint32_t k=0;k<n;++k)if(fstr_join(p,&s,&p->tag_off[i]))return p->err;
    }
    for(uint32_t i=0;i<count;++i){
        uint32_t n=rd32(&s);if(s.bad||(uint64_t)n*28u>left(&s))return fail(p,EPIC_MANIFEST_E_FORMAT);
        f[i].part_first=m->part_count;uint64_t at=0;
        for(uint32_t k=0;k<n;++k){
            size_t start=s.at;uint32_t size=rd32(&s);if(s.bad||size<28||size>s.n-start)return fail(p,EPIC_MANIFEST_E_FORMAT);
            EpicManifestGuid g;rd_guid(&s,&g);uint32_t off=rd32(&s),len=rd32(&s);s.at=start+size;
            if(add_part(p,&g,off,len,at))return p->err;at+=len;if(at>FILE_SIZE_LIMIT)return fail(p,EPIC_MANIFEST_E_LIMIT);
        }
        f[i].part_count=n;f[i].size=at;
    }
    if(version>=1){
        for(uint32_t i=0;i<count;++i)if(rd32(&s))skip(&s,16);
        for(uint32_t i=0;i<count;++i)if(fstr_skip(p,&s))return p->err;
    }
    if(version>=2)skip(&s,(size_t)count*32u);
    return s.bad?fail(p,EPIC_MANIFEST_E_FORMAT):0;
}
static int alloc_fields(P *p,uint32_t count){
    EpicManifest *m=p->m;size_t n=count?count:1;
    m->fields=memory_calloc(n,sizeof(EpicManifestField));p->field_off=memory_calloc(n*2,sizeof(uint32_t));
    if(!m->fields||!p->field_off)return fail(p,EPIC_MANIFEST_E_ALLOC);m->field_count=count;return 0;
}
static int read_fields(P *p,Rd *r){
    Rd s;if(section(p,r,&s,9))return p->err;
    rd8(&s);uint32_t count=rd32(&s);if(count>EPIC_MANIFEST_MAX_FIELDS)return fail(p,EPIC_MANIFEST_E_LIMIT);
    if((uint64_t)count*8u>left(&s))return fail(p,EPIC_MANIFEST_E_FORMAT);
    if(alloc_fields(p,count))return p->err;
    for(uint32_t i=0;i<count;++i)if(fstr_add(p,&s,&p->field_off[2*i]))return p->err;
    for(uint32_t i=0;i<count;++i)if(fstr_add(p,&s,&p->field_off[2*i+1]))return p->err;
    return s.bad?fail(p,EPIC_MANIFEST_E_FORMAT):0;
}
static int read_plain(P *p,Rd *r){
    EpicManifest *m=p->m;
    if(fstr_add(p,r,&p->meta[S_EXE])||fstr_add(p,r,&p->meta[S_CMD]))return p->err;
    uint32_t n=rd32(r);if(r->bad)return fail(p,EPIC_MANIFEST_E_FORMAT);if(n>EPIC_MANIFEST_MAX_FIELDS)return fail(p,EPIC_MANIFEST_E_LIMIT);
    p->meta[S_PREREQ_IDS]=0;for(uint32_t i=0;i<n;++i)if(fstr_join(p,r,&p->meta[S_PREREQ_IDS]))return p->err;
    for(int i=S_PNAME;i<=S_PARGS;++i)if(fstr_add(p,r,&p->meta[i]))return p->err;
    if(fstr_add(p,r,&p->meta[S_UPATH])||fstr_add(p,r,&p->meta[S_UARGS]))return p->err;
    for(uint32_t i=0;i<m->file_count;++i)if(fstr_add(p,r,&p->name_off[i])||fstr_add(p,r,&p->link_off[i]))return p->err;
    return r->bad?fail(p,EPIC_MANIFEST_E_FORMAT):0;
}
static int read_encrypted(P *p,Rd *r,const unsigned char key[32],const unsigned char tag[16]){
    if(p->m->feature_level<24)return fail(p,EPIC_MANIFEST_E_VERSION);
    Rd s;if(section(p,r,&s,9))return p->err;
    /* Legendary's writer counts the size field itself in cipher_size, its reader does not:
     * accept both by clamping to the section end; inner sizes bound the reads. */
    rd8(&s);uint32_t csize=rd32(&s);if(s.bad||(uint64_t)csize>(uint64_t)left(&s)+4u)return fail(p,EPIC_MANIFEST_E_FORMAT);
    Rd c={s.d,csize>left(&s)?s.n:s.at+csize,s.at,0};
    size_t hstart=c.at;uint32_t hsize=rd32(&c);rd32(&c);uint8_t hstored=rd8(&c);uint32_t unc=rd32(&c);rd32(&c);uint32_t ivlen=rd32(&c);
    if(c.bad||!ivlen||ivlen>IV_LIMIT||(hstored&~1u))return fail(p,EPIC_MANIFEST_E_FORMAT);
    unsigned char iv[IV_LIMIT];rdn(&c,iv,ivlen);
    if(c.bad||hsize<c.at-hstart||hsize>c.n-hstart)return fail(p,EPIC_MANIFEST_E_FORMAT);c.at=hstart+hsize;
    uint32_t ctlen=rd32(&c);if(c.bad||!ctlen||ctlen>left(&c))return fail(p,EPIC_MANIFEST_E_FORMAT);
    if((hstored&1)&&(!unc||unc>EPIC_MANIFEST_MAX_DATA))return fail(p,EPIC_MANIFEST_E_LIMIT);
    unsigned char *plain=memory_alloc(ctlen);if(!plain)return fail(p,EPIC_MANIFEST_E_ALLOC);
    mbedtls_gcm_context gcm;mbedtls_gcm_init(&gcm);
    int rc=mbedtls_gcm_setkey(&gcm,MBEDTLS_CIPHER_ID_AES,key,256);
    if(!rc)rc=mbedtls_gcm_auth_decrypt(&gcm,ctlen,iv,ivlen,NULL,0,tag,16,c.d+c.at,plain);
    mbedtls_gcm_free(&gcm);
    if(rc){wipe(plain,ctlen);memory_free(plain);return fail(p,EPIC_MANIFEST_E_DECRYPT);}
    unsigned char *data=plain;size_t size=ctlen;
    if(hstored&1){
        data=memory_alloc(unc);if(!data){wipe(plain,ctlen);memory_free(plain);return fail(p,EPIC_MANIFEST_E_ALLOC);}
        int bad=inflate_zlib(plain,ctlen,data,unc);wipe(plain,ctlen);memory_free(plain);size=unc;
        if(bad){wipe(data,size);memory_free(data);return fail(p,EPIC_MANIFEST_E_INFLATE);}
    }
    Rd pr={data,size,0,0};read_plain(p,&pr);wipe(data,size);memory_free(data);return p->err;
}

/* ---------- legacy JSON ---------- */
/* "Blob": decimal triplets, one byte each, little-endian. */
static int blob_bytes(const cJSON *it,unsigned char *out,size_t max,size_t *len){
    if(!cJSON_IsString(it))return -1;const char *s=it->valuestring;size_t n=strlen(s);
    if(!n||n%3||n/3>max)return -1;
    for(size_t i=0;i<n;i+=3){unsigned v=0;for(int k=0;k<3;++k){char ch=s[i+k];if(ch<'0'||ch>'9')return -1;v=v*10+(unsigned)(ch-'0');}if(v>255)return -1;out[i/3]=(unsigned char)v;}
    *len=n/3;return 0;
}
static int blob_num(const cJSON *it,uint64_t *v){
    unsigned char b[64];size_t n;if(blob_bytes(it,b,sizeof(b),&n))return -1;*v=0;
    for(size_t i=0;i<n;++i){if(i>=8){if(b[i])return -1;continue;}*v|=(uint64_t)b[i]<<(8*i);}return 0;
}
static int hexval(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
static int hex_bytes(const char *s,unsigned char *out,size_t n){
    if(!s||strlen(s)!=2*n)return -1;for(size_t i=0;i<n;++i){int a=hexval(s[2*i]),b=hexval(s[2*i+1]);if(a<0||b<0)return -1;out[i]=(unsigned char)(a*16+b);}return 0;
}
static int hex_guid(const char *s,EpicManifestGuid *g){
    unsigned char b[16];if(hex_bytes(s,b,16))return -1;
    for(int i=0;i<4;++i)g->v[i]=(uint32_t)b[4*i]<<24|(uint32_t)b[4*i+1]<<16|(uint32_t)b[4*i+2]<<8|b[4*i+3];return 0;
}
static int json_str(P *p,const cJSON *it,uint32_t *off,int join){
    if(!it){if(!join)*off=0;return 0;}
    if(!cJSON_IsString(it))return fail(p,EPIC_MANIFEST_E_FORMAT);
    size_t n=strlen(it->valuestring);if(n>EPIC_MANIFEST_MAX_STRING*3u)return fail(p,EPIC_MANIFEST_E_LIMIT);
    return join?str_join(p,off,it->valuestring,n):str_add(p,it->valuestring,n,off);
}
static int json_bool(P *p,const cJSON *it,int *v){
    *v=0;if(!it)return 0;if(cJSON_IsBool(it)){*v=cJSON_IsTrue(it);return 0;}
    if(cJSON_IsString(it)){if(!strcmp(it->valuestring,"true")||!strcmp(it->valuestring,"1")){*v=1;return 0;}if(!strcmp(it->valuestring,"false")||!strcmp(it->valuestring,"0")||!it->valuestring[0])return 0;}
    return fail(p,EPIC_MANIFEST_E_FORMAT);
}
#define JGET(o,k) cJSON_GetObjectItemCaseSensitive(o,k)
static int json_chunks(P *p,const cJSON *root){
    EpicManifest *m=p->m;const cJSON *cfl=JGET(root,"ChunkFilesizeList"),*chl=JGET(root,"ChunkHashList"),*csl=JGET(root,"ChunkShaList"),*dgl=JGET(root,"DataGroupList");
    if(!cJSON_IsObject(cfl)||!cJSON_IsObject(chl)||(csl&&!cJSON_IsObject(csl))||(dgl&&!cJSON_IsObject(dgl)))return fail(p,EPIC_MANIFEST_E_JSON);
    uint32_t count=0;for(const cJSON *c=cfl->child;c;c=c->next)if(++count>EPIC_MANIFEST_CHUNK_LIMIT)return fail(p,EPIC_MANIFEST_E_LIMIT);
    m->chunks=memory_calloc(count?count:1,sizeof(EpicManifestChunk));if(!m->chunks)return fail(p,EPIC_MANIFEST_E_ALLOC);m->chunk_count=count;
    uint32_t i=0;
    for(const cJSON *c=cfl->child;c;c=c->next,++i){
        EpicManifestChunk *k=&m->chunks[i];if(hex_guid(c->string,&k->guid)||blob_num(c,&k->file_size))return fail(p,EPIC_MANIFEST_E_FORMAT);
        if(k->file_size>CHUNK_FILE_LIMIT)return fail(p,EPIC_MANIFEST_E_LIMIT);
        k->window_size=EPIC_MANIFEST_JSON_WINDOW;k->group=guid_group(&k->guid);k->source=i;k->hash=UINT64_MAX;
    }
    if(sort_chunks(p))return p->err;
    uint8_t *seen=memory_calloc(count?count:1,1);if(!seen)return fail(p,EPIC_MANIFEST_E_ALLOC);
    for(const cJSON *c=chl->child;c&&!p->err;c=c->next){
        EpicManifestGuid g;uint64_t v;if(hex_guid(c->string,&g)||blob_num(c,&v)){fail(p,EPIC_MANIFEST_E_FORMAT);break;}
        long k=epic_manifest_chunk_find(m,&g);if(k>=0){m->chunks[k].hash=v;seen[k]=1;}
    }
    for(uint32_t k=0;k<count&&!p->err;++k)if(!seen[k])fail(p,EPIC_MANIFEST_E_JSON);
    memory_free(seen);if(p->err)return p->err;
    if(csl)for(const cJSON *c=csl->child;c;c=c->next){
        EpicManifestGuid g;unsigned char sha[20];if(hex_guid(c->string,&g)||!cJSON_IsString(c)||hex_bytes(c->valuestring,sha,20))return fail(p,EPIC_MANIFEST_E_FORMAT);
        long k=epic_manifest_chunk_find(m,&g);if(k>=0){memcpy(m->chunks[k].sha,sha,20);m->chunks[k].has_sha=1;}
    }
    if(dgl)for(const cJSON *c=dgl->child;c;c=c->next){
        EpicManifestGuid g;uint64_t v;if(hex_guid(c->string,&g)||blob_num(c,&v)||v>255)return fail(p,EPIC_MANIFEST_E_FORMAT);
        long k=epic_manifest_chunk_find(m,&g);if(k>=0)m->chunks[k].group=(uint8_t)v;
    }
    return 0;
}
static int json_files(P *p,const cJSON *root){
    EpicManifest *m=p->m;const cJSON *list=JGET(root,"FileManifestList");if(!cJSON_IsArray(list))return fail(p,EPIC_MANIFEST_E_JSON);
    uint32_t count=0;for(const cJSON *c=list->child;c;c=c->next)if(++count>EPIC_MANIFEST_FILE_LIMIT)return fail(p,EPIC_MANIFEST_E_LIMIT);
    if(alloc_files(p,count))return p->err;uint32_t i=0;
    for(const cJSON *e=list->child;e;e=e->next,++i){
        EpicManifestFile *f=&m->files[i];if(!cJSON_IsObject(e))return fail(p,EPIC_MANIFEST_E_JSON);
        const cJSON *name=JGET(e,"Filename"),*hash=JGET(e,"FileHash"),*parts=JGET(e,"FileChunkParts"),*tags=JGET(e,"InstallTags");
        if(!cJSON_IsString(name)||!hash)return fail(p,EPIC_MANIFEST_E_JSON);
        if(json_str(p,name,&p->name_off[i],0)||json_str(p,JGET(e,"SymlinkTarget"),&p->link_off[i],0))return p->err;
        unsigned char b[64];size_t n;if(blob_bytes(hash,b,sizeof(b),&n))return fail(p,EPIC_MANIFEST_E_FORMAT);
        for(size_t k=20;k<n;++k)if(b[k])return fail(p,EPIC_MANIFEST_E_FORMAT);memcpy(f->sha,b,n<20?n:20);
        int ro,cmp,ex;if(json_bool(p,JGET(e,"bIsReadOnly"),&ro)||json_bool(p,JGET(e,"bIsCompressed"),&cmp)||json_bool(p,JGET(e,"bIsUnixExecutable"),&ex))return p->err;
        f->flags=(uint8_t)(ro|cmp<<1|ex<<2);
        if(tags){if(!cJSON_IsArray(tags))return fail(p,EPIC_MANIFEST_E_FORMAT);uint32_t t=0;
            for(const cJSON *c=tags->child;c;c=c->next){if(++t>EPIC_MANIFEST_MAX_TAGS)return fail(p,EPIC_MANIFEST_E_LIMIT);if(json_str(p,c,&p->tag_off[i],1))return p->err;}}
        if(parts&&!cJSON_IsArray(parts))return fail(p,EPIC_MANIFEST_E_FORMAT);
        f->part_first=m->part_count;uint64_t at=0;uint32_t pc=0;
        if(parts)for(const cJSON *c=parts->child;c;c=c->next){
            const cJSON *g=JGET(c,"Guid");EpicManifestGuid guid;uint64_t off,len;
            if(!cJSON_IsString(g)||hex_guid(g->valuestring,&guid)||blob_num(JGET(c,"Offset"),&off)||blob_num(JGET(c,"Size"),&len)||off>UINT32_MAX||len>UINT32_MAX)return fail(p,EPIC_MANIFEST_E_FORMAT);
            if(add_part(p,&guid,(uint32_t)off,(uint32_t)len,at))return p->err;at+=len;++pc;if(at>FILE_SIZE_LIMIT)return fail(p,EPIC_MANIFEST_E_LIMIT);
        }
        f->part_count=pc;f->size=at;
    }
    return 0;
}
static int parse_json(P *p,const unsigned char *body,size_t size){
    EpicManifest *m=p->m;if(size>EPIC_MANIFEST_MAX_JSON)return fail(p,EPIC_MANIFEST_E_LIMIT);
    cJSON *root=cJSON_ParseWithLength((const char *)body,size);if(!root)return fail(p,EPIC_MANIFEST_E_JSON);
    if(!cJSON_IsObject(root)){cJSON_Delete(root);return fail(p,EPIC_MANIFEST_E_JSON);}
    uint64_t v=13;const cJSON *it=JGET(root,"ManifestFileVersion");int fd=0;
    if(it&&blob_num(it,&v))fail(p,EPIC_MANIFEST_E_FORMAT);
    else if(!v||v>EPIC_MANIFEST_MAX_VERSION)fail(p,EPIC_MANIFEST_E_VERSION);
    else if(!json_bool(p,JGET(root,"bIsFileData"),&fd)&&fd)fail(p,EPIC_MANIFEST_E_VERSION);
    if(!p->err){m->version=m->feature_level=(uint32_t)v;uint64_t app=0;it=JGET(root,"AppID");
        if(it&&(blob_num(it,&app)||app>UINT32_MAX))fail(p,EPIC_MANIFEST_E_FORMAT);m->app_id=(uint32_t)app;}
    static const char *const keys[]={"AppNameString","BuildVersionString","LaunchExeString","LaunchCommand",NULL,"PrereqName","PrereqPath","PrereqArgs"};
    for(int i=S_APP;i<=S_PARGS&&!p->err;++i)if(keys[i])json_str(p,JGET(root,keys[i]),&p->meta[i],0);
    it=JGET(root,"PrereqIds");
    if(!p->err&&it){if(!cJSON_IsArray(it))fail(p,EPIC_MANIFEST_E_FORMAT);uint32_t n=0;
        for(const cJSON *c=it->child;c&&!p->err;c=c->next){if(++n>EPIC_MANIFEST_MAX_FIELDS)fail(p,EPIC_MANIFEST_E_LIMIT);else json_str(p,c,&p->meta[S_PREREQ_IDS],1);}}
    if(!p->err)json_chunks(p,root);
    if(!p->err)json_files(p,root);
    it=JGET(root,"CustomFields");
    if(!p->err&&it){
        if(!cJSON_IsObject(it))fail(p,EPIC_MANIFEST_E_FORMAT);uint32_t n=0;for(const cJSON *c=it->child;c;c=c->next)++n;
        if(!p->err&&n>EPIC_MANIFEST_MAX_FIELDS)fail(p,EPIC_MANIFEST_E_LIMIT);
        if(!p->err&&!alloc_fields(p,n)){uint32_t i=0;for(const cJSON *c=it->child;c&&!p->err;c=c->next,++i){
            size_t kn=strlen(c->string);if(kn>EPIC_MANIFEST_MAX_STRING*3u){fail(p,EPIC_MANIFEST_E_LIMIT);break;}
            if(!str_add(p,c->string,kn,&p->field_off[2*i]))json_str(p,c,&p->field_off[2*i+1],0);}}
    }
    else if(!p->err)alloc_fields(p,0);
    cJSON_Delete(root);return p->err;
}

/* ---------- validation and finishing ---------- */
static void normalize(char *s){for(;*s;++s)if(*s=='\\')*s='/';}
/* Symlink target relative to the link's directory must stay inside the install root.
 * '..' is accepted only before the first named component: "x/../.." could climb out
 * through a symlink x (the lexical depth would not match the real one). Together with
 * the file/directory prefix check in finish() every symlink resolves inside the root. */
static int link_ok(const char *name,const char *t){
    if(!t[0]||t[0]=='/'||strlen(t)>=STORAGE_PATH_MAX)return 0;
    long depth=0;int named=0;for(const char *c=name;*c;++c)if(*c=='/')++depth;
    for(const char *c=t;;){
        const char *e=c;while(*e&&*e!='/')++e;size_t n=(size_t)(e-c);
        if(n==2&&c[0]=='.'&&c[1]=='.'){if(named||--depth<0)return 0;}
        else if(!(n==1&&c[0]=='.')){if(storage_name_component_check(c,n))return 0;named=1;}
        if(!*e)return 1;c=e+1;if(!*c)return 1;   /* trailing '/' tolerated */
    }
}
static int file_cmp(const void *a,const void *b){return strcmp(((const EpicManifestFile *)a)->name,((const EpicManifestFile *)b)->name);}
static int finish(P *p){
    EpicManifest *m=p->m;char *S=m->strings;
    const char **meta[S_COUNT]={&m->app_name,&m->build_version,&m->launch_exe,&m->launch_command,&m->prereq_ids,&m->prereq_name,&m->prereq_path,&m->prereq_args,&m->build_id,&m->uninstall_path,&m->uninstall_args};
    for(int i=0;i<S_COUNT;++i)*meta[i]=S+p->meta[i];
    for(uint32_t i=0;i<m->field_count;++i){m->fields[i].key=S+p->field_off[2*i];m->fields[i].value=S+p->field_off[2*i+1];}
    uint64_t total=0;
    for(uint32_t i=0;i<m->file_count;++i){
        EpicManifestFile *f=&m->files[i];char *name=S+p->name_off[i];normalize(name);
        if(storage_relative_path_check(name))return fail(p,EPIC_MANIFEST_E_PATH);
        f->name=name;f->install_tags=S+p->tag_off[i];f->link_target=NULL;
        if(p->link_off[i]){char *t=S+p->link_off[i];normalize(t);if(!link_ok(name,t))return fail(p,EPIC_MANIFEST_E_PATH);f->link_target=t;}
        total+=f->size;if(total>EPIC_MANIFEST_MAX_INSTALL)return fail(p,EPIC_MANIFEST_E_LIMIT);
    }
    m->install_size=total;
    if(m->file_count>1){qsort(m->files,m->file_count,sizeof(EpicManifestFile),file_cmp);
        for(uint32_t i=1;i<m->file_count;++i)if(!strcmp(m->files[i-1].name,m->files[i].name))return fail(p,EPIC_MANIFEST_E_DUPLICATE);
        /* "x" and "x/y": x cannot be a file and a directory (and a symlink x would redirect x/y). */
        for(uint32_t i=0;i<m->file_count;++i){const char *n=m->files[i].name;
            for(size_t k=0;n[k];++k)if(n[k]=='/'){memcpy(p->scratch,n,k);p->scratch[k]=0;if(epic_manifest_find(m,p->scratch))return fail(p,EPIC_MANIFEST_E_DUPLICATE);}}}
    uint8_t *used=memory_calloc(m->chunk_count?m->chunk_count:1,1);if(!used)return fail(p,EPIC_MANIFEST_E_ALLOC);
    for(uint32_t i=0;i<m->part_count;++i)used[m->parts[i].chunk]=1;
    for(uint32_t i=0;i<m->chunk_count;++i)if(used[i]){++m->referenced_chunks;m->download_size+=m->chunks[i].file_size;}
    memory_free(used);return 0;
}
static int read_header(const unsigned char *b,size_t n,EpicManifestHeader *h){
    memset(h,0,sizeof(*h));if(!b||!n)return EPIC_MANIFEST_E_ARGS;
    size_t at=0;if(n>=3&&b[0]==0xEF&&b[1]==0xBB&&b[2]==0xBF)at=3;
    while(at<n&&(b[at]==' '||b[at]=='\t'||b[at]=='\r'||b[at]=='\n'))++at;
    if(at<n&&b[at]=='{'){h->format=EPIC_MANIFEST_JSON;return 0;}
    if(n<HEADER_V0||le32(b)!=EPIC_MANIFEST_MAGIC)return EPIC_MANIFEST_E_MAGIC;
    h->format=EPIC_MANIFEST_BINARY;h->header_size=le32(b+4);h->stored_as=b[36];h->version=le32(b+37);
    if(!h->version||h->version>EPIC_MANIFEST_MAX_VERSION)return EPIC_MANIFEST_E_VERSION;
    size_t min=h->version>=22?HEADER_V22:HEADER_V0;
    if(h->header_size<min||h->header_size>n||(h->stored_as&~3u)||((h->stored_as&EPIC_STORED_ENCRYPTED)&&h->version<22))return EPIC_MANIFEST_E_HEADER;
    if(h->version>=22)for(int i=0;i<4;++i)h->secret_guid.v[i]=le32(b+41+4*i);
    return 0;
}
int epic_manifest_probe(const unsigned char *body,size_t size,EpicManifestHeader *out){
    EpicManifestHeader h;int rc=read_header(body,size,&h);if(out)*out=h;return rc;
}
static int parse_binary(P *p,const unsigned char *body,size_t size,const EpicManifestHeader *h,const EpicManifestSecret *secrets,size_t secret_count){
    EpicManifest *m=p->m;uint32_t unc=le32(body+8),comp=le32(body+12);size_t payload=size-h->header_size;
    memcpy(m->data_sha,body+16,20);m->secret_guid=h->secret_guid;
    const unsigned char *key=NULL;
    if(h->stored_as&EPIC_STORED_ENCRYPTED){
        for(size_t i=0;i<secret_count&&!key;++i)if(!guid_cmp(&secrets[i].guid,&h->secret_guid))key=secrets[i].key;
        if(!key)return fail(p,EPIC_MANIFEST_E_KEY);
    }
    if(!unc||unc>EPIC_MANIFEST_MAX_DATA)return fail(p,unc?EPIC_MANIFEST_E_LIMIT:EPIC_MANIFEST_E_HEADER);
    const unsigned char *data=body+h->header_size;unsigned char *owned=NULL;
    if(h->stored_as&EPIC_STORED_COMPRESSED){
        if(payload!=comp)return fail(p,EPIC_MANIFEST_E_HEADER);
        if(!(owned=memory_alloc(unc)))return fail(p,EPIC_MANIFEST_E_ALLOC);
        if(inflate_zlib(data,payload,owned,unc)){memory_free(owned);return fail(p,EPIC_MANIFEST_E_INFLATE);}
        data=owned;
    }else if(payload!=unc)return fail(p,EPIC_MANIFEST_E_HEADER);
    static const unsigned char zero[20];unsigned char sha[20];
    if(steam_sha1(data,unc,sha))fail(p,EPIC_MANIFEST_E_ALLOC);
    else if(memcmp(sha,m->data_sha,20)&&(owned||memcmp(m->data_sha,zero,20)))fail(p,EPIC_MANIFEST_E_HASH);
    if(!p->err){
        Rd r={data,unc,0,0};
        if(!read_meta(p,&r)&&!read_cdl(p,&r)&&!read_fml(p,&r)&&!read_fields(p,&r)&&(h->stored_as&EPIC_STORED_ENCRYPTED))
            read_encrypted(p,&r,key,body+57);
    }
    if(owned)memory_free(owned);
    return p->err;
}
int epic_manifest_parse(const unsigned char *body,size_t size,const EpicManifestSecret *secrets,size_t secret_count,EpicManifest *out){
    if(!out)return EPIC_MANIFEST_E_ARGS;memset(out,0,sizeof(*out));
    if(!body||!size||size>EPIC_MANIFEST_MAX_BYTES||(secret_count&&!secrets))return EPIC_MANIFEST_E_ARGS;
    EpicManifestHeader h;int rc=read_header(body,size,&h);if(rc)return rc;
    P *p=memory_calloc(1,sizeof(P));if(!p)return EPIC_MANIFEST_E_ALLOC;
    p->m=out;out->format=h.format;out->version=h.version;out->stored_as=h.stored_as;
    if(steam_sha1(body,size,out->body_sha))fail(p,EPIC_MANIFEST_E_ALLOC);
    else if(!(out->strings=memory_alloc(p->str_cap=4096)))fail(p,EPIC_MANIFEST_E_ALLOC);
    else{out->strings[0]=0;out->strings_size=1;
        if(h.format==EPIC_MANIFEST_JSON)parse_json(p,body,size);else parse_binary(p,body,size,&h,secrets,secret_count);}
    if(!p->err)finish(p);
    rc=p->err;
    if(p->name_off)memory_free(p->name_off);
    if(p->field_off)memory_free(p->field_off);
    wipe(p,sizeof(*p));memory_free(p);
    if(rc)epic_manifest_free(out);
    return rc;
}
void epic_manifest_free(EpicManifest *m){
    if(!m)return;
    if(m->strings){wipe(m->strings,m->strings_size);memory_free(m->strings);}
    if(m->files)memory_free(m->files);
    if(m->chunks)memory_free(m->chunks);
    if(m->chunk_secrets)memory_free(m->chunk_secrets);
    if(m->parts)memory_free(m->parts);
    if(m->fields)memory_free(m->fields);
    memset(m,0,sizeof(*m));
}
const EpicManifestFile *epic_manifest_find(const EpicManifest *m,const char *name){
    if(!m||!name)return NULL;size_t lo=0,hi=m->file_count;
    while(lo<hi){size_t mid=lo+(hi-lo)/2;int c=strcmp(m->files[mid].name,name);if(!c)return &m->files[mid];if(c<0)lo=mid+1;else hi=mid;}
    return NULL;
}

/* ---------- secrets, paths ---------- */
int epic_manifest_secret_parse(const char *id_hex,const char *key_hex,EpicManifestSecret *out){
    if(!out)return EPIC_MANIFEST_E_ARGS;memset(out,0,sizeof(*out));
    if(hex_guid(id_hex,&out->guid)||hex_bytes(key_hex,out->key,32)){epic_manifest_secret_wipe(out);return EPIC_MANIFEST_E_ARGS;}
    return 0;
}
void epic_manifest_secret_wipe(EpicManifestSecret *s){if(s)wipe(s,sizeof(*s));}
void epic_manifest_guid_hex(const EpicManifestGuid *g,char out[33]){
    static const char h[]="0123456789ABCDEF";for(int i=0;i<4;++i)for(int k=0;k<8;++k)out[8*i+k]=h[(g->v[i]>>(28-4*k))&15];out[32]=0;
}
static size_t b64url(const unsigned char *d,size_t n,char *o){
    static const char t[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";size_t k=0;
    for(size_t i=0;i<n;i+=3){uint32_t v=(uint32_t)d[i]<<16|(i+1<n?(uint32_t)d[i+1]<<8:0)|(i+2<n?d[i+2]:0);
        o[k++]=t[v>>18];o[k++]=t[(v>>12)&63];if(i+1<n)o[k++]=t[(v>>6)&63];if(i+2<n)o[k++]=t[v&63];}
    o[k]=0;return k;
}
static void guid_le(const EpicManifestGuid *g,unsigned char b[16]){for(int i=0;i<4;++i)for(int k=0;k<4;++k)b[4*i+k]=(unsigned char)(g->v[i]>>(8*k));}
int epic_manifest_chunk_path(const EpicManifest *m,uint32_t index,char *out,size_t cap){
    if(!m||!out||index>=m->chunk_count)return -1;const EpicManifestChunk *c=&m->chunks[index];uint32_t fl=m->feature_level;
    const char *dir=fl>=22?"ChunksV5":fl>=15?"ChunksV4":fl>=6?"ChunksV3":fl>=3?"ChunksV2":"Chunks";
    char buf[160];int n;static const char h[]="0123456789ABCDEF";
    if(fl>=22){
        char sec[32],hash[16],guid[32];unsigned char b[16];
        const EpicManifestGuid *sg=m->chunk_secrets?&m->chunk_secrets[index].secret_guid:NULL;
        if(!sg||guid_zero(sg))memcpy(sec,"plain",6);else{guid_le(sg,b);b64url(b,16,sec);}
        for(int k=0;k<8;++k)b[k]=(unsigned char)(c->hash>>(8*k));b64url(b,8,hash);
        guid_le(&c->guid,b);b64url(b,16,guid);
        n=snprintf(buf,sizeof(buf),"%s/%s/%02u/%s_%s.chunk",dir,sec,(unsigned)c->group,hash,guid);
    }else{
        char hash[17],guid[33];for(int k=0;k<16;++k)hash[k]=h[(c->hash>>(60-4*k))&15];hash[16]=0;epic_manifest_guid_hex(&c->guid,guid);
        n=snprintf(buf,sizeof(buf),"%s/%02u/%s_%s.chunk",dir,(unsigned)c->group,hash,guid);
    }
    if(n<0||(size_t)n>=cap)return -1;memcpy(out,buf,(size_t)n+1);return n;
}

/* ---------- install / update plan ---------- */
static int fold_cmp(const void *a,const void *b){return storage_name_compare_fold(*(const char *const *)a,*(const char *const *)b);}
void epic_manifest_plan_free(EpicManifestPlan *plan){
    if(!plan)return;if(plan->file_action)memory_free(plan->file_action);if(plan->chunk_needed)memory_free(plan->chunk_needed);
    if(plan->removed)memory_free(plan->removed);memset(plan,0,sizeof(*plan));
}
int epic_manifest_plan(const EpicManifest *m,const EpicManifest *old,EpicManifestPlan *plan){
    if(!plan)return EPIC_MANIFEST_E_ARGS;memset(plan,0,sizeof(*plan));if(!m)return EPIC_MANIFEST_E_ARGS;
    plan->file_action=memory_calloc(m->file_count?m->file_count:1,1);plan->chunk_needed=memory_calloc(m->chunk_count?m->chunk_count:1,1);
    if(!plan->file_action||!plan->chunk_needed){epic_manifest_plan_free(plan);return EPIC_MANIFEST_E_ALLOC;}
    for(uint32_t i=0;i<m->file_count;++i){
        const EpicManifestFile *f=&m->files[i],*o=old?epic_manifest_find(old,f->name):NULL;plan->install_bytes+=f->size;
        int same=o&&o->size==f->size&&o->flags==f->flags&&!memcmp(o->sha,f->sha,20)&&(!o->link_target==!f->link_target)&&(!f->link_target||!strcmp(o->link_target,f->link_target));
        if(same)continue;
        plan->file_action[i]=EPIC_PLAN_WRITE;++plan->write_count;plan->write_bytes+=f->size;
        for(uint32_t k=0;k<f->part_count;++k)plan->chunk_needed[m->parts[f->part_first+k].chunk]=1;
    }
    for(uint32_t i=0;i<m->chunk_count;++i)if(plan->chunk_needed[i]){++plan->needed_chunks;plan->download_bytes+=m->chunks[i].file_size;}
    if(old){
        for(uint32_t i=0;i<old->file_count;++i)if(!epic_manifest_find(m,old->files[i].name))++plan->removed_count;
        if(!(plan->removed=memory_calloc(plan->removed_count?plan->removed_count:1,sizeof(uint32_t)))){epic_manifest_plan_free(plan);return EPIC_MANIFEST_E_ALLOC;}
        uint32_t k=0;for(uint32_t i=0;i<old->file_count;++i)if(!epic_manifest_find(m,old->files[i].name))plan->removed[k++]=i;
    }
    if(m->file_count>1){
        const char **names=memory_alloc((size_t)m->file_count*sizeof(*names));if(!names){epic_manifest_plan_free(plan);return EPIC_MANIFEST_E_ALLOC;}
        for(uint32_t i=0;i<m->file_count;++i)names[i]=m->files[i].name;
        qsort(names,m->file_count,sizeof(*names),fold_cmp);
        for(uint32_t i=1;i<m->file_count;++i)if(!storage_name_compare_fold(names[i-1],names[i]))++plan->fold_conflicts;
        /* "Data" (file) and "data/x": same exFAT entry used as file and directory. */
        char dir[STORAGE_PATH_MAX];
        for(uint32_t i=0;i<m->file_count;++i){const char *n=m->files[i].name;
            for(size_t k=0;n[k]&&k<sizeof(dir);++k)if(n[k]=='/'){memcpy(dir,n,k);dir[k]=0;const char *key=dir;
                if(bsearch(&key,names,m->file_count,sizeof(*names),fold_cmp)){++plan->fold_conflicts;break;}}}
        memory_free(names);
    }
    return 0;
}
