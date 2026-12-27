/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): prospero-win integration: profile/preset generator, manifest check, prefix copy | Integracja prospero-win: generator profili/presetów, kontrola manifestu, kopia prefiksu
 * prospero-win integration: profile/preset/index generator (schema of
 * prospero-win v0.2.0 src/pw_game_profile.h, LGPL-2.1-or-later, re-expressed
 * here, verified by tests against the vendored parsers), runtime manifest
 * check and per-game prefix copy. */
#include "runtime_prospero.h"
#include "app_paths.h"
#include "game_id.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef RUNTIME_PROSPERO_TEST
static unsigned fail_at,checkpoints;static int fail_errno;
void runtime_fail_at_for_test(unsigned checkpoint,int error){fail_at=checkpoint;fail_errno=error;checkpoints=0;}
static int checkpoint(void){if(fail_at&&++checkpoints==fail_at){errno=fail_errno?fail_errno:EIO;return -1;}return 0;}
#else
#define checkpoint() 0
#endif
enum { PROFILE_LIMIT=8192, LIST_LIMIT=64*1024, HASH_BUFFER=64*1024, PATH=APP_PATHS_MAX };

/* ---- SHA-256 (FIPS 180-4) ---------------------------------------------- */
static const uint32_t K[64]={
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
static uint32_t ror(uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));}
static void sha_block(RuntimeSha256 *c,const unsigned char *p)
{
    uint32_t w[64],a,b,d,e,f,g,h,cc;
    for(unsigned i=0;i<16;++i) w[i]=(uint32_t)p[4*i]<<24|(uint32_t)p[4*i+1]<<16|(uint32_t)p[4*i+2]<<8|p[4*i+3];
    for(unsigned i=16;i<64;++i) w[i]=w[i-16]+(ror(w[i-15],7)^ror(w[i-15],18)^(w[i-15]>>3))+w[i-7]+(ror(w[i-2],17)^ror(w[i-2],19)^(w[i-2]>>10));
    a=c->h[0];b=c->h[1];cc=c->h[2];d=c->h[3];e=c->h[4];f=c->h[5];g=c->h[6];h=c->h[7];
    for(unsigned i=0;i<64;++i) {
        uint32_t t1=h+(ror(e,6)^ror(e,11)^ror(e,25))+((e&f)^(~e&g))+K[i]+w[i],t2=(ror(a,2)^ror(a,13)^ror(a,22))+((a&b)^(a&cc)^(b&cc));
        h=g;g=f;f=e;e=d+t1;d=cc;cc=b;b=a;a=t1+t2;
    }
    c->h[0]+=a;c->h[1]+=b;c->h[2]+=cc;c->h[3]+=d;c->h[4]+=e;c->h[5]+=f;c->h[6]+=g;c->h[7]+=h;
}
void runtime_sha256_init(RuntimeSha256 *c)
{
    static const uint32_t H[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memset(c,0,sizeof(*c));memcpy(c->h,H,sizeof(H));
}
void runtime_sha256_update(RuntimeSha256 *c,const void *data,size_t size)
{
    const unsigned char *p=data;c->length+=size;
    while(size) {
        size_t n=64-c->used;if(n>size)n=size;
        memcpy(c->block+c->used,p,n);c->used+=n;p+=n;size-=n;
        if(c->used==64){sha_block(c,c->block);c->used=0;}
    }
}
void runtime_sha256_final(RuntimeSha256 *c,unsigned char digest[32])
{
    uint64_t bits=c->length*8u;unsigned char pad=0x80,zero=0,len[8];
    runtime_sha256_update(c,&pad,1);
    while(c->used!=56) runtime_sha256_update(c,&zero,1);
    for(unsigned i=0;i<8;++i) len[i]=(unsigned char)(bits>>(56-8*i));
    runtime_sha256_update(c,len,8);
    for(unsigned i=0;i<8;++i) for(unsigned k=0;k<4;++k) digest[4*i+k]=(unsigned char)(c->h[i]>>(24-8*k));
    volatile unsigned char *w=(volatile unsigned char *)c;for(size_t i=0;i<sizeof(*c);++i) w[i]=0;
}
void runtime_sha256(const void *data,size_t size,unsigned char digest[32])
{RuntimeSha256 c;runtime_sha256_init(&c);runtime_sha256_update(&c,data,size);runtime_sha256_final(&c,digest);}
void runtime_sha256_hex(const unsigned char digest[32],char out[65])
{static const char x[]="0123456789abcdef";for(unsigned i=0;i<32;++i){out[2*i]=x[digest[i]>>4];out[2*i+1]=x[digest[i]&15];}out[64]=0;}

/* ---- JSON ----------------------------------------------------------------- */
static void ws(const char *s,size_t n,size_t *at){while(*at<n&&(s[*at]==' '||s[*at]=='\t'||s[*at]=='\n'||s[*at]=='\r'))++*at;}
static int hexval(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
static int hex4(const char *s,size_t n,size_t at,unsigned *out)
{
    if(at+4>n) return -1;unsigned v=0;
    for(unsigned i=0;i<4;++i){int d=hexval(s[at+i]);if(d<0)return -1;v=v*16u+(unsigned)d;}
    *out=v;return 0;
}
static int skip_string(const char *s,size_t n,size_t *at)
{
    if(*at>=n||s[*at]!='"') return -1;
    for(size_t i=*at+1;i<n;++i) {
        unsigned char c=(unsigned char)s[i];
        if(c=='"'){*at=i+1;return 0;}
        if(c<0x20) return -1;
        if(c=='\\') {
            if(++i>=n) return -1;
            unsigned u;
            switch(s[i]){case '"':case '\\':case '/':case 'b':case 'f':case 'n':case 'r':case 't':break;
                case 'u': if(hex4(s,n,i+1,&u)) return -1;i+=4;break;default: return -1;}
        }
    }
    return -1;
}
static int skip_literal(const char *s,size_t n,size_t *at,const char *word)
{size_t k=strlen(word);if(*at+k>n||memcmp(s+*at,word,k))return -1;*at+=k;return 0;}
static int digits(const char *s,size_t n,size_t *at){size_t b=*at;while(*at<n&&s[*at]>='0'&&s[*at]<='9')++*at;return *at>b?0:-1;}
static int skip_number(const char *s,size_t n,size_t *at)
{
    if(*at<n&&s[*at]=='-')++*at;
    if(*at<n&&s[*at]=='0')++*at; else if(digits(s,n,at)) return -1;
    if(*at<n&&s[*at]=='.'){++*at;if(digits(s,n,at))return -1;}
    if(*at<n&&(s[*at]=='e'||s[*at]=='E')){++*at;if(*at<n&&(s[*at]=='+'||s[*at]=='-'))++*at;if(digits(s,n,at))return -1;}
    return 0;
}
static int skip_value(const char *s,size_t n,size_t *at,unsigned depth)
{
    ws(s,n,at);if(*at>=n) return -1;
    char c=s[*at];
    if(c=='{'||c=='[') {
        if(depth>=RUNTIME_JSON_DEPTH) return -1;
        char close=c=='{'?'}':']';++*at;ws(s,n,at);
        if(*at<n&&s[*at]==close){++*at;return 0;}
        for(;;) {
            if(c=='{') {ws(s,n,at);if(skip_string(s,n,at))return -1;ws(s,n,at);if(*at>=n||s[*at]!=':')return -1;++*at;}
            if(skip_value(s,n,at,depth+1)) return -1;
            ws(s,n,at);if(*at>=n) return -1;
            if(s[*at]==','){++*at;continue;}
            if(s[*at]==close){++*at;return 0;}
            return -1;
        }
    }
    if(c=='"') return skip_string(s,n,at);
    if(c=='t') return skip_literal(s,n,at,"true");
    if(c=='f') return skip_literal(s,n,at,"false");
    if(c=='n') return skip_literal(s,n,at,"null");
    if(c=='-'||(c>='0'&&c<='9')) return skip_number(s,n,at);
    return -1;
}
int runtime_json_validate(const char *s,size_t n)
{size_t at=0;if(!s||skip_value(s,n,&at,0))return -1;ws(s,n,&at);return at==n?0:-1;}
static int utf8_put(char *out,size_t capacity,size_t *used,unsigned cp)
{
    unsigned char b[4];size_t k;
    if(cp<0x80){b[0]=(unsigned char)cp;k=1;}
    else if(cp<0x800){b[0]=(unsigned char)(0xc0|cp>>6);b[1]=(unsigned char)(0x80|(cp&63));k=2;}
    else if(cp<0x10000){b[0]=(unsigned char)(0xe0|cp>>12);b[1]=(unsigned char)(0x80|((cp>>6)&63));b[2]=(unsigned char)(0x80|(cp&63));k=3;}
    else {b[0]=(unsigned char)(0xf0|cp>>18);b[1]=(unsigned char)(0x80|((cp>>12)&63));b[2]=(unsigned char)(0x80|((cp>>6)&63));b[3]=(unsigned char)(0x80|(cp&63));k=4;}
    if(*used+k>=capacity) return -1;
    memcpy(out+*used,b,k);*used+=k;return 0;
}
int runtime_json_string(const char *s,size_t n,size_t at,char *out,size_t capacity)
{
    if(!s||!out||!capacity) return -1;
    out[0]=0;ws(s,n,&at);
    size_t end=at;if(skip_string(s,n,&end)) return -1;
    size_t used=0;
    for(size_t i=at+1;i<end-1;++i) {
        unsigned char c=(unsigned char)s[i];
        if(c!='\\'){if(used+1>=capacity)return -1;out[used++]=(char)c;continue;}
        char e=s[++i];unsigned cp;
        switch(e) {
        case 'b':cp=8;break;case 'f':cp=12;break;case 'n':cp=10;break;case 'r':cp=13;break;case 't':cp=9;break;
        case 'u':
            if(hex4(s,n,i+1,&cp)) return -1;i+=4;
            if(cp>=0xdc00&&cp<=0xdfff) return -1;
            if(cp>=0xd800&&cp<=0xdbff) {
                unsigned lo;
                if(i+6>=end||s[i+1]!='\\'||s[i+2]!='u'||hex4(s,n,i+3,&lo)||lo<0xdc00||lo>0xdfff) return -1;
                cp=0x10000+((cp-0xd800)<<10)+(lo-0xdc00);i+=6;
            }
            if(!cp) return -1;
            break;
        default: cp=(unsigned char)e;break;
        }
        if(utf8_put(out,capacity,&used,cp)) return -1;
    }
    out[used]=0;return 0;
}
int runtime_json_find(const char *s,size_t n,size_t object_at,const char *key,size_t *value_at)
{
    size_t at=object_at;
    if(!s||!key||!value_at) return -1;
    ws(s,n,&at);if(at>=n||s[at]!='{') return -1;
    ++at;ws(s,n,&at);
    if(at<n&&s[at]=='}') return 1;
    for(;;) {
        char name[128];size_t key_at=at;
        ws(s,n,&at);if(skip_string(s,n,&at)) return -1;
        int match=!runtime_json_string(s,n,key_at,name,sizeof(name))&&!strcmp(name,key);
        ws(s,n,&at);if(at>=n||s[at]!=':') return -1;
        ++at;ws(s,n,&at);
        if(match){*value_at=at;return 0;}
        if(skip_value(s,n,&at,1)) return -1;
        ws(s,n,&at);if(at>=n) return -1;
        if(s[at]==','){++at;continue;}
        if(s[at]=='}') return 1;
        return -1;
    }
}
int runtime_json_next(const char *s,size_t n,size_t *cursor,size_t *value_at)
{
    if(!s||!cursor||!value_at) return -1;
    size_t at=*cursor;ws(s,n,&at);
    if(at>=n) return -1;
    if(s[at]==']') {*cursor=at;return 0;}
    if(s[at]=='[') {at++;ws(s,n,&at);if(at<n&&s[at]==']'){*cursor=at;return 0;}}
    else if(s[at]==',') {at++;ws(s,n,&at);}
    else return -1;
    *value_at=at;
    if(skip_value(s,n,&at,1)) return -1;
    ws(s,n,&at);
    if(at>=n||(s[at]!=','&&s[at]!=']')) return -1;
    *cursor=at;return 1;
}
int runtime_json_u64(const char *s,size_t n,size_t at,uint64_t *out)
{
    if(!s||!out) return -1;ws(s,n,&at);
    if(at>=n||s[at]<'0'||s[at]>'9'||(s[at]=='0'&&at+1<n&&s[at+1]>='0'&&s[at+1]<='9')) return -1;
    uint64_t v=0;
    for(;at<n&&s[at]>='0'&&s[at]<='9';++at){unsigned d=(unsigned)(s[at]-'0');if(v>(UINT64_MAX-d)/10)return -1;v=v*10+d;}
    if(at<n&&(s[at]=='.'||s[at]=='e'||s[at]=='E')) return -1;
    *out=v;return 0;
}
int runtime_json_bool(const char *s,size_t n,size_t at,int *out)
{
    if(!s||!out) return -1;ws(s,n,&at);
    if(!skip_literal(s,n,&at,"true")){*out=1;return 0;}
    if(!skip_literal(s,n,&at,"false")){*out=0;return 0;}
    return -1;
}
int runtime_json_put_string(char *out,size_t capacity,size_t *used,const char *text)
{
    if(!out||!used||!text) return -1;
    size_t at=*used;
    if(at+1>=capacity) return -1;
    out[at++]='"';
    for(const unsigned char *p=(const unsigned char *)text;*p;++p) {
        char e[8];size_t k;
        switch(*p){case '"':memcpy(e,"\\\"",2);k=2;break;case '\\':memcpy(e,"\\\\",2);k=2;break;
            case '\n':memcpy(e,"\\n",2);k=2;break;case '\r':memcpy(e,"\\r",2);k=2;break;case '\t':memcpy(e,"\\t",2);k=2;break;
            default: if(*p<0x20||*p==0x7f){snprintf(e,sizeof(e),"\\u%04x",*p);k=6;}else{e[0]=(char)*p;k=1;}}
        if(at+k+1>=capacity) return -1;
        memcpy(out+at,e,k);at+=k;
    }
    if(at+1>=capacity) return -1;
    out[at++]='"';out[at]=0;*used=at;return 0;
}

/* ---- files ---------------------------------------------------------------- */
static int write_all(int fd,const void *data,size_t n)
{
    const unsigned char *p=data;
    while(n){ssize_t w=write(fd,p,n);if(w<0&&errno==EINTR)continue;if(w<=0){if(!w)errno=EIO;return -1;}p+=w;n-=(size_t)w;}
    return 0;
}
static ssize_t read_full(int fd,void *data,size_t n)
{
    unsigned char *p=data;size_t at=0;
    while(at<n){ssize_t r=read(fd,p+at,n-at);if(r<0&&errno==EINTR)continue;if(r<0)return -1;if(!r)break;at+=(size_t)r;}
    return (ssize_t)at;
}
static int fsync_dir_of(const char *path)
{
    char d[PATH];size_t n=strlen(path);
    if(n>=sizeof(d)){errno=ENAMETOOLONG;return -1;}
    memcpy(d,path,n+1);char *slash=strrchr(d,'/');
    if(!slash) return 0;
    if(slash==d) slash[1]=0; else *slash=0;
    int fd=open(d,O_RDONLY|O_DIRECTORY);if(fd<0) return -1;
    int rc=fsync(fd),error=errno;close(fd);errno=error;return rc;
}
static int same_file_content(const char *path,const void *data,size_t size)
{
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0) return 0;
    struct stat st;int same=0;
    if(!fstat(fd,&st)&&S_ISREG(st.st_mode)&&(uint64_t)st.st_size==size) {
        unsigned char b[4096];size_t at=0;same=1;
        while(at<size){size_t k=size-at>sizeof(b)?sizeof(b):size-at;if(read_full(fd,b,k)!=(ssize_t)k||memcmp(b,(const unsigned char *)data+at,k)){same=0;break;}at+=k;}
    }
    close(fd);return same;
}
/* ---- prefix registry: HKCU\Software\Valve\Steam\ActiveProcess ---- */
#define USER_REG_LIMIT (8u*1024u*1024u)
static const char STEAM_KEY[]="[Software\\\\Valve\\\\Steam\\\\ActiveProcess]";
/* REG_SZ text of a Windows path: printable ASCII, '\\' and '"' escaped. */
static int reg_string(char *out,size_t capacity,const char *in)
{
    size_t o=0;
    for(const unsigned char *p=(const unsigned char *)in;*p;++p) {
        if(*p<0x20||*p>0x7e){errno=EINVAL;return -1;}
        if((*p=='\\'||*p=='"')&&o+1<capacity) out[o++]='\\';
        if(o+1>=capacity){errno=ENAMETOOLONG;return -1;}
        out[o++]=(char)*p;
    }
    out[o]=0;return o?0:(errno=EINVAL,-1);
}
static int key_line(const char *line,size_t n)
{
    size_t k=sizeof(STEAM_KEY)-1;
    if(n<k) return 0;
    for(size_t i=0;i<k;++i){char a=line[i],b=STEAM_KEY[i];if(a>='A'&&a<='Z')a=(char)(a|32);if(b>='A'&&b<='Z')b=(char)(b|32);if(a!=b)return 0;}
    return n==k||line[k]==' '||line[k]=='\r';
}
int runtime_prefix_steamclient(const char *prefix_dir,const char *client32,const char *client64,uint32_t pid)
{
    char path[PATH],a[600],b[600];
    if(!prefix_dir||prefix_dir[0]!='/'||(client32&&(!client64||reg_string(a,sizeof(a),client32)||reg_string(b,sizeof(b),client64)))){if(errno!=ENAMETOOLONG)errno=EINVAL;return -1;}
    if(snprintf(path,sizeof(path),"%s/user.reg",prefix_dir)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int fd=open(path,O_RDONLY|O_NOFOLLOW);
    if(fd<0&&errno==ENOENT) {   /* a prefix Wine never ran yet: its user registry starts with this key */
        if(!client32) return 1;
        static const char header[]="WINE REGISTRY Version 2\n;; All keys relative to \\\\User\\\\S-1-5-21-0-0-0-1000\n\n";
        if(runtime_write_atomic(path,header,sizeof(header)-1,0666)<0) return -1;
        fd=open(path,O_RDONLY|O_NOFOLLOW);
    }
    if(fd<0) return -1;
    struct stat st;if(fstat(fd,&st)){int e=errno;close(fd);errno=e;return -1;}
    if(!S_ISREG(st.st_mode)){close(fd);errno=EINVAL;return -1;}
    if(st.st_size>(off_t)USER_REG_LIMIT){close(fd);errno=EFBIG;return -1;}
    size_t size=(size_t)st.st_size,extra=2*sizeof(a)+256;
    char *in=memory_alloc(size+1),*out=memory_alloc(size+extra);int rc=-1;
    if(!in||!out){errno=ENOMEM;goto done;}
    if(read_full(fd,(unsigned char *)in,size)!=(ssize_t)size){if(!errno)errno=EIO;goto done;}
    in[size]=0;
    if(size<20||strncmp(in,"WINE REGISTRY Version 2",23)||memchr(in,0,size)){errno=EINVAL;goto done;}
    /* Copy every line except our key's block (header up to the next key) and the blank line before it. */
    size_t o=0;int skip=0,found=0;
    for(size_t at=0;at<size;) {
        const char *line=in+at;const char *nl=memchr(line,'\n',size-at);size_t n=nl?(size_t)(nl-line):size-at,next=at+n+(nl?1:0);
        if(line[0]=='[') skip=key_line(line,n);
        if(skip) found=1;   /* the block runs up to the next key, its blank separator included */
        else {memcpy(out+o,line,n);o+=n;out[o++]='\n';}
        at=next;
    }
    if(found||client32) while(o>=2&&out[o-1]=='\n'&&out[o-2]=='\n')--o;   /* no blank lines piling up at the end */
    if(client32) {
        int k=snprintf(out+o,extra,"\n%s %llu\n\"ActiveUser\"=dword:%08x\n\"pid\"=dword:%08x\n\"SteamClientDll\"=\"%s\"\n\"SteamClientDll64\"=\"%s\"\n\"Universe\"=\"Public\"\n",
                     STEAM_KEY,(unsigned long long)time(NULL),RUNTIME_STEAMCLIENT_USER,pid,a,b);
        if(k<0||(size_t)k>=extra){errno=ENAMETOOLONG;goto done;}
        o+=(size_t)k;
    } else if(!found){rc=1;goto done;}
    /* 0666 like every prefix file: the runtime title rewrites user.reg on exit. */
    rc=runtime_write_atomic(path,out,o,0666);
    done:{int e=errno;if(fd>=0)close(fd);memory_free(in);memory_free(out);errno=e;}
    return rc;
}
/* ---- prefix registry: HKCU\Software\Epic Games\EOS "OverlayPath" (Legendary lfs/eos.py add_registry_entries) ---- */
static const char EOS_KEY[]="[Software\\\\Epic Games\\\\EOS]";
static int eos_key_line(const char *line,size_t n)
{
    size_t k=sizeof(EOS_KEY)-1;
    if(n<k) return 0;
    for(size_t i=0;i<k;++i){char a=line[i],b=EOS_KEY[i];if(a>='A'&&a<='Z')a=(char)(a|32);if(b>='A'&&b<='Z')b=(char)(b|32);if(a!=b)return 0;}
    return n==k||line[k]==' '||line[k]=='\r';
}
int runtime_prefix_eos_overlay(const char *prefix_dir,const char *overlay)
{
    char path[PATH],value[700];
    if(!prefix_dir||prefix_dir[0]!='/'||(overlay&&reg_string(value,sizeof(value),overlay))){if(errno!=ENAMETOOLONG)errno=EINVAL;return -1;}
    if(snprintf(path,sizeof(path),"%s/user.reg",prefix_dir)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int fd=open(path,O_RDONLY|O_NOFOLLOW);
    if(fd<0&&errno==ENOENT) {   /* a prefix Wine never ran yet */
        if(!overlay) return 1;
        static const char header[]="WINE REGISTRY Version 2\n;; All keys relative to \\\\User\\\\S-1-5-21-0-0-0-1000\n\n";
        if(runtime_write_atomic(path,header,sizeof(header)-1,0666)<0) return -1;
        fd=open(path,O_RDONLY|O_NOFOLLOW);
    }
    if(fd<0) return -1;
    struct stat st;if(fstat(fd,&st)){int e=errno;close(fd);errno=e;return -1;}
    if(!S_ISREG(st.st_mode)){close(fd);errno=EINVAL;return -1;}
    if(st.st_size>(off_t)USER_REG_LIMIT){close(fd);errno=EFBIG;return -1;}
    size_t size=(size_t)st.st_size,extra=sizeof(value)+256;
    char *in=memory_alloc(size+1),*out=memory_alloc(size+extra);int rc=-1;
    if(!in||!out){errno=ENOMEM;goto done;}
    if(read_full(fd,(unsigned char *)in,size)!=(ssize_t)size){if(!errno)errno=EIO;goto done;}
    in[size]=0;
    if(size<20||strncmp(in,"WINE REGISTRY Version 2",23)||memchr(in,0,size)){errno=EINVAL;goto done;}
    /* Every line is kept except our value inside the EOS key; the value goes right after the key's header (and
     * time stamp line), so other values of that key stay. */
    size_t o=0;int inside=0,found=0,removed=0;
    for(size_t at=0;at<size;) {
        const char *line=in+at;const char *nl=memchr(line,'\n',size-at);size_t n=nl?(size_t)(nl-line):size-at,next=at+n+(nl?1:0);
        if(line[0]=='[') inside=eos_key_line(line,n);
        if(inside&&n>=14&&!strncasecmp(line,"\"OverlayPath\"=",14)){removed=1;at=next;continue;}
        memcpy(out+o,line,n);o+=n;out[o++]='\n';
        if(inside&&line[0]=='['){found=1;
            if(overlay){int k=snprintf(out+o,extra,"\"OverlayPath\"=\"%s\"\n",value);if(k<0||(size_t)k>=extra){errno=ENAMETOOLONG;goto done;}o+=(size_t)k;}}
        at=next;
    }
    if(overlay&&!found) {
        while(o>=2&&out[o-1]=='\n'&&out[o-2]=='\n')--o;
        int k=snprintf(out+o,extra,"\n%s %llu\n\"OverlayPath\"=\"%s\"\n",EOS_KEY,(unsigned long long)time(NULL),value);
        if(k<0||(size_t)k>=extra){errno=ENAMETOOLONG;goto done;}
        o+=(size_t)k;
    } else if(!overlay&&!removed){rc=1;goto done;}
    rc=runtime_write_atomic(path,out,o,0666);
    done:{int e=errno;if(fd>=0)close(fd);memory_free(in);memory_free(out);errno=e;}
    return rc;
}
/* ---- registry fragments for existing prefixes (prefix-media.reg, prefix-dotnet.reg) ---------------------------- */
typedef struct {const char *at;size_t n;} RegKey;
/* Key of a section header line "[name] time": the text between '[' and the last ']'. 0, or -1 not a header. */
static int reg_key(const char *line,size_t n,RegKey *k)
{
    if(n<3||line[0]!='[') return -1;
    size_t e=n;while(e>1&&line[e-1]!=']')--e;
    if(e<=2) return -1;
    k->at=line+1;k->n=e-2;return 0;
}
static int reg_key_same(const RegKey *a,const RegKey *b){return a->n==b->n&&!strncasecmp(a->at,b->at,a->n);}
/* HKLM\System (devices, services, control sets) is never taken from a fragment: PC5 1.8.7's prefix-media.reg carries four
 * Enum\WINEBUS device keys of its own prefix next to the media classes; such sections are left out. */
static int reg_key_system(const RegKey *k){return k->n>=8&&!strncasecmp(k->at,"System\\\\",8);}
static size_t reg_line(const char *s,size_t size,size_t at,size_t *next)
{
    const char *nl=memchr(s+at,'\n',size-at);size_t n=nl?(size_t)(nl-(s+at)):size-at;
    *next=at+n+(nl?1:0);if(n&&s[at+n-1]=='\r')--n;return n;
}
static int merge_cjk_registry(const char *prefix_dir, char *fragment, size_t size, size_t body);

static int prefix_registry(const char *prefix_dir,const char *fragment_path,const char *stamp,int cjk)
{
    char hive[PATH],mark[PATH],hex[65];
    if(!prefix_dir||prefix_dir[0]!='/'||!fragment_path||fragment_path[0]!='/'||!stamp||!stamp[0]||strlen(stamp)>16){errno=EINVAL;return -1;}
    for(const char *c=stamp;*c;++c) if(!((*c>='a'&&*c<='z')||(*c>='0'&&*c<='9'))){errno=EINVAL;return -1;}
    if(snprintf(hive,sizeof(hive),"%s/system.reg",prefix_dir)>=(int)sizeof(hive)||
       snprintf(mark,sizeof(mark),"%s/.ps5steam-reg-%s",prefix_dir,stamp)>=(int)sizeof(mark)){errno=ENAMETOOLONG;return -1;}
    char *frag=NULL,*old=NULL,*text=NULL,*out=NULL;size_t fsize=0,osize=0,tsize=0;RegKey *keys=NULL;int rc=-1;
    int r=runtime_read_file(fragment_path,RUNTIME_REG_FRAGMENT_LIMIT,&frag,&fsize);
    if(r){if(r==1)errno=ENOENT;goto done;}
    /* Wine's registry text only: no NUL, no UTF-16 (BOM or zero bytes), no regedit header. */
    if(!fsize||memchr(frag,0,fsize)||(fsize>=2&&(unsigned char)frag[0]==0xff&&(unsigned char)frag[1]==0xfe)||
       !strncmp(frag,"REGEDIT",7)||!strncmp(frag,"Windows Registry Editor",23)){errno=EINVAL;goto done;}
    /* Body = from the first section on; before it only the header, comments, #arch= and blank lines. */
    size_t body=fsize,next;
    for(size_t at=0;at<fsize;at=next) {
        size_t n=reg_line(frag,fsize,at,&next);const char *l=frag+at;
        if(n&&l[0]=='['){body=at;break;}
        if(n&&l[0]!=';'&&l[0]!='#'&&!(n>=23&&!strncmp(l,"WINE REGISTRY Version 2",23))){errno=EINVAL;goto done;}
    }
    if(body>=fsize){errno=EINVAL;goto done;}
    unsigned char d[32];runtime_sha256(frag+body,fsize-body,d);runtime_sha256_hex(d,hex);
    r=runtime_read_file(mark,128,&text,&tsize);
    if(!r&&tsize>=64&&!memcmp(text,hex,64)){rc=1;goto done;}
    if(r<0&&errno!=EFBIG&&errno!=EINVAL) goto done;
    memory_free(text);text=NULL;
    if(cjk){
        if(merge_cjk_registry(prefix_dir,frag,fsize,body)<0) goto done;
        goto save_stamp;
    }
    keys=memory_alloc(sizeof(RegKey)*RUNTIME_REG_KEYS);if(!keys){errno=ENOMEM;goto done;}
    size_t count=0;
    for(size_t at=body;at<fsize;at=next) {
        size_t n=reg_line(frag,fsize,at,&next);
        if(!n||frag[at]!='[') continue;
        if(count>=RUNTIME_REG_KEYS){errno=EFBIG;goto done;}
        if(reg_key(frag+at,n,&keys[count])){errno=EINVAL;goto done;}
        if(!reg_key_system(&keys[count])) ++count;
    }
    if(!count){errno=EINVAL;goto done;}
    r=runtime_read_file(hive,RUNTIME_REG_HIVE_LIMIT,&old,&osize);
    if(r){if(r==1)errno=ENOENT;goto done;}
    if(osize<23||strncmp(old,"WINE REGISTRY Version 2",23)||memchr(old,0,osize)){errno=EINVAL;goto done;}
    out=memory_alloc(osize+(fsize-body)+4);if(!out){errno=ENOMEM;goto done;}
    /* The hive with the fragment's keys left out, then the fragment (one blank line between sections). */
    size_t o=0;int skip=0;
    for(size_t at=0;at<osize;at=next) {
        size_t n=reg_line(old,osize,at,&next);RegKey k;
        if(n&&old[at]=='['&&!reg_key(old+at,n,&k)){skip=0;for(size_t i=0;i<count&&!skip;++i)skip=reg_key_same(&k,&keys[i]);}
        if(!skip){memcpy(out+o,old+at,next-at);o+=next-at;}
    }
    if(o&&out[o-1]!='\n') out[o++]='\n';
    while(o>=2&&out[o-1]=='\n'&&out[o-2]=='\n') --o;
    out[o++]='\n';
    {int drop=0;   /* the fragment without its HKLM\System sections */
     for(size_t at=body;at<fsize;at=next) {
        size_t n=reg_line(frag,fsize,at,&next);RegKey k;
        if(n&&frag[at]=='['&&!reg_key(frag+at,n,&k)) drop=reg_key_system(&k);
        if(!drop){memcpy(out+o,frag+at,next-at);o+=next-at;}
     }}
    if(out[o-1]!='\n') out[o++]='\n';
    if(runtime_write_atomic(hive,out,o,0666)<0) goto done;
save_stamp:
    hex[64]='\n';
    if(runtime_write_atomic(mark,hex,65,0666)<0) goto done;
    rc=0;
    done:{int e=errno;memory_free(frag);memory_free(old);memory_free(text);memory_free(out);memory_free(keys);errno=e;}
    return rc;
}
int runtime_prefix_registry(const char *prefix_dir,const char *fragment_path,const char *stamp)
{
    return prefix_registry(prefix_dir,fragment_path,stamp,0);
}

int runtime_prefix_cjk_registry(const char *prefix_dir, const char *fragment_path)
{
    return prefix_registry(prefix_dir,fragment_path,"cjk",1);
}

int runtime_prefix_computer_name(const char *prefix_dir)
{
    static const char NAME_KEY[]="System\\\\ControlSet001\\\\Control\\\\ComputerName\\\\ComputerName";
    static const char ACTIVE_KEY[]="System\\\\ControlSet001\\\\Control\\\\ComputerName\\\\ActiveComputerName";
    static const char VALUE[]="\"ComputerName\"=\"";
    char hive[PATH];char *old=NULL,*out=NULL;size_t osize=0;int rc=-1;
    if(!prefix_dir||prefix_dir[0]!='/'){errno=EINVAL;return -1;}
    if(snprintf(hive,sizeof(hive),"%s/system.reg",prefix_dir)>=(int)sizeof(hive)){errno=ENAMETOOLONG;return -1;}
    int r=runtime_read_file(hive,RUNTIME_REG_HIVE_LIMIT,&old,&osize);
    if(r){if(r==1)errno=ENOENT;goto done;}
    if(osize<23||strncmp(old,"WINE REGISTRY Version 2",23)||memchr(old,0,osize)){errno=EINVAL;goto done;}
    /* The name wineboot would copy: "ComputerName"="..." of the ComputerName key (at most 15 characters, a NetBIOS name,
     * no quotes or backslashes), else "PS5". */
    const char *name="PS5",*stamp="0";size_t name_n=3,stamp_n=1;int in_name=0;
    for(size_t at=0,next;at<osize;at=next) {
        size_t n=reg_line(old,osize,at,&next);const char *l=old+at;RegKey k;
        if(n&&l[0]=='['&&!reg_key(l,n,&k)) {
            if(k.n==sizeof(ACTIVE_KEY)-1&&!strncasecmp(k.at,ACTIVE_KEY,k.n)){rc=1;goto done;}
            in_name=k.n==sizeof(NAME_KEY)-1&&!strncasecmp(k.at,NAME_KEY,k.n);
            if(in_name){const char *t=k.at+k.n+1;size_t m=(size_t)(l+n-t);while(m&&*t==' '){++t;--m;}
                        size_t d=0;while(d<m&&t[d]>='0'&&t[d]<='9')++d;if(d&&d<=20){stamp=t;stamp_n=d;}}
            continue;
        }
        if(in_name&&n>sizeof(VALUE)&&!strncasecmp(l,VALUE,sizeof(VALUE)-1)&&l[n-1]=='"') {
            const char *v=l+sizeof(VALUE)-1;size_t m=n-sizeof(VALUE);int ok=m&&m<=15;
            for(size_t i=0;ok&&i<m;++i)ok=v[i]>0x20&&v[i]<0x7f&&v[i]!='"'&&v[i]!='\\';
            if(ok){name=v;name_n=m;}
        }
    }
    size_t cap=osize+sizeof(ACTIVE_KEY)+name_n+stamp_n+64;
    out=memory_alloc(cap);if(!out){errno=ENOMEM;goto done;}
    size_t o=osize;memcpy(out,old,osize);
    if(o&&out[o-1]!='\n') out[o++]='\n';
    while(o>=2&&out[o-1]=='\n'&&out[o-2]=='\n') --o;
    int w=snprintf(out+o,cap-o,"\n[%s] %.*s\n\"ComputerName\"=\"%.*s\"\n",ACTIVE_KEY,(int)stamp_n,stamp,(int)name_n,name);
    if(w<0||(size_t)w>=cap-o){errno=EOVERFLOW;goto done;}
    o+=(size_t)w;
    if(runtime_write_atomic(hive,out,o,0666)<0) goto done;
    rc=0;
    done:{int e=errno;memory_free(old);memory_free(out);errno=e;}
    return rc;
}
/* ---- values of prefix hive keys (night 2026-11-16 A21/A22/A24) ------------------------------------------- */
enum {REG_DATA,REG_NAME,REG_KEY};
static int reg_text_ok(const char *s,int kind)
{
    size_t n=0,limit=kind==REG_KEY?RUNTIME_REG_KEY_LIMIT:kind==REG_NAME?RUNTIME_REG_NAME_LIMIT:RUNTIME_REG_DATA_LIMIT;
    if(!s) return 0;
    for(;s[n];++n){unsigned char c=(unsigned char)s[n];
        if(n+1>=limit||c<0x20||c>0x7e||(kind==REG_NAME&&(c=='"'||c=='\\'||c=='='))||(kind==REG_KEY&&(c=='['||c==']'||c=='"')))return 0;}
    return n>0;
}
int runtime_reg_sz(char *out,size_t capacity,const char *text)
{
    char v[RUNTIME_REG_DATA_LIMIT];
    if(!out||!capacity||!text){errno=EINVAL;return -1;}
    out[0]=0;
    if(!text[0]){if(capacity<3){errno=ENAMETOOLONG;return -1;}memcpy(out,"\"\"",3);return 0;}
    if(reg_string(v,sizeof(v),text)) return -1;
    if(snprintf(out,capacity,"\"%s\"",v)>=(int)capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}
    return 0;
}
static int reg_default(const char *name){return name&&!strcmp(name,RUNTIME_REG_DEFAULT_VALUE);}
/* The value line's "name"= (or @= for the default value) and its length. */
static int reg_name_text(char *out,size_t cap,const char *name){return snprintf(out,cap,reg_default(name)?"@=":"\"%s\"=",name);}
/* A value line '"name"=...' (any case), or '@=...' for the default value, of one of the values for this key: its index, else -1. */
static int reg_value_index(const char *line,size_t n,const RuntimeRegValue *v,const unsigned char *mine,unsigned count)
{
    if(n>=2&&line[0]=='@'&&line[1]=='=') {for(unsigned i=0;i<count;++i) if(mine[i]&&reg_default(v[i].name)) return (int)i;return -1;}
    if(n<4||line[0]!='"') return -1;
    for(unsigned i=0;i<count;++i){
        if(!mine[i]||!v[i].name||reg_default(v[i].name)) continue;
        size_t k=strlen(v[i].name);
        if(n>=k+3&&!strncasecmp(line+1,v[i].name,k)&&line[k+1]=='"'&&line[k+2]=='=') return (int)i;
    }
    return -1;
}
static int reg_continued(const char *line,size_t n){return n&&line[n-1]=='\\';}   /* hex(...) values run over lines ending in '\' */
#define FONT_KEY "Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\"
#define SYSTEM_LINK_KEY FONT_KEY "FontLink\\\\SystemLink"
static const char cjk_link_prefix[] = "str(7):\"";
enum { CJK_LINK_START = sizeof(cjk_link_prefix) - 1 };

/* The fragment supplies one unescaped link followed by Wine's escaped NUL. */
static size_t cjk_entry_length(const char *value)
{
    static const char end[] = "\\0\"";
    const size_t suffix = sizeof(end) - 1;
    size_t n = strlen(value);
    if (n <= CJK_LINK_START + suffix || strncmp(value,cjk_link_prefix,CJK_LINK_START) ||
        strcmp(value+n-suffix,end)) return 0;
    size_t length = n - CJK_LINK_START - suffix;
    const char *entry = value + CJK_LINK_START;
    return memchr(entry,'\\',length) || memchr(entry,'"',length) ? 0 : length;
}

/* Return the number of bytes to retain from a Wine REG_MULTI_SZ before appending, or
 * zero when it already contains the entry. Refuse unrecognised data instead of overwriting it. */
static int cjk_link_insert(const char *value, size_t n, const char *new_value)
{
    size_t link_length = cjk_entry_length(new_value);
    if (!link_length || n <= CJK_LINK_START || memcmp(value,cjk_link_prefix,CJK_LINK_START) ||
        value[n - 1] != '"') return -1;

    const char *end = value + n - 1, *entry = value + CJK_LINK_START;
    int found = 0;
    for (const char *p = entry; p < end;) {
        if (*p == '"') return -1;
        if (*p++ != '\\') continue;
        const char *escape = p - 1;
        if (p == end) return -1;
        if (*p < '0' || *p > '7') { ++p; continue; }

        /* Wine writes a single NUL as \0, padded to \000 before an octal digit. */
        int code = 0;
        for (int i = 0; i < 3 && p < end && *p >= '0' && *p <= '7'; ++i)
            code = 8 * code + (*p++ - '0');
        if (code) continue;

        size_t length = escape - entry;
        if (!length) return escape == value + CJK_LINK_START && p == end ? CJK_LINK_START : -1;
        if (length == link_length && !strncasecmp(entry,new_value+CJK_LINK_START,length)) found = 1;
        entry = p;
    }
    if (entry != end) return -1;
    return found ? 0 : (int)(end - value);
}

static int prefix_reg_set(const char *prefix_dir,const char *hive,const RuntimeRegValue *v,unsigned count,int cjk)
{
    char path[PATH];char *old=NULL,*out=NULL;size_t osize=0;int rc=-1;unsigned char *mine=NULL,*done=NULL;
    int user=hive&&!strcmp(hive,"user.reg");
    if(!prefix_dir||prefix_dir[0]!='/'||!hive||(!user&&strcmp(hive,"system.reg"))||!v||!count||count>RUNTIME_REG_VALUES){errno=EINVAL;return -1;}
    size_t extra=0;
    for(unsigned i=0;i<count;++i){
        /* name NULL (data NULL): the key alone, made when missing */
        if(!reg_text_ok(v[i].key,REG_KEY)||(v[i].name?!reg_text_ok(v[i].name,REG_NAME):v[i].data!=NULL)||(v[i].data&&!reg_text_ok(v[i].data,REG_DATA))){errno=EINVAL;return -1;}
        extra+=strlen(v[i].key)+(v[i].name?strlen(v[i].name):0)+(v[i].data?strlen(v[i].data):0)+48;
    }
    if(snprintf(path,sizeof(path),"%s/%s",prefix_dir,hive)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int r=runtime_read_file(path,RUNTIME_REG_HIVE_LIMIT,&old,&osize);
    if(r==1&&user) {   /* a prefix Wine never ran yet: its user registry starts here */
        static const char header[]="WINE REGISTRY Version 2\n;; All keys relative to \\\\User\\\\S-1-5-21-0-0-0-1000\n\n";
        old=memory_alloc(sizeof(header));if(!old){errno=ENOMEM;goto done;}
        memcpy(old,header,sizeof(header));osize=sizeof(header)-1;r=0;
    }
    if(r){if(r==1)errno=ENOENT;goto done;}
    if(osize<23||strncmp(old,"WINE REGISTRY Version 2",23)||memchr(old,0,osize)){errno=EINVAL;goto done;}
    size_t cap=osize+extra+2;mine=memory_calloc(count,1);done=memory_calloc(count,1);out=memory_alloc(cap);
    if(!mine||!done||!out){errno=ENOMEM;goto done;}
    size_t o=0;
    for(size_t at=0,next;at<osize;at=next) {
        size_t n=reg_line(old,osize,at,&next);const char *l=old+at;RegKey k;
        if(!(n&&l[0]=='['&&!reg_key(l,n,&k))){memcpy(out+o,l,next-at);o+=next-at;continue;}
        /* a key header: the values meant for it, then its section (up to the next header) */
        int any=0;
        for(unsigned i=0;i<count;++i){
            int matches=strlen(v[i].key)==k.n&&!strncasecmp(v[i].key,k.at,k.n);
            if(cjk&&matches&&done[i]){errno=EINVAL;goto done;}
            mine[i]=matches&&!done[i];any|=mine[i];
        }
        memcpy(out+o,l,next-at);o+=next-at;
        if(!any) continue;
        size_t end=next,e2;
        while(end<osize){size_t m=reg_line(old,osize,end,&e2);if(m&&old[end]=='[')break;end=e2;}
        /* values already in the section are replaced in place; the others go after the header and Wine's "#" lines */
        unsigned char present[RUNTIME_REG_VALUES];memset(present,0,count);
        for(size_t a=next,b;a<end;a=b){
            size_t m=reg_line(old,osize,a,&b);
            if(cjk&&m==5&&!memcmp(old+a,"#link",5)){errno=EINVAL;goto done;}
            int ix=reg_value_index(old+a,m,v,mine,count);
            if(ix>=0){
                if(cjk&&present[ix]){errno=EINVAL;goto done;}
                present[ix]=1;
            }
        }
        size_t a=next,b;
        while(a<end){size_t m=reg_line(old,osize,a,&b);if(!m||old[a]!='#')break;memcpy(out+o,old+a,b-a);o+=b-a;a=b;}
        for(unsigned i=0;i<count;++i) if(mine[i]&&!present[i]&&v[i].name&&v[i].data){int w=reg_name_text(out+o,cap-o,v[i].name);o+=(size_t)w;w=snprintf(out+o,cap-o,"%s\n",v[i].data);o+=(size_t)w;}
        while(a<end){
            size_t m=reg_line(old,osize,a,&b);int ix=reg_value_index(old+a,m,v,mine,count);
            if(ix<0){memcpy(out+o,old+a,b-a);o+=b-a;a=b;continue;}
            /* the value's own spelling of its name is kept; the same data leaves the line as it is */
            const char *line=old+a;int dflt=reg_default(v[ix].name);size_t k=dflt?0:strlen(v[ix].name),pre=dflt?2:k+3,dn=v[ix].data?strlen(v[ix].data):0;
            if(v[ix].data&&m==pre+dn&&!memcmp(line+pre,v[ix].data,dn)){memcpy(out+o,line,b-a);o+=b-a;a=b;continue;}
            if(cjk){
                /* Keep installed aliases and append only to Wine's ordered font-link lists. */
                int insert = !strcasecmp(v[ix].key,SYSTEM_LINK_KEY) ?
                             cjk_link_insert(line+pre,m-pre,v[ix].data) : 0;
                if(insert<0){errno=EINVAL;goto done;}
                if(insert){
                    size_t keep=pre+insert;
                    memcpy(out+o,line,keep);o+=keep;
                    memcpy(out+o,v[ix].data+CJK_LINK_START,dn-CJK_LINK_START);o+=dn-CJK_LINK_START;
                    memcpy(out+o,line+m,b-a-m);o+=b-a-m;
                }else{memcpy(out+o,line,b-a);o+=b-a;}
                a=b;continue;
            }
            int more=reg_continued(line,m);a=b;
            while(more&&a<end){m=reg_line(old,osize,a,&b);more=reg_continued(old+a,m);a=b;}
            if(v[ix].data){int w=dflt?snprintf(out+o,cap-o,"@=%s\n",v[ix].data):snprintf(out+o,cap-o,"\"%.*s\"=%s\n",(int)k,line+1,v[ix].data);o+=(size_t)w;}
        }
        for(unsigned i=0;i<count;++i) if(mine[i])done[i]=1;
        next=end;
    }
    /* keys not in the hive: appended, one section per key (values in the given order) */
    for(unsigned i=0;i<count;++i){
        if(done[i]||(v[i].name&&!v[i].data)) continue;
        if(o&&out[o-1]!='\n') out[o++]='\n';
        while(o>=2&&out[o-1]=='\n'&&out[o-2]=='\n') --o;
        int w=snprintf(out+o,cap-o,"\n[%s] %llu\n",v[i].key,(unsigned long long)time(NULL));o+=(size_t)w;
        for(unsigned j=i;j<count;++j) if(!done[j]&&!strcasecmp(v[j].key,v[i].key)){
            if(v[j].name&&v[j].data){w=reg_name_text(out+o,cap-o,v[j].name);o+=(size_t)w;w=snprintf(out+o,cap-o,"%s\n",v[j].data);o+=(size_t)w;}
            done[j]=1;}
    }
    if(o==osize&&!memcmp(out,old,o)){rc=1;goto done;}
    rc=runtime_write_atomic(path,out,o,0666);   /* 0666: the title rewrites the hives on exit */
    done:{int e=errno;memory_free(old);memory_free(out);memory_free(mine);memory_free(done);errno=e;}
    return rc;
}

int runtime_prefix_reg_set(const char *prefix_dir,const char *hive,const RuntimeRegValue *values,unsigned count)
{
    return prefix_reg_set(prefix_dir,hive,values,count,0);
}

static int merge_cjk_registry(const char *prefix_dir, char *fragment, size_t size, size_t body)
{
    static const char *const keys[] = {
        FONT_KEY "Fonts", SYSTEM_LINK_KEY, SYSTEM_LINK_KEY "\\\\PS5Fallback", FONT_KEY "FontSubstitutes"
    };
    RuntimeRegValue *values = memory_calloc(RUNTIME_REG_VALUES, sizeof(*values));
    if (!values) { errno = ENOMEM; return -1; }

    const char *key = NULL;
    unsigned count = 0;
    int rc = -1;
    for (size_t at = body, next; at < size; at = next) {
        size_t n = reg_line(fragment, size, at, &next);
        char *line = fragment + at;
        if (!n || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            RegKey section;
            if (reg_key(line, n, &section)) goto invalid;
            key = NULL;
            for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
                if (reg_key_same(&section, &(RegKey){keys[i], strlen(keys[i])})) {
                    key = keys[i];
                    break;
                }
            }
            if (!key) goto invalid;
            continue;
        }

        if (!key || line[0] != '"' || count == RUNTIME_REG_VALUES) goto invalid;
        char *quote = memchr(line + 1, '"', n - 1);
        if (!quote || quote == line + 1 || quote + 2 >= line + n || quote[1] != '=') goto invalid;
        char *data = quote + 2;
        *quote = 0;
        line[n] = 0;
        if (strcmp(key, SYSTEM_LINK_KEY) == 0) {
            if (!cjk_entry_length(data)) goto invalid;
        } else if (*data != '"' || strchr(data + 1, '"') != line + n - 1) goto invalid;
        for (unsigned i = 0; i < count; ++i) {
            if (values[i].key == key && !strcasecmp(values[i].name,line + 1)) goto invalid;
        }
        values[count++] = (RuntimeRegValue){key, line + 1, data};
    }
    if (!count) goto invalid;
    rc = prefix_reg_set(prefix_dir, "system.reg", values, count, 1);
    goto done;

invalid:
    errno = EINVAL;
done:
    memory_free(values);
    return rc;
}

void runtime_cpu_describe(RuntimeCpu *cpu)
{
    if(!cpu) return;
    memset(cpu,0,sizeof(*cpu));
    snprintf(cpu->name,sizeof(cpu->name),"%s","AMD Zen 2 8-Core Processor");
    cpu->family=23;cpu->model=71;cpu->stepping=0;cpu->mhz=3500;
#if (defined(__x86_64__)||defined(__i386__))&&!defined(RUNTIME_CPU_FIXED)
    unsigned a,b,c,d,regs[12]={0};
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000000u),"c"(0));
    if(a>=0x80000004u){
        for(unsigned i=0;i<3;++i) __asm__ volatile("cpuid":"=a"(regs[i*4]),"=b"(regs[i*4+1]),"=c"(regs[i*4+2]),"=d"(regs[i*4+3]):"a"(0x80000002u+i),"c"(0));
        char brand[49];memcpy(brand,regs,48);brand[48]=0;
        char *s=brand;while(*s==' ')++s;
        size_t n=strlen(s);while(n&&s[n-1]==' ')s[--n]=0;
        int ok=n>0;for(size_t i=0;ok&&i<n;++i)ok=(unsigned char)s[i]>=0x20&&(unsigned char)s[i]<0x7f&&s[i]!='"'&&s[i]!='\\';
        if(ok) snprintf(cpu->name,sizeof(cpu->name),"%s",s);
    }
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1u),"c"(0));
    unsigned base=(a>>8)&0xf,ext=(a>>20)&0xff;
    cpu->family=base==0xf?base+ext:base;
    cpu->model=((a>>4)&0xf)|(base>=0x6?((a>>16)&0xf)<<4:0);
    cpu->stepping=a&0xf;
