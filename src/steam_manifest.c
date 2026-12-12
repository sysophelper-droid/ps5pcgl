/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(steam): Steam depot manifest v5 parser | Parser manifestów depotów Steam v5
 * Steam depot manifest v5 parser (task 41). Format facts (section magics,
 * ContentManifest* protobuf fields, payload CRC, filename encryption) follow
 * docs/research/STEAM_DEPOT_PROTOCOL.md §4 (SteamKit 2049844f
 * DepotManifest.cs, SteamDatabase/Protobufs content_manifest.proto);
 * no code was copied. The ZIP entry is inflated as a stream through a 32 KiB
 * window: only the compact model (files, chunks, names) is kept in memory.
 * Diagnostics: depot.stage 20 (files) / depot.failed 20 (reason) —
 * reason table in docs/STEAM_DEPOTS.md. */
#include "steam_manifest.h"
#include "steam_crypto.h"
#include "steam_wire.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <string.h>
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_STDIO
#include "../third_party/miniz/miniz_tinfl.h"

#define MAGIC_PAYLOAD 0x71F617D0u
#define MAGIC_METADATA 0x1F4812BEu
#define MAGIC_SIGNATURE 0x1B81B817u
#define MAGIC_END 0x32C415ABu
#define MAGIC_STEAM3_V4 0x16349781u
/* Test builds may lower the model limits to exercise them cheaply. */
#ifndef STEAM_MANIFEST_FILE_LIMIT
#define STEAM_MANIFEST_FILE_LIMIT STEAM_MANIFEST_MAX_FILES
#endif
#ifndef STEAM_MANIFEST_CHUNK_LIMIT
#define STEAM_MANIFEST_CHUNK_LIMIT STEAM_MANIFEST_MAX_CHUNKS
#endif
#define INFLATED_LIMIT (1024u*1024u*1024u)  /* decompressed manifest stream (streamed, never held: 1 GiB since L2) */
#define MAPPING_LIMIT (16u*1024u*1024u)     /* one FileMapping message */
#define METADATA_LIMIT 4096u
#define SIGNATURE_LIMIT 65536u
#define NAME_RAW_LIMIT 4096u                /* stored name (base64 when encrypted) */
#define PATH_LIMIT 1024u                    /* decoded UTF-8 path, bytes */
#define COMPONENT_LIMIT 255u
#define CHUNK_SIZE_LIMIT (32u*1024u*1024u)
#define FILE_SIZE_LIMIT (UINT64_C(1)<<50)
enum {R_ARGS=1,R_ZIP,R_INFLATE,R_SECTIONS,R_PAYLOAD,R_METADATA,R_LIMIT,R_DECRYPT,R_PATH,R_CHUNKS,R_DUPLICATE,R_CRC,R_ALLOC};

typedef struct {size_t name,name_len,link,link_len;} NameRef;
typedef struct {
    /* decompressed byte source */
    const unsigned char *in;size_t in_left;int stored,done;
    tinfl_decompressor *inflator;unsigned char *dict;size_t dict_at;
    const unsigned char *window;size_t avail;
    uint64_t produced,expected;uint32_t crc,section_crc;int section_on;uint32_t table[256];
    /* model under construction */
    SteamManifest *m;size_t file_cap,chunk_cap,string_cap;NameRef *refs;
    unsigned char *mapping;size_t mapping_cap;
    uint64_t meta_original,meta_compressed;uint32_t crc_encrypted,crc_clear,payload_crc;
    int reason;
} Parser;

static int bad(Parser *p,int reason){if(!p->reason)p->reason=reason;return -1;}
static uint32_t crc_update(const uint32_t *t,uint32_t c,const unsigned char *d,size_t n){c=~c;while(n--)c=(c>>8)^t[(c^*d++)&255];return ~c;}

