/* SPDX-License-Identifier: GPL-3.0-or-later
 * A fake libcef.dll for the end-to-end test of the CEF proxy under a Windows loader (Wine): cef_version_info answers
 * FAKE_MAJOR, cef_initialize/cef_execute_process call the app's on_before_command_line_processing with a cef_command_line_t
 * of the modern layout (base of 4 functions, 21 methods) and record the switches; fake_switches() returns them, fake_sandbox()
 * what the last call got as sandbox information. Built freestanding (no imports). */
typedef __WCHAR_TYPE__ wchar;
typedef __SIZE_TYPE__ size_t;
#define CB __stdcall
typedef struct {const wchar *str;size_t length;void (*dtor)(wchar *);} CefString;
static char log_[4096];static unsigned used;static void *sandbox_seen=(void *)1;
static void note(const char *s){while(*s&&used+2<sizeof(log_))log_[used++]=*s++;}
static void note_w(const CefString *s){for(size_t i=0;s&&s->str&&i<s->length&&used+2<sizeof(log_);++i)log_[used++]=(char)s->str[i];}
static void CB append(void *self,const CefString *name){(void)self;note_w(name);note(" ");}
static void CB append_value(void *self,const CefString *name,const CefString *value){(void)self;note_w(name);note("=");note_w(value);note(" ");}
static CefString *CB get_value(void *self,const CefString *name){(void)self;(void)name;return 0;}
static void *cmd[1+4+21];
__declspec(dllexport) int cef_version_info(int e){return e==0?FAKE_MAJOR:e==2?FAKE_ENTRY2:0;}
__declspec(dllexport) void cef_string_userfree_utf16_free(CefString *s){(void)s;}
__declspec(dllexport) const char *fake_switches(void){log_[used]=0;return log_;}
__declspec(dllexport) int fake_sandbox(void){return sandbox_seen!=0;}
__declspec(dllexport) int cef_dummy_000(void){return 1000;}
__declspec(dllexport) int cef_dummy_150(void){return 1150;}
__declspec(dllexport) int cef_data_value=4242;
int hidden_by_ordinal(void){return 700;}
static void run(void *app)
{
    cmd[0]=(void *)(size_t)sizeof(cmd);cmd[1+4+12]=(void *)get_value;cmd[1+4+14]=(void *)append;cmd[1+4+15]=(void *)append_value;
    if(!app){note("no-app ");return;}
    void (CB *f)(void *,const CefString *,void *)=(void (CB *)(void *,const CefString *,void *))((void **)app)[1+4];
    CefString type={0,0,0};if(f)f(app,&type,cmd);
}
__declspec(dllexport) int cef_execute_process(const void *args,void *app,void *sandbox){(void)args;sandbox_seen=sandbox;note("[execute] ");run(app);return -1;}
__declspec(dllexport) int cef_initialize(const void *args,const void *settings,void *app,void *sandbox){(void)args;(void)settings;sandbox_seen=sandbox;note("[initialize] ");run(app);return 1;}
int __stdcall DllEntry(void *i,unsigned r,void *x){(void)i;(void)r;(void)x;return 1;}