#endif
}
int runtime_prefix_processors(const char *prefix_dir,const RuntimeCpu *cpu,unsigned count)
{
    if(!cpu||!count||count>RUNTIME_CPU_KEYS_MAX){errno=EINVAL;return -1;}
    enum {PER=4};   /* + the System key's "AT compatible" Identifier (PC5 pc5_prefix_hardware) */
    RuntimeRegValue *v=memory_alloc(sizeof(RuntimeRegValue)*(PER*count+1));
    char (*keys)[64]=memory_alloc(64*(size_t)count);
    char name[64],id[64],mhz[16];int rc=-1;
    if(!v||!keys){errno=ENOMEM;goto done;}
    if(runtime_reg_sz(name,sizeof(name),cpu->name)) goto done;
    {char text[48];snprintf(text,sizeof(text),"AMD64 Family %u Model %u Stepping %u",cpu->family,cpu->model,cpu->stepping);
     if(runtime_reg_sz(id,sizeof(id),text)) goto done;}
    snprintf(mhz,sizeof(mhz),"dword:%08x",cpu->mhz);
    for(unsigned i=0;i<count;++i){
        snprintf(keys[i],64,"Hardware\\\\Description\\\\System\\\\CentralProcessor\\\\%u",i);
        v[i*PER+0]=(RuntimeRegValue){keys[i],"~MHz",mhz};
        v[i*PER+1]=(RuntimeRegValue){keys[i],"Identifier",id};
        v[i*PER+2]=(RuntimeRegValue){keys[i],"ProcessorNameString",name};
        v[i*PER+3]=(RuntimeRegValue){keys[i],"VendorIdentifier","\"AuthenticAMD\""};
    }
    v[PER*count]=(RuntimeRegValue){"Hardware\\\\Description\\\\System","Identifier","\"AT compatible\""};
    rc=runtime_prefix_reg_set(prefix_dir,"system.reg",v,PER*count+1);
    done:{int e=errno;memory_free(v);memory_free(keys);errno=e;}
    return rc;
}
static int write_atomic(const char *path,const void *data,size_t size,unsigned mode,int game_cache)
{
    char temporary[PATH];
    if(!path||path[0]!='/'||(!data&&size)){errno=EINVAL;return -1;}
    if(snprintf(temporary,sizeof(temporary),"%s.ps5steam-tmp",path)>=(int)sizeof(temporary)){errno=ENAMETOOLONG;return -1;}
    struct stat st;
    if(!lstat(path,&st)) {
        if(!S_ISREG(st.st_mode)){errno=S_ISLNK(st.st_mode)?ELOOP:EISDIR;return -1;}
        if(same_file_content(path,data,size)){if(!game_cache&&(st.st_mode&0777)!=(mode&0777))(void)chmod(path,(mode_t)mode);return 1;}
    } else if(errno!=ENOENT) return -1;
    /* 1.4.5 review: a fresh temporary file - an entry left at its name (a hard link to another file) is unlinked, never
     * truncated through */
    if(unlink(temporary)&&errno!=ENOENT) return -1;
    int fd=open(temporary,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,(mode_t)mode),rc=-1;
    if(fd<0) return -1;
    if((!game_cache&&fchmod(fd,(mode_t)mode))||checkpoint()||write_all(fd,data,size)||checkpoint()||fsync(fd)) goto done;
    if(close(fd)){fd=-1;goto done;}
    fd=-1;
    if(checkpoint()||rename(temporary,path))goto done;
    if(fsync_dir_of(path)&&!(game_cache&&(errno==EINVAL||errno==ENOTSUP||errno==EOPNOTSUPP)))goto done;
    rc=0;
    done:{int error=errno;if(fd>=0)close(fd);if(rc)(void)unlink(temporary);errno=error;}
    return rc;
}
int runtime_write_atomic(const char *path,const void *data,size_t size,unsigned mode)
{
    return write_atomic(path,data,size,mode,0);
}
int runtime_write_game_cache(const char *path,const void *data,size_t size)
{
    /* The fresh file is created with 0600. On exFAT there are no Unix
     * modes, and syncing the parent may be unsupported. Never for secrets. */
    return write_atomic(path,data,size,0600,1);
}
int runtime_read_file(const char *path,size_t limit,char **data,size_t *size)
{
    if(!path||!data||!size){errno=EINVAL;return -1;}
    *data=NULL;*size=0;
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);   /* a FIFO never blocks the open: refused below (not regular) */
    if(fd<0) return errno==ENOENT?1:-1;
    struct stat st;char *buffer=NULL;int rc=-1;
    if(fstat(fd,&st)) goto done;
    if(!S_ISREG(st.st_mode)){errno=EINVAL;goto done;}
    if(st.st_size<0||(uint64_t)st.st_size>limit){errno=EFBIG;goto done;}
    buffer=memory_alloc((size_t)st.st_size+1);
    if(!buffer) goto done;
    if(read_full(fd,buffer,(size_t)st.st_size)!=(ssize_t)st.st_size){errno=EIO;goto done;}
    buffer[st.st_size]=0;*data=buffer;*size=(size_t)st.st_size;buffer=NULL;rc=0;
    done:{int error=errno;if(buffer)memory_free(buffer);close(fd);errno=error;}
    return rc;
}

