/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(pe): libcef.dll proxy: CEF exports forwarded, in-process Chromium switches (x86, x64) | Pośrednik libcef.dll: eksporty CEF przekazane, przełączniki Chromium w jednym procesie (x86, x64)
 * CEF switches proxy (libcef.dll, x86 and x64; docs/research/PEERS_2026-11-16.md C39 P0). A PS5 title cannot start the helper
 * processes Chromium wants (--type=gpu-process|network|renderer|utility), and a CEF app that compiles its settings in
 * (command_line_args_disabled, Antstream Arcade) never sees switches given on the program's command line. The app renames the
 * game's libcef.dll to libcef_pcgl_real.dll and writes this DLL as libcef.dll; at that moment it also gives it a new export
 * table (src/cef_proxy.c): every export of the real library forwarded to it ("libcef_pcgl_real.<name>"), except
 * cef_initialize and cef_execute_process, which stay these two functions. They hand the game's cef_app_t to the real library
 * with its on_before_command_line_processing wrapped (or our own cef_app_t when the game passed none): after the game's own
 * callback the command line gets --single-process (not from Chromium 138 on: it crashes there - --renderer-process-limit=1
 * instead), --in-process-gpu, --no-sandbox, --disable-gpu-sandbox, --disable-gpu, --disable-gpu-compositing, NetworkService
 * in the browser process (enable-features), the audio service in it too (disable-features=AudioServiceOutOfProcess); the
 * sandbox information is never passed on. With helper processes (PW_CHILDREN=1 in the environment, C39) Chromium keeps its
 * processes: no --single-process, a soft renderer limit with PW_CEF_BUDGET=1, the GPU in the game's process all the same (a helper has no display
 * and no Vulkan: ANGLE's Direct3D 11 there crashed in DXVK, Antstream Arcade on runtime .30), and Chromium's own log to the
 * debugger only (--log-file=NUL, app 1.2.7). Rules and layouts: cef_rule.h. Logs one constant code per event on stderr
 * ("ps5pcgl-cef: <code>", CEF_LOG_*), nothing of the game. No CRT; imports kernel32 only.
 * Built by scripts/pe_helpers_build.py into src/cef_proxy_data.h (x86 and x64). */
#include <stddef.h>
#include "cef_rule.h"

typedef __WCHAR_TYPE__ wchar;
#define WINAPI __stdcall
#define CEF_CALLBACK __stdcall     /* CEF's callbacks are __stdcall on Windows (ignored on x64) */
__declspec(dllimport) void *WINAPI GetModuleHandleW(const wchar *name);
__declspec(dllimport) void *WINAPI LoadLibraryW(const wchar *name);
__declspec(dllimport) void *WINAPI GetProcAddress(void *module,const char *name);
__declspec(dllimport) unsigned long WINAPI GetModuleFileNameW(void *module,wchar *out,unsigned long size);
__declspec(dllimport) void *WINAPI GetStdHandle(unsigned long which);
__declspec(dllimport) int WINAPI WriteFile(void *file,const void *data,unsigned long size,unsigned long *done,void *overlapped);
__declspec(dllimport) unsigned long WINAPI GetEnvironmentVariableW(const wchar *name,wchar *out,unsigned long size);
__declspec(dllimport) wchar *WINAPI GetCommandLineW(void);
typedef struct {
    unsigned architecture,page_size;
    void *minimum,*maximum;
    size_t mask;
    unsigned count,processor,granularity;
    unsigned short level,revision;
} SystemInfo;
__declspec(dllimport) void WINAPI GetSystemInfo(SystemInfo *);

#define REAL_NAME L"libcef_pcgl_real.dll"   /* = CEF_PROXY_REAL_NAME of src/cef_proxy.h */
/* Marks the file as ours (the app replaces or restores only a libcef.dll that carries it). */
__declspec(dllexport) const char PS5PCGL_CEF_PROXY[]="ps5pcgl-cef/1";
/* Log codes (stderr "ps5pcgl-cef: N", once each). */
enum {CEF_LOG_SINGLE=1,CEF_LOG_MULTI=2,CEF_LOG_NO_REAL=3,CEF_LOG_APP_LAYOUT=4,CEF_LOG_CMD_LAYOUT=5,CEF_LOG_NO_APP=6,CEF_LOG_OWN_APP=7,
      CEF_LOG_APPS_FULL=8,CEF_LOG_FEATURES_LONG=9,CEF_LOG_CHILDREN=10,CEF_LOG_BOUNDED=11,
      CEF_LOG_RENDERER=12,CEF_LOG_NO_HANDLER=13};

