/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Private Wine runtime from a GitHub release: status, pinned download, staged extract, verify, atomic install | Prywatny runtime Wine z wydania GitHub: stan, przypięte pobieranie, rozpakowanie do staging, kontrola, podmiana atomowa */
#include "runtime_fetch.h"
#include "runtime_pin_data.h"
#include "app_paths.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "runtime_prospero.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PATH 1024
#define HASH_BUFFER (256u*1024u)
#define TREE_DEPTH 32
#define GBE_MANIFEST "gbe.json"
#define DIAG_BASE 1000          /* runtime.stage 1000+stage / 1010+state, runtime.failed 1000+stage (error = -code) */

static const RuntimeFetchPin builtin={RUNTIME_PIN_VERSION,RUNTIME_PIN_ZIP,RUNTIME_PIN_ZIP_SHA256,RUNTIME_PIN_MANIFEST_SHA256,
                                     RUNTIME_PIN_GBE,RUNTIME_PIN_GBE_SHA256,RUNTIME_PIN_ZIP_SIZE,RUNTIME_PIN_UNPACKED,RUNTIME_PIN_ENTRIES,RUNTIME_PIN_FILES};
static const RuntimeFetchPin *active=&builtin;
#ifdef RUNTIME_FETCH_TEST
void runtime_fetch_pin_for_test(const RuntimeFetchPin *pin){active=pin?pin:&builtin;}
static int legacy_root_for_test=1;   /* the host harness keeps app_paths' legacy kind with a test data root */
void runtime_fetch_legacy_for_test(int allowed){legacy_root_for_test=allowed;}
#define LEGACY_ALLOWED legacy_root_for_test
#else
#define LEGACY_ALLOWED 0
#endif
const RuntimeFetchPin *runtime_fetch_pin(void){return active;}

int runtime_fetch_url_path(char *out,size_t capacity)
{
    int n=snprintf(out,capacity,"/" RELEASE_FETCH_OWNER "/" RELEASE_FETCH_REPO "/releases/download/runtime-%s/%s",active->version,active->zip);
    return n<0||(size_t)n>=capacity?-1:0;
}
/* <data>-runtime (the parent of pw-<version>), a real folder or absent. */
static int runtime_root(char *out,size_t capacity)
{
    char dir[PATH];
    /* Only on /data: the legacy root (no grant) has no runtime to download into - "unavailable", not "missing". */
    if(app_paths_root_kind()!=APP_ROOT_DATA&&!LEGACY_ALLOWED)return -1;
    if(app_paths_build(APP_PATH_RUNTIME_PRIVATE,0,active->version,dir,sizeof(dir)))return -1;
    char *s=strrchr(dir,'/');if(!s||s==dir)return -1;*s=0;
    if(strlen(dir)>=capacity)return -1;
    strcpy(out,dir);return 0;
}
static int join(char *out,const char *a,const char *b){int n=snprintf(out,PATH,"%s/%s",a,b);return n<0||n>=PATH?-1:0;}

