/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Mbed TLS platform hooks: UTC time and entropy | Haki platformy Mbed TLS: czas UTC i entropia */
#include <mbedtls/platform_time.h>
#include <mbedtls/entropy.h>
#include <time.h>
#include <stdint.h>
#include <string.h>
#include "net_platform.h"
/* UTC conversion without relying on an unavailable native gmtime_r import.
 * Bounded, proleptic Gregorian years 1970..9999; invalid clocks fail closed. */
struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *value,struct tm *out)
{
    if(!value || !out || *value<0) return NULL;
    int64_t seconds=(int64_t)*value,days=seconds/86400;
    if(days>2932896) return NULL;
    memset(out,0,sizeof(*out));out->tm_sec=(int)(seconds%60);
    out->tm_min=(int)(seconds/60%60);out->tm_hour=(int)(seconds/3600%24);
    out->tm_wday=(int)((days+4)%7);
    int year=1970;
    for(;;++year) {int leap=year%4==0 && (year%100!=0 || year%400==0);int n=365+leap;if(days<n) break;days-=n;}
    out->tm_year=year-1900;out->tm_yday=(int)days;
    const int month_days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    int month=0;
    while(month<11) {int n=month_days[month]+(month==1 && year%4==0 && (year%100!=0 || year%400==0));if(days<n) break;days-=n;++month;}
    out->tm_mon=month;out->tm_mday=(int)days+1;return out;
}

int mbedtls_hardware_poll(void *context,unsigned char *output,size_t length,size_t *written)
{
    (void)context;*written=0;
    if(np_random(output,length)) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    *written=length;return 0;
}
