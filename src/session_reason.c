/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Reason of a finished game session from the prospero-win session log | Przyczyna zakończenia sesji gry z dziennika sesji prospero-win
 * Reason of a finished game session from the prospero-win session log (docs/SESSION_REASON.md). */
#include "session_reason.h"
#include "app_paths.h"
#include "game_id.h"
#include "memory_budget.h"
#include "runtime_launch.h"
#include "runtime_prospero.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NAME SESSION_REASON_NAME
#define PATH APP_PATHS_MAX
#define MAGIC "ps5pcgl-last/1"

static const char *const tokens[SESSION_REASON_COUNT]={"none","missing-dll","missing-mfc","wrong-arch","installer","opengl",
    "crash-at","crash","no-frame","start-failed","close-timeout","no-log","unknown","guard-memory","guard-no-frame","sud-refused"};
const char *session_reason_token(int code){return code>=0&&code<SESSION_REASON_COUNT?tokens[code]:"";}

/* ---- small text helpers (bounded, no NUL needed) ---- */
static int lower(int c){return c>='A'&&c<='Z'?c-'A'+'a':c;}
static const char *find(const char *s,size_t n,const char *w)
{
    size_t k=strlen(w);
    for(size_t i=0;i+k<=n;++i) if(!memcmp(s+i,w,k)) return s+i;
    return NULL;
}
static const char *ifind(const char *s,size_t n,const char *w)
{
    size_t k=strlen(w);
    for(size_t i=0;i+k<=n;++i){size_t j=0;while(j<k&&lower((unsigned char)s[i+j])==w[j])++j;if(j==k)return s+i;}
    return NULL;
}
static int istarts(const char *s,const char *w){size_t k=strlen(w);for(size_t i=0;i<k;++i)if(lower((unsigned char)s[i])!=w[i])return 0;return 1;}
static int name_char(int c){return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-'||c=='+'||c=='~'||c=='('||c==')'||c==' ';}
/* Base name of s[0..n) (after the last '\' or '/'), sanitized into out (other bytes -> '_'), trailing spaces cut. */
static void base_name(const char *s,size_t n,char out[NAME])
{
    size_t b=0;for(size_t i=0;i<n;++i) if(s[i]=='\\'||s[i]=='/') b=i+1;
    size_t k=0;for(size_t i=b;i<n&&k<NAME-1;++i) out[k++]=name_char((unsigned char)s[i])?s[i]:'_';
    while(k&&out[k-1]==' ')--k;
    out[k]=0;
}
static int hex_of(const char *s,size_t n,uint64_t *out)
{
    size_t i=0;uint64_t v=0;
    if(n>=2&&s[0]=='0'&&(s[1]=='x'||s[1]=='X')) i=2;
    size_t start=i;
    for(;i<n&&i-start<16;++i){int c=lower((unsigned char)s[i]),d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;if(d<0)break;v=v<<4|(uint64_t)d;}
    if(i==start||(i<n&&((s[i]>='0'&&s[i]<='9')||(lower((unsigned char)s[i])>='a'&&lower((unsigned char)s[i])<='f')))) return -1;
    *out=v;return 0;
}
static size_t token_len(const char *s,size_t n){size_t k=0;while(k<n&&s[k]!=' '&&s[k]!='\t')++k;return k;}

uint16_t session_reason_mfc_year(const char *name)
{
    if(!name||!istarts(name,"mfc")) return 0;
    const char *p=name+3;if(lower((unsigned char)*p)=='m')++p;   /* mfcm<NN>: the managed MFC of the same release */
    unsigned v=0,k=0;while(p[k]>='0'&&p[k]<='9'&&k<4){v=v*10+(unsigned)(p[k]-'0');++k;}
    if(!k) return 0;
    for(p+=k;*p&&*p!='.';++p) if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z'))) return 0;   /* u, d, ud, enu, deu ... */
    if(*p&&!istarts(p,".dll")) return 0;
    switch(v){case 40:case 42:return 1998;case 70:return 2002;case 71:return 2003;case 80:return 2005;case 90:return 2008;
              case 100:return 2010;case 110:return 2012;case 120:return 2013;case 140:return 2015;default:return 0;}
}
/* An installer by its program (base name and whole path, both as logged). */
static int installer_name(const char *b,const char *path,size_t path_n)
{
    static const char *const starts[]={"vcredist","vc_redist","vcrun","dxsetup","dxwebsetup","directx","dotnetfx","dotnet-","ndp4","ndp3",
        "netfx","windowsdesktop-runtime","physx","oalinst","xnafx","ue3redist","ue4prereq","ueprereq","uerprereq","msiexec","setup",
        "install","redist","prereq"};
    if(!b[0]||istarts(b,"unins")||istarts(b,"winedbg")) return 0;
    for(size_t i=0;i<sizeof(starts)/sizeof(starts[0]);++i) if(istarts(b,starts[i])) return 1;
    size_t n=strlen(b);
    if(ifind(b,n,"redist")||ifind(b,n,"prereq")||ifind(b,n,"setup")||ifind(b,n,"installer")) return 1;
    return ifind(path,path_n,"_commonredist")||ifind(path,path_n,"\\redist\\")||ifind(path,path_n,"/redist/")?1:0;
}
/* "CreateProcessInternalW app <L"x"|(null)> cmdline L"..."": the program (app, else the first word of the command line). */
static int process_program(const char *m,size_t n,char base[NAME],const char **path,size_t *path_n)
{
    const char *a=find(m,n," app ");if(!a) return -1;
    a+=5;size_t rest=n-(size_t)(a-m);
    if(rest>=2&&a[0]=='L'&&a[1]=='"'){const char *s=a+2,*e=find(s,rest-2,"\"");if(!e)return -1;*path=s;*path_n=(size_t)(e-s);base_name(s,*path_n,base);return 0;}
    const char *c=find(a,rest,"cmdline L\"");if(!c) return -1;
    const char *s=c+10;size_t left=n-(size_t)(s-m),k=0;
    if(left>=2&&s[0]=='\\'&&s[1]=='"'){s+=2;left-=2;const char *e=find(s,left,"\\\"");k=e?(size_t)(e-s):0;}
    else while(k<left&&s[k]!=' '&&s[k]!='"')++k;
    if(!k) return -1;
    *path=s;*path_n=k;base_name(s,k,base);return 0;
}
static int opengl_failure(const char *line,size_t n)
{
    const char *m;
    if((m=find(line,n,"PW_WINE64 zink provider="))){size_t k=token_len(m+24,n-(size_t)(m+24-line));return !(k==2&&!memcmp(m+24,"ok",2));}
    if(find(line,n,"err:wgl:")) return !find(line,n,"internal_context_create");   /* that one is in every session */
    if(find(line,n,"err:opengl:")||find(line,n,"ZINK: failed")||find(line,n,"MESA: error")||find(line,n,"zink: failed")) return 1;
    if(find(line,n,"trace:")||find(line,n,"fixme:")||!ifind(line,n,"opengl")) return 0;
    return ifind(line,n,"fail")||ifind(line,n,"unable")||ifind(line,n,"could not")||ifind(line,n,"cannot")||ifind(line,n,"not supported")?1:0;
}

typedef struct {
    char missing[NAME],mfc[NAME],arch[NAME],installer[NAME],module[NAME];
    uint16_t mfc_year;
    int gl_used,gl_failed,have_addr,from_unhandled,sud_refused;
    uint64_t addr,base;size_t addr_line;
} Evidence;
/* Calls each(line, n, number, ctx) for every line of at most SESSION_REASON_LINE_MAX bytes (CR stripped). */
static void lines(const char *text,size_t size,void (*each)(const char *,size_t,size_t,void *),void *ctx)
{
    size_t number=0;
    for(size_t at=0;at<size;++number){
        size_t e=at;while(e<size&&text[e]!='\n')++e;
        const char *line=text+at;size_t n=e-at;at=e+1;
        if(n&&line[n-1]=='\r')--n;
        if(n<=SESSION_REASON_LINE_MAX) each(line,n,number,ctx);
    }
}
static void gather(const char *line,size_t n,size_t number,void *ctx)
{
    Evidence *v=ctx;const char *m;
    if((m=find(line,n,"import_dll Library "))){
        const char *s=m+19;size_t k=token_len(s,n-(size_t)(s-line));char name[NAME];base_name(s,k,name);
        if(!name[0]||!find(s,n-(size_t)(s-line),") not found")) return;
        uint16_t year=session_reason_mfc_year(name);
        if(year&&!v->mfc[0]){memcpy(v->mfc,name,NAME);v->mfc_year=year;}
        else if(!year&&!v->missing[0]) memcpy(v->missing,name,NAME);
    } else if((m=find(line,n,"import_dll Loading library "))){
        const char *s=m+27;size_t k=token_len(s,n-(size_t)(s-line));
        if(!v->arch[0]&&ifind(s,n-(size_t)(s-line),"(error c000007b)")) base_name(s,k,v->arch);
    } else if((m=find(line,n,"Bad EXE format for "))){
        const char *s=m+19;size_t k=n-(size_t)(s-line);while(k&&(s[k-1]=='.'||s[k-1]==' '||s[k-1]=='"'))--k;
        if(k&&s[0]=='"'){++s;--k;}
        if(!v->arch[0]) base_name(s,k,v->arch);
    } else if((m=find(line,n,"CreateProcessInternalW "))){
        char base[NAME];const char *path=NULL;size_t pn=0;
        if(!v->installer[0]&&!process_program(m,n-(size_t)(m-line),base,&path,&pn)&&installer_name(base,path,pn)) memcpy(v->installer,base,NAME);
    } else if((m=find(line,n,"wine: Unhandled "))){
        uint64_t a;const char *s=find(m,n-(size_t)(m-line),"at address ");
        if(s&&!v->from_unhandled){s+=11;if(!hex_of(s,token_len(s,n-(size_t)(s-line)),&a)){v->addr=a;v->have_addr=1;v->from_unhandled=1;v->addr_line=number;}}
    } else if((m=find(line,n,"PW_WINE64 fault signal="))){
        uint64_t a;const char *s=find(m,n-(size_t)(m-line)," rip=");
        if(s&&!v->have_addr){s+=5;if(!hex_of(s,token_len(s,n-(size_t)(s-line)),&a)&&a){v->addr=a;v->have_addr=1;v->addr_line=number;}}
    }
    if(find(line,n,"Loaded L\"")&&(ifind(line,n,"opengl32.dll")||ifind(line,n,"libgallium_wgl.dll"))) v->gl_used=1;
    if(find(line,n,"PW_WINE64 zink provider=")) v->gl_used=1;
    if(opengl_failure(line,n)) v->gl_failed=1;
    if(runtime_sud_refusal_line(line,n)) v->sud_refused=1;   /* 1.4.5: Wine 1290 closed the game (its own record only) */
}
/* "Loaded L"<path>" at <base>: builtin|native" before the crash line: the nearest base at or below the address. */
static void locate(const char *line,size_t n,size_t number,void *ctx)
{
    Evidence *v=ctx;const char *m=find(line,n,"Loaded L\"");
    if(number>v->addr_line||!m) return;
    const char *s=m+9,*e=find(s,n-(size_t)(s-line),"\" at ");if(!e) return;
    const char *h=e+5;size_t k=0,rest=n-(size_t)(h-line);while(k<rest&&h[k]!=':'&&h[k]!=' ')++k;
    uint64_t base;if(hex_of(h,k,&base)||!base||base>v->addr||v->addr-base>=SESSION_REASON_MODULE_SPAN) return;
    if(v->module[0]&&base<v->base) return;
    v->base=base;base_name(s,(size_t)(e-s),v->module);
}
void session_reason_from_outcome(int outcome,SessionReason *out)
{
    if(!out) return;
    memset(out,0,sizeof(*out));out->outcome=(uint8_t)(outcome>=0&&outcome<RUNTIME_OUTCOME_COUNT?outcome:RUNTIME_OUTCOME_UNKNOWN);
    switch(outcome){
    case RUNTIME_OUTCOME_CLEAN:out->code=SESSION_REASON_NONE;break;
    case RUNTIME_OUTCOME_CRASH:out->code=SESSION_REASON_CRASH;break;
    case RUNTIME_OUTCOME_NO_FRAME:out->code=SESSION_REASON_NO_FRAME;break;
    case RUNTIME_OUTCOME_CLOSE_TIMEOUT:out->code=SESSION_REASON_CLOSE_TIMEOUT;break;
    case RUNTIME_OUTCOME_START_FAILED:out->code=SESSION_REASON_START_FAILED;break;
    case RUNTIME_OUTCOME_NO_LOG:out->code=SESSION_REASON_NO_LOG;break;
    default:out->code=SESSION_REASON_UNKNOWN;break;
    }
}
int session_reason_classify(const char *text,size_t size,int outcome,int content,SessionReason *out)
{
    if(!out||(!text&&size)){errno=EINVAL;return -1;}
    session_reason_from_outcome(outcome,out);
    if(outcome==RUNTIME_OUTCOME_CLEAN||!size) return 0;
    Evidence *v=&(Evidence){0};
    lines(text,size,gather,v);
    if(v->have_addr) lines(text,size,locate,v);
    int crash_at=v->have_addr&&v->module[0];
    const char *name=NULL;int code=-1;
    if(v->sud_refused) code=SESSION_REASON_SUD_REFUSED;   /* the game was closed on purpose: nothing else of the log counts */
    else if(content&&crash_at) code=SESSION_REASON_CRASH_AT;
    else if(v->mfc[0]){code=SESSION_REASON_MISSING_MFC;name=v->mfc;out->vc_year=v->mfc_year;}
    else if(v->arch[0]){code=SESSION_REASON_WRONG_ARCH;name=v->arch;}
    else if(v->missing[0]){code=SESSION_REASON_MISSING_DLL;name=v->missing;}
    else if(v->installer[0]){code=SESSION_REASON_INSTALLER;name=v->installer;}
    else if(!content&&v->gl_used&&v->gl_failed) code=SESSION_REASON_OPENGL;
    else if(crash_at) code=SESSION_REASON_CRASH_AT;
    if(code==SESSION_REASON_CRASH_AT){name=v->module;out->offset=v->addr-v->base;}
    if(code>=0) out->code=(uint8_t)code;
    if(name) memcpy(out->name,name,NAME);
    return 0;
}
void session_reason_guard(SessionReason *r,int kind,uint32_t seconds)
{
    if(!r||(kind!=SESSION_GUARD_MEMORY&&kind!=SESSION_GUARD_NO_FRAME)) return;
    uint8_t outcome=r->outcome;uint64_t at=r->at;
    memset(r,0,sizeof(*r));r->outcome=outcome;r->at=at;
    r->code=kind==SESSION_GUARD_MEMORY?SESSION_REASON_GUARD_MEMORY:SESSION_REASON_GUARD_NO_FRAME;
    if(kind==SESSION_GUARD_NO_FRAME) r->seconds=seconds;
}
int session_reason_read_log(const char *logs_dir,unsigned index,int outcome,int content,SessionReason *out)
{
    char dir[PATH],path[PATH];
    if(!out){errno=EINVAL;return -1;}
    session_reason_from_outcome(outcome,out);
    if(logs_dir){if(strlen(logs_dir)>=sizeof(dir)){errno=ENAMETOOLONG;return -1;}strcpy(dir,logs_dir);}
    else if(app_paths_build(APP_PATH_PW_LOGS,0,NULL,dir,sizeof(dir))) return -1;
    if(snprintf(path,sizeof(path),"%s/session-%u.log",dir,index)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int fd=open(path,O_RDONLY|O_NOFOLLOW);
    if(fd<0) return -1;
    struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)){close(fd);errno=EINVAL;return -1;}
    size_t want=st.st_size>(off_t)SESSION_REASON_LOG_MAX?SESSION_REASON_LOG_MAX:(size_t)st.st_size,got=0;
    char *text=want?memory_alloc(want):NULL;
    if(want&&!text){close(fd);errno=ENOMEM;return -1;}
    while(got<want){ssize_t r=read(fd,text+got,want-got);if(r<0&&errno==EINTR)continue;if(r<=0)break;got+=(size_t)r;}
    close(fd);
    int rc=session_reason_classify(text,got,outcome,content,out);
    memory_free(text);
    return rc;
}