static int tree_count(const char *dir,unsigned depth,uint64_t *files);
/* ---- manifests ------------------------------------------------------------------------------ */
static int hex_of(const char *hex,unsigned char out[32])
{
    if(!hex||strlen(hex)!=64)return -1;
    for(unsigned i=0;i<64;++i){char c=hex[i];int v=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;if(v<0)return -1;out[i/2]=(unsigned char)(i&1?out[i/2]|v:v<<4);}
    return 0;
}
/* Reads dir/name (manifest limit) and compares its SHA-256 with the pinned hex. 0 equal, 1 absent, 2 differs, -1 I/O. */
static int manifest_load(const char *dir,const char *name,const char *pin_hex,char **doc,size_t *n)
{
    char path[PATH];unsigned char d[32],want[32];*doc=NULL;*n=0;
    if(join(path,dir,name)||hex_of(pin_hex,want))return -1;
    int rc=runtime_read_file(path,RUNTIME_MANIFEST_LIMIT,doc,n);
    if(rc)return rc==1?1:-1;
    runtime_sha256(*doc,*n,d);
    return memcmp(d,want,32)?2:0;
}
/* Every "files" entry of a parsed manifest: regular file, size, exec bit (repaired), and with full its SHA-256. */
static int verify_files(const char *dir,const char *doc,size_t n,int full,unsigned char *buffer,RuntimeFetchStatus *s,
                        atomic_int *cancel,ReleaseFetchProgress progress,void *ctx,uint64_t total,uint64_t *done)
{
    size_t v,cursor,item;int k;
    if(runtime_json_find(doc,n,0,"files",&v))return -1;
    cursor=v;
    while((k=runtime_json_next(doc,n,&cursor,&item))==1){
        char rel[513],hex[65],path[PATH];unsigned char want[32];uint64_t size=0;int exec=0,has_size,status=0;size_t at;struct stat st;
        if(cancel&&atomic_load(cancel))return RELEASE_FETCH_E_CANCELLED;
        if(runtime_json_find(doc,n,item,"path",&at)||runtime_json_string(doc,n,at,rel,sizeof(rel))||
           runtime_json_find(doc,n,item,"sha256",&at)||runtime_json_string(doc,n,at,hex,sizeof(hex))||hex_of(hex,want))return -1;
        has_size=!runtime_json_find(doc,n,item,"size",&at);if(has_size&&runtime_json_u64(doc,n,at,&size))return -1;
        if(!runtime_json_find(doc,n,item,"exec",&at)&&runtime_json_bool(doc,n,at,&exec))return -1;
        if(!strcmp(rel,RUNTIME_MANIFEST_NAME))continue;
        s->files++;
        /* Names were checked when the manifest was parsed (runtime_manifest_parse: relative, no "..", no backslash). */
        if(join(path,dir,rel))status=RUNTIME_STATUS_IO;
        else if(lstat(path,&st)||!S_ISREG(st.st_mode))status=RUNTIME_STATUS_FILE_MISSING;
        else if(has_size&&(uint64_t)st.st_size!=size)status=RUNTIME_STATUS_SIZE;
        else {
            if(exec&&(st.st_mode&0111)!=0111){if(!chmod(path,0755))s->exec_fixed++;else status=RUNTIME_STATUS_EXEC;}
            s->bytes+=(uint64_t)st.st_size;
            if(!status&&full){
                int fd=open(path,O_RDONLY|O_NOFOLLOW);RuntimeSha256 h;runtime_sha256_init(&h);unsigned char got[32];
                if(fd<0)status=RUNTIME_STATUS_IO;
                else {
                    for(;;){
                        ssize_t r=read(fd,buffer,HASH_BUFFER);if(r<0&&errno==EINTR)continue;if(r<0){status=RUNTIME_STATUS_IO;break;}if(!r)break;
                        runtime_sha256_update(&h,buffer,(size_t)r);*done+=(uint64_t)r;
                        if(cancel&&atomic_load(cancel)){close(fd);return RELEASE_FETCH_E_CANCELLED;}
                    }
                    close(fd);
                    if(progress)progress(ctx,*done,total);
                    runtime_sha256_final(&h,got);if(!status&&memcmp(got,want,32))status=RUNTIME_STATUS_HASH;
                }
            }
        }
        if(status){s->bad_files++;if(!s->problem)s->problem=status;}
    }
    return k<0?-1:0;
}
/* One manifest folder (pw-<version> or gbe/<tag>) against its pinned manifest. 0 good, 1 missing folder, 2 manifest
 * not the pinned one, 3 a file bad, <0 cancelled / I/O. */