/* ---------- byte source: stored or raw-deflate ZIP entry ---------- */
/* 0 = bytes available in window, 1 = clean end, -1 = corrupt. */
static int fill(Parser *p){
    if(p->done)return 1;
    if(p->stored){
        if(!p->in_left){p->done=1;return 1;}
        p->window=p->in;p->avail=p->in_left;p->in+=p->in_left;p->in_left=0;
    }else{
        size_t in_n=p->in_left,out_n=TINFL_LZ_DICT_SIZE-p->dict_at;
        tinfl_status st=tinfl_decompress(p->inflator,p->in,&in_n,p->dict,p->dict+p->dict_at,&out_n,0);
        p->in+=in_n;p->in_left-=in_n;
        if(st<0)return bad(p,R_INFLATE);
        if(st==TINFL_STATUS_DONE)p->done=1;
        if(!out_n)return st==TINFL_STATUS_DONE?1:bad(p,R_INFLATE);
        p->window=p->dict+p->dict_at;p->avail=out_n;p->dict_at=(p->dict_at+out_n)&(TINFL_LZ_DICT_SIZE-1);
    }
    p->produced+=p->avail;if(p->produced>p->expected)return bad(p,R_ZIP);
    p->crc=crc_update(p->table,p->crc,p->window,p->avail);return 0;
}
static int src_read(Parser *p,unsigned char *out,size_t n){
    while(n){
        if(!p->avail){int r=fill(p);if(r)return r<0?-1:bad(p,R_SECTIONS);}
        size_t k=n<p->avail?n:p->avail;
        if(out){memcpy(out,p->window,k);out+=k;}
        if(p->section_on)p->section_crc=crc_update(p->table,p->section_crc,p->window,k);
        p->window+=k;p->avail-=k;n-=k;
    }
    return 0;
}
static int src_u32(Parser *p,uint32_t *v){unsigned char b[4];if(src_read(p,b,4))return -1;*v=steam_le32(b);return 0;}
static int src_var(Parser *p,uint64_t *v,size_t *used){
    *v=0;for(unsigned i=0;i<10;++i){unsigned char b;if(src_read(p,&b,1))return -1;++*used;if(i==9&&b>1)return bad(p,R_PAYLOAD);*v|=(uint64_t)(b&127)<<(7*i);if(!(b&128))return 0;}
    return bad(p,R_PAYLOAD);
}

/* ---------- ZIP wrapper (single entry, stored or deflate) ---------- */
static uint16_t le16(const unsigned char *b){return (uint16_t)(b[0]|b[1]<<8);}
static int zip_entry(Parser *p,const unsigned char *body,size_t size){
    if(size<22)return bad(p,R_ZIP);
    size_t eocd=SIZE_MAX,lowest=size-22>65535?size-22-65535:0;
    for(size_t at=size-22+1;at-->lowest;)if(steam_le32(body+at)==0x06054b50u&&at+22+le16(body+at+20)==size){eocd=at;break;}
    if(eocd==SIZE_MAX)return bad(p,R_ZIP);
    const unsigned char *e=body+eocd;uint32_t cd_size=steam_le32(e+12),cd_at=steam_le32(e+16);
    if(le16(e+4)||le16(e+6)||le16(e+8)!=1||le16(e+10)!=1||cd_at>eocd||cd_size!=eocd-cd_at||cd_size<46)return bad(p,R_ZIP);
    const unsigned char *c=body+cd_at;
    if(steam_le32(c)!=0x02014b50u)return bad(p,R_ZIP);
    unsigned flags=le16(c+8),method=le16(c+10);uint32_t crc=steam_le32(c+16),packed=steam_le32(c+20),plain=steam_le32(c+24);
    size_t name=le16(c+28),extra=le16(c+30),comment=le16(c+32);uint32_t local=steam_le32(c+42);
    if((flags&1)||(flags&64)||(method!=0&&method!=8)||le16(c+34)||46+name+extra+comment!=cd_size||packed==0xffffffffu||plain==0xffffffffu||local==0xffffffffu)return bad(p,R_ZIP);
    if(local>cd_at||cd_at-local<30)return bad(p,R_ZIP);
    const unsigned char *l=body+local;
    if(steam_le32(l)!=0x04034b50u||le16(l+8)!=method||(le16(l+6)&1))return bad(p,R_ZIP);
    size_t data=(size_t)local+30+le16(l+26)+le16(l+28);
    if(data>cd_at||packed>cd_at-data||(method==0&&packed!=plain)||plain>INFLATED_LIMIT)return bad(p,R_ZIP);
    p->in=body+data;p->in_left=packed;p->stored=method==0;p->expected=plain;p->crc=crc; /* expected CRC; replaced below */
    return 0;
}

