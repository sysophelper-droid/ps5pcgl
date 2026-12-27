/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Local, allowlisted GitHub issue form URLs | Lokalne adresy formularzy GitHuba z dozwolonymi danymi */
#include "issue_report.h"
#include "app_version.h"
#include "game_id.h"
#include "game_profile.h"
#include "runtime_prospero.h"
#include "session_reason.h"
#include "session_state.h"
#include "storage_targets.h"
#include "ui_model.h"
#include <stdio.h>
#include <string.h>

typedef struct {char *out;size_t left;int full;} Query;

static int unreserved(unsigned char c)
{
    return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='.'||c=='_'||c=='~';
}
static void add(Query *q,const char *s,int encode)
{
    static const char hex[]="0123456789ABCDEF";
    if(q->full) return;
    for(;*s;++s){
        unsigned char c=(unsigned char)*s;int escape=encode&&!unreserved(c);
        size_t n=escape?3u:1u;
        if(q->left<=n){q->full=1;break;}
        if(escape){*q->out++='%';*q->out++=hex[c>>4];*q->out++=hex[c&15];}
        else *q->out++=(char)c;
        q->left-=n;
    }
    *q->out=0;
}
static void field(Query *q,const char *key,const char *value)
{
    add(q,"&",0);add(q,key,0);add(q,"=",0);add(q,value,1);
}

enum {REPORT_ENV_NO_FIXES=1,REPORT_ENV_VIRTUAL_LIMIT=2,REPORT_ENV_D3D_VULKAN=4,REPORT_ENV_D3D_2D=8,REPORT_ENV_D3D_GL=16};
IssueReportProfile issue_report_profile(const GameProfile *p)
{
    const GameRuntimeOptions *rt=&p->runtime;
    unsigned flags=0;
    for(unsigned i=0;i<rt->env_count&&i<GAME_PROFILE_ENV;++i){
        const char *entry=rt->env[i];
        /* Match complete known settings. Values or names that happen to pass the runtime's syntax checks can still be private. */
        if(!memcmp(entry,"PW_GAME_FIXES=0",sizeof("PW_GAME_FIXES=0"))) flags|=REPORT_ENV_NO_FIXES;
        if(!memcmp(entry,"PW_PS5_VIRTUAL_LIMIT=1",sizeof("PW_PS5_VIRTUAL_LIMIT=1"))) flags|=REPORT_ENV_VIRTUAL_LIMIT;
        if(!memcmp(entry,"WINE_D3D_CONFIG=renderer=vulkan",sizeof("WINE_D3D_CONFIG=renderer=vulkan"))||
           !memcmp(entry,"WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048",sizeof("WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048")))
            flags|=REPORT_ENV_D3D_VULKAN;
        if(!memcmp(entry,"WINE_D3D_CONFIG=renderer=no3d",sizeof("WINE_D3D_CONFIG=renderer=no3d"))) flags|=REPORT_ENV_D3D_2D;
        if(!memcmp(entry,"WINE_D3D_CONFIG=renderer=gl",sizeof("WINE_D3D_CONFIG=renderer=gl"))) flags|=REPORT_ENV_D3D_GL;
    }
    return (IssueReportProfile){.known=1,.width=rt->desktop_width,.height=rt->desktop_height,
        .graphics=p->graphics,.fps_limit=p->fps_limit,.overlay=p->overlay,.input=p->input_mode,.input_auto=!(p->overrides&GAME_OVERRIDE_INPUT),
        .refresh=p->refresh,.scaling=rt->scaling,.view=rt->view,.show_fps=rt->show_fps,.cpu=rt->cpu,.scheduling=rt->thread_scheduling,
        .shared_input=rt->shared_input,.fast_clock=rt->fast_clock,.env_count=rt->env_count,.env_flags=(uint8_t)flags,.custom_wine=p->wine_channels[0]!=0,
        .wine_debug=p->wine_debug,.ddraw=p->ddraw,.dxvk=p->dxvk,.d3dx=p->d3dx,.children=p->children,
        .steam_mode=p->steam_mode,.players=p->players,.audio=p->audio,.guard=p->guard,.no_frame=p->no_frame,
        .sud=p->sud,.cpu_cores=p->cpu_cores};
}

/* Titles are supplied by the catalog, with consent. Reject malformed UTF-8, controls, explicit path/URL/address
 * punctuation, and digit runs long enough to be an account ID. The UI also excludes local aliases and folder names. */
