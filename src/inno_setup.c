/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(install): Checked Inno Setup metadata and offline extraction | Walidacja nagłówków i wypakowanie Inno Setup */
#include "inno_setup.h"
#include "inno_stream.h"
#include "md5_hash.h"
#include "memory_budget.h"
#include <mbedtls/sha1.h>
#include <mbedtls/sha256.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define V(a,b,c) ((a)*10000u+(b)*100u+(c))
#define MAX_HEADER (24u*1024u*1024u)
#define MAX_PATH_POOL (16u*1024u*1024u)
#define MAX_SLICES 256u
#define MAX_EXPANDED (UINT64_C(512)*1024*1024*1024)
#define FRAME 4096u
#define IO_WINDOW 65536u

typedef struct {const unsigned char *p;size_t left;int bad;} Cursor;
typedef struct {unsigned char *p;size_t size,capacity;} Block;
typedef struct {char *path;uint32_t location,order;int next;unsigned rank,parts;} File;
typedef struct {
    uint64_t packed,bytes;
    unsigned index,file; /* original location, selected file + 1 on the first part */
    unsigned char hash[16],file_hash[16];
} GogPart;
typedef struct {
    uint64_t offset,size,packed;
    uint32_t first,last,index;
    uint64_t start;
    unsigned codec,filter;
    unsigned char hash[32];
    int files,galaxy;
} Location;
struct InnoSetup {
    InnoInfo info;
    File *files;
    GogPart *parts;
    unsigned part_count;
    Location *locations;
    unsigned v,unicode,codec,slices,digest,count,file_count,signatures;
    uint64_t data_at,data_end,exe_size,path_bytes;
    int exe,dir;
    char leaf[STORAGE_PATH_MAX],language[32];
};

static uint32_t le(const unsigned char *p,unsigned n){uint32_t r=0;for(unsigned i=0;i<n;++i)r|=(uint32_t)p[i]<<(8*i);return r;}
static uint64_t le64(const unsigned char *p){return le(p,4)|(uint64_t)le(p+4,4)<<32;}
static void put32(unsigned char *p,uint32_t n){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(n>>(8*i));}
static const unsigned char *take(Cursor *c,size_t n){
    if(c->bad||n>c->left){c->bad=1;return NULL;}
    const unsigned char *p=c->p;c->p+=n;c->left-=n;return p;
}
static uint32_t number(Cursor *c,unsigned n){const unsigned char *p=take(c,n);return p?le(p,n):0;}
static uint64_t big(Cursor *c){const unsigned char *p=take(c,8);return p?le64(p):0;}
static const unsigned char *string(Cursor *c,size_t *n){*n=number(c,4);return take(c,*n);}
static void strings(Cursor *c,unsigned count){size_t n;while(count--&&!c->bad)(void)string(c,&n);}
static int stopped(atomic_int *cancel){return cancel&&atomic_load(cancel);}
static int fault(int error){errno=error;return -1;}
static InnoResult io_result(void){
    switch(errno){case ENOMEM:return INNO_MEMORY;case ECANCELED:return INNO_CANCELLED;case EILSEQ:return INNO_FORMAT;
    case EBADMSG:return INNO_CHECKSUM;case EFBIG:return INNO_LIMIT;case ENOSPC:case EDQUOT:return INNO_SPACE;default:return INNO_IO;}
}
static int read_at(int fd,uint64_t at,void *out,size_t n){
    unsigned char *p=out;
    while(n){ssize_t k=pread(fd,p,n,(off_t)at);if(k<0&&errno==EINTR)continue;if(k<0)return -1;
        if(!k)return fault(EILSEQ);p+=k;at+=(size_t)k;n-=(size_t)k;}
    return 0;
}
static int regular_at(int dir,const char *name,uint64_t *size){
    int fd=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);if(fd<0)return -1;struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<0){close(fd);return fault(EINVAL);}
    *size=(uint64_t)st.st_size;return fd;
}