typedef struct {const wchar *str;size_t length;void (*dtor)(wchar *);} CefString;   /* cef_string_utf16_t */
typedef int (*InitializeFn)(const void *args,const void *settings,void *app,void *sandbox);
typedef int (*ExecuteFn)(const void *args,void *app,void *sandbox);
typedef int (*VersionFn)(int entry);
typedef void (*FreeFn)(CefString *s);
typedef void (CEF_CALLBACK *CommandLineFn)(void *self,const CefString *process_type,void *command_line);
typedef int (CEF_CALLBACK *HasSwitchFn)(void *self,const CefString *name);
typedef CefString *(CEF_CALLBACK *GetValueFn)(void *self,const CefString *name);
typedef void (CEF_CALLBACK *AppendFn)(void *self,const CefString *name);
typedef void (CEF_CALLBACK *AppendValueFn)(void *self,const CefString *name,const CefString *value);
typedef void (CEF_CALLBACK *AddRefFn)(void *self);   /* cef_base(_ref_counted)_t: size, add_ref, release, ... in every CEF */
typedef int (CEF_CALLBACK *ReleaseFn)(void *self);

static void *self_module,*real_module;
static unsigned logged,chrome,chrome_known;

static void say(unsigned code)
{
    if(code>=32u||(logged&(1u<<code))) return;
    logged|=1u<<code;
    char line[]="ps5pcgl-cef: 00\n";line[13]=(char)('0'+code/10u);line[14]=(char)('0'+code%10u);
    void *err=GetStdHandle((unsigned long)-12);unsigned long done=0;   /* STD_ERROR_HANDLE */
    if(err&&err!=(void *)(ptrdiff_t)-1) (void)WriteFile(err,line,sizeof(line)-1u,&done,NULL);
}
/* The real library: already loaded through the forwarded imports; else beside this file; else by name. */
static void *real(void)
{
    if(real_module) return real_module;
    if((real_module=GetModuleHandleW(REAL_NAME))) return real_module;
    wchar path[1024];unsigned long n=self_module?GetModuleFileNameW(self_module,path,1024u):0u;
    static const wchar name[]=REAL_NAME;
    if(n&&n<1024u) {
        unsigned long cut=n;while(cut&&path[cut-1u]!=L'\\'&&path[cut-1u]!=L'/') --cut;
        if(cut&&cut+sizeof(name)/sizeof(*name)<=1024u){for(unsigned long i=0;i<sizeof(name)/sizeof(*name);++i)path[cut+i]=name[i];real_module=LoadLibraryW(path);}
    }
    if(!real_module) real_module=LoadLibraryW(REAL_NAME);
    if(!real_module) say(CEF_LOG_NO_REAL);
    return real_module;
}
static void *real_proc(const char *name){void *m=real();return m?GetProcAddress(m,name):NULL;}
static unsigned chrome_major(void)
{
    if(!chrome_known) {
        VersionFn v=(VersionFn)real_proc("cef_version_info");
        chrome=v?cef_rule_chrome_major(v(0),v(0)==3?v(2):0):0u;chrome_known=1;
    }
    return chrome;
}
static size_t wlen(const wchar *s){size_t n=0;while(s[n])++n;return n;}
static CefString str(const wchar *s){CefString c={s,wlen(s),NULL};return c;}
/* name=<value of the game>,<the items of add it lacks> (add alone when the game set none; untouched when it has them all). */
static void merge_list(void **cmd,unsigned base,void *self,const wchar *name,const wchar *add)
{
    GetValueFn get=(GetValueFn)cmd[cef_rule_cmd_slot(base,CEF_RULE_CMD_GET_SWITCH_VALUE)];
    AppendValueFn put=(AppendValueFn)cmd[cef_rule_cmd_slot(base,CEF_RULE_CMD_APPEND_SWITCH_WITH_VALUE)];
    if(!put) return;
    CefString n=str(name),*cur=get?get(self,&n):NULL;
    wchar buf[1024];size_t len=0,cap=sizeof(buf)/sizeof(*buf)-1u,an=wlen(add);int changed=0,full=0;
    if(cur&&cur->str&&cur->length) {
        if(cur->length>=cap) full=1;
        else for(size_t i=0;i<cur->length;++i) buf[len++]=cur->str[i];
    }
    if(cur){FreeFn f=(FreeFn)real_proc("cef_string_userfree_utf16_free");if(f)f(cur);}
    if(full){say(CEF_LOG_FEATURES_LONG);return;}
    size_t had=len;
    for(size_t at=0;at<an;) {
        size_t end=at;while(end<an&&add[end]!=L',')++end;
        int found=0;   /* the item already in the list, as a whole item? */
        for(size_t p=0;p<had&&!found;) {
            size_t q=p;while(q<had&&buf[q]!=L',')++q;
            if(q-p==end-at){size_t i=0;while(i<q-p&&buf[p+i]==add[at+i])++i;found=i==q-p;}
            p=q+1u;
        }
        if(!found) {
            if(len+1u+(end-at)>cap){say(CEF_LOG_FEATURES_LONG);return;}
            if(len) buf[len++]=L',';
            for(size_t i=at;i<end;++i) buf[len++]=add[i];
            changed=1;
        }
        at=end+1u;
    }
    if(!changed) return;
    buf[len]=0;
    CefString v={buf,len,NULL};put(self,&n,&v);   /* CEF copies both strings */
}
/* With helper processes Chromium's own log (C39 diagnostics): --enable-logging, --log-severity=info and --log-file=NUL
 * (app 1.2.7). Chromium writes every line to the debugger too, so the runtime's session log carries it through
 * OutputDebugString - masked there; never a file of its own: a page's console lines carried an Epic exchange code and user
 * name in 1.2.5/1.2.6's ps5pcgl-chromium.log. Chromium hands the switches to its child processes. */
