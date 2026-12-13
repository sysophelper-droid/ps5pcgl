/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness of src/app_update.c (tests/test_app_update.py). release_fetch_* are stubbed: the API answer comes from a
 * file, downloads copy <assets>/<asset name> (SHA-256 and size checked like the real one), unzip runs /usr/bin/unzip. */
#include "app_update.h"
#include "app_paths.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "release_fetch.h"
#include "runtime_prospero.h"
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}

static const char *stub_json,*stub_assets;static int stub_status=200,api_gets,downloads,unzips;static char last_path[512];
int release_fetch_get(const char *host,const char *path,size_t limit,atomic_int *cancel,char **body,size_t *length,int *status){
    (void)cancel;++api_gets;*body=NULL;*length=0;*status=0;
    if(strcmp(host,RELEASE_FETCH_API_HOST)||!strstr(path,"/releases?per_page=")||strstr(path,"latest"))return RELEASE_FETCH_E_ARG;
    if(!stub_json)return RELEASE_FETCH_E_NET;
    *status=stub_status;if(stub_status!=200)return RELEASE_FETCH_E_HTTP;
    int r=runtime_read_file(stub_json,limit,body,length);
    if(r<0&&errno==EFBIG)return RELEASE_FETCH_E_SIZE;
    return r?RELEASE_FETCH_E_IO:0;
}
void release_fetch_free(void *p){memory_free(p);}
void release_fetch_test_override(const char *ip,unsigned port){(void)ip;(void)port;}
int release_fetch_download(const char *host,const char *path,const char *dest_path,uint64_t expected_size,const char sha256_hex[65],
                           atomic_int *cancel,ReleaseFetchProgress progress,void *ctx,int *status){
    (void)cancel;++downloads;snprintf(last_path,sizeof(last_path),"%s",path);*status=200;
    if(strcmp(host,RELEASE_FETCH_HOST)||path[0]!='/')return RELEASE_FETCH_E_ARG;
    const char *name=strrchr(path,'/')+1;char src[1024];snprintf(src,sizeof(src),"%s/%s",stub_assets,name);
    char *data=NULL;size_t n=0;if(runtime_read_file(src,1u<<30,&data,&n)){*status=404;return RELEASE_FETCH_E_HTTP;}
    unsigned char d[32];char hex[65];runtime_sha256(data,n,d);runtime_sha256_hex(d,hex);
    int rc=expected_size&&expected_size!=n?RELEASE_FETCH_E_SIZE:strcmp(hex,sha256_hex)?RELEASE_FETCH_E_DIGEST:0;
    if(!rc&&runtime_write_atomic(dest_path,data,n,0644)<0)rc=RELEASE_FETCH_E_IO;
    if(!rc&&progress)progress(ctx,n,n);
    memory_free(data);return rc;
}
int release_fetch_unzip(const char *zip_path,const char *dest_dir,uint64_t max_total,unsigned max_entries,atomic_int *cancel,
                        ReleaseFetchProgress progress,void *ctx,unsigned *files){
    (void)max_total;(void)max_entries;(void)cancel;(void)progress;(void)ctx;++unzips;*files=0;
    if(app_paths_mkdirs(dest_dir,0755))return RELEASE_FETCH_E_IO;
    char *argv[]={"/usr/bin/unzip","-q","-o",(char*)zip_path,"-d",(char*)dest_dir,NULL};pid_t pid;int st=0;
    if(posix_spawn(&pid,argv[0],NULL,NULL,argv,environ)||waitpid(pid,&st,0)<0)return RELEASE_FETCH_E_IO;
    if(!WIFEXITED(st)||WEXITSTATUS(st))return RELEASE_FETCH_E_ZIP;
    /* A link inside the package (what a hostile unzip could leave): the validation must refuse it. */
    const char *link=getenv("APP_UPDATE_STUB_LINK");char lp[1024];
    if(link){snprintf(lp,sizeof(lp),"%s/PPSA99587/%s",dest_dir,link);if(symlink("/etc/passwd",lp))return RELEASE_FETCH_E_IO;}
    return 0;
}

static void print_info(int rc,const AppUpdateInfo *i){
    char notes[8192];size_t used=0;notes[0]='\0';
    if(runtime_json_put_string(notes,sizeof(notes),&used,i->notes))snprintf(notes,sizeof(notes),"null");else notes[used]='\0';
    printf("{\"rc\":%d,\"version\":\"%s\",\"tag\":\"%s\",\"asset\":\"%s\",\"path\":\"%s\",\"size\":%llu,\"sha256\":\"%s\",\"prerelease\":%d,"
           "\"current\":\"%s\",\"notes_truncated\":%d,\"notes\":%s,\"gets\":%d}\n",rc,i->version,i->tag,i->asset,i->path,
           (unsigned long long)i->size,i->sha256,i->prerelease,i->current,i->notes_truncated,notes,api_gets);
}
static void progress(void *ctx,int stage,uint64_t done,uint64_t total){(void)done;(void)total;unsigned *mask=ctx;*mask|=1u<<stage;}

