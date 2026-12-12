/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(i18n): Interface language choice on disk (ui-lang.txt) and its migration | Zapis wyboru języka interfejsu (ui-lang.txt) i jego migracja */
/* ui-lang.txt: the interface language choice and its one-time migration (i18n_store.h). Logs nothing (codes only
 * reach diagnostics through the caller). */
#include "i18n_store.h"
#include "app_paths.h"
#include "private_store.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define PREF_LOCK "favorites.lock"   /* the bridge writes ui-lang.txt through its favourites file ops (same lock) */
static int ends_with(const char *s,const char *t){size_t a=strlen(s),b=strlen(t);return a>=b&&!strcmp(s+a-b,t);}
/* Entries that are not a trace of use: this file, the root marker and migration leftovers, locks, temporary files. */
static int ignored(const char *name)
{
    return !strcmp(name,".")||!strcmp(name,"..")||!strcmp(name,I18N_PREF_FILE)||!strcmp(name,APP_PATHS_MARKER)||
           !strcmp(name,".mig-part")||ends_with(name,".lock")||ends_with(name,".tmp");
}
int i18n_store_traces(const char *root)
{
    if(!root||!root[0]){errno=EINVAL;return -1;}
    AppDir *d=app_dir_open(root);
    if(!d)return errno==ENOENT?0:-1;
    int found=0;const char *name;
    errno=0;
    while(!found&&(name=app_dir_next(d,NULL)))if(!ignored(name))found=1;
    int error=found?0:errno;
    app_dir_close(d);
    if(error){errno=error;return -1;}
    return found;
}
int i18n_store_startup(const char *root,int sce_lang,I18nStartup *out)
{
    I18nStartup local;if(!out)out=&local;
    memset(out,0,sizeof(*out));
    snprintf(out->preference,sizeof(out->preference),"%s",I18N_PREF_AUTO);
    out->traces=-1;out->file=-1;
    i18n_set_system(sce_lang);
    PrivateStore store;int opened=0;
    if(root&&root[0]){
        (void)app_paths_mkdirs(root,0700);   /* a new installation: the root may not exist yet */
        opened=!private_store_open(&store,root,PREF_LOCK);
    }
    if(opened){
        char data[64];size_t size=0;
        int rc=private_store_read(&store,I18N_PREF_FILE,data,sizeof(data),&size);
        if(!rc){
            char pref[I18N_CODE_BYTES];
            if(!i18n_pref_parse(data,size,pref)){out->file=1;memcpy(out->preference,pref,sizeof(pref));}
            else out->file=2;   /* damaged: "auto", the next change rewrites it */
        }else if(rc==1){
            out->file=0;
            out->traces=i18n_store_traces(root);
            if(out->traces>=0){
                snprintf(out->preference,sizeof(out->preference),"%s",out->traces?"pl":I18N_PREF_AUTO);
                char line[I18N_CODE_BYTES+1];size_t n=i18n_pref_encode(out->preference,line);
                out->written=n&&!private_store_write(&store,I18N_PREF_FILE,line,n);
            }
        }
        private_store_close(&store);
    }
    if(i18n_set_preference(out->preference))(void)i18n_set_preference(I18N_PREF_AUTO);
    out->language=i18n_language();
    return 0;
}
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
int sceSystemServiceParamGetInt(int param_id,int *value);
int i18n_store_system_language(void){int v=-1;return sceSystemServiceParamGetInt(1 /* SCE_SYSTEM_SERVICE_PARAM_ID_LANG */,&v)||v<0?-1:v;}
#else
int i18n_store_system_language(void){return -1;}
#endif
