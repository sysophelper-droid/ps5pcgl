/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "diagnostics.h"
#include <errno.h>
#include <stdlib.h>
#include <pthread.h>

static void *emit_worker(void *unused)
{
    (void)unused;
    for(int i=0;i<100;++i) diag_emit(DIAG_NET_TLS_SEED_START,0,0);
    return NULL;
}

int main(int argc, char **argv)
{
    const char *host = argc > 1 ? argv[1] : "";
    int port = argc > 2 ? atoi(argv[2]) : 9022;
    errno = EDOM;
    diag_init("abcdef123456", "v0.44", host, port);
    if (errno != EDOM)
        return 9;
    if(argc>3) {
        pthread_t threads[4];
        for(int i=0;i<4;++i) if(pthread_create(&threads[i],NULL,emit_worker,NULL)) return 12;
        for(int i=0;i<4;++i) if(pthread_join(threads[i],NULL)) return 13;
    }
    diag_emit(DIAG_SELFTEST_WARNING, 0, 0);
    diag_emit(DIAG_SELFTEST_ERROR, -1, EINVAL);
    if (errno != EDOM)
        return 10;
    diag_finish(0);
    return errno == EDOM ? 0 : 11;
}