/* ---- capabilities ----------------------------------------------------------- */
static const struct {const char *name;uint32_t bit;} capability_names[]={
    {"return",RUNTIME_CAP_RETURN},{"exit",RUNTIME_CAP_EXIT},{"stick_keys",RUNTIME_CAP_STICK_KEYS},
    {"dualsense",RUNTIME_CAP_DUALSENSE},{"menu",RUNTIME_CAP_MENU},{"library128",RUNTIME_CAP_LIBRARY128},
    {"vkd3d",RUNTIME_CAP_VKD3D},{"hud",RUNTIME_CAP_HUD},{"deadzone",RUNTIME_CAP_DEADZONE},
    {"wine_debug",RUNTIME_CAP_WINE_DEBUG},{"media",RUNTIME_CAP_MEDIA},{"dotnet",RUNTIME_CAP_DOTNET},
    {"ds_extras",RUNTIME_CAP_DS_EXTRAS},{"ds_summary",RUNTIME_CAP_DS_SUMMARY},{"input_switch",RUNTIME_CAP_INPUT_SWITCH},
    {"mouse_wheel",RUNTIME_CAP_MOUSE_WHEEL},{"amd_ags",RUNTIME_CAP_AMD_AGS},{"vkd3d_env",RUNTIME_CAP_VKD3D_ENV},
    /* runtime 0.2.0-ps5steam.19 (docs/RUNTIME_19.md section 0) */
    {"memory_guard",RUNTIME_CAP_MEMORY_GUARD},{"audio_surround",RUNTIME_CAP_AUDIO_SURROUND},{"refresh_120",RUNTIME_CAP_REFRESH_120},
    {"players4",RUNTIME_CAP_PLAYERS4},{"pad_playstation",RUNTIME_CAP_PAD_PLAYSTATION},{"overlay",RUNTIME_CAP_OVERLAY},
    {"base_layers",RUNTIME_CAP_BASE_LAYERS},
    /* runtime 0.2.0-ps5steam.20 (docs/RUNTIME_20.md section 0) */
    {"stall_text",RUNTIME_CAP_STALL_TEXT},{"url_open",RUNTIME_CAP_URL_OPEN},
    /* runtime 0.2.0-ps5steam.21 (docs/RUNTIME_21.md section 0) */
    {"chromium_memory",RUNTIME_CAP_CHROMIUM_MEMORY},{"game_locale",RUNTIME_CAP_GAME_LOCALE},
    /* runtime 0.2.0-ps5steam.23 (docs/NIGHT_PLAN_2026-11-16_BC.md: C39, B27) */
    {"child_processes",RUNTIME_CAP_CHILD_PROCESSES},{"wine_d3d_config",RUNTIME_CAP_WINE_D3D_CONFIG},
    {"dxvk3",RUNTIME_CAP_DXVK3}};
uint32_t runtime_capability_bit(const char *name)
{
    for(size_t i=0;name&&i<sizeof(capability_names)/sizeof(capability_names[0]);++i) if(!strcmp(name,capability_names[i].name)) return capability_names[i].bit;
    return 0;
}
uint32_t runtime_version_capabilities(const char *v)
{
    return v&&!strncmp(v,"0.2.0",5)&&(!v[5]||v[5]=='-')?RUNTIME_CAP_WINE_DEBUG:0;
}
unsigned runtime_library_limit(uint32_t caps){return caps&RUNTIME_CAP_LIBRARY128?128u:32u;}

/* ---- profile generator ------------------------------------------------------- */
const char *const runtime_button_names[RUNTIME_BUTTONS]={"cross","circle","square","triangle","l1","r1","l2","r2",
    "l3","r3","up","down","left","right","options","create","touchpad"};
const char *const runtime_stick_key_names[RUNTIME_STICK_KEYS]={"left_stick_up","left_stick_down","left_stick_left","left_stick_right",
    "right_stick_up","right_stick_down","right_stick_left","right_stick_right"};
static const char *const named_keys[]={"space","enter","escape","tab","backspace","shift","ctrl","alt","pause","pageup","pagedown",
    "end","home","left","up","right","down","insert","delete","semicolon","equals","comma","minus","period","slash","backquote",
    "lbracket","backslash","rbracket","quote"};
typedef struct {char *p;size_t capacity,length;int overflow;} Text;
static void add(Text *t,const char *fmt,...) __attribute__((format(printf,2,3)));
static void add(Text *t,const char *fmt,...)
{
    if(t->overflow) return;
    va_list a;va_start(a,fmt);int n=vsnprintf(t->p+t->length,t->capacity-t->length,fmt,a);va_end(a);
    if(n<0||(size_t)n>=t->capacity-t->length){t->overflow=1;t->p[t->length]=0;return;}
    t->length+=(size_t)n;
}
void runtime_spec_init(RuntimeLaunchSpec *spec)
{
    if(!spec) return;
    memset(spec,0,sizeof(*spec));spec->arch=64;spec->graphics=RUNTIME_GFX_DXVK;spec->input_mode=RUNTIME_INPUT_XINPUT;spec->rumble=RUNTIME_RUMBLE_DEFAULT;
    spec->guard_memory=1;spec->guard_stop_after_s=spec->guard_no_frame_s=RUNTIME_KEEP;
    for(unsigned i=0;i<RUNTIME_GUARD_MARKS;++i) spec->guard_marks[i]=RUNTIME_KEEP;
}
/* ---- runtime .19 sections (docs/RUNTIME_19.md section 0) ---------------------- */
static int utf8_valid(const char *text);
const char *const runtime_overlay_text_keys[RUNTIME_OVERLAY_TEXTS]={"title","exit","statistics","controller","mouse","keyboard","close","on","off",
    "fps","frame_time","gpu","memory","free","mode_xinput","mode_mixed","mode_keyboard","mode_dualsense","mode_playstation","mode_locked","back",
    "key_shift","key_space","key_backspace","key_enter","keyboard_hint"};
