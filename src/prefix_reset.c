/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Reset Windows: a new Wine prefix for one game keeping the player's data | Resetuj Windows: nowy prefiks Wine dla gry z zachowaniem danych gracza
 * "Reset Windows": a new Wine prefix for one game that keeps the player's data (docs/WINDOWS_RESET.md). */
#include "prefix_reset.h"
#include "app_paths.h"
#include "memory_budget.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH APP_PATHS_MAX
static const char *const user_kept[]={"AppData","Documents","Saved Games"};
static const char *const fill_kept[]={"drive_c/Program Files","drive_c/Program Files (x86)","drive_c/ProgramData"};

static int dots(const char *n){return !strcmp(n,".")||!strcmp(n,"..");}
static int same(const struct stat *a,const struct stat *b){return a->st_dev==b->st_dev&&a->st_ino==b->st_ino;}
static int join(char *out,const char *a,const char *b){int n=snprintf(out,PATH,"%s/%s",a,b);if(n<0||n>=PATH){errno=ENAMETOOLONG;return -1;}return 0;}
static int real_dir(const char *path,struct stat *st){struct stat x;if(!st)st=&x;return !lstat(path,st)&&S_ISDIR(st->st_mode);}
/* Absolute, at least two components, no empty / "." / ".." component, no trailing '/', room for the suffixes. */
static int valid_prefix(const char *p)
{
    size_t n=p?strlen(p):0;
    if(!n||p[0]!='/'||p[n-1]=='/'||n+sizeof(PREFIX_RESET_SUFFIX)+sizeof(PREFIX_RESET_TRASH)+64>=PATH) return 0;
    if(strrchr(p,'/')==p) return 0;
    for(const char *c=p;*c;){
        const char *s=c+1,*e=strchr(s,'/');size_t k=e?(size_t)(e-s):strlen(s);
        if(!k||(k==1&&s[0]=='.')||(k==2&&s[0]=='.'&&s[1]=='.')) return 0;
        if(!e) break;
        c=e;
    }
    return 1;
}
static int old_of(const char *p,char out[PATH])
{
    if(!valid_prefix(p)){errno=EINVAL;return -1;}
    if(snprintf(out,PATH,"%s%s",p,PREFIX_RESET_SUFFIX)>=PATH){errno=ENAMETOOLONG;return -1;}
    return 0;
}
static void sync_parent(const char *path)
{
    char dir[PATH];size_t n=strlen(path);if(n>=PATH) return;
    memcpy(dir,path,n+1);char *s=strrchr(dir,'/');if(!s||s==dir) return;*s=0;
    int fd=open(dir,O_RDONLY|O_DIRECTORY);if(fd>=0){(void)fsync(fd);close(fd);}
}
/* The directory lstat described, never a link swapped in after it. */
static AppDir *open_dir(const char *path,const struct stat *want)
{
    AppDir *d=app_dir_open(path);if(!d) return NULL;struct stat st;int fd=app_dir_fd(d);
    if(fd<0||fstat(fd,&st)||!S_ISDIR(st.st_mode)||!same(&st,want)){app_dir_close(d);errno=ELOOP;return NULL;}
    return d;
}

/* ---- bounded removal (links unlinked themselves, targets never visited) ---- */
typedef struct {char path[PATH];uint64_t entries;} Rm;
static int rm_walk(Rm *w,size_t len,const struct stat *self,unsigned depth)
{
    for(unsigned pass=0;pass<PREFIX_RESET_PASSES;++pass){
        AppDir *d=open_dir(w->path,self);if(!d) return -1;
        unsigned seen=0;int rc=0;
        for(;;){
            errno=0;const char *e=app_dir_next(d,NULL);if(!e){if(errno)rc=-1;break;}
            if(dots(e)) continue;++seen;
            if(++w->entries>PREFIX_RESET_REMOVE_MAX){errno=E2BIG;rc=-1;break;}
            size_t k=strlen(e);if(len+1+k>=PATH){errno=ENAMETOOLONG;rc=-1;break;}
            w->path[len]='/';memcpy(w->path+len+1,e,k+1);
            struct stat st;
            if(lstat(w->path,&st)){if(errno!=ENOENT)rc=-1;}
            else if(S_ISDIR(st.st_mode)){
                if(depth+1>PREFIX_RESET_DEPTH_MAX){errno=E2BIG;rc=-1;}
                else if(!(rc=rm_walk(w,len+1+k,&st,depth+1))&&rmdir(w->path)&&errno!=ENOENT) rc=-1;
            } else if(unlink(w->path)&&errno!=ENOENT) rc=-1;
            w->path[len]=0;
            if(rc) break;
        }
        int er=errno;app_dir_close(d);errno=er;
        if(rc) return -1;
        if(!seen) return 0;
    }
    errno=ENOTEMPTY;return -1;
}
static int remove_tree(const char *path,uint64_t *removed)
{
    struct stat st;
    if(lstat(path,&st)) return errno==ENOENT?0:-1;
    if(!S_ISDIR(st.st_mode)) return unlink(path)&&errno!=ENOENT?-1:0;
    Rm *w=memory_calloc(1,sizeof(*w));if(!w){errno=ENOMEM;return -1;}
    size_t n=strlen(path);memcpy(w->path,path,n+1);
    int rc=rm_walk(w,n,&st,0);if(!rc&&rmdir(path)&&errno!=ENOENT) rc=-1;
    int er=errno;if(removed)*removed+=w->entries;memory_free(w);errno=er;return rc;
}