/* ---- private store ---- */
int session_reason_format(const SessionReason *r,char *out,size_t capacity)
{
    if(!r||!out||r->code>=SESSION_REASON_COUNT||r->outcome>=RUNTIME_OUTCOME_COUNT||memchr(r->name,0,NAME)==NULL){errno=EINVAL;return -1;}
    char name[NAME];size_t k=strlen(r->name);for(size_t i=0;i<=k;++i) name[i]=i<k&&!name_char((unsigned char)r->name[i])?'_':r->name[i];
    int n=snprintf(out,capacity,MAGIC "\ncode=%u\noutcome=%u\nat=%llu\nvc=%u\nseconds=%u\noffset=%llu\nname=%s\n",(unsigned)r->code,
                   (unsigned)r->outcome,(unsigned long long)r->at,(unsigned)r->vc_year,(unsigned)r->seconds,(unsigned long long)r->offset,name);
    if(n<0||(size_t)n>=capacity){errno=E2BIG;return -1;}
    return n;
}
static int dec_of(const char *s,size_t n,uint64_t max,uint64_t *out)
{
    uint64_t v=0;if(!n||n>20) return -1;
    for(size_t i=0;i<n;++i){if(s[i]<'0'||s[i]>'9'||v>(UINT64_MAX-9)/10)return -1;v=v*10+(uint64_t)(s[i]-'0');}
    if(v>max) return -1;
    *out=v;return 0;
}
int session_reason_parse(const char *text,size_t size,SessionReason *out)
{
    if(!text||!out){errno=EINVAL;return -1;}
    SessionReason r;memset(&r,0,sizeof(r));
    size_t m=strlen(MAGIC);int code=0;
    if(size<m+1||memcmp(text,MAGIC,m)||text[m]!='\n'){errno=EINVAL;return -1;}
    for(size_t at=m+1;at<size;){
        size_t e=at;while(e<size&&text[e]!='\n')++e;
        const char *l=text+at;size_t n=e-at;at=e+1;
        const char *eq=memchr(l,'=',n);if(!eq) continue;
        size_t kn=(size_t)(eq-l),vn=n-kn-1;const char *val=eq+1;uint64_t u=0;
#define KEY(k) (kn==sizeof(k)-1&&!memcmp(l,k,kn))
        if(KEY("code")){if(dec_of(val,vn,SESSION_REASON_COUNT-1,&u))goto bad;r.code=(uint8_t)u;code=1;}
        else if(KEY("outcome")){if(dec_of(val,vn,RUNTIME_OUTCOME_COUNT-1,&u))goto bad;r.outcome=(uint8_t)u;}
        else if(KEY("at")){if(dec_of(val,vn,UINT64_MAX,&u))goto bad;r.at=u;}
        else if(KEY("vc")){if(dec_of(val,vn,2100,&u))goto bad;r.vc_year=(uint16_t)u;}
        else if(KEY("seconds")){if(dec_of(val,vn,UINT32_MAX,&u))goto bad;r.seconds=(uint32_t)u;}
        else if(KEY("offset")){if(dec_of(val,vn,SESSION_REASON_MODULE_SPAN,&u))goto bad;r.offset=u;}
        else if(KEY("name")){if(vn>=NAME)goto bad;for(size_t i=0;i<vn;++i)if(!name_char((unsigned char)val[i]))goto bad;memcpy(r.name,val,vn);r.name[vn]=0;}
#undef KEY
    }
    if(!code) goto bad;
    *out=r;return 0;
bad:errno=EINVAL;return -1;
}
static int store_path(uint32_t appid,char path[PATH],int make)
{
    char dir[PATH],stem[32];
    if(game_id_stem(appid,stem,sizeof(stem))<0){errno=EINVAL;return -1;}
    if(app_paths_build(APP_PATH_LAUNCH,0,NULL,dir,sizeof(dir))) return -1;
    if(make&&app_paths_mkdirs(dir,0700)) return -1;
    if(snprintf(path,PATH,"%s/%s.last",dir,stem)>=PATH){errno=ENAMETOOLONG;return -1;}
    return 0;
}
int session_reason_store(uint32_t appid,const SessionReason *r)
{
    char path[PATH],text[SESSION_REASON_FILE_MAX];
    int n=session_reason_format(r,text,sizeof(text));
    if(n<0||store_path(appid,path,1)) return -1;
    return runtime_write_atomic(path,text,(size_t)n,0600)<0?-1:0;
}
int session_reason_load(uint32_t appid,SessionReason *out)
{
    char path[PATH],*text=NULL;size_t size=0;
    if(!out){errno=EINVAL;return -1;}
    memset(out,0,sizeof(*out));
    if(store_path(appid,path,0)) return -1;
    int rc=runtime_read_file(path,SESSION_REASON_FILE_MAX,&text,&size);
    if(rc) return rc;
    rc=session_reason_parse(text,size,out);
    int error=errno;memory_free(text);errno=error;
    return rc;
}