int main(int argc,char **argv){
    if(argc<2)return 2;
    const char *cmd=argv[1];
    app_paths_free_bytes_for_test(1,APP_PATHS_CONSOLE_RESERVE+(8ull<<30));
    if(!strcmp(cmd,"version")||!strcmp(cmd,"content")){
        uint32_t v=0;int rc=!strcmp(cmd,"version")?app_update_parse_version(argv[2],&v):app_update_parse_content_version(argv[2],&v);
        char f[16];app_update_format_version(v,f);printf("{\"rc\":%d,\"packed\":%u,\"text\":\"%s\"}\n",rc,v,f);return 0;
    }
    if(!strcmp(cmd,"select")&&argc==5){
        char *s=NULL;size_t n=0;uint32_t base=0;AppUpdateInfo info;
        if(runtime_read_file(argv[2],64u<<20,&s,&n)<0||app_update_parse_version(argv[4],&base))return 3;
        int rc=app_update_select(s,n,atoi(argv[3]),base,&info);print_info(rc,&info);memory_free(s);return 0;
    }
    if(argc<4)return 2;
    app_update_set_dirs_for_test(argv[2],argv[3]);
    if(!strcmp(cmd,"check")&&argc>=8){   /* check app work json channel status force t1 [t2 ...] */
        stub_json=strcmp(argv[4],"-")?argv[4]:NULL;stub_status=atoi(argv[6]);int force=atoi(argv[7]);AppUpdateInfo info;memset(&info,0,sizeof(info));int rc=0;
        for(int k=8;k<argc;++k){app_update_set_clock_for_test(atoll(argv[k]));rc=app_update_check(atoi(argv[5]),force,&info);printf("%d ",rc);}
        printf("\n");print_info(rc,&info);return 0;
    }
    if(!strcmp(cmd,"install")&&argc>=7){  /* install app work json assets channel [crash_at] [free_gib] [cancel] */
        stub_json=argv[4];stub_assets=argv[5];AppUpdateInfo info;memset(&info,0,sizeof(info));unsigned mask=0;atomic_int cancel=0;
        int c=app_update_check(atoi(argv[6]),0,&info);
        if(argc>8&&atoi(argv[8])>=0)app_paths_free_bytes_for_test(1,APP_PATHS_CONSOLE_RESERVE+((uint64_t)atoi(argv[8])<<20));
        if(argc>9)atomic_store(&cancel,atoi(argv[9]));
        if(argc>7)app_update_crash_at_for_test((unsigned)atoi(argv[7]));
        int rc=c?c:app_update_install(&info,&cancel,progress,&mask);
        AppUpdateStatus st;app_update_last_status(&st);
        printf("{\"check\":%d,\"rc\":%d,\"stage\":%d,\"error\":%d,\"fetch\":%d,\"downloads\":%d,\"unzips\":%d,\"mask\":%u,\"path\":\"%s\"}\n",
               c,rc,st.stage,st.error,st.fetch,downloads,unzips,mask,last_path);
        return 0;
    }
    if(!strcmp(cmd,"install_info")&&argc>=6){  /* install with a hand-made info: app work assets version [sha] */
        AppUpdateInfo info;memset(&info,0,sizeof(info));stub_assets=argv[4];
        snprintf(info.version,sizeof(info.version),"%s",argv[5]);snprintf(info.tag,sizeof(info.tag),"v%s",argv[5]);
        /* APP_UPDATE_INFO_PRE: info.prerelease; APP_UPDATE_INFO_ASSET: asset name instead of PPSA99587-<version>.zip */
        const char *pre=getenv("APP_UPDATE_INFO_PRE"),*an=getenv("APP_UPDATE_INFO_ASSET");info.prerelease=pre&&atoi(pre);
        if(an)snprintf(info.asset,sizeof(info.asset),"%s",an);else snprintf(info.asset,sizeof(info.asset),"PPSA99587-%s.zip",argv[5]);
        snprintf(info.path,sizeof(info.path),"/%s/%s/releases/download/v%s/%s",RELEASE_FETCH_OWNER,RELEASE_FETCH_REPO,argv[5],info.asset);
        char p[1024];snprintf(p,sizeof(p),"%s/%s",argv[4],info.asset);
        char *s=NULL;size_t n=0;if(runtime_read_file(p,1u<<30,&s,&n))return 3;
        unsigned char d[32];runtime_sha256(s,n,d);runtime_sha256_hex(d,info.sha256);info.size=n;memory_free(s);
        if(argc>6)snprintf(info.sha256,sizeof(info.sha256),"%s",argv[6]);
        if(argc>7)snprintf(info.path,sizeof(info.path),"%s",argv[7]);
        int rc=app_update_install(&info,NULL,NULL,NULL);AppUpdateStatus st;app_update_last_status(&st);
        printf("{\"rc\":%d,\"stage\":%d,\"fetch\":%d,\"downloads\":%d}\n",rc,st.stage,st.fetch,downloads);return 0;
    }
    if(!strcmp(cmd,"resume")){int rc=app_update_resume_on_start();printf("{\"rc\":%d,\"failures\":%d,\"folder\":%u}\n",rc,app_update_resume_failures(),app_update_folder_version());return 0;}
    if(!strcmp(cmd,"rollback")){
        if(argc>4)app_update_crash_at_for_test((unsigned)atoi(argv[4]));
        unsigned mask=0;int rc=app_update_rollback(NULL,progress,&mask);AppUpdateStatus st;app_update_last_status(&st);
        printf("{\"rc\":%d,\"stage\":%d,\"mask\":%u}\n",rc,st.stage,mask);return 0;
    }
    if(!strcmp(cmd,"prev")){char v[16];int rc=app_update_prev_version(v);printf("{\"rc\":%d,\"version\":\"%s\",\"installed\":%u}\n",rc,v,app_update_installed_version());return 0;}
    return 2;
}