int issue_report_name_valid(const char *name)
{
    if(!name||!*name) return 0;
    size_t n=0;
    while(n<=ISSUE_REPORT_NAME_MAX&&name[n]) ++n;
    if(n>ISSUE_REPORT_NAME_MAX) return 0;
    const char *dot=strrchr(name,'.');
    static const char *const file_endings[]={".exe",".bat",".cmd",".msi",".dll",".log",".txt",".zip",".ini"};
    if(dot) for(size_t j=0;j<sizeof(file_endings)/sizeof(file_endings[0]);++j){
        const char *s=dot,*ending=file_endings[j];
        while(*ending&&(*s==*ending||(*s>='A'&&*s<='Z'&&*s+32==*ending))){++s;++ending;}
        if(!*s&&!*ending) return 0;
    }
    const unsigned char *p=(const unsigned char *)name;
    unsigned digits=0,groups=0,colon=0;
    for(size_t i=0;i<n;){
        unsigned c=p[i++],more=0,min=0;
        if(c>=0xc2&&c<=0xdf){c&=31;more=1;min=0x80;}
        else if(c>=0xe0&&c<=0xef){c&=15;more=2;min=0x800;}
        else if(c>=0xf0&&c<=0xf4){c&=7;more=3;min=0x10000;}
        else if(c>=0x80) return 0;
        if(more>n-i) return 0;
        for(unsigned j=0;j<more;++j){if((p[i]&0xc0)!=0x80) return 0;c=(c<<6)|(p[i++]&63);}
        if(c<min||c<32||(c>=127&&c<=159)||(c>=0xd800&&c<=0xdfff)||c>0x10ffff||
           c=='/'||c=='\\'||c=='@'||c==0x2028||c==0x2029) return 0;
        if(c>='0'&&c<='9'){if(++digits>=17 || (groups>=3&&digits==1)) return 0;}
        else {groups=c=='.'&&digits?groups+1:0;digits=0;}
        if(c==':'&&++colon>=2) return 0;   /* includes addresses with IPv6 compression */
    }
    return 1;
}