static int verify_tree(const char *dir,const char *name,const char *pin_hex,int full,unsigned char *buffer,RuntimeFetchStatus *s,
                       atomic_int *cancel,ReleaseFetchProgress progress,void *ctx,uint64_t total,uint64_t *done)
{
    struct stat st;char *doc=NULL;size_t n=0;RuntimeInfo info;
    if(lstat(dir,&st)||!S_ISDIR(st.st_mode))return 1;
    int rc=manifest_load(dir,name,pin_hex,&doc,&n);
    if(rc==1){s->problem=s->problem?s->problem:RUNTIME_STATUS_MANIFEST;return 3;}
    if(rc<0)return RELEASE_FETCH_E_IO;
    if(rc==2){memory_free(doc);return 2;}
    if(runtime_manifest_parse(doc,n,&info)){memory_free(doc);s->problem=s->problem?s->problem:RUNTIME_STATUS_MANIFEST;return 3;}
    uint32_t bad=s->bad_files,listed=s->files;
    rc=verify_files(dir,doc,n,full,buffer,s,cancel,progress,ctx,total,done);
    memory_free(doc);
    if(rc==RELEASE_FETCH_E_CANCELLED)return rc;
    if(rc){s->problem=s->problem?s->problem:RUNTIME_STATUS_MANIFEST;return 3;}
    if(s->bad_files!=bad)return 3;
    if(full){
        /* Exact inventory: every file listed is there (above), so as many files as listed + the manifest means no others. */
        uint64_t found=0;
        if(tree_count(dir,0,&found)||found!=(uint64_t)(s->files-listed)+1){s->bad_files++;if(!s->problem)s->problem=RUNTIME_STATUS_MANIFEST;return 3;}
    }
    return 0;
}
static void recover(const char *root);
/* Regular files under dir (links, devices and other odd entries make it -1, like too deep a tree). */
static int tree_count(const char *dir,unsigned depth,uint64_t *files)
{
    if(depth>TREE_DEPTH)return -1;
    AppDir *d=app_dir_open(dir);if(!d)return -1;
    const char *e;int rc=0;char child[PATH];struct stat st;
    while((errno=0,e=app_dir_next(d,NULL))){
        if(!strcmp(e,".")||!strcmp(e,".."))continue;
        if(join(child,dir,e)||lstat(child,&st)){rc=-1;break;}
        if(S_ISREG(st.st_mode))++*files;
        else if(!S_ISDIR(st.st_mode)||tree_count(child,depth+1,files)){rc=-1;break;}
    }
    if(!e&&errno)rc=-1;
    app_dir_close(d);return rc;
}
static int gbe_dir(char *out,const char *root){char rel[96];int n=snprintf(rel,sizeof(rel),"runtime/gbe/%s",active->gbe);return n<0||n>=(int)sizeof(rel)?-1:join(out,root,rel);}