/* Map PE resource RVA using only the file-backed bytes of its section. */
typedef struct {uint32_t address,size,offset;} Section;
static int map_rva(const Section *s,unsigned count,uint32_t rva,uint32_t size,uint64_t *at){
    for(unsigned i=0;i<count;++i)if(rva>=s[i].address&&rva-s[i].address<=s[i].size&&size<=s[i].size-(rva-s[i].address)){
        *at=(uint64_t)s[i].offset+rva-s[i].address;return 0;}
    return -1;
}
static int resource_id(int fd,uint64_t base,uint32_t bytes,uint32_t dir,int wanted,uint32_t *child){
    unsigned char b[16];if(dir>bytes||bytes-dir<16||read_at(fd,base+dir,b,16))return -1;
    unsigned n=le(b+12,2)+le(b+14,2);if(n>512||n>(bytes-dir-16)/8)return -1;
    for(unsigned i=0;i<n;++i){
        if(read_at(fd,base+dir+16+8*i,b,8))return -1;
        if(wanted<0||le(b,4)==(unsigned)wanted){*child=le(b+4,4);return 0;}
    }
    return -1;
}
static int loader_at(InnoSetup *s,uint64_t *where,uint32_t *available){
    unsigned char b[128];if(s->exe_size<64||read_at(s->exe,0,b,64)||memcmp(b,"MZ",2))return -1;
    if(!memcmp(b+48,"Inno",4)&&le(b+52,4)==~le(b+56,4)){*where=le(b+52,4);*available=64;return 0;}
    uint32_t pe=le(b+60,4);if(pe>s->exe_size||s->exe_size-pe<24||read_at(s->exe,pe,b,24)||memcmp(b,"PE\0\0",4))return -1;
    unsigned count=le(b+6,2),optional=le(b+20,2);uint64_t opt=(uint64_t)pe+24,sections=opt+optional;
    if(!count||count>96||sections+(uint64_t)count*40>s->exe_size||optional<2||read_at(s->exe,opt,b,2))return -1;
    unsigned offset=le(b,2)==0x10b?92:le(b,2)==0x20b?108:0;
    if(!offset||optional<offset+28||read_at(s->exe,opt+offset,b,28)||le(b,4)<3)return -1;
    uint32_t rva=le(b+20,4),bytes=le(b+24,4);Section sec[96];
    for(unsigned i=0;i<count;++i){if(read_at(s->exe,sections+40*i,b,40))return -1;
        sec[i]=(Section){le(b+12,4),le(b+16,4),le(b+20,4)};if((uint64_t)sec[i].offset+sec[i].size>s->exe_size)return -1;}
    uint64_t base;uint32_t type,id,lang;
    if(map_rva(sec,count,rva,bytes,&base)||resource_id(s->exe,base,bytes,0,10,&type)||!(type>>31)||
       resource_id(s->exe,base,bytes,type&0x7fffffffu,11111,&id)||!(id>>31)||
       resource_id(s->exe,base,bytes,id&0x7fffffffu,-1,&lang)||lang>bytes||bytes-lang<16||
       read_at(s->exe,base+lang,b,16)||le(b+4,4)<44)return -1;
    *available=le(b+4,4);return map_rva(sec,count,le(b,4),*available,where);
}
static InnoResult version(InnoSetup *s,uint64_t *header){
    static const unsigned char magic1[12]={'r','D','l','P','t','S',0xcd,0xe6,0xd7,0x7b,0x0b,0x2a};
    static const unsigned char magic2[12]={'n','S','5','W','7','d','T',0x83,0xaa,0x1b,0x0f,0x6a};
    uint64_t at;uint32_t available;unsigned char b[65];
    if(loader_at(s,&at,&available)||at>s->exe_size||s->exe_size-at<44||read_at(s->exe,at,b,44))return INNO_FORMAT;
    if(memcmp(b,magic1,12)&&memcmp(b,magic2,12))return INNO_VERSION;
    unsigned revision=le(b+12,4);
    if(revision==1){
        if(steam_inflate_crc32(b,40)!=le(b+40,4))return INNO_CHECKSUM;
        *header=le(b+32,4);s->data_at=le(b+36,4);
    }else if(revision==2){
        if(available<64||s->exe_size-at<64||read_at(s->exe,at,b,64)||le64(b+16)>s->exe_size)return INNO_FORMAT;
        if(steam_inflate_crc32(b,60)!=le(b+60,4))return INNO_CHECKSUM;
        *header=le64(b+40);s->data_at=le64(b+48);
    }else return INNO_VERSION;
    s->data_end=s->data_at&&s->data_at<*header?*header:s->exe_size;
    if(*header>s->exe_size||s->exe_size-*header<64||s->data_at>s->exe_size||read_at(s->exe,*header,b,64))return INNO_FORMAT;
    b[64]=0;unsigned a,m,p;int used=0;
    if(sscanf((char *)b,"Inno Setup Setup Data (%2u.%2u.%2u)%n",&a,&m,&p,&used)!=3||!used)return INNO_VERSION;
    if((a!=5&&a!=6)||(a==5&&(m<2||m>6))||(a==6&&m>7))return INNO_VERSION;
    s->v=V(a,m,p);s->unicode=a>=6||strstr((char *)b+used,"(u)")!=NULL;
    s->digest=s->v>=V(6,4,0)?32:s->v>=V(5,3,9)?20:16;
    *header+=64;
    if(s->v>=V(6,5,0)){
        enum {ENC_SIZE=49};if(s->exe_size-*header<4+ENC_SIZE||read_at(s->exe,*header,b,4+ENC_SIZE))return INNO_FORMAT;
        if(steam_inflate_crc32(b+4,ENC_SIZE)!=le(b,4))return INNO_CHECKSUM;
        if(b[4])return b[4]<=2?INNO_ENCRYPTED:INNO_FORMAT;
        *header+=4+ENC_SIZE;
    }
    return INNO_OK;
}

typedef struct {
    uint64_t at,left;
    int fd;
    atomic_int *cancel;
    unsigned char frame[FRAME];
    size_t pos,valid;
} Frames;
static int frames_read(void *ctx,unsigned char *out,size_t n){
    Frames *f=ctx;
    while(n){
        if(stopped(f->cancel))return fault(ECANCELED);
        if(f->pos==f->valid){unsigned char crc[4];if(f->left<=4)return fault(EILSEQ);
            size_t k=f->left-4>FRAME?FRAME:(size_t)(f->left-4);
            if(read_at(f->fd,f->at,crc,4)||read_at(f->fd,f->at+4,f->frame,k))return -1;
            if(steam_inflate_crc32(f->frame,k)!=le(crc,4))return fault(EBADMSG);
            f->left-=k+4;f->at+=k+4;f->pos=0;f->valid=k;}
        size_t k=f->valid-f->pos;if(k>n)k=n;memcpy(out,f->frame+f->pos,k);out+=k;n-=k;f->pos+=k;
    }
    return 0;
}
static int grow_block(void *ctx,const unsigned char *bytes,size_t n){
    Block *b=ctx;if(n>MAX_HEADER-b->size)return fault(EFBIG);
    if(b->capacity-b->size<n){
        size_t cap=b->capacity?b->capacity*2:FRAME;if(cap<b->size+n)cap=b->size+n;if(cap>MAX_HEADER)cap=MAX_HEADER;
        void *p=memory_realloc(b->p,cap);if(!p)return fault(ENOMEM);b->p=p;b->capacity=cap;}
    if(n)memcpy(b->p+b->size,bytes,n);b->size+=n;return 0;
}
static int stored_stream(InnoRead read,void *in,uint64_t size,InnoWrite write,void *out){
    unsigned char *b=memory_alloc(IO_WINDOW);if(!b)return fault(ENOMEM);int rc=0;
    while(size){size_t n=size>IO_WINDOW?IO_WINDOW:(size_t)size;if(read(in,b,n)||write(out,b,n)){rc=-1;break;}size-=n;}
    memory_free(b);return rc;
}
static InnoResult block(InnoSetup *s,uint64_t *offset,Block *out,atomic_int *cancel){
    unsigned char b[13];uint64_t at=*offset;unsigned width=s->v>=V(6,7,0)?8:4,head=width+5;
    if(at>s->exe_size||s->exe_size-at<head||read_at(s->exe,at,b,head))return INNO_FORMAT;
    if(steam_inflate_crc32(b+4,width+1)!=le(b,4))return INNO_CHECKSUM;
    uint64_t size=width==8?le64(b+4):le(b+4,4);at+=head;unsigned compressed=b[width+4];
    if(size>MAX_HEADER+MAX_HEADER/FRAME*4)return INNO_LIMIT;
    if(compressed>1||size>s->exe_size-at||size%(FRAME+4)==4)return INNO_FORMAT;
    uint64_t frames=(size+FRAME+3)/(FRAME+4);
    if(frames*4>size)return INNO_FORMAT;
    Frames in={.at=at,.left=size,.fd=s->exe,.cancel=cancel};
    uint64_t payload=size-frames*4;
    int rc=compressed?steam_lzma_stream(0,frames_read,&in,payload,grow_block,out,MAX_HEADER,0):
                 stored_stream(frames_read,&in,payload,grow_block,out);
    *offset=at+size;return rc?io_result():INNO_OK;
}

