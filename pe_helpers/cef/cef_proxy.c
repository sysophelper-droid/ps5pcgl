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
 * processes: no --single-process, one renderer with PW_CEF_BUDGET=1, the GPU in the game's process all the same (a helper has no display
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

#define REAL_NAME L"libcef_pcgl_real.dll"   /* = CEF_PROXY_REAL_NAME of src/cef_proxy.h */
/* Marks the file as ours (the app replaces or restores only a libcef.dll that carries it). */
__declspec(dllexport) const char PS5PCGL_CEF_PROXY[]="ps5pcgl-cef/1";
/* Log codes (stderr "ps5pcgl-cef: N", once each). */
enum {CEF_LOG_SINGLE=1,CEF_LOG_MULTI=2,CEF_LOG_NO_REAL=3,CEF_LOG_APP_LAYOUT=4,CEF_LOG_CMD_LAYOUT=5,CEF_LOG_NO_APP=6,CEF_LOG_OWN_APP=7,
      CEF_LOG_APPS_FULL=8,CEF_LOG_FEATURES_LONG=9,CEF_LOG_CHILDREN=10,CEF_LOG_BOUNDED=11};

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
static void add_switches(void *self)
{
    if(!self) return;
    unsigned major=chrome_major(),base=cef_rule_cmd_base(*(const size_t *)self,sizeof(void *),major);
    if(!base){say(CEF_LOG_CMD_LAYOUT);return;}
    void **cmd=(void **)self;unsigned rule=cef_rule_switches(major);const int children=enabled(L"PW_CHILDREN");
    const int bounded=children&&enabled(L"PW_CEF_BUDGET");
    if(children) rule=bounded?CEF_RULE_RENDERER_LIMIT:0u;
    AppendFn add=(AppendFn)cmd[cef_rule_cmd_slot(base,CEF_RULE_CMD_APPEND_SWITCH)];
    AppendValueFn put=(AppendValueFn)cmd[cef_rule_cmd_slot(base,CEF_RULE_CMD_APPEND_SWITCH_WITH_VALUE)];
    if(!add||!put){say(CEF_LOG_CMD_LAYOUT);return;}
    static const wchar *const always[]={L"in-process-gpu",L"no-sandbox",L"disable-gpu-sandbox",L"disable-gpu",L"disable-gpu-compositing"};
    if(rule&CEF_RULE_SINGLE_PROCESS){CefString s=str(L"single-process");add(self,&s);}
    for(unsigned i=0;i<sizeof(always)/sizeof(*always);++i){CefString s=str(always[i]);add(self,&s);}
    if(rule&CEF_RULE_RENDERER_LIMIT){CefString n=str(L"renderer-process-limit"),v=str(L"1");put(self,&n,&v);}
    merge_list(cmd,base,self,L"enable-features",L"NetworkServiceInProcess,NetworkServiceInProcess2");
    merge_list(cmd,base,self,L"disable-features",L"AudioServiceOutOfProcess");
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
    add_switches(command_line);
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
    return f?f(args,prepare(app),NULL):-1;
}
__declspec(dllexport) int cef_initialize(const void *args,const void *settings,void *app,void *sandbox)
{
    (void)sandbox;InitializeFn f=(InitializeFn)real_proc("cef_initialize");
    return f?f(args,settings,prepare(app),NULL):0;
}
int WINAPI DllEntry(void *instance,unsigned reason,void *reserved){(void)reserved;if(reason==1u)self_module=instance;return 1;}
