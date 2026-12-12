/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for epic_manifest.c (tests/test_epic_manifest.py), built with ASan/UBSan.
 * Modes (stdout = one JSON object):
 *   parse <file> [id key]...        model summary (files, parts, chunks with CDN paths, fields)
 *   probe <file>                    header summary
 *   plan <new> <old|-> [id key]...  install/update plan
 *   gcm <key> <iv> <in> <out>       AES-256-GCM encryptor for fixtures (prints the tag)
 *   fuzz <seed> [id key]            truncation sweep + random mutations (uncompressed seeds re-hashed)
 *   failalloc <file> [id key]...    every allocation failed in turn (needs -Dmemory_alloc=harness_alloc...)
 * The managed budget must return to zero after every parse. */
#include "epic_manifest.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <mbedtls/gcm.h>
#include <mbedtls/sha1.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static uint64_t managed(void){MemoryStats s;memory_stats(&s);return s.current;}
static long fail_at=-1,alloc_count;
static int injected(void){return fail_at>=0&&alloc_count++==fail_at;}
void *harness_alloc(size_t n){if(injected())return NULL;return memory_alloc(n);}
void *harness_calloc(size_t c,size_t n){if(injected())return NULL;return memory_calloc(c,n);}
void *harness_realloc(void *p,size_t n){if(n&&injected())return NULL;return memory_realloc(p,n);}

static unsigned char *load(const char *path,size_t *n){
    FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long sz=ftell(f);fseek(f,0,SEEK_SET);
    unsigned char *b=malloc(sz>0?(size_t)sz+64:64);*n=b?fread(b,1,(size_t)(sz>0?sz:0),f):0;fclose(f);return b;
}
static void str(const char *s){
    if(!s){fputs("null",stdout);return;}putchar('"');
    for(const unsigned char *c=(const unsigned char *)s;*c;++c){if(*c=='"'||*c=='\\')printf("\\%c",*c);else if(*c<32)printf("\\u%04x",*c);else putchar(*c);}putchar('"');
}
static void hex(const unsigned char *d,size_t n){putchar('"');for(size_t i=0;i<n;++i)printf("%02x",d[i]);putchar('"');}
static size_t secrets_from(int argc,char **argv,int at,EpicManifestSecret *s,size_t cap){
    size_t n=0;for(int i=at;i+1<argc&&n<cap;i+=2)if(epic_manifest_secret_parse(argv[i],argv[i+1],&s[n++])){fprintf(stderr,"bad secret\n");exit(2);}return n;
}
static void dump(const EpicManifest *m){
    char g[33],path[160];
    printf(",\"format\":%d,\"version\":%u,\"feature_level\":%u,\"stored_as\":%u,\"data_version\":%u,\"app_id\":%u",m->format,m->version,m->feature_level,m->stored_as,m->data_version,m->app_id);
    printf(",\"body_sha\":");hex(m->body_sha,20);epic_manifest_guid_hex(&m->secret_guid,g);printf(",\"secret_guid\":\"%s\"",g);
    const char *keys[]={"app_name","build_version","launch_exe","launch_command","prereq_ids","prereq_name","prereq_path","prereq_args","build_id","uninstall_path","uninstall_args"};
    const char *vals[]={m->app_name,m->build_version,m->launch_exe,m->launch_command,m->prereq_ids,m->prereq_name,m->prereq_path,m->prereq_args,m->build_id,m->uninstall_path,m->uninstall_args};
    for(int i=0;i<11;++i){printf(",\"%s\":",keys[i]);str(vals[i]);}
    printf(",\"install_size\":%llu,\"download_size\":%llu,\"referenced_chunks\":%u",(unsigned long long)m->install_size,(unsigned long long)m->download_size,m->referenced_chunks);
    printf(",\"chunks\":[");
    for(uint32_t i=0;i<m->chunk_count;++i){const EpicManifestChunk *c=&m->chunks[i];if(i)putchar(',');epic_manifest_guid_hex(&c->guid,g);
        int pn=epic_manifest_chunk_path(m,i,path,sizeof(path));
        printf("{\"guid\":\"%s\",\"hash\":\"%016llx\",\"sha\":",g,(unsigned long long)c->hash);hex(c->sha,20);
        printf(",\"has_sha\":%u,\"group\":%u,\"window\":%u,\"file_size\":%llu,\"source\":%u,\"found\":%s,\"path\":",c->has_sha,c->group,c->window_size,(unsigned long long)c->file_size,c->source,epic_manifest_chunk_find(m,&c->guid)==(long)i?"true":"false");
        str(pn>0?path:NULL);
        if(m->chunk_secrets){const EpicManifestChunkSecret *s=&m->chunk_secrets[i];epic_manifest_guid_hex(&s->secret_guid,g);printf(",\"secret\":\"%s\",\"wsc\":%u,\"tag\":",g,s->window_size_compressed);hex(s->tag,16);}
        putchar('}');}
    printf("],\"files\":[");
    for(uint32_t i=0;i<m->file_count;++i){const EpicManifestFile *f=&m->files[i];if(i)putchar(',');
        printf("{\"name\":");str(f->name);printf(",\"link\":");str(f->link_target);printf(",\"tags\":");str(f->install_tags);
        printf(",\"size\":%llu,\"flags\":%u,\"found\":%s,\"sha\":",(unsigned long long)f->size,f->flags,epic_manifest_find(m,f->name)==f?"true":"false");hex(f->sha,20);
        printf(",\"parts\":[");for(uint32_t k=0;k<f->part_count;++k){const EpicManifestPart *p=&m->parts[f->part_first+k];epic_manifest_guid_hex(&m->chunks[p->chunk].guid,g);
            printf("%s[\"%s\",%u,%u,%llu]",k?",":"",g,p->offset,p->size,(unsigned long long)p->file_offset);}
        printf("]}");}
    printf("],\"fields\":[");
    for(uint32_t i=0;i<m->field_count;++i){if(i)putchar(',');putchar('[');str(m->fields[i].key);putchar(',');str(m->fields[i].value);putchar(']');}
    putchar(']');
}
static int check_zero(EpicManifest *m){static const EpicManifest zero;return !memcmp(m,&zero,sizeof(*m));}