static int utf8(char *out,size_t cap,size_t *at,uint32_t cp){
    unsigned n=cp<0x80?1:cp<0x800?2:cp<0x10000?3:4;if(n>=cap-*at)return -1;
    if(n==1)out[(*at)++]=(char)cp;
    else{unsigned lead=n==2?0xc0:n==3?0xe0:0xf0;out[(*at)++]=(char)(lead|(cp>>(6*(n-1))));
        while(--n)out[(*at)++]=(char)(0x80|((cp>>(6*(n-1)))&63u));}
    return 0;
}
static int decode(const unsigned char *p,size_t n,int wide,char *out,size_t cap,int display){
    static const uint16_t cp1252[]={0x20ac,0x81,0x201a,0x192,0x201e,0x2026,0x2020,0x2021,0x2c6,0x2030,0x160,0x2039,0x152,0x8d,0x17d,0x8f,
        0x90,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,0x2dc,0x2122,0x161,0x203a,0x153,0x9d,0x17e,0x178};
    size_t at=0;if(!p||(wide&&(n&1)))return -1;out[0]=0;
    for(size_t i=0;i<n;){
        uint32_t cp=p[i++];if(wide){cp|=(uint32_t)p[i++]<<8;
            if(cp>=0xd800&&cp<=0xdbff){if(n-i<2)return -1;uint32_t lo=le(p+i,2);i+=2;if(lo<0xdc00||lo>0xdfff)return -1;
                cp=0x10000+((cp-0xd800)<<10)+(lo-0xdc00);}
            else if(cp>=0xdc00&&cp<=0xdfff)return -1;}
        else if(cp>=128&&cp<160)cp=cp1252[cp-128];
        if(!cp&&!display)return -1;
        if(display&&(cp<32||cp==127))cp=' ';
        if(utf8(out,cap,&at,cp)){out[at]=0;return display?0:-1;}
    }
    out[at]=0;return 0;
}
static unsigned flag_bytes(unsigned bits){unsigned n=(bits+7)/8;return n==3?4:n;}
static InnoResult header(InnoSetup *s,Cursor *c,unsigned counts[16]){
    unsigned v=s->v;size_t n;const unsigned char *p=string(c,&n);
    (void)decode(p,n,s->unicode,s->info.name,sizeof(s->info.name),1);
    strings(c,8);p=string(c,&n);(void)decode(p,n,s->unicode,s->info.version,sizeof(s->info.version),1);
    unsigned extra=14;
    extra+=v>=V(5,3,8);extra+=v>=V(5,3,10);extra+=v>=V(5,5,0);extra+=v>=V(5,5,6);
    extra+=2u*(v>=V(5,6,1))+2u*(v>=V(6,3,0));extra+=v>=V(5,2,1)&&v<V(5,3,10);
    /* 3 defaults, 4 compatibility strings, and license/code strings position changes at 5.2.5. */
    extra+=(v>=V(6,4,2))+(v>=V(6,5,0))+5u*(v>=V(6,7,0));
    strings(c,extra+4u);
    if(!s->unicode)take(c,32);
    for(unsigned i=0;i<16;++i){
        if(i==7&&v>=V(6,5,0)){s->signatures=number(c,4);if(s->signatures>INNO_TABLE_MAX)return INNO_LIMIT;}
        counts[i]=number(c,4);if(counts[i]>INNO_TABLE_MAX)return INNO_LIMIT;
    }
    unsigned wizard=v<V(6,4,0)?8+(v<V(5,5,7)?4u:1u)+(v>=V(6,0,0)?9u:0u):
        v<V(6,5,2)?10:v<V(6,6,0)?18:v==V(6,6,0)?26:v<V(6,7,0)?27:37;
    unsigned password=v<V(6,4,0)?s->digest+8:v<V(6,5,0)?48:0;
    take(c,20+wizard+password);
    uint64_t additional=big(c);if(additional>MAX_EXPANDED)return INNO_LIMIT;
    s->slices=number(c,4);if(!s->slices||s->slices>26)return INNO_FORMAT;
    take(c,3+(v>=V(5,7,0))+2);
    s->codec=number(c,1);if(s->codec>4||(s->codec==4&&v<V(5,3,9)))return INNO_FORMAT;
    if(v<V(6,3,0))take(c,2);
    if(v>=V(5,2,1)&&v<V(5,3,10))take(c,8);
    if(v>=V(5,3,3))take(c,2);
    if(v>=V(5,3,6))take(c,v>=V(5,5,0)?8:4);
    unsigned old_pages=v<V(5,3,3),uninstallable=v<V(5,3,10),create_key=v<V(5,3,8),associations=v<V(5,6,1);
    unsigned encrypted=36+2*old_pages+uninstallable+create_key+associations;
    unsigned bits=encrypted+1+associations+!s->unicode+1+(v>=V(5,2,1))+(v>=V(5,3,8))+(v>=V(5,3,9))+
                  3u*(v>=V(5,5,0))+(v>=V(5,5,7))+3u*(v>=V(6,0,0))+(v>=V(6,3,0));
    unsigned width=flag_bytes(bits);
    if(v>=V(6,4,0)){encrypted=31;width=v<V(6,7,0)?6:8;}
    const unsigned char *flags=take(c,width);
    if(c->bad)return INNO_FORMAT;
    return v<V(6,5,0)&&(flags[encrypted/8]&(1u<<(encrypted%8)))?INNO_ENCRYPTED:INNO_OK;
}