#define CHOICE(value, ...) choice(value,(const char *const[]){__VA_ARGS__},sizeof((const char *const[]){__VA_ARGS__})/sizeof(char *))
/* ASCII labels are part of the public, English GitHub form contract. */
static const char *choice(unsigned value,const char *const words[],size_t count){return value<count?words[value]:"\xe2\x80\x94";}
static int profile_text(const IssueReportProfile *p,char *out,size_t cap)
{
    char display[16]="\xe2\x80\x94";
    if(p->width>=320&&p->width<=3840&&p->height>=200&&p->height<=2160)
        snprintf(display,sizeof(display),"%ux%u",(unsigned)p->width,(unsigned)p->height);
    else if(!p->width&&!p->height) memcpy(display,"Default",sizeof("Default"));
    int n=snprintf(out,cap,
        "Graphics: %s\nFPS cap: %s\nOverlay: %s\nInput: %s\nResolution: %s\nRefresh: %s\n"
        "Scaling: %s\nDisplay mode: %s\nFPS counter: %s\nCPU: %s\nThread scheduling: %s\nShared input: %s\nFast clock: %s\n"
        "Environment overrides: %u\nWine log: %s\nDirectDraw: %s\nDXVK: %s\nNative D3DX: %s\nChild processes: %s\n"
        "Steam emulation: %s\nPlayers: %u\nAudio: %s\nMemory guard: %s\nNo frame timeout: %s%s%s%s%s%s%s%s",
        CHOICE(p->graphics,"Auto","DXVK","OpenGL","GDI","D3D12","WineD3D Vulkan","2D"),
        CHOICE(p->fps_limit,"Global","Off","30","40","60"),CHOICE(p->overlay,"Auto","On","Off"),
        p->input_auto?"Auto":CHOICE(p->input,"XInput","DualSense","Keyboard and mouse","Mixed","PlayStation"),
        display,CHOICE(p->refresh,"Default","120 Hz","60 Hz"),CHOICE(p->scaling,"Fit","Integer","Stretch"),CHOICE(p->view,"Window","Desktop"),
        CHOICE(p->show_fps,"Off","On","Extended"),CHOICE(p->cpu,"Auto","Native","Translator"),
        CHOICE(p->scheduling,"Off","On"),CHOICE(p->shared_input,"Off","On"),CHOICE(p->fast_clock,"Off","On"),
        p->env_count<=GAME_PROFILE_ENV?(unsigned)p->env_count:0u,
        p->custom_wine?"Custom channels":CHOICE(p->wine_debug,"Off","Basic","Verbose"),
        CHOICE(p->ddraw,"Default","Wine"),p->dxvk==GAME_DXVK_3?"3.1.1":"Default",CHOICE(p->d3dx,"Auto","On","Off"),
        CHOICE(p->children,"Off","On"),CHOICE(p->steam_mode,"Auto","Steam API","Steam client"),
        p->players>=2&&p->players<=GAME_PLAYERS_MAX?(unsigned)p->players:1u,CHOICE(p->audio,"Stereo","5.1","7.1"),
        CHOICE(p->guard,"On","Off"),CHOICE(p->no_frame,"Default","60 s","600 s","Off"),
        p->env_flags&REPORT_ENV_NO_FIXES?"\nGame fixes: Off":"",
        p->env_flags&REPORT_ENV_VIRTUAL_LIMIT?"\nVirtual memory limit: On":"",
        p->env_flags&REPORT_ENV_D3D_VULKAN?"\nWineD3D env renderer: Vulkan":"",
        p->env_flags&REPORT_ENV_D3D_2D?"\nWineD3D env renderer: 2D":"",
        p->env_flags&REPORT_ENV_D3D_GL?"\nWineD3D env renderer: OpenGL":"",
        p->sud==GAME_SUD_ON?"\nDenuvo direct system calls: On":"",   /* 1.4.5 */
        p->cpu_cores==GAME_CPU_CORES_4?"\nCPU cores: 4":p->cpu_cores==GAME_CPU_CORES_6?"\nCPU cores: 6":p->cpu_cores==GAME_CPU_CORES_8?"\nCPU cores: 8":"");
    return n>=0&&(size_t)n<cap;
}
#undef CHOICE
static const char *location(uint32_t target)
{
    if(target==STORAGE_ID_INTERNAL) return "Internal storage";
    if(target==STORAGE_ID_EXT(STORAGE_EXT_SLOT_M2)) return "M.2";
    if((target>=STORAGE_ID_USB(0)&&target<STORAGE_ID_USB(STORAGE_USB_SLOTS))||
       target==STORAGE_ID_EXT(STORAGE_EXT_SLOT_EXTENDED)) return "USB";
    return NULL;
}
static const char *store(unsigned provider)
{
    switch(provider){
    case PROVIDER_STEAM:return "Steam";
    case PROVIDER_EPIC:return "Epic Games Store";
    case PROVIDER_GOG:return "GOG";
    case PROVIDER_LOCAL:return "Local";
    default:return NULL;
    }
}
static const char *runtime_version(const IssueReport *report)
{
    if(report->private_runtime) return PS5PCGL_PRIVATE_RUNTIME_VERSION;
    const char *version=report->runtime_version;
    if(version){
        const char *part=NULL;
        if(!strncmp(version,"0.2.0-ps5steam.",15)) part=version+15;
        else if(!strncmp(version,"0.2.0-ps5pcgl.",14)) part=version+14;
        if(part){
            size_t n=0;while(n<4&&part[n]>='0'&&part[n]<='9') ++n;
            if(n&&n<=3&&!part[n]) return version;
        }
    }
    return "\xe2\x80\x94";
}
static int access_failure(const IssueReport *r)
{
    return r->lapy_stage>=200&&r->lapy_stage<=203&&r->lapy_errno>0&&r->lapy_errno<=255;
}
static void code_field(Query *q,const IssueReport *r)
{
    const IssueReportCodes *codes=&r->codes;
    unsigned stage=codes->stage<UI_LAUNCH_STAGE_COUNT?codes->stage:0;
    unsigned error=codes->error<UI_LAUNCH_E_COUNT?codes->error:0;
    unsigned outcome=codes->outcome<UI_OUTCOME_COUNT?codes->outcome:0;
    unsigned reason=codes->session_reason<SESSION_REASON_COUNT?codes->session_reason:0;
    unsigned online=so_stage_code(codes->online_stage);
    if(!(stage||error||outcome||reason||online||access_failure(r))) return;
    char value[96]="";size_t used=0;
    if(stage) used+=(size_t)snprintf(value+used,sizeof(value)-used,"stage=%u ",stage);
    if(error) used+=(size_t)snprintf(value+used,sizeof(value)-used,"error=%u ",error);
    if(outcome) used+=(size_t)snprintf(value+used,sizeof(value)-used,"outcome=%u ",outcome);
    if(reason) used+=(size_t)snprintf(value+used,sizeof(value)-used,"session=%u ",reason);
    if(online) used+=(size_t)snprintf(value+used,sizeof(value)-used,"online=%u ",online);
    if(access_failure(r)) used+=(size_t)snprintf(value+used,sizeof(value)-used,"lapy=%u errno=%d ",r->lapy_stage,r->lapy_errno);
    value[used-1]=0;field(q,"codes",value);
}
static int bcd(unsigned v){return (v>>4)<10u&&(v&15u)<10u?(int)((v>>4)*10u+(v&15u)):-1;}
int issue_report_firmware_text(uint32_t firmware,char out[8])
{
    if(!out) return -1;
    out[0]=0;int major=bcd(firmware>>24),minor=bcd((firmware>>16)&0xffu);
    if(major<1||minor<0) return -1;
    snprintf(out,8,"%d.%02d",major,minor);return 0;
}
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#include <sys/types.h>
#include <sys/sysctl.h>
/* The word ps5-payload-sdk's kernel_get_fw_version() returns (its crt is not linked into the app): libkernel's
 * "kern.sdk_version" (13.60 on FW 13.60, docs/research/PROSPERO_WIN_INTEGRATION.md); refused or odd size -> 0 (unknown). */
