/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <assert.h>

#define FILE_ACTION_ADDED 1
#define FILE_ACTION_REMOVED 2
#define FILE_ACTION_MODIFIED 3
#define FILE_ACTION_RENAMED_OLD_NAME 4
#define FILE_ACTION_RENAMED_NEW_NAME 5
#define FILE_NOTIFY_CHANGE_FILE_NAME 1
#define FILE_NOTIFY_CHANGE_DIR_NAME 2
#define FILE_NOTIFY_CHANGE_ATTRIBUTES 4
#define FILE_NOTIFY_CHANGE_SIZE 8
#define FILE_NOTIFY_CHANGE_LAST_WRITE 16
#define ASYNC_TYPE_WAIT 0
#define STATUS_ALERTED 0
struct poll_item {
    char *path;
    dev_t dev;
    ino_t ino;
    mode_t mode;
    off_t size;
    time_t mtime;
    long mtime_nsec;
};
struct poll_watch { unsigned cookie,queued_bytes,overflow,usb,noisy_scans; };
struct change_record {
    struct change_record *entry;
    unsigned cookie;
    struct { unsigned action,len; char name[1]; } event;
};
struct dir {
    struct poll_watch *poll;
    int want_data,fd;
    unsigned filter;
    struct change_record *change_records;
};
static unsigned actions[6],wakes;
static void fd_async_wake_up(int fd, int t, int s){(void)fd;(void)t;(void)s;wakes++;}
static void list_add_tail(struct change_record **l,struct change_record **entry)
{
    struct change_record *r=(struct change_record *)entry; actions[r->event.action]++;
    r->entry=*l;*l=r;
}
static struct change_record *get_first_change_record(struct dir *d)
{
    struct change_record *r=d->change_records;
    if(r)d->change_records=r->entry;
    return r;
}
#include "watch-body.h"
static void reset(struct dir *d)
{
    struct change_record *r;
    while((r=get_first_change_record(d)))free(r);
    d->poll->overflow=d->poll->queued_bytes=wakes=0;
    memset(actions,0,sizeof(actions));
}
int main(void)
{
    enum { N=16847 };
    static struct poll_item a[N],b[N];
    static char names[N][36];
    struct poll_watch state={.usb=1};
    struct dir d={&state,1,0,31,NULL};
    assert(poll_usb_path("/mnt/usb0/games/")&&poll_usb_path("/mnt/usb12")&&!poll_usb_path("/mnt/usb0x"));
    assert(!poll_usb_path("/mnt/ext1")&&!poll_usb_path(NULL));
    for(unsigned i=0;i<N;i++){
        snprintf(names[i],sizeof(names[i]),"content/%08u",i);
        a[i]=(struct poll_item){.path=names[i],.ino=i+1,.mode=S_IFREG|0644,.size=4,.mtime=3};
        b[i]=a[i];if(i<14630)b[i].ino+=N;
    }
    for(unsigned i=0;i<100;i++)poll_compare_lists(&d,a,N,b,N);
    assert(!wakes&&!state.overflow&&!state.queued_bytes);
    assert(state.noisy_scans==60);
    assert(!poll_renumbered(&state,a,31,b,31));
    assert(!poll_renumbered(&state,a+14598,64,b+14598,64));
    assert(poll_renumbered(&state,a+14597,64,b+14597,64));
    b[1].size++;b[4].mtime++;b[6].mode|=0111;
    b[8].mode=S_IFDIR|0755;
    poll_compare_lists(&d,a,N,b,N-1);
    assert(actions[3]==3&&actions[2]==2&&actions[1]==1);
    reset(&d);
    state.usb=0;
    poll_compare_lists(&d,a,64,b,64);
    assert(actions[1]==64&&actions[2]==64);
    reset(&d);
    state.usb=1;
    memcpy(b,a,sizeof(a));b[5].ino+=N;
    poll_compare_lists(&d,a,N,b,N);assert(actions[1]==1&&actions[2]==1);
    reset(&d);b[5]=a[5];b[N-1].path="zz";
    poll_compare_lists(&d,a,N,b,N);assert(actions[4]==1&&actions[5]==1);
    reset(&d);
    for(unsigned i=0;i<50000;i++){
        poll_report(&d,FILE_ACTION_ADDED,0,"new");
        assert(state.queued_bytes<=PS5_NOTIFY_BYTES);
    }
    assert(state.overflow&&!d.change_records&&!state.queued_bytes);
    reset(&d);
    poll_report(&d,FILE_ACTION_ADDED,0,"new");
    assert(actions[1]==1&&!state.overflow&&state.queued_bytes>0);
    reset(&d);
    d.want_data=0;
    poll_report(&d,FILE_ACTION_ADDED,0,"wake-only");
    assert(wakes==1&&!d.change_records&&!state.queued_bytes);
    puts("watch replay OK");
}
