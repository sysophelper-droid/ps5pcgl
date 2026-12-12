/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness of src/cef_proxy.c (tests/test_cef_proxy.py):
 *   build <real.dll> <out.dll> [proxy.dll]   the proxy image for a real library (embedded proxy, or the given one)
 *   major <libcef.dll>                       Chromium major from the version resource
 *   ours <file>                              cef_proxy_is_ours
 *   sync <dir> <0|1>                         cef_proxy_sync
 * prints one JSON object: rc, errno (and size / major / chrome). */
#include "cef_proxy.h"
#include "memory_budget.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *slurp(const char *path,size_t *size)
{
    FILE *f=fopen(path,"rb");if(!f)return NULL;
    fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);
    unsigned char *d=malloc(n>0?(size_t)n:1u);if(d&&fread(d,1,(size_t)n,f)!=(size_t)n){free(d);d=NULL;}
    fclose(f);*size=(size_t)n;return d;
}
int main(int argc,char **argv)
{
    if(argc<3){fprintf(stderr,"usage\n");return 2;}
    if(!strcmp(argv[1],"build")&&argc>=4) {
        PeReader r;if(pe_reader_file(&r,argv[2])){printf("{\"rc\":-1,\"errno\":%d}\n",errno);return 0;}
        unsigned char *out=NULL;size_t size=0;int rc;errno=0;
        if(argc>=5){size_t ps;unsigned char *p=slurp(argv[4],&ps);rc=p?cef_proxy_build_with(&r,p,ps,&out,&size):-1;free(p);}
        else rc=cef_proxy_build(&r,&out,&size);
        int e=rc?errno:0;pe_reader_close(&r);
        if(!rc){FILE *f=fopen(argv[3],"wb");if(!f||fwrite(out,1,size,f)!=size)rc=-2;if(f)fclose(f);}
        memory_free(out);
        MemoryStats st;memory_stats(&st);
        printf("{\"rc\":%d,\"errno\":%d,\"size\":%zu,\"memory_current\":%llu}\n",rc,e,size,(unsigned long long)st.current);return 0;
    }
    if(!strcmp(argv[1],"major")){printf("{\"major\":%u}\n",cef_proxy_file_major(argv[2]));return 0;}
    if(!strcmp(argv[1],"ours")){errno=0;int rc=cef_proxy_is_ours(argv[2]);printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc<0?errno:0);return 0;}
    if(!strcmp(argv[1],"sync")&&argc>=4) {
        unsigned chrome=99;errno=0;int rc=cef_proxy_sync(argv[2],atoi(argv[3]),&chrome);
        MemoryStats st;memory_stats(&st);
        printf("{\"rc\":%d,\"errno\":%d,\"chrome\":%u,\"memory_current\":%llu}\n",rc,rc<0?errno:0,chrome,(unsigned long long)st.current);return 0;
    }
    fprintf(stderr,"usage\n");return 2;
}