int runtime_profile_path_ok(const char *v,size_t limit)
{
    size_t n=v?strnlen(v,limit):limit;
    if(n<2||n>=limit||v[0]!='/'||v[n-1]=='/') return 0;
    for(size_t i=0;i<n;++i) {
        char c=v[i];
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'||c=='/')) return 0;
        if(i&&(c=='/'||c=='.')&&v[i-1]==c) return 0;                                   /* "//", ".." ([guard] state) */
        if(c=='/'&&i+1<n&&v[i+1]=='.'&&(i+2==n||v[i+2]=='/')) return 0;               /* a "." element ([prefix] base) */
    }
    return 1;
}
int runtime_profile_text_ok(const char *v,size_t limit)
{
    size_t n=v?strnlen(v,limit):limit;
    if(!n||n>=limit||!utf8_valid(v)) return 0;
    for(size_t i=0;i<n;++i) if((unsigned char)v[i]<0x20u||v[i]==0x7f) return 0;
    return 1;
}
/* ---- runtime .20 [stall] (docs/RUNTIME_20.md section 0) ---------------------- */
const char *const runtime_stall_text_keys[RUNTIME_STALL_TEXTS]={"first","first_note","frozen","close","close_menu","hint"};
int runtime_stall_text_ok(unsigned key,const char *v)
{
    unsigned times=0;
    if(key>=RUNTIME_STALL_TEXTS||!runtime_profile_text_ok(v,RUNTIME_STALL_TEXT)) return 0;
    for(const unsigned char *p=(const unsigned char *)v;*p;++p) {
        if(*p==0xc2&&p[1]>=0x80&&p[1]<=0x9f) return 0;                             /* C1 controls (U+0080..U+009F) */
        if(*p=='{'&&!strncmp((const char *)p,RUNTIME_STALL_TIME,6)) ++times;
    }
    return key==0||key==2?times<=1:times==0;
}
/* ---- runtime .20 [url] (docs/RUNTIME_20.md section 0.2) ----------------------- */
const char *const runtime_url_text_keys[RUNTIME_URL_TEXTS]={"title","scan","code","close"};
int runtime_url_text_ok(unsigned key,const char *v)
{
    unsigned codes=0;
    if(key>=RUNTIME_URL_TEXTS||!runtime_stall_text_ok(1,v)) return 0;   /* [stall]'s rule, no {time} (first_note) */
    for(const char *p=v;(p=strstr(p,RUNTIME_URL_CODE));p+=6) ++codes;
    return key==2?codes<=1:codes==0;
}
int runtime_key_mouse_wheel(const char *k)
{
    static const char *const more[]={"mouse_x1","mouse_x2","mouse_wheel_up","mouse_wheel_down","mouse_wheel_left","mouse_wheel_right"};
    if(!k) return 0;
    for(size_t i=0;i<sizeof(more)/sizeof(more[0]);++i) if(!strcmp(k,more[i])) return 1;
    return 0;
}
int runtime_key_valid(const char *k)
{
    if(!k) return 0;
    size_t n=strlen(k);
    if(!n) return 1;
    if(!strcmp(k,"none")||!strcmp(k,"mouse_left")||!strcmp(k,"mouse_right")||!strcmp(k,"mouse_middle")||runtime_key_mouse_wheel(k)) return 1;
    if(n==1) return (k[0]>='a'&&k[0]<='z')||(k[0]>='0'&&k[0]<='9');
    if((n==2||n==3)&&k[0]=='f'&&k[1]>='1'&&k[1]<='9') {
        if(n==2) return 1;
        if(k[2]<'0'||k[2]>'9') return 0;
        int f=(k[1]-'0')*10+(k[2]-'0');return f>=10&&f<=24;
    }
    if(n==7&&!memcmp(k,"vk:0x",5)) {
        int h=hexval(k[5]),l=hexval(k[6]);
        return h>=0&&l>=0&&(h|l)&&!(k[5]>='A'&&k[5]<='F')&&!(k[6]>='A'&&k[6]<='F');
    }
    for(size_t i=0;i<sizeof(named_keys)/sizeof(named_keys[0]);++i) if(!strcmp(k,named_keys[i])) return 1;
    return 0;
}
/* Strict UTF-8 (no overlongs, surrogates or code points above U+10FFFF). */
static int utf8_valid(const char *text)
{
    for(const unsigned char *p=(const unsigned char *)text;*p;) {
        unsigned c=*p,k=c<0x80?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:(c&0xf8)==0xf0?4:0,cp;
        if(!k||(k==2&&c<0xc2)) return 0;
        cp=k==1?c:k==2?c&0x1f:k==3?c&0x0f:c&0x07;
        for(unsigned i=1;i<k;++i){if((p[i]&0xc0)!=0x80)return 0;cp=cp<<6|(p[i]&0x3fu);}
        if((k==3&&(cp<0x800||(cp>=0xd800&&cp<=0xdfff)))||(k==4&&(cp<0x10000||cp>0x10ffff))) return 0;
        p+=k;
    }
    return 1;
}
static int windows_char_ok(unsigned char c){return c>=0x20&&c!=0x7f&&c!=':'&&c!='\\'&&c!='<'&&c!='>'&&c!='"'&&c!='|'&&c!='?'&&c!='*';}
/* Append components of a '/'- (posix) or '/' or '\'-separated (relative) path. */
static int append_components(char *out,size_t capacity,size_t *used,const char *path,int relative,unsigned *count)
{
    const char *p=path;
    while(*p) {
        while(*p=='/'||(relative&&*p=='\\')) ++p;
        if(!*p) break;
        const char *b=p;
        while(*p&&*p!='/'&&!(relative&&*p=='\\')) ++p;
        size_t k=(size_t)(p-b);
        if(k==1&&b[0]=='.') continue;
        if(k==2&&b[0]=='.'&&b[1]=='.') return relative?RUNTIME_E_EXECUTABLE:RUNTIME_E_INSTALL_DIR;
        for(size_t i=0;i<k;++i) if(!windows_char_ok((unsigned char)b[i])) return relative?RUNTIME_E_EXECUTABLE:RUNTIME_E_INSTALL_DIR;
        /* Windows drops trailing dots/spaces: such a name never matches. */
        if(b[k-1]=='.'||b[k-1]==' ') return relative?RUNTIME_E_EXECUTABLE:RUNTIME_E_INSTALL_DIR;
        if(*used+1+k>=capacity||*used+1+k>259) return RUNTIME_E_PATH_LONG;
        out[(*used)++]='\\';memcpy(out+*used,b,k);*used+=k;out[*used]=0;++*count;
    }
    return RUNTIME_OK;
}
int runtime_windows_path(const char *posix_dir,const char *relative,char *out,size_t capacity)
{
    if(!posix_dir||posix_dir[0]!='/'||!out||capacity<4) return RUNTIME_E_ARGUMENT;
    if(!utf8_valid(posix_dir)) return RUNTIME_E_INSTALL_DIR;
    if(relative&&!utf8_valid(relative)) return RUNTIME_E_EXECUTABLE;
    size_t used=2;unsigned count=0;memcpy(out,"Z:",3);
    int rc=append_components(out,capacity,&used,posix_dir,0,&count);
    if(!rc&&relative) rc=append_components(out,capacity,&used,relative,1,&count);
    if(rc){out[0]=0;return rc;}
    if(!count){out[2]='\\';out[3]=0;}
    return RUNTIME_OK;
}
int runtime_windows_path_at(const char *windows_dir,const char *relative,char *out,size_t capacity)
{
    if(!windows_dir||!out||capacity<4) return RUNTIME_E_ARGUMENT;
    size_t n=strlen(windows_dir);
    /* "X:\name\name": a drive letter, then non-empty Windows-safe names without trailing dot/space. */
    if(n<3||n>259||n>=capacity||!((windows_dir[0]>='A'&&windows_dir[0]<='Z')||(windows_dir[0]>='a'&&windows_dir[0]<='z'))||windows_dir[1]!=':'||windows_dir[2]!='\\'||!utf8_valid(windows_dir)) return RUNTIME_E_INSTALL_DIR;
    unsigned count=0;
    for(size_t i=3,start=3;i<=n;++i) {
        if(i<n&&windows_dir[i]!='\\'){if(!windows_char_ok((unsigned char)windows_dir[i]))return RUNTIME_E_INSTALL_DIR;continue;}
        if(i==start||windows_dir[i-1]=='.'||windows_dir[i-1]==' ') return RUNTIME_E_INSTALL_DIR;
        ++count;start=i+1;
    }
    if(!count) return RUNTIME_E_INSTALL_DIR;
    memcpy(out,windows_dir,n+1);size_t used=n;
    if(relative){if(!utf8_valid(relative)){out[0]=0;return RUNTIME_E_EXECUTABLE;}int rc=append_components(out,capacity,&used,relative,1,&count);if(rc){out[0]=0;return rc;}}
    return RUNTIME_OK;
}
/* Wine loads one bounded table on a failed lookup. The spelling is exact
 * (pw_cwd_links_parse / find_link_locked), and the first matching row wins.
 * game_lock serializes edits while Wine is stopped. */
#define STEAM_LINK_TABLE ".pw-symlinks"
#define STEAM_LINK_OWNER ".ps5pcgl-steam-link"
enum { STEAM_LINK_BYTES=4096, STEAM_LINK_COUNT=64 };
static int steam_link_name(const char *name)
{
    size_t n=name?strlen(name):0;
    if(!n||n>200||!utf8_valid(name)||name[n-1]=='.'||name[n-1]==' '||
       !strcasecmp(name,STEAM_LINK_TABLE)||!strcasecmp(name,STEAM_LINK_TABLE ".ps5steam-tmp")||
       !strcasecmp(name,STEAM_LINK_TABLE ".new"))return 0;
    for(size_t i=0;i<n;++i)if(!windows_char_ok((unsigned char)name[i])||name[i]=='/')return 0;
    return 1;
}
/* Do not create parents on removal, or descend through a substituted directory. */
static int steam_common(const char *prefix,char common[PATH],int create)
{
    if(!prefix||*prefix!='/'||strpbrk(prefix,"\t\n")){errno=EINVAL;return -1;}
    if(snprintf(common,PATH,"%s/" RUNTIME_STEAM_COMMON,prefix)>=PATH){errno=ENAMETOOLONG;return -1;}
    char *root_end=common+strlen(prefix);
    for(char *p=root_end;;p++){
        if(*p&&*p!='/')continue;
        char c=*p;*p=0;
        struct stat st;
        if(lstat(common,&st)){
            if(errno!=ENOENT||!create)return errno==ENOENT?1:-1;
            if(p==root_end||mkdir(common,0777)||chmod(common,0777))return -1;
        }else if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
        if(!c)break;
        *p=c;
    }
    return 0;
}
/* Preserve even unrecognised foreign lines verbatim. A missing final LF is
 * legal in Wine. Never feed its parser a truncated table or an embedded NUL. */
static int steam_table(const char *common,const char *name,const char *remove_target,const char *add,const char *owner)
{
    char path[PATH],out[STEAM_LINK_BYTES+1],*in=NULL;
    if(snprintf(path,sizeof(path),"%s/" STEAM_LINK_TABLE,common)>=PATH){errno=ENAMETOOLONG;return -1;}
    struct stat st;
    if(lstat(path,&st)){
        if(errno!=ENOENT)return -1;
        if(!add)return 0;
    }else if(!S_ISREG(st.st_mode)||st.st_nlink>1){errno=EINVAL;return -1;}
    size_t len=0,used=0,key=strlen(name);
    if(runtime_read_file(path,STEAM_LINK_BYTES,&in,&len)<0)return -1;
    if(len&&memchr(in,0,len)){memory_free(in);errno=EINVAL;return -1;}
    unsigned rows=0;
    for(size_t pos=0;pos<len;){
        const char *line=in+pos,*lf=memchr(line,'\n',len-pos);
        size_t n=lf?(size_t)(lf-line):len-pos,bytes=n+!!lf;
        int match=n>key&&line[key]=='\t'&&!memcmp(line,name,key);
        if(match&&remove_target)match=n-key-1==strlen(remove_target)&&!memcmp(line+key+1,remove_target,n-key-1);
        if(!match){
            memcpy(out+used,line,bytes);used+=bytes;
            if(n&&memchr(line,'\t',n))++rows;
        }
        pos+=bytes;
    }
    memory_free(in);
    if(add){
        if(rows>=STEAM_LINK_COUNT){errno=ENOSPC;return -1;}
        /* The 64 slots are shared with dosdevices. Put the game first
         * and preserve a foreign final line even when it lacks a newline. */
        size_t n=strlen(add);
        if(used+key+n+2>STEAM_LINK_BYTES){errno=EFBIG;return -1;}
        memmove(out+key+n+2,out,used);
        memcpy(out,name,key);out[key]='\t';
        memcpy(out+key+1,add,n);out[key+n+1]='\n';
        used+=key+n+2;
        /* Claim only a validated entry. Make cleanup possible even if the
         * process stops immediately after the table rename. */
        if(runtime_write_atomic(owner,out,key+n+1,0600)<0)return -1;
    }else if(used==len)return 0;
    if(!used)return unlink(path)||fsync_dir_of(path)?-1:0;
    return runtime_write_atomic(path,out,used,0666)<0?-1:0;
}
/* The prefix is per game. Remember the exact pair outside common so reset
 * (which carries Program Files forward) needs neither appinfo nor a mount.
 * Never use a recorded target as a filesystem path. */
static int steam_unpublish(const char *common,const char *owner,const char *next)
{
    char *record=NULL;size_t len;
    struct stat st;
    if(lstat(owner,&st))return errno==ENOENT?0:-1;
    if(!S_ISREG(st.st_mode)||st.st_nlink>1){errno=EINVAL;return -1;}
    int rc=runtime_read_file(owner,PATH+201,&record,&len);
    if(rc)return rc<0?-1:0;
    char *target=strchr(record,'\t');
    if(!target||strlen(record)!=len||target[1]!='/'||strpbrk(target+1,"\t\n")){
        memory_free(record);errno=EINVAL;return -1;
    }
    *target++=0;
    if(!steam_link_name(record)){memory_free(record);errno=EINVAL;return -1;}
    if(next&&!strcmp(record,next)){memory_free(record);return 0;}
    char path[PATH],buf[PATH];
    if(snprintf(path,sizeof(path),"%s/%s",common,record)>=PATH){errno=ENAMETOOLONG;rc=-1;}
    else if(!lstat(path,&st)){
        if(S_ISLNK(st.st_mode)){
            ssize_t n=readlink(path,buf,sizeof(buf));
            if(n<0)rc=-1;
            else if((size_t)n==strlen(target)&&!memcmp(buf,target,(size_t)n))rc=unlink(path);
        }
    }else if(errno!=ENOENT)rc=-1;
    if(!rc)rc=steam_table(common,record,target,NULL,NULL);
    if(!rc)rc=unlink(owner);
    int e=errno;memory_free(record);errno=e;return rc;
}
int runtime_prefix_steam_unlink(const char *prefix)
{
    char common[PATH],owner[PATH];
    int rc=steam_common(prefix,common,0);if(rc)return rc<0?-1:0;
    snprintf(owner,sizeof(owner),"%s/" STEAM_LINK_OWNER,prefix);
    return steam_unpublish(common,owner,NULL);
}
static int steam_link(const char *prefix,const char *name,const char *game,char *windows,size_t capacity,int virtual_ok)
{
    if(windows&&capacity)windows[0]=0;
    if(!windows||!capacity||!game||*game!='/'||strpbrk(game,"\t\n")){errno=EINVAL;return -1;}
    if(!steam_link_name(name))return 1;
    size_t win_len=sizeof(RUNTIME_STEAM_COMMON_WINDOWS)+strlen(name);
    if(strlen(game)>=PATH||win_len>=capacity||win_len>259){errno=ENAMETOOLONG;return -1;}
    char common[PATH],path[PATH],owner[PATH],record[PATH+202];
    if(steam_common(prefix,common,1))return -1;
    if(snprintf(path,sizeof(path),"%s/%s",common,name)>=PATH){errno=ENAMETOOLONG;return -1;}
    snprintf(owner,sizeof(owner),"%s/" STEAM_LINK_OWNER,prefix);
    snprintf(record,sizeof(record),"%s\t%s",name,game);
    struct stat st;int linked=0,created=0;
    if(!lstat(path,&st)){
        if(!S_ISLNK(st.st_mode)){
            /* Wine may already have loaded the table through a sibling. */
            return steam_table(common,name,NULL,NULL,NULL)?-1:1;
        }
        char have[PATH];ssize_t n=readlink(path,have,sizeof(have));
        if(n<0)return -1;
        linked=(size_t)n==strlen(game)&&!memcmp(have,game,(size_t)n);
        if(!linked&&unlink(path))return -1;
    }else if(errno!=ENOENT)return -1;
    if(!linked){
        if(!symlink(game,path))linked=created=1;
        else if(errno!=EPERM&&errno!=ENOTSUP&&errno!=EOPNOTSUPP&&errno!=ENOSYS)return -1;
        else if(!virtual_ok)return 1;
    }
    if(steam_unpublish(common,owner,name)||
       steam_table(common,name,NULL,linked?NULL:game,owner)||
       (linked&&runtime_write_atomic(owner,record,strlen(record),0600)<0)){
        int e=errno;if(created)(void)unlink(path);errno=e;return -1;
    }
    snprintf(windows,capacity,RUNTIME_STEAM_COMMON_WINDOWS "\\%s",name);
    return 0;
}
int runtime_prefix_steam_link(const char *prefix,const char *name,const char *game,char *windows,size_t capacity)
{
    return steam_link(prefix,name,game,windows,capacity,1);
}
int runtime_prefix_steam_link_offline(const char *prefix,const char *name,const char *game,char *windows,size_t capacity)
{
    /* Fresh installs default to ON. Keep the existing Z: fallback in titles. */
    return steam_link(prefix,name,game,windows,capacity,0);
}
int runtime_profile_id(uint32_t appid,char out[32])
{
    if(!out) return -1;
    return game_id_stem(appid,out,32)<0?-1:0;
}
/* Name: control characters -> space, invalid UTF-8 -> '?', trimmed, <= 96 bytes on a character boundary. */
static int clean_name(const char *in,uint32_t appid,char out[97])
{
    size_t used=0;const unsigned char *p=(const unsigned char *)in;
    while(*p&&used<96) {
        unsigned c=*p,k=c<0x80?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:(c&0xf8)==0xf0?4:0;
        int ok=k!=0;
        for(unsigned i=1;ok&&i<k;++i) ok=(p[i]&0xc0)==0x80;
        if(ok&&k==2&&c<0xc2) ok=0;
        if(!ok){out[used++]='?';++p;continue;}
        if(used+k>96) break;
        if(k==1&&(c<0x20||c==0x7f)) out[used++]=' ';
        else {memcpy(out+used,p,k);used+=k;}
        p+=k;
    }
    out[used]=0;
    size_t b=0;while(out[b]==' ')++b;
    if(b) memmove(out,out+b,used-b+1),used-=b;
    while(used&&out[used-1]==' ') out[--used]=0;
    if(!used) snprintf(out,97,"Steam %u",appid);
    return RUNTIME_OK;
}
static int has_exe(const char *path)
{
    size_t n=strlen(path);
    if(n<4) return 0;
    const char *e=path+n-4;
    return e[0]=='.'&&(e[1]|32)=='e'&&(e[2]|32)=='x'&&(e[3]|32)=='e';
}
static int dll_chars(const char *s)
{
    for(;*s;++s) if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||*s==','||*s=='='||*s==';'||*s=='.'||*s=='_'||*s=='-'||*s=='*')) return 0;
    return 1;
}
static int contains_ci(const char *text,const char *word)
{
    size_t n=strlen(word);
    for(;*text;++text){size_t i=0;while(i<n&&text[i]&&((text[i]|32)==word[i]))++i;if(i==n)return 1;}
    return 0;
}
static int same_dll(const char *name,size_t n,const char *dll)
{
    size_t k=strlen(dll);
    if(n&&name[0]=='*') ++name,--n;
    if(n!=k&&!(n==k+4&&name[k]=='.'&&(name[k+1]|32)=='d'&&(name[k+2]|32)=='l'&&(name[k+3]|32)=='l')) return 0;
    for(size_t i=0;i<k;++i) if((name[i]|32)!=(dll[i]|32)) return 0;
    return 1;
}
int runtime_dll_overrides_set(char *text,size_t capacity,const char *dll,const char *order)
{
    char out[1024];size_t used=0;
    if(!text||!dll||!dll[0]||!order||!memchr(text,0,capacity)||!dll_chars(dll)||!dll_chars(order)||strchr(dll,';')||strchr(dll,',')||
       strchr(dll,'=')||strchr(order,';')||strchr(order,'=')){errno=EINVAL;return -1;}
    for(const char *e=text;*e;) {
        const char *end=strchr(e,';');if(!end) end=e+strlen(e);
        const char *eq=memchr(e,'=',(size_t)(end-e)),*names_end=eq?eq:end;
        size_t start=used;int kept=0;
        if(used&&used<sizeof(out)) out[used++]=';';
        for(const char *n=e;n<names_end;) {
            const char *ne=memchr(n,',',(size_t)(names_end-n));if(!ne) ne=names_end;
            size_t k=(size_t)(ne-n);
            if(k&&!same_dll(n,k,dll)) {
                if(used+k+1>=sizeof(out)){errno=ENAMETOOLONG;return -1;}
                if(kept) out[used++]=',';
                memcpy(out+used,n,k);used+=k;kept=1;
            }
            n=ne<names_end?ne+1:ne;
        }
        if(kept) {
            size_t k=(size_t)(end-names_end);  /* "=order" (or nothing for a bare name) */
            if(used+k>=sizeof(out)){errno=ENAMETOOLONG;return -1;}
            memcpy(out+used,names_end,k);used+=k;
        } else used=start;
        e=*end?end+1:end;
    }
    int n=snprintf(out+used,sizeof(out)-used,"%s%s=%s",used?";":"",dll,order);
    if(n<0||used+(size_t)n>=capacity||used+(size_t)n>=sizeof(out)){errno=ENAMETOOLONG;return -1;}
    memcpy(text,out,used+(size_t)n+1);
    return 0;
}
/* A pad mode (xinput, dualsense) is the pad alone: a keyboard preset would bring its key bindings and the
 * stick cursor along (pw_game_input_overlay keeps a preset's bindings under the profile's mode = xinput), so
 * "Pad Xbox" chosen on an old game with the arrows default became the mixed mode. The Xbox-pad preset only
 * sets mode = xinput, so under dualsense it goes too. Pad and keys at once: RUNTIME_INPUT_MIXED. */
