/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(storage): Settings worker thread: asynchronous load and save | Wątek ustawień: asynchroniczny odczyt i zapis */
#include "settings_store.h"
#include "app_paths.h"
#include "diagnostics.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

struct SettingsClient {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t condition;
    SettingsStatus status;
    int stopping,request;
    unsigned tile;
};
static void publish(SettingsClient *c,SettingsStore *s)
{
    diag_event event=s->status.state==SETTINGS_ERROR ? DIAG_STORAGE_FAILED :
        s->status.state==SETTINGS_DEFAULT ? DIAG_STORAGE_DEFAULT :
        s->status.state==SETTINGS_RECOVERED ? DIAG_STORAGE_RECOVERED :
        s->status.state==SETTINGS_SAVED ? DIAG_STORAGE_SAVED :
        s->status.state==SETTINGS_INTERRUPTED ? DIAG_STORAGE_INTERRUPTED : DIAG_STORAGE_LOADED;
    diag_emit(event,(int)(s->status.state==SETTINGS_ERROR ? s->status.stage : s->status.startup_tile),s->status.error);
    diag_emit(DIAG_STORAGE_GENERATION,(int)s->status.generation,0);
    diag_emit(DIAG_STORAGE_SPACE,(int)s->status.free_mib,0);
    diag_emit(DIAG_STORAGE_MODES,(int)s->status.directory_mode,(int)s->status.file_mode);
    diag_emit(DIAG_STORAGE_OWNER,(int)s->status.owner,(int)s->status.effective_uid);
    diag_emit(DIAG_STORAGE_FILE_METADATA,(int)s->status.observed_file_mode,(int)s->status.observed_file_owner);
    diag_emit(DIAG_STORAGE_FILE_LINKS,(int)s->status.observed_file_links,0);
    pthread_mutex_lock(&c->lock);
    unsigned revision=c->status.revision+1;c->status=s->status;c->status.busy=0;c->status.revision=revision;
    pthread_mutex_unlock(&c->lock);
}
static void *worker(void *context)
{
    SettingsClient *c=context;SettingsStore store;
    (void)settings_store_open(&store,app_paths_private_root());publish(c,&store);
    pthread_mutex_lock(&c->lock);
    while(!c->stopping) {
        while(!c->request && !c->stopping) pthread_cond_wait(&c->condition,&c->lock);
        if(c->stopping) break;
        int action=c->request-1;unsigned tile=c->tile;c->request=0;
        pthread_mutex_unlock(&c->lock);
        if(action==SETTINGS_RELOAD) (void)settings_store_load(&store);
        else (void)settings_store_save(&store,tile,action==SETTINGS_INTERRUPT);
        publish(c,&store);pthread_mutex_lock(&c->lock);
    }
    pthread_mutex_unlock(&c->lock);settings_store_close(&store);return NULL;
}
SettingsClient *settings_create(void)
{
    SettingsClient *c=calloc(1,sizeof(*c));if(!c) return NULL;
    c->status=(SettingsStatus){.state=SETTINGS_LOADING,.busy=1,.revision=1};
    snprintf(c->status.directory,sizeof(c->status.directory),"%s",app_paths_private_root());
    if(pthread_mutex_init(&c->lock,NULL)) {free(c);return NULL;}
    if(pthread_cond_init(&c->condition,NULL)) {pthread_mutex_destroy(&c->lock);free(c);return NULL;}
    if(pthread_create(&c->thread,NULL,worker,c)) {
        pthread_cond_destroy(&c->condition);pthread_mutex_destroy(&c->lock);free(c);return NULL;
    }
    return c;
}
int settings_request(SettingsClient *c,int action,unsigned tile)
{
    if(!c || action<SETTINGS_SAVE || action>SETTINGS_RELOAD || tile>4) return -1;
    pthread_mutex_lock(&c->lock);
    if(c->status.busy) {pthread_mutex_unlock(&c->lock);return 1;}
    c->tile=tile;c->request=action+1;c->status.busy=1;++c->status.revision;
    pthread_cond_signal(&c->condition);pthread_mutex_unlock(&c->lock);return 0;
}
void settings_status(SettingsClient *c,SettingsStatus *s)
{
    if(!c) {*s=(SettingsStatus){.state=SETTINGS_ERROR,.error=-1,.revision=1};return;}
    pthread_mutex_lock(&c->lock);*s=c->status;pthread_mutex_unlock(&c->lock);
}
void settings_destroy(SettingsClient *c)
{
    if(!c) return;
    pthread_mutex_lock(&c->lock);
    /* A pending save must finish before closing; never silently discard it. */
    while(c->status.busy) {pthread_mutex_unlock(&c->lock);struct timespec delay={0,1000000};nanosleep(&delay,NULL);pthread_mutex_lock(&c->lock);}
    c->stopping=1;pthread_cond_signal(&c->condition);pthread_mutex_unlock(&c->lock);
    pthread_join(c->thread,NULL);pthread_cond_destroy(&c->condition);pthread_mutex_destroy(&c->lock);free(c);
}