static int status_at(const char *root,unsigned mode,RuntimeFetchStatus *s,atomic_int *cancel,ReleaseFetchProgress progress,void *ctx)
{
    char pw[PATH],gbe[PATH],name[96];uint64_t done=0;memset(s,0,sizeof(*s));
    snprintf(name,sizeof(name),"pw-%s",active->version);
    if(join(pw,root,name)||gbe_dir(gbe,root))return -1;
    unsigned char *buffer=NULL;
    if(mode==RUNTIME_FETCH_FULL&&!(buffer=memory_alloc(HASH_BUFFER)))return RELEASE_FETCH_E_MEMORY;
    int rc=verify_tree(pw,RUNTIME_MANIFEST_NAME,active->manifest_sha256,mode==RUNTIME_FETCH_FULL,buffer,s,cancel,progress,ctx,active->unpacked,&done);
    if(rc<0){memory_free(buffer);return rc;}
    s->state=rc==0?RUNTIME_FETCH_STATE_OK:rc==1?RUNTIME_FETCH_STATE_MISSING:rc==2?RUNTIME_FETCH_STATE_OTHER:RUNTIME_FETCH_STATE_CORRUPT;
    if(rc!=1){
        int g=verify_tree(gbe,GBE_MANIFEST,active->gbe_sha256,mode==RUNTIME_FETCH_FULL,buffer,s,cancel,progress,ctx,active->unpacked,&done);
        if(g<0){memory_free(buffer);return g;}
        s->gbe_ok=!g;
        if(g&&s->state==RUNTIME_FETCH_STATE_OK)s->state=RUNTIME_FETCH_STATE_CORRUPT;
    }
    memory_free(buffer);return s->state;
}
/* ---- folders --------------------------------------------------------------------------------- */
/* Removes path and everything under it without following links (a link is unlinked itself). Our own names only. */
static int remove_tree(const char *path,unsigned depth)
{
    struct stat st;
    if(lstat(path,&st))return errno==ENOENT?0:-1;
    if(!S_ISDIR(st.st_mode))return unlink(path);
    if(depth>TREE_DEPTH){errno=ELOOP;return -1;}
    AppDir *d=app_dir_open(path);if(!d)return -1;
    const char *e;int rc=0;char child[PATH];
    while((errno=0,e=app_dir_next(d,NULL))){
        if(!strcmp(e,".")||!strcmp(e,".."))continue;
        if(join(child,path,e)||remove_tree(child,depth+1)){rc=-1;break;}
    }
    if(!e&&errno)rc=-1;
    int error=errno;app_dir_close(d);
    if(rc){errno=error;return -1;}
    return rmdir(path);
}
static int fsync_dir(const char *dir){int fd=open(dir,O_RDONLY);if(fd<0)return -1;int rc=fsync(fd);if(rc&&(errno==EINVAL||errno==ENOTSUP))rc=0;close(fd);return rc;}
/* fsync of every folder of a staged tree (its files were synced as they were written). */
static int fsync_tree(const char *dir,unsigned depth)
{
    if(depth>TREE_DEPTH)return -1;
    AppDir *d=app_dir_open(dir);if(!d)return -1;
    const char *e;int rc=0;char child[PATH];struct stat st;
    while((errno=0,e=app_dir_next(d,NULL))){
        if(!strcmp(e,".")||!strcmp(e,".."))continue;
        if(join(child,dir,e)||lstat(child,&st)){rc=-1;break;}
        if(S_ISDIR(st.st_mode)&&fsync_tree(child,depth+1)){rc=-1;break;}
    }
    if(!e&&errno)rc=-1;
    app_dir_close(d);
    return rc?rc:fsync_dir(dir);
}
static int exists(const char *path){struct stat st;return !lstat(path,&st);}

/* ---- one installer: in this process (busy) and on disk (lock file with this process's token) ---------------- */
static atomic_int busy;static char token[17];
static const char *process_token(void)
{
    if(!token[0]){
        unsigned char r[8];static const char x[]="0123456789abcdef";
        if(np_random(r,sizeof(r))){uint64_t v=(uint64_t)time(NULL)^((uint64_t)getpid()<<32);memcpy(r,&v,8);}
        for(int i=0;i<8;++i){token[2*i]=x[r[i]>>4];token[2*i+1]=x[r[i]&15];}token[16]=0;
    }
    return token;
}
/* 0 taken, RUNTIME_FETCH_E_BUSY when another job holds it. A lock file of another process run (the app restarted after
 * a crash; only one app runs at a time) is stale and taken over. */
static int lock_take(const char *root,char lock[PATH])
{
    int expected=0;
    if(!atomic_compare_exchange_strong(&busy,&expected,1))return RUNTIME_FETCH_E_BUSY;
    if(join(lock,root,".install-lock")){atomic_store(&busy,0);return RUNTIME_FETCH_E_ROOT;}
    const char *me=process_token();
    for(int tries=0;tries<2;++tries){
        int fd=open(lock,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0644);
        if(fd>=0){int ok=write(fd,me,16)==16&&!fsync(fd);close(fd);if(ok)return 0;(void)unlink(lock);break;}
        if(errno!=EEXIST)break;
        char other[17]={0};int in=open(lock,O_RDONLY|O_NOFOLLOW);
        if(in>=0){ssize_t n=read(in,other,16);(void)n;close(in);}
        if(!strcmp(other,me)){atomic_store(&busy,0);return RUNTIME_FETCH_E_BUSY;}
        if(unlink(lock))break;
    }
    atomic_store(&busy,0);return RELEASE_FETCH_E_IO;
}
static void lock_drop(const char *lock){(void)unlink(lock);atomic_store(&busy,0);}