static void chromium_log(void *self,AppendFn add,AppendValueFn put)
{
    {CefString s=str(L"enable-logging");add(self,&s);}
    {CefString s=str(L"log-severity"),v=str(L"info");put(self,&s,&v);}
    {CefString s=str(L"log-file"),v=str(L"NUL");put(self,&s,&v);}
}
/* The runtime's helper processes are on (the title's [debug] env PW_CHILDREN=1 reaches the game's environment). */
static int enabled(const wchar *name){wchar v[4];unsigned long n=GetEnvironmentVariableW(name,v,4);return n==1&&v[0]==L'1';}
/* CEF 150 can fail before the app callback. Inspect only the first type switch,
 * without copying the process command line. Reject a partial or quoted value.
 * The launcher's renderer uses the canonical --type=renderer form. */
enum {ROLE_BROWSER,ROLE_RENDERER,ROLE_OTHER,ROLE_UNKNOWN};
static unsigned process_role(const wchar *p)
{
    static const wchar prefix[]=L"--type=",renderer[]=L"--type=renderer";
    if(!p) return ROLE_UNKNOWN;
    unsigned args=0;
    for(unsigned i=0;i<32767;) {
        while(i<32767&&(p[i]==' '||p[i]=='\t'))++i;
        if(i==32767) break;
        if(!p[i]) return args?ROLE_BROWSER:ROLE_UNKNOWN;
        unsigned begin=i,quote=0,slashes=0;
        for(;i<32767&&p[i];++i) {
            if(!quote&&(p[i]==' '||p[i]=='\t'))break;
            if(p[i]=='"'&&!(slashes&1))quote=!quote;
            slashes=p[i]=='\\'?slashes+1:0;
        }
        if(i==32767||quote) break;
        if(!args++) continue;
        unsigned len=i-begin;
        if(len>=2&&p[begin]=='"'&&p[i-1]=='"'){++begin;len-=2;}
        if(len==2&&p[begin]=='-'&&p[begin+1]=='-') return ROLE_BROWSER;
        unsigned k=0;
        while(k<len&&prefix[k]&&p[begin+k]==prefix[k])++k;
        if(prefix[k]) continue;
        while(k<len&&renderer[k]&&p[begin+k]==renderer[k])++k;
        return k==len&&!renderer[k]?ROLE_RENDERER:ROLE_OTHER;
    }
    return ROLE_UNKNOWN;
}
/* stdout is separate from the .42 stderr reader which folds duplicate proxy
 * codes across processes. Only constant stages, role and numeric flags. */
