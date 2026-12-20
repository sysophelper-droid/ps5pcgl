/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for src/release_fetch.c and src/runtime_fetch.c (ASan/UBSan), driven by tests/test_runtime_fetch.py.
 * Prints one JSON line per command, then {"memory_current":N}. Plain HTTP to a local fake server (RELEASE_FETCH_TEST). */
#include "app_paths.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "release_fetch.h"
#include "runtime_fetch.h"
#include "runtime_prospero.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int diag_events[64][3];static unsigned diag_count;
void diag_emit(diag_event event,int result,int error)
{
    if((event==DIAG_RUNTIME_STAGE||event==DIAG_RUNTIME_FAILED)&&diag_count<64){diag_events[diag_count][0]=event==DIAG_RUNTIME_FAILED;diag_events[diag_count][1]=result;diag_events[diag_count++][2]=error;}
}
static atomic_int cancel;static unsigned long long cancel_after,progress_calls,last_done,last_total;
static int stages[32];static unsigned stage_count;
static void on_progress(void *ctx,uint64_t done,uint64_t total)
{
    (void)ctx;progress_calls++;last_done=done;last_total=total;
    if(cancel_after&&done>=cancel_after)atomic_store(&cancel,1);
}
static int part_log[16];static unsigned part_count;   /* 1.4.3: RuntimeFetchJob.part calls, in order */
static void on_part(void *ctx,int p){(void)ctx;if(part_count<16)part_log[part_count++]=p;}
static void on_stage(void *ctx,int s){(void)ctx;if(stage_count<32)stages[stage_count++]=s;if(cancel_after==1000000000ull+(unsigned)s)atomic_store(&cancel,1);}
static unsigned long long managed(void){MemoryStats m;memory_stats(&m);return (unsigned long long)m.current;}
static char *slurp(const char *path,size_t *n)
{
    FILE *f=fopen(path,"rb");if(!f)return NULL;
    char *b=malloc(1<<20);*n=fread(b,1,(1<<20)-1,f);b[*n]=0;fclose(f);return b;
}
/* Pin from a key=value file written by the test. */
static RuntimeFetchPin pin;static char pin_text[13][128];
static int load_pin(const char *path)
{
    if(!strcmp(path,"-")){runtime_fetch_pin_for_test(NULL);pin=*runtime_fetch_pin();return 0;}   /* "-": the built-in pin (runtime_pin_data.h) */
    size_t n;char *b=slurp(path,&n);if(!b)return -1;
    unsigned k=0;
    for(char *line=strtok(b,"\n");line;line=strtok(NULL,"\n")){
        char *eq=strchr(line,'=');if(!eq)continue;*eq=0;const char *v=eq+1;
        if(!strcmp(line,"zip_size"))pin.zip_size=strtoull(v,NULL,10);
        else if(!strcmp(line,"unpacked"))pin.unpacked=strtoull(v,NULL,10);
        else if(!strcmp(line,"entries"))pin.entries=(unsigned)strtoul(v,NULL,10);
        else if(!strcmp(line,"files"))pin.files=(unsigned)strtoul(v,NULL,10);
        else if(!strcmp(line,"template_zip_size"))pin.template_size=strtoull(v,NULL,10);
        else if(!strcmp(line,"template_unpacked"))pin.template_unpacked=strtoull(v,NULL,10);
        else if(!strcmp(line,"template_entries"))pin.template_entries=(unsigned)strtoul(v,NULL,10);
        else if(!strcmp(line,"template_files"))pin.template_files=(unsigned)strtoul(v,NULL,10);
        else if(k<13){
            snprintf(pin_text[k],sizeof(pin_text[k]),"%s",v);const char *s=pin_text[k++];
            if(!strcmp(line,"version"))pin.version=s;else if(!strcmp(line,"zip"))pin.zip=s;else if(!strcmp(line,"zip_sha256"))pin.zip_sha256=s;
            else if(!strcmp(line,"manifest_sha256"))pin.manifest_sha256=s;else if(!strcmp(line,"gbe"))pin.gbe=s;else if(!strcmp(line,"gbe_sha256"))pin.gbe_sha256=s;
            else if(!strcmp(line,"template_zip"))pin.template_zip=s;else if(!strcmp(line,"template_zip_sha256"))pin.template_sha256=s;
            else if(!strcmp(line,"template_manifest_sha256"))pin.template_manifest_sha256=s;else if(!strcmp(line,"manifest"))pin.manifest=s;
        }
    }
    free(b);runtime_fetch_pin_for_test(&pin);return 0;
}
static void print_status(const RuntimeFetchStatus *s)
{
    printf("\"state\":%d,\"problem\":%d,\"files\":%u,\"bad_files\":%u,\"exec_fixed\":%u,\"bytes\":%llu,\"gbe_ok\":%d",s->state,s->problem,s->files,s->bad_files,s->exec_fixed,(unsigned long long)s->bytes,s->gbe_ok);
    printf(",\"runtime_state\":%d,\"template_state\":%d,\"template_files\":%u,\"template_bad\":%u",s->runtime_state,s->template_state,s->template_files,s->template_bad);
}
static void print_needed(void){uint64_t d=0,u=0;runtime_fetch_needed(&d,&u);printf(",\"need_download\":%llu,\"need_unpacked\":%llu",(unsigned long long)d,(unsigned long long)u);}
static void print_diag(void)
{
    printf(",\"diag\":[");
    for(unsigned i=0;i<diag_count;++i)printf("%s[%d,%d,%d]",i?",":"",diag_events[i][0],diag_events[i][1],diag_events[i][2]);
    printf("]");
}

