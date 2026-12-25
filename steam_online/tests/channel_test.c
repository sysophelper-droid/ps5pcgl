/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Concurrent publication, polling and teardown on a single title channel. */
#include "runtime/pw_online.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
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
int main(int argc,char **argv)
{
    assert(argc==2);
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
    return 0;
}