/* ---- 1.4.5 memory fix offer ---- */
static int has(const char *s,size_t n,const char *w){return find(s,n,w)!=NULL;}
int session_reason_memfix_line(const char *text,size_t size)
{
    for(size_t at=0;text&&at<size;){
        const char *nl=memchr(text+at,'\n',size-at);size_t end=nl?(size_t)(nl-text):size,n=end-at;
        const char *l=text+at;at=end+1;
        if(n>SESSION_MEMFIX_LINE) continue;
        if(has(l,n,"wine-ps5: a fixed reservation of ")&&has(l,n," lies beyond the title's address space ")&&
           has(l,n,"): status 0xc0000018")) return 1;
    }
    return 0;
}
int session_reason_memfix_log(const char *logs_dir,unsigned index)
{
    char dir[PATH],path[PATH];
    if(logs_dir){if(strlen(logs_dir)>=sizeof(dir)){errno=ENAMETOOLONG;return -1;}strcpy(dir,logs_dir);}
    else if(app_paths_build(APP_PATH_PW_LOGS,0,NULL,dir,sizeof(dir))) return -1;
    if(snprintf(path,sizeof(path),"%s/session-%u.log",dir,index)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int fd=open(path,O_RDONLY|O_NOFOLLOW);
    if(fd<0) return -1;
    struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<0){close(fd);errno=EINVAL;return -1;}
    uint64_t size=(uint64_t)st.st_size,from=size>SESSION_MEMFIX_TAIL?size-SESSION_MEMFIX_TAIL:0;
    size_t want=(size_t)(size-from),got=0;
    char *text=want?memory_alloc(want):NULL;
    if(want&&!text){close(fd);errno=ENOMEM;return -1;}
    while(got<want){ssize_t r=pread(fd,text+got,want-got,(off_t)(from+got));if(r<0&&errno==EINTR)continue;if(r<=0)break;got+=(size_t)r;}
    close(fd);
    size_t skip=0;
    if(from&&got){const char *nl=memchr(text,'\n',got);skip=nl?(size_t)(nl-text)+1:got;}   /* the line the tail cut */
    int found=session_reason_memfix_line(text+skip,got-skip);
    memory_free(text);
    return found;
}
int session_reason_memfix_window(uint64_t started,uint64_t ended){return started&&ended>=started&&ended-started<SESSION_MEMFIX_WINDOW_S;}
int session_reason_memfix_runtime(const char *version)
{
    if(!version||!version[0]) return 0;
    const char *n=NULL;int pcgl=0;
    if(!strncmp(version,"0.2.0-ps5pcgl.",14)){n=version+14;pcgl=1;}
    else if(!strncmp(version,"0.2.0-ps5steam.",15)) n=version+15;
    if(!n) return 1;
    uint64_t v=0;size_t k=0;while(n[k]>='0'&&n[k]<='9'&&k<6){v=v*10u+(uint64_t)(n[k]-'0');++k;}
    if(!k||n[k]) return 1;   /* another shape: a private build */
    return pcgl&&v>=SESSION_MEMFIX_RUNTIME;
}
static int memfix_path(uint32_t appid,char path[PATH],int make)
{
    char dir[PATH],stem[32];
    if(game_id_stem(appid,stem,sizeof(stem))<0){errno=EINVAL;return -1;}
    if(app_paths_build(APP_PATH_LAUNCH,0,NULL,dir,sizeof(dir))) return -1;
    if(make&&app_paths_mkdirs(dir,0700)) return -1;
    if(snprintf(path,PATH,"%s/%s.memfix",dir,stem)>=PATH){errno=ENAMETOOLONG;return -1;}
    return 0;
}
#define MEMFIX_MAGIC "ps5pcgl-memfix/1\n"
int session_reason_memfix_load(uint32_t appid,int *answer)
{
    char path[PATH],*text=NULL;size_t size=0;
    if(!answer){errno=EINVAL;return -1;}
    *answer=SESSION_MEMFIX_NONE;
    if(memfix_path(appid,path,0)) return -1;
    int rc=runtime_read_file(path,64,&text,&size);
    if(rc) return rc;
    static const char yes[]=MEMFIX_MAGIC "answer=yes\n",no[]=MEMFIX_MAGIC "answer=no\n";
    if(size==sizeof(yes)-1&&!memcmp(text,yes,size)) *answer=SESSION_MEMFIX_YES;
    else if(size==sizeof(no)-1&&!memcmp(text,no,size)) *answer=SESSION_MEMFIX_NO;
    memory_free(text);
    if(!*answer){errno=EINVAL;return -1;}
    return 0;
}
int session_reason_memfix_store(uint32_t appid,int answer)
{
    char path[PATH];
    if(answer!=SESSION_MEMFIX_YES&&answer!=SESSION_MEMFIX_NO){errno=EINVAL;return -1;}
    const char *text=answer==SESSION_MEMFIX_YES?MEMFIX_MAGIC "answer=yes\n":MEMFIX_MAGIC "answer=no\n";
    if(memfix_path(appid,path,1)) return -1;
    return runtime_write_atomic(path,text,strlen(text),0600)<0?-1:0;
}
int session_reason_memfix_forget(uint32_t appid)
{
    char path[PATH];
    if(memfix_path(appid,path,0)) return -1;
    if(unlink(path)&&errno!=ENOENT) return -1;
    return 0;
}
