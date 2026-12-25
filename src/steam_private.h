/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_PRIVATE_H
#define PS5PCGL_STEAM_PRIVATE_H
#include <string.h>
#include <strings.h>
/* Windows names are case insensitive. Check every component, including an
 * explicit remote Cloud rule or a direct FTP path that skipped listing. */
static inline int steam_private_component(const char *s,size_t n)
{
    static const char *const names[]={"steam-online","ps5pcgl","steam_settings","online.account","online-launch.txt",
        "loginusers.vdf","local.vdf","steam_appid.txt",".ps5pcgl-online-appid",".ps5pcgl-workshop"};
    if(!n)return 0;
    for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);++i)
        if(n==strlen(names[i])&&!strncasecmp(s,names[i],n))return 1;
    if(*s=='.'){++s;--n;}
    return (n>=14&&!strncasecmp(s,"online-session",14))||(n>=16&&!strncasecmp(s,"steam-host.ready",16))||
           (n>=13&&!strncasecmp(s,"online-launch",13))||(n>=14&&!strncasecmp(s,"online.account",14));
}
#endif