static int redist(const char *path){
    const char *leaf=strrchr(path,'/');leaf=leaf?leaf+1:path;
    if(!strncasecmp(path,"_redist/",8)||!strncasecmp(path,"__redist/",9)||!strncasecmp(path,"redist/",7)||
       !strncasecmp(path,"_commonredist/",14))return 1;
    const char *ext=strrchr(leaf,'.');if(!ext||(strcasecmp(ext,".exe")&&strcasecmp(ext,".msi")))return 0;
    return !strcasecmp(leaf,"dxsetup.exe")||!strcasecmp(leaf,"directx_redist.exe")||
           !strncasecmp(leaf,"vcredist",8)||!strncasecmp(leaf,"vc_redist",9)||!strncasecmp(leaf,"dotnetfx",8)||
           !strncasecmp(leaf,"physx",5);
}
/* Same {app} destination more than once (per-language copies, 32/64-bit pairs): Inno installs every entry whose
 * conditions hold, in order, so the last one wins. Languages are judged against the chosen language; of Check functions
 * only the 64-bit mode tests are known (the runtime is 64-bit), others count as "maybe". 0 never, 1 maybe, 2 installed. */
static int has_word(const char *list,const char *word){
    size_t n=strlen(word);if(!n)return 0;
    for(const char *p=list;*p;){
        while(*p==' '||*p==',')++p;size_t k=strcspn(p," ,");
        if(k==n&&!strncasecmp(p,word,n))return 1;p+=k;
    }
    return 0;
}
static unsigned entry_rank(const InnoSetup *s,const unsigned char *languages,size_t ln,const unsigned char *check,size_t cn){
    char text[256];
    if(ln&&!decode(languages,ln,s->unicode,text,sizeof(text),1)&&text[strspn(text," ,")]&&!has_word(text,s->language))return 0;
    if(!cn||decode(check,cn,s->unicode,text,sizeof(text),1))return cn?1:2;
    for(char *p=text;*p;++p)if(*p>='A'&&*p<='Z')*p=(char)(*p+32);
    if(!strstr(text,"is64bitinstallmode")&&!strstr(text,"iswin64"))return text[strspn(text," ")]?1:2;
    const char *t=text+strspn(text," (");return !strncmp(t,"not ",4)||!strncmp(t,"not(",4)?0:2;
}
/* GOG Galaxy stores zlib streams as {tmp} files. Read only the literal metadata of the
 * two known hooks, never run code. A before_install starts a file, after_install
 * describes one part on that row and on each immediately following continuation. */
