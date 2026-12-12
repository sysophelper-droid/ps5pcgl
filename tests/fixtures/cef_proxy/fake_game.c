/* SPDX-License-Identifier: GPL-3.0-or-later
 * The "game" of the end-to-end test: imports from libcef.dll (the proxy) like a CEF app, passes its own cef_app_t (modern layout)
 * and sandbox information, and prints what the fake real library saw. Also resolves a forwarded export by name and one by ordinal
 * at run time, and reads a forwarded data export. Output (stdout): lines "key=value". */
typedef __WCHAR_TYPE__ wchar;
typedef __SIZE_TYPE__ size_t;
#define WINAPI __stdcall
#define CB __stdcall
__declspec(dllimport) void *WINAPI GetStdHandle(unsigned long);
__declspec(dllimport) int WINAPI WriteFile(void *,const void *,unsigned long,unsigned long *,void *);
__declspec(dllimport) void *WINAPI GetModuleHandleW(const wchar *);
__declspec(dllimport) void *WINAPI GetProcAddress(void *,const char *);
__declspec(dllimport) void WINAPI ExitProcess(unsigned);
__declspec(dllimport) int cef_initialize(const void *,const void *,void *,void *);
__declspec(dllimport) int cef_execute_process(const void *,void *,void *);
__declspec(dllimport) int cef_dummy_000(void);
__declspec(dllimport) const char *fake_switches(void);
__declspec(dllimport) int fake_sandbox(void);
__declspec(dllimport) int cef_version_info(int);
__declspec(dllimport) extern int cef_data_value;
static void out(const char *s){unsigned long n=0,d;while(s[n])++n;WriteFile(GetStdHandle((unsigned long)-11),s,n,&d,0);}
static void num(int v){char b[16];int i=15;b[i]=0;int neg=v<0;unsigned u=neg?0u-(unsigned)v:(unsigned)v;do{b[--i]=(char)('0'+u%10);u/=10;}while(u);if(neg)b[--i]='-';out(b+i);}
static int game_cb_ran;static void *app[1+4+5];
static void CB on_cmd(void *self,const void *type,void *cmd){(void)type;(void)cmd;game_cb_ran+=self==(void *)app;}
static void CB add_ref(void *s){(void)s;}
static int CB release(void *s){(void)s;return 0;}
static int CB has(void *s){(void)s;return 1;}
void mainCRTStartup(void)
{
    app[0]=(void *)(size_t)sizeof(app);app[1]=(void *)add_ref;app[2]=(void *)release;app[3]=(void *)has;app[4]=(void *)has;app[5]=(void *)on_cmd;
    char args[16]={0},settings[64]={0};int sandbox=1;
    int e=cef_execute_process(args,app,&sandbox);
    int i=cef_initialize(args,settings,app,&sandbox);
    out("execute=");num(e);out("\ninitialize=");num(i);out("\ngame_callback=");num(game_cb_ran);
    out("\nsandbox_passed=");num(fake_sandbox());out("\nversion=");num(cef_version_info(0));
    out("\ndummy000=");num(cef_dummy_000());out("\ndata=");num(cef_data_value);
    void *m=GetModuleHandleW(L"libcef.dll");
    int (*d150)(void)=m?(int (*)(void))GetProcAddress(m,"cef_dummy_150"):0;
    int (*ord)(void)=m?(int (*)(void))GetProcAddress(m,(const char *)(size_t)700):0;
    out("\ndummy150=");num(d150?d150():-1);out("\nordinal700=");num(ord?ord():-1);
    out("\nreal_loaded=");num(GetModuleHandleW(L"libcef_pcgl_real.dll")!=0);
    out("\nswitches=");out(fake_switches());out("\n");
    ExitProcess(0);
}