/* ---- carrying the kept folders over ---- */
typedef struct {const char *old;PrefixResetReport *r;unsigned trash;char a[PATH],b[PATH],c[PATH];} Ctx;
static void note(Ctx *x,int error){if(!x->r->error)x->r->error=error?error:EIO;}
/* A path of the new prefix the old one replaces goes into <old>/.reset-trash (removed with the old tree). */
static int to_trash(Ctx *x,const char *path)
{
    char dir[PATH],name[PATH];
    if(join(dir,x->old,PREFIX_RESET_TRASH)) return -1;
    if(mkdir(dir,0700)&&errno!=EEXIST) return -1;
    if(!real_dir(dir,NULL)){errno=ENOTDIR;return -1;}
    for(unsigned tries=0;tries<100000u;++tries){
        char leaf[24];snprintf(leaf,sizeof(leaf),"n%u",x->trash++);
        if(join(name,dir,leaf)) return -1;
        struct stat st;if(!lstat(name,&st)) continue;
        if(errno!=ENOENT) return -1;
        return rename(path,name);
    }
    errno=EEXIST;return -1;
}
/* drive_c/users/<user>/<kept> of the old prefix replaces the new prefix's. */
static void keep_users(Ctx *x,const char *prefix)
{
    char users_old[PATH],users_new[PATH];struct stat us;
    if(join(users_old,x->old,"drive_c/users")||join(users_new,prefix,"drive_c/users")){note(x,errno);return;}
    if(!real_dir(users_old,&us)) return;
    if(mkdir(users_new,0777)&&errno!=EEXIST){note(x,errno);return;}
    if(!real_dir(users_new,NULL)){note(x,ENOTDIR);return;}
    /* Names first (moving entries while listing may hide others). */
    char (*names)[256]=memory_calloc(PREFIX_RESET_USERS_MAX,256);unsigned count=0;
    if(!names){note(x,ENOMEM);return;}
    AppDir *d=open_dir(users_old,&us);
    if(!d){note(x,errno);memory_free(names);return;}
    for(;;){
        errno=0;const char *e=app_dir_next(d,NULL);if(!e){if(errno)note(x,errno);break;}
        if(dots(e)||strlen(e)>=256) continue;
        if(count>=PREFIX_RESET_USERS_MAX){x->r->skipped++;note(x,E2BIG);break;}
        memcpy(names[count++],e,strlen(e)+1);
    }
    app_dir_close(d);
    for(unsigned i=0;i<count;++i){
        char uo[PATH],un[PATH];
        if(join(uo,users_old,names[i])||join(un,users_new,names[i])){note(x,errno);continue;}
        if(!real_dir(uo,NULL)){x->r->skipped++;continue;}
        for(size_t k=0;k<sizeof(user_kept)/sizeof(user_kept[0]);++k){
            struct stat st;
            if(join(x->a,uo,user_kept[k])||join(x->b,un,user_kept[k])){note(x,errno);continue;}
            if(lstat(x->a,&st)){if(errno!=ENOENT)note(x,errno);continue;}
            if(mkdir(un,0777)&&errno!=EEXIST){note(x,errno);continue;}
            if(!real_dir(un,NULL)){note(x,ENOTDIR);continue;}
            if(!lstat(x->b,&st)&&to_trash(x,x->b)){note(x,errno);continue;}
            if(rename(x->a,x->b)){note(x,errno);continue;}
            x->r->kept++;
        }
    }
    memory_free(names);
}
/* old fills new: what the new prefix lacks moves over; directories both have are merged (bounded depth); the new one's
 * files win. Each directory is listed again until a pass moves nothing. */