/* ---------- payload: FileMapping / ChunkData ---------- */
static int grow(void **block,size_t *cap,size_t need,size_t unit,size_t first){
    if(need<=*cap)return 0;size_t next=*cap?*cap:first;while(next<need){if(next>SIZE_MAX/2/unit)return -1;next*=2;}
    void *grown=memory_realloc(*block,next*unit);if(!grown)return -1;*block=grown;*cap=next;return 0;
}
static int store(Parser *p,SteamSlice text,size_t *offset){
    SteamManifest *m=p->m;size_t need=m->strings_size+text.size+1;
    if(need<m->strings_size)return bad(p,R_LIMIT);
    if(need>p->string_cap){size_t cap=p->string_cap;if(grow((void **)&m->strings,&cap,need,1,65536))return bad(p,R_ALLOC);p->string_cap=cap;}
    memcpy(m->strings+m->strings_size,text.data,text.size);m->strings[m->strings_size+text.size]=0;*offset=m->strings_size;m->strings_size=need;return 0;
}
static int chunk(Parser *p,SteamSlice bytes){
    SteamManifest *m=p->m;if(m->chunk_count>=STEAM_MANIFEST_CHUNK_LIMIT)return bad(p,R_LIMIT);
    if(grow((void **)&m->chunks,&p->chunk_cap,(size_t)m->chunk_count+1,sizeof(SteamChunkRef),1024))return bad(p,R_ALLOC);
    SteamChunkRef c={0};unsigned seen=0;SteamReader r;sr_init(&r,bytes);
    while(sr_next(&r)>0){
        if(r.field>=1&&r.field<=5){if(seen&(1u<<r.field))return bad(p,R_PAYLOAD);seen|=1u<<r.field;}
        if(r.field==1){if(r.wire!=2||r.bytes.size!=20)return bad(p,R_PAYLOAD);memcpy(c.sha,r.bytes.data,20);}
        else if(r.field==2){if(r.wire!=5)return bad(p,R_PAYLOAD);c.checksum=(uint32_t)r.number;}
        else if(r.field==3){if(r.wire!=0)return bad(p,R_PAYLOAD);c.offset=r.number;}
        else if(r.field==4){if(r.wire!=0||!r.number||r.number>CHUNK_SIZE_LIMIT)return bad(p,R_PAYLOAD);c.size_original=(uint32_t)r.number;}
        else if(r.field==5){if(r.wire!=0||!r.number||r.number>CHUNK_SIZE_LIMIT)return bad(p,R_PAYLOAD);c.size_compressed=(uint32_t)r.number;}
    }
    if(r.error||!(seen&2)||!(seen&16)||!(seen&32))return bad(p,R_PAYLOAD);
    m->chunks[m->chunk_count++]=c;return 0;
}
static int mapping(Parser *p,SteamSlice bytes){
    SteamManifest *m=p->m;if(m->file_count>=STEAM_MANIFEST_FILE_LIMIT)return bad(p,R_LIMIT);
    size_t files=p->file_cap;
    if(grow((void **)&m->files,&files,(size_t)m->file_count+1,sizeof(SteamManifestFile),256))return bad(p,R_ALLOC);
    if(files!=p->file_cap){size_t refs=p->file_cap;if(grow((void **)&p->refs,&refs,files,sizeof(NameRef),256))return bad(p,R_ALLOC);}
    p->file_cap=files;
    SteamManifestFile f={0};NameRef ref={0};SteamSlice name={0},link={0};unsigned seen=0;f.chunk_first=m->chunk_count;
    SteamReader r;sr_init(&r,bytes);
    while(sr_next(&r)>0){
        if(r.field>=1&&r.field<=7&&r.field!=6){if(seen&(1u<<r.field))return bad(p,R_PAYLOAD);seen|=1u<<r.field;}
        if(r.field==1){if(r.wire!=2)return bad(p,R_PAYLOAD);name=r.bytes;}
        else if(r.field==2){if(r.wire!=0||r.number>FILE_SIZE_LIMIT)return bad(p,R_PAYLOAD);f.size=r.number;}
        else if(r.field==3){if(r.wire!=0||r.number>UINT32_MAX)return bad(p,R_PAYLOAD);f.flags=(uint32_t)r.number;}
        else if(r.field==4){if(r.wire!=2||(r.bytes.size&&r.bytes.size!=20))return bad(p,R_PAYLOAD);}
        else if(r.field==5){if(r.wire!=2||(r.bytes.size&&r.bytes.size!=20))return bad(p,R_PAYLOAD);if(r.bytes.size)memcpy(f.sha_content,r.bytes.data,20);}
        else if(r.field==6){if(r.wire!=2)return bad(p,R_PAYLOAD);if(chunk(p,r.bytes))return -1;}
        else if(r.field==7){if(r.wire!=2)return bad(p,R_PAYLOAD);link=r.bytes;}
    }
    if(r.error||!name.size||name.size>NAME_RAW_LIMIT||link.size>NAME_RAW_LIMIT)return bad(p,R_PAYLOAD);
    f.chunk_count=m->chunk_count-f.chunk_first;
    if((f.flags&STEAM_FILE_DIRECTORY)&&(f.chunk_count||f.size))return bad(p,R_CHUNKS);
    if(store(p,name,&ref.name))return -1;ref.name_len=name.size;
    if(link.size){if(store(p,link,&ref.link))return -1;ref.link_len=link.size;}
    p->refs[m->file_count]=ref;m->files[m->file_count++]=f;return 0;
}
static int payload(Parser *p,uint32_t length){
    size_t used=0;
    while(used<length){
        uint64_t tag,n;if(src_var(p,&tag,&used)||used>length)return bad(p,R_PAYLOAD);
        unsigned wire=(unsigned)(tag&7);if(!(tag>>3)||(tag>>3)>536870911u)return bad(p,R_PAYLOAD);
        if(wire==2){
            if(src_var(p,&n,&used)||used>length||n>length-used)return bad(p,R_PAYLOAD);used+=(size_t)n;
            if((tag>>3)==1){
                if(n>MAPPING_LIMIT)return bad(p,R_LIMIT);
                if(grow((void **)&p->mapping,&p->mapping_cap,(size_t)n?(size_t)n:1,1,4096))return bad(p,R_ALLOC);
                if(src_read(p,p->mapping,(size_t)n)||mapping(p,(SteamSlice){p->mapping,(size_t)n}))return -1;
            }else if(src_read(p,NULL,(size_t)n))return -1;
        }else if(wire==0){if(src_var(p,&n,&used)||used>length)return bad(p,R_PAYLOAD);}
        else if(wire==1||wire==5){size_t k=wire==1?8:4;if(k>length-used||src_read(p,NULL,k))return bad(p,R_PAYLOAD);used+=k;}
        else return bad(p,R_PAYLOAD);
    }
    return 0;
}
static int metadata(Parser *p,SteamSlice b){
    SteamManifest *m=p->m;uint64_t depot=0,gid=0,created=0,encrypted=0,original=0,compressed=0,crc_e=0,crc_c=0,unique=0;
    if(!sr_valid(b)||sr_u64(b,1,&depot)<0||sr_u64(b,2,&gid)<0||sr_u64(b,3,&created)<0||sr_u64(b,4,&encrypted)<0||sr_u64(b,5,&original)<0||
       sr_u64(b,6,&compressed)<0||sr_u64(b,7,&unique)<0||sr_u64(b,8,&crc_e)<0||sr_u64(b,9,&crc_c)<0)return bad(p,R_METADATA);
    if(!depot||depot>UINT32_MAX||!gid||encrypted>1||crc_e>UINT32_MAX||crc_c>UINT32_MAX||created>UINT32_MAX)return bad(p,R_METADATA);
    m->depot_id=(uint32_t)depot;m->gid=gid;m->creation_time=created;m->filenames_encrypted=(uint8_t)encrypted;
    p->meta_original=original;p->meta_compressed=compressed;p->crc_encrypted=(uint32_t)crc_e;p->crc_clear=(uint32_t)crc_c;return 0;
}
static int sections(Parser *p){
    unsigned seen=0;unsigned char small[METADATA_LIMIT];
    for(;;){
        uint32_t magic,length;if(src_u32(p,&magic))return bad(p,R_SECTIONS);
        if(magic==MAGIC_END)break;
        unsigned bit=magic==MAGIC_PAYLOAD?1:magic==MAGIC_METADATA?2:magic==MAGIC_SIGNATURE?4:0;
        if(!bit||(seen&bit))return bad(p,R_SECTIONS); /* unknown, legacy Steam3 v4 or repeated */
        seen|=bit;if(src_u32(p,&length))return bad(p,R_SECTIONS);
        if(length>p->expected-p->produced+p->avail)return bad(p,R_SECTIONS);
        if(bit==1){
            unsigned char raw[4];steam_put32(raw,length);p->section_crc=crc_update(p->table,0,raw,4);p->section_on=1;
            int rc=payload(p,length);p->section_on=0;if(rc)return -1;p->payload_crc=p->section_crc;
        }else if(bit==2){
            if(length>METADATA_LIMIT)return bad(p,R_METADATA);
            if(src_read(p,small,length)||metadata(p,(SteamSlice){small,length}))return bad(p,R_METADATA);
        }else{if(length>SIGNATURE_LIMIT||src_read(p,NULL,length))return bad(p,R_SECTIONS);}
    }
    if(seen!=7)return bad(p,R_SECTIONS);
    /* Nothing may follow END; the ZIP size and CRC must match exactly. */
    if(p->avail||fill(p)!=1)return bad(p,R_SECTIONS);
    if(p->in_left||p->produced!=p->expected)return bad(p,R_ZIP);
    return 0;
}