static unsigned role=ROLE_UNKNOWN,reported;
static void stage(unsigned step,unsigned flags)
{
    if(step>8||(__atomic_fetch_or(&reported,1u<<step,__ATOMIC_RELAXED)&(1u<<step)))return;
    void *out=GetStdHandle((unsigned long)-11);
    if(!out||out==(void *)(ptrdiff_t)-1)return;
    char msg[]="pcgl-cef150=0:0:00\n";
    msg[12]=(char)('0'+role);msg[14]=(char)('0'+step);
    msg[16]="0123456789abcdef"[(flags>>4)&15];msg[17]="0123456789abcdef"[flags&15];
    unsigned long done;
    (void)WriteFile(out,msg,sizeof(msg)-1,&done,NULL);
}
/* Only the .42 title installs the fixed-code stderr reader and sets PS5PCGL_CEF_DIAG.
 * Use Wine's vectored dispatch before the renderer's unhandled-exception filter.
 * The first four breakpoints are observations only. Never expose a VA or a module name. */
typedef struct {unsigned code,flags;void *nested,*address;} ExceptionPrefix;
typedef struct {ExceptionPrefix *record;void *context;} ExceptionPointers;
typedef int (WINAPI *Handler)(ExceptionPointers *);
typedef void *(WINAPI *AddHandler)(unsigned,Handler);
typedef unsigned (WINAPI *RemoveHandler)(void *);
typedef const unsigned char *(WINAPI *NtHeader)(void *);
typedef struct {size_t base;unsigned size;} ImageRange;
static ImageRange images[5];
static RemoveHandler remove_handler;
static void *handler;
static unsigned breaks;
/* RtlImageNtHeader is used only before registration. In PE32 and PE32+ SizeOfImage
 * is a DWORD at optional-header offset 56, following the signature and COFF header. */
static ImageRange image_range(NtHeader header,void *base)
{
    const unsigned char *nt=base?header(base):NULL;
    unsigned size=0;
    if(nt&&(nt[20]>=60||nt[21])&&nt[24]==0x0b&&(nt[25]==1||nt[25]==2))
        for(unsigned i=0;i<4;i++) size|=(unsigned)nt[24+56+i]<<(8*i);
    return (ImageRange){(size_t)base,size};
}
static int WINAPI observe(ExceptionPointers *ep)
{
    if(ep->record->code!=0x80000003u||__atomic_fetch_add(&breaks,1u,__ATOMIC_RELAXED)>=4) return 0;
    void *err=GetStdHandle((unsigned long)-12);
    if(!err||err==(void *)(ptrdiff_t)-1) return 0;
    size_t pc=(size_t)ep->record->address;
    unsigned module=0,rva=0;
    for(unsigned i=0;i<5;++i) {
        size_t delta=pc-images[i].base;
        if(pc>=images[i].base&&delta<images[i].size){module=i+1;rva=(unsigned)delta;break;}
    }
    char line[]="pcgl-bp=0:00000000\n";
    line[8]=(char)('0'+module);
    for(unsigned i=0;i<8;i++) line[17-i]="0123456789abcdef"[(rva>>(4*i))&15u];
    unsigned long done;
    (void)WriteFile(err,line,sizeof(line)-1,&done,NULL);
    return 0;   /* EXCEPTION_CONTINUE_SEARCH */
}
static void watch_renderer(void)
{
    if(handler) return;
    void *nt=GetModuleHandleW(L"ntdll.dll");
    if(nt) {
        AddHandler install=(AddHandler)GetProcAddress(nt,"RtlAddVectoredExceptionHandler");
        remove_handler=(RemoveHandler)GetProcAddress(nt,"RtlRemoveVectoredExceptionHandler");
        NtHeader header=(NtHeader)GetProcAddress(nt,"RtlImageNtHeader");
        if(install&&remove_handler&&header) {
            images[0]=image_range(header,real_module);images[1]=image_range(header,nt);
            images[2]=image_range(header,GetModuleHandleW(L"kernelbase.dll"));
            images[3]=image_range(header,GetModuleHandleW(NULL));
            images[4]=image_range(header,GetModuleHandleW(L"kernel32.dll"));
            handler=install(1,observe);
        }
    }
    say(handler?CEF_LOG_RENDERER:CEF_LOG_NO_HANDLER);
}
static int renderer_type(const CefString *type)
{
    if(!type||!type->str||type->length!=8) return 0;
    for(unsigned i=0;i<8;i++) if(type->str[i]!=L"renderer"[i]) return 0;
    return 1;
}
/* Custom CEF builds can select UTF-8. Never interpret a narrow string as
 * UTF-16. Check only a drive prefix or the exact, known process type. */
