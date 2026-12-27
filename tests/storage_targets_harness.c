/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host driver for tests/test_storage_targets.py (ASan/UBSan). Reads one
 * command per stdin line and prints one JSON line per command:
 *   component <hex> | path <hex> | cmp <hex> <hex> | hash <hex> <hex>
 *   roots <internal|-> <usb_parent|-> <require_mount> | refresh | presence (no write probe)
 *   set <index> <status> <free_bytes> | default <preferred_id> <required>
 *   reserve <bytes> | ext-reserve <bytes> | usable <index> | label <index> <pl|en>
 *   space <path> | texts | find <id> | probe-race <index> <rounds> | hook <on|off|fail|->
 *   fault <openat_errno> <opendir_errno> (storage_targets_set_open_fault_for_test; 0 0 off)
 *   swap <link|dir|-> <folder> (storage_targets_set_probe_hook_for_test: folder replaced before the probe file)
 */
#include "storage_targets.h"
#include "diagnostics.h"
#include "i18n.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static unsigned events,last_result;static int last_error;static char event_log[4096];static size_t log_used;
void diag_emit(diag_event event,int result,int error){
 if(event!=DIAG_STORAGE_TARGET||result<0||(result>1100&&result!=9900)){fprintf(stderr,"bad diag %d %d\n",(int)event,result);abort();}
 ++events;last_result=(unsigned)result;last_error=error;
 int n=snprintf(event_log+log_used,sizeof(event_log)-log_used,"%s[%d,%d]",log_used?",":"",result,error);
 if(n>0&&(size_t)n<sizeof(event_log)-log_used)log_used+=(size_t)n;
}
static char *unhex(const char *s,size_t *n){
 size_t len=strlen(s);if(len%2)return NULL;char *out=malloc(len/2+1);if(!out)return NULL;
 for(size_t i=0;i<len/2;++i){unsigned v;if(sscanf(s+2*i,"%2x",&v)!=1){free(out);return NULL;}out[i]=(char)v;}
 out[len/2]=0;*n=len/2;return out;
}
static void json_string(const char *s){
 putchar('"');for(const unsigned char *p=(const unsigned char *)s;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<0x20)printf("\\u%04x",*p);else putchar(*p);}putchar('"');
}
/* Item 67 hook: records the mounts it was called for and renames <mount>/ps5steam like app_paths_rebrand_mount. */
static char hook_log[4096];static size_t hook_used;static int hook_fail;
static int test_rebrand(const char *mount){
 int n=snprintf(hook_log+hook_used,sizeof(hook_log)-hook_used,"%s\"%s\"",hook_used?",":"",mount);
 if(n>0&&(size_t)n<sizeof(hook_log)-hook_used)hook_used+=(size_t)n;
 char o[600],w[600];snprintf(o,sizeof(o),"%s/ps5steam",mount);snprintf(w,sizeof(w),"%s/ps5pcgamelauncher",mount);
 if(hook_fail){errno=EXDEV;return -1;}
 return rename(o,w)&&errno!=ENOENT?-1:0;
}
/* Two threads probing the same target concurrently (hot-plug refresh vs. download manager). */
typedef struct {StorageTarget target;unsigned rounds,failures;} RaceArg;
static void *race(void *p){RaceArg *a=p;for(unsigned i=0;i<a->rounds;++i){StorageTarget t=a->target;if(storage_target_probe(&t))++a->failures;}return NULL;}
static int swap_mode;static char swap_target[8300],swap_folder[8200];
static void swap_hook(const char *dir){
 if(strcmp(dir,swap_folder))return;
 char old[8300];snprintf(old,sizeof(old),"%s.old",dir);int mode=swap_mode;swap_mode=0;storage_targets_set_probe_hook_for_test(NULL);
 if(!mode||rename(dir,old))return;
 if(mode==1)(void)symlink(swap_target,dir);else (void)mkdir(dir,0755);
}
int main(void){
 static StorageTargetList list;char line[16384];
 while(fgets(line,sizeof(line),stdin)){
  line[strcspn(line,"\r\n")]=0;char cmd[32]={0},a[8192]={0},b[8192]={0},c[64]={0};
  int args=sscanf(line,"%31s %8191s %8191s %63s",cmd,a,b,c);
  if(args<1)continue;
  if(!strcmp(cmd,"component")||!strcmp(cmd,"path")){
   size_t n;char *s=unhex(args>1?a:"",&n);if(!s){printf("{\"error\":1}\n");continue;}
   int rc=!strcmp(cmd,"component")?storage_name_component_check(s,n):storage_relative_path_check(s);
   printf("{\"rc\":%d,\"text\":",rc);json_string(storage_name_error_text(rc));printf("}\n");free(s);
  }else if(!strcmp(cmd,"cmp")||!strcmp(cmd,"hash")){
   size_t n,m;char *x=unhex(a,&n),*y=unhex(args>2?b:"",&m);
   if(!x||!y){printf("{\"error\":1}\n");free(x);free(y);continue;}
   if(!strcmp(cmd,"cmp")){int r=storage_name_compare_fold(x,y);printf("{\"rc\":%d}\n",r<0?-1:r>0);}
   else printf("{\"rc\":%d}\n",storage_name_hash_fold(x)==storage_name_hash_fold(y));
   free(x);free(y);
  }else if(!strcmp(cmd,"roots")){
   storage_targets_set_roots_for_test(strcmp(a,"-")?a:NULL,strcmp(b,"-")?b:NULL,atoi(c));printf("{\"rc\":0}\n");
  }else if(!strcmp(cmd,"data-access")){
   int rc=storage_data_access();printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);
  }else if(!strcmp(cmd,"swap")){
   /* swap <link|dir|-> <folder>: the next write probe in <folder> finds it replaced (renamed to <folder>.old, then a link
    * to the existing directory <folder>.out or a new empty directory in its place) between the folder checks and the
    * creation of its file; one shot. */
   swap_mode=!strcmp(a,"link")?1:!strcmp(a,"dir")?2:0;snprintf(swap_folder,sizeof(swap_folder),"%s",b);snprintf(swap_target,sizeof(swap_target),"%s.out",b);
   storage_targets_set_probe_hook_for_test(swap_mode?swap_hook:NULL);printf("{\"rc\":0}\n");
  }else if(!strcmp(cmd,"fault")){
   storage_targets_set_open_fault_for_test(atoi(a),atoi(b));printf("{\"rc\":0}\n");
  }else if(!strcmp(cmd,"hook")){
   /* hook <on|off|fail>: storage_targets_set_rebrand; prints the mounts seen so far, then clears them */
   if(!strcmp(a,"off"))storage_targets_set_rebrand(NULL);else if(a[0]){hook_fail=!strcmp(a,"fail");storage_targets_set_rebrand(test_rebrand);}
   printf("{\"rc\":0,\"calls\":[%s]}\n",hook_log);hook_used=0;hook_log[0]=0;
  }else if(!strcmp(cmd,"refresh")||!strcmp(cmd,"presence")){
   unsigned before=events;log_used=0;event_log[0]=0;int rc=!strcmp(cmd,"refresh")?storage_targets_refresh(&list):storage_targets_presence(&list);
   printf("{\"rc\":%d,\"ready\":%u,\"generation\":%u,\"count\":%u,\"events\":%u,\"log\":[%s],\"targets\":[",rc,list.ready,list.generation,list.count,events-before,event_log);
   for(unsigned i=0;i<list.count;++i){const StorageTarget *t=&list.targets[i];
    printf("%s{\"id\":%u,\"kind\":%u,\"slot\":%u,\"fs\":%u,\"status\":%u,\"readable\":%u,\"listable\":%d,\"error\":%d,\"free\":%llu,\"total\":%llu,\"block\":%u,\"mount\":",
     i?",":"",t->id,t->kind,t->slot,t->fs,t->status,t->readable,storage_target_listable(t),t->error,(unsigned long long)t->free_bytes,(unsigned long long)t->total_bytes,t->block_size);
    json_string(t->mount);printf(",\"games\":");json_string(t->games);printf(",\"fs_name\":");json_string(t->fs_name);
    printf(",\"label\":");json_string(t->label);printf(",\"status_text\":");json_string(storage_status_text(t->status));printf("}");}
   printf("]}\n");
  }else if(!strcmp(cmd,"set")){
   unsigned i=(unsigned)atoi(a);if(i>=STORAGE_TARGET_MAX){printf("{\"error\":1}\n");continue;}
   list.count=STORAGE_TARGET_MAX;list.targets[i].status=(uint8_t)atoi(b);list.targets[i].free_bytes=strtoull(c,NULL,10);
   int ext=i>=STORAGE_EXT_INDEX;list.targets[i].slot=(uint8_t)(ext?i-STORAGE_EXT_INDEX:i?i-1:0);
   list.targets[i].id=ext?STORAGE_ID_EXT(i-STORAGE_EXT_INDEX):i?STORAGE_ID_USB(i-1):STORAGE_ID_INTERNAL;list.targets[i].kind=ext?STORAGE_KIND_EXT:i?STORAGE_KIND_USB:STORAGE_KIND_INTERNAL;printf("{\"rc\":0}\n");
  }else if(!strcmp(cmd,"reserve")){
   storage_targets_set_internal_reserve(strtoull(a,NULL,10));printf("{\"rc\":0}\n");
  }else if(!strcmp(cmd,"ext-reserve")){
   storage_targets_set_ext_reserve(strtoull(a,NULL,10));printf("{\"rc\":0}\n");
  }else if(!strcmp(cmd,"usable")){
   unsigned i=(unsigned)atoi(a);if(i>=STORAGE_TARGET_MAX){printf("{\"error\":1}\n");continue;}
   printf("{\"usable\":%llu,\"reserve\":%llu}\n",(unsigned long long)storage_target_usable(&list.targets[i]),(unsigned long long)storage_target_reserve(&list.targets[i]));
  }else if(!strcmp(cmd,"label")){
   /* label <index> <pl|en>: storage_target_label of a target in the active language */
   unsigned i=(unsigned)atoi(a);if(i>=STORAGE_TARGET_MAX){printf("{\"error\":1}\n");continue;}
   (void)i18n_set_language(!strcmp(b,"en")?"en":"pl");char out[32];int rc=storage_target_label(&list.targets[i],out,sizeof(out));
   printf("{\"rc\":%d,\"label\":",rc);json_string(rc?"":out);printf("}\n");(void)i18n_set_language("pl");
  }else if(!strcmp(cmd,"default")){
   errno=0;int rc=storage_targets_default(&list,(uint32_t)strtoul(a,NULL,10),strtoull(b,NULL,10));
   printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc<0?errno:0);
  }else if(!strcmp(cmd,"find")){
   const StorageTarget *t=storage_targets_find(&list,(uint32_t)strtoul(a,NULL,10));
   printf("{\"index\":%d}\n",t?(int)(t-list.targets):-1);
  }else if(!strcmp(cmd,"space")){
   uint64_t f=0,t=0;uint32_t bs=0;int rc=storage_space(a,&f,&t,&bs);
   printf("{\"rc\":%d,\"errno\":%d,\"free\":%llu,\"total\":%llu,\"block\":%u}\n",rc,rc?errno:0,(unsigned long long)f,(unsigned long long)t,bs);
  }else if(!strcmp(cmd,"probe-race")){
   unsigned i=(unsigned)atoi(a);if(i>=STORAGE_TARGET_MAX){printf("{\"error\":1}\n");continue;}
   RaceArg x[2];pthread_t th[2];int started=0;
   for(unsigned k=0;k<2;++k){x[k].target=list.targets[i];x[k].rounds=(unsigned)atoi(b);x[k].failures=0;}
   for(unsigned k=0;k<2;++k)if(!pthread_create(&th[k],NULL,race,&x[k]))++started;
   for(int k=0;k<started;++k)pthread_join(th[k],NULL);
   printf("{\"started\":%d,\"failures\":%u}\n",started,x[0].failures+x[1].failures);
  }else if(!strcmp(cmd,"texts")){
   printf("{\"status\":[");for(int i=0;i<=7;++i){if(i)putchar(',');json_string(storage_status_text(i));}
   printf("],\"names\":[");for(int i=0;i<=STORAGE_NAME_COUNT;++i){if(i)putchar(',');json_string(storage_name_error_text(i));}printf("]}\n");
  }else printf("{\"error\":2}\n");
  fflush(stdout);
 }
 return 0;
}
