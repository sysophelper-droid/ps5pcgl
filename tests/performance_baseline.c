#include "library_sort.h"
#include "library_search.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
static unsigned long long us(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (unsigned long long)t.tv_sec*1000000+t.tv_nsec/1000;}
int main(void){puts("{\"cases\":[");for(unsigned n=1000;n<=20000;n=n==1000?10000:20000){ContractApp *a=calloc(n,sizeof(*a));uint32_t *o=malloc(n*4),*s=malloc(n*4);for(unsigned i=0;i<n;++i){a[i].appid=i+1;a[i].has_playtime=i%3!=0;a[i].playtime_minutes=i*7;memset(a[i].name,'a',230);snprintf(a[i].name+230,27," %08u",n-i);}unsigned long long t=us();library_sort_order(a,n,1,o,s);unsigned long long sort=us()-t;t=us();unsigned count=0;char q[65];memset(q,'a',63);q[63]='z';q[64]=0;for(unsigned i=0;i<n;++i)count+=search_name_matches(a[i].name,q);unsigned long long query=us()-t;t=us();volatile unsigned rows=0;for(unsigned i=0;i<n;++i)if(search_name_matches(a[o[i]].name,"a"))++rows;unsigned skip=(n-1)/8*8;for(unsigned i=0;i<n;++i){if(!search_name_matches(a[o[i]].name,"a"))continue;if(skip){--skip;continue;}++rows;}printf("{\"apps\":%u,\"sort_us\":%llu,\"worst_query_us\":%llu,\"last_page_us\":%llu,\"matches\":%u,\"rows\":%u}%s\n",n,sort,query,us()-t,count,rows,n==20000?"":",");free(a);free(o);free(s);if(n==20000)break;}puts("]}");}