/* ---------- names ---------- */
static int b64_value(unsigned char c){return c>='A'&&c<='Z'?c-'A':c>='a'&&c<='z'?c-'a'+26:c>='0'&&c<='9'?c-'0'+52:c=='+'?62:c=='/'?63:-1;}
static int base64(const unsigned char *in,size_t n,unsigned char *out,size_t cap,size_t *size){
    uint32_t acc=0;unsigned bits=0,count=0,pad=0;size_t o=0;
    for(size_t i=0;i<n;++i){
        unsigned char c=in[i];if(c=='\r'||c=='\n')continue;
        ++count;if(c=='='){++pad;continue;}
        int v=b64_value(c);if(v<0||pad)return -1;
        acc=(acc<<6)|(uint32_t)v;bits+=6;if(bits>=8){bits-=8;if(o>=cap)return -1;out[o++]=(unsigned char)(acc>>bits);}
    }
    if(count%4||pad>2||(acc&((1u<<bits)-1u)))return -1;
    *size=o;return 0;
}
static int utf8_text(const unsigned char *s,size_t n){
    for(size_t i=0;i<n;){
        unsigned c=s[i];if(c<0x80){if(c<32||c==127)return 0;++i;continue;}
        unsigned len=c>=0xc2&&c<=0xdf?2:c>=0xe0&&c<=0xef?3:c>=0xf0&&c<=0xf4?4:0;if(!len||len>n-i)return 0;
        uint32_t cp=c&(0x7fu>>len);for(unsigned k=1;k<len;++k){if((s[i+k]&0xc0)!=0x80)return 0;cp=(cp<<6)|(s[i+k]&63u);}
        if((len==3&&cp<0x800)||(len==4&&cp<0x10000)||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff))return 0;i+=len;
    }
    return 1;
}
/* Decrypted or clear stored text -> plain bytes (trailing NULs removed). */
static int plain_text(Parser *p,const unsigned char *raw,size_t n,const unsigned char *key,unsigned char *out,size_t cap,size_t *size){
    if(!p->m->filenames_encrypted){if(n>cap)return bad(p,R_PATH);memcpy(out,raw,n);*size=n;}
    else{
        unsigned char decoded[NAME_RAW_LIMIT];size_t length=0;
        if(base64(raw,n,decoded,sizeof(decoded),&length)||steam_symm_decrypt(key,decoded,length,out,cap,size))return bad(p,R_DECRYPT);
    }
    while(*size&&!out[*size-1])--*size;return 0;
}
/* Relative '/'-separated path: no '..', '.', empty components, absolute
 * forms, drive letters/streams (':'), control characters or NUL. */
