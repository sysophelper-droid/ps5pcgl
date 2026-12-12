/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness of src/steam_store.c (tests/test_steam_store.py). Commands (one JSON line each, then the memory counter):
 *   connect <port> | search <term> | describe <appid> | parse <file> | details <file> <appid> | clean <file> [cap]
 *   norm <text> | match <query> <name>... | term <folder> | encode <text> | fdescribe <appid> | fdetails <file> <appid> (full texts) */
#include "i18n.h"
#include "html_text.h"
#include "steam_store.h"
#include "memory_budget.h"
#include "steam_transport.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void str(const char *s){putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');}
static char *slurp(const char *path,size_t *n){FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long z=ftell(f);fseek(f,0,SEEK_SET);
    char *b=malloc((size_t)z+1);*n=fread(b,1,(size_t)z,f);b[*n]=0;fclose(f);return b;}
static void results(int rc,const SteamStoreResult *r,unsigned n,const char *op){
    printf("{\"op\":\"%s\",\"rc\":%d,\"results\":[",op,rc);for(unsigned i=0;i<n;++i){printf("%s{\"appid\":%u,\"name\":",i?",":"",r[i].appid);str(r[i].name);printf("}");}
    MemoryStats m;memory_stats(&m);printf("],\"mem\":%llu}\n",(unsigned long long)m.current);}
int main(int argc,char **argv){
    for(int i=1;i<argc;++i){const char *op=argv[i];
        if(!strcmp(op,"connect")&&i+1<argc){steam_test_connect_override("127.0.0.1",(unsigned)atoi(argv[++i]));printf("{\"op\":\"connect\"}\n");}
        else if(!strcmp(op,"search")&&i+1<argc){SteamStoreResult r[STEAM_STORE_RESULTS_MAX];unsigned n=0;int rc=steam_store_search(argv[++i],r,STEAM_STORE_RESULTS_MAX,&n,NULL);results(rc,r,n,"search");}
        else if(!strcmp(op,"parse")&&i+2<argc){size_t n;char *b=slurp(argv[++i],&n);unsigned cap=(unsigned)atoi(argv[++i]);SteamStoreResult r[16];unsigned c=0;
            int rc=steam_store_parse_search(b,n,r,cap,&c);free(b);results(rc,r,c,"parse");}
        else if(!strcmp(op,"describe")&&i+1<argc){char out[STEAM_STORE_DESCRIPTION_MAX];int rc=steam_store_description((uint32_t)strtoul(argv[++i],NULL,10),out,sizeof(out),NULL);
            printf("{\"op\":\"describe\",\"rc\":%d,\"text\":",rc);str(out);MemoryStats m;memory_stats(&m);printf(",\"mem\":%llu}\n",(unsigned long long)m.current);}
        else if((!strcmp(op,"fdescribe")||!strcmp(op,"fdescribe_en"))&&i+1<argc){char out[STEAM_STORE_DESCRIPTION_MAX];char *full=malloc(HTML_TEXT_FULL_MAX);
            int rc=steam_store_descriptions((uint32_t)strtoul(argv[++i],NULL,10),strcmp(op,"fdescribe")?I18N_LANG_EN:I18N_LANG_PL,out,sizeof(out),full,HTML_TEXT_FULL_MAX,NULL);
            printf("{\"op\":\"fdescribe\",\"rc\":%d,\"text\":",rc);str(out);printf(",\"full\":");str(full);MemoryStats m;memory_stats(&m);printf(",\"mem\":%llu}\n",(unsigned long long)m.current);free(full);}
        else if(!strcmp(op,"fdetails")&&i+2<argc){size_t n;char *b=slurp(argv[++i],&n);char out[STEAM_STORE_DESCRIPTION_MAX];char *full=malloc(HTML_TEXT_FULL_MAX);
            int rc=steam_store_parse_descriptions(b,n,(uint32_t)strtoul(argv[++i],NULL,10),out,sizeof(out),full,HTML_TEXT_FULL_MAX);free(b);
            printf("{\"op\":\"fdetails\",\"rc\":%d,\"text\":",rc);str(out);printf(",\"full\":");str(full);printf(",\"len\":%zu}\n",strlen(full));free(full);}
        else if(!strcmp(op,"details")&&i+2<argc){size_t n;char *b=slurp(argv[++i],&n);char out[STEAM_STORE_DESCRIPTION_MAX];int rc=steam_store_parse_details(b,n,(uint32_t)strtoul(argv[++i],NULL,10),out,sizeof(out));free(b);
            printf("{\"op\":\"details\",\"rc\":%d,\"text\":",rc);str(out);printf("}\n");}
        else if(!strcmp(op,"clean")&&i+2<argc){size_t n;char *b=slurp(argv[++i],&n);size_t cap=(size_t)atoi(argv[++i]);char *out=malloc(cap?cap:1);steam_store_text_clean(b,out,cap);
            printf("{\"op\":\"clean\",\"text\":");str(cap?out:"");printf(",\"len\":%zu}\n",cap?strlen(out):0);free(out);free(b);}
        else if(!strcmp(op,"norm")&&i+1<argc){char out[600];steam_store_normalize(argv[++i],out,sizeof(out));printf("{\"op\":\"norm\",\"text\":");str(out);printf("}\n");}
        else if(!strcmp(op,"term")&&i+1<argc){char out[STEAM_STORE_TERM_MAX+1];steam_store_term_from_folder(argv[++i],out,sizeof(out));printf("{\"op\":\"term\",\"text\":");str(out);printf("}\n");}
        else if(!strcmp(op,"encode")&&i+1<argc){char out[512];int rc=steam_store_urlencode(argv[++i],out,sizeof(out));printf("{\"op\":\"encode\",\"rc\":%d,\"text\":",rc);str(out);printf("}\n");}
        else if(!strcmp(op,"match")&&i+1<argc){const char *q=argv[++i];SteamStoreResult r[16];unsigned n=0;
            while(i+1<argc&&n<16&&strcmp(argv[i+1],"--")){memset(&r[n],0,sizeof(r[n]));r[n].appid=n+1;snprintf(r[n].name,sizeof(r[n].name),"%s",argv[++i]);++n;}
            if(i+1<argc&&!strcmp(argv[i+1],"--"))++i;printf("{\"op\":\"match\",\"index\":%d}\n",steam_store_match(q,r,n));}
        else{printf("{\"op\":\"unknown\"}\n");return 2;}
    }
    MemoryStats m;memory_stats(&m);printf("{\"memory_current\":%llu}\n",(unsigned long long)m.current);return 0;
}
