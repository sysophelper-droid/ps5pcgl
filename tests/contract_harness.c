#include "contract.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void hex(const char *s)
{for(const unsigned char *p=(const unsigned char *)s;*p;++p) printf("%02x",*p);}
int main(int argc,char **argv)
{
    char *data=malloc(CONTRACT_MAX_BODY_BYTES+1);if(!data) return 2;
    size_t size=fread(data,1,CONTRACT_MAX_BODY_BYTES+1,stdin);
    ContractMessage out,before;memset(&out,0xa5,sizeof(out));before=out;
    int rc=contract_decode(data,size,argc>1 ? argv[1] : NULL,&out);free(data);
    if(rc) {if(memcmp(&out,&before,sizeof(out))) return 3;printf("{\"rc\":%d}\n",rc);return 0;}
    printf("{\"rc\":0,\"kind\":%d,\"fixture\":%d,\"steam_id\":\"%s\",\"count\":%u,\"total\":%u,\"snapshot\":\"%s\",\"cursor\":\"%s\",\"auth_state\":%d,\"attempt\":\"%s\",\"poll_ms\":%u,\"retry_ms\":%u,\"error\":\"%s\",\"games\":[",
           out.kind,out.is_fixture,out.steam_id,out.game_count,out.total_count,out.snapshot_id,out.next_cursor,
           out.auth_state,out.attempt_id,out.poll_after_ms,out.retry_after_ms,out.error_code);
    for(unsigned i=0;i<out.game_count;++i) {
        ContractGame *g=&out.games[i];if(i) putchar(',');
        printf("{\"appid\":%u,\"has_playtime\":%d,\"minutes\":%u,\"has_last\":%d,\"last\":%llu,\"app_type\":%d,\"entitlement\":%d,\"name_hex\":\"",
               g->appid,g->has_playtime,g->playtime_minutes,g->has_last_played,(unsigned long long)g->last_played_at,g->app_type,g->entitlement);
        hex(g->name);printf("\",\"cover\":\"%s\"}",g->cover_key);
    }
    printf("],\"appids\":[");
    for(unsigned i=0;i<out.license_count;++i)printf("%s%u",i?",":"",(out.kind==CONTRACT_CATALOG_PAGE||out.kind==CONTRACT_PLAYTIME_PAGE)?out.apps[i].appid:out.appids[i]);
    printf("],\"apps\":[");
    if(out.kind==CONTRACT_CATALOG_PAGE||out.kind==CONTRACT_PLAYTIME_PAGE)for(unsigned i=0;i<out.license_count;++i){
        ContractApp *a=&out.apps[i];printf("%s{\"appid\":%u,\"app_type\":%d,\"name_hex\":\"",i?",":"",a->appid,a->app_type);hex(a->name);
        printf("\",\"source_type\":\"%s\",\"has_playtime\":%d,\"minutes\":%u}",a->source_type,a->has_playtime,a->playtime_minutes);
    }
    puts("]}");return 0;
}