typedef CefString *(CEF_CALLBACK *ProgramFn)(void *self);
static int narrow_api(void **cmd,unsigned base,void *self,const CefString *type)
{
    ProgramFn get=(ProgramFn)cmd[cef_rule_cmd_slot(base,CEF_RULE_CMD_GET_PROGRAM)];
    FreeFn free8=(FreeFn)real_proc("cef_string_userfree_utf8_free");
    FreeFn free16=(FreeFn)real_proc("cef_string_userfree_utf16_free");
    int narrow=0;
    if(get&&free8&&free16) {
        CefString *prog=get(self);
        if(prog&&prog->str&&prog->length>=3) {
            const unsigned char *p=(const unsigned char *)prog->str;
            narrow=(p[0]|32)>='a'&&(p[0]|32)<='z'&&p[1]==':'&&(p[2]=='\\'||p[2]=='/');
        }
        if(prog)(narrow?free8:free16)(prog);
    }
    if(type&&type->str&&type->length==8) {
        const unsigned char *p=(const unsigned char *)type->str;
        unsigned i=0;while(i<8&&p[i]=="renderer"[i])++i;
        if(i==8)narrow=1;
    }
    return narrow;
}
#define ASCII_CEF(s) (CefString){(const wchar *)(const void *)(s),sizeof(s)-1u,NULL}
static void narrow_services(void *self,AppendFn add,AppendValueFn put,HasSwitchFn has,int beam)
{
    CefString gpu=ASCII_CEF("in-process-gpu"),features=ASCII_CEF("enable-features");
    CefString network=ASCII_CEF("NetworkServiceInProcess2"),off=ASCII_CEF("disable-gpu"),soft=ASCII_CEF("disable-gpu-compositing");
    add(self,&gpu);add(self,&off);add(self,&soft);
    if(has&&!has(self,&features))put(self,&features,&network);
    /* Stage 6 describes the game's own switches before our defaults. */
    if(has) {
        CefString per=ASCII_CEF("process-per-site"),limit=ASCII_CEF("renderer-process-limit");
        unsigned existing=(has(self,&per)?1u:0u)|(has(self,&limit)?2u:0u);
        stage(6,existing);
        if(beam) {
            /* The main UI uses two renderers. Encourage reuse for the vehicle
             * display before Wine would have to refuse a third renderer.
             * This preserves site isolation and explicit game settings. */
            CefString two=ASCII_CEF("2"),tiles=ASCII_CEF("force-gpu-mem-available-mb"),mb=ASCII_CEF("32");
            /* Chromium 150's discardable shared-memory manager has a
             * separate budget from compositor tiles. Select its smaller
             * cache before opening the selector. Preserve either override. */
            CefString low=ASCII_CEF("enable-low-end-device-mode"),normal=ASCII_CEF("disable-low-end-device-mode");
            /* Repaint each damaged tile completely on the software UI.
             * Keep the tile budget and the game's own switches intact. */
            CefString repaint=ASCII_CEF("disable-partial-raster");
            unsigned existing_repaint=has(self,&repaint)?1u:0u;
            if(!existing_repaint)add(self,&repaint);
            stage(8,existing_repaint|(has(self,&repaint)?2u:0u));
            unsigned added=0;
            if(!(existing&2u)){put(self,&limit,&two);added|=1u;}
            if(!has(self,&tiles)){put(self,&tiles,&mb);added|=2u;}
            if(!has(self,&low)&&!has(self,&normal)){add(self,&low);added|=16u;}
            stage(7,added|(has(self,&limit)?4u:0u)|(has(self,&tiles)?8u:0u)|(has(self,&low)?32u:0u));
        }
    }
}
#undef ASCII_CEF
static void add_switches(void *self,const CefString *type)
{
    if(!self) return;
    unsigned major=chrome_major(),base=cef_rule_cmd_base(*(const size_t *)self,sizeof(void *),major);
    if(!base){say(CEF_LOG_CMD_LAYOUT);return;}
    void **cmd=(void **)self;unsigned rule=cef_rule_switches(major);const int children=enabled(L"PW_CHILDREN");
    const int bounded=children&&enabled(L"PW_CEF_BUDGET");
    const int beam=bounded&&enabled(L"PS5PCGL_CEF_DIAG");
    if(children) rule=bounded?CEF_RULE_RENDERER_LIMIT:0u;
    AppendFn add=(AppendFn)cmd[cef_rule_cmd_slot(base,CEF_RULE_CMD_APPEND_SWITCH)];
    AppendValueFn put=(AppendValueFn)cmd[cef_rule_cmd_slot(base,CEF_RULE_CMD_APPEND_SWITCH_WITH_VALUE)];
    if(!add||!put){say(CEF_LOG_CMD_LAYOUT);return;}
    if(bounded&&major==150u) {
        HasSwitchFn has=(HasSwitchFn)cmd[cef_rule_cmd_slot(base,CEF_RULE_CMD_HAS_SWITCH)];
        int narrow=narrow_api(cmd,base,self,type);
        stage(5,(narrow?1u:0u)|(type&&type->length==8?2u:0u));
        if(narrow) {
            if(role==ROLE_BROWSER)narrow_services(self,add,put,has,beam);
            say(CEF_LOG_BOUNDED);
            return;
        }
    }
    static const wchar *const always[]={L"in-process-gpu",L"no-sandbox",L"disable-gpu-sandbox",L"disable-gpu",L"disable-gpu-compositing"};
    if(rule&CEF_RULE_SINGLE_PROCESS){CefString s=str(L"single-process");add(self,&s);}
    for(unsigned i=0;i<sizeof(always)/sizeof(*always);++i){CefString s=str(always[i]);add(self,&s);}
    if(rule&CEF_RULE_RENDERER_LIMIT){CefString n=str(L"renderer-process-limit"),v=str(L"1");put(self,&n,&v);}
    merge_list(cmd,base,self,L"enable-features",L"NetworkServiceInProcess,NetworkServiceInProcess2");
    /* A second renderer lost the race for the fourth helper slot. Avoid speculative
     * renderers and ask Chromium to reuse the site's existing process. */
    const int renderer=beam&&(renderer_type(type)||role==ROLE_RENDERER);
    const int browser=beam&&!renderer&&role!=ROLE_OTHER&&(!type||!type->length);
    const int consolidate=browser&&major>=CEF_RULE_SINGLE_PROCESS_BELOW;   /* #8: proxy 02 on .40 */
    if(browser){CefString s=str(L"process-per-site");add(self,&s);}
    if(consolidate){CefString s=str(L"disable-site-isolation-trials");add(self,&s);}
    merge_list(cmd,base,self,L"disable-features",
               consolidate?L"AudioServiceOutOfProcess,SpareRendererForSitePerProcess,SitePerProcess":
               beam?L"AudioServiceOutOfProcess,SpareRendererForSitePerProcess":L"AudioServiceOutOfProcess");
    if(bounded&&major==150u) {
        HasSwitchFn has=(HasSwitchFn)cmd[cef_rule_cmd_slot(base,CEF_RULE_CMD_HAS_SWITCH)];
        CefString per=str(L"process-per-site"),limit=str(L"renderer-process-limit"),gpu=str(L"in-process-gpu");
        stage(2,(beam?1u:0u)|(renderer_type(type)?2u:0u)|(!type||!type->length?4u:0u)|
              (has?8u:0u)|(has&&has(self,&per)?16u:0u)|(has&&has(self,&limit)?32u:0u)|(has&&has(self,&gpu)?64u:0u));
    }
    if(renderer) {
        watch_renderer();
        CefString log=str(L"enable-logging"),err=str(L"stderr"),level=str(L"log-severity"),error=str(L"error");
        CefString file=str(L"log-file"),nul=str(L"NUL");
        put(self,&file,&nul);put(self,&level,&error);put(self,&log,&err);
    }
    if(children&&!bounded) chromium_log(self,add,put);
    say(bounded?CEF_LOG_BOUNDED:children?CEF_LOG_CHILDREN:rule&CEF_RULE_SINGLE_PROCESS?CEF_LOG_SINGLE:CEF_LOG_MULTI);
}
/* Wrapped apps: the game's cef_app_t keeps its object, only its on_before_command_line_processing slot points here. */
#define APPS 8u
static struct {void *app;CommandLineFn own;} apps[APPS];
/* The callee owns one reference of command_line (CEF's CppToC wrap adds it) and the game's C++ wrapper releases the one it
 * gets when its callback returns - after that the object may be freed (Antstream Arcade, CEF 75: get_switch_value read freed
 * memory). So the game gets a reference of its own, and ours is given back once the switches are in. */
