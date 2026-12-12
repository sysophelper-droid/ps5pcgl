/* SPDX-License-Identifier: GPL-3.0-or-later
 * Harness for src/gog_script.c: "plan <language> <app> <script>..." prints the report, the HKLM fragment, the HKCU values
 * ("U key|name|data") and the folders ("F base rel"); "apply <game> <prefix> <language> <app> <product>..." loads, applies
 * and prints JSON. Both end with the managed memory back at zero. */
#include "gog_script.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
int main(int argc,char **argv){
    if(argc>=4&&!strcmp(argv[1],"plan")){
        static char buf[GOG_SCRIPT_FILES][GOG_SCRIPT_MAX+16];const char *texts[GOG_SCRIPT_FILES];size_t sizes[GOG_SCRIPT_FILES];unsigned n=0;
        for(int i=4;i<argc&&n<GOG_SCRIPT_FILES;++i){FILE *f=fopen(argv[i],"rb");if(!f)return 2;sizes[n]=fread(buf[n],1,sizeof(buf[n]),f);fclose(f);texts[n]=buf[n];++n;}
        GogScriptPlan p;GogScriptReport r;int rc=gog_script_plan(texts,sizes,n,argv[2],argv[3],&p,&r);int e=errno;
        printf("rc=%d errno=%d scripts=%u actions=%u values=%u user=%u folders=%u skipped=%u unsupported=%u\n",rc,rc?e:0,r.scripts,r.actions,r.values,
               r.user_values,rc?0:p.folder_count,r.skipped,r.unsupported);
        if(!rc){fwrite(p.fragment,1,p.fragment_size,stdout);printf("\n--\n");
            for(unsigned i=0;i<p.user_count;++i)printf("U %s|%s|%s\n",p.user[i].key,p.user[i].name?p.user[i].name:"-",p.user[i].data?p.user[i].data:"-");
            for(unsigned i=0;i<p.folder_count;++i)printf("F %u %s\n",p.folders[i].base,p.folders[i].rel);}
        gog_script_plan_free(&p);MemoryStats s;memory_stats(&s);if(s.current)return 4;return 0;}
    if(argc>=7&&!strcmp(argv[1],"apply")){
        uint64_t products[GOG_SCRIPT_FILES];unsigned n=0;for(int i=6;i<argc&&n<GOG_SCRIPT_FILES;++i)products[n++]=strtoull(argv[i],NULL,10);
        GogScriptPlan p;GogScriptReport r;unsigned made=0;int rc=gog_script_load(argv[2],products,n,argv[4],argv[5],&p,&r),e=errno,ac=0,ae=0;
        if(!rc){ac=gog_script_apply(&p,argv[2],argv[3],&made);ae=errno;}
        unsigned folders=rc?0:p.folder_count,values=r.values,user=r.user_values;size_t frag=rc?0:p.fragment_size;
        gog_script_plan_free(&p);MemoryStats s;memory_stats(&s);
        printf("{\"rc\":%d,\"errno\":%d,\"apply\":%d,\"apply_errno\":%d,\"made\":%u,\"folders\":%u,\"values\":%u,\"user\":%u,\"fragment\":%zu,\"memory\":%llu}\n",
               rc,rc<0?e:0,ac,ac?ae:0,made,folders,values,user,frag,(unsigned long long)s.current);return 0;}
    return 2;}