static int clean_path(unsigned char *s,size_t n){
    if(!n||n>PATH_LIMIT||!utf8_text(s,n))return -1;
    for(size_t i=0;i<n;++i){if(s[i]=='\\')s[i]='/';if(s[i]==':')return -1;}
    for(size_t start=0,i=0;i<=n;++i)if(i==n||s[i]=='/'){
        size_t len=i-start;if(!len||len>COMPONENT_LIMIT||(len==1&&s[start]=='.')||(len==2&&s[start]=='.'&&s[start+1]=='.'))return -1;start=i+1;
    }
    return 0;
}
static int names(Parser *p,const unsigned char *key){
    SteamManifest *m=p->m;unsigned char plain[NAME_RAW_LIMIT];
    if(m->filenames_encrypted&&!key)return bad(p,R_DECRYPT);
    for(uint32_t i=0;i<m->file_count;++i){
        NameRef *r=&p->refs[i];size_t n=0;unsigned char *slot=(unsigned char *)m->strings+r->name;
        if(plain_text(p,slot,r->name_len,key,plain,sizeof(plain),&n))return -1;
        if(clean_path(plain,n))return bad(p,R_PATH);
        memcpy(slot,plain,n);slot[n]=0;r->name_len=n; /* plain never exceeds the stored form */
        if(r->link_len){
            slot=(unsigned char *)m->strings+r->link;
            if(plain_text(p,slot,r->link_len,key,plain,sizeof(plain),&n))return -1;
            if(n>PATH_LIMIT||!utf8_text(plain,n))return bad(p,R_PATH);
            for(size_t k=0;k<n;++k)if(plain[k]=='\\')plain[k]='/';
            memcpy(slot,plain,n);slot[n]=0;r->link_len=n;
        }
    }
    return 0;
}