static void fill(Ctx *x,char *old_path,char *new_path,unsigned depth)
{
    struct stat os,ns;
    if(!real_dir(old_path,&os)) return;
    if(lstat(new_path,&ns)){
        if(errno!=ENOENT){note(x,errno);return;}
        if(rename(old_path,new_path)) note(x,errno);else x->r->filled++;
        return;
    }
    if(!S_ISDIR(ns.st_mode)){x->r->skipped++;return;}
    if(depth>=PREFIX_RESET_FILL_DEPTH){x->r->skipped++;return;}
    size_t ol=strlen(old_path),nl=strlen(new_path);
    for(unsigned pass=0;pass<PREFIX_RESET_PASSES;++pass){
        AppDir *d=open_dir(old_path,&os);if(!d){note(x,errno);return;}
        unsigned moved=0;
        for(;;){
            errno=0;const char *e=app_dir_next(d,NULL);if(!e){if(errno)note(x,errno);break;}
            if(dots(e)) continue;
            size_t k=strlen(e);if(ol+1+k>=PATH||nl+1+k>=PATH){note(x,ENAMETOOLONG);continue;}
            old_path[ol]='/';memcpy(old_path+ol+1,e,k+1);new_path[nl]='/';memcpy(new_path+nl+1,e,k+1);
            struct stat a,b;
            if(lstat(old_path,&a)){if(errno!=ENOENT)note(x,errno);}
            else if(lstat(new_path,&b)){
                if(errno!=ENOENT) note(x,errno);
                else if(rename(old_path,new_path)) note(x,errno);
                else{x->r->filled++;moved++;}
            } else if(S_ISDIR(a.st_mode)&&S_ISDIR(b.st_mode)&&pass==0){
                /* merged once per listing of this level: the recursion keeps its own passes */
                fill(x,old_path,new_path,depth+1);
            } else if(pass==0) x->r->skipped++;
            old_path[ol]=0;new_path[nl]=0;
        }
        app_dir_close(d);
        if(!moved) return;
    }
}
int prefix_reset_pending(const char *prefix_dir)
{
    char old[PATH];struct stat st;
    if(old_of(prefix_dir,old)) return -1;
    if(lstat(old,&st)) return errno==ENOENT?0:-1;
    if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    return 1;
}
int prefix_reset_finish(const char *prefix_dir,PrefixResetReport *report)
{
    PrefixResetReport local;PrefixResetReport *r=report?report:&local;memset(r,0,sizeof(*r));
    char old[PATH],drive[PATH];
    int pending=prefix_reset_pending(prefix_dir);
    if(pending<=0) return pending;
    if(old_of(prefix_dir,old)||join(drive,prefix_dir,"drive_c")) return -1;
    if(!real_dir(drive,NULL)) return 1;
    Ctx *x=memory_calloc(1,sizeof(*x));if(!x){errno=ENOMEM;return -1;}
    x->old=old;x->r=r;
    keep_users(x,prefix_dir);
    for(size_t i=0;i<sizeof(fill_kept)/sizeof(fill_kept[0]);++i){
        if(join(x->a,old,fill_kept[i])||join(x->b,prefix_dir,fill_kept[i])){note(x,errno);continue;}
        fill(x,x->a,x->b,0);
    }
    memory_free(x);
    /* The old tree goes only when everything kept moved: on any failure the player's data stays there for the next try. */
    if(!r->error&&remove_tree(old,&r->removed)){r->error=errno?errno:EIO;r->left_over=1;}
    if(r->error){errno=r->error;return -1;}
    sync_parent(old);
    return 0;
}
int prefix_reset_begin(const char *prefix_dir)
{
    char old[PATH];struct stat st;
    if(old_of(prefix_dir,old)) return -1;
    if(lstat(prefix_dir,&st)){if(errno!=ENOENT)return -1;return 1;}   /* no prefix: nothing to reset (or a reset waits) */
    if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    int pending=prefix_reset_pending(prefix_dir);
    if(pending<0) return -1;
    if(pending){
        PrefixResetReport r;int rc=prefix_reset_finish(prefix_dir,&r);
        if(rc<0) return -1;
        if(rc==1){
            /* A prefix without drive_c (broken): it joins the old tree's trash, the waiting reset stays. */
            Ctx x;memset(&x,0,sizeof(x));x.old=old;x.r=&r;
            if(to_trash(&x,prefix_dir)) return -1;
            sync_parent(prefix_dir);return 1;
        }
    }
    if(rename(prefix_dir,old)) return -1;
    sync_parent(prefix_dir);
    return 0;
}
int prefix_reset_discard(const char *prefix_dir)
{
    char old[PATH];
    if(old_of(prefix_dir,old)) return -1;
    struct stat st;if(lstat(old,&st)) return errno==ENOENT?0:-1;
    if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    return remove_tree(old,NULL);
}
