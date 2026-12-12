#include "settings_store.h"
#include "diagnostics.h"
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static int mode,calls,initialized,load_calls;
void settings_test_missing_imports(int);
int sceAppContentDownloadDataGetAvailableSpaceKb(const void *mount,uint64_t *kb)
{
    assert(!strcmp(mount,"/download0"));++calls;
    if((mode==3 || mode==8) && !initialized) return -99;
    if(mode==4) {*kb=UINT64_MAX-1;return 0;}
    if(mode==5) return 0;
    if(mode==6) return -456;
    *kb=7168;return 0;
}
int sceAppContentInitialize(const void *param,void *boot)
{
    assert(param && boot);
    const unsigned char zero[32]={0};assert(!memcmp(param,zero,sizeof(zero)));
    if(mode==8) return -789;
    initialized=1;return 0;
}
void diag_emit(diag_event event,int result,int error)
{ (void)event;(void)result;(void)error; }
int sceSysmoduleLoadModule(uint16_t id)
{ assert(id==0xb4);++load_calls;return mode==7 ? -123 : 0; }
int main(int argc,char **argv)
{
    assert(argc==2);mode=atoi(argv[1]);uint64_t bytes=0;
    assert(settings_file_links_valid(SETTINGS_DIRECTORY,0));
    assert(settings_file_links_valid(SETTINGS_DIRECTORY,1));
    assert(!settings_file_links_valid(SETTINGS_DIRECTORY,2));
    assert(!settings_file_links_valid("/somewhere-else",0));
    assert(!settings_file_links_valid(NULL,0));
    settings_test_missing_imports(mode==2);
    int rc=settings_available_bytes(0,&bytes);
    if(mode==0 || mode==3 || mode==7) {assert(!rc && bytes==7168*1024);assert(calls==(mode==3 ? 2 : 1));}
    else {assert(rc==-1 && !bytes);if(mode==2) assert(!calls);}
    if(mode==3) assert(initialized);
    if(mode==6) assert(errno==-456);
    if(mode==8) assert(errno==-789 && calls==1);
    if(mode==0) {assert(!settings_available_bytes(0,&bytes));assert(bytes==7168*1024 && calls==2);}
    assert(load_calls==1);
    return 0;
}
