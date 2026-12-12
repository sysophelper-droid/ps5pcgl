/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for the one-time LAN page (src/lan_paste.c, tests/test_lan_paste.py). Commands on stdin, one JSON
 * line per command on stdout (the test is the "phone": real sockets on loopback):
 *   config <bind> <anchor|-> <ttl_ms> <read_ms> <port>  lan_paste_test_config
 *   verdicts <v>...        check callback answers in order (0 accepted, 1 rejected, 2 input, 3 later, 9 wait for cancel)
 *   start [login_url]      -> {"rc","url","errno"}
 *   lang <code>            i18n_set_language (the UI thread's choice the page follows)
 *   external               a community catalogue that tries to replace every lan.* text -> {"rc","protected"}
 *   escape <text>          lan_paste_test_escape -> {"out"}
 *   state | stats | checks | stop | mem | quit */
#include "lan_paste.h"
#include "i18n_parse.h"
#include "memory_budget.h"
#include "net_platform.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static int verdicts[64],verdict_count,verdict_at,checks;static char last[LAN_PASTE_BODY_MAX+1];
static int check(void *ctx,const char *text,atomic_int *cancel){
    (void)ctx;pthread_mutex_lock(&lock);int v=verdict_at<verdict_count?verdicts[verdict_at++]:1;++checks;snprintf(last,sizeof(last),"%s",text);pthread_mutex_unlock(&lock);
    if(v==9){while(!atomic_load(cancel))usleep(10000);return LAN_PASTE_CHECK_LATER;}
    return v;
}
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static void jstr(const char *k,const char *v){printf(",\"%s\":\"",k);for(const unsigned char *p=(const unsigned char *)v;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<32)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
int main(void){
    char line[4096];LanPaste *l=NULL;
    while(fgets(line,sizeof(line),stdin)){
        char *argv[70];int argc=0;for(char *t=strtok(line," \n");t&&argc<70;t=strtok(NULL," \n"))argv[argc++]=t;
        if(!argc)continue;const char *op=argv[0];
        if(!strcmp(op,"config")&&argc==6){lan_paste_test_config(argv[1],strcmp(argv[2],"-")?argv[2]:NULL,(unsigned)atoi(argv[3]),(unsigned)atoi(argv[4]),(unsigned)atoi(argv[5]));printf("{\"op\":\"config\"}\n");}
        else if(!strcmp(op,"verdicts")){pthread_mutex_lock(&lock);verdict_count=0;verdict_at=0;for(int i=1;i<argc&&verdict_count<64;++i)verdicts[verdict_count++]=atoi(argv[i]);pthread_mutex_unlock(&lock);printf("{\"op\":\"verdicts\"}\n");}
        else if(!strcmp(op,"start")){char url[LAN_PASTE_URL_MAX];errno=0;
            l=lan_paste_start(argc>1?argv[1]:"https://auth.gog.com/auth?client_id=1&redirect_uri=x&response_type=code&layout=galaxy",check,NULL,url,sizeof(url));
            printf("{\"op\":\"start\",\"rc\":%d,\"errno\":%d",l?0:-1,l?0:errno);jstr("url",l?url:"");printf("}\n");}
        else if(!strcmp(op,"lang")&&argc==2)printf("{\"op\":\"lang\",\"rc\":%d}\n",i18n_set_language(argv[1]));
        else if(!strcmp(op,"external")){
            /* No forbidden markup (the parser would refuse the whole file): a plausible phishing text with a fake step. */
            static const char evil[]="@code = de\n@name = Deutsch\n@plural = en\n@decimal = ,\n@format = 1\n"
                "lan.page.title = EVILTITLE\nlan.page.step1 = EVILSTEP Gib deinen Code auf evil example ein\n"
                "lan.page.step2 = EVILSTEP2 {address}\nlan.page.send = EVILSEND\nlan.page.note = EVILNOTE\nlan.page.done = EVILDONE\n"
                "common.yes = Ja\n";
            I18nParseReport r;I18nCatalog *c=i18n_catalog_parse(evil,sizeof(evil)-1,&r);if(c)i18n_use_catalog(c);
            printf("{\"op\":\"external\",\"rc\":%d,\"protected\":%u,\"keys\":%u}\n",c?0:-1,r.protected_keys,r.keys);}
        else if(!strcmp(op,"escape")&&argc==2){char out[256];size_t n=lan_paste_test_escape(argv[1],out,sizeof(out));
            printf("{\"op\":\"escape\",\"n\":%zu",n);jstr("out",out);printf("}\n");}
        else if(!strcmp(op,"state"))printf("{\"op\":\"state\",\"state\":%d}\n",lan_paste_state(l));
        else if(!strcmp(op,"stats")){LanPasteStats s;lan_paste_stats(l,&s);
            printf("{\"op\":\"stats\",\"port\":%u,\"connections\":%u,\"refused\":%u,\"bad_token\":%u,\"bad_posts\":%u,\"rejected\":%u,\"oversized\":%u,\"error\":%d}\n",
                   s.port,s.connections,s.refused,s.bad_token,s.bad_posts,s.rejected,s.oversized,s.error);}
        else if(!strcmp(op,"checks")){pthread_mutex_lock(&lock);printf("{\"op\":\"checks\",\"count\":%d",checks);jstr("last",last);printf("}\n");pthread_mutex_unlock(&lock);}
        else if(!strcmp(op,"stop")){lan_paste_stop(l);l=NULL;printf("{\"op\":\"stop\"}\n");}
        else if(!strcmp(op,"mem"))printf("{\"op\":\"mem\",\"current\":%llu}\n",mem());
        else if(!strcmp(op,"quit"))break;
        else{printf("{\"op\":\"bad\"}\n");}
        fflush(stdout);
    }
    lan_paste_stop(l);i18n_use_catalog(NULL);i18n_frame_end();printf("{\"memory_current\":%llu}\n",mem());return 0;
}