static int hook_prefix(const unsigned char *p,size_t n,int wide,const char *prefix){
    size_t step=wide?2:1;
    for(;*prefix;++prefix,p+=step,n-=step)if(n<step||p[0]!=*prefix||(wide&&p[1]))return 0;
    return 1;
}
static int literal(const char **at,const char *prefix){
    size_t n=strlen(prefix);if(strncmp(*at,prefix,n))return -1;*at+=n;return 0;
}
static int decimal(const char **at,uint64_t *value){
    const char *p=*at;uint64_t v=0;
    while(*p>='0'&&*p<='9'){v=v*10+(*p++-'0');if(v>MAX_EXPANDED)return -1;}
    if(p==*at)return -1;*at=p;*value=v;return 0;
}
static int md5_literal(const char **at,unsigned char out[16]){
    static const char digits[]="0123456789abcdef";
    for(unsigned i=0;i<32;++i){
        const char *p=strchr(digits,**at);if(!**at||!p)return -1;
        if(i&1)out[i/2]|=(unsigned char)(p-digits);else out[i/2]=(unsigned char)((p-digits)<<4);
        ++*at;
    }
    return 0;
}
static InnoResult save_file(InnoSetup *s,const char *path,unsigned loc,unsigned order,unsigned rank,unsigned parts){
    size_t n=strlen(path)+1;if(n>MAX_PATH_POOL-s->path_bytes)return INNO_LIMIT;
    File *f=&s->files[s->file_count];f->path=memory_alloc(n);if(!f->path)return INNO_MEMORY;
    memcpy(f->path,path,n);f->location=loc;f->next=-1;f->order=order;f->rank=rank;f->parts=parts;
    s->path_bytes+=n;++s->file_count;return INNO_OK;
}
static InnoResult galaxy_entry(InnoSetup *s,unsigned rows,unsigned i,unsigned loc,unsigned *left,
                               char *before,const char *after){
    if(s->digest!=20||loc>=s->count)return INNO_FORMAT;
    if(!s->parts){s->parts=memory_calloc(rows,sizeof(*s->parts));if(!s->parts)return INNO_MEMORY;}
    GogPart *part=&s->parts[s->part_count];
    if(!*left){
        const char *p=before;uint64_t count;
        if(literal(&p,"before_install('")||md5_literal(&p,part->file_hash)||literal(&p,"', '"))return INNO_FORMAT;
        char *end=strstr((char *)p,"', ");if(!end)return INNO_FORMAT;
        *end=0;const char *tail=end+3;
        if(decimal(&tail,&count)||strcmp(tail,")")||!count||count>rows-i)return INNO_FORMAT;
        for(char *q=(char *)p;*q;++q)if(*q=='\\')*q='/';
        /* Galaxy installs the contents of __support/app beside the game data.
         * Normalize first, then validate the final destination and deduplicate
         * against regular files, which take precedence over these defaults. */
        int support=!strncasecmp(p,"__support/app/",14);
        if(support)p+=14;
        unsigned depth=1;for(const char *q=p;*q;++q)depth+=*q=='/';
        if(storage_relative_path_check(p)||depth>INNO_PATH_DEPTH_MAX||strpbrk(p,"{}")||
           !strncasecmp(p,".ps5pcgl-offline",15)||redist(p))return INNO_PATH;
        InnoResult rc=save_file(s,p,s->part_count,i,support?0:2,(unsigned)count);if(rc)return rc;
        *left=(unsigned)count;
    }else if(*before)return INNO_FORMAT;
    if(literal(&after,"after_install('")||md5_literal(&after,part->hash)||literal(&after,"', ")||
       decimal(&after,&part->packed)||literal(&after,", ")||decimal(&after,&part->bytes)||strcmp(after,")"))return INNO_FORMAT;
    part->index=loc;++s->part_count;--*left;return INNO_OK;
}
static InnoResult table(InnoSetup *s,Cursor *c,const unsigned *counts){
    unsigned v=s->v;
    /* Language picked like Inno on an English system: "en"/"english" when present, else the first entry. */
    for(unsigned i=0;i<counts[0]&&!c->bad;++i){
        size_t n;const unsigned char *p=string(c,&n);char name[32];
        if(!decode(p,n,s->unicode,name,sizeof(name),1)&&(!i||!strcasecmp(name,"en")||!strcasecmp(name,"english"))&&
           (!s->language[0]||(strcasecmp(s->language,"en")&&strcasecmp(s->language,"english"))))strcpy(s->language,name);
        if(v>=V(6,6,0)){strings(c,7);take(c,19);}
        else{strings(c,9);take(c,20+(!s->unicode||v<V(5,3,0)?4:0)+(v>=V(5,2,3)));}
    }
    for(unsigned i=0;i<counts[1]&&!c->bad;++i){strings(c,2);take(c,4);}
    for(unsigned i=0;i<counts[2]&&!c->bad;++i)strings(c,1);
    for(unsigned i=0;i<counts[3]&&!c->bad;++i){strings(c,4);take(c,30);}
    for(unsigned i=0;i<counts[4]&&!c->bad;++i){strings(c,5);take(c,42);}
    for(unsigned i=0;i<counts[5]&&!c->bad;++i){strings(c,6);take(c,26);}
    for(unsigned i=0;i<counts[6]&&!c->bad;++i){strings(c,7);take(c,27);}
    for(unsigned i=0;i<s->signatures&&!c->bad;++i)strings(c,3);
    unsigned remaining=0;
    for(unsigned i=0;i<counts[7]&&!c->bad;++i){
        strings(c,1);size_t n,qn[14];const unsigned char *p=string(c,&n),*q[14];
        unsigned extra=v>=V(6,5,0)?14u:v>=V(5,2,5)?8u:7u,lang=v>=V(5,2,5)?4u:3u;
        for(unsigned j=0;j<extra;++j)q[j]=string(c,&qn[j]);
        if(v>=V(6,5,0))take(c,33);take(c,20);
        uint32_t loc=number(c,4);take(c,14);const unsigned char *flags=take(c,v>=V(6,7,0)?8:4);unsigned type=number(c,1);
        if(c->bad)break;
        if(type>1)return INNO_FORMAT;
        char path[STORAGE_PATH_MAX];if(decode(p,n,s->unicode,path,sizeof(path),0))return INNO_PATH;
        if(!*path||type==1){if(remaining)return INNO_FORMAT;continue;}
        for(char *q=path;*q;++q)if(*q=='\\')*q='/';
        unsigned depth=0;for(const char *q=path;*q;++q)depth+=*q=='/';
        if(storage_relative_path_check(path)||depth>INNO_PATH_DEPTH_MAX)return INNO_PATH;
        if(!strncasecmp(path,"{tmp}/",6)&&(remaining||
           hook_prefix(q[lang+3],qn[lang+3],s->unicode,"before_install(")||
           hook_prefix(q[lang+2],qn[lang+2],s->unicode,"after_install("))){
            char before[STORAGE_PATH_MAX+96],after[128];
            if(decode(q[lang+2],qn[lang+2],s->unicode,after,sizeof(after),0)||
               decode(q[lang+3],qn[lang+3],s->unicode,before,sizeof(before),0))return INNO_FORMAT;
            InnoResult rc=galaxy_entry(s,counts[7],i,loc,&remaining,before,after);if(rc)return rc;
            continue;
        }
        if(remaining)return INNO_FORMAT;
        int app=!strncasecmp(path,"{app}/",6);
        if(!app||redist(path+6)||(flags[0]&8u)||(flags[2]&8u)){
            ++s->info.skipped;
            if(s->info.skipped_listed<INNO_SKIPPED_MAX)strcpy(s->info.skipped_paths[s->info.skipped_listed++],path);
            continue;
        }
        /* "external" entries (copied from the installer's media at install time) carry LocationEntry -1: no data here. */
        if(loc==UINT32_MAX){
            ++s->info.skipped;++s->info.external;
            if(s->info.skipped_listed<INNO_SKIPPED_MAX)strcpy(s->info.skipped_paths[s->info.skipped_listed++],path);
            continue;
        }
        if(strchr(path+6,'{')||strchr(path+6,'}')||!strncasecmp(path+6,".ps5pcgl-offline",15))return INNO_PATH;
        if(loc>=counts[8])return INNO_FORMAT;
        unsigned rank=entry_rank(s,q[lang],qn[lang],q[lang+1],qn[lang+1]);
        InnoResult rc=save_file(s,path+6,loc,i,rank,0);if(rc)return rc;
    }
    return c->bad||remaining?INNO_FORMAT:INNO_OK;
}
static int compare_locations(const void *va,const void *vb){
    const Location *a=va,*b=vb;
    if(a->first!=b->first)return a->first<b->first?-1:1;
    if(a->start!=b->start)return a->start<b->start?-1:1;
    if(a->offset!=b->offset)return a->offset<b->offset?-1:1;
    if(a->size!=b->size)return a->size<b->size?-1:1;
    return a->index<b->index?-1:a->index>b->index;
}
static int compare_files(const void *va,const void *vb){
    const File *a=va,*b=vb;int r=storage_name_compare_fold(a->path,b->path);if(r)return r;
    if(a->rank!=b->rank)return a->rank>b->rank?-1:1;return a->order>b->order?-1:a->order<b->order;
}
static int same_chunk(const Location *a,const Location *b){return a->first==b->first&&a->start==b->start;}
static InnoResult locations(InnoSetup *s,Cursor *c){
    for(unsigned i=0;i<s->count;++i){
        Location *l=&s->locations[i];l->files=-1;l->index=i;l->first=number(c,4);l->last=number(c,4);l->start=s->v>=V(6,5,2)?big(c):number(c,4);
        l->offset=big(c);l->size=big(c);l->packed=big(c);
        const unsigned char *hash=take(c,s->digest);take(c,16);
        int modern=s->v>=V(6,5,0);
        unsigned flags=number(c,modern?1:s->v>=V(6,3,0)?3:2);if(c->bad)return INNO_FORMAT;
        memcpy(l->hash,hash,s->digest);
        if(flags&(modern?8u:64u))return INNO_ENCRYPTED;
        l->codec=flags&(modern?16u:128u)?s->codec:0;l->filter=(flags&(modern?4u:16u))?(s->v>=V(5,3,9)?3:2):0;
        if(l->last<l->first||l->last>=MAX_SLICES||(s->data_at&&l->last))return INNO_FORMAT;
        if(l->start>MAX_EXPANDED||l->offset>MAX_EXPANDED||l->size>MAX_EXPANDED-l->offset||l->packed>MAX_EXPANDED)return INNO_LIMIT;
    }
    if(c->left)return INNO_FORMAT;
    qsort(s->files,s->file_count,sizeof(*s->files),compare_files);
    /* The first of each case-folded group is the entry Inno would leave on disk; the others are never written. */
    uint64_t galaxy_packed=0;
    for(unsigned i=0,head=0;i<s->file_count;++i){
        File *f=&s->files[i];
        if(i&&!storage_name_compare_fold(s->files[head].path,f->path)){
            if(f->parts||s->files[head].parts||s->files[head].location!=f->location)++s->info.skipped;continue;}
        head=i;
        if(f->parts){
            for(unsigned k=0;k<f->parts;++k){
                GogPart *part=&s->parts[f->location+k];Location *l=&s->locations[part->index];
                if(l->codec||l->filter||l->offset||l->size!=part->packed||l->packed!=l->size)return INNO_FORMAT;
                if(part->bytes>MAX_EXPANDED-s->info.bytes||part->packed>MAX_EXPANDED-galaxy_packed)return INNO_LIMIT;
                galaxy_packed+=part->packed;
                s->info.bytes+=part->bytes;l->galaxy=1;
            }
            ++s->info.files;s->parts[f->location].file=i+1;continue;
        }
        Location *l=&s->locations[f->location];
        if(l->size>MAX_EXPANDED-s->info.bytes)return INNO_LIMIT;
        s->info.bytes+=l->size;++s->info.files;f->next=l->files;l->files=(int)i;
    }
    qsort(s->locations,s->count,sizeof(*s->locations),compare_locations);
    uint64_t total=0;
    for(unsigned i=0;i<s->count;){
        Location *first=&s->locations[i];uint64_t end=0;
        do{
            Location *l=&s->locations[i++];
            if(l->last!=first->last||l->codec!=first->codec||l->packed!=first->packed||l->offset<end)return INNO_FORMAT;
            end=l->offset+l->size;
        }while(i<s->count&&same_chunk(first,&s->locations[i]));
        /* No ratio test: zero-filled LZMA data reaches ~7000:1. Work is bounded by the declared sizes instead (each
         * decoder stops at the chunk's declared end, the total at MAX_EXPANDED, written files at the free space). */
        if(end>MAX_EXPANDED-total)return INNO_LIMIT;
        if((!first->codec&&end!=first->packed)||(first->codec&&end&&!first->packed))return INNO_FORMAT;
        total+=end;
    }
    return s->file_count?INNO_OK:INNO_FORMAT;
}