static uint32_t system_sdk_version(void){uint32_t v=0;size_t n=sizeof(v);return sysctlbyname("kern.sdk_version",&v,&n,NULL,0)||n!=sizeof(v)?0u:v;}
uint32_t issue_report_system_firmware(void)
{
    static uint32_t firmware;static int asked;
    if(!asked){asked=1;char text[8];uint32_t v=system_sdk_version();firmware=issue_report_firmware_text(v,text)?0u:v;}
    return firmware;
}
#else
uint32_t issue_report_system_firmware(void){return 0;}
#endif
int issue_report_url(const IssueReport *report,char *url,size_t capacity)
{
    if(!url||!capacity) return -1;
    url[0]=0;
    if(!report||report->mode<ISSUE_REPORT_PROBLEM||report->mode>ISSUE_REPORT_BUG) return -1;
    if(capacity>QR_ISSUE_MAX+1u) capacity=QR_ISSUE_MAX+1u;
    int bug=report->mode==ISSUE_REPORT_BUG,works=report->mode==ISSUE_REPORT_WORKS;
    const char *game=!bug&&report->include_name&&issue_report_name_valid(report->name)?report->name:NULL;
    const char *title=bug?"[Bug] Launcher problem":works?"[Game] Works":"[Game] Game problem";
    const char *source=bug?NULL:store(report->provider),*place=bug?NULL:location(report->target);
    const char *model=report->console_model==SESSION_STATE_MODEL_PS5?"PS5":report->console_model==SESSION_STATE_MODEL_PRO?"PS5 Pro":NULL;
    /* 1.4.5: "PS5 Pro, 13.60"; an unknown firmware leaves the model alone, an unknown model the firmware alone (never guessed). */
    char firmware[8],both[32];const char *console=model;
    if(!issue_report_firmware_text(report->firmware,firmware)){
        if(model){snprintf(both,sizeof(both),"%s, %s",model,firmware);console=both;}else{memcpy(both,firmware,sizeof(firmware));console=both;}
    }
    int has_profile=!bug&&report->profile.known;
    char profile[768];int profile_ok=has_profile&&profile_text(&report->profile,profile,sizeof(profile));
    /* Use the generic title first, then replace the profile with a marker, and finally omit the console model.
     * The bounded game field, location and codes stay in every attempt. */
    for(unsigned attempt=game?0u:1u;attempt<4;++attempt){
        Query q={url,capacity,0};int omitted=has_profile&&(!profile_ok||attempt>=2);
        add(&q,QR_ISSUE_BASE,0);add(&q,bug?"bug_report.yml":"game_report.yml",0);
        field(&q,"title",title);
        if(attempt==0){add(&q," - ",1);add(&q,game,1);}
        field(&q,"app-version",PS5PCGL_VERSION " (" PS5PCGL_BUILD_ID ")");
        field(&q,"runtime-version",runtime_version(report));
        if(console&&attempt<3) field(&q,"console",console);
        else if(access_failure(report)&&firmware[0]) field(&q,"console",firmware);
        if(!bug){
            field(&q,"game",game?game:"");
            field(&q,"result",works?"Works":"Works with problems");
            if(source) field(&q,"store",source);
            if(place) field(&q,"location",place);
            if(omitted) field(&q,"profile","profile omitted \xe2\x80\x94 add it by hand");
            else if(profile_ok) field(&q,"profile",profile);
        }
        code_field(&q,report);
        if(!q.full) return (omitted?ISSUE_REPORT_PROFILE_OMITTED:0)|(game?ISSUE_REPORT_NAME_INCLUDED:0);
    }
    url[0]=0;return -1;
}