/* ---- commit of the pair pw-<version> + runtime/gbe/<tag> ------------------------------------------------------ */
typedef struct {char pw[PATH],gbe[PATH],old_pw[PATH],old_gbe[PATH],journal[PATH],gbe_parent[PATH];} Pair;
static int pair_paths(const char *root,Pair *p)
{
    char name[128];
    snprintf(name,sizeof(name),"pw-%s",active->version);if(join(p->pw,root,name))return -1;
    snprintf(name,sizeof(name),".old-pw-%s",active->version);if(join(p->old_pw,root,name))return -1;
    snprintf(name,sizeof(name),".old-gbe-%s",active->gbe);if(join(p->old_gbe,root,name))return -1;
    snprintf(name,sizeof(name),".commit-%s",active->version);if(join(p->journal,root,name))return -1;
    return gbe_dir(p->gbe,root)||join(p->gbe_parent,root,"runtime/gbe");
}
/* One rule for both folders. With the journal (written before the first rename, removed once both renames are durable)
 * the commit did not finish: each folder goes back to what it was (its .old-* copy, or nothing when there was none).
 * Without it, a .old-* is either the old copy of a finished commit (dropped) or, if its folder is missing, the only
 * copy (renamed back). */
static void pair_recover(const char *root,const Pair *p)
{
    char text[32]={0};int had_pw=1,had_gbe=1,new_gbe=1;
    int fd=open(p->journal,O_RDONLY|O_NOFOLLOW);
    if(fd>=0){
        ssize_t n=read(fd,text,sizeof(text)-1);close(fd);
        if(n<0||sscanf(text,"%d %d %d",&had_pw,&had_gbe,&new_gbe)!=3){had_pw=had_gbe=new_gbe=1;}
        if(exists(p->old_pw)){(void)remove_tree(p->pw,0);(void)rename(p->old_pw,p->pw);}
        else if(!had_pw)(void)remove_tree(p->pw,0);
        if(new_gbe){
            if(exists(p->old_gbe)){(void)remove_tree(p->gbe,0);(void)rename(p->old_gbe,p->gbe);}
            else if(!had_gbe)(void)remove_tree(p->gbe,0);
        }
        (void)fsync_dir(root);(void)fsync_dir(p->gbe_parent);
        if(!unlink(p->journal))(void)fsync_dir(root);
        return;
    }
    if(exists(p->old_pw)){if(!exists(p->pw)&&!rename(p->old_pw,p->pw))(void)fsync_dir(root);else (void)remove_tree(p->old_pw,0);}
    if(exists(p->old_gbe)){if(!exists(p->gbe)&&!rename(p->old_gbe,p->gbe))(void)fsync_dir(p->gbe_parent);else (void)remove_tree(p->old_gbe,0);}
}
static void recover(const char *root){Pair p;if(!pair_paths(root,&p))pair_recover(root,&p);}
/* staged pw / gbe in; new_gbe 0 keeps the installed gbe (it passed a FULL check). keep: where the replaced pw-<version>
 * goes (a build of another origin), NULL drops it. A failed fsync after both renames is a warning only. */
