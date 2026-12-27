/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Concurrent publication, polling and teardown on a single title channel. */
#include "runtime/pw_online.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static PwOnline channel=PW_ONLINE_INIT;
static atomic_int started,done,events;
static int notify(const char *text)
{
    assert(*text);
    atomic_fetch_add(&events,1);
    return 0;
}
static void *poller(void *arg)
{
    (void)arg;
    uint64_t now=0;
    atomic_store(&started,1);
    while(!atomic_load(&done)){
        pw_online_poll(&channel,now+=201,0,notify);
        (void)pw_online_ready(&channel,0);
        (void)pw_online_error(&channel);
    }
    return NULL;
}
#define READY "drive_c/ps5pcgl/steam-host.ready"
static void put(const char *name,const char *data)
{
    FILE *f=fopen(name,"w");assert(f&&fputs(data,f)>=0&&!fclose(f));
}
static void paths(const char *root)
{
    char bad[1200];
    assert(pw_online_begin(&channel,"relative")<0&&errno==EINVAL);
    snprintf(bad,sizeof(bad),"%s/./",root);
    assert(pw_online_begin(&channel,bad)<0&&errno==EINVAL);
    memset(bad,'a',sizeof(bad)-1);bad[0]='/';bad[sizeof(bad)-1]=0;
    assert(pw_online_begin(&channel,bad)<0&&errno==ENAMETOOLONG);
    assert(!rename("drive_c","real")&&!symlink("real","drive_c"));
    assert(pw_online_begin(&channel,root)<0&&errno==ENOTDIR);
    assert(!unlink("drive_c")&&!rename("real","drive_c"));
    put(READY,"ok\n");
    assert(!pw_online_begin(&channel,root)&&access(READY,F_OK));
    put("outside","ok\n");
    assert(!symlink("../../outside",READY)&&!pw_online_ready(&channel,0)&&!unlink(READY));
    assert(!link("outside",READY)&&!pw_online_ready(&channel,0)&&!unlink(READY));
    assert(!mkfifo(READY,0600)&&!pw_online_ready(&channel,0)&&!unlink(READY));
    put(READY,"ok\n");assert(pw_online_ready(&channel,0));
    put(READY ".ask","42 1 Test\n");
    pw_online_poll(&channel,200,0,notify);
    pw_online_poll(&channel,210,1,notify);
    FILE *f=fopen(READY ".answer","r");char reply[64];
    assert(f&&fgets(reply,sizeof(reply),f)&&!strcmp(reply,"42 accepted\n")&&!fclose(f));
    /* Replacing a directory must not redirect either polling or teardown. */
    assert(!rename("drive_c/ps5pcgl","held")&&!mkdir("drive_c/ps5pcgl",0700));
    put(READY,"ok\n");put(READY ".say","keep\n");
    assert(!pw_online_ready(&channel,0));pw_online_end(&channel);
    assert(!access(READY ".say",F_OK)&&!unlink(READY ".say")&&!unlink(READY));
    assert(!rmdir("drive_c/ps5pcgl")&&!rename("held","drive_c/ps5pcgl"));
    assert(!unlink(READY ".answer")&&!mkdir(READY ".answer",0700));
    assert(pw_online_begin(&channel,root)<0&&errno==EEXIST&&channel.fd<0);
    assert(!rmdir(READY ".answer")&&!unlink("outside"));
    atomic_store(&events,0);
}
int main(int argc,char **argv)
{
    assert(argc==2);
    paths(argv[1]);
    pthread_t thread;
    assert(!pthread_create(&thread,NULL,poller,NULL));
    while(!atomic_load(&started))usleep(1000);
    for(unsigned i=0;i<100;++i){
        assert(!pw_online_begin(&channel,argv[1]));
        FILE *say=fopen("drive_c/ps5pcgl/steam-host.ready.say","a");
        assert(say&&fputs("Test\n",say)>=0&&!fclose(say));
        if(!i)for(int tries=0;!atomic_load(&events)&&tries<1000;tries++)usleep(1000);
        pw_online_end(&channel);
    }
    atomic_store(&done,1);
    assert(!pthread_join(thread,NULL)&&atomic_load(&events)>0);
    assert(channel.fd==-1&&!pw_online_ready(&channel,0));
    assert(!pthread_mutex_destroy(&channel.lock));
    /* The private log takes only the loader's and Wine's own lines, and only while the helper starts. */
    assert(!pw_online_trace_line("PW_CHILDREN ended pid=2"));
    pw_online_trace(1);
    assert(pw_online_trace_line("PW_CHILDREN ended pid=2"));
    assert(pw_online_trace_line("PW_CHILD 2: pw_child 66cc8ccd: exit status 0 (exit)"));
    assert(pw_online_trace_line("PW_CHILD 2: wine: Unhandled page fault"));
    assert(pw_online_trace_line("PW_CHILD 2: 0024:err:module:import_dll Library a.dll not found"));
    assert(!pw_online_trace_line("PW_CHILD 2: account name"));
    assert(!pw_online_trace_line("PW_CHILD 2: text wine: "));
    assert(!pw_online_trace_line("PW_CHILD 2: 0024:trace:seh:OutputDebugStringA text"));
    assert(!pw_online_trace_line("STDOUT PW_CHILDREN ended"));
    assert(!pw_online_trace_line(0));
    pw_online_trace(0);
    assert(!pw_online_trace_line("PW_CHILDREN ended pid=2"));
    return 0;
}
