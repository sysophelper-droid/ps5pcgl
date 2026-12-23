/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness of the CEF proxy's logic (pe_helpers/cef/cef_proxy.c compiled for the host with kernel32 stubs): a fake real
 * library (cef_version_info, cef_initialize, cef_execute_process, cef_string_userfree_utf16_free) calls the app's
 * on_before_command_line_processing with a fake cef_command_line_t of a chosen base size and records what was appended.
 *   cef_logic_harness <entry0> <entry2> <app: game|none|odd> <app_base 3|4> <cmd_base 3|4> <extra cmd words> <enable-features or ->
 *   [rewrap: between the two calls the app object is wrapped anew at the same address with another game callback]
 * prints JSON: rc, switches (in order, "name" or "name=value"), own (game callback ran), own2 (the rewrapped one ran), sandbox (what the real library got),
 * log (codes written to stderr), uaf (command line methods called with no reference held), refs_left (references not given back
 * after all calls: CEF hands the callee one per call, the game's callback releases its own like CEF's C++ wrapper does). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <assert.h>
#include CEF_PROXY_SOURCE   /* -DCEF_PROXY_SOURCE="\"<root>/pe_helpers/cef/cef_proxy.c\"" */

static int entry0,entry2,game_ran,game2_ran;static void *sandbox_seen=(void *)1;
static char out[64][256];static unsigned outs;static char logbuf[512],stages[256];
static int version_info(int e){return e==0?entry0:e==2?entry2:0;}
static void to_utf8(const CefString *s,char *o,size_t cap){size_t i=0;for(;s&&s->str&&i<s->length&&i+1<cap;++i)o[i]=(char)s->str[i];o[i]=0;}
/* fake cef_command_line_t: words[0] = size, base functions, then 20 (+extra) methods */
static void *cmd[64];static unsigned cmd_base;
static char current_features[2][1025];   /* enable-features, disable-features */
static int feature_slot(const char *n){return !strcmp(n,"enable-features")?0:!strcmp(n,"disable-features")?1:-1;}
static int refs,uaf,refs_left;   /* references of the fake command line held now; uses without one */
static void switch_text(const CefString *s,char *out,size_t cap)
{
    if(!getenv("TEST_NARROW")){to_utf8(s,out,cap);return;}
    assert(s->length<cap);memcpy(out,s->str,s->length);out[s->length]=0;
}
static CefString program;
static CefString *CEF_CALLBACK get_program(void *self)
{
    (void)self;assert(refs>0);
    CefString *s=&program;*s=str(L"Z:\\private-value");
    if(getenv("TEST_NARROW"))s->str=(const wchar *)(const void *)"Z:\\private-value";
    return s;
}
static void free_program(CefString *s){assert(s==&program&&getenv("TEST_NARROW"));}
static int CEF_CALLBACK has_switch(void *self,const CefString *name)
{
    (void)self;assert(refs>0);char n[64];switch_text(name,n,sizeof(n));
    if(!strcmp(n,"enable-features")&&current_features[0][0])return 1;
    if(getenv("TEST_EXISTING_LIMIT")&&!strcmp(n,"renderer-process-limit"))return 1;
    if(getenv("TEST_EXISTING_TILES")&&!strcmp(n,"force-gpu-mem-available-mb"))return 1;
    if(getenv("TEST_REPAINT")&&!strcmp(n,"disable-partial-raster"))return 1;
    if(getenv("TEST_LOW_END")&&!strcmp(n,"enable-low-end-device-mode"))return 1;
    if(getenv("TEST_NORMAL")&&!strcmp(n,"disable-low-end-device-mode"))return 1;
    if(getenv("TEST_PER_SITE")&&!strcmp(n,"process-per-site"))return 1;
    for(unsigned i=0;i<outs;i++) if(!strncmp(out[i],n,name->length)&&(!out[i][name->length]||out[i][name->length]=='='))return 1;
    return 0;
}
static void CEF_CALLBACK add_ref(void *self){(void)self;++refs;}
static int CEF_CALLBACK release(void *self){(void)self;if(refs<=0)++uaf;else --refs;return refs==0;}
static void CEF_CALLBACK append(void *self,const CefString *name){(void)self;if(refs<=0)++uaf;switch_text(name,out[outs++],256);}
static void CEF_CALLBACK append_value(void *self,const CefString *name,const CefString *value)
{
    (void)self;if(refs<=0)++uaf;char n[128],v[200];switch_text(name,n,sizeof(n));switch_text(value,v,sizeof(v));
    snprintf(out[outs++],256,"%s=%s",n,v);int k=feature_slot(n);if(k>=0)snprintf(current_features[k],256,"%s",v);
}
static int frees;
static CefString *CEF_CALLBACK get_value(void *self,const CefString *name)
{
    (void)self;if(refs<=0)++uaf;char n[128];to_utf8(name,n,sizeof(n));int k=feature_slot(n);
    if(k<0||!current_features[k][0]) return NULL;
    CefString *s=malloc(sizeof(*s));size_t len=strlen(current_features[k]);wchar *w=malloc((len+1)*sizeof(wchar));
    for(size_t i=0;i<=len;++i)w[i]=(wchar)current_features[k][i];
    s->str=w;s->length=len;s->dtor=NULL;return s;
}
static void userfree(CefString *s){if(s==&program){assert(!getenv("TEST_NARROW"));return;}if(s){free((void *)s->str);free(s);++frees;}}
static void *app_words[16];
/* the game's callbacks: CEF's C++ wrapper (CefCommandLineCToCpp) adopts the reference and releases it on return */
static void CEF_CALLBACK game_cb(void *self,const CefString *type,void *command_line){(void)type;game_ran=self==(void *)app_words?1:-1;release(command_line);}
static void CEF_CALLBACK game_cb2(void *self,const CefString *type,void *command_line){(void)type;game2_ran=self==(void *)app_words?1:-1;release(command_line);}
static Handler observer;
static unsigned char image[4097],ntdll[4096];
static void *stderr_now=(void *)2;
static void *WINAPI install(unsigned first,Handler f){assert(first==1&&!observer);observer=f;return image;}
static unsigned WINAPI uninstall(void *cookie){assert(cookie==image&&observer);observer=NULL;return 1;}
static const unsigned char *WINAPI header(void *base)
{
    static const unsigned char pe[84]={[20]=240,[24]=11,[25]=2,[81]=16};
    assert(!observer);   /* no loader calls in the handler */
    return base==image||base==ntdll?pe:NULL;
}
static void call_app(void *app)
{
    if(!app) return;
    size_t words=*(size_t *)app/sizeof(void *);unsigned base=words==9?3u:4u;
    CommandLineFn f=(CommandLineFn)((void **)app)[1u+base];
    CefString type=str(getenv("TEST_RENDERER")?L"renderer":getenv("TEST_UTILITY")?L"utility":L"");
    if(getenv("TEST_NARROW")&&getenv("TEST_RENDERER"))type.str=(const wchar *)(const void *)"renderer";
    if(f){refs=1;f(app,&type,cmd);refs_left+=refs;refs=0;}   /* one reference for the callee */
}
static int fake_execute(const void *args,void *app,void *sb)
{
    (void)args;sandbox_seen=sb;if(!getenv("TEST_NO_CALLBACK"))call_app(app);
    if(observer){
        ExceptionPrefix record={0xc0000005u,0,NULL,image+0xabc};
        ExceptionPointers ep={&record,NULL};
        assert(observer(&ep)==0);
        record.code=0x80000003u;
        stderr_now=getenv("TEST_INVALID_STDERR")?(void *)(ptrdiff_t)-1:(void *)7;
        assert(observer(&ep)==0);
        record.address=image+4095;assert(observer(&ep)==0);
        record.address=image+4096;assert(observer(&ep)==0);
        record.address=ntdll;
        for(unsigned i=0;i<10;i++) assert(observer(&ep)==0);
        stderr_now=(void *)2;
    }
    return -1;
}
static int fake_initialize(const void *args,const void *settings,void *app,void *sb){(void)args;(void)settings;sandbox_seen=sb;call_app(app);return 1;}
/* kernel32 stubs */
void *WINAPI GetModuleHandleW(const wchar *name)
{
    assert(!observer);
    if(name&&!wcscmp(name,L"ntdll.dll")) return ntdll;
    return name&&!wcscmp(name,REAL_NAME)?image:(void *)&entry0;
}
void *WINAPI LoadLibraryW(const wchar *name){(void)name;return NULL;}
void *WINAPI GetProcAddress(void *module,const char *name)
{
    (void)module;
    if(!strcmp(name,"RtlAddVectoredExceptionHandler")) return getenv("TEST_NO_HANDLER")?NULL:(void *)install;
    if(!strcmp(name,"RtlRemoveVectoredExceptionHandler")) return (void *)uninstall;
    if(!strcmp(name,"RtlImageNtHeader")) return (void *)header;
    if(!strcmp(name,"cef_version_info")) return entry0<0?NULL:(void *)version_info;
    if(!strcmp(name,"cef_initialize")) return (void *)fake_initialize;
    if(!strcmp(name,"cef_string_userfree_utf8_free")) return (void *)free_program;
    if(!strcmp(name,"cef_execute_process")) return (void *)fake_execute;
    if(!strcmp(name,"cef_string_userfree_utf16_free")) return (void *)userfree;
    return NULL;
}
unsigned long WINAPI GetModuleFileNameW(void *module,wchar *o,unsigned long size){(void)module;(void)o;(void)size;return 0;}
wchar *WINAPI GetCommandLineW(void)
{
    const char *line=getenv("TEST_CMDLINE");static wchar text[32768];
    if(!line)return NULL;
    assert(strlen(line)<32768);
    for(size_t i=0;;++i){text[i]=(unsigned char)line[i];if(!line[i])break;}
    return text;
}
void *WINAPI GetStdHandle(unsigned long which){return which==(unsigned long)-11?(void *)8:stderr_now;}
void WINAPI GetSystemInfo(SystemInfo *info)
{
    info->maximum=(void *)(size_t)(getenv("TEST_LIMIT")?0xfbffffffffull:0x7ffffffeffffull);
}
unsigned long WINAPI GetEnvironmentVariableW(const wchar *name,wchar *o,unsigned long size)
{char key[64];CefString k=str(name);to_utf8(&k,key,sizeof(key));const char *v=getenv(key);if(!v)return 0;size_t n=strlen(v);if(n+1>size)return (unsigned long)(n+1);
 for(size_t i=0;i<=n;++i)o[i]=(wchar)(unsigned char)v[i];return (unsigned long)n;}