int runtime_preset_dropped(unsigned input_mode,int preset)
{
    if(preset<0||preset>=RUNTIME_PRESET_COUNT) return 0;
    return input_mode==RUNTIME_INPUT_DUALSENSE||input_mode==RUNTIME_INPUT_PLAYSTATION||(input_mode==RUNTIME_INPUT_XINPUT&&preset!=RUNTIME_PRESET_XINPUT);
}
int runtime_profile_render(const RuntimeLaunchSpec *s,uint32_t caps,char *out,size_t capacity,size_t *length)
{
    if(!s||!out||capacity<2) return RUNTIME_E_ARGUMENT;
    out[0]=0;if(length)*length=0;
    if(!s->appid) return RUNTIME_E_APPID;
    if(s->arch!=32&&s->arch!=64) return RUNTIME_E_ARCH;
    if(s->graphics>=RUNTIME_GFX_COUNT) return RUNTIME_E_GRAPHICS;
    if(s->graphics==RUNTIME_GFX_D3D12&&!(caps&RUNTIME_CAP_VKD3D)) return RUNTIME_E_UNSUPPORTED;
    if(s->input_mode>=RUNTIME_INPUT_COUNT||s->mouse_stick>RUNTIME_STICK_RIGHT||s->mouse_speed>20000||s->deadzone>RUNTIME_DEADZONE_MAX||
       s->trigger_deadzone>RUNTIME_DEADZONE_MAX||s->rumble>100||s->trigger_rumble>100||s->trigger_resistance>100||s->light_bar_set>1||
       s->light_bar>0xFFFFFFu||s->input_switch>1) return RUNTIME_E_INPUT;
    if(s->input_mode==RUNTIME_INPUT_DUALSENSE&&!(caps&RUNTIME_CAP_DUALSENSE)) return RUNTIME_E_UNSUPPORTED;
    if(s->input_mode==RUNTIME_INPUT_PLAYSTATION&&!(caps&RUNTIME_CAP_PAD_PLAYSTATION)) return RUNTIME_E_UNSUPPORTED;
    /* Runtime .19 sections: checked whatever the capabilities (a bad value is a caller's bug), written only with them. */
    if(s->players>RUNTIME_PLAYERS_MAX||(s->speakers&&s->speakers!=2&&s->speakers!=6&&s->speakers!=8)) return RUNTIME_E_INPUT;
    if((s->refresh&&s->refresh!=60&&s->refresh!=120)) return RUNTIME_E_DISPLAY;
    if(s->guard>1||s->guard_memory>1||s->overlay>1||s->pad_switch>1||s->base_count>RUNTIME_BASE_MAX) return RUNTIME_E_ARGUMENT;
    if(s->guard_stop_after_s!=RUNTIME_KEEP&&(!s->guard_stop_after_s||s->guard_stop_after_s>RUNTIME_GUARD_STOP_AFTER_MAX)) return RUNTIME_E_ARGUMENT;
    if(s->guard_no_frame_s!=RUNTIME_KEEP&&s->guard_no_frame_s>RUNTIME_GUARD_NO_FRAME_MAX) return RUNTIME_E_ARGUMENT;
    if(!memchr(s->guard_state,0,sizeof(s->guard_state))||(s->guard_state[0]&&!runtime_profile_path_ok(s->guard_state,RUNTIME_GUARD_PATH))) return RUNTIME_E_ARGUMENT;
    for(unsigned i=0;i<RUNTIME_GUARD_TEXTS;++i)
        if(!memchr(s->guard_text[i],0,RUNTIME_GUARD_TEXT)||(s->guard_text[i][0]&&!runtime_profile_text_ok(s->guard_text[i],RUNTIME_GUARD_TEXT))) return RUNTIME_E_ARGUMENT;
    for(unsigned i=0;i<RUNTIME_OVERLAY_TEXTS;++i)
        if(!memchr(s->overlay_text[i],0,RUNTIME_OVERLAY_TEXT)||(s->overlay_text[i][0]&&!runtime_profile_text_ok(s->overlay_text[i],RUNTIME_OVERLAY_TEXT))) return RUNTIME_E_ARGUMENT;
    for(unsigned i=0;i<RUNTIME_STALL_TEXTS;++i)
        if(!memchr(s->stall_text[i],0,RUNTIME_STALL_TEXT)||(s->stall_text[i][0]&&!runtime_stall_text_ok(i,s->stall_text[i]))) return RUNTIME_E_ARGUMENT;
    if(s->url_open>1) return RUNTIME_E_ARGUMENT;
    for(unsigned i=0;i<RUNTIME_URL_TEXTS;++i)
        if(!memchr(s->url_text[i],0,RUNTIME_URL_TEXT)||(s->url_text[i][0]&&!runtime_url_text_ok(i,s->url_text[i]))) return RUNTIME_E_ARGUMENT;
    for(unsigned i=0;i<s->base_count;++i) {
        if(!memchr(s->base[i],0,RUNTIME_BASE_PATH)||!runtime_profile_path_ok(s->base[i],RUNTIME_BASE_PATH)) return RUNTIME_E_ARGUMENT;
        for(unsigned k=0;k<i;++k) if(!strcmp(s->base[i],s->base[k])) return RUNTIME_E_ARGUMENT;   /* the title refuses a repeat */
    }
    if(s->scaling>RUNTIME_SCALING_STRETCH||s->cpu>RUNTIME_CPU_TRANSLATOR||s->view_desktop>1||s->show_fps>1||s->thread_scheduling>1||
       s->shared_input>1||s->fast_clock>1) return RUNTIME_E_DISPLAY;
    /* runtime .37 (hud): the title's ranges */
    if(s->hud>1||s->hud_corner>=RUNTIME_HUD_CORNERS||s->hud_size>(s->hud_xl?3:2)||s->fps_limit>RUNTIME_FPS_LIMIT_MAX) return RUNTIME_E_DISPLAY;
    /* [debug] env: exactly what the pinned parser accepts (5 lines, families, title-owned names, HUD vs show_fps). */
    if(s->env_count>RUNTIME_ENV_MAX||prospero_env_list_check(s->env,s->env_count,s->show_fps,NULL)||s->vkd3d_no_present_wait>1) return RUNTIME_E_ENV;
    for(unsigned i=0;i<s->env_count;++i) if(prospero_env_pad_switch(s->env[i])) return RUNTIME_E_ENV;
    for(unsigned i=0;!(caps&RUNTIME_CAP_VKD3D_ENV)&&i<s->env_count;++i) if(!strncmp(s->env[i],"VKD3D_",6)) return RUNTIME_E_ENV;
    /* LC_ALL only for a title that takes it (runtime .21, game_locale): an older parser refuses the whole profile. */
    for(unsigned i=0;!(caps&RUNTIME_CAP_GAME_LOCALE)&&i<s->env_count;++i) if(!strncmp(s->env[i],"LC_ALL=",7)) return RUNTIME_E_ENV;
    /* WINE_D3D_CONFIG likewise (runtime .23, wine_d3d_config). */
    for(unsigned i=0;!(caps&RUNTIME_CAP_WINE_D3D_CONFIG)&&i<s->env_count;++i) if(!strncmp(s->env[i],"WINE_D3D_CONFIG=",16)) return RUNTIME_E_ENV;
    if(!memchr(s->winedebug,0,sizeof(s->winedebug))||(s->winedebug[0]&&!prospero_winedebug_check(s->winedebug))) return RUNTIME_E_ENV;
    unsigned w=s->desktop_width?s->desktop_width:1920,h=s->desktop_height?s->desktop_height:1080;
    if(w<320||w>3840||h<200||h>2160) return RUNTIME_E_DISPLAY;
    if(!memchr(s->name,0,sizeof(s->name))||!memchr(s->install_dir,0,sizeof(s->install_dir))||!memchr(s->executable,0,sizeof(s->executable))||
       !memchr(s->working_dir,0,sizeof(s->working_dir))||!memchr(s->arguments,0,sizeof(s->arguments))||
       !memchr(s->extra_dll_overrides,0,sizeof(s->extra_dll_overrides))||!memchr(s->preset,0,sizeof(s->preset))||
       !memchr(s->switch_preset,0,sizeof(s->switch_preset))||!memchr(s->windows_dir,0,sizeof(s->windows_dir))) return RUNTIME_E_ARGUMENT;
    char name[97],exe[260],cwd[260],args[513],dll[257];
    clean_name(s->name,s->appid,name);
    if(s->install_dir[0]!='/') return RUNTIME_E_INSTALL_DIR;
    if(!s->executable[0]) return RUNTIME_E_EXECUTABLE;
    /* L2: the game folder as C:\...\steamapps\common\<installdir> (a link in the prefix) instead of Z:\<install_dir>. */
    const char *wd=s->windows_dir[0]?s->windows_dir:NULL;
    int rc=wd?runtime_windows_path_at(wd,s->executable,exe,sizeof(exe)):runtime_windows_path(s->install_dir,s->executable,exe,sizeof(exe));
    if(rc) return rc;
    {const char *leaf=strrchr(exe,'\\');if(!has_exe(exe)||!leaf||strlen(leaf+1)<=4) return RUNTIME_E_EXECUTABLE;}
    char exe_only[260];int base=wd?runtime_windows_path_at(wd,NULL,exe_only,sizeof(exe_only)):runtime_windows_path(s->install_dir,NULL,exe_only,sizeof(exe_only));
    if(base) return base;
    if(!strcmp(exe,exe_only)) return RUNTIME_E_EXECUTABLE;
    if(s->working_dir_root) strcpy(cwd,exe_only);
    else if(s->working_dir[0]) {
        rc=wd?runtime_windows_path_at(wd,s->working_dir,cwd,sizeof(cwd)):runtime_windows_path(s->install_dir,s->working_dir,cwd,sizeof(cwd));
        if(rc) return rc==RUNTIME_E_EXECUTABLE?RUNTIME_E_WORKING_DIR:rc;
    } else {
        memcpy(cwd,exe,sizeof(cwd));char *slash=strrchr(cwd,'\\');
        if(slash==cwd+2) slash[1]=0; else *slash=0;
    }
    /* Arguments: trimmed, printable, balanced quotes (pw_wine_launch_split). */
    {
        const char *a=s->arguments;while(*a==' ')++a;
        size_t n=strlen(a);while(n&&a[n-1]==' ')--n;
        if(n>512||!utf8_valid(a)) return RUNTIME_E_ARGUMENTS;
        unsigned quotes=0;
        for(size_t i=0;i<n;++i){unsigned char c=(unsigned char)a[i];if(c<0x20||c==0x7f)return RUNTIME_E_ARGUMENTS;quotes+=c=='"';}
        if(quotes&1) return RUNTIME_E_ARGUMENTS;
        memcpy(args,a,n);args[n]=0;
    }
    {
        /* Direct3D 12: VKD3D-Proton's d3d12/d3d12core from the prefix (PC5 tools/make-prefix.py, upstream PR #711) over
         * DXVK's dxgi; native first, Wine's own when the DLL is missing. */
        static const char *const table[RUNTIME_GFX_COUNT]={"","","d3d8,d3d9,d3d10core,d3d11,dxgi=n","",
            "d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b","d3d8,d3d9,d3d10core,d3d11,dxgi=b"};
        const char *extra=s->extra_dll_overrides;
        if(!dll_chars(extra)||(s->graphics==RUNTIME_GFX_OPENGL&&contains_ci(extra,"opengl32"))) return RUNTIME_E_DLL_OVERRIDES;
        int n=snprintf(dll,sizeof(dll),"%s%s%s",table[s->graphics],table[s->graphics][0]&&extra[0]?";":"",extra);
        if(n<0||(size_t)n>=sizeof(dll)||s->ddraw_builtin>1||s->ags_builtin>2) return RUNTIME_E_DLL_OVERRIDES;
        /* Wine's ddraw instead of the game's own copy (a wrapper DLL beside the exe; the table never names ddraw). */
        if(s->ddraw_builtin&&runtime_dll_overrides_set(dll,sizeof(dll),"ddraw","b")) return RUNTIME_E_DLL_OVERRIDES;
        /* Wine's AMD GPU services over the game's (it reports a driver; AMD's finds none on the console), as Proton does;
         * none at all when the game ships none (2: Windows has no AGS of its own; Wine's copy recursed to a stack overflow). */
        if(s->ags_builtin&&(caps&RUNTIME_CAP_AMD_AGS)&&runtime_dll_overrides_set(dll,sizeof(dll),"amd_ags_x64",s->ags_builtin==2?"d":"b")) return RUNTIME_E_DLL_OVERRIDES;
    }
    int preset=-1;
    if(s->preset[0]) {
        for(int i=0;i<RUNTIME_PRESET_COUNT;++i) if(!strcmp(s->preset,runtime_preset_name(i))) preset=i;
        if(preset<0) return RUNTIME_E_PRESET;
        if(preset==RUNTIME_PRESET_WASD&&!(caps&RUNTIME_CAP_STICK_KEYS)) return RUNTIME_E_UNSUPPORTED;
    }
    /* In-game switch preset: a keyboard preset of ours (the Xbox-pad one would make the switch a no-op). */
    int switch_preset=-1;
    if(s->switch_preset[0]) {
        for(int i=RUNTIME_PRESET_WASD;i<RUNTIME_PRESET_COUNT;++i) if(!strcmp(s->switch_preset,runtime_preset_name(i))) switch_preset=i;
        if(switch_preset<0) return RUNTIME_E_PRESET;
        if(switch_preset==RUNTIME_PRESET_WASD&&!(caps&RUNTIME_CAP_STICK_KEYS)) return RUNTIME_E_UNSUPPORTED;
    }
    for(unsigned i=0;i<RUNTIME_BUTTONS;++i) {
        if(!memchr(s->buttons[i],0,RUNTIME_KEY_SIZE)||!runtime_key_valid(s->buttons[i])) return RUNTIME_E_KEY;
        if(runtime_key_mouse_wheel(s->buttons[i])&&!(caps&RUNTIME_CAP_MOUSE_WHEEL)) return RUNTIME_E_UNSUPPORTED;   /* a .5 parser refuses it */
    }
    for(unsigned i=0;i<RUNTIME_STICK_KEYS;++i) {
        if(!memchr(s->stick_keys[i],0,RUNTIME_KEY_SIZE)||!runtime_key_valid(s->stick_keys[i])) return RUNTIME_E_KEY;
        if(s->stick_keys[i][0]&&!(caps&RUNTIME_CAP_STICK_KEYS)) return RUNTIME_E_UNSUPPORTED;
        if(runtime_key_mouse_wheel(s->stick_keys[i])&&!(caps&RUNTIME_CAP_MOUSE_WHEEL)) return RUNTIME_E_UNSUPPORTED;
    }
    static const char *const graphics[RUNTIME_GFX_COUNT]={"auto","gdi","dxvk","opengl","dxvk","dxvk"};   /* WINED3D: no Zink */
    static const char *const modes[RUNTIME_INPUT_COUNT]={"xinput","dualsense","keyboard","xinput","playstation"};
    static const char *const sticks[]={"","none","left_stick","right_stick"};
    static const char *const scaling[]={"fit","integer","stretch"};
    Text t={out,capacity,0,0};
    /* Profile id and prefix: "<provider key>-<local>" (game_id_stem): steam-<appid> exactly as before, epic-<n>. */
    char stem[GAME_ID_STEM_MAX];if(game_id_stem(s->appid,stem,sizeof(stem))<0) return RUNTIME_E_ARGUMENT;
    if(GAME_ID_IS_STEAM(s->appid)) add(&t,"; PS5 PC Game Launcher: Steam app %u. Generated before every launch; local edits are replaced.\n",s->appid);
    else add(&t,"; PS5 PC Game Launcher: %s. Generated before every launch; local edits are replaced.\n",stem);
    add(&t,"[application]\nid = %s\nname = %s\nexecutable = %s\nworking_directory = %s\n",stem,name,exe,cwd);
    if(args[0]) add(&t,"arguments = %s\n",args);
    if(dll[0]) add(&t,"dll_overrides = %s\n",dll);
    add(&t,"prefix = %s\nruntime = wine-wow64\narchitecture = %s\ngraphics = %s\n",stem,s->arch==32?"pe32":"pe64",graphics[s->graphics]);
    add(&t,"\n[display]\ndesktop = %ux%u\nscaling = %s\n",w,h,scaling[s->scaling]);
    if(s->view_desktop) add(&t,"view = desktop\n");
    add(&t,"show_fps = %s\n",s->show_fps?"true":"false");
    if(s->menu&&(caps&RUNTIME_CAP_MENU)) add(&t,"menu = true\n");
    if(s->refresh&&(caps&RUNTIME_CAP_REFRESH_120)) add(&t,"refresh = %u\n",(unsigned)s->refresh);
    /* runtime .37 (hud): an older parser refuses the key, so only with the capability; none = no line */
    if(s->fps_limit&&(caps&RUNTIME_CAP_HUD)) add(&t,"fps_limit = %u\n",(unsigned)s->fps_limit);
    add(&t,"\n[input]\n");
    if(preset>=0&&!runtime_preset_dropped(s->input_mode,preset)) add(&t,"preset = %s\n",s->preset);
    add(&t,"mode = %s\n",modes[s->input_mode]);
    if(s->mouse_stick) add(&t,"mouse = %s\n",sticks[s->mouse_stick]);
    if(s->mouse_speed) add(&t,"mouse_speed = %u\n",s->mouse_speed);
    /* Capability-dependent keys: an unpatched parser refuses unknown [input] keys. Defaults are left out. */
    if(caps&RUNTIME_CAP_DEADZONE) {
        if(s->deadzone) add(&t,"stick_deadzone = %u\n",s->deadzone);
        if(s->trigger_deadzone) add(&t,"trigger_deadzone = %u\n",s->trigger_deadzone);
        if(s->rumble!=RUNTIME_RUMBLE_DEFAULT) add(&t,"rumble = %u\n",s->rumble);
    }
    /* Runtime .5 (docs/RUNTIME_05.md section 0): written only for a runtime declaring them, defaults left out. */
    if(caps&RUNTIME_CAP_DS_EXTRAS) {
        if(s->trigger_rumble) add(&t,"trigger_rumble = %u\n",s->trigger_rumble);
        if(s->trigger_resistance) add(&t,"trigger_resistance = %u\n",s->trigger_resistance);
        if(s->light_bar_set) add(&t,"light_bar = %06X\n",(unsigned)s->light_bar);
    }
    if((caps&RUNTIME_CAP_PLAYERS4)&&s->players>1) add(&t,"players = %u\n",(unsigned)s->players);   /* players = 1 == no line */
    /* [overlay] menu (fork 0056): the title adds "menu" to DXVK_HUD itself; a [debug] env DXVK_HUD (the extended counter, never
     * next to show_fps: prospero_env) must then carry the item "menu" or the title refuses the profile - it is written with
     * ",menu" appended; when that does not fit, the overlay is left out (the game still starts, the hold still exits). */
    int overlay=s->overlay&&(caps&RUNTIME_CAP_OVERLAY)&&prospero_env_allows_menu(s->env,s->env_count);
    int pad_switch=overlay&&s->pad_switch&&(s->input_mode==RUNTIME_INPUT_XINPUT||
        s->input_mode==RUNTIME_INPUT_DUALSENSE||s->input_mode==RUNTIME_INPUT_PLAYSTATION);
    if((caps&RUNTIME_CAP_INPUT_SWITCH)&&s->input_switch) {
        add(&t,"switch = 1\n");
        if(switch_preset>=0) add(&t,"switch_preset = %s\n",s->switch_preset);
    }
    for(unsigned i=0;i<RUNTIME_BUTTONS;++i) if(s->buttons[i][0]) add(&t,"%s = %s\n",runtime_button_names[i],s->buttons[i]);
    for(unsigned i=0;i<RUNTIME_STICK_KEYS;++i) if(s->stick_keys[i][0]) add(&t,"%s = %s\n",runtime_stick_key_names[i],s->stick_keys[i]);
    if(s->cpu||s->thread_scheduling||s->shared_input||s->fast_clock) {
        add(&t,"\n[runtime]\n");
        if(s->cpu) add(&t,"cpu = %s\n",s->cpu==RUNTIME_CPU_NATIVE?"native":"translator");
        if(s->thread_scheduling) add(&t,"thread_scheduling = true\n");
        if(s->shared_input) add(&t,"shared_input = true\n");
        if(s->fast_clock) add(&t,"fast_clock = true\n");
    }
    /* winedebug: capability-dependent like stick_deadzone (an older parser refuses an unknown [debug] key). */
    int winedebug=s->winedebug[0]&&(caps&RUNTIME_CAP_WINE_DEBUG);
    /* VKD3D_ is a family the parser takes from .16 on (an older one refuses the profile): only with the capability. */
    int vkd3d=s->vkd3d_no_present_wait==1&&(caps&RUNTIME_CAP_VKD3D_ENV)&&s->env_count<RUNTIME_ENV_MAX;
    for(unsigned i=0;vkd3d&&i<s->env_count;++i) vkd3d=strncmp(s->env[i],"VKD3D_DISABLE_EXTENSIONS=",25)!=0;
    if(s->env_count||winedebug||vkd3d) {
        add(&t,"\n[debug]\n");
        if(winedebug) add(&t,"winedebug = %s\n",s->winedebug);
        for(unsigned i=0;i<s->env_count;++i)
            add(&t,"env = %s%s\n",s->env[i],overlay&&!strncmp(s->env[i],"DXVK_HUD=",9)&&!prospero_hud_has_menu(s->env[i]+9)?",menu":"");
        if(vkd3d) add(&t,"env = VKD3D_DISABLE_EXTENSIONS=VK_KHR_present_wait,VK_EXT_descriptor_buffer\n");
    }
    if((caps&RUNTIME_CAP_AUDIO_SURROUND)&&(s->speakers==6||s->speakers==8)) add(&t,"\n[audio]\nspeakers = %s\n",s->speakers==6?"5.1":"7.1");
    if((caps&RUNTIME_CAP_MEMORY_GUARD)&&s->guard) {
        static const char *const marks[RUNTIME_GUARD_MARKS]={"resident_warn_mib","resident_stop_mib","direct_warn_mib","direct_stop_mib",
            "flexible_warn_mib","flexible_stop_mib"};
        static const char *const texts[RUNTIME_GUARD_TEXTS]={"warn_text","close_text","stall_text"};
        add(&t,"\n[guard]\n");
        if(!s->guard_memory) add(&t,"memory = off\n");
        for(unsigned i=0;i<RUNTIME_GUARD_MARKS;++i) if(s->guard_marks[i]!=RUNTIME_KEEP) add(&t,"%s = %u\n",marks[i],(unsigned)s->guard_marks[i]);
        if(s->guard_stop_after_s!=RUNTIME_KEEP) add(&t,"stop_after_s = %u\n",(unsigned)s->guard_stop_after_s);
        if(s->guard_no_frame_s!=RUNTIME_KEEP) add(&t,"no_frame_s = %u\n",(unsigned)s->guard_no_frame_s);
        if(s->guard_state[0]) add(&t,"state = %s\n",s->guard_state);
        for(unsigned i=0;i<RUNTIME_GUARD_TEXTS;++i) if(s->guard_text[i][0]) add(&t,"%s = %s\n",texts[i],s->guard_text[i]);
    }
    if(overlay) {
        add(&t,"\n[overlay]\nmenu = on\n");
        if(pad_switch)add(&t,"pad_switch = on\n");
        for(unsigned i=0;i<RUNTIME_OVERLAY_TEXTS;++i) if(s->overlay_text[i][0]) add(&t,"text_%s = %s\n",runtime_overlay_text_keys[i],s->overlay_text[i]);
    }
    if((caps&RUNTIME_CAP_BASE_LAYERS)&&s->base_count) {
        add(&t,"\n[prefix]\n");
        for(unsigned i=0;i<s->base_count;++i) add(&t,"base = %s\n",s->base[i]);
    }
    /* runtime .20 [stall]: the stall overlay's words (a .19 title refuses the section: only with the capability) */
    if(caps&RUNTIME_CAP_STALL_TEXT) {
        int any=0;
        for(unsigned i=0;i<RUNTIME_STALL_TEXTS;++i) if(s->stall_text[i][0]){if(!any++)add(&t,"\n[stall]\n");add(&t,"text_%s = %s\n",runtime_stall_text_keys[i],s->stall_text[i]);}
    }
    /* runtime .20 [url] (R2): a game's web address as a QR code (a .19 title refuses the section: only with the capability) */
    if((caps&RUNTIME_CAP_URL_OPEN)&&s->url_open) {
        add(&t,"\n[url]\nopen = on\n");
        for(unsigned i=0;i<RUNTIME_URL_TEXTS;++i) if(s->url_text[i][0]) add(&t,"text_%s = %s\n",runtime_url_text_keys[i],s->url_text[i]);
    }
    /* runtime .37 [hud] (fork 0107): the performance overlay on VideoOut's second cursor (an older title refuses the section) */
    if((caps&RUNTIME_CAP_HUD)&&s->hud) {
        static const char *const corners[RUNTIME_HUD_CORNERS]={"top_left","top_right","bottom_left","bottom_right"};
        add(&t,"\n[hud]\nshow = on\ncorner = %s\n",corners[s->hud_corner]);
        if(s->hud_size) add(&t,"size = %u\n",(unsigned)s->hud_size);
    }
    if(t.overflow||t.length>PROFILE_LIMIT){out[0]=0;return RUNTIME_E_TOO_LARGE;}
    if(length)*length=t.length;
    return RUNTIME_OK;
}
int runtime_profile_install(const RuntimeLaunchSpec *spec,uint32_t caps,char sha256_hex[65])
{
    char *text=memory_alloc(PROFILE_LIMIT+1),path[PATH],dir[PATH];size_t n=0;
    if(!text) return -1;
    int rc=runtime_profile_render(spec,caps,text,PROFILE_LIMIT+1,&n);
    if(rc){memory_free(text);diag_emit(DIAG_PROFILE_STAGE,2,rc);errno=EINVAL;return -1;}
    if(sha256_hex){unsigned char d[32];runtime_sha256(text,n,d);runtime_sha256_hex(d,sha256_hex);}
    rc=-1;
    if(!app_paths_build(APP_PATH_PW_PROFILES,0,NULL,dir,sizeof(dir))&&!app_paths_mkdirs(dir,0777)&&
       !app_paths_build(APP_PATH_PW_PROFILE,spec->appid,NULL,path,sizeof(path))&&runtime_write_atomic(path,text,n,0666)>=0) rc=0;
    /* The arguments of an Epic game carry a one-time exchange code: the rendered copy is wiped. */
    int error=errno;{volatile char *v=text;for(size_t i=0;i<=PROFILE_LIMIT;++i)v[i]=0;}memory_free(text);
    diag_emit(DIAG_PROFILE_STAGE,rc?3:1,rc?error:0);
    /* Controls the title gets (no names): 6, RUNTIME_INPUT_* + 10 when a keyboard preset was left out (pad mode). */
    if(!rc){int preset=-1;for(int i=0;i<RUNTIME_PRESET_COUNT;++i)if(!strcmp(spec->preset,runtime_preset_name(i)))preset=i;
        diag_emit(DIAG_PROFILE_STAGE,6,spec->input_mode+(runtime_preset_dropped(spec->input_mode,preset)?10:0));}
    errno=error;return rc;
}

