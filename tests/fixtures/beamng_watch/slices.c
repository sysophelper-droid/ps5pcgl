/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise the exported directory traversal using a real temporary tree.
 * Stub only the surrounding Wine server, timers and snapshot storage. */
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
struct poll_item { char *path; mode_t mode; };
struct dir { int fd, subtree; };
struct poll_watch {
    struct dir *dir;
    struct poll_slice *slice;
    struct poll_item *items;
    unsigned count;
    unsigned usb, listed;
    long long due, interval;
};
#define PW_DIR_POLL_TICKS_PER_SEC 10000000LL
#define PW_DIR_POLL_MAX_INTERVAL 20000000LL
#define POLL_MAX_DEPTH 32
static unsigned limit=200000;
#define POLL_MAX_ITEMS limit
static int open_error, stat_error, repeat;
static struct dirent *pending;
static int pw_dir_poll_incomplete(int err){return err==EMFILE||err==ENFILE||err==ENOMEM;}
static DIR *open_dir(const char *path)
{
    if(open_error&&!strcmp(path,"tree/nested")){errno=open_error;return NULL;}
    return opendir(path);
}
static int stat_entry(const char *path,struct stat *st)
{
    if(stat_error&&!strcmp(path,"tree/nested/n0000")){errno=stat_error;return -1;}
    return lstat(path,st);
}
static struct dirent *read_entry(DIR *stream)
{
    if(pending){struct dirent *entry=pending;pending=NULL;return entry;}
    struct dirent *entry=readdir(stream);
    if(repeat&&entry&&!strcmp(entry->d_name,"n0001"))pending=entry;
    return entry;
}
#define opendir open_dir
#define lstat stat_entry
#define readdir read_entry
static long long current_time;
static unsigned commits, fail_after, calls, slow;
static const char *root="tree";
static const char *get_fd_unix_name(int fd){(void)fd;return root;}
static long long poll_elapsed_us(const struct timespec *start){(void)start;return slow?3000:1;}
static long long pw_dir_poll_interval(long long work){assert(work>0);return PW_DIR_POLL_MAX_INTERVAL;}
static void poll_free_items(struct poll_item *items,unsigned n)
{
    while(n)free(items[--n].path);
    free(items);
}
static int poll_add_item(struct poll_item **items,unsigned *n,unsigned *size,const char *path,const struct stat *st)
{
    if(*n>=limit||(fail_after&&++calls==fail_after))return 0;
    if(*n==*size){
        *size=*size?2 * (*size):32;
        *items=realloc(*items,*size*sizeof(**items));assert(*items);
    }
    (*items)[*n]=(struct poll_item){strdup(path),st->st_mode};assert((*items)[*n].path);
    ++*n;return 1;
}
static int poll_compare(const void *p,const void *q)
{return strcmp(((const struct poll_item *)p)->path,((const struct poll_item *)q)->path);}
static void poll_compare_lists(struct dir *dir,const struct poll_item *a,unsigned n,const struct poll_item *b,unsigned m)
{
    (void)a;(void)n;
    unsigned expected=dir->subtree&&!open_error?515u-!!stat_error:2u;
    assert(m==(expected>limit?limit:expected));
    for(unsigned i=1;i<m;i++)assert(poll_compare(&b[i-1],&b[i])<0);
    assert(!strcmp(b[0].path,"nested")&&!strcmp(b[m-1].path,"top"));
    if(m>2&&m<limit)assert(!strcmp(b[m-2].path,"nested/n0512"));
    if(repeat){
        assert(n==m);
        for(unsigned i=0;i<n;++i)assert(!poll_compare(&a[i],&b[i]));
    }
    ++commits;
}
#ifdef SSD_TEST
static unsigned full;
static int poll_list(struct dir *dir, struct poll_item **items, unsigned *n)
{
    (void)dir; (void)items; (void)n;
    ++full;
    return -1;
}
#endif
#include "watch-slice.h"
int main(void)
{
    struct dir d={1,1};
    struct poll_watch w={.dir=&d},other={.dir=&d};
    struct poll_item *saved;
    unsigned turns=0;
#ifdef SSD_TEST
    /* A large watch on either drive yields before consuming the entire
     * tree. An initial listing, a small watch or a different profile
     * still uses the normal synchronous path. */
    w.count=16847;
    setenv("PW_CEF_BUDGET","1",1);
    poll_watch_list(&w);
    assert(!w.slice && full==1);
    w.listed=1;
    w.count=4095;
    poll_watch_list(&w);
    assert(!w.slice && full==2);
    w.count=4096;
    unsetenv("PW_CEF_BUDGET");
    poll_watch_list(&w);
    assert(!w.slice && full==3);
    setenv("PW_CEF_BUDGET","1",1);
    for(unsigned usb=0;usb<=1;++usb) {
        w.usb=usb;
        poll_watch_list(&w);
        assert(w.slice && w.slice->turns==1 && w.slice->count<=128 && !commits && full==3);
        poll_slice_drop(&w);
    }
    w.usb=w.count=0;
#endif
    slow=1;
    poll_slice_list(&w);
    assert(poll_owner==&w&&w.slice&&w.slice->stream&&!commits);
    poll_slice_list(&other);
    assert(!other.slice&&other.due==current_time+PS5_SLICE_PAUSE);
    poll_slice_drop(&w);
    assert(!w.slice&&!poll_owner);
    slow=0;
    do{
        poll_slice_list(&w);++turns;
        if(w.slice)assert(!w.count&&!commits&&turns<100);
    }while(w.slice);
    assert(turns>=5&&w.count==515&&commits==1&&!poll_owner);
    saved=w.items;
    fail_after=100;calls=0;
    poll_slice_list(&w);
    assert(!w.slice&&w.items==saved&&!poll_owner&&commits==1);
    fail_after=0;
    poll_slice_list(&w);
    assert(w.slice);
    root="moved";
    poll_slice_list(&w);
    assert(!w.slice&&w.items==saved&&!poll_owner&&commits==1);
    root="tree";
    /* A repeated readdir result cannot create a change in a stable snapshot. */
    repeat=1;
    do poll_slice_list(&w);while(w.slice);
    assert(commits==2&&w.count==515&&!pending);
    repeat=0;
    saved=w.items;
    open_error=EMFILE;
    do poll_slice_list(&w);while(w.slice);
    assert(commits==2&&w.items==saved&&!poll_owner);
    open_error=EACCES;
    do poll_slice_list(&w);while(w.slice);
    assert(commits==3&&w.count==2);
    open_error=0;
    stat_error=EACCES;
    do poll_slice_list(&w);while(w.slice);
    assert(commits==4&&w.count==514);
    stat_error=0;
    limit=200;
    do poll_slice_list(&w);while(w.slice);
    assert(commits==5&&w.count==limit&&!poll_owner);
    d.subtree=0;
    poll_slice_list(&w);
    assert(commits==6&&w.count==2&&!poll_owner);
    poll_free_items(w.items,w.count);
    puts("watch slices OK");
}
