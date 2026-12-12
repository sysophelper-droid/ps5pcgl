/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(epic): Epic game facts file, per-install info file and the session copy | Plik faktów gry Epic, plik informacji o instalacji i kopia sesji */
/* Epic game facts file, per-install info file and the session copy (epic_games.h). Nothing is logged. */
#include "epic_games.h"
#include "epic_library.h"
#include "memory_budget.h"
#include "private_store.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAGIC "EPGF"
#define VERSION 1u
#define HEADER 12u
#define INFO_MAX (8u*1024u)
#define STRINGS 8u
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
void epic_session_wipe(EpicSession *s){if(s)wipe(s,sizeof(*s));}
static uint32_t crc32_bytes(const unsigned char *p,size_t n){uint32_t c=~0u;while(n--){c^=*p++;for(int k=0;k<8;++k)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;}
static void put16(unsigned char *p,uint32_t v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);}
static void put32(unsigned char *p,uint32_t v){for(int i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint32_t get16(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8;}
static uint32_t get32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
/* appName / namespace / catalogItemId: 1..63 of [A-Za-z0-9._-] (as epic_name_valid). */
static int name_ok(const char *s){
    size_t n=0;if(!s)return 0;
    for(;s[n];++n){char c=s[n];if(n>=EPIC_FACT_NAME-1||!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-'))return 0;}
    return n>0;
}
int epic_fact_text_ok(const char *s,size_t capacity){
    if(!s)return 0;size_t n=0;
    for(;s[n];++n){unsigned char c=(unsigned char)s[n];if(n+1>=capacity||c<0x20||c>0x7e||c=='"')return 0;}
    return 1;
}
static int facts_ok(const EpicGameFacts *f){
    return f->id&&(f->id>>28)==1u&&name_ok(f->app_name)&&name_ok(f->namespace_id)&&name_ok(f->catalog_item_id)&&
           epic_fact_text_ok(f->build_version,sizeof(f->build_version))&&epic_fact_text_ok(f->cloud_folder,sizeof(f->cloud_folder))&&
           epic_fact_text_ok(f->cloud_include,sizeof(f->cloud_include))&&epic_fact_text_ok(f->cloud_exclude,sizeof(f->cloud_exclude))&&
           epic_fact_text_ok(f->launch_args,sizeof(f->launch_args));
}
static void fields(const EpicGameFacts *f,const char *s[STRINGS]){
    s[0]=f->app_name;s[1]=f->namespace_id;s[2]=f->catalog_item_id;s[3]=f->build_version;
    s[4]=f->cloud_folder;s[5]=f->cloud_include;s[6]=f->cloud_exclude;s[7]=f->launch_args;
}
static void slots(EpicGameFacts *f,char *s[STRINGS],size_t cap[STRINGS]){
    s[0]=f->app_name;cap[0]=sizeof(f->app_name);s[1]=f->namespace_id;cap[1]=sizeof(f->namespace_id);s[2]=f->catalog_item_id;cap[2]=sizeof(f->catalog_item_id);
    s[3]=f->build_version;cap[3]=sizeof(f->build_version);s[4]=f->cloud_folder;cap[4]=sizeof(f->cloud_folder);s[5]=f->cloud_include;cap[5]=sizeof(f->cloud_include);
    s[6]=f->cloud_exclude;cap[6]=sizeof(f->cloud_exclude);s[7]=f->launch_args;cap[7]=sizeof(f->launch_args);
}
int epic_games_encode(const EpicGameFacts *facts,unsigned count,unsigned char **out,size_t *size){
    if(!out||!size||(!facts&&count)||count>EPIC_GAMES_MAX){errno=EINVAL;return -1;}
    *out=NULL;*size=0;size_t total=HEADER+4;
    for(unsigned i=0;i<count;++i){
        if(!facts_ok(&facts[i])){errno=EINVAL;return -1;}
        for(unsigned k=0;k<i;++k)if(facts[k].id==facts[i].id){errno=EINVAL;return -1;}
        const char *s[STRINGS];fields(&facts[i],s);total+=13;for(unsigned k=0;k<STRINGS;++k)total+=2+strlen(s[k]);
    }
    if(total>EPIC_GAMES_FILE_MAX){errno=EFBIG;return -1;}
    unsigned char *b=memory_alloc(total);if(!b){errno=ENOMEM;return -1;}
    memcpy(b,MAGIC,4);b[4]=VERSION;b[5]=b[6]=b[7]=0;put32(b+8,count);size_t at=HEADER;
    for(unsigned i=0;i<count;++i){
        const EpicGameFacts *f=&facts[i];const char *s[STRINGS];fields(f,s);
        put32(b+at,f->id);put32(b+at+4,f->main_id);put32(b+at+8,f->flags);b[at+12]=f->third_party;at+=13;
        for(unsigned k=0;k<STRINGS;++k){size_t n=strlen(s[k]);put16(b+at,(uint32_t)n);memcpy(b+at+2,s[k],n);at+=2+n;}
    }
    put32(b+at,crc32_bytes(b,at));at+=4;*out=b;*size=at;return 0;
}
int epic_games_decode_find(const unsigned char *b,size_t size,uint32_t id,EpicGameFacts *out,uint32_t *dlc,unsigned capacity,unsigned *dlc_count){
    if(dlc_count)*dlc_count=0;if(out)memset(out,0,sizeof(*out));
    if(!b||size<HEADER+4||memcmp(b,MAGIC,4)||b[4]!=VERSION||get32(b+size-4)!=crc32_bytes(b,size-4)){errno=EBADMSG;return -1;}
    uint32_t count=get32(b+8);if(count>EPIC_GAMES_MAX){errno=EBADMSG;return -1;}
    size_t at=HEADER,end=size-4;int found=0;unsigned nd=0;
    EpicGameFacts *f=memory_alloc(sizeof(*f));if(!f){errno=ENOMEM;return -1;}
    for(uint32_t i=0;i<count;++i){
        if(end-at<13){memory_free(f);errno=EBADMSG;return -1;}
        memset(f,0,sizeof(*f));f->id=get32(b+at);f->main_id=get32(b+at+4);f->flags=get32(b+at+8);f->third_party=b[at+12];at+=13;
        char *s[STRINGS];size_t cap[STRINGS];slots(f,s,cap);
        for(unsigned k=0;k<STRINGS;++k){
            if(end-at<2){memory_free(f);errno=EBADMSG;return -1;}size_t n=get16(b+at);at+=2;
            if(n>=cap[k]||end-at<n){memory_free(f);errno=EBADMSG;return -1;}memcpy(s[k],b+at,n);s[k][n]=0;at+=n;
        }
        if(!facts_ok(f)){wipe(f,sizeof(*f));memory_free(f);errno=EBADMSG;return -1;}
        if(f->id==id){found=1;if(out)*out=*f;}
        /* DLC of id that have their own Windows build (installed with the game). */
        else if(id&&f->main_id==id&&(f->flags&EPIC_GAME_WINDOWS_ASSET)&&(f->flags&EPIC_GAME_DLC)){
            if(dlc&&nd<capacity){unsigned k=nd++;while(k&&dlc[k-1]>f->id){dlc[k]=dlc[k-1];--k;}dlc[k]=f->id;}
        }
    }
    wipe(f,sizeof(*f));memory_free(f);
    if(at!=end){if(out)memset(out,0,sizeof(*out));errno=EBADMSG;return -1;}
    if(dlc_count)*dlc_count=found?nd:0;
    return found?0:1;
}
int epic_games_save(const char *dir,const EpicGameFacts *facts,unsigned count){
    PrivateStore st;if(!dir){errno=EINVAL;return -1;}
    unsigned char *b=NULL;size_t n=0;if(count&&epic_games_encode(facts,count,&b,&n))return -1;
    if(private_store_open(&st,dir,EPIC_GAMES_LOCK)){int e=errno;if(b){wipe(b,n);memory_free(b);}errno=e;return -1;}
    int rc=count?private_store_write(&st,EPIC_GAMES_FILE,b,n):private_store_remove(&st,EPIC_GAMES_FILE),e=errno;
    private_store_close(&st);if(b){wipe(b,n);memory_free(b);}errno=e;return rc?-1:0;
}
int epic_games_find(const char *dir,uint32_t id,EpicGameFacts *out,uint32_t *dlc,unsigned capacity,unsigned *dlc_count){
    if(dlc_count)*dlc_count=0;if(out)memset(out,0,sizeof(*out));
    if(!dir||!id){errno=EINVAL;return -1;}
    PrivateStore st;if(private_store_open(&st,dir,EPIC_GAMES_LOCK))return -1;
    size_t caps[2]={1024u*1024u,EPIC_GAMES_FILE_MAX},n=0;int rc=-1,e=0;unsigned char *b=NULL;
    for(unsigned i=0;i<2;++i){
        b=memory_alloc(caps[i]);if(!b){e=ENOMEM;break;}
        rc=private_store_read(&st,EPIC_GAMES_FILE,b,caps[i],&n);e=errno;
        if(rc==0||rc==1||e!=EINVAL||i)break;
        memory_free(b);b=NULL;
    }
    private_store_close(&st);
    if(rc==0){rc=epic_games_decode_find(b,n,id,out,dlc,capacity,dlc_count);e=errno;wipe(b,n);}
    memory_free(b);errno=e;return rc;
}

/* ---- per-install info: "key=value" lines and a final "crc=<8 hex>" over everything before it ---- */
void epic_install_info_from_facts(EpicInstallInfo *i,const EpicGameFacts *f){
    i->id=f->id;i->flags=f->flags;
    memcpy(i->app_name,f->app_name,sizeof(i->app_name));memcpy(i->namespace_id,f->namespace_id,sizeof(i->namespace_id));
    memcpy(i->catalog_item_id,f->catalog_item_id,sizeof(i->catalog_item_id));memcpy(i->build_version,f->build_version,sizeof(i->build_version));
    memcpy(i->cloud_folder,f->cloud_folder,sizeof(i->cloud_folder));memcpy(i->cloud_include,f->cloud_include,sizeof(i->cloud_include));
    memcpy(i->cloud_exclude,f->cloud_exclude,sizeof(i->cloud_exclude));memcpy(i->launch_args,f->launch_args,sizeof(i->launch_args));
}
typedef struct {const char *key;size_t offset,capacity;int name;} InfoField;
#define INFO(k,f,n) {k,offsetof(EpicInstallInfo,f),sizeof(((EpicInstallInfo *)0)->f),n}
static const InfoField info_fields[]={INFO("app",app_name,1),INFO("namespace",namespace_id,1),INFO("catalog",catalog_item_id,1),
    INFO("build",build_version,0),INFO("exe",launch_exe,0),INFO("command",launch_command,0),INFO("args",launch_args,0),
    INFO("cloud",cloud_folder,0),INFO("include",cloud_include,0),INFO("exclude",cloud_exclude,0)};
#define INFO_FIELDS (sizeof(info_fields)/sizeof(info_fields[0]))
static int info_text(const EpicInstallInfo *in,char *t,size_t cap,size_t *len){
    int n=snprintf(t,cap,"epic-install/1\nid=%u\nflags=%u\neos=%u\n",(unsigned)in->id,(unsigned)in->flags,(unsigned)in->eos);
    if(n<0||(size_t)n>=cap)return -1;size_t at=(size_t)n;
    for(unsigned k=0;k<INFO_FIELDS;++k){const char *v=(const char *)in+info_fields[k].offset;
        if(info_fields[k].name?!name_ok(v):!epic_fact_text_ok(v,info_fields[k].capacity))return -1;
        n=snprintf(t+at,cap-at,"%s=%s\n",info_fields[k].key,v);if(n<0||(size_t)n>=cap-at)return -1;at+=(size_t)n;}
    n=snprintf(t+at,cap-at,"dlc=");if(n<0||(size_t)n>=cap-at)return -1;at+=(size_t)n;
    for(unsigned k=0;k<in->dlc_count;++k){n=snprintf(t+at,cap-at,"%s%u",k?",":"",(unsigned)in->dlc[k]);if(n<0||(size_t)n>=cap-at)return -1;at+=(size_t)n;}
    n=snprintf(t+at,cap-at,"\n");if(n<0||(size_t)n>=cap-at)return -1;at+=(size_t)n;
    n=snprintf(t+at,cap-at,"crc=%08x\n",(unsigned)crc32_bytes((const unsigned char *)t,at));if(n<0||(size_t)n>=cap-at)return -1;
    *len=at+(size_t)n;return 0;
}
int epic_install_info_save(const char *game_dir,const EpicInstallInfo *in){
    if(!game_dir||!in||!in->id||in->dlc_count>EPIC_DLC_MAX){errno=EINVAL;return -1;}
    char *t=memory_alloc(INFO_MAX);if(!t){errno=ENOMEM;return -1;}
    size_t len=0;char path[1100],tmp[1100];int rc=-1,e=EINVAL;
    if(info_text(in,t,INFO_MAX,&len)){memory_free(t);errno=EINVAL;return -1;}
    if(snprintf(path,sizeof(path),"%s/.ps5steam/" EPIC_INSTALL_INFO,game_dir)>=(int)sizeof(path)||snprintf(tmp,sizeof(tmp),"%s.tmp",path)>=(int)sizeof(tmp)){memory_free(t);errno=ENAMETOOLONG;return -1;}
    int fd=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0644);
    if(fd>=0){size_t at=0;while(at<len){ssize_t w=write(fd,t+at,len-at);if(w<=0)break;at+=(size_t)w;}
        if(at==len&&!fsync(fd)){if(!close(fd)){fd=-1;if(!rename(tmp,path))rc=0;}}e=errno;if(fd>=0)close(fd);if(rc)unlink(tmp);}
    else e=errno;
    wipe(t,INFO_MAX);memory_free(t);errno=e;return rc;
}
int epic_install_info_load(const char *game_dir,EpicInstallInfo *out){
    if(!game_dir||!out){errno=EINVAL;return -1;}memset(out,0,sizeof(*out));
    char path[1100];if(snprintf(path,sizeof(path),"%s/.ps5steam/" EPIC_INSTALL_INFO,game_dir)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT?1:-1;
    char *t=memory_alloc(INFO_MAX+1);if(!t){close(fd);errno=ENOMEM;return -1;}
    size_t n=0;for(;;){ssize_t r=read(fd,t+n,INFO_MAX-n);if(r<0){int e=errno;close(fd);memory_free(t);errno=e;return -1;}if(!r)break;n+=(size_t)r;if(n==INFO_MAX)break;}
    close(fd);t[n]=0;int ok=n<INFO_MAX&&!strncmp(t,"epic-install/1\n",15);
    /* CRC line last: "crc=xxxxxxxx\n". */
    char *crc=ok?strstr(t,"\ncrc="):NULL;
    if(!crc||strlen(crc)!=14||crc[13]!='\n'||strtoul(crc+5,NULL,16)!=crc32_bytes((const unsigned char *)t,(size_t)(crc+1-t)))ok=0;
    unsigned seen=0;
    for(char *line=t;ok&&line<crc+1;){
        char *nl=strchr(line,'\n');if(!nl){ok=0;break;}*nl=0;char *eq=strchr(line,'=');
        if(line==t){line=nl+1;continue;}
        if(!eq){ok=0;break;}*eq=0;const char *k=line,*v=eq+1;
        if(!strcmp(k,"id")||!strcmp(k,"flags")||!strcmp(k,"eos")){char *end=NULL;unsigned long x=strtoul(v,&end,10);if(!*v||*end||x>0xffffffffu){ok=0;break;}
            if(k[0]=='i')out->id=(uint32_t)x;else if(k[0]=='f')out->flags=(uint32_t)x;else out->eos=(uint32_t)x;}
        else if(!strcmp(k,"dlc")){for(const char *p=v;*p;){char *end=NULL;unsigned long x=strtoul(p,&end,10);if(end==p||!x||x>0xffffffffu||out->dlc_count>=EPIC_DLC_MAX){ok=0;break;}
                out->dlc[out->dlc_count++]=(uint32_t)x;p=end;if(*p==',')++p;else if(*p){ok=0;break;}}}
        else{unsigned i=0;for(;i<INFO_FIELDS&&strcmp(info_fields[i].key,k);++i);
            if(i==INFO_FIELDS||strlen(v)>=info_fields[i].capacity){ok=0;break;}
            strcpy((char *)out+info_fields[i].offset,v);seen|=1u<<i;}
        line=nl+1;
    }
    if(ok&&(!out->id||(out->id>>28)!=1u||!name_ok(out->app_name)||!name_ok(out->namespace_id)||!name_ok(out->catalog_item_id)))ok=0;
    for(unsigned i=0;ok&&i<INFO_FIELDS;++i){const char *v=(const char *)out+info_fields[i].offset;if(!info_fields[i].name&&!epic_fact_text_ok(v,info_fields[i].capacity))ok=0;}
    wipe(t,INFO_MAX+1);memory_free(t);(void)seen;
    if(!ok){memset(out,0,sizeof(*out));errno=EBADMSG;return -1;}
    return 0;
}