/* ---- presets ------------------------------------------------------------------ */
const char *runtime_preset_name(int preset)
{
    static const char *const names[RUNTIME_PRESET_COUNT]={"ps5steam-xinput","ps5steam-wasd","ps5steam-mouse","ps5steam-arrows"};
    return preset>=0&&preset<RUNTIME_PRESET_COUNT?names[preset]:"";
}
int runtime_preset_render(int preset,uint32_t caps,char *out,size_t capacity,size_t *length)
{
    if(!out||capacity<2||preset<0||preset>=RUNTIME_PRESET_COUNT) return RUNTIME_E_ARGUMENT;
    if(preset==RUNTIME_PRESET_WASD&&!(caps&RUNTIME_CAP_STICK_KEYS)) return RUNTIME_E_UNSUPPORTED;
    Text t={out,capacity,0,0};
    add(&t,"; PS5 PC Game Launcher input preset %s (generated; local edits are replaced)\n[input]\n",runtime_preset_name(preset));
    switch(preset) {
    case RUNTIME_PRESET_XINPUT: add(&t,"mode = xinput\n");break;
    case RUNTIME_PRESET_WASD:
        add(&t,"mode = keyboard\nmouse = right_stick\nmouse_speed = 1400\n"
               "left_stick_up = w\nleft_stick_down = s\nleft_stick_left = a\nleft_stick_right = d\n"
               "cross = space\ncircle = ctrl\nsquare = r\ntriangle = e\nl1 = q\nr1 = f\nl2 = mouse_right\nr2 = mouse_left\n"
               "l3 = shift\nr3 = mouse_middle\nup = 1\ndown = 2\nleft = 3\nright = 4\noptions = escape\ncreate = tab\ntouchpad = m\n");
        break;
    case RUNTIME_PRESET_MOUSE:
        add(&t,"mode = keyboard\nmouse = left_stick\nmouse_speed = 1200\n"
               "cross = mouse_left\ncircle = mouse_right\nsquare = space\ntriangle = enter\nl2 = mouse_right\nr2 = mouse_left\n"
               "r3 = mouse_middle\nup = up\ndown = down\nleft = left\nright = right\noptions = escape\ncreate = tab\n");
        break;
    default:
        add(&t,"mode = keyboard\nmouse = right_stick\n"
               "up = up\ndown = down\nleft = left\nright = right\ncross = enter\ncircle = escape\nsquare = space\ntriangle = tab\n"
               "l1 = pageup\nr1 = pagedown\nl2 = mouse_right\nr2 = mouse_left\noptions = escape\ncreate = backspace\n");
        break;
    }
    if(t.overflow) return RUNTIME_E_TOO_LARGE;
    if(length)*length=t.length;
    return RUNTIME_OK;
}
int runtime_presets_install(uint32_t caps,unsigned *written)
{
    char dir[PATH],path[PATH],text[1024];unsigned count=0;
    if(written)*written=0;
    if(app_paths_build(APP_PATH_PW_INPUT,0,NULL,dir,sizeof(dir))||app_paths_mkdirs(dir,0777)) return -1;
    for(int i=0;i<RUNTIME_PRESET_COUNT;++i) {
        size_t n;
        if(runtime_preset_render(i,caps,text,sizeof(text),&n)) continue;
        if(snprintf(path,sizeof(path),"%s/%s.input",dir,runtime_preset_name(i))>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
        int rc=runtime_write_atomic(path,text,n,0666);
        if(rc<0) return -1;
        if(!rc) ++count;
    }
    if(written)*written=count;
    return 0;
}

/* ---- profiles.lst ---------------------------------------------------------------- */
static int catalog_name(const char *s,size_t n)
{
    static const char suffix[]=".profile";const size_t k=sizeof(suffix)-1;
    if(n<=k||n>=64||memcmp(s+n-k,suffix,k)) return 0;
    for(size_t i=0;i<n-k;++i){char c=s[i];if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return 0;}
    return 1;
}
static int ours(const char *s,size_t n)
{
    /* Entries this app wrote: "<stem>.profile" of any provider (steam-<appid>, epic-<n>; game_id.h). */
    if(!catalog_name(s,n)||n<=8) return 0;
    char name[64];memcpy(name,s,n-8);name[n-8]=0;uint32_t id=0;
    return game_id_parse_stem(name,&id)==n-8;
}
static int listed(const char *const *names,const size_t *lengths,unsigned count,const char *s,size_t n)
{for(unsigned i=0;i<count;++i)if(lengths[i]==n&&!memcmp(names[i],s,n))return 1;return 0;}
int runtime_profiles_merge(const char *existing,size_t length,const char *const *scanned,size_t scanned_count,
                           const uint32_t *appids,size_t count,unsigned limit,char *out,size_t capacity,
                           size_t *out_length,RuntimeListReport *report)
{
    RuntimeListReport local;RuntimeListReport *r=report?report:&local;memset(r,0,sizeof(*r));
    if(!out||capacity<2||(!existing&&length)||(!appids&&count)||!limit||limit>128||(!scanned&&scanned_count)){errno=EINVAL;return -1;}
    const char *foreign[128];size_t foreign_length[128];unsigned kept=0;
    Text t={out,capacity,0,0};out[0]=0;
    if(!existing) {
        r->created=1;
        add(&t,"# prospero-win library index. steam-*.profile lines are managed by PS5 PC Game Launcher.\n");
        for(size_t i=0;i<scanned_count;++i) {
            const char *s=scanned[i];size_t n=s?strlen(s):0;
            if(!s||!catalog_name(s,n)||ours(s,n)||listed(foreign,foreign_length,kept,s,n)) continue;
            if(kept>=limit){errno=ENOSPC;return -1;}
            foreign[kept]=s;foreign_length[kept++]=n;add(&t,"%s\n",s);
        }
    } else {
        for(size_t at=0;at<length;) {
            size_t end=at;while(end<length&&existing[end]!='\n')++end;
            const char *line=existing+at;size_t n=end-at;at=end+1;
            if(n&&line[n-1]=='\r') --n;
            size_t b=0,e=n;while(b<e&&(line[b]==' '||line[b]=='\t'))++b;while(e>b&&(line[e-1]==' '||line[e-1]=='\t'))--e;
            const char *word=line+b;size_t k=e-b;
            if(!k||word[0]=='#'||word[0]==';') {
                char clean[512];size_t m=n<sizeof(clean)-1?n:sizeof(clean)-1;
                for(size_t i=0;i<m;++i) clean[i]=((unsigned char)line[i]<0x20&&line[i]!='\t')?' ':line[i];
                clean[m]=0;add(&t,"%s\n",clean);continue;
            }
            if(ours(word,k)) {r->dropped_ours++;continue;}
            int valid=catalog_name(word,k),duplicate=valid&&listed(foreign,foreign_length,kept,word,k);
            if(!valid||duplicate) {
                char clean[96];size_t m=k<64?k:64;
                for(size_t i=0;i<m;++i) clean[i]=((unsigned char)word[i]<0x20||(unsigned char)word[i]>0x7e)?'?':word[i];
                clean[m]=0;add(&t,"# ps5pcgamelauncher: %s entry disabled: %s\n",valid?"duplicate":"invalid",clean);
                if(valid) r->duplicates_commented++; else r->invalid_commented++;
                continue;
            }
            if(kept>=limit){errno=ENOSPC;return -1;}
            foreign[kept]=word;foreign_length[kept++]=k;add(&t,"%.*s\n",(int)k,word);
        }
    }
    r->foreign=kept;
    if(count&&kept>=limit){errno=ENOSPC;return -1;}
    uint32_t added[128];unsigned ours_count=0,dropped=0;
    for(size_t i=0;i<count;++i) {
        if(!appids[i]){errno=EINVAL;return -1;}
        int dup=0;for(unsigned j=0;j<ours_count;++j) dup|=added[j]==appids[i];
        if(dup) continue;
        if(kept+ours_count>=limit){++dropped;continue;}
        char stem[GAME_ID_STEM_MAX];if(game_id_stem(appids[i],stem,sizeof(stem))<0){errno=EINVAL;return -1;}
        added[ours_count++]=appids[i];add(&t,"%s.profile\n",stem);
    }
    r->ours=ours_count;r->dropped_ours=dropped;
    if(t.overflow){errno=E2BIG;out[0]=0;return -1;}
    if(out_length)*out_length=t.length;
    return 0;
}
static int compare_names(const void *a,const void *b){return strcmp(*(const char *const *)a,*(const char *const *)b);}
int runtime_profiles_sync(const uint32_t *appids,size_t count,uint32_t caps,RuntimeListReport *report)
{
    char dir[PATH],path[PATH];char *existing=NULL,*out=NULL;size_t length=0,n=0;int rc=-1;
    char (*names)[64]=NULL;const char **scanned=NULL;size_t scanned_count=0;
    if(!appids&&count){errno=EINVAL;return -1;}
    if(app_paths_build(APP_PATH_PW_PROFILES,0,NULL,dir,sizeof(dir))||app_paths_build(APP_PATH_PW_LIST,0,NULL,path,sizeof(path))||
       app_paths_mkdirs(dir,0777)) return -1;
    int read=runtime_read_file(path,LIST_LIMIT,&existing,&length);
    if(read<0) goto done;
    if(read==1) {
        enum {SCAN=256};
        names=memory_calloc(SCAN,64);scanned=memory_calloc(SCAN,sizeof(*scanned));
        if(!names||!scanned) goto done;
        AppDir *d=app_dir_open(dir);
        if(d) {
            const char *e;
            while((e=app_dir_next(d,NULL))&&scanned_count<SCAN) {
                size_t k=strlen(e);
                if(!catalog_name(e,k)||ours(e,k)) continue;
                memcpy(names[scanned_count],e,k+1);scanned[scanned_count]=names[scanned_count];scanned_count++;
            }
            app_dir_close(d);
        }
        qsort(scanned,scanned_count,sizeof(*scanned),compare_names);
    }
    out=memory_alloc(LIST_LIMIT);
    if(!out) goto done;
    if(runtime_profiles_merge(read==1?NULL:existing,length,scanned,scanned_count,appids,count,runtime_library_limit(caps),out,LIST_LIMIT,&n,report)) goto done;
    if(runtime_write_atomic(path,out,n,0666)<0) goto done;
    rc=0;
    done:{
        int error=errno;
        memory_free(existing);memory_free(out);memory_free(names);memory_free(scanned);
        if(rc) diag_emit(DIAG_PROFILE_STAGE,5,error); else diag_emit(DIAG_PROFILE_STAGE,4,0);
        errno=error;
    }
    return rc;
}

/* ---- manifest --------------------------------------------------------------------- */
typedef struct {char path[513];unsigned char sha[32];int exec,has_size;uint64_t size;} Entry;
static int safe_relative(const char *p)
{
    size_t n=strlen(p);
    if(!n||n>512||p[0]=='/'||p[n-1]=='/') return 0;
    /* Printable ASCII without the characters Windows refuses in names (a Wine
     * prefix holds "Program Files (x86)", "@" and "," names are legal too). */
    for(const char *c=p;*c;++c) if(*c<0x20||*c>0x7e||strchr("\\:*?\"<>|",*c)) return 0;
    for(const char *c=p;*c;) {
        const char *e=strchr(c,'/');size_t k=e?(size_t)(e-c):strlen(c);
        if(!k||(k==1&&c[0]=='.')||(k==2&&c[0]=='.'&&c[1]=='.')||c[0]==' '||c[k-1]==' ') return 0;
        c+=k;if(*c)++c;
    }
    return 1;
}
static int version_ok(const char *v)
{
    if(!v[0]||strlen(v)>31) return 0;
    for(;*v;++v) if(!((*v>='a'&&*v<='z')||(*v>='A'&&*v<='Z')||(*v>='0'&&*v<='9')||*v=='.'||*v=='_'||*v=='-'||*v=='+')) return 0;
    return 1;
}
static int entry_parse(const char *s,size_t n,size_t at,Entry *e)
{
    size_t v;char hex[65];
    memset(e,0,sizeof(*e));
    if(runtime_json_find(s,n,at,"path",&v)||runtime_json_string(s,n,v,e->path,sizeof(e->path))||!safe_relative(e->path)) return -1;
    if(runtime_json_find(s,n,at,"sha256",&v)||runtime_json_string(s,n,v,hex,sizeof(hex))||strlen(hex)!=64) return -1;
    for(unsigned i=0;i<32;++i){int h=hexval(hex[2*i]),l=hexval(hex[2*i+1]);if(h<0||l<0||(hex[2*i]>='A'&&hex[2*i]<='F')||(hex[2*i+1]>='A'&&hex[2*i+1]<='F'))return -1;e->sha[i]=(unsigned char)(h*16+l);}
    int f=runtime_json_find(s,n,at,"exec",&v);
    if(f<0||(!f&&runtime_json_bool(s,n,v,&e->exec))) return -1;
    f=runtime_json_find(s,n,at,"size",&v);
    if(f<0||(!f&&runtime_json_u64(s,n,v,&e->size))) return -1;
    e->has_size=!f;return 0;
}
int runtime_manifest_parse(const char *s,size_t n,RuntimeInfo *info)
{
    RuntimeInfo local;RuntimeInfo *r=info?info:&local;
    uint32_t keep_caps=0;memset(r,0,sizeof(*r));
    size_t v,cursor,item;
    if(!s||runtime_json_validate(s,n)) return -1;
    if(runtime_json_find(s,n,0,"version",&v)||runtime_json_string(s,n,v,r->version,sizeof(r->version))||!version_ok(r->version)) return -1;
    int g=runtime_json_find(s,n,0,"gbe",&v);
    if(g<0||(!g&&(runtime_json_string(s,n,v,r->gbe,sizeof(r->gbe))||!version_ok(r->gbe)))) return -1;
    int f=runtime_json_find(s,n,0,"capabilities",&v);
    if(f<0) return -1;
    if(!f) {
        cursor=v;int k;
        if(s[v]!='[') return -1;
        while((k=runtime_json_next(s,n,&cursor,&item))==1){
            char name[32];if(runtime_json_string(s,n,item,name,sizeof(name)))return -1;
            keep_caps|=runtime_capability_bit(name);if(!strcmp(name,"stall_hint"))r->stall_hint=1;
            if(!strcmp(name,"hud_xl"))r->hud_xl=1;
            if(!strcmp(name,"steam_online"))r->steam_online=1;
            if(!strcmp(name,"debug_registers"))r->debug_registers=1;
            if(!strcmp(name,"pad_switch"))r->pad_switch=1;
        }
        if(k<0) return -1;
    }
    if(runtime_json_find(s,n,0,"files",&v)||s[v]!='[') return -1;
    cursor=v;int k;Entry e;
    while((k=runtime_json_next(s,n,&cursor,&item))==1) {
        if(entry_parse(s,n,item,&e)||++r->files>RUNTIME_MANIFEST_FILES) return -1;
        if(e.has_size) r->bytes+=e.size;
    }
    if(k<0) return -1;
    r->capabilities=keep_caps|runtime_version_capabilities(r->version);return 0;
}
/* sha256 of a file, streamed with a budget buffer. 0, -1 errno. */
static int file_digest(const char *path,unsigned char *buffer,unsigned char digest[32],uint64_t *size)
{
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0) return -1;
    RuntimeSha256 c;runtime_sha256_init(&c);uint64_t total=0;int rc=0;
    for(;;){ssize_t r=read_full(fd,buffer,HASH_BUFFER);if(r<0){rc=-1;break;}if(!r)break;runtime_sha256_update(&c,buffer,(size_t)r);total+=(uint64_t)r;}
    int error=errno;close(fd);runtime_sha256_final(&c,digest);if(size)*size=total;errno=error;return rc;
}
const char *runtime_manifest_name(const char *version)
{
    const char *dot=version?strrchr(version,'.'):NULL;size_t head=dot?(size_t)(dot-version):0;
    int number=dot&&dot[1]>='1'&&dot[1]<='9';for(const char *c=dot?dot+1:"";number&&*c;++c)number=*c>='0'&&*c<='9';
    return number&&head>8&&!memcmp(version+head-8,"-ps5pcgl",8)?RUNTIME_MANIFEST_NAME:RUNTIME_MANIFEST_OLD_NAME;
}
/* Every file of the manifest present with its size (no hashing, no chmod): picks between two manifests. 1 = all there. */
static int files_present(const char *root,const char *doc,size_t n)
{
    size_t v,cursor,item;Entry e;int k;char path[PATH];struct stat st;
    if(runtime_json_find(doc,n,0,"files",&v)) return 0;
    cursor=v;
    while((k=runtime_json_next(doc,n,&cursor,&item))==1) {
        if(entry_parse(doc,n,item,&e)) return 0;
        if(!strcmp(e.path,RUNTIME_MANIFEST_NAME)||!strcmp(e.path,RUNTIME_MANIFEST_OLD_NAME)) continue;
        if(snprintf(path,sizeof(path),"%s/%s",root,e.path)>=(int)sizeof(path)||lstat(path,&st)||!S_ISREG(st.st_mode)||
           (e.has_size&&(uint64_t)st.st_size!=e.size)) return 0;
    }
    return k==0;
}
int runtime_check(const char *runtime_dir,unsigned flags,RuntimeInfo *info)
{
    RuntimeInfo local;RuntimeInfo *r=info?info:&local;memset(r,0,sizeof(*r));
    char root[PATH],path[PATH];char *doc=NULL,*docs[2]={NULL,NULL};size_t n=0,ns[2]={0,0};unsigned char *buffer=NULL;
    if(runtime_dir){if(strlen(runtime_dir)>=sizeof(root)||runtime_dir[0]!='/'){errno=EINVAL;return -1;}strcpy(root,runtime_dir);}
    else if(app_paths_build(APP_PATH_RUNTIME_APP,0,NULL,root,sizeof(root))) return -1;
    struct stat st;
    if(lstat(root,&st)||!S_ISDIR(st.st_mode)){r->status=RUNTIME_STATUS_MISSING;goto report;}
    {
        /* Both names (docs/REBRAND.md): a manifest counts only under its own family's name and, private, with the pinned
         * version - files are never checked against another runtime's manifest. Two that count (a standalone deploy of the
         * other family left its manifest in PPSA99995): the newer file first, the one whose files are all there wins. */
        static const char *const names[2]={RUNTIME_MANIFEST_NAME,RUNTIME_MANIFEST_OLD_NAME};
        const char *expected=(flags&RUNTIME_CHECK_PRIVATE)||app_paths_private_runtime()?PS5PCGL_PRIVATE_RUNTIME_VERSION:NULL;
        RuntimeInfo cand[2];int ok[2]={0,0},parsed[2]={0,0},io=0;time_t mt[2]={0,0};
        for(int i=0;i<2;++i) {
            if(snprintf(path,sizeof(path),"%s/%s",root,names[i])>=(int)sizeof(path)){io=1;continue;}
            int read=runtime_read_file(path,RUNTIME_MANIFEST_LIMIT,&docs[i],&ns[i]);
            if(read<0){io=1;continue;}
            if(read) continue;
            if(!lstat(path,&st))mt[i]=st.st_mtime;
            parsed[i]=!runtime_manifest_parse(docs[i],ns[i],&cand[i]);
            ok[i]=parsed[i]&&!strcmp(runtime_manifest_name(cand[i].version),names[i])&&(!expected||!strcmp(cand[i].version,expected));
        }
        if(!ok[0]&&!ok[1]) {   /* the version found (another runtime) stays visible */
            if(parsed[0]||parsed[1])*r=cand[parsed[0]?0:1];
            r->status=io?RUNTIME_STATUS_IO:RUNTIME_STATUS_MANIFEST;goto report;
        }
        int pick=ok[0]?0:1;
        if(ok[0]&&ok[1]) {
            if(mt[1]>mt[0]) pick=1;   /* same second: the new name */
            if(!files_present(root,docs[pick],ns[pick])&&files_present(root,docs[!pick],ns[!pick])) pick=!pick;
        }
        *r=cand[pick];doc=docs[pick];n=ns[pick];
    }
    if((flags&RUNTIME_CHECK_PRIVATE)||app_paths_private_runtime()) {
        if(snprintf(path,sizeof(path),"%s/win/wine/lib/wine/x86_64-unix/ntdll.prx",root)>=(int)sizeof(path)||
           lstat(path,&st)||!S_ISREG(st.st_mode)){r->status=RUNTIME_STATUS_FILE_MISSING;goto report;}
    }
    if((flags&RUNTIME_CHECK_FULL)&&!(buffer=memory_alloc(HASH_BUFFER))){r->status=RUNTIME_STATUS_IO;goto report;}
    {
        size_t v,cursor,item;Entry e;int k;
        (void)runtime_json_find(doc,n,0,"files",&v);cursor=v;
        while((k=runtime_json_next(doc,n,&cursor,&item))==1) {
            int status=RUNTIME_STATUS_OK;
            (void)entry_parse(doc,n,item,&e);
            if(!strcmp(e.path,RUNTIME_MANIFEST_NAME)||!strcmp(e.path,RUNTIME_MANIFEST_OLD_NAME)) continue;
            if(snprintf(path,sizeof(path),"%s/%s",root,e.path)>=(int)sizeof(path)) status=RUNTIME_STATUS_IO;
            else if(lstat(path,&st)||!S_ISREG(st.st_mode)) status=RUNTIME_STATUS_FILE_MISSING;
            else if(e.has_size&&(uint64_t)st.st_size!=e.size) status=RUNTIME_STATUS_SIZE;
            else {
                if(e.exec&&!(st.st_mode&0100)) {
                    if((flags&RUNTIME_CHECK_REPAIR_EXEC)&&!chmod(path,0755)) r->exec_fixed++;
                    else status=RUNTIME_STATUS_EXEC;
                }
                if(!status&&(flags&RUNTIME_CHECK_FULL)) {
                    unsigned char d[32];
                    if(file_digest(path,buffer,d,NULL)) status=RUNTIME_STATUS_IO;
                    else if(memcmp(d,e.sha,32)) status=RUNTIME_STATUS_HASH;
                }
            }
            if(status){r->bad_files++;if(!r->status)r->status=status;}
        }
    }
    report:
    memory_free(docs[0]);memory_free(docs[1]);memory_free(buffer);
    if(r->status) diag_emit(DIAG_RUNTIME_FAILED,300+r->status,(int)r->bad_files);
    else diag_emit(DIAG_RUNTIME_STAGE,300,(int)r->files);
    return r->status;
}