static int pair_commit(const char *root,const Pair *p,const char *staged_pw,const char *staged_gbe,int new_gbe,const char *keep)
{
    int had_pw=exists(p->pw),had_gbe=exists(p->gbe);char text[32];
    if(fsync_tree(staged_pw,0)||(new_gbe&&fsync_tree(staged_gbe,0)))return -1;
    if(remove_tree(p->old_pw,0)||remove_tree(p->old_gbe,0))return -1;
    int n=snprintf(text,sizeof(text),"%d %d %d\n",had_pw,had_gbe,new_gbe);
    if(runtime_write_atomic(p->journal,text,(size_t)n,0644)<0)return -1;
    int ok=1;
    if(new_gbe){
        if(app_paths_mkdirs(p->gbe_parent,0777)||(had_gbe&&rename(p->gbe,p->old_gbe))||rename(staged_gbe,p->gbe))ok=0;
    }
    if(ok&&((had_pw&&rename(p->pw,p->old_pw))||rename(staged_pw,p->pw)))ok=0;
    if(!ok){int e=errno;pair_recover(root,p);errno=e;return -1;}   /* both folders back as they were */
    if(fsync_dir(root)||(new_gbe&&fsync_dir(p->gbe_parent)))diag_emit(DIAG_RUNTIME_FAILED,DIAG_BASE+RUNTIME_FETCH_STAGE_COMMIT,EIO);
    if(unlink(p->journal)||fsync_dir(root))diag_emit(DIAG_RUNTIME_FAILED,DIAG_BASE+RUNTIME_FETCH_STAGE_COMMIT,EIO);
    if(had_pw&&keep&&!remove_tree(keep,0)&&!rename(p->old_pw,keep)){}
    else (void)remove_tree(p->old_pw,0);
    (void)remove_tree(p->old_gbe,0);
    return 0;
}
/* Staging folders of earlier jobs (any version), never followed through a link. */
static void drop_stale(const char *root)
{
    AppDir *d=app_dir_open(root);if(!d)return;
    char names[16][128];unsigned count=0;const char *e;
    while((e=app_dir_next(d,NULL))&&count<16)if(!strncmp(e,".staging-",9)&&strlen(e)<sizeof(names[0]))strcpy(names[count++],e);
    app_dir_close(d);
    for(unsigned i=0;i<count;++i){char path[PATH];if(!join(path,root,names[i]))(void)remove_tree(path,0);}
}

int runtime_fetch_status(unsigned mode,RuntimeFetchStatus *out)
{
    RuntimeFetchStatus local;RuntimeFetchStatus *s=out?out:&local;char root[PATH],lock[PATH];
    memset(s,0,sizeof(*s));
    if(mode>RUNTIME_FETCH_FULL||runtime_root(root,sizeof(root)))return -1;
    /* Recovery only when no job runs (a job mid-commit owns the journal). */
    if(exists(root)&&!lock_take(root,lock)){recover(root);lock_drop(lock);}
    int rc=status_at(root,mode,s,NULL,NULL,NULL);
    if(rc<0){s->state=RUNTIME_FETCH_STATE_CORRUPT;s->problem=RUNTIME_STATUS_IO;}
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_BASE+10+s->state,(int)s->bad_files);
    return s->state;
}

/* ---- job ------------------------------------------------------------------------------------------ */
typedef struct {const RuntimeFetchJob *job;RuntimeFetchReport *r;} Run;
static void stage(Run *x,int s){x->r->stage=s;diag_emit(DIAG_RUNTIME_STAGE,DIAG_BASE+s,0);if(x->job->stage)x->job->stage(x->job->ctx,s);}
static int fail(Run *x,int error){x->r->error=error;diag_emit(DIAG_RUNTIME_FAILED,DIAG_BASE+x->r->stage,-error);return error;}
/* Bytes a regular file holds now (0 for anything else). */
static uint64_t regular_size(const char *path){struct stat st;return !lstat(path,&st)&&S_ISREG(st.st_mode)?(uint64_t)st.st_size:0;}
static int job(Run *x,const char *root,atomic_int *cancel);

