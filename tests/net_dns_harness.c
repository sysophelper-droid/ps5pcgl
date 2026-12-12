/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net_platform.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
int main(void){atomic_int resolver,cancelled;atomic_init(&resolver,-1);atomic_init(&cancelled,0);char ip[16];unsigned l,h,s;
 int a=np_lookup("localhost",ip,&resolver,&cancelled);int b=np_lookup("localhost",ip,&resolver,&cancelled);np_dns_stats(&l,&h,&s);
 np_dns_flush();int c=np_lookup("localhost",ip,&resolver,&cancelled);unsigned l2,h2;np_dns_stats(&l2,&h2,NULL);
 /* np_dns_forget: the next lookup is not a cache hit. */
 np_dns_forget("localhost");int e=np_lookup("localhost",ip,&resolver,&cancelled);unsigned h3;np_dns_stats(NULL,&h3,NULL);
 /* A passed deadline: no resolver attempt at all (fails at once). */
 uint64_t t0=np_milliseconds();errno=0;int f=np_lookup_until("example.invalid",ip,&resolver,&cancelled,t0>1?t0-1:1);int f_timeout=errno==ETIMEDOUT;uint64_t took=np_milliseconds()-t0;
 /* A resolver failure well before the deadline is a DNS failure even if a stale ETIMEDOUT was in errno. */
 uint64_t t1=np_milliseconds();errno=ETIMEDOUT;int dh=np_lookup_until("example.invalid",ip,&resolver,&cancelled,t1+20000);int h_errno_timeout=errno==ETIMEDOUT;uint64_t h_took=np_milliseconds()-t1;
 int g=np_lookup_until("localhost",ip,&resolver,&cancelled,t0>1?t0-1:1);   /* cached: still answered */
 atomic_store(&cancelled,1);int d=np_lookup("example.invalid",ip,&resolver,&cancelled);
 printf("{\"a\":%d,\"b\":%d,\"c\":%d,\"d\":%d,\"e\":%d,\"f\":%d,\"g\":%d,\"f_timeout\":%d,\"h\":%d,\"h_timeout\":%d,\"h_took\":%llu,\"took\":%llu,\"lookups\":%u,\"hits\":%u,\"after_flush_hits\":%u,\"after_forget_hits\":%u,\"ip\":\"%s\"}\n",
  a,b,c,d,e,f,g,f_timeout,dh,h_errno_timeout,(unsigned long long)h_took,(unsigned long long)took,l,h,h2,h3,ip);return 0;}