int WINAPI WriteFile(void *f,const void *data,unsigned long size,unsigned long *done,void *ov)
{if(f==(void *)8){assert(strlen(stages)+size<sizeof(stages));strncat(stages,data,size);*done=size;return 1;}
 assert(f==stderr_now&&f&&f!=(void *)(ptrdiff_t)-1);(void)ov;strncat(logbuf,(const char *)data,size<sizeof(logbuf)-strlen(logbuf)-1?size:sizeof(logbuf)-strlen(logbuf)-1);if(done)*done=size;return 1;}

int main(int argc,char **argv)
{
    if(argc<8){fprintf(stderr,"usage\n");return 2;}
    entry0=atoi(argv[1]);entry2=atoi(argv[2]);
    unsigned app_base=(unsigned)atoi(argv[4]),extra=(unsigned)atoi(argv[6]);cmd_base=(unsigned)atoi(argv[5]);
    if(strcmp(argv[7],"-"))snprintf(current_features[0],256,"%s",argv[7]);
    if(getenv("TEST_DISABLED"))snprintf(current_features[1],sizeof(current_features[1]),"%s",getenv("TEST_DISABLED"));
    cmd[0]=(void *)(size_t)((1u+cmd_base+20u+extra)*sizeof(void *));cmd[1]=(void *)add_ref;cmd[2]=(void *)release;
    cmd[cef_rule_cmd_slot(cmd_base,CEF_RULE_CMD_GET_PROGRAM)]=(void *)get_program;
    cmd[cef_rule_cmd_slot(cmd_base,CEF_RULE_CMD_HAS_SWITCH)]=(void *)has_switch;
    cmd[cef_rule_cmd_slot(cmd_base,CEF_RULE_CMD_GET_SWITCH_VALUE)]=(void *)get_value;
    cmd[cef_rule_cmd_slot(cmd_base,CEF_RULE_CMD_APPEND_SWITCH)]=(void *)append;
    cmd[cef_rule_cmd_slot(cmd_base,CEF_RULE_CMD_APPEND_SWITCH_WITH_VALUE)]=(void *)append_value;
    void *app=NULL;
    if(!strcmp(argv[3],"game")||!strcmp(argv[3],"odd")) {
        app_words[0]=(void *)(size_t)((1u+app_base+5u+(argv[3][0]=='o'?40u:0u))*sizeof(void *));
        app_words[1u+app_base]=(void *)game_cb;app=app_words;
    }
    char args[8]={0},settings[8]={0};
    self_module=(void *)1;
    int e=cef_execute_process(args,app,(void *)0x1234);
    assert(!observer);
    if(argc>8&&!strcmp(argv[8],"rewrap")&&app){app_words[1u+app_base]=(void *)game_cb2;game_ran=0;}   /* freed, wrapped anew */
    int i=(getenv("TEST_RENDERER")||getenv("TEST_CMDLINE"))?0:cef_initialize(args,settings,app,(void *)0x1234);
    printf("{\"execute\":%d,\"initialize\":%d,\"own\":%d,\"own2\":%d,\"sandbox\":%s,\"frees\":%d,\"uaf\":%d,\"refs_left\":%d,\"slot_kept\":%d,\"switches\":[",e,i,game_ran,game2_ran,
           sandbox_seen?"true":"false",frees,uaf,refs_left,app?((void **)app)[1u+app_base]==(void *)on_command_line:-1);
    for(unsigned k=0;k<outs;++k)printf("%s\"%s\"",k?",":"",out[k]);
    printf("],\"log\":\"");
    for(const char *p=logbuf;*p;++p) if(*p=='\n')printf("\\n");else putchar(*p);
    printf("\",\"stages\":\"");
    for(const char *p=stages;*p;++p)if(*p=='\n')printf("\\n");else putchar(*p);
    printf("\"}\n");
    return 0;
}
