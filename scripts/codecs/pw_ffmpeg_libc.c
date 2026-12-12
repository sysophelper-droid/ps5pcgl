/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* libc functions FFmpeg (linked into winedmo.prx) names but the payload SDK's
 * system libraries lack: the console's libc has gmtime and localtime but not
 * their reentrant forms (FFmpeg's av_parse_time, ff_dict_set_timestamp and its
 * log line prefix use them), so each is made under one lock, as prospero-win's
 * wine/ps5/pw_gnutls_libc.c makes gmtime_r for GnuTLS. */
#include <pthread.h>
#include <time.h>

static pthread_mutex_t pw_ffmpeg_time_lock = PTHREAD_MUTEX_INITIALIZER;

static struct tm *pw_ffmpeg_copy_tm(struct tm *(*convert)(const time_t *), const time_t *clock, struct tm *result)
{
    struct tm *shared;
    pthread_mutex_lock(&pw_ffmpeg_time_lock);
    if ((shared = convert(clock))) *result = *shared;
    pthread_mutex_unlock(&pw_ffmpeg_time_lock);
    return shared ? result : NULL;
}

struct tm *gmtime_r(const time_t *clock, struct tm *result) { return pw_ffmpeg_copy_tm(gmtime, clock, result); }
struct tm *localtime_r(const time_t *clock, struct tm *result) { return pw_ffmpeg_copy_tm(localtime, clock, result); }
