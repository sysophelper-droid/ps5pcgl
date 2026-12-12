/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PERFORMANCE_H
#define PS5PCGL_PERFORMANCE_H
#include <stdint.h>
#define PERF_BUCKETS 15
typedef struct {uint64_t bins[PERF_BUCKETS],count,max;} PerfHistogram;
uint64_t perf_clock_us(void);
void perf_observe(PerfHistogram *histogram,uint64_t microseconds);
uint32_t perf_p95(const PerfHistogram *histogram);
uint32_t perf_max(const PerfHistogram *histogram);
/* Diagnostic-only synthetic worker. It never calls Steam, changes account
 * state or reads/writes private cache. Same production index/heap budget. */
typedef struct PerformanceProbe PerformanceProbe;
PerformanceProbe *performance_probe_start(void);
int performance_probe_done(const PerformanceProbe *probe);
void performance_probe_finish(PerformanceProbe *probe);
#endif
