/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): UTC date formatting for the game details screen | Formatowanie daty UTC dla ekranu szczegółów gry */
#include "game_details.h"
#include <stdio.h>
static int leap(unsigned year){return year%4==0&&(year%100!=0||year%400==0);}
int game_details_date(uint64_t seconds,char output[32])
{
    if(!output||seconds>253402300799ULL)return -1;
    unsigned days=(unsigned)(seconds/86400),year=1970,month=1;
    while(days>=365u+(unsigned)leap(year)){days-=365u+(unsigned)leap(year);++year;}
    const unsigned months[]={31,28,31,30,31,30,31,31,30,31,30,31};
    while(days>=months[month-1]+(unsigned)(month==2&&leap(year))){days-=months[month-1]+(unsigned)(month==2&&leap(year));++month;}
    (void)snprintf(output,32,"%04u-%02u-%02u %02u:%02u UTC",year,month,days+1,(unsigned)(seconds%86400/3600),(unsigned)(seconds%3600/60));
    return 0;
}
