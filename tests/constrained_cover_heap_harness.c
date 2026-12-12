/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "memory_budget.h"
#include "cover_image.h"
#include <stdio.h>
#include <assert.h>
#include <stdlib.h>
void *budget_test_malloc(size_t);
void budget_test_free(void *);
size_t budget_test_heap_used(void);
int main(int argc,char **argv){
 assert(argc==3);FILE *file=fopen(argv[1],"rb");assert(file);unsigned char jpeg[256000];size_t size=fread(jpeg,1,sizeof(jpeg),file);assert(size&&feof(file));fclose(file);
 /* Runtime/TLS allocations are outside the app's managed64MiB budget. */
 void *runtime=budget_test_malloc(4*1024*1024);assert(runtime);
 void *frame=memory_alloc(1920*1080*4);assert(frame);uint32_t *covers[64]={0};unsigned decoded=0,memory_errors=0;
 for(unsigned i=0;i<64;++i){covers[i]=memory_alloc(COVER_PIXELS*sizeof(uint32_t));if(!covers[i]){++memory_errors;continue;}CoverDecodeInfo info;int rc=cover_image_decode_info(jpeg,size,covers[i],&info);if(!rc)++decoded;else if(info.reason==COVER_IMAGE_MEMORY)++memory_errors;}
 MemoryBackendStats backend;memory_backend_stats(&backend);MemoryStats live;memory_stats(&live);assert(live.peak<=APP_MEMORY_LIMIT);
 int mapped=atoi(argv[2]);if(mapped){assert(decoded==64&&!memory_errors&&backend.mapped_current>12*1024*1024&&!backend.heap_failures&&!backend.map_failures);}else assert(decoded<64&&memory_errors&&backend.heap_failures);
 for(unsigned i=0;i<64;++i)memory_free(covers[i]);memory_free(frame);budget_test_free(runtime);MemoryStats end;memory_stats(&end);memory_backend_stats(&backend);assert(!end.current&&!backend.mapped_current&&!budget_test_heap_used());
 printf("{\"decoded\":%u,\"memory_errors\":%u,\"mapped\":%s,\"managed_end\":0}\n",decoded,memory_errors,mapped?"true":"false");return 0;
}