int runtime_fetch_run(const RuntimeFetchJob *job_in,RuntimeFetchReport *report)
{
    RuntimeFetchJob none;memset(&none,0,sizeof(none));const RuntimeFetchJob *j=job_in?job_in:&none;
    RuntimeFetchReport local;RuntimeFetchReport *r=report?report:&local;memset(r,0,sizeof(*r));
    Run x={j,r};atomic_int never;atomic_init(&never,0);atomic_int *cancel=j->cancel?j->cancel:&never;
    char root[PATH],lock[PATH];struct stat st;
    stage(&x,RUNTIME_FETCH_STAGE_CHECK);
    if(strcmp(active->version,PS5PCGL_PRIVATE_RUNTIME_VERSION)||!active->zip_size||!active->entries||!active->unpacked)return fail(&x,RUNTIME_FETCH_E_PIN);
    if(runtime_root(root,sizeof(root)))return fail(&x,RUNTIME_FETCH_E_ROOT);
    if(app_paths_mkdirs(root,0777)||lstat(root,&st)||!S_ISDIR(st.st_mode))return fail(&x,RUNTIME_FETCH_E_ROOT);
    int rc=lock_take(root,lock);if(rc)return fail(&x,rc);
    rc=job(&x,root,cancel);
    lock_drop(lock);
    return rc;
}
static int job(Run *x,const char *root,atomic_int *cancel)
{
    const RuntimeFetchJob *j=x->job;RuntimeFetchReport *r=x->r;
    char zip[PATH],part[PATH],staging[PATH],staged_pw[PATH],staged_gbe[PATH],keep[PATH],name[160],path[PATH];
    unsigned char *buffer=NULL;int rc=0;Pair pair;static atomic_uint serial;
    if(pair_paths(root,&pair))return fail(x,RUNTIME_FETCH_E_ROOT);
    pair_recover(root,&pair);drop_stale(root);
    if(!(j->flags&RUNTIME_FETCH_FORCE)){
        int s=status_at(root,j->flags&RUNTIME_FETCH_REPAIR?RUNTIME_FETCH_FULL:RUNTIME_FETCH_QUICK,&r->before,cancel,j->progress,j->ctx);
        if(s==RELEASE_FETCH_E_CANCELLED)return fail(x,s);
        if(s==RUNTIME_FETCH_STATE_OK){stage(x,RUNTIME_FETCH_STAGE_DONE);return 0;}
    }
    snprintf(name,sizeof(name),".download-%s.zip",active->version);
    if(join(zip,root,name)||snprintf(part,sizeof(part),"%s.part",zip)>=(int)sizeof(part))return fail(x,RUNTIME_FETCH_E_ROOT);
    /* A fresh staging name per job: no two jobs (or a job and the leftovers of a crashed one) share a folder. */
    snprintf(name,sizeof(name),".staging-%s-%s%u",active->version,process_token(),atomic_fetch_add(&serial,1u));
    if(join(staging,root,name))return fail(x,RUNTIME_FETCH_E_ROOT);
    stage(x,RUNTIME_FETCH_STAGE_SPACE);
    {
        /* The zip (less what is really kept of it) and its unpacked files side by side, beyond the reserve. */
        uint64_t have=regular_size(part),done_zip=regular_size(zip);
        if(have>active->zip_size)have=0;
        if(done_zip==active->zip_size)have=active->zip_size;
        uint64_t rest=active->zip_size-have;
        if(rest>UINT64_MAX-active->unpacked)return fail(x,RELEASE_FETCH_E_SPACE);
        if((rc=release_fetch_space(root,rest+active->unpacked)))return fail(x,rc);
    }
    stage(x,RUNTIME_FETCH_STAGE_DOWNLOAD);
    if(runtime_fetch_url_path(path,sizeof(path)))return fail(x,RELEASE_FETCH_E_ARG);
    r->downloaded=1;
    rc=release_fetch_download(RELEASE_FETCH_HOST,path,zip,active->zip_size,active->zip_sha256,cancel,j->progress,j->ctx,&r->http_status);
    if(rc)return fail(x,rc);
    stage(x,RUNTIME_FETCH_STAGE_EXTRACT);
    unsigned files=0;
    if((rc=release_fetch_space(root,active->unpacked)))goto failed;              /* again: the download took its share */
    rc=release_fetch_unzip(zip,staging,active->unpacked,active->entries,cancel,j->progress,j->ctx,&files);
    r->files=files;
    if(rc)goto failed;
    stage(x,RUNTIME_FETCH_STAGE_VERIFY);
    snprintf(name,sizeof(name),"pw-%s",active->version);
    if(join(staged_pw,staging,name)||gbe_dir(staged_gbe,staging)){rc=RUNTIME_FETCH_E_ROOT;goto failed;}
    {
        /* The zip matched its pin, so this catches extraction faults and a pin made from another manifest. FULL: every
         * hash and nothing besides the listed files. */
        RuntimeFetchStatus s;memset(&s,0,sizeof(s));uint64_t done=0,top=0;
        if(files!=active->entries){rc=RUNTIME_FETCH_E_VERIFY;goto failed;}
        if(!(buffer=memory_alloc(HASH_BUFFER))){rc=RELEASE_FETCH_E_MEMORY;goto failed;}
        int v=verify_tree(staged_pw,RUNTIME_MANIFEST_NAME,active->manifest_sha256,1,buffer,&s,cancel,j->progress,j->ctx,active->unpacked,&done);
        if(!v&&s.files!=active->files)v=3;
        if(!v)v=verify_tree(staged_gbe,GBE_MANIFEST,active->gbe_sha256,1,buffer,&s,cancel,j->progress,j->ctx,active->unpacked,&done);
        if(!v&&(tree_count(staging,0,&top)||top!=files))v=3;                  /* nothing outside the two folders */
        if(v<0){rc=v;goto failed;}
        if(v){rc=v==3?RUNTIME_FETCH_E_VERIFY:RUNTIME_FETCH_E_MANIFEST;goto failed;}
    }
    if(atomic_load(cancel)){rc=RELEASE_FETCH_E_CANCELLED;goto failed;}
    stage(x,RUNTIME_FETCH_STAGE_COMMIT);
    {
        /* An installed gbe folder is reused only after a FULL check (other runtime versions may share the tag). */
        RuntimeFetchStatus s;memset(&s,0,sizeof(s));uint64_t done=0;
        int v=verify_tree(pair.gbe,GBE_MANIFEST,active->gbe_sha256,1,buffer,&s,cancel,NULL,NULL,0,&done);
        if(v==RELEASE_FETCH_E_CANCELLED){rc=v;goto failed;}
        snprintf(name,sizeof(name),".kept-pw-%s",active->version);
        if(join(keep,root,name)){rc=RUNTIME_FETCH_E_ROOT;goto failed;}
        /* Commit point: the STAGE_COMMIT callback either saw a cancel already accepted (flag set: stop here) or refuses every
         * later one (system_update.c, one lock), so this read decides once; nothing below honours the flag. */
        if(atomic_load(cancel)){rc=RELEASE_FETCH_E_CANCELLED;goto failed;}
        if(pair_commit(root,&pair,staged_pw,staged_gbe,v!=0,r->before.state==RUNTIME_FETCH_STATE_OTHER?keep:NULL)){rc=RELEASE_FETCH_E_IO;goto failed;}
    }
    stage(x,RUNTIME_FETCH_STAGE_CLEANUP);
    (void)remove_tree(staging,0);
    (void)unlink(zip);
    memory_free(buffer);
    stage(x,RUNTIME_FETCH_STAGE_DONE);
    return 0;
failed:
    memory_free(buffer);
    fail(x,rc);
    /* Staging never outlives a failed job; a zip that failed to extract is dropped too (it matched its digest, so a
     * repeat would fail the same way only through a local fault, and the next attempt downloads it again). */
    (void)remove_tree(staging,0);
    if(r->stage>=RUNTIME_FETCH_STAGE_EXTRACT&&rc!=RELEASE_FETCH_E_CANCELLED&&rc!=RELEASE_FETCH_E_SPACE)(void)unlink(zip);
    return rc;
}
