/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Contract reader: the upstream psfwd reference library
 * (third_party/ps5-forwarder-format, GPL-3.0-or-later) reads the tiles PS5Steam
 * writes and produces reference file bodies. Host tests only. */
#include "psfwd.h"
#include <stdio.h>
#include <string.h>

static void js(const char *k,const char *v)
{
    printf("\"%s\":\"",k);
    for(const unsigned char *p=(const unsigned char *)v;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<0x20)printf("\\u%04x",*p);else putchar(*p);}
    printf("\",");
}
int main(int argc,char **argv)
{
    if(argc<3) return 2;
    if(!strcmp(argv[1],"read")) {
        psfwd_info info;memset(&info,0,sizeof(info));
        int ok=psfwd_read(argv[2],&info);
        printf("{\"ok\":%d,\"is_forwarder\":%d,",ok,psfwd_is_forwarder(argv[2]));
        js("title_id",info.title_id);js("name",info.name);js("target",info.target);js("creator",info.creator);
        printf("\"format\":%d,\"has_icon\":%d,\"has_backgrounds\":%d,\"argv\":[",info.format,info.has_icon,info.has_backgrounds);
        for(int i=0;i<info.argc;++i) printf("%s\"%s\"",i?",":"",info.argv[i]);
        printf("]}\n");return 0;
    }
    if(!strcmp(argv[1],"param")&&argc>=4) {
        psfwd_spec s;memset(&s,0,sizeof(s));s.title_id=argv[2];s.name=argv[3];
        char out[8192];size_t n=psfwd_param_json(&s,out,sizeof(out));fwrite(out,1,n,stdout);return n?0:1;
    }
    if(!strcmp(argv[1],"forwarder")&&argc>=4) {
        psfwd_spec s;memset(&s,0,sizeof(s));s.target=argv[2];s.creator=argv[3];s.argc=argc-4;s.argv=(const char *const *)argv+4;
        char out[8192];size_t n=psfwd_forwarder_json(&s,out,sizeof(out));fwrite(out,1,n,stdout);return n?0:1;
    }
    if(!strcmp(argv[1],"upgrade")&&argc>=4) {printf("{\"upgraded\":%d}\n",psfwd_upgrade(argv[2],argv[3]));return 0;}
    return 2;
}
