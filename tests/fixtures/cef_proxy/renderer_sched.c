/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise PS5's inverted priority scale without changing the host's scheduler. */
#include <assert.h>
#include <pthread.h>
#include <sched.h>

static int mode, priority, reads, writes, read_error, write_error, stale;

static int query(pthread_t thread, int *policy, struct sched_param *param)
{
    (void)thread;
    reads++;
    if (read_error) return read_error;
    *policy = mode;
    param->sched_priority = priority;
    return 0;
}

static int change(pthread_t thread, int policy, const struct sched_param *param)
{
    (void)thread;
    writes++;
    assert(policy == SCHED_RR && param->sched_priority >= priority);
    if (write_error) return write_error;
    if (!stale) {
        priority = param->sched_priority;
        mode = policy;
    }
    return 0;
}

#define pthread_getschedparam query
#define pthread_setschedparam change
#include "native/child/pw_renderer_sched.h"

int main(void)
{
    pthread_t self = pthread_self();
    mode = SCHED_FIFO;
    priority = 700;
    assert(!pw_renderer_schedule(self, 0) && !reads && !writes);
    assert(pw_renderer_schedule(self, 740) == (PW_RR_OK | PW_RR_FIFO));
    assert(priority == 740 && reads == 2 && writes == 1);
    assert(pw_renderer_schedule(self, 740) == PW_RR_OK && writes == 1);
    priority = 765;
    mode = SCHED_FIFO;
    assert(pw_renderer_schedule(self, 740) == (PW_RR_FIFO | PW_RR_OK) && priority == 765);
    mode = SCHED_OTHER;
    assert(pw_renderer_schedule(self, 740) == PW_RR_OTHER && writes == 2);
    mode = SCHED_FIFO;
    read_error = 1;
    assert(pw_renderer_schedule(self, 740) == PW_RR_ERROR && writes == 2);
    read_error = 0;
    write_error = 1;
    assert(pw_renderer_schedule(self, 740) == (PW_RR_FIFO | PW_RR_ERROR));
    write_error = 0;
    stale = 1;
    assert(pw_renderer_schedule(self, 740) == (PW_RR_FIFO | PW_RR_ERROR));
    return 0;
}
