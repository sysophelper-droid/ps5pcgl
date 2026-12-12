/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Performance histograms and clock helpers (p95, max) | Histogramy wydajności i pomocnicze zegary (p95, max) */
#include "performance.h"
#include <limits.h>
#include <time.h>
static const uint32_t limits[PERF_BUCKETS]={64,125,250,500,1000,2000,4000,8000,16000,33000,50000,100000,250000,1000000,INT_MAX};
uint64_t perf_clock_us(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (uint64_t)t.tv_sec*1000000+(uint64_t)t.tv_nsec/1000;}
void perf_observe(PerfHistogram *h,uint64_t us){if(!h)return;unsigned i=0;while(i+1<PERF_BUCKETS&&us>limits[i])++i;++h->bins[i];++h->count;if(us>h->max)h->max=us;}
uint32_t perf_p95(const PerfHistogram *h){if(!h||!h->count)return 0;uint64_t target=h->count-h->count/20,total=0;for(unsigned i=0;i<PERF_BUCKETS;++i){total+=h->bins[i];if(total>=target)return limits[i];}return INT_MAX;}
uint32_t perf_max(const PerfHistogram *h){return !h?0:h->max>INT_MAX?INT_MAX:(uint32_t)h->max;}