/* ---------- ordering and validation ---------- */
static int name_order(const char *a,const char *b){
    for(const unsigned char *x=(const unsigned char *)a,*y=(const unsigned char *)b;;++x,++y){
        unsigned c=*x>='A'&&*x<='Z'?*x+32u:*x,d=*y>='A'&&*y<='Z'?*y+32u:*y;if(c!=d)return c<d?-1:1;if(!c)break;
    }
    return strcmp(a,b);
}
static void file_sift(SteamManifestFile *v,size_t n,size_t root){
    for(;;){size_t c=root*2+1;if(c>=n)return;if(c+1<n&&name_order(v[c].name,v[c+1].name)<0)++c;if(name_order(v[root].name,v[c].name)>=0)return;SteamManifestFile t=v[root];v[root]=v[c];v[c]=t;root=c;}
}
static void chunk_sift(SteamChunkRef *v,size_t n,size_t root){
    for(;;){size_t c=root*2+1;if(c>=n)return;if(c+1<n&&v[c].offset<v[c+1].offset)++c;if(v[root].offset>=v[c].offset)return;SteamChunkRef t=v[root];v[root]=v[c];v[c]=t;root=c;}
}
static int finish(Parser *p){
    SteamManifest *m=p->m;
    /* Shrink before taking pointers into the arena. */
    if(m->strings_size&&m->strings_size<p->string_cap){char *exact=memory_realloc(m->strings,m->strings_size);if(exact){m->strings=exact;p->string_cap=m->strings_size;}}
    if(m->file_count&&m->file_count<p->file_cap){SteamManifestFile *exact=memory_realloc(m->files,m->file_count*sizeof(*exact));if(exact)m->files=exact;}
    if(m->chunk_count&&m->chunk_count<p->chunk_cap){SteamChunkRef *exact=memory_realloc(m->chunks,m->chunk_count*sizeof(*exact));if(exact)m->chunks=exact;}
    uint64_t original=0,compressed=0;
    for(uint32_t i=0;i<m->file_count;++i){
        SteamManifestFile *f=&m->files[i];NameRef *r=&p->refs[i];f->name=m->strings+r->name;f->link_target=r->link_len?m->strings+r->link:NULL;
        SteamChunkRef *c=m->chunks+f->chunk_first;size_t n=f->chunk_count;
        for(size_t k=n/2;k>0;--k)chunk_sift(c,n,k-1);for(size_t k=n;k>1;--k){SteamChunkRef t=c[0];c[0]=c[k-1];c[k-1]=t;chunk_sift(c,k-1,0);}
        uint64_t end=0;
        for(size_t k=0;k<n;++k){
            if(c[k].offset<end||c[k].offset>f->size||c[k].size_original>f->size-c[k].offset)return bad(p,R_CHUNKS);
            end=c[k].offset+c[k].size_original;compressed+=c[k].size_compressed;
        }
        if(original>UINT64_MAX-f->size)return bad(p,R_LIMIT);original+=f->size;
    }
    size_t n=m->file_count;
    for(size_t k=n/2;k>0;--k)file_sift(m->files,n,k-1);for(size_t k=n;k>1;--k){SteamManifestFile t=m->files[0];m->files[0]=m->files[k-1];m->files[k-1]=t;file_sift(m->files,k-1,0);}
    for(size_t k=1;k<n;++k)if(!strcmp(m->files[k-1].name,m->files[k].name))return bad(p,R_DUPLICATE);
    m->total_original=p->meta_original?p->meta_original:original;m->total_compressed=p->meta_compressed?p->meta_compressed:compressed;
    return 0;
}