static uint32_t rng=0x5eed1234u;
static uint32_t next(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static uint32_t le32(const unsigned char *b){return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
static void put32(unsigned char *b,uint32_t v){b[0]=(unsigned char)v;b[1]=(unsigned char)(v>>8);b[2]=(unsigned char)(v>>16);b[3]=(unsigned char)(v>>24);}
/* Uncompressed binary manifest: fix sizes and SHA-1 after a mutation of the data region. */
static void rehash(unsigned char *b,size_t n){
    if(n<41||le32(b)!=EPIC_MANIFEST_MAGIC||(b[36]&1))return;uint32_t hs=le32(b+4);if(hs>n)return;
    put32(b+8,(uint32_t)(n-hs));put32(b+12,(uint32_t)(n-hs));mbedtls_sha1(b+hs,n-hs,b+16);
}
static int run(const unsigned char *b,size_t n,const EpicManifestSecret *s,size_t sc,unsigned long *ok){
    EpicManifest m;int rc=epic_manifest_parse(b,n,s,sc,&m);
    if(!rc){++*ok;char path[160];for(uint32_t i=0;i<m.chunk_count;++i)if(epic_manifest_chunk_path(&m,i,path,sizeof(path))<0)return -1;
        EpicManifestPlan p;if(epic_manifest_plan(&m,&m,&p)||p.write_count)return -1;epic_manifest_plan_free(&p);}
    epic_manifest_free(&m);if(!check_zero(&m)||managed())return -1;return 0;
}

int main(int argc,char **argv){
    if(argc<3)return 2;const char *mode=argv[1];EpicManifestSecret sec[8];size_t n=0;
    if(!strcmp(mode,"gcm")){
        if(argc<6)return 2;EpicManifestSecret k;if(epic_manifest_secret_parse("00000000000000000000000000000000",argv[2],&k))return 2;
        unsigned char iv[64];size_t ivn=strlen(argv[3])/2;for(size_t i=0;i<ivn&&i<64;++i){unsigned v;sscanf(argv[3]+2*i,"%2x",&v);iv[i]=(unsigned char)v;}
        unsigned char *in=load(argv[4],&n);if(!in)return 2;unsigned char *out=malloc(n+1),tag[16];
        mbedtls_gcm_context g;mbedtls_gcm_init(&g);if(mbedtls_gcm_setkey(&g,MBEDTLS_CIPHER_ID_AES,k.key,256)||mbedtls_gcm_crypt_and_tag(&g,MBEDTLS_GCM_ENCRYPT,n,iv,ivn,NULL,0,in,out,16,tag))return 3;
        mbedtls_gcm_free(&g);FILE *f=fopen(argv[5],"wb");if(!f)return 2;fwrite(out,1,n,f);fclose(f);printf("{\"tag\":");hex(tag,16);printf("}\n");free(in);free(out);return 0;
    }
    unsigned char *body=load(argv[2],&n);if(!body)return 2;
    if(!strcmp(mode,"probe")){
        EpicManifestHeader h;int rc=epic_manifest_probe(body,n,&h);char g[33];epic_manifest_guid_hex(&h.secret_guid,g);
        printf("{\"rc\":%d,\"format\":%d,\"version\":%u,\"header_size\":%u,\"stored_as\":%u,\"secret_guid\":\"%s\"}\n",rc,h.format,h.version,h.header_size,h.stored_as,g);free(body);return 0;
    }
    if(!strcmp(mode,"parse")){
        size_t sc=secrets_from(argc,argv,3,sec,8);EpicManifest m;int rc=epic_manifest_parse(body,n,sc?sec:NULL,sc,&m);
        printf("{\"rc\":%d",rc);if(!rc)dump(&m);
        epic_manifest_free(&m);printf(",\"zeroed\":%s,\"managed_end\":%llu}\n",check_zero(&m)?"true":"false",(unsigned long long)managed());
        for(size_t i=0;i<sc;++i)epic_manifest_secret_wipe(&sec[i]);free(body);return 0;
    }
    if(!strcmp(mode,"plan")){
        if(argc<4)return 2;size_t sc=secrets_from(argc,argv,4,sec,8);EpicManifest a,b;int ob=strcmp(argv[3],"-")!=0;size_t on=0;unsigned char *old=ob?load(argv[3],&on):NULL;
        int ra=epic_manifest_parse(body,n,sec,sc,&a),rb=ob?epic_manifest_parse(old,on,sec,sc,&b):0;
        if(ra||rb){printf("{\"rc\":%d}\n",ra?ra:rb);return 0;}
        EpicManifestPlan p;int rc=epic_manifest_plan(&a,ob?&b:NULL,&p);printf("{\"rc\":%d",rc);
        if(!rc){
            printf(",\"write_count\":%u,\"needed_chunks\":%u,\"removed_count\":%u,\"fold_conflicts\":%u,\"write_bytes\":%llu,\"download_bytes\":%llu,\"install_bytes\":%llu,\"write\":[",
                p.write_count,p.needed_chunks,p.removed_count,p.fold_conflicts,(unsigned long long)p.write_bytes,(unsigned long long)p.download_bytes,(unsigned long long)p.install_bytes);
            int first=1;for(uint32_t i=0;i<a.file_count;++i)if(p.file_action[i]){printf("%s",first?"":",");str(a.files[i].name);first=0;}
            printf("],\"removed\":[");for(uint32_t i=0;i<p.removed_count;++i){if(i)putchar(',');str(b.files[p.removed[i]].name);}
            printf("],\"chunks\":[");first=1;char g[33];for(uint32_t i=0;i<a.chunk_count;++i)if(p.chunk_needed[i]){epic_manifest_guid_hex(&a.chunks[i].guid,g);printf("%s\"%s\"",first?"":",",g);first=0;}
            putchar(']');
        }
        epic_manifest_plan_free(&p);epic_manifest_free(&a);if(ob)epic_manifest_free(&b);
        printf(",\"managed_end\":%llu}\n",(unsigned long long)managed());free(body);free(old);return 0;
    }
    if(!strcmp(mode,"fuzz")){
        size_t sc=secrets_from(argc,argv,3,sec,8);unsigned long runs=0,ok=0;unsigned char *buf=malloc(n+256);
        int plain=n>=41&&le32(body)==EPIC_MANIFEST_MAGIC&&!(body[36]&1);
        for(size_t len=0;len<n;++len){memcpy(buf,body,n);size_t m=len;if(plain&&len>=73)rehash(buf,m);
            if(run(buf,m,sec,sc,&ok)){fprintf(stderr,"failure at truncation %zu\n",len);return 1;}++runs;}
        for(unsigned i=0;i<20000;++i){
            size_t m=n;memcpy(buf,body,n);unsigned mode2=next()%5;
            if(mode2==0)for(unsigned j=0;j<1+next()%6;++j)buf[next()%m]^=(unsigned char)(1u<<(next()%8));
            else if(mode2==1)for(unsigned j=0;j<1+next()%3;++j)buf[next()%m]=(unsigned char)next();
            else if(mode2==2){size_t at=next()%(m>4?m-4:1);put32(buf+at,(next()&1)?0xFFFFFFFFu-(next()%4):next()%70000);}
            else if(mode2==3){m=n+next()%200;for(size_t j=n;j<m;++j)buf[j]=(unsigned char)next();}
            else{size_t at=next()%m;size_t cut=next()%(m-at+1);memmove(buf+at,buf+at+cut,m-at-cut);m-=cut;if(!m)m=1;}
            if(plain&&next()%4)rehash(buf,m);
            if(run(buf,m,sec,sc,&ok)){fprintf(stderr,"failure at mutation %u\n",i);return 1;}++runs;
        }
        printf("{\"runs\":%lu,\"accepted\":%lu,\"managed_end\":%llu}\n",runs,ok,(unsigned long long)managed());free(buf);free(body);return 0;
    }
    if(!strcmp(mode,"failalloc")){
        size_t sc=secrets_from(argc,argv,3,sec,8);EpicManifest m;fail_at=-1;alloc_count=0;
        fail_at=1000000000;alloc_count=0;if(epic_manifest_parse(body,n,sec,sc,&m))return 3;epic_manifest_free(&m);long total=alloc_count;
        unsigned long alloc_errors=0,other=0;
        for(long k=0;k<total;++k){fail_at=k;alloc_count=0;int rc=epic_manifest_parse(body,n,sec,sc,&m);
            if(rc==EPIC_MANIFEST_E_ALLOC)++alloc_errors;else ++other;epic_manifest_free(&m);if(managed()||!check_zero(&m)){fprintf(stderr,"leak at %ld\n",k);return 1;}}
        fail_at=-1;printf("{\"allocations\":%ld,\"alloc_errors\":%lu,\"other\":%lu,\"managed_end\":%llu}\n",total,alloc_errors,other,(unsigned long long)managed());free(body);return 0;
    }
    return 2;
}