int main(int argc,char **argv)
{
    if(argc<2)return 2;
    atomic_init(&cancel,0);
    const char *env=getenv("RF_FREE_BYTES");if(env)app_paths_free_bytes_for_test(1,strtoull(env,NULL,10));
    env=getenv("RF_CANCEL_AFTER");if(env)cancel_after=strtoull(env,NULL,10);
    env=getenv("RF_TIMING");if(env){unsigned a=0,b=0,c=0;if(sscanf(env,"%u,%u,%u",&a,&b,&c)==3)release_fetch_test_timing(a,b,c);}
    const char *cmd=argv[1];
    if(!strcmp(cmd,"builtin")&&argc==2){
        /* the pin compiled in (runtime_pin_data.h, or a header given with -include) */
        const RuntimeFetchPin *b=runtime_fetch_pin();char path[512]="";(void)runtime_fetch_url_path(path,sizeof(path));
        printf("{\"version\":\"%s\",\"manifest\":\"%s\",\"zip\":\"%s\",\"url\":\"%s\"}\n",b->version,b->manifest?b->manifest:"(null)",b->zip,path);
    } else if(!strcmp(cmd,"get")&&argc==7){
        /* get ip port host path limit */
        release_fetch_test_override(argv[2],(unsigned)atoi(argv[3]));
        char *body=NULL;size_t n=0;int status=0;
        int rc=release_fetch_get(argv[4],argv[5],(size_t)strtoull(argv[6],NULL,10),&cancel,&body,&n,&status);
        unsigned char d[32];char hex[65]="";if(body){runtime_sha256(body,n,d);runtime_sha256_hex(d,hex);}
        printf("{\"rc\":%d,\"status\":%d,\"length\":%zu,\"sha256\":\"%s\"}\n",rc,status,n,hex);
        release_fetch_free(body);
    } else if(!strcmp(cmd,"download")&&argc==9){
        /* download ip port host path dest size sha */
        release_fetch_test_override(argv[2],(unsigned)atoi(argv[3]));
        int status=0;
        int rc=release_fetch_download(argv[4],argv[5],argv[6],strtoull(argv[7],NULL,10),argv[8],&cancel,on_progress,NULL,&status);
        printf("{\"rc\":%d,\"status\":%d,\"progress_calls\":%llu,\"last_done\":%llu,\"last_total\":%llu}\n",rc,status,progress_calls,last_done,last_total);
    } else if(!strcmp(cmd,"unzip")&&argc==6){
        /* unzip zip dest max_total max_entries */
        unsigned files=0;
        int rc=release_fetch_unzip(argv[2],argv[3],strtoull(argv[4],NULL,10),(unsigned)strtoul(argv[5],NULL,10),&cancel,on_progress,NULL,&files);
        printf("{\"rc\":%d,\"files\":%u,\"last_done\":%llu,\"last_total\":%llu}\n",rc,files,last_done,last_total);
    } else if(!strcmp(cmd,"space")&&argc==4){
        printf("{\"rc\":%d}\n",release_fetch_space(argv[2],strtoull(argv[3],NULL,10)));
    } else if(!strcmp(cmd,"prefix")&&argc==5){
        /* prefix data_root pin prefix_dir: what game_launch.c stage 7 does with the installed template (its path from
         * app_paths, a folder, then runtime_prefix_prepare) - the launch preparation after a download from scratch. */
        app_paths_set_roots_for_test(argv[2],argv[2],NULL,NULL,NULL);
        if(load_pin(argv[3]))return 3;
        char tmpl[1024];struct stat st;RuntimePrefixProgress pp;memset(&pp,0,sizeof(pp));
        int built=app_paths_build(APP_PATH_TEMPLATE,0,pin.version,tmpl,sizeof(tmpl));
        int found=!built&&!stat(tmpl,&st)&&S_ISDIR(st.st_mode);
        int rc=found?runtime_prefix_prepare(tmpl,argv[4],pin.version,NULL,NULL,&pp):-2;
        printf("{\"found\":%d,\"rc\":%d,\"files\":%u,\"template\":\"%s\"}\n",found,rc,pp.files_total,built?"":tmpl);
        runtime_fetch_pin_for_test(NULL);
    } else if((!strcmp(cmd,"fetch")&&argc==7)||(!strcmp(cmd,"status")&&argc==5)){
        /* fetch ip port data_root pin flags | status data_root pin mode */
        int fetch=!strcmp(cmd,"fetch");const char *root=argv[fetch?4:2],*pinfile=argv[fetch?5:3];
        app_paths_set_roots_for_test(root,root,root,NULL,NULL);
        if(load_pin(pinfile))return 3;
        if(getenv("RUNTIME_FETCH_LEGACY_ROOT"))runtime_fetch_legacy_for_test(0);   /* the app's rule: legacy root = unavailable */
        if(fetch){
            release_fetch_test_override(argv[2],(unsigned)atoi(argv[3]));
            RuntimeFetchJob job;memset(&job,0,sizeof(job));job.flags=(unsigned)atoi(argv[6]);job.cancel=&cancel;job.progress=on_progress;job.stage=on_stage;job.part=on_part;
            RuntimeFetchReport r;int rc=runtime_fetch_run(&job,&r);
            char path[512]="",tpath[512]="";(void)runtime_fetch_url_path(path,sizeof(path));(void)runtime_fetch_template_url_path(tpath,sizeof(tpath));
            printf("{\"rc\":%d,\"stage\":%d,\"error\":%d,\"http_status\":%d,\"downloaded\":%d,\"parts\":%u,\"extracted\":%u,\"url\":\"%s\",\"template_url\":\"%s\",\"progress_last\":[%llu,%llu],\"stages\":[",
                   rc,r.stage,r.error,r.http_status,r.downloaded,r.parts,r.files,path,tpath,last_done,last_total);
            for(unsigned i=0;i<stage_count;++i)printf("%s%d",i?",":"",stages[i]);
            printf("],\"part_log\":[");for(unsigned i=0;i<part_count;++i)printf("%s%d",i?",":"",part_log[i]);
            printf("],\"before\":{");print_status(&r.before);printf("}");print_needed();print_diag();printf("}\n");
        } else {
            RuntimeFetchStatus s;int rc=runtime_fetch_status((unsigned)atoi(argv[4]),&s);
            printf("{\"rc\":%d,\"auto_error\":%d,",rc,runtime_fetch_auto_error());print_status(&s);print_needed();print_diag();printf("}\n");
        }
        runtime_fetch_pin_for_test(NULL);
    } else return 2;
    printf("{\"memory_current\":%llu}\n",managed());
    return 0;
}