int steam_manifest_parse(const unsigned char *body,size_t size,const unsigned char key[32],SteamManifest *out){
    if(!out)return STEAM_IO_PROTOCOL;memset(out,0,sizeof(*out));
    Parser *p=memory_calloc(1,sizeof(*p));if(!p){diag_emit(DIAG_DEPOT_FAILED,20,R_ALLOC);return STEAM_IO_LIMIT;}
    p->m=out;int rc=-1;
    for(uint32_t i=0;i<256;++i){uint32_t c=i;for(unsigned j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);p->table[i]=c;}
    if(!body||!size||size>STEAM_MANIFEST_MAX_BYTES){bad(p,R_ARGS);goto done;}
    if(zip_entry(p,body,size))goto done;
    uint32_t zip_crc=p->crc;p->crc=0;
    if(!p->stored){
        p->inflator=memory_alloc(sizeof(*p->inflator));p->dict=memory_alloc(TINFL_LZ_DICT_SIZE);
        if(!p->inflator||!p->dict){bad(p,R_ALLOC);goto done;}tinfl_init(p->inflator);
    }
    if(sections(p))goto done;
    if(p->crc!=zip_crc){bad(p,R_ZIP);goto done;}
    uint32_t want=out->filenames_encrypted?p->crc_encrypted:p->crc_clear;
    if(want&&want!=p->payload_crc){bad(p,R_CRC);goto done;}
    if(names(p,key)||finish(p))goto done;
    rc=0;
 done:
    {int reason=p->reason;
     memory_free(p->inflator);memory_free(p->dict);memory_free(p->mapping);memory_free(p->refs);memory_free(p);
     if(rc){steam_manifest_free(out);diag_emit(DIAG_DEPOT_FAILED,20,reason?reason:R_ARGS);return reason==R_ALLOC?STEAM_IO_LIMIT:STEAM_IO_PROTOCOL;}}
    diag_emit(DIAG_DEPOT_STAGE,20,(int)(out->file_count>1000000?1000000:out->file_count));
    return 0;
}
void steam_manifest_free(SteamManifest *m){
    if(!m)return;memory_free(m->files);memory_free(m->chunks);memory_free(m->strings);memset(m,0,sizeof(*m));
}
const SteamManifestFile *steam_manifest_find(const SteamManifest *m,const char *name){
    if(!m||!name)return NULL;
    for(uint32_t i=0;i<m->file_count;++i)if(m->files[i].name&&!strcmp(m->files[i].name,name))return &m->files[i];
    return NULL;
}