static void CEF_CALLBACK on_command_line(void *self,const CefString *process_type,void *command_line)
{
    void **cmd=(void **)command_line;CommandLineFn own=NULL;
    for(unsigned i=0;i<APPS;++i) if(apps[i].app==self){own=apps[i].own;break;}
    if(own){if(cmd&&cmd[1])((AddRefFn)cmd[1])(command_line);own(self,process_type,command_line);}
    add_switches(command_line,process_type);
    if(cmd&&cmd[2])(void)((ReleaseFn)cmd[2])(command_line);
}
/* Our own cef_app_t when the game passed none (modern CEF only): static, so reference counting does nothing. */
static void CEF_CALLBACK own_add_ref(void *self){(void)self;}
static int CEF_CALLBACK own_release(void *self){(void)self;return 0;}
static int CEF_CALLBACK own_has_ref(void *self){(void)self;return 1;}
static void *own_app[1u+4u+CEF_RULE_APP_CALLBACKS];
static void *prepare(void *app)
{
    unsigned major=chrome_major();
    if(!app) {
        if(!cef_rule_own_app_base(major)){say(CEF_LOG_NO_APP);return NULL;}
        if(!own_app[0]) {
            own_app[0]=(void *)(size_t)sizeof(own_app);own_app[1]=(void *)own_add_ref;own_app[2]=(void *)own_release;
            own_app[3]=(void *)own_has_ref;own_app[4]=(void *)own_has_ref;own_app[cef_rule_app_slot(4u)]=(void *)on_command_line;
            apps[0].app=own_app;apps[0].own=NULL;   /* slot 0 is kept for it */
        }
        say(CEF_LOG_OWN_APP);return own_app;
    }
    unsigned base=cef_rule_app_base(*(const size_t *)app,sizeof(void *),major);
    if(!base){say(CEF_LOG_APP_LAYOUT);return app;}
    void **slot=(void **)app+cef_rule_app_slot(base);
    if(*slot==(void *)on_command_line) return app;   /* cef_execute_process already wrapped it */
    /* an entry of a freed app at the same address (CEF wraps the game's app anew for each call) is taken over */
    for(unsigned i=1;i<APPS;++i) if(apps[i].app==app){apps[i].own=(CommandLineFn)*slot;*slot=(void *)on_command_line;return app;}
    for(unsigned i=1;i<APPS;++i) if(!apps[i].app){apps[i].app=app;apps[i].own=(CommandLineFn)*slot;*slot=(void *)on_command_line;return app;}
    say(CEF_LOG_APPS_FULL);return app;
}
__declspec(dllexport) int cef_execute_process(const void *args,void *app,void *sandbox)
{
    (void)sandbox;ExecuteFn f=(ExecuteFn)real_proc("cef_execute_process");
    if(f&&chrome_major()==150u&&enabled(L"PW_CHILDREN")&&enabled(L"PW_CEF_BUDGET")) {
        role=process_role(GetCommandLineW());
        stage(1,enabled(L"PS5PCGL_CEF_DIAG"));
        /* V8 rounds the end of the user address space up to a power of two.
         * Record just the exponent, never a pointer. */
        SystemInfo info;
        GetSystemInfo(&info);
        unsigned bits=0;
        for(size_t n=(size_t)info.maximum;n;n>>=1)++bits;
        stage(4,bits);
        /* Pure exception metadata is safe even if this child did not inherit
         * the host's stderr capability. Chromium text still requires it. */
        if(role==ROLE_RENDERER) {
            watch_renderer();
            stage(3,(handler?1u:0u)|(images[0].size?2u:0u));
        }
    }
    int result=f?f(args,prepare(app),NULL):-1;
    if(handler){(void)remove_handler(handler);handler=NULL;}
    return result;
}
__declspec(dllexport) int cef_initialize(const void *args,const void *settings,void *app,void *sandbox)
{
    (void)sandbox;InitializeFn f=(InitializeFn)real_proc("cef_initialize");
    return f?f(args,settings,prepare(app),NULL):0;
}
int WINAPI DllEntry(void *instance,unsigned reason,void *reserved){(void)reserved;if(reason==1u)self_module=instance;return 1;}
