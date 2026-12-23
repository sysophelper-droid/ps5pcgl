/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef int BOOL;
typedef uint64_t ULONG64;
typedef uint16_t WCHAR;
typedef struct { unsigned Length; WCHAR *Buffer; } UNICODE_STRING;
enum { FALSE = 0, TRUE = 1, SEC_IMAGE = 8 };
static sigset_t server_block_set;
enum { VM_STAT_LIVE_VIEWS = 12 };
static ULONG64 vm_stats[13];
static pthread_mutex_t virtual_mutex;
static unsigned tries;
static int observed_try(pthread_mutex_t *mutex)
{
    ++tries;
    return pthread_mutex_trylock(mutex);
}
static struct file_view { unsigned protect, ps5_dll; void *base; size_t size; } records[8193];
static unsigned count, busy;
#define WINE_RB_FOR_EACH_ENTRY(view,tree,type,entry) for (view=records; view<records+count; view++)
static int __wine_ps5_try_image_bytes(const void *p, size_t span, size_t *out)
{
    if (busy) return 0;
    *out = *(const size_t *)p;
    assert(*out <= span);
    return 1;
}
#define pthread_mutex_trylock observed_try
#include "images.h"
#undef pthread_mutex_trylock

static int match(const char *text)
{
    WCHAR name[128];
    size_t n = strlen(text);
    assert(n < 128);
    for (size_t i=0; i<n; i++) name[i]=(unsigned char)text[i];
    name[n]='X'; /* no terminator */
    UNICODE_STRING path = { (unsigned)(n * sizeof(WCHAR)), name };
    return ps5_cef_name(&path);
}
int main(void)
{
    assert(match("LiBcEf.dLL") && match("Z:\\Bin64\\libcef_pcgl_real.dll"));
    assert(match("/Bin64/LIBCEF_PCGL_REAL.DLL"));
    assert(!match("libcef.dll.old") && !match("otherlibcef.dll") && !match(""));
    ULONG64 out[4]={42,43,44,45};
    assert(!ps5_image_totals(out) && !tries);
    assert(out[0]==42 && out[1]==43 && out[2]==44 && out[3]==45);
    assert(!pthread_mutex_init(&virtual_mutex,NULL));
    sigemptyset(&server_block_set);
    sigaddset(&server_block_set, SIGUSR1);
    size_t a=256, b=16, c=0;
    records[0]=(struct file_view){SEC_IMAGE,2,&a,512};
    records[1]=(struct file_view){SEC_IMAGE,1,&b,64};
    records[2]=(struct file_view){SEC_IMAGE,0,NULL,64};
    records[3]=(struct file_view){0,1,NULL,64};
    records[4]=(struct file_view){SEC_IMAGE,1,&c,48};
    count=5;
    __atomic_store_n(&vm_stats[12],count,__ATOMIC_RELEASE);
    assert(ps5_image_totals(out) && tries==1);
    assert(out[0]==272 && out[1]==256 && out[2]==3 && out[3]==1);
    out[0]=42;
    pthread_mutex_lock(&virtual_mutex);
    assert(!ps5_image_totals(out) && out[0]==42);
    pthread_mutex_unlock(&virtual_mutex);
    busy=1;
    assert(!ps5_image_totals(out) && out[0]==42);
    busy=0;
    count=8193;
    assert(!ps5_image_totals(out) && out[0]==42);
    count=0;
    __atomic_store_n(&vm_stats[12],count,__ATOMIC_RELEASE);
    unsigned last=tries;
    assert(!ps5_image_totals(out) && tries==last && out[0]==42);
    assert(!pthread_mutex_destroy(&virtual_mutex));
    puts("Storage observer: ok");
}