InnoResult inno_open_at(int directory,const char *name,int inspect_only,atomic_int *cancel,InnoSetup **out){
    if(!out)return INNO_FORMAT;*out=NULL;
    if(!name||strlen(name)<5||strcasecmp(name+strlen(name)-4,".exe")||storage_name_component_check(name,strlen(name)))return INNO_PATH;
    InnoSetup *s=memory_calloc(1,sizeof(*s));if(!s)return INNO_MEMORY;
    /* A dup loses the path used by the title's *at wrappers to open the EXE and its slices. */
    s->exe=-1;s->dir=openat(directory,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);strcpy(s->leaf,name);
    if(s->dir<0||(s->exe=regular_at(s->dir,name,&s->exe_size))<0){inno_close(s);return INNO_IO;}
    uint64_t at=0;Block raw={0};unsigned counts[16];InnoResult rc=version(s,&at);
    if(!rc)rc=block(s,&at,&raw,cancel);
    if(!rc){
        Cursor c={raw.p,raw.size,0};rc=header(s,&c,counts);
        if(!inspect_only&&!rc){
            s->files=memory_calloc(counts[7]?counts[7]:1,sizeof(*s->files));
            s->count=counts[8];s->locations=memory_calloc(s->count?s->count:1,sizeof(*s->locations));
            if(!s->files||!s->locations)rc=INNO_MEMORY;else rc=table(s,&c,counts);
        }
    }
    memory_free(raw.p);raw=(Block){0};
    if(!inspect_only&&!rc){rc=block(s,&at,&raw,cancel);if(!rc){Cursor c={raw.p,raw.size,0};rc=locations(s,&c);}}
    memory_free(raw.p);
    if(!rc&&!inspect_only&&s->data_at>=s->data_end)rc=INNO_FORMAT;
    if(!rc&&s->codec==2)rc=INNO_BZIP2;
    if(rc&&!(inspect_only&&s->info.name[0]))inno_close(s);else *out=s;
    return rc;
}
int inno_source_matches(const InnoSetup *s,uint64_t device,uint64_t inode,uint64_t bytes){
    struct stat st;return s&&!fstat(s->exe,&st)&&device==(uint64_t)st.st_dev&&inode==(uint64_t)st.st_ino&&bytes==(uint64_t)st.st_size;
}
const InnoInfo *inno_info(const InnoSetup *s){return s?&s->info:NULL;}
void inno_close(InnoSetup *s){
    if(!s)return;
    for(unsigned i=0;i<s->file_count;++i)memory_free(s->files[i].path);
    memory_free(s->parts);memory_free(s->files);memory_free(s->locations);if(s->exe>=0)close(s->exe);if(s->dir>=0)close(s->dir);memory_free(s);
}

typedef struct {
    InnoSetup *s;
    int fd;
    unsigned current,last;
    uint64_t at,end;
    atomic_int *cancel;
} Slices;

