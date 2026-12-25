/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for src/runtime_prospero.c (+app_paths), ASan/UBSan. */
#include "app_paths.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "runtime_prospero.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The last profile.stage events (install-profile prints them: codes only, never names or paths). */
static int diag_profile[8][2];static unsigned diag_profile_count;
/* O11: runtime.stage/failed 406-409 of the base layer (both threads; codes and values only). */
static pthread_mutex_t diag_base_lock=PTHREAD_MUTEX_INITIALIZER;static int diag_base[64][3];static unsigned diag_base_count;
void diag_emit(diag_event event,int result,int error)
{
    if(event==DIAG_PROFILE_STAGE&&diag_profile_count<8){diag_profile[diag_profile_count][0]=result;diag_profile[diag_profile_count++][1]=error;}
    if((event==DIAG_RUNTIME_STAGE||event==DIAG_RUNTIME_FAILED)&&result>=406&&result<=409){
        pthread_mutex_lock(&diag_base_lock);
        if(diag_base_count<64){diag_base[diag_base_count][0]=event==DIAG_RUNTIME_FAILED;diag_base[diag_base_count][1]=result;diag_base[diag_base_count++][2]=error;}
        pthread_mutex_unlock(&diag_base_lock);
    }
}
static void print_base_diag(void)
{
    pthread_mutex_lock(&diag_base_lock);printf("[");
    for(unsigned i=0;i<diag_base_count;++i)printf("%s[%d,%d,%d]",i?",":"",diag_base[i][0],diag_base[i][1],diag_base[i][1]==408||diag_base[i][1]==409?0:diag_base[i][2]);
    printf("]");pthread_mutex_unlock(&diag_base_lock);
}
static unsigned long long managed(void){MemoryStats m;memory_stats(&m);return (unsigned long long)m.current;}
static void unescape(char *s)
{
    char *o=s;
    for(char *p=s;*p;) {
        if(p[0]=='\\'&&p[1]=='x'&&p[2]&&p[3]){char h[3]={p[2],p[3],0};*o++=(char)strtoul(h,NULL,16);p+=4;}
        else *o++=*p++;
    }
    *o=0;
}
static void set_text(char *dst,size_t capacity,const char *v)
{size_t n=strlen(v);if(n>=capacity)n=capacity-1;memcpy(dst,v,n);dst[n]=0;}
static int load_spec(const char *path,RuntimeLaunchSpec *s)
{
    FILE *f=fopen(path,"rb");if(!f) return -1;
    runtime_spec_init(s);
    static char line[8192];
    while(fgets(line,sizeof(line),f)) {
        size_t n=strlen(line);while(n&&(line[n-1]=='\n'))line[--n]=0;
        char *eq=strchr(line,'=');if(!eq) continue;
        *eq=0;char *k=line,*v=eq+1;unescape(v);
        if(!strcmp(k,"appid")) s->appid=(uint32_t)strtoul(v,NULL,10);
        else if(!strcmp(k,"name")) set_text(s->name,sizeof(s->name),v);
        else if(!strcmp(k,"install_dir")) set_text(s->install_dir,sizeof(s->install_dir),v);
        else if(!strcmp(k,"executable")) set_text(s->executable,sizeof(s->executable),v);
        else if(!strcmp(k,"working_dir")) set_text(s->working_dir,sizeof(s->working_dir),v);
        else if(!strcmp(k,"arguments")) set_text(s->arguments,sizeof(s->arguments),v);
        else if(!strcmp(k,"extra_dll")) set_text(s->extra_dll_overrides,sizeof(s->extra_dll_overrides),v);
        else if(!strcmp(k,"arch")) s->arch=(uint8_t)atoi(v);
        else if(!strcmp(k,"graphics")) s->graphics=(uint8_t)atoi(v);
        else if(!strcmp(k,"input_mode")) s->input_mode=(uint8_t)atoi(v);
        else if(!strcmp(k,"mouse_stick")) s->mouse_stick=(uint8_t)atoi(v);
        else if(!strcmp(k,"mouse_speed")) s->mouse_speed=(uint32_t)strtoul(v,NULL,10);
        else if(!strcmp(k,"preset")) set_text(s->preset,sizeof(s->preset),v);
        else if(!strcmp(k,"desktop")) {unsigned w=0,h=0;sscanf(v,"%ux%u",&w,&h);s->desktop_width=(uint16_t)w;s->desktop_height=(uint16_t)h;}
        else if(!strcmp(k,"scaling")) s->scaling=(uint8_t)atoi(v);
        else if(!strcmp(k,"view_desktop")) s->view_desktop=(uint8_t)atoi(v);
        else if(!strcmp(k,"show_fps")) s->show_fps=(uint8_t)atoi(v);
        else if(!strcmp(k,"menu")) s->menu=(uint8_t)atoi(v);
        else if(!strcmp(k,"cpu")) s->cpu=(uint8_t)atoi(v);
        else if(!strcmp(k,"thread_scheduling")) s->thread_scheduling=(uint8_t)atoi(v);
        else if(!strcmp(k,"shared_input")) s->shared_input=(uint8_t)atoi(v);
        else if(!strcmp(k,"fast_clock")) s->fast_clock=(uint8_t)atoi(v);
        else if(!strcmp(k,"deadzone")) s->deadzone=(uint8_t)atoi(v);
        else if(!strcmp(k,"trigger_deadzone")) s->trigger_deadzone=(uint8_t)atoi(v);
        else if(!strcmp(k,"rumble")) s->rumble=(uint8_t)atoi(v);
        else if(!strcmp(k,"ddraw")) s->ddraw_builtin=(uint8_t)atoi(v);
        else if(!strcmp(k,"vkd3d_no_present_wait")) s->vkd3d_no_present_wait=(uint8_t)atoi(v);
        else if(!strcmp(k,"trigger_rumble")) s->trigger_rumble=(uint8_t)atoi(v);
        else if(!strcmp(k,"trigger_resistance")) s->trigger_resistance=(uint8_t)atoi(v);
        else if(!strcmp(k,"light_bar")) {s->light_bar=(uint32_t)strtoul(v,NULL,16);s->light_bar_set=1;}
        else if(!strcmp(k,"light_bar_set")) s->light_bar_set=(uint8_t)atoi(v);
        else if(!strcmp(k,"input_switch")) s->input_switch=(uint8_t)atoi(v);
        else if(!strcmp(k,"switch_preset")) set_text(s->switch_preset,sizeof(s->switch_preset),v);
        else if(!strcmp(k,"env")) {if(s->env_count<RUNTIME_ENV_MAX) set_text(s->env[s->env_count++],RUNTIME_ENV_SIZE,v);}
        else if(!strcmp(k,"env_count")) s->env_count=(uint8_t)atoi(v);
        else if(!strcmp(k,"winedebug")) set_text(s->winedebug,sizeof(s->winedebug),v);
        else if(!strcmp(k,"players")) s->players=(uint8_t)atoi(v);
        else if(!strcmp(k,"speakers")) s->speakers=(uint8_t)atoi(v);
        else if(!strcmp(k,"refresh")) s->refresh=(uint8_t)atoi(v);
        else if(!strcmp(k,"guard")) s->guard=(uint8_t)atoi(v);
        else if(!strcmp(k,"guard_memory")) s->guard_memory=(uint8_t)atoi(v);
        else if(!strcmp(k,"guard_stop_after_s")) s->guard_stop_after_s=(uint16_t)atoi(v);
        else if(!strcmp(k,"guard_no_frame_s")) s->guard_no_frame_s=(uint16_t)atoi(v);
        else if(!strncmp(k,"guard_mark.",11)) {unsigned i=(unsigned)atoi(k+11);if(i<RUNTIME_GUARD_MARKS)s->guard_marks[i]=(uint16_t)atoi(v);}
        else if(!strcmp(k,"guard_state")) set_text(s->guard_state,sizeof(s->guard_state),v);
        else if(!strncmp(k,"guard_text.",11)) {unsigned i=(unsigned)atoi(k+11);if(i<RUNTIME_GUARD_TEXTS)set_text(s->guard_text[i],RUNTIME_GUARD_TEXT,v);}
        else if(!strcmp(k,"overlay")) s->overlay=(uint8_t)atoi(v);
        else if(!strncmp(k,"overlay_text.",13)) {for(unsigned i=0;i<RUNTIME_OVERLAY_TEXTS;++i)if(!strcmp(k+13,runtime_overlay_text_keys[i]))set_text(s->overlay_text[i],RUNTIME_OVERLAY_TEXT,v);}
        else if(!strcmp(k,"base")) {if(s->base_count<RUNTIME_BASE_MAX) set_text(s->base[s->base_count++],RUNTIME_BASE_PATH,v);}
        else if(!strcmp(k,"base_count")) s->base_count=(uint8_t)atoi(v);
        else if(!strncmp(k,"stall_text.",11)) {for(unsigned i=0;i<RUNTIME_STALL_TEXTS;++i)if(!strcmp(k+11,runtime_stall_text_keys[i]))set_text(s->stall_text[i],RUNTIME_STALL_TEXT,v);}   /* runtime .20 */
        else if(!strcmp(k,"url_open")) s->url_open=(uint8_t)atoi(v);   /* runtime .20 R2 */
        else if(!strcmp(k,"hud")) s->hud=(uint8_t)atoi(v);   /* runtime .37 (hud) */
        else if(!strcmp(k,"hud_corner")) s->hud_corner=(uint8_t)atoi(v);
        else if(!strcmp(k,"hud_size")) s->hud_size=(uint8_t)atoi(v);
        else if(!strcmp(k,"fps_limit")) s->fps_limit=(uint8_t)atoi(v);
        else if(!strncmp(k,"url_text.",9)) {for(unsigned i=0;i<RUNTIME_URL_TEXTS;++i)if(!strcmp(k+9,runtime_url_text_keys[i]))set_text(s->url_text[i],RUNTIME_URL_TEXT,v);}
        else if(!strcmp(k,"unterminated")) memset(s->name,'a',sizeof(s->name));
        else if(!strncmp(k,"button.",7)) {for(int i=0;i<RUNTIME_BUTTONS;++i) if(!strcmp(k+7,runtime_button_names[i])) set_text(s->buttons[i],RUNTIME_KEY_SIZE,v);}
        else if(!strncmp(k,"stick.",6)) {for(int i=0;i<RUNTIME_STICK_KEYS;++i) if(!strcmp(k+6,runtime_stick_key_names[i])) set_text(s->stick_keys[i],RUNTIME_KEY_SIZE,v);}
        else {fclose(f);fprintf(stderr,"unknown spec key %s\n",k);exit(4);}
    }
    fclose(f);return 0;
}
static int write_out(const char *path,const char *data,size_t n)
{FILE *f=fopen(path,"wb");if(!f)return -1;fwrite(data,1,n,f);fclose(f);return 0;}
static int progress_calls,cancel_after;
static int progress(void *context,const RuntimePrefixProgress *p){(void)context;(void)p;++progress_calls;return cancel_after&&progress_calls>=cancel_after;}
/* O11 helpers: the background job's state once it left RUNNING (bounded wait), the slot once it is held. */
static RuntimeBaseJob bg_wait_end(void){RuntimeBaseJob j;for(int i=0;i<20000;++i){runtime_base_background_status(&j);if(j.state!=RUNTIME_BASE_JOB_RUNNING)break;usleep(1000);}return j;}
static int bg_wait_busy(void){RuntimeBaseJob j;for(int i=0;i<20000;++i){runtime_base_background_status(&j);if(j.busy)return 1;if(j.state!=RUNTIME_BASE_JOB_RUNNING)return 0;usleep(1000);}return 0;}
static uint64_t wait_seen_total;
static int wait_progress(void *context,const RuntimePrefixProgress *p){(void)context;++progress_calls;if(p->bytes_total)wait_seen_total=p->bytes_total;return cancel_after&&progress_calls>=cancel_after;}
static void roots(const char *pw)
{
    app_paths_set_roots_for_test(NULL,NULL,NULL,pw,NULL);
}
int main(int argc,char **argv)
{
    if(argc<2) return 2;
    const char *c=argv[1];
    if(!strcmp(c,"wdcheck")) {   /* prospero_winedebug_check of every argument */
        printf("[");for(int i=2;i<argc;++i)printf("%s%d",i>2?",":"",prospero_winedebug_check(argv[i]));printf("]\n");return 0;
    }
    if(!strcmp(c,"capbits")) {   /* capability bit of every name given, then the library limit of their union */
        uint32_t all=0;printf("{\"bits\":[");
        for(int i=2;i<argc;++i){uint32_t b=runtime_capability_bit(argv[i]);all|=b;printf("%s%u",i>2?",":"",b);}
        printf("],\"limit\":%u}\n",runtime_library_limit(all));return 0;
    }
    if(!strcmp(c,"envcheck")&&argc>=3) {   /* envcheck <show_fps> <entry>...: prospero_env_check codes */
        printf("[");for(int i=3;i<argc;++i)printf("%s%d",i>3?",":"",prospero_env_check(argv[i],atoi(argv[2])));printf("]\n");return 0;
    }
    if(!strcmp(c,"argcheck")) {   /* argcheck <arguments>...: prospero_arguments_check codes */
        printf("[");for(int i=2;i<argc;++i){unescape(argv[i]);printf("%s%d",i>2?",":"",prospero_arguments_check(argv[i]));}printf("]\n");return 0;
    }
    if(!strcmp(c,"render")&&argc>=5) {
        RuntimeLaunchSpec s;if(load_spec(argv[2],&s)) return 3;
        static char out[16384];size_t n=0;
        int rc=runtime_profile_render(&s,(uint32_t)strtoul(argv[3],NULL,0),out,sizeof(out),&n);
        if(!rc) write_out(argv[4],out,n);
        printf("{\"rc\":%d,\"length\":%zu,\"managed_end\":%llu}\n",rc,n,managed());return 0;
    }
    if(!strcmp(c,"render-small")&&argc>=4) {
        RuntimeLaunchSpec s;if(load_spec(argv[2],&s)) return 3;
        char out[64];size_t n=0;int rc=runtime_profile_render(&s,0,out,(size_t)atoi(argv[3]),&n);
        printf("{\"rc\":%d,\"empty\":%d}\n",rc,out[0]==0);return 0;
    }
    if(!strcmp(c,"install-profile")&&argc>=5) {
        RuntimeLaunchSpec s;if(load_spec(argv[2],&s)) return 3;
        roots(argv[4]);char sha[65]="";
        int rc=runtime_profile_install(&s,(uint32_t)strtoul(argv[3],NULL,0),sha);
        int e=rc?errno:0;printf("{\"rc\":%d,\"errno\":%d,\"sha256\":\"%s\",\"managed_end\":%llu,\"diag\":[",rc,e,sha,managed());
        for(unsigned i=0;i<diag_profile_count;++i)printf("%s[%d,%d]",i?",":"",diag_profile[i][0],diag_profile[i][1]);
        printf("]}\n");return 0;
    }
    if(!strcmp(c,"preset")&&argc>=5) {
        char out[2048];size_t n=0;int rc=runtime_preset_render(atoi(argv[2]),(uint32_t)strtoul(argv[3],NULL,0),out,sizeof(out),&n);
        if(!rc) write_out(argv[4],out,n);
        printf("{\"rc\":%d,\"name\":\"%s\"}\n",rc,runtime_preset_name(atoi(argv[2])));return 0;
    }
    if(!strcmp(c,"presets")&&argc>=4) {
        roots(argv[3]);unsigned written=0;
        int rc=runtime_presets_install((uint32_t)strtoul(argv[2],NULL,0),&written);
        printf("{\"rc\":%d,\"written\":%u,\"managed_end\":%llu}\n",rc,written,managed());return 0;
    }
    if(!strcmp(c,"merge")&&argc>=6) {
        /* merge <existing|-> <limit> <out> <scanned,comma|-> appids... */
        char *existing=NULL;size_t length=0;
        if(strcmp(argv[2],"-")&&runtime_read_file(argv[2],1<<20,&existing,&length)) return 3;
        const char *scanned[256];size_t count=0;static char names[8192];
        if(strcmp(argv[5],"-")){set_text(names,sizeof(names),argv[5]);for(char *t=strtok(names,",");t&&count<256;t=strtok(NULL,","))scanned[count++]=t;}
        uint32_t ids[256];size_t n=0;
        for(int i=6;i<argc&&n<256;++i) ids[n++]=(uint32_t)strtoul(argv[i],NULL,10);
        static char out[1<<16];size_t out_length=0;RuntimeListReport r;
        int rc=runtime_profiles_merge(existing,length,scanned,count,ids,n,(unsigned)atoi(argv[3]),out,sizeof(out),&out_length,&r);
        if(!rc) write_out(argv[4],out,out_length);
        memory_free(existing);
        printf("{\"rc\":%d,\"errno\":%d,\"foreign\":%u,\"ours\":%u,\"dropped\":%u,\"invalid\":%u,\"duplicates\":%u,\"created\":%d,\"managed_end\":%llu}\n",
               rc,rc?errno:0,r.foreign,r.ours,r.dropped_ours,r.invalid_commented,r.duplicates_commented,r.created,managed());
        return 0;
    }
    if(!strcmp(c,"sync")&&argc>=4) {
        roots(argv[2]);uint32_t ids[256];size_t n=0;
        for(int i=4;i<argc&&n<256;++i) ids[n++]=(uint32_t)strtoul(argv[i],NULL,10);
        RuntimeListReport r;memset(&r,0,sizeof(r));
        int rc=runtime_profiles_sync(ids,n,(uint32_t)strtoul(argv[3],NULL,0),&r);
        printf("{\"rc\":%d,\"errno\":%d,\"foreign\":%u,\"ours\":%u,\"dropped\":%u,\"created\":%d,\"managed_end\":%llu}\n",
               rc,rc?errno:0,r.foreign,r.ours,r.dropped_ours,r.created,managed());
        return 0;
    }
    if(!strcmp(c,"check")&&argc>=4) {
        RuntimeInfo i;int rc=runtime_check(argv[2],(unsigned)atoi(argv[3]),&i);
        printf("{\"rc\":%d,\"status\":%d,\"version\":\"%s\",\"caps\":%u,\"files\":%u,\"bad\":%u,\"exec_fixed\":%u,\"bytes\":%llu,\"managed_end\":%llu}\n",
               rc,i.status,i.version,i.capabilities,i.files,i.bad_files,i.exec_fixed,(unsigned long long)i.bytes,managed());
        return 0;
    }
    if(!strcmp(c,"manifest")&&argc>=3) {
        char *doc=NULL;size_t n=0;if(runtime_read_file(argv[2],RUNTIME_MANIFEST_LIMIT,&doc,&n)) return 3;
        RuntimeInfo i;int rc=runtime_manifest_parse(doc,n,&i);memory_free(doc);
        printf("{\"rc\":%d,\"version\":\"%s\",\"caps\":%u,\"files\":%u,\"bytes\":%llu,\"gbe\":\"%s\",\"hud_xl\":%u,\"stall_hint\":%u,\"pad_switch\":%u,\"steam_online\":%u,\"debug_registers\":%u}\n",rc,rc?"":i.version,i.capabilities,i.files,(unsigned long long)i.bytes,rc?"":i.gbe,(unsigned)i.hud_xl,(unsigned)i.stall_hint,(unsigned)i.pad_switch,(unsigned)i.steam_online,(unsigned)i.debug_registers);
        return 0;
    }
    if(!strcmp(c,"prefix")&&argc>=5) {
        /* prefix <template> <prefix> <version> [fail_at errno] [space|-] [cancel_after] */
        if(argc>=7) runtime_fail_at_for_test((unsigned)strtoul(argv[5],NULL,10),atoi(argv[6]));
        if(argc>=8&&strcmp(argv[7],"-")) app_paths_free_bytes_for_test(1,strtoull(argv[7],NULL,10));
        if(argc>=9) cancel_after=atoi(argv[8]);
        RuntimePrefixProgress p;errno=0;
        int rc=runtime_prefix_prepare(argv[2],argv[3],argv[4],progress,NULL,&p);int error=errno;
        printf("{\"rc\":%d,\"errno\":%d,\"total\":%u,\"done\":%u,\"reused\":%u,\"bytes_total\":%llu,\"bytes_done\":%llu,\"refreshed\":%d,\"already\":%d,\"calls\":%d,\"managed_end\":%llu}\n",
               rc,rc?error:0,p.files_total,p.files_done,p.reused,(unsigned long long)p.bytes_total,(unsigned long long)p.bytes_done,
               p.refreshed,p.already,progress_calls,managed());
        return 0;
    }
    if(!strcmp(c,"prefix-layout")&&argc>=6) {
        /* prefix-layout <template> <prefix> <version> <flags> [fail_at errno]: M1 thin prefixes */
        if(argc>=8) runtime_fail_at_for_test((unsigned)strtoul(argv[6],NULL,10),atoi(argv[7]));
        RuntimePrefixProgress p;errno=0;char tv[32];
        int rc=runtime_prefix_prepare_layout(argv[2],argv[3],argv[4],(unsigned)strtoul(argv[5],NULL,0),progress,NULL,&p);int error=errno;
        int thin=runtime_prefix_thin(argv[3],tv);
        printf("{\"rc\":%d,\"errno\":%d,\"total\":%u,\"done\":%u,\"refreshed\":%d,\"already\":%d,\"thin\":%d,\"stamp_thin\":%d,\"thin_version\":\"%s\",\"managed_end\":%llu}\n",
               rc,rc?error:0,p.files_total,p.files_done,p.refreshed,p.already,p.thin,thin,tv,managed());
        return 0;
    }
    if(!strcmp(c,"base")&&argc>=5) {
        /* base <template> <base_root> <version> [fail_at errno] [space|-]: the runtime's base layer */
        if(argc>=7) runtime_fail_at_for_test((unsigned)strtoul(argv[5],NULL,10),atoi(argv[6]));
        if(argc>=8&&strcmp(argv[7],"-")) app_paths_free_bytes_for_test(1,strtoull(argv[7],NULL,10));
        RuntimePrefixProgress p;errno=0;
        int rc=runtime_base_install(argv[2],argv[3],argv[4],progress,NULL,&p);int error=errno;
        printf("{\"rc\":%d,\"errno\":%d,\"total\":%u,\"done\":%u,\"reused\":%u,\"already\":%d,\"ready\":%d,\"managed_end\":%llu}\n",
               rc,rc?error:0,p.files_total,p.files_done,p.reused,p.already,runtime_base_ready(argv[3],argv[4]),managed());
        return 0;
    }
    if(!strcmp(c,"base-bg")&&argc>=6) {
        /* base-bg <template> <base_root> <version> <scenario> [delay_ms] [fail_at errno] [sha|-]: O11 background job + a launch's
         * runtime_base_shared. Scenarios: concurrent (the launch waits for a running job), cancel-wait (the launch gives up
         * waiting, the job goes on), fail (the job fails, the launch resumes), stop (teardown cancels the job, the launch
         * resumes), twice (a second start while one runs), alone (the job only), skip (a runtime folder that is not one). */
        const char *t=argv[2],*b=argv[3],*v=argv[4],*sc=argv[5];
        if(argc>=7) runtime_base_delay_for_test((unsigned)atoi(argv[6]));
        if(argc>=9&&strcmp(argv[7],"0")) runtime_fail_at_for_test((unsigned)strtoul(argv[7],NULL,10),atoi(argv[8]));
        const char *sha=argc>=10&&strcmp(argv[9],"-")?argv[9]:NULL;
        int start=-2,start2=-2,rc=-2,error=0,waited=-1,busy=0;RuntimePrefixProgress p;memset(&p,0,sizeof(p));RuntimeBaseJob j;memset(&j,0,sizeof(j));
        if(!strcmp(sc,"skip")){start=runtime_base_background_start(t,v,"0000000000000000000000000000000000000000000000000000000000000000");j=bg_wait_end();}
        else if(!strcmp(sc,"closed")){runtime_base_background_stop();start=runtime_base_background_start_paths(t,b,v,sha);error=errno;runtime_base_background_status(&j);}
        else {
            start=runtime_base_background_start_paths(t,b,v,sha);
            if(!strcmp(sc,"twice")){start2=runtime_base_background_start_paths(t,b,v,sha);j=bg_wait_end();}
            else if(!strcmp(sc,"alone")||!strcmp(sc,"fail")){j=bg_wait_end();}
            else if(!strcmp(sc,"stop")){busy=bg_wait_busy();usleep(30000);runtime_base_background_stop();runtime_base_background_status(&j);}
            else {
                busy=bg_wait_busy();
                if(!strcmp(sc,"cancel-wait")) cancel_after=2;
                errno=0;rc=runtime_base_shared(t,b,v,wait_progress,NULL,&p,&waited);error=rc?errno:0;
                j=bg_wait_end();
            }
            if(!strcmp(sc,"fail")||!strcmp(sc,"stop")){cancel_after=0;errno=0;rc=runtime_base_shared(t,b,v,wait_progress,NULL,&p,&waited);error=rc?errno:0;}
        }
        runtime_base_background_stop();
        printf("{\"start\":%d,\"start2\":%d,\"busy\":%d,\"rc\":%d,\"errno\":%d,\"waited\":%d,\"already\":%d,\"done\":%u,\"reused\":%u,"
               "\"state\":%d,\"job_errno\":%d,\"job_busy\":%d,\"version\":\"%s\",\"ready\":%d,\"wait_calls\":%d,\"wait_total\":%llu,\"diag\":",
               start,start2,busy,rc,error,waited,p.already,p.files_done,p.reused,j.state,j.error,j.busy,j.version,runtime_base_ready(b,v),
               progress_calls,(unsigned long long)wait_seen_total);
        print_base_diag();printf(",\"managed_end\":%llu}\n",managed());
        return 0;
    }
    if(!strcmp(c,"pathok")&&argc>=3) {   /* pathok <limit> <path>...: runtime_profile_path_ok */
        printf("[");for(int i=3;i<argc;++i)printf("%s%d",i>3?",":"",runtime_profile_path_ok(argv[i],(size_t)atoi(argv[2])));printf("]\n");return 0;
    }
    if(!strcmp(c,"stalltextok")&&argc>=3) {   /* stalltextok <key> <text>...: runtime_stall_text_ok (runtime .20) */
        printf("[");for(int i=3;i<argc;++i)printf("%s%d",i>3?",":"",runtime_stall_text_ok((unsigned)atoi(argv[2]),argv[i]));printf("]\n");return 0;
    }
    if(!strcmp(c,"urltextok")&&argc>=3) {   /* urltextok <key> <text>...: runtime_url_text_ok (runtime .20 R2) */
        printf("[");for(int i=3;i<argc;++i)printf("%s%d",i>3?",":"",runtime_url_text_ok((unsigned)atoi(argv[2]),argv[i]));printf("]\n");return 0;
    }
    if(!strcmp(c,"urlkeys")) {printf("{\"keys\":[");for(unsigned i=0;i<RUNTIME_URL_TEXTS;++i)printf("%s\"%s\"",i?",":"",runtime_url_text_keys[i]);printf("]}\n");return 0;}
    if(!strcmp(c,"stallkeys")) {printf("{\"keys\":[");for(unsigned i=0;i<RUNTIME_STALL_TEXTS;++i)printf("%s\"%s\"",i?",":"",runtime_stall_text_keys[i]);printf("]}\n");return 0;}
    if(!strcmp(c,"overlaykeys")) {printf("{\"keys\":[");for(unsigned i=0;i<RUNTIME_OVERLAY_TEXTS;++i)printf("%s\"%s\"",i?",":"",runtime_overlay_text_keys[i]);printf("]}\n");return 0;}
    if(!strcmp(c,"thinbase")) {   /* thinbase <relative>...: runtime_thin_base_file */
        printf("[");for(int i=2;i<argc;++i)printf("%s%d",i>2?",":"",runtime_thin_base_file(argv[i]));printf("]\n");return 0;
    }
    if(!strcmp(c,"steamclient")&&argc>=3) {   /* steamclient <prefix> [client32 client64 pid]: user.reg ActiveProcess key */
        int rc=runtime_prefix_steamclient(argv[2],argc>=6?argv[3]:NULL,argc>=6?argv[4]:NULL,argc>=6?(uint32_t)strtoul(argv[5],NULL,0):0);
        printf("{\"rc\":%d,\"errno\":%d,\"managed_end\":%llu}\n",rc,rc<0?errno:0,managed());return 0;
    }
    if(!strcmp(c,"registry")&&argc>=5) {   /* registry <prefix> <fragment> <stamp>: merge a .reg fragment into system.reg */
        int rc=runtime_prefix_registry(argv[2],argv[3],argv[4]);
        printf("{\"rc\":%d,\"errno\":%d,\"managed_end\":%llu}\n",rc,rc<0?errno:0,managed());return 0;
    }
    if(!strcmp(c,"cjk-registry")&&argc==4) {
        int rc=runtime_prefix_cjk_registry(argv[2],argv[3]);
        printf("{\"rc\":%d,\"errno\":%d,\"managed_end\":%llu}\n",rc,rc<0?errno:0,managed());return 0;
    }
    if(!strcmp(c,"regset")&&argc>=4) {   /* regset <prefix> <hive> <key> <name|-> <data|-> ...: runtime_prefix_reg_set (A21/A24) */
        RuntimeRegValue v[RUNTIME_REG_VALUES];unsigned n=0;
        for(int i=4;i+2<argc&&n<RUNTIME_REG_VALUES;i+=3,++n){v[n].key=argv[i];v[n].name=strcmp(argv[i+1],"-")?argv[i+1]:NULL;v[n].data=strcmp(argv[i+2],"-")?argv[i+2]:NULL;}
        int rc=runtime_prefix_reg_set(argv[2],argv[3],n?v:NULL,n);
        printf("{\"rc\":%d,\"errno\":%d,\"managed_end\":%llu}\n",rc,rc<0?errno:0,managed());return 0;
    }
    if(!strcmp(c,"regsz")) {   /* regsz <text>...: runtime_reg_sz */
        printf("{\"data\":[");
        for(int i=2;i<argc;++i){char out[64];int rc=runtime_reg_sz(out,sizeof(out),argv[i]);printf("%s",i>2?",":"");if(rc)printf("null");else{printf("\"");for(char *q=out;*q;++q)printf(*q=='"'||*q=='\\'?"\\%c":"%c",*q);printf("\"");}}
        printf("]}\n");return 0;
    }
    if(!strcmp(c,"processors")&&argc>=4) {   /* processors <prefix> <count> [name family model stepping mhz]: CentralProcessor keys */
        RuntimeCpu cpu;runtime_cpu_describe(&cpu);
        if(argc>=9){snprintf(cpu.name,sizeof(cpu.name),"%s",argv[4]);cpu.family=(unsigned)atoi(argv[5]);cpu.model=(unsigned)atoi(argv[6]);cpu.stepping=(unsigned)atoi(argv[7]);cpu.mhz=(unsigned)atoi(argv[8]);}
        int rc=runtime_prefix_processors(argv[2],&cpu,(unsigned)atoi(argv[3]));
        printf("{\"rc\":%d,\"errno\":%d,\"name\":\"%s\",\"family\":%u,\"model\":%u,\"mhz\":%u,\"managed_end\":%llu}\n",rc,rc<0?errno:0,cpu.name,cpu.family,cpu.model,cpu.mhz,managed());return 0;
    }
    if(!strcmp(c,"computername")&&argc>=3) {   /* computername <prefix>: ActiveComputerName into system.reg */
        int rc=runtime_prefix_computer_name(argv[2]);
        printf("{\"rc\":%d,\"errno\":%d,\"managed_end\":%llu}\n",rc,rc<0?errno:0,managed());return 0;
    }
    if(!strcmp(c,"stamp")&&argc>=3) {
        char v[32];int rc=runtime_prefix_stamp(argv[2],v);
        printf("{\"rc\":%d,\"version\":\"%s\"}\n",rc,rc?"":v);return 0;
    }
    if(!strcmp(c,"sha256")&&argc>=3) {
        char *doc=NULL;size_t n=0;if(runtime_read_file(argv[2],1<<26,&doc,&n)) return 3;
        unsigned char d[32];char hex[65];
        /* Streamed in uneven pieces to exercise block boundaries. */
        RuntimeSha256 s;runtime_sha256_init(&s);
        for(size_t at=0,step=1;at<n;at+=step,step=step*3%97+1) runtime_sha256_update(&s,doc+at,at+step>n?n-at:step);
        runtime_sha256_final(&s,d);runtime_sha256_hex(d,hex);
        unsigned char d2[32];char hex2[65];runtime_sha256(doc,n,d2);runtime_sha256_hex(d2,hex2);
        memory_free(doc);
        printf("{\"stream\":\"%s\",\"oneshot\":\"%s\"}\n",hex,hex2);return 0;
    }
    if(!strcmp(c,"json")&&argc>=3) {
        /* json <file> [key ...] (array index as #n). Prints validity and the addressed value. */
        char *doc=NULL;size_t n=0;if(runtime_read_file(argv[2],1<<22,&doc,&n)) return 3;
        int valid=runtime_json_validate(doc,n)==0;size_t at=0;int found=valid;
        for(int i=3;found&&i<argc;++i) {
            if(argv[i][0]=='#') {
                size_t cursor=at,item=0;int index=atoi(argv[i]+1),k=0;found=0;
                while(runtime_json_next(doc,n,&cursor,&item)==1){if(k++==index){at=item;found=1;break;}}
            } else found=runtime_json_find(doc,n,at,argv[i],&at)==0;
        }
        char text[512]="";uint64_t u=0;int b=0;
        int is_string=found&&!runtime_json_string(doc,n,at,text,sizeof(text));
        int is_u64=found&&!runtime_json_u64(doc,n,at,&u),is_bool=found&&!runtime_json_bool(doc,n,at,&b);
        printf("{\"valid\":%d,\"found\":%d,\"string\":%d,\"u64\":%d,\"bool\":%d,\"value\":%llu,\"flag\":%d,\"text_hex\":\"",valid,found,is_string,is_u64,is_bool,(unsigned long long)u,b);
        for(const unsigned char *p=(const unsigned char *)text;is_string&&*p;++p) printf("%02x",*p);
        printf("\"}\n");memory_free(doc);return 0;
    }
    if(!strcmp(c,"json-put")&&argc>=3) {
        char raw[256];set_text(raw,sizeof(raw),argv[2]);unescape(raw);
        char out[1024];size_t used=0;int rc=runtime_json_put_string(out,sizeof(out),&used,raw);
        if(!rc) fwrite(out,1,used,stdout);
        printf("\n");return rc?1:0;
    }
    if(!strcmp(c,"dllset")&&argc>=6) {
        /* runtime_dll_overrides_set(text, capacity, dll, order) */
        char text[1024];set_text(text,sizeof(text),argv[2]);size_t cap=(size_t)atoi(argv[3]);if(cap>sizeof(text))cap=sizeof(text);
        errno=0;int rc=runtime_dll_overrides_set(text,cap,argv[4],argv[5]);
        printf("{\"rc\":%d,\"errno\":%d,\"text\":\"%s\"}\n",rc,rc?errno:0,text);return 0;
    }
    if(!strcmp(c,"winpath")&&argc>=4) {
        char out[300];int rc=runtime_windows_path(argv[2],strcmp(argv[3],"-")?argv[3]:NULL,out,sizeof(out));
        printf("{\"rc\":%d,\"path\":\"",rc);
        for(char *p=out;!rc&&*p;++p) printf(*p=='\\'?"\\\\":"%c",*p);
        printf("\"}\n");return 0;
    }
    if(!strcmp(c,"keys")) {
        for(int i=2;i<argc;++i) printf("%s%d",i>2?" ":"",runtime_key_valid(argv[i]));
        printf("\n");return 0;
    }
    if(!strcmp(c,"atomic")&&argc>=5) {
        /* atomic <path> <content> <mode-octal> [fail_at errno] */
        if(argc>=7) runtime_fail_at_for_test((unsigned)strtoul(argv[5],NULL,10),atoi(argv[6]));
        int rc=runtime_write_atomic(argv[2],argv[3],strlen(argv[3]),(unsigned)strtoul(argv[4],NULL,8));
        printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc<0?errno:0);return 0;
    }
    if(!strcmp(c,"read")&&argc>=4) {
        char *doc=NULL;size_t n=0;int rc=runtime_read_file(argv[2],(size_t)strtoul(argv[3],NULL,10),&doc,&n);
        int error=rc<0?errno:0;memory_free(doc);
        printf("{\"rc\":%d,\"errno\":%d,\"size\":%zu,\"managed_end\":%llu}\n",rc,error,n,managed());return 0;
    }
    return 2;
}
