/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(gog): GOG launch facts, command line and registry fragment | Dane startowe GOG, wiersz poleceń i fragment rejestru */
/* GOG launch facts, command line and registry fragment (gog_launch.h, docs/GOG_LAUNCH.md). */
#include "gog_launch.h"
#include "memory_budget.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define INFO_MAX 8192u
#define INFO_MAGIC "gog-install/1\n"
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static uint32_t crc32_bytes(const unsigned char *p,size_t n){uint32_t c=0xffffffffu;for(size_t i=0;i<n;++i){c^=p[i];for(int k=0;k<8;++k)c=(c>>1)^(0xedb88320u&(0u-(c&1u)));}return ~c;}
int gog_launch_text_ok(const char *s,size_t cap){
    if(!s)return 0;size_t n=0;int q=0;for(;s[n];++n){unsigned char c=(unsigned char)s[n];if(n+1>=cap||c<32||c>126)return 0;if(c=='"')q=!q;}return !q;
}
/* Paths: UTF-8 text without control characters, '"' or newlines (the info file is line based). */
static int path_ok(const char *s,size_t cap){if(!s)return 0;size_t n=0;for(;s[n];++n){unsigned char c=(unsigned char)s[n];if(n+1>=cap||c<32||c==127||c=='"'||c=='\\')return 0;}return 1;}
static int id_ok(const char *s,size_t cap){if(!s)return 0;size_t n=0;for(;s[n];++n){char c=s[n];if(n+1>=cap||!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='.'||c=='_'))return 0;}return 1;}
static int info_valid(const GogInstallInfo *i){
    return i->id&&i->dlc_count<=GOG_INFO_DLC&&id_ok(i->build_id,sizeof(i->build_id))&&path_ok(i->version_name,sizeof(i->version_name))&&id_ok(i->client_id,sizeof(i->client_id))&&
           id_ok(i->language,sizeof(i->language))&&path_ok(i->install_dir,sizeof(i->install_dir))&&path_ok(i->launch_exe,sizeof(i->launch_exe))&&
           path_ok(i->working_dir,sizeof(i->working_dir))&&(!i->arguments[0]||gog_launch_text_ok(i->arguments,sizeof(i->arguments)));
}
int gog_install_info_save(const char *game_dir,const GogInstallInfo *in){
    if(!game_dir||!in||!info_valid(in)){errno=EINVAL;return -1;}
    char *t=memory_alloc(INFO_MAX);if(!t){errno=ENOMEM;return -1;}
    int n=snprintf(t,INFO_MAX,INFO_MAGIC "id=%u\nflags=%u\nproduct=%" PRIu64 "\nbuild=%s\nversion=%s\nclient=%s\nlanguage=%s\ndir=%s\nexe=%s\nworkdir=%s\nargs=%s\ndlc=",
                   (unsigned)in->id,(unsigned)in->flags,in->product,in->build_id,in->version_name,in->client_id,in->language,in->install_dir,in->launch_exe,in->working_dir,in->arguments);
    for(unsigned i=0;n>0&&(size_t)n<INFO_MAX&&i<in->dlc_count;++i)n+=snprintf(t+n,INFO_MAX-(size_t)n,"%s%" PRIu64,i?",":"",in->dlc[i]);
    if(n>0&&(size_t)n<INFO_MAX)n+=snprintf(t+n,INFO_MAX-(size_t)n,"\n");
    if(n<=0||(size_t)n+16>=INFO_MAX){wipe(t,INFO_MAX);memory_free(t);errno=EINVAL;return -1;}
    n+=snprintf(t+n,INFO_MAX-(size_t)n,"crc=%08x\n",(unsigned)crc32_bytes((const unsigned char *)t,(size_t)n));
    char path[1100],tmp[1100];int rc=-1,e=EINVAL;size_t len=(size_t)n;
    if(snprintf(path,sizeof(path),"%s/.ps5steam/" GOG_INSTALL_INFO,game_dir)>=(int)sizeof(path)||snprintf(tmp,sizeof(tmp),"%s.tmp",path)>=(int)sizeof(tmp)){wipe(t,INFO_MAX);memory_free(t);errno=ENAMETOOLONG;return -1;}
    int fd=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0644);
    if(fd>=0){size_t at=0;while(at<len){ssize_t w=write(fd,t+at,len-at);if(w<=0)break;at+=(size_t)w;}
        if(at==len&&!fsync(fd)){if(!close(fd)){fd=-1;if(!rename(tmp,path))rc=0;}}e=errno;if(fd>=0)close(fd);if(rc)unlink(tmp);}
    else e=errno;
    wipe(t,INFO_MAX);memory_free(t);if(!rc)return 0;errno=e?e:EIO;return -1;
}
static int copy_field(char *dst,size_t cap,const char *v){size_t n=strlen(v);if(n>=cap)return -1;memcpy(dst,v,n+1);return 0;}
int gog_install_info_load(const char *game_dir,GogInstallInfo *out){
    if(!game_dir||!out){errno=EINVAL;return -1;}memset(out,0,sizeof(*out));
    char path[1100];if(snprintf(path,sizeof(path),"%s/.ps5steam/" GOG_INSTALL_INFO,game_dir)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT?1:-1;
    char *t=memory_alloc(INFO_MAX+1);if(!t){close(fd);errno=ENOMEM;return -1;}
    size_t n=0;for(;;){ssize_t r=read(fd,t+n,INFO_MAX-n);if(r<0){int e=errno;close(fd);wipe(t,INFO_MAX+1);memory_free(t);errno=e;return -1;}if(!r)break;n+=(size_t)r;if(n==INFO_MAX)break;}
    close(fd);t[n]=0;int ok=n<INFO_MAX&&!strncmp(t,INFO_MAGIC,sizeof(INFO_MAGIC)-1)&&!memchr(t,0,n);
    char *crc=ok?strstr(t,"\ncrc="):NULL;
    if(!crc||strlen(crc)!=14||crc[13]!='\n'||strtoul(crc+5,NULL,16)!=crc32_bytes((const unsigned char *)t,(size_t)(crc+1-t)))ok=0;
    unsigned seen=0;
    for(char *line=t+sizeof(INFO_MAGIC)-1;ok&&line<crc+1;){
        char *nl=strchr(line,'\n');if(!nl){ok=0;break;}*nl=0;char *eq=strchr(line,'=');if(!eq){ok=0;break;}*eq=0;const char *k=line,*v=eq+1;line=nl+1;
        if(!strcmp(k,"id")||!strcmp(k,"flags")){char *e=NULL;unsigned long x=strtoul(v,&e,10);if(!*v||*e||x>0xffffffffu){ok=0;break;}if(k[0]=='i')out->id=(uint32_t)x;else out->flags=(uint32_t)x;seen|=1;}
        else if(!strcmp(k,"product")){char *e=NULL;unsigned long long x=strtoull(v,&e,10);if(!*v||*e){ok=0;break;}out->product=x;}
        else if(!strcmp(k,"build"))ok=!copy_field(out->build_id,sizeof(out->build_id),v);
        else if(!strcmp(k,"version"))ok=!copy_field(out->version_name,sizeof(out->version_name),v);
        else if(!strcmp(k,"client"))ok=!copy_field(out->client_id,sizeof(out->client_id),v);
        else if(!strcmp(k,"language"))ok=!copy_field(out->language,sizeof(out->language),v);
        else if(!strcmp(k,"dir"))ok=!copy_field(out->install_dir,sizeof(out->install_dir),v);
        else if(!strcmp(k,"exe"))ok=!copy_field(out->launch_exe,sizeof(out->launch_exe),v);
        else if(!strcmp(k,"workdir"))ok=!copy_field(out->working_dir,sizeof(out->working_dir),v);
        else if(!strcmp(k,"args"))ok=!copy_field(out->arguments,sizeof(out->arguments),v);
        else if(!strcmp(k,"dlc")){const char *p=v;while(ok&&*p){char *e=NULL;unsigned long long x=strtoull(p,&e,10);if(e==p||!x||out->dlc_count>=GOG_INFO_DLC||(*e&&*e!=',')){ok=0;break;}out->dlc[out->dlc_count++]=x;p=*e?e+1:e;}}
    }
    wipe(t,INFO_MAX+1);memory_free(t);
    if(!ok||!(seen&1)||!info_valid(out)){memset(out,0,sizeof(*out));errno=EBADMSG;return -1;}
    return 0;
}
unsigned gog_launch_count_words(const char *t){
    unsigned n=0;if(!t)return 0;
    for(;;){while(*t==' '||*t=='\t')++t;if(!*t)return n;++n;for(int q=0;*t&&(q||(*t!=' '&&*t!='\t'));++t)if(*t=='"')q=!q;}
}
int gog_launch_line(const char *a,const char *b,char out[GOG_LAUNCH_LINE_MAX+1]){
    const char *part[2]={a?a:"",b?b:""};size_t n=0;out[0]=0;
    for(int i=0;i<2;++i){const char *v=part[i];while(*v==' '||*v=='\t')++v;size_t k=strlen(v);while(k&&(v[k-1]==' '||v[k-1]=='\t'))--k;if(!k)continue;
        if(n+(n?1:0)+k>GOG_LAUNCH_LINE_MAX){out[0]=0;return -1;}if(n)out[n++]=' ';memcpy(out+n,v,k);n+=k;out[n]=0;}
    if(gog_launch_count_words(out)>GOG_LAUNCH_WORDS_MAX){out[0]=0;return -1;}return 0;
}
/* Appends s with Wine's string escapes ('\' -> "\\", '"' -> "\""); ASCII only. */
typedef struct {char *o;size_t cap,n;int bad;} Buf;
static void put(Buf *b,const char *s){size_t k=strlen(s);if(b->bad||b->n+k+1>b->cap){b->bad=1;return;}memcpy(b->o+b->n,s,k+1);b->n+=k;}
static void put_esc(Buf *b,const char *s){
    for(;*s&&!b->bad;++s){unsigned char c=(unsigned char)*s;if(c<32||c>126){b->bad=1;return;}char x[3]={0};if(c=='\\'||c=='"'){x[0]='\\';x[1]=(char)c;}else x[0]=(char)c;put(b,x);}
}
static void put_value(Buf *b,const char *name,const char *v){put(b,"\"");put(b,name);put(b,"\"=\"");put_esc(b,v);put(b,"\"\n");}
/* "a/b/c" -> "a\b\c" (into out). */
static int win_rel(const char *rel,char *out,size_t cap){size_t n=strlen(rel);if(n>=cap)return -1;for(size_t i=0;i<=n;++i)out[i]=rel[i]=='/'?'\\':rel[i];return 0;}
static const struct {const char *steam,*code,*name;} LANG[]={
    {"english","en-US","English"},{"polish","pl-PL","Polski"},{"german","de-DE","Deutsch"},{"french","fr-FR","Français"},
    {"spanish","es-ES","Español"},{"latam","es-MX","Español (AL)"},{"italian","it-IT","Italiano"},{"russian","ru-RU","Русский"},
    {"brazilian","pt-BR","Português do Brasil"},{"portuguese","pt-PT","Português"},{"japanese","ja-JP","日本語"},{"koreana","ko-KR","한국어"},
    {"schinese","zh-Hans","中文(简体)"},{"tchinese","zh-Hant","中文(繁體)"},{"czech","cs-CZ","Čeština"},{"hungarian","hu-HU","Magyar"},
    {"turkish","tr-TR","Türkçe"},{"dutch","nl-NL","Nederlands"},{"swedish","sv-SE","Svenska"},{"danish","da-DK","Dansk"},{"finnish","fi-FI","Suomi"},
    {"norwegian","nb-NO","Norsk"},{"ukrainian","uk-UA","Українська"},{"romanian","ro-RO","Română"},{"greek","el-GR","Ελληνικά"},{"thai","th-TH","ไทย"},
    {"arabic","ar","العربية"},{"bulgarian","bg-BG","Български"},{"vietnamese","vi-VN","Tiếng Việt"},{"indonesian","id-ID","Bahasa Indonesia"}};
const char *gog_language_code(const char *s){
    if(s)for(size_t i=0;i<sizeof(LANG)/sizeof(LANG[0]);++i)if(!strcasecmp(s,LANG[i].steam))return LANG[i].code;
    return "en-US";
}
int gog_registry_stamp(uint32_t id,char out[17]){int n=snprintf(out,17,"gog%u",(unsigned)(id&0x0fffffffu));return n>0&&n<17?0:-1;}
int gog_registry_fragment(const GogInstallInfo *i,const char *game_win,int64_t now,char *out,size_t cap){
    if(!i||!game_win||!out||cap<64||!i->product||!i->launch_exe[0]){errno=EINVAL;return -1;}
    char exe_rel[GOG_INFO_PATH],wd_rel[GOG_INFO_PATH],exe[1400],wd[1400],cmd[1800],num[32];
    if(win_rel(i->launch_exe,exe_rel,sizeof(exe_rel))||win_rel(i->working_dir,wd_rel,sizeof(wd_rel))){errno=EINVAL;return -1;}
    if(snprintf(exe,sizeof(exe),"%s\\%s",game_win,exe_rel)>=(int)sizeof(exe)||snprintf(wd,sizeof(wd),"%s%s%s",game_win,wd_rel[0]?"\\":"",wd_rel)>=(int)sizeof(wd)||
       snprintf(cmd,sizeof(cmd),"\"%s\"%s%s",exe,i->arguments[0]?" ":"",i->arguments)>=(int)sizeof(cmd)){errno=ENAMETOOLONG;return -1;}
    /* The installed depot's spelling: "pl-PL", "pl" or "Polish" (gog_meta_select); exact code first, then the primary subtag. */
    const char *lang="English";size_t pl=strcspn(i->language,"-_");
    for(size_t k=0;k<sizeof(LANG)/sizeof(LANG[0]);++k)if(!strcasecmp(i->language,LANG[k].code)||!strcasecmp(i->language,LANG[k].steam)){lang=LANG[k].name;goto named;}
    for(size_t k=0;pl&&k<sizeof(LANG)/sizeof(LANG[0]);++k)if(strcspn(LANG[k].code,"-")==pl&&!strncasecmp(i->language,LANG[k].code,pl)){lang=LANG[k].name;break;}
named:
    for(const unsigned char *p=(const unsigned char *)lang;*p;++p)if(*p>126){lang="English";break;}   /* Wine text stays ASCII here */
    snprintf(num,sizeof(num),"%" PRIu64,i->product);
    Buf b={out,cap,0,0};out[0]=0;put(&b,"WINE REGISTRY Version 2\n;; GOG Galaxy keys of one game (PS5 PC Game Launcher, GOG_DESIGN 4.4)\n\n");
    static const char *const keys[2]={"Software\\\\GOG.com\\\\Games\\\\","Software\\\\Wow6432Node\\\\GOG.com\\\\Games\\\\"};
    for(int k=0;k<2;++k){char head[128];snprintf(head,sizeof(head),"%s%s] %" PRId64 "\n",keys[k],num,now>0?now:0);put(&b,"[");put(&b,head);
        put_value(&b,"buildId",i->build_id);put_value(&b,"exe",exe);put_value(&b,"gameID",num);put_value(&b,"gameName",i->install_dir[0]?i->install_dir:num);
        put_value(&b,"lang_code",i->language[0]?i->language:"en-US");put_value(&b,"language",lang);put_value(&b,"launchCommand",cmd);
        put_value(&b,"path",game_win);put_value(&b,"productID",num);put_value(&b,"ver",i->version_name);put_value(&b,"workingDir",wd);put(&b,"\n");}
    if(b.bad){wipe(out,cap);out[0]=0;errno=EINVAL;return -1;}return (int)b.n;
}