/* ---- prefix ------------------------------------------------------------------------ */
int runtime_prefix_stamp(const char *prefix_dir,char version[32])
{
    char path[PATH],*doc=NULL;size_t n=0;
    if(!prefix_dir||!version){errno=EINVAL;return -1;}
    version[0]=0;
    if(snprintf(path,sizeof(path),"%s/" RUNTIME_STAMP,prefix_dir)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int rc=runtime_read_file(path,64,&doc,&n);
    if(rc) return rc;
    while(n&&(doc[n-1]=='\n'||doc[n-1]=='\r'||doc[n-1]==' ')) doc[--n]=0;
    /* The stamp lives in the game-writable prefix: an embedded NUL would hide the
     * tail from version_ok while n still counts it, so such a file is invalid. */
    rc=!memchr(doc,0,n)&&version_ok(doc)?0:1;
    if(!rc) memcpy(version,doc,strlen(doc)+1);
    memory_free(doc);return rc;
}
/* mkdir -p for the parent folders of root/relative (0777: the runtime title writes there). */
static int make_parents(const char *root,const char *relative)
{
    char p[PATH];
    if(snprintf(p,sizeof(p),"%s/%s",root,relative)>=(int)sizeof(p)){errno=ENAMETOOLONG;return -1;}
    size_t base=strlen(root)+1;
    for(char *s=p+base;*s;++s) {
        if(*s!='/') continue;
        *s=0;struct stat st;
        if(lstat(p,&st)) {if(errno!=ENOENT||(mkdir(p,0777)&&errno!=EEXIST)||chmod(p,0777)){return -1;}}
        else if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
        *s='/';
    }
    return 0;
}
static int refresh_path(const char *p){return !strncmp(p,"drive_c/windows/",16)||!strncmp(p,"dosdevices/",11);}
static int space_ok(const char *dir,uint64_t need)
{
    uint64_t available=0;
    if(app_paths_free_bytes(dir,&available)) return -1;
    if(!strncmp(dir,"/data/",6)) available=available>APP_PATHS_CONSOLE_RESERVE?available-APP_PATHS_CONSOLE_RESERVE:0;
    if(available<need+RUNTIME_PREFIX_SPARE){errno=ENOSPC;return -1;}
    return 0;
}
/* Copy one template file to root/path with hashing; verify the manifest digest. */
static int copy_entry_to(const char *template_dir,const char *root,const Entry *e,const char *to_rel,unsigned char *buffer,uint64_t *copied)
{
    char from[PATH],to[PATH],part[PATH];
    if(snprintf(from,sizeof(from),"%s/%s",template_dir,e->path)>=(int)sizeof(from)||snprintf(to,sizeof(to),"%s/%s",root,to_rel)>=(int)sizeof(to)||
       snprintf(part,sizeof(part),"%s.ps5steam-part",to)>=(int)sizeof(part)){errno=ENAMETOOLONG;return -1;}
    if(make_parents(root,to_rel)) return -1;
    int in=open(from,O_RDONLY|O_NOFOLLOW),out=-1,rc=-1;struct stat st;
    if(in<0||fstat(in,&st)) goto done;
    if(!S_ISREG(st.st_mode)||(e->has_size&&(uint64_t)st.st_size!=e->size)){errno=EIO;goto done;}
    out=open(part,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0666);
    if(out<0||fchmod(out,0666)) goto done;
    RuntimeSha256 c;runtime_sha256_init(&c);uint64_t total=0;
    for(;;) {
        ssize_t r=read_full(in,buffer,HASH_BUFFER);
        if(r<0) goto done;
        if(!r) break;
        runtime_sha256_update(&c,buffer,(size_t)r);total+=(uint64_t)r;
        if(write_all(out,buffer,(size_t)r)||checkpoint()) goto done;
    }
    unsigned char d[32];runtime_sha256_final(&c,d);
    if(memcmp(d,e->sha,32)){errno=EIO;goto done;}
    {int bad=fsync(out),error=errno;if(close(out)&&!bad){bad=1;error=errno;}out=-1;if(bad){errno=error;goto done;}}
    if(checkpoint()||rename(part,to)) goto done;
    *copied=total;rc=0;
    done:{int error=errno;if(in>=0)close(in);if(out>=0)close(out);if(rc)(void)unlink(part);errno=error;}
    return rc;
}
static int copy_entry(const char *template_dir,const char *root,const Entry *e,unsigned char *buffer,uint64_t *copied)
{return copy_entry_to(template_dir,root,e,e->path,buffer,copied);}
/* ---- M1 thin prefix and base layers (docs/RUNTIME_19.md section 0.6) ---- */
#define THIN_BASE_ROOT "drive_c/windows/"
int runtime_thin_base_file(const char *p)
{
    if(!p||strncmp(p,THIN_BASE_ROOT,sizeof(THIN_BASE_ROOT)-1)) return 0;
    if(!strcmp(p,THIN_BASE_ROOT "win.ini")||!strcmp(p,THIN_BASE_ROOT "system.ini")) return 0;   /* layout "keep" */
    const char *leaf=strrchr(p,'/');leaf=leaf?leaf+1:p;
    return strcmp(leaf,".ps5steam-keep")!=0 && leaf[0]!=0;                                     /* layout "keep_names" */
}
int runtime_prefix_thin(const char *prefix_dir,char version[32])
{
    char path[PATH],*doc=NULL;size_t n=0;
    if(!prefix_dir||!version){errno=EINVAL;return -1;}
    version[0]=0;
    if(snprintf(path,sizeof(path),"%s/" RUNTIME_STAMP,prefix_dir)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int rc=runtime_read_file(path,64,&doc,&n);
    if(rc) return rc==1?0:(errno==ENOENT||errno==ENOTDIR||errno==EFBIG?0:-1);
    while(n&&(doc[n-1]=='\n'||doc[n-1]=='\r'||doc[n-1]==' ')) doc[--n]=0;
    const size_t k=sizeof(RUNTIME_THIN_STAMP)-1;
    rc=!memchr(doc,0,n)&&n>k&&!memcmp(doc,RUNTIME_THIN_STAMP,k)&&version_ok(doc+k);
    if(rc) snprintf(version,32,"%s",doc+k);
    memory_free(doc);return rc;
}
/* template.json declares the thin layout this code knows ("thin": {"format": "ps5pcgl-thin/1", ...}). */
static int thin_layout(const char *doc,size_t n)
{
    size_t v,f;char format[32];
    return !runtime_json_find(doc,n,0,"thin",&v)&&doc[v]=='{'&&!runtime_json_find(doc,n,v,"format",&f)&&
           !runtime_json_string(doc,n,f,format,sizeof(format))&&!strcmp(format,RUNTIME_THIN_FORMAT);
}
/* Folder root/rel (and its parents), 0777. */
static int make_tree(const char *root,const char *rel)
{
    char p[PATH];
    if(snprintf(p,sizeof(p),"%s/.",rel)>=(int)sizeof(p)){errno=ENAMETOOLONG;return -1;}
    return make_parents(root,p);
}
/* Every template folder ("dirs") and the parent of every file: Wine 1083 serves files, never folders. */
static int thin_folders(const char *doc,size_t n,const char *root)
{
    size_t v,cursor,item;int k;
    if(!runtime_json_find(doc,n,0,"dirs",&v)&&doc[v]=='[') {
        cursor=v;char rel[513];
        while((k=runtime_json_next(doc,n,&cursor,&item))==1) {
            if(runtime_json_string(doc,n,item,rel,sizeof(rel))||!rel[0]||rel[0]=='/'||strstr(rel,"..")){errno=EPROTO;return -1;}
            if(make_tree(root,rel)) return -1;
        }
        if(k<0){errno=EPROTO;return -1;}
    }
    (void)runtime_json_find(doc,n,0,"files",&v);cursor=v;Entry e;
    while((k=runtime_json_next(doc,n,&cursor,&item))==1) {
        if(entry_parse(doc,n,item,&e)){errno=EPROTO;return -1;}
        if(make_parents(root,e.path)) return -1;
    }
    return k<0?(errno=EPROTO,-1):0;
}
int runtime_prefix_prepare(const char *template_dir,const char *prefix_dir,const char *version,
                           RuntimeProgress progress,void *context,RuntimePrefixProgress *out)
{
    return runtime_prefix_prepare_layout(template_dir,prefix_dir,version,0,progress,context,out);
}
int runtime_prefix_prepare_layout(const char *template_dir,const char *prefix_dir,const char *version,unsigned flags,
                                  RuntimeProgress progress,void *context,RuntimePrefixProgress *out)
{
    RuntimePrefixProgress local;RuntimePrefixProgress *p=out?out:&local;memset(p,0,sizeof(*p));
    char path[PATH],staging[PATH],parent[PATH],stamp[32],thin_version[32];char *doc=NULL;size_t n=0;unsigned char *buffer=NULL;int rc=-1;
    if(!template_dir||!prefix_dir||template_dir[0]!='/'||prefix_dir[0]!='/'||!version||!version_ok(version)||(flags&~3u)){errno=EINVAL;return -1;}
    if(snprintf(staging,sizeof(staging),"%s.staging",prefix_dir)>=(int)sizeof(staging)||strlen(prefix_dir)>=sizeof(parent)){errno=ENAMETOOLONG;return -1;}
    strcpy(parent,prefix_dir);{char *slash=strrchr(parent,'/');if(slash==parent)slash[1]=0;else *slash=0;}
    int stamped=runtime_prefix_stamp(prefix_dir,stamp);
    if(stamped<0&&errno!=ENOENT&&errno!=ENOTDIR&&errno!=EFBIG&&errno!=EINVAL) return -1;
    if(!stamped&&!strcmp(stamp,version)){p->already=1;diag_emit(DIAG_RUNTIME_STAGE,400,0);return 0;}
    int was_thin=runtime_prefix_thin(prefix_dir,thin_version)==1;
    if(was_thin&&(flags&RUNTIME_PREFIX_THIN_OK)&&!strcmp(thin_version,version)){p->already=1;p->thin=1;diag_emit(DIAG_RUNTIME_STAGE,400,1);return 0;}
    struct stat st;
    int refresh=!lstat(prefix_dir,&st);
    if(refresh&&!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    if(snprintf(path,sizeof(path),"%s/" RUNTIME_TEMPLATE_MANIFEST,template_dir)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int read=runtime_read_file(path,RUNTIME_MANIFEST_LIMIT,&doc,&n);
    if(read){if(read==1)errno=ENOENT;return -1;}
    RuntimeInfo info;
    if(runtime_manifest_parse(doc,n,&info)||strcmp(info.version,version)){errno=EPROTO;goto done;}
    /* Thin: a thin prefix stays thin, a new one is made thin, only with the base layer ready and a template that knows the layout. */
    int thin=(flags&RUNTIME_PREFIX_THIN_OK)&&thin_layout(doc,n)&&(refresh?was_thin:(flags&RUNTIME_PREFIX_THIN_NEW)!=0);
    p->thin=thin;
    if(!(buffer=memory_alloc(HASH_BUFFER))) goto done;
    const char *root=refresh?prefix_dir:staging;
    if(!refresh) {
        if(app_paths_mkdirs(parent,0777)) goto done;
        if(lstat(staging,&st)){if(errno!=ENOENT||mkdir(staging,0777)||chmod(staging,0777))goto done;}
        else if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;goto done;}
    }
    p->refreshed=refresh;
    /* Plan: which files and how many bytes; need = bytes still to be written. */
    size_t v,cursor,item;Entry e;int k;uint64_t need=0,written=0;
    (void)runtime_json_find(doc,n,0,"files",&v);
    for(int pass=0;pass<2;++pass) {
        cursor=v;
        while((k=runtime_json_next(doc,n,&cursor,&item))==1) {
            if(entry_parse(doc,n,item,&e)){errno=EPROTO;goto done;}
            char to[PATH],from[PATH];
            if(snprintf(to,sizeof(to),"%s/%s",root,e.path)>=(int)sizeof(to)||snprintf(from,sizeof(from),"%s/%s",template_dir,e.path)>=(int)sizeof(from)){errno=ENAMETOOLONG;goto done;}
            int exists=!lstat(to,&st);
            if(exists&&!S_ISREG(st.st_mode)){errno=EEXIST;goto done;}
            if(refresh&&exists&&!refresh_path(e.path)) continue;
            if(thin&&runtime_thin_base_file(e.path)) continue;   /* served by the base layer (Wine 1083) */
            uint64_t size=e.size;
            if(!e.has_size){struct stat t;if(lstat(from,&t)||!S_ISREG(t.st_mode)){errno=ENOENT;goto done;}size=(uint64_t)t.st_size;e.size=size;e.has_size=1;}
            if(!pass){p->files_total++;p->bytes_total+=size;if(!(!refresh&&exists&&(uint64_t)st.st_size==size))need+=size;continue;}
            /* Resume: a staged file of the right size and digest is reused. */
            if(!refresh&&exists&&(uint64_t)st.st_size==size) {
                unsigned char d[32];
                if(!file_digest(to,buffer,d,NULL)&&!memcmp(d,e.sha,32)){p->reused++;p->files_done++;p->bytes_done+=size;goto next;}
            }
            if(p->files_done&&!(p->files_done%64)&&space_ok(refresh?prefix_dir:parent,need>written?need-written:0)) goto done;
            uint64_t copied=0;
            if(copy_entry(template_dir,root,&e,buffer,&copied)) goto done;
            p->files_done++;p->bytes_done+=copied;written+=copied;
            next:
            if(progress&&progress(context,p)){errno=ECANCELED;goto done;}
        }
        if(k<0){errno=EPROTO;goto done;}
        if(!pass&&space_ok(refresh?prefix_dir:parent,need)) goto done;
    }
    if(thin&&thin_folders(doc,n,root)) goto done;
    {
        char text[48];int len=snprintf(text,sizeof(text),"%s%s\n",thin?RUNTIME_THIN_STAMP:"",version);
        if(make_parents(root,RUNTIME_STAMP)||snprintf(path,sizeof(path),"%s/" RUNTIME_STAMP,root)>=(int)sizeof(path)||
           runtime_write_atomic(path,text,(size_t)len,0666)<0||checkpoint()) goto done;
    }
    if(!refresh) {
        int pfd=-1;
        if(rename(staging,prefix_dir)) goto done;
        if((pfd=open(parent,O_RDONLY|O_DIRECTORY))>=0){(void)fsync(pfd);close(pfd);}
    }
    rc=0;
    done:{
        int error=errno;memory_free(doc);memory_free(buffer);
        if(rc) diag_emit(DIAG_RUNTIME_FAILED,400,error);
        else diag_emit(DIAG_RUNTIME_STAGE,refresh?(thin?405:403):(thin?404:401),(int)p->reused);
        errno=error;
    }
    return rc;
}
int runtime_base_ready(const char *base_root,const char *version)
{
    char path[PATH],*doc=NULL,want[64];size_t n=0;
    if(!base_root||base_root[0]!='/'||!version||!version_ok(version)){errno=EINVAL;return -1;}
    if(snprintf(path,sizeof(path),"%s/%s/" RUNTIME_BASE_MARKER,base_root,version)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    if(runtime_read_file(path,256,&doc,&n)) return 0;
    int len=snprintf(want,sizeof(want),RUNTIME_BASE_FORMAT " %s ",version);
    int ok=len>0&&(size_t)len<sizeof(want)&&n>(size_t)len&&!memchr(doc,0,n)&&!memcmp(doc,want,(size_t)len);
    memory_free(doc);return ok;
}
/* 1.4.5 review: the marker names the SHA-256 of the template.json its files were checked against; "ready" for an install = that
 * digest equals the template's now (a repaired or replaced template of the same version installs the layer again: files of the
 * right digest stay). 1 matches, 0 not. */
static int base_marker_matches(const char *root,const char *version,const char hex[65])
{
    char path[PATH],*doc=NULL,want[160];size_t n=0;
    if(snprintf(path,sizeof(path),"%s/" RUNTIME_BASE_MARKER,root)>=(int)sizeof(path)||runtime_read_file(path,256,&doc,&n)) return 0;
    int head=snprintf(want,sizeof(want),RUNTIME_BASE_FORMAT " %s ",version),tail=snprintf(want+80,80," %s\n",hex);
    int ok=head>0&&tail>0&&n>(size_t)head+(size_t)tail&&!memchr(doc,0,n)&&!memcmp(doc,want,(size_t)head)&&!memcmp(doc+n-(size_t)tail,want+80,(size_t)tail);
    memory_free(doc);return ok;
}
/* Folders of the layer's files (and the layer's root and windows/) fsynced before the marker: a marker never survives a power
 * cut without the renames of its files. EINVAL/ENOTSUP/EOPNOTSUPP (a file system without folder fsync) count as done. */
static int base_sync_dir(const char *dir)
{
    int fd=open(dir,O_RDONLY|O_DIRECTORY);if(fd<0) return -1;
    int rc=fsync(fd),error=errno;close(fd);
    if(rc&&(error==EINVAL||error==ENOTSUP||error==EOPNOTSUPP)) rc=0;
    errno=error;return rc;
}
static int base_install(const char *template_dir,const char *base_root,const char *version,const char *want_sha256,
                        RuntimeProgress progress,void *context,RuntimePrefixProgress *out)
{
    RuntimePrefixProgress local;RuntimePrefixProgress *p=out?out:&local;memset(p,0,sizeof(*p));
    char path[PATH],root[PATH],hex[65];char *doc=NULL;size_t n=0;unsigned char *buffer=NULL;int rc=-1;
    if(!template_dir||template_dir[0]!='/'||!base_root||base_root[0]!='/'||!version||!version_ok(version)){errno=EINVAL;return -1;}
    if(snprintf(root,sizeof(root),"%s/%s",base_root,version)>=(int)sizeof(root)||
       snprintf(path,sizeof(path),"%s/" RUNTIME_TEMPLATE_MANIFEST,template_dir)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int read=runtime_read_file(path,RUNTIME_MANIFEST_LIMIT,&doc,&n);
    if(read){if(read==1)errno=ENOENT;return -1;}
    {unsigned char d[32];runtime_sha256(doc,n,d);runtime_sha256_hex(d,hex);}
    /* the background job takes only the pinned template.json (runtime_fetch checked the template's files against it) */
    if(want_sha256&&strcmp(want_sha256,hex)){memory_free(doc);errno=EBADMSG;return -1;}
    if(base_marker_matches(root,version,hex)){memory_free(doc);p->already=1;return 0;}
    RuntimeInfo info;
    if(runtime_manifest_parse(doc,n,&info)||strcmp(info.version,version)){errno=EPROTO;goto done;}
    if(!thin_layout(doc,n)){errno=ENOTSUP;goto done;}
    if(!(buffer=memory_alloc(HASH_BUFFER))||app_paths_mkdirs(root,0777)||chmod(root,0777)) goto done;
    size_t v,cursor,item;Entry e;int k;uint64_t need=0,written=0;struct stat st;
    (void)runtime_json_find(doc,n,0,"files",&v);
    for(int pass=0;pass<2;++pass) {
        cursor=v;
        while((k=runtime_json_next(doc,n,&cursor,&item))==1) {
            if(entry_parse(doc,n,item,&e)){errno=EPROTO;goto done;}
            if(!runtime_thin_base_file(e.path)) continue;
            char rel[PATH],to[PATH],from[PATH];
            if(snprintf(rel,sizeof(rel),"windows/%s",e.path+sizeof(THIN_BASE_ROOT)-1)>=(int)sizeof(rel)||
               snprintf(to,sizeof(to),"%s/%s",root,rel)>=(int)sizeof(to)||snprintf(from,sizeof(from),"%s/%s",template_dir,e.path)>=(int)sizeof(from)){errno=ENAMETOOLONG;goto done;}
            int exists=!lstat(to,&st);
            if(exists&&!S_ISREG(st.st_mode)){errno=EEXIST;goto done;}
            if(!e.has_size){struct stat t;if(lstat(from,&t)||!S_ISREG(t.st_mode)){errno=ENOENT;goto done;}e.size=(uint64_t)t.st_size;e.has_size=1;}
            if(!pass){p->files_total++;p->bytes_total+=e.size;if(!(exists&&(uint64_t)st.st_size==e.size))need+=e.size;continue;}
            if(exists&&(uint64_t)st.st_size==e.size) {   /* resume: the right digest stays */
                unsigned char d[32];
                if(!file_digest(to,buffer,d,NULL)&&!memcmp(d,e.sha,32)){p->reused++;p->files_done++;p->bytes_done+=e.size;goto next;}
            }
            if(p->files_done&&!(p->files_done%64)&&space_ok(base_root,need>written?need-written:0)) goto done;
            uint64_t copied=0;
            if(copy_entry_to(template_dir,root,&e,rel,buffer,&copied)) goto done;
            p->files_done++;p->bytes_done+=copied;written+=copied;
            next:
            if(progress&&progress(context,p)){errno=ECANCELED;goto done;}
        }
        if(k<0){errno=EPROTO;goto done;}
        if(!pass&&space_ok(base_root,need)) goto done;
    }
    {   /* every folder holding a file of the layer, then windows/ and the root (consecutive entries share their folder) */
        char last[PATH]="";
        cursor=v;
        while((k=runtime_json_next(doc,n,&cursor,&item))==1) {
            if(entry_parse(doc,n,item,&e)){errno=EPROTO;goto done;}
            if(!runtime_thin_base_file(e.path)) continue;
            char dir[PATH];
            if(snprintf(dir,sizeof(dir),"%s/windows/%s",root,e.path+sizeof(THIN_BASE_ROOT)-1)>=(int)sizeof(dir)){errno=ENAMETOOLONG;goto done;}
            char *slash=strrchr(dir,'/');*slash=0;
            if(!strcmp(dir,last)) continue;
            if(base_sync_dir(dir)) goto done;
            memcpy(last,dir,strlen(dir)+1);
        }
        if(k<0){errno=EPROTO;goto done;}
        if(snprintf(path,sizeof(path),"%s/windows",root)>=(int)sizeof(path)||(!lstat(path,&st)&&base_sync_dir(path))||base_sync_dir(root)||checkpoint()) goto done;
    }
    {
        char text[160];int len=snprintf(text,sizeof(text),RUNTIME_BASE_FORMAT " %s %u %llu %s\n",version,(unsigned)p->files_total,(unsigned long long)p->bytes_total,hex);
        if(len<0||(size_t)len>=sizeof(text)||snprintf(path,sizeof(path),"%s/" RUNTIME_BASE_MARKER,root)>=(int)sizeof(path)||
           runtime_write_atomic(path,text,(size_t)len,0666)<0||checkpoint()) goto done;
    }
    rc=0;
    done:{
        int error=errno;memory_free(doc);memory_free(buffer);
        if(rc) diag_emit(DIAG_RUNTIME_FAILED,406,error);
        else diag_emit(DIAG_RUNTIME_STAGE,406,(int)p->files_done);
        errno=error;
    }
    return rc;
}
int runtime_base_install(const char *template_dir,const char *base_root,const char *version,
                         RuntimeProgress progress,void *context,RuntimePrefixProgress *out)
{
    return base_install(template_dir,base_root,version,NULL,progress,context,out);
}

/* ---- O11: one base install at a time; the background job after a runtime/template install ----------------------------
 * runtime.stage 407: background job 1 started, 2 layer installed, 3 ready already, 4 skipped (no data root, runtime not OK,
 * no base_layers, no template folder), 5 cancelled; runtime.failed 407 = errno of its install; runtime.stage 408 = its time in
 * ms; runtime.stage 409 = ms a launch's stage 7 waited for it. Codes only. */
enum {BASE_DIAG_JOB=407,BASE_DIAG_TIME=408,BASE_DIAG_WAIT=409,BASE_THREAD_STACK=512u*1024u};
static pthread_mutex_t base_lock=PTHREAD_MUTEX_INITIALIZER;
static int base_busy;                       /* under base_lock: the slot is held */
static RuntimeBaseJob base_job;             /* under base_lock */
static atomic_int base_cancel,base_running;
static pthread_t base_thread;static int base_joinable;   /* under base_lock */
static char base_args[4][PATH];             /* template|runtime dir, base root, version, template.json SHA-256 (set before the thread) */
static int base_args_paths,base_closed;     /* base_closed under base_lock: runtime_base_background_stop ran - no job starts again */
#ifdef RUNTIME_PROSPERO_TEST
static unsigned base_delay_ms;
void runtime_base_delay_for_test(unsigned ms){base_delay_ms=ms;}
#endif
static uint64_t base_now_ms(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u;}
static int base_ms(uint64_t from){uint64_t d=base_now_ms()-from;return d>INT_MAX?INT_MAX:(int)d;}
static void base_sleep(unsigned ms){struct timespec t={(time_t)(ms/1000u),(long)(ms%1000u)*1000000L};while(nanosleep(&t,&t)&&errno==EINTR){}}
typedef struct {RuntimeProgress fn;void *ctx;int background;} BaseRelay;
static int base_relay(void *context,const RuntimePrefixProgress *p)
{
    BaseRelay *r=context;
    pthread_mutex_lock(&base_lock);base_job.done=p->bytes_done;base_job.total=p->bytes_total;pthread_mutex_unlock(&base_lock);
    if(r->background){
#ifdef RUNTIME_PROSPERO_TEST
        if(base_delay_ms) base_sleep(base_delay_ms);
#endif
        return atomic_load(&base_cancel)!=0;
    }
    return r->fn?r->fn(r->ctx,p):0;
}
/* Takes the slot; while it is held, progress gets the holder's bytes (a non-zero return: -1 ECANCELED, slot not taken). */
static int base_enter(RuntimeProgress progress,void *context,int background,int *waited)
{
    uint64_t start=0;int w=0;
    pthread_mutex_lock(&base_lock);
    while(base_busy) {
        if(!w){w=1;start=base_now_ms();}
        RuntimePrefixProgress p;memset(&p,0,sizeof(p));p.bytes_done=base_job.done;p.bytes_total=base_job.total;
        pthread_mutex_unlock(&base_lock);
        if((background&&atomic_load(&base_cancel))||(progress&&progress(context,&p))){if(waited)*waited=w;errno=ECANCELED;return -1;}
        base_sleep(RUNTIME_BASE_WAIT_MS);
        pthread_mutex_lock(&base_lock);
    }
    base_busy=1;base_job.done=base_job.total=0;
    pthread_mutex_unlock(&base_lock);
    if(waited)*waited=w;
    if(w&&!background) diag_emit(DIAG_RUNTIME_STAGE,BASE_DIAG_WAIT,base_ms(start));
    return 0;
}
static void base_leave(void){pthread_mutex_lock(&base_lock);base_busy=0;pthread_mutex_unlock(&base_lock);}
int runtime_base_shared(const char *template_dir,const char *base_root,const char *version,
                        RuntimeProgress progress,void *context,RuntimePrefixProgress *out,int *waited)
{
    if(waited)*waited=0;
    if(out) memset(out,0,sizeof(*out));
    if(base_enter(progress,context,0,waited)) return -1;
    BaseRelay relay={progress,context,0};
    int rc=runtime_base_install(template_dir,base_root,version,base_relay,&relay,out),error=errno;
    base_leave();errno=error;return rc;
}
static void base_finish(int state,int error)
{
    pthread_mutex_lock(&base_lock);base_job.state=state;base_job.error=error;pthread_mutex_unlock(&base_lock);
}
static void *base_worker(void *arg)
{
    (void)arg;char tmpl[PATH],base[PATH],version[32],dir[PATH],sha[65];
    snprintf(version,sizeof(version),"%s",base_args[2]);snprintf(sha,sizeof(sha),"%s",base_args[3]);
    if(base_args_paths){memcpy(tmpl,base_args[0],PATH);memcpy(base,base_args[1],PATH);}
    else {
        /* the active (or named) runtime: its version, base_layers and template decide, nothing is written before */
        RuntimeInfo info;memset(&info,0,sizeof(info));struct stat st;
        int ok=app_paths_root_kind()==APP_ROOT_DATA;
        if(ok) ok=base_args[0][0]?snprintf(dir,sizeof(dir),"%s",base_args[0])<(int)sizeof(dir):!app_paths_build(APP_PATH_RUNTIME_APP,0,NULL,dir,sizeof(dir));
        /* the active runtime must be the pinned version whose template runtime_fetch has just checked */
        if(ok) ok=runtime_check(dir,RUNTIME_CHECK_QUICK,&info)==RUNTIME_STATUS_OK&&(info.capabilities&RUNTIME_CAP_BASE_LAYERS)&&version_ok(info.version)&&
                  !strcmp(info.version,version);
        if(ok) ok=!app_paths_build(APP_PATH_TEMPLATE,0,info.version,tmpl,sizeof(tmpl))&&!stat(tmpl,&st)&&S_ISDIR(st.st_mode)&&
                  !app_paths_build(APP_PATH_PW_BASE,0,NULL,base,sizeof(base));
        if(!ok){base_finish(RUNTIME_BASE_JOB_SKIPPED,0);diag_emit(DIAG_RUNTIME_STAGE,BASE_DIAG_JOB,4);atomic_store(&base_running,0);return NULL;}
    }
    pthread_mutex_lock(&base_lock);snprintf(base_job.version,sizeof(base_job.version),"%s",version);pthread_mutex_unlock(&base_lock);
    int state=RUNTIME_BASE_JOB_CANCELLED,error=ECANCELED;uint64_t start=base_now_ms();
    if(!base_enter(NULL,NULL,1,NULL)) {
        diag_emit(DIAG_RUNTIME_STAGE,BASE_DIAG_JOB,1);
        RuntimePrefixProgress p;BaseRelay relay={NULL,NULL,1};
        int rc=base_install(tmpl,base,version,sha[0]?sha:NULL,base_relay,&relay,&p);error=rc?errno:0;
        state=!rc?RUNTIME_BASE_JOB_READY:error==ECANCELED?RUNTIME_BASE_JOB_CANCELLED:RUNTIME_BASE_JOB_FAILED;
        base_finish(state,error);base_leave();
        if(!rc){diag_emit(DIAG_RUNTIME_STAGE,BASE_DIAG_JOB,p.already?3:2);if(!p.already)diag_emit(DIAG_RUNTIME_STAGE,BASE_DIAG_TIME,base_ms(start));}
    } else base_finish(state,error);
    if(state==RUNTIME_BASE_JOB_CANCELLED) diag_emit(DIAG_RUNTIME_STAGE,BASE_DIAG_JOB,5);
    else if(state==RUNTIME_BASE_JOB_FAILED) diag_emit(DIAG_RUNTIME_FAILED,BASE_DIAG_JOB,error);
    atomic_store(&base_running,0);
    return NULL;
}
static int base_start(const char *a,const char *b,const char *c,const char *d,int paths)
{
    pthread_mutex_lock(&base_lock);
    if(base_closed){pthread_mutex_unlock(&base_lock);errno=ECANCELED;return -1;}   /* after the teardown's stop: never again */
    if(atomic_load(&base_running)){pthread_mutex_unlock(&base_lock);return 1;}
    if(base_joinable){pthread_join(base_thread,NULL);base_joinable=0;}   /* finished: its thread is collected here */
    memset(base_args,0,sizeof(base_args));base_args_paths=paths;
    if((a&&snprintf(base_args[0],PATH,"%s",a)>=PATH)||(b&&snprintf(base_args[1],PATH,"%s",b)>=PATH)||(c&&snprintf(base_args[2],PATH,"%s",c)>=PATH)||
       (d&&snprintf(base_args[3],PATH,"%s",d)>=PATH)){
        pthread_mutex_unlock(&base_lock);errno=ENAMETOOLONG;return -1;}
    atomic_store(&base_cancel,0);atomic_store(&base_running,1);
    base_job.state=RUNTIME_BASE_JOB_RUNNING;base_job.error=0;base_job.version[0]=0;
    pthread_attr_t attr;int rc=pthread_attr_init(&attr);
    if(!rc){rc=pthread_attr_setstacksize(&attr,BASE_THREAD_STACK);if(!rc)rc=pthread_create(&base_thread,&attr,base_worker,NULL);pthread_attr_destroy(&attr);}
    if(rc){atomic_store(&base_running,0);base_job.state=RUNTIME_BASE_JOB_FAILED;base_job.error=EAGAIN;pthread_mutex_unlock(&base_lock);errno=EAGAIN;return -1;}
    base_joinable=1;
    pthread_mutex_unlock(&base_lock);
    return 0;
}
static int hex64(const char *s){if(!s||strlen(s)!=64)return 0;for(unsigned i=0;i<64;++i)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return 0;return 1;}
int runtime_base_background_start(const char *runtime_dir,const char *version,const char *template_sha256)
{
    if(!version||!version_ok(version)||!hex64(template_sha256)){errno=EINVAL;return -1;}
    return base_start(runtime_dir&&runtime_dir[0]?runtime_dir:NULL,NULL,version,template_sha256,0);
}
int runtime_base_background_start_paths(const char *template_dir,const char *base_root,const char *version,const char *template_sha256)
{
    if(!template_dir||template_dir[0]!='/'||!base_root||base_root[0]!='/'||!version||!version_ok(version)||(template_sha256&&!hex64(template_sha256))){errno=EINVAL;return -1;}
    return base_start(template_dir,base_root,version,template_sha256,1);
}
void runtime_base_background_cancel(void){atomic_store(&base_cancel,1);}
void runtime_base_background_wait(void)
{
    atomic_store(&base_cancel,1);
    pthread_mutex_lock(&base_lock);int join=base_joinable;base_joinable=0;pthread_t t=base_thread;pthread_mutex_unlock(&base_lock);
    if(join) pthread_join(t,NULL);
}
void runtime_base_background_stop(void)
{
    atomic_store(&base_cancel,1);
    pthread_mutex_lock(&base_lock);base_closed=1;int join=base_joinable;base_joinable=0;pthread_t t=base_thread;pthread_mutex_unlock(&base_lock);
    if(join) pthread_join(t,NULL);
}
void runtime_base_background_status(RuntimeBaseJob *out)
{
    if(!out) return;
    pthread_mutex_lock(&base_lock);*out=base_job;out->busy=base_busy;pthread_mutex_unlock(&base_lock);
}
