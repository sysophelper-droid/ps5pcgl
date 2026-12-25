/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for "Dostęp przez sieć" (src/lan_web.c, tests/test_lan_web.py). Commands on stdin, one JSON line per
 * command on stdout (the test is the browser: real sockets on loopback, temporary folders as drives):
 *   config <bind> <anchor|-> <read_ms> <idle_ms> <lock_ms> <port> <slack>   lan_web_test_config
 *   roots <internal_mount> <usb_parent>       storage_targets_set_roots_for_test (plain folders as USB slots)
 *   paths <internal_parent|-> <local_dir|->   LanWebConfig paths
 *   reserve <bytes>                           storage_targets_set_internal_reserve
 *   games <n>                                 the games callback lists n games (the first has markup in its name)
 *   start [pl|en]                             -> {"rc","url","code","errno"}
 *   stats | rescans | stop | mem | quit
 *   name <text> | path <text>                 lan_web_name_check / lan_web_path_check -> {"ok"}
 *   json <text>                               lan_web_test_json -> {"out"} */
#include "lan_web.h"
#include "lan_fs.h"
#include "lan_ftp.h"
#include "diagnostics.h"
#include "i18n.h"
#include "memory_budget.h"
#include "storage_targets.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int probing,entries;
void diag_emit(diag_event event,int result,int error_number){
    if(probing&&event==DIAG_LOCAL_SCAN)printf("%s\"%d\":%d",entries++?",":"",result,error_number);
}
static unsigned game_count;static atomic_int rescans;
static unsigned games(void *ctx,LanWebGame *out,unsigned capacity){
    (void)ctx;unsigned n=game_count<capacity?game_count:capacity;
    for(unsigned i=0;i<n;++i){if(!i)snprintf(out[i].name,sizeof(out[i].name),"<b>\"Gra\" & 'Ś'</b>\\");else snprintf(out[i].name,sizeof(out[i].name),"Game %u",i);out[i].root=(uint8_t)(i&1);}
    return n;
}
static int rescan(void *ctx){(void)ctx;atomic_fetch_add(&rescans,1);return 0;}
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static void jstr(const char *k,const char *v){printf(",\"%s\":\"",k);for(const unsigned char *p=(const unsigned char *)v;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<32)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
int main(void){
    char line[4096],internal_parent[1024]="",local_dir[1024]="";LanWeb *w=NULL;
    while(fgets(line,sizeof(line),stdin)){
        line[strcspn(line,"\n")]=0;char *arg=strchr(line,' ');if(arg)*arg++=0;else arg="";
        if(!strcmp(line,"config")){char b[32],a[32];unsigned r,i,k,p;unsigned long long s;
            if(sscanf(arg,"%31s %31s %u %u %u %u %llu",b,a,&r,&i,&k,&p,&s)!=7){printf("{\"rc\":-1}\n");fflush(stdout);continue;}
            lan_web_test_config(b,strcmp(a,"-")?a:NULL,r,i,k,p,s);printf("{\"rc\":0}\n");}
        else if(!strcmp(line,"roots")||!strcmp(line,"mounts")){static char a[1024],b[1024];if(sscanf(arg,"%1023s %1023s",a,b)!=2){printf("{\"rc\":-1}\n");fflush(stdout);continue;}
            storage_targets_set_roots_for_test(a,b,!strcmp(line,"mounts"));printf("{\"rc\":0}\n");}
        else if(!strcmp(line,"probe")){
            StorageTargetList targets={0};atomic_int stop=atoi(arg);
            storage_targets_presence(&targets);
            printf("{");probing=1;entries=0;
            lan_fs_diagnose(&stop,&targets,internal_parent);
            probing=0;printf("}\n");
        }
        else if(!strcmp(line,"paths")){char a[1024],b[1024];if(sscanf(arg,"%1023s %1023s",a,b)!=2){printf("{\"rc\":-1}\n");fflush(stdout);continue;}
            snprintf(internal_parent,sizeof(internal_parent),"%s",strcmp(a,"-")?a:"");snprintf(local_dir,sizeof(local_dir),"%s",strcmp(b,"-")?b:"");printf("{\"rc\":0}\n");}
        else if(!strcmp(line,"reserve")){storage_targets_set_internal_reserve(strtoull(arg,NULL,10));printf("{\"rc\":0}\n");}
        else if(!strcmp(line,"games")){game_count=(unsigned)atoi(arg);printf("{\"rc\":0}\n");}
        else if(!strcmp(line,"faults")){unsigned flags,grace,entries;
            if(sscanf(arg,"%u %u %u",&flags,&grace,&entries)!=3){printf("{\"rc\":-1}\n");fflush(stdout);continue;}
            lan_web_test_faults(flags,grace,entries);printf("{\"rc\":0}\n");}
        else if(!strcmp(line,"waiting"))printf("{\"waiting\":%u}\n",lan_web_test_waiting());
        else if(!strcmp(line,"start")){
            LanWebConfig c={internal_parent,local_dir,!strcmp(arg,"pl")?I18N_LANG_PL:I18N_LANG_EN,games,rescan,NULL};
            char url[LAN_WEB_URL_MAX],code[LAN_WEB_CODE_DIGITS+1];errno=0;w=lan_web_start(&c,url,sizeof(url),code,sizeof(code));
            printf("{\"rc\":%d,\"errno\":%d",w?0:-1,w?0:errno);jstr("url",w?url:"");jstr("code",w?code:"");printf("}\n");}
        else if(!strcmp(line,"theme")){lan_web_set_theme(w,(unsigned)atoi(arg));printf("{\"rc\":0}\n");}
        else if(!strcmp(line,"ftp-timeouts")){unsigned rate,idle,data;
            if(sscanf(arg,"%u %u %u",&rate,&idle,&data)!=3){printf("{\"rc\":-1}\n");fflush(stdout);continue;}
            lan_ftp_test_timeouts(rate,idle,data);printf("{\"rc\":0}\n");}
        else if(!strcmp(line,"ftp")){char url[64];errno=0;int rc=lan_web_enable_ftp(w),e=errno;lan_web_ftp_address(w,url,sizeof(url));
            printf("{\"rc\":%d,\"errno\":%d",rc,e);jstr("url",url);printf("}\n");}
        else if(!strcmp(line,"ftp-stats")){LanWebStats s;lan_web_stats(w,&s);printf("{\"uploading\":%d}\n",s.ftp_uploading);}
        else if(!strcmp(line,"stats")){LanWebStats s;lan_web_stats(w,&s);
            printf("{\"state\":%d,\"port\":%u,\"connections\":%u,\"refused\":%u,\"bad_requests\":%u,\"bad_codes\":%u,\"lockouts\":%u,\"pairings\":%u,"
                   "\"unauthorized\":%u,\"folders\":%u,\"files\":%u,\"adds\":%u,\"failed_uploads\":%u,\"parts_removed\":%u,\"bytes\":%llu,\"uploading\":%d,\"locked\":%d,\"error\":%d,"
                   "\"stopping\":%d,\"finished\":%d}\n",
                   s.error?LAN_WEB_FAILED:!w||s.finished?LAN_WEB_STOPPED:LAN_WEB_RUNNING,s.port,s.connections,s.refused,s.bad_requests,s.bad_codes,s.lockouts,s.pairings,s.unauthorized,s.folders,s.files,s.adds,
                   s.failed_uploads,s.parts_removed,(unsigned long long)s.bytes,s.uploading,s.locked,s.error,s.stopping,s.finished);}
        else if(!strcmp(line,"rescans"))printf("{\"rescans\":%d}\n",atomic_load(&rescans));
        else if(!strcmp(line,"request-stop")){lan_web_request_stop(w);printf("{\"rc\":0}\n");}
        else if(!strcmp(line,"stop")){lan_web_stop(w);w=NULL;printf("{\"rc\":0,\"state\":%d}\n",lan_web_state(w));}
        else if(!strcmp(line,"name"))printf("{\"ok\":%d}\n",lan_web_name_check(arg,strlen(arg)));
        else if(!strcmp(line,"path"))printf("{\"ok\":%d}\n",lan_web_path_check(arg));
        else if(!strcmp(line,"json")){char out[256];size_t n=lan_web_test_json(arg,out,sizeof(out));printf("{\"n\":%zu",n);jstr("out",out);printf("}\n");}
        else if(!strcmp(line,"mem"))printf("{\"memory_current\":%llu}\n",mem());
        else if(!strcmp(line,"quit"))break;
        else printf("{\"rc\":-1,\"unknown\":1}\n");
        fflush(stdout);
    }
    lan_web_stop(w);
    printf("{\"memory_current\":%llu}\n",mem());
    return 0;
}