static int slice_open(Slices *r,unsigned index){
    if(index>r->last)return fault(EILSEQ);
    if(r->fd>=0&&r->fd!=r->s->exe)close(r->fd);r->fd=-1;r->current=index;
    if(r->s->data_at){r->fd=r->s->exe;r->at=r->s->data_at;r->end=r->s->data_end;return 0;}
    char path[STORAGE_PATH_MAX];uint64_t size;unsigned per=r->s->slices;size_t stem=strlen(r->s->leaf)-4;
    int n=per==1?snprintf(path,sizeof(path),"%.*s-%u.bin",(int)stem,r->s->leaf,index+1):
                 snprintf(path,sizeof(path),"%.*s-%u%c.bin",(int)stem,r->s->leaf,index/per+1,'a'+index%per);
    if(n<0||(size_t)n>=sizeof(path))return fault(ENAMETOOLONG);
    r->fd=regular_at(r->s->dir,path,&size);if(r->fd<0)return -1;
    unsigned char b[16];unsigned header=r->s->v>=V(6,5,2)?16:12;
    if(size<header||read_at(r->fd,0,b,header))return fault(EILSEQ);
    if(memcmp(b,"idska32\x1a",8)&&memcmp(b,"idskb32\x1a",8))return fault(EILSEQ);
    r->end=header==16?le64(b+8):le(b+8,4);r->at=header;
    return r->end<header||r->end>size?fault(EILSEQ):0;
}
static int slice_read(void *ctx,unsigned char *out,size_t n){
    Slices *r=ctx;
    while(n){
        if(stopped(r->cancel))return fault(ECANCELED);
        if(r->at>r->end)return fault(EILSEQ);
        if(r->at==r->end){if(slice_open(r,r->current+1))return -1;continue;}
        uint64_t left=r->end-r->at;size_t k=left<n?(size_t)left:n;
        if(read_at(r->fd,r->at,out,k))return -1;r->at+=k;out+=k;n-=k;
    }
    return 0;
}
static int output_fd(int root,const char *path,int writing){
    int fd=root; /* borrowed until the first child opens, so the platform retains the directory path */
    char name[STORAGE_PATH_MAX];strcpy(name,path);
    for(char *part=name;;){
        char *next=strchr(part,'/');int child=-1;
        if(next){
            *next++=0;
            if(!writing||!mkdirat(fd,part,0755)||errno==EEXIST)child=openat(fd,part,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
        }else child=openat(fd,part,writing?O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW:O_RDONLY|O_NOFOLLOW|O_NONBLOCK,0644);
        int e=errno;if(fd!=root)close(fd);fd=child;errno=e;if(fd<0||!next)return fd;part=next;
    }
}
static void unfilter(unsigned filter,unsigned char *b,size_t n,uint64_t offset){
    if(!filter||n<5)return;
    for(size_t i=0;i+4<n;){
        if(b[i]!=0xe8&&b[i]!=0xe9){++i;continue;}
        unsigned char *p=b+i+1;
        if(p[3]==0||p[3]==255){
            uint32_t rel=le(p,3)-(uint32_t)(offset+i+5);unsigned high=p[3];
            if(filter==3&&(rel&0x800000u))high^=255u;
            put32(p,(rel&0xffffffu)|(high<<24));
        }
        i+=5;
    }
}
typedef struct {
    InnoSetup *s;
    Location *l,*end;
    int root,fd,first_file,active;
    uint64_t pos,written,progress_done;
    atomic_int *cancel;
    InnoProgress progress;
    void *ctx;
    Md5 md5;
    mbedtls_sha1_context sha1;
    mbedtls_sha256_context sha256;
    size_t buffered;
    unsigned char bytes[IO_WINDOW];
} Extract;
static int write_all(int fd,const unsigned char *p,size_t n){
    while(n){ssize_t k=write(fd,p,n);if(k<0&&errno==EINTR)continue;if(k<=0)return -1;p+=k;n-=(size_t)k;}return 0;
}
static int start_file(Extract *e){
    e->active=1;e->written=0;e->buffered=0;e->first_file=e->l->files;
    if(e->s->digest==16)md5_init(&e->md5);
    else if(e->s->digest==20){if(mbedtls_sha1_starts(&e->sha1))return fault(EIO);}
    else if(mbedtls_sha256_starts(&e->sha256,0))return fault(EIO);
    if(e->first_file>=0){e->fd=output_fd(e->root,e->s->files[e->first_file].path,1);if(e->fd<0)return -1;}
    return 0;
}
static int flush_file(Extract *e){
    size_t n=e->buffered;if(!n)return 0;
    unfilter(e->l->filter,e->bytes,n,e->written);
    if(e->s->digest==16)md5_update(&e->md5,e->bytes,n);
    else if(e->s->digest==20){if(mbedtls_sha1_update(&e->sha1,e->bytes,n))return fault(EIO);}
    else if(mbedtls_sha256_update(&e->sha256,e->bytes,n))return fault(EIO);
    if(e->fd>=0){if(write_all(e->fd,e->bytes,n))return -1;e->progress_done+=n;
        if(e->progress)e->progress(e->ctx,e->progress_done,e->s->info.bytes);}
    e->written+=n;e->buffered=0;return 0;
}
static int duplicate_file(Extract *e,const File *f){
    int in=output_fd(e->root,e->s->files[e->first_file].path,0);if(in<0)return -1;
    int out=output_fd(e->root,f->path,1),rc=out<0?-1:0;uint64_t at=0;
    while(!rc&&at<e->l->size){
        if(stopped(e->cancel)){rc=fault(ECANCELED);break;}
        size_t n=e->l->size-at>IO_WINDOW?IO_WINDOW:(size_t)(e->l->size-at);
        if(read_at(in,at,e->bytes,n)||write_all(out,e->bytes,n)){rc=-1;break;}
        at+=n;e->progress_done+=n;if(e->progress)e->progress(e->ctx,e->progress_done,e->s->info.bytes);
    }
    int error=errno;if(out>=0&&close(out)&&!rc){rc=-1;error=errno;}close(in);errno=error;return rc;
}
static int finish_file(Extract *e){
    unsigned char hash[32];if(flush_file(e))return -1;
    if(e->s->digest==16)md5_final(&e->md5,hash);
    else if(e->s->digest==20){if(mbedtls_sha1_finish(&e->sha1,hash))return fault(EIO);}
    else if(mbedtls_sha256_finish(&e->sha256,hash))return fault(EIO);
    if(memcmp(hash,e->l->hash,e->s->digest))return fault(EBADMSG);
    if(e->fd>=0){int rc=close(e->fd);e->fd=-1;if(rc)return -1;}
    if(e->first_file>=0)for(int i=e->s->files[e->first_file].next;i>=0;i=e->s->files[i].next){
        if(duplicate_file(e,&e->s->files[i]))return -1;
    }
    ++e->l;e->active=0;return 0;
}
static int output_bytes(void *ctx,const unsigned char *p,size_t n){
    Extract *e=ctx;
    while(e->l<e->end){
        if(stopped(e->cancel))return fault(ECANCELED);
        uint64_t target=e->l->offset;
        if(e->pos<target){
            size_t skip=target-e->pos<n?(size_t)(target-e->pos):n;e->pos+=skip;if(skip)p+=skip;n-=skip;
            if(e->pos<target)return 0;
        }
        if(!e->active&&start_file(e))return -1;
        uint64_t left=e->l->size-(e->pos-target);
        size_t k=IO_WINDOW-e->buffered;if(k>n)k=n;if(k>left)k=(size_t)left;
        if(k){memcpy(e->bytes+e->buffered,p,k);e->buffered+=k;e->pos+=k;p+=k;n-=k;}
        if(k==left){if(finish_file(e))return -1;}
        else if(e->buffered==IO_WINDOW){if(flush_file(e))return -1;}
        else if(!n)return 0;
    }
    return n?fault(EILSEQ):0;
}
static int begin_chunk(Slices *input,InnoSetup *s,const Location *l,atomic_int *cancel){
    *input=(Slices){.s=s,.fd=-1,.last=l->last,.cancel=cancel};
    if(stopped(cancel))return fault(ECANCELED);
    if(slice_open(input,l->first))return -1;
    if(!s->data_at&&l->start<input->at)return fault(EILSEQ);
    unsigned char magic[4];input->at=s->data_at+l->start;
    if(slice_read(input,magic,4))return -1;
    return memcmp(magic,"zlb\x1a",4)?fault(EILSEQ):0;
}
static void close_chunk(Slices *input){
    if(input->fd>=0&&input->fd!=input->s->exe){int e=errno;close(input->fd);errno=e;}
}
/* Each Galaxy stream occupies a complete stored Inno block. Check the Inno digest
 * while reading, and both Galaxy digests while writing. Parts stay in table order
 * even if two game files reuse a location or the location table was reordered. */
typedef struct {
    Extract *extract;
    Slices input;
    Md5 file,part;
} GalaxyStream;
static int galaxy_read(void *ctx,unsigned char *p,size_t n){
    GalaxyStream *g=ctx;if(slice_read(&g->input,p,n))return -1;
    return mbedtls_sha1_update(&g->extract->sha1,p,n)?fault(EIO):0;
}
static int galaxy_write(void *ctx,const unsigned char *p,size_t n){
    GalaxyStream *g=ctx;Extract *e=g->extract;
    if(stopped(e->cancel))return fault(ECANCELED);
    if(write_all(e->fd,p,n))return -1;
    md5_update(&g->part,p,n);md5_update(&g->file,p,n);
    e->progress_done+=n;if(e->progress)e->progress(e->ctx,e->progress_done,e->s->info.bytes);
    return 0;
}
static int galaxy_file(Extract *e,const File *f,Location **by_index){
    InnoSetup *s=e->s;GalaxyStream g={.extract=e};unsigned char hash[20];
    if(stopped(e->cancel))return fault(ECANCELED);
    e->fd=output_fd(e->root,f->path,1);if(e->fd<0)return -1;
    md5_init(&g.file);
    for(unsigned k=0;k<f->parts;++k){
        GogPart *part=&s->parts[f->location+k];Location *l=by_index[part->index];
        md5_init(&g.part);if(mbedtls_sha1_starts(&e->sha1))return fault(EIO);
        int rc=begin_chunk(&g.input,s,l,e->cancel);
        if(!rc)rc=steam_zlib_stream(galaxy_read,&g,part->packed,galaxy_write,&g,part->bytes);
        close_chunk(&g.input);if(rc)return -1;
        if(g.input.current!=l->last)return fault(EILSEQ);
        if(mbedtls_sha1_finish(&e->sha1,hash))return fault(EIO);
        if(memcmp(hash,l->hash,20))return fault(EBADMSG);
        md5_final(&g.part,hash);if(memcmp(hash,part->hash,16))return fault(EBADMSG);
    }
    md5_final(&g.file,hash);if(memcmp(hash,s->parts[f->location].file_hash,16))return fault(EBADMSG);
    int rc=close(e->fd);e->fd=-1;return rc;
}
static int galaxy_extract(Extract *e){
    InnoSetup *s=e->s;Location **by_index=memory_alloc(s->count*sizeof(*by_index));if(!by_index)return fault(ENOMEM);
    for(unsigned i=0;i<s->count;++i)by_index[s->locations[i].index]=&s->locations[i];
    int rc=0;
    for(unsigned i=0;i<s->part_count&&!rc;++i){
        unsigned file=s->parts[i].file;if(file)rc=galaxy_file(e,&s->files[file-1],by_index);
    }
    int error=errno;memory_free(by_index);errno=error;return rc;
}
InnoResult inno_extract(InnoSetup *s,int destination,atomic_int *cancel,InnoProgress progress,void *ctx){
    if(!s||!s->locations||destination<0)return INNO_FORMAT;
    Extract *e=memory_calloc(1,sizeof(*e));if(!e)return INNO_MEMORY;
    e->s=s;e->root=destination;e->fd=-1;e->cancel=cancel;e->progress=progress;e->ctx=ctx;
    mbedtls_sha1_init(&e->sha1);mbedtls_sha256_init(&e->sha256);
    int rc=0;if(progress)progress(ctx,0,s->info.bytes);
    for(unsigned i=0;i<s->count&&!rc;){
        Location *l=&s->locations[i++];e->l=l;e->pos=0;
        while(i<s->count&&same_chunk(l,&s->locations[i]))++i;
        e->end=&s->locations[i];uint64_t expected=e->end[-1].offset+e->end[-1].size;
        if(l->galaxy&&l->files<0&&e->end==l+1)continue; /* verified while expanding the Galaxy file */
        Slices input;rc=begin_chunk(&input,s,l,cancel);
        if(!rc){
            switch(l->codec){
            case 0:rc=stored_stream(slice_read,&input,l->packed,output_bytes,e);break;
            case 1:rc=steam_zlib_stream(slice_read,&input,l->packed,output_bytes,e,expected);break;
            case 3:case 4:rc=steam_lzma_stream(l->codec==4,slice_read,&input,l->packed,output_bytes,e,expected,1);break;
            default:rc=fault(EILSEQ);break;
            }
        }
        if(!rc)rc=output_bytes(e,NULL,0);
        if(!rc&&(input.current!=input.last||e->l!=e->end||e->pos!=expected))rc=fault(EILSEQ);
        close_chunk(&input);
    }
    if(!rc&&s->part_count)rc=galaxy_extract(e);
    InnoResult result=rc?io_result():stopped(cancel)?INNO_CANCELLED:INNO_OK;
    if(e->fd>=0)close(e->fd);
    mbedtls_sha1_free(&e->sha1);mbedtls_sha256_free(&e->sha256);memory_free(e);return result;
}
