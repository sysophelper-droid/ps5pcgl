/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Decoder of API contract 1 JSON messages with strict lexical checks | Dekoder wiadomości JSON kontraktu API 1 ze ścisłą kontrolą leksykalną */
#include "contract.h"
#include "../third_party/cjson/cJSON.h"
#include <stdlib.h>
#include <string.h>

static const char *app_types[]={CONTRACT_APP_TYPES};
static const char *entitlements[]={CONTRACT_ENTITLEMENTS};
static const char *auth_states[]={CONTRACT_AUTH_STATES};
static const char *error_codes[]={CONTRACT_ERROR_CODES};
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
static const cJSON *field(const cJSON *o,const char *key) {return cJSON_GetObjectItemCaseSensitive(o,key);}
static int null(const cJSON *v) {return cJSON_IsNull(v);}
static int number(const cJSON *v,uint64_t min,uint64_t max)
{
    if(!cJSON_IsNumber(v) || !(v->valuedouble>=(double)min && v->valuedouble<=(double)max)) return 0;
    return v->valuedouble==(double)(uint64_t)v->valuedouble;
}
static int string(const cJSON *v,size_t min,size_t max)
{return cJSON_IsString(v) && strlen(v->valuestring)>=min && strlen(v->valuestring)<=max;}
static int hexid(const cJSON *v)
{
    if(!string(v,32,32)) return 0;
    return strspn(v->valuestring,"0123456789abcdef")==32;
}
static int steamid(const cJSON *v)
{
    if(!string(v,1,20) || v->valuestring[0]=='0') return 0;
    size_t n=strlen(v->valuestring);
    return strspn(v->valuestring,"0123456789")==n && (n<20 || strcmp(v->valuestring,"18446744073709551615")<=0);
}
static int one_of(const cJSON *v,const char *const *values,size_t count)
{
    if(!cJSON_IsString(v)) return -1;
    for(size_t i=0;i<count;++i) if(!strcmp(v->valuestring,values[i])) return (int)i;
    return -1;
}
static int object(const cJSON *v,const char *const *keys,size_t count)
{
    if(!cJSON_IsObject(v) || (size_t)cJSON_GetArraySize(v)!=count) return 0;
    for(size_t i=0;i<count;++i) if(!field(v,keys[i])) return 0;
    return 1;
}
static int controls(const char *s)
{
    for(const unsigned char *p=(const unsigned char *)s;*p;++p) if(*p<32 || *p==127) return 0;
    return 1;
}
static int tree(const cJSON *v,unsigned depth,unsigned *nodes)
{
    if(depth>CONTRACT_MAX_DEPTH || ++*nodes>4096) return 0;
    if(v->string && !controls(v->string)) return 0;
    if(cJSON_IsString(v) && !controls(v->valuestring)) return 0;
    if(cJSON_IsObject(v) && cJSON_GetArraySize(v)>16) return 0;
    for(const cJSON *a=v->child;a;a=a->next) {
        if(!tree(a,depth+1,nodes)) return 0;
        if(cJSON_IsObject(v)) for(const cJSON *b=a->next;b;b=b->next)
            if(!strcmp(a->string,b->string)) return 0;
    }
    return 1;
}
static int utf8(const unsigned char *s,size_t n)
{
    for(size_t i=0;i<n;) {
        unsigned c=s[i++],more=0,value=0,min=0;
        if(c<128) {if(!c) return 0;continue;}
        if(c>=0xc2 && c<=0xdf) {more=1;value=c&31;min=0x80;}
        else if(c>=0xe0 && c<=0xef) {more=2;value=c&15;min=0x800;}
        else if(c>=0xf0 && c<=0xf4) {more=3;value=c&7;min=0x10000;}
        else return 0;
        if(i+more>n) return 0;
        while(more--) {unsigned next=s[i++];if((next&0xc0)!=0x80) return 0;value=value*64+(next&63);}
        if(value<min || value>0x10ffff || (value>=0xd800 && value<=0xdfff)) return 0;
    }
    return 1;
}
/* cJSON accepts some non-JSON number spellings and cannot preserve embedded NUL.
 * Check those lexical cases before parsing. Strings/escapes are still parsed by cJSON. */
static int lexical(const char *s,size_t n)
{
    for(size_t i=0;i<n;++i) {
        if(s[i]=='"') {
            for(++i;i<n && s[i]!='"';++i) {
                if(s[i]=='\\') {
                    if(++i>=n) return 0;
                    if(s[i]=='u' && i+4<n && !memcmp(s+i+1,"0000",4)) return 0;
                }
            }
            if(i==n) return 0;
        } else if(s[i]=='-' || (s[i]>='0' && s[i]<='9')) {
            size_t j=i;
            if(s[j]=='-' && ++j==n) return 0;
            if(s[j]=='0') ++j;
            else {if(s[j]<'1' || s[j]>'9') return 0;while(j<n && s[j]>='0' && s[j]<='9') ++j;}
            if(j<n && s[j]=='.') {size_t start=++j;while(j<n && s[j]>='0' && s[j]<='9') ++j;if(j==start) return 0;}
            if(j<n && (s[j]=='e' || s[j]=='E')) {
                ++j;if(j<n && (s[j]=='+' || s[j]=='-')) ++j;
                size_t start=j;while(j<n && s[j]>='0' && s[j]<='9') ++j;if(j==start) return 0;
            }
            if(j<n && !strchr(" \r\n\t,]}",s[j])) return 0;
            i=j-1;
        }
    }
    return 1;
}
static void copy(char *to,const cJSON *v) {if(!null(v)) strcpy(to,v->valuestring);}
static int game(const cJSON *v,ContractGame *out)
{
    const char *keys[]={"appid","name","app_type","entitlement","cover_key","playtime_minutes","last_played_at"};
    if(!object(v,keys,COUNT(keys))) return 0;
    const cJSON *id=field(v,"appid"),*name=field(v,"name"),*cover=field(v,"cover_key");
    const cJSON *minutes=field(v,"playtime_minutes"),*last=field(v,"last_played_at");
    int type=one_of(field(v,"app_type"),app_types,COUNT(app_types));
    int license=one_of(field(v,"entitlement"),entitlements,COUNT(entitlements));
    if(!number(id,1,UINT32_MAX) || !string(name,1,CONTRACT_MAX_NAME_UTF8_BYTES) ||
       strspn(name->valuestring," ")==strlen(name->valuestring) || type<0 || license<0) return 0;
    if(!null(cover) && (!string(cover,1,128) || strspn(cover->valuestring,"abcdefghijklmnopqrstuvwxyz0123456789_-")!=strlen(cover->valuestring))) return 0;
    if(!null(minutes) && !number(minutes,0,UINT32_MAX)) return 0;
    if(!null(last) && !number(last,0,253402300799ULL)) return 0;
    out->appid=(uint32_t)id->valuedouble;copy(out->name,name);copy(out->cover_key,cover);
    out->app_type=type;out->entitlement=license;
    out->has_playtime=!null(minutes);if(out->has_playtime) out->playtime_minutes=(uint32_t)minutes->valuedouble;
    out->has_last_played=!null(last);if(out->has_last_played) out->last_played_at=(uint64_t)last->valuedouble;
    return 1;
}
static int library(const cJSON *v,ContractMessage *out)
{
    const char *keys[]={"account_steam_id","snapshot_id","synchronized_at","total_count","games","next_cursor"};
    if(!object(v,keys,COUNT(keys))) return 0;
    const cJSON *id=field(v,"account_steam_id"),*snapshot=field(v,"snapshot_id"),*sync=field(v,"synchronized_at");
    const cJSON *total=field(v,"total_count"),*games=field(v,"games"),*next=field(v,"next_cursor");
    if(!steamid(id) || !hexid(snapshot) || !number(sync,0,253402300799ULL) || !number(total,0,CONTRACT_MAX_LIBRARY_GAMES) ||
       !cJSON_IsArray(games) || (!null(next) && !hexid(next))) return 0;
    unsigned count=(unsigned)cJSON_GetArraySize(games);
    if(count>CONTRACT_MAX_PAGE_GAMES || count>total->valuedouble || (!null(next) && (!count || count>=total->valuedouble))) return 0;
    unsigned i=0;
    for(const cJSON *item=games->child;item;item=item->next,++i)
        if(!game(item,&out->games[i]) || (i && out->games[i-1].appid>=out->games[i].appid)) return 0;
    copy(out->steam_id,id);copy(out->snapshot_id,snapshot);copy(out->next_cursor,next);
    out->game_count=count;out->total_count=(uint32_t)total->valuedouble;out->synchronized_at=(uint64_t)sync->valuedouble;
    return 1;
}
static int licenses(const cJSON *v,ContractMessage *out)
{
    const char *keys[]={"account_steam_id","snapshot_id","synchronized_at","total_count","package_count","offset","appids","next_cursor"};
    if(!object(v,keys,COUNT(keys))) return 0;
    const cJSON *id=field(v,"account_steam_id"),*snapshot=field(v,"snapshot_id"),*sync=field(v,"synchronized_at");
    const cJSON *total=field(v,"total_count"),*packages=field(v,"package_count"),*offset=field(v,"offset"),*ids=field(v,"appids"),*next=field(v,"next_cursor");
    if(!steamid(id)||!hexid(snapshot)||!number(sync,0,253402300799ULL)||!number(total,0,CONTRACT_MAX_LIBRARY_GAMES)||
       !number(packages,0,20000)||!number(offset,0,CONTRACT_MAX_LIBRARY_GAMES)||!cJSON_IsArray(ids)||(!null(next)&&!hexid(next)))return 0;
    unsigned count=(unsigned)cJSON_GetArraySize(ids),start=(unsigned)offset->valuedouble,n=(unsigned)total->valuedouble;
    if(count>CONTRACT_MAX_PAGE_GAMES||start+count>n||(n&&!count)||(!n&&start)||(!null(next))!=(start+count<n))return 0;
    unsigned i=0;
    for(const cJSON *item=ids->child;item;item=item->next,++i) {
        if(!number(item,1,4294967295ULL))return 0;out->appids[i]=(uint32_t)item->valuedouble;
        if(i&&out->appids[i]<=out->appids[i-1])return 0;
    }
    copy(out->steam_id,id);copy(out->snapshot_id,snapshot);copy(out->next_cursor,next);
    out->synchronized_at=(uint64_t)sync->valuedouble;out->total_count=n;out->package_count=(uint32_t)packages->valuedouble;
    out->offset=start;out->license_count=count;return 1;
}
static int catalog(const cJSON *v,ContractMessage *out,int with_time)
{
    const char *keys[]={"account_steam_id","snapshot_id","synchronized_at","total_count","package_count","offset","apps","next_cursor","counts","missing_names","playtime_status","playtime_counts","playtime_synced_at"};
    if(!object(v,keys,with_time?13:10))return 0;
    const cJSON *id=field(v,"account_steam_id"),*snapshot=field(v,"snapshot_id"),*sync=field(v,"synchronized_at");
    const cJSON *total=field(v,"total_count"),*packages=field(v,"package_count"),*offset=field(v,"offset");
    const cJSON *apps=field(v,"apps"),*next=field(v,"next_cursor"),*counts=field(v,"counts"),*missing=field(v,"missing_names");
    if(!steamid(id)||!hexid(snapshot)||!number(sync,0,253402300799ULL)||!number(total,0,CONTRACT_MAX_LIBRARY_GAMES)||
       !number(packages,0,20000)||!number(offset,0,CONTRACT_MAX_LIBRARY_GAMES)||!cJSON_IsArray(apps)||
       (!null(next)&&!hexid(next))||!cJSON_IsArray(counts)||cJSON_GetArraySize(counts)!=6||!number(missing,0,total->valuedouble))return 0;
    uint32_t n=(uint32_t)total->valuedouble,start=(uint32_t)offset->valuedouble,count=(uint32_t)cJSON_GetArraySize(apps);
    if(count>32||start+count>n||(n&&!count)||(!n&&start)||(!null(next))!=(start+count<n))return 0;
    uint32_t sum=0,local[6]={0},absent=0;unsigned i=0;
    for(const cJSON *x=counts->child;x;x=x->next,++i){if(!number(x,0,20000))return 0;out->counts[i]=(uint32_t)x->valuedouble;sum+=out->counts[i];}
    if(sum!=n)return 0;
    const char *types[]={"game","dlc","tool","demo","other","unknown"};i=0;
    for(const cJSON *x=apps->child;x;x=x->next,++i) {
        const char *fields[]={"appid","name","app_type","source_type","playtime_minutes"};if(!object(x,fields,with_time?5:4))return 0;
        const cJSON *appid=field(x,"appid"),*name=field(x,"name"),*raw=field(x,"source_type");
        int type=one_of(field(x,"app_type"),types,6);if(!number(appid,1,UINT32_MAX)||type<0)return 0;
        if(!null(name)&&(!string(name,1,256)||strspn(name->valuestring," ")==strlen(name->valuestring)))return 0;
        if(!null(raw)&&(!string(raw,1,48)||strspn(raw->valuestring,"abcdefghijklmnopqrstuvwxyz0123456789_")!=strlen(raw->valuestring)))return 0;
        ContractApp *app=&out->apps[i];app->appid=(uint32_t)appid->valuedouble;app->app_type=type;copy(app->name,name);copy(app->source_type,raw);
        if(i&&out->apps[i-1].appid>=app->appid)return 0;
        local[type]++;absent+=null(name);
        if(with_time){const cJSON *minutes=field(x,"playtime_minutes");if(!null(minutes)&&!number(minutes,0,UINT32_MAX))return 0;
            app->has_playtime=!null(minutes);if(app->has_playtime)app->playtime_minutes=(uint32_t)minutes->valuedouble;}
    }
    for(i=0;i<6;++i)if(local[i]>out->counts[i])return 0;
    if(absent>missing->valuedouble)return 0;
    if(with_time) {
        const char *states[]={"ready","unavailable"};int state=one_of(field(v,"playtime_status"),states,2);
        const cJSON *tc=field(v,"playtime_counts"),*ts=field(v,"playtime_synced_at");
        if(state<0||!cJSON_IsArray(tc)||cJSON_GetArraySize(tc)!=3||(state==0?!number(ts,0,253402300799ULL):!null(ts)))return 0;
        i=0;for(const cJSON *x=tc->child;x;x=x->next,++i){if(!number(x,0,20000))return 0;out->playtime_counts[i]=(uint32_t)x->valuedouble;}
        if(out->playtime_counts[0]+out->playtime_counts[2]!=n||out->playtime_counts[1]>out->playtime_counts[0]||(state==1&&out->playtime_counts[0]))return 0;
        uint32_t known=0,zero=0;
        for(i=0;i<count;++i){known+=out->apps[i].has_playtime;zero+=out->apps[i].has_playtime&&!out->apps[i].playtime_minutes;}
        if(known>out->playtime_counts[0]||zero>out->playtime_counts[1]||count-known>out->playtime_counts[2])return 0;
        out->playtime_ready=state==0;if(state==0)out->playtime_sync=(uint64_t)ts->valuedouble;
    }
    copy(out->steam_id,id);copy(out->snapshot_id,snapshot);copy(out->next_cursor,next);
    out->synchronized_at=(uint64_t)sync->valuedouble;out->total_count=n;out->package_count=(uint32_t)packages->valuedouble;
    out->offset=start;out->license_count=count;out->missing_names=(uint32_t)missing->valuedouble;return 1;
}
static int auth(const cJSON *v,ContractMessage *out)
{
    const char *keys[]={"state","attempt_id","steam_id","challenge_uri","expires_at","poll_after_ms"};
    if(!object(v,keys,COUNT(keys))) return 0;
    const cJSON *state=field(v,"state"),*attempt=field(v,"attempt_id"),*id=field(v,"steam_id");
    const cJSON *uri=field(v,"challenge_uri"),*expires=field(v,"expires_at"),*poll=field(v,"poll_after_ms");
    int index=one_of(state,auth_states,COUNT(auth_states));if(index<0) return 0;
    const char *s=state->valuestring;
    int waiting=!strcmp(s,"waiting_for_confirmation"),connecting=!strcmp(s,"connecting"),reconnecting=!strcmp(s,"reconnecting");
    int has_attempt=waiting || connecting || !strcmp(s,"denied") || !strcmp(s,"cancelled") || !strcmp(s,"expired") || !strcmp(s,"failed");
    int identified=reconnecting || !strcmp(s,"authenticated"),polling=waiting || connecting || reconnecting;
    if(has_attempt ? !hexid(attempt) : !null(attempt)) return 0;
    if(identified ? !steamid(id) : !null(id)) return 0;
    if(waiting ? (!string(uri,1,CONTRACT_MAX_CHALLENGE_UTF8_BYTES) || strncmp(uri->valuestring,"https://",8) || !number(expires,0,253402300799ULL)) : (!null(uri) || !null(expires))) return 0;
    if(polling ? !number(poll,CONTRACT_MIN_POLL_MS,CONTRACT_MAX_POLL_MS) : !null(poll)) return 0;
    out->auth_state=index;copy(out->attempt_id,attempt);copy(out->steam_id,id);copy(out->challenge_uri,uri);
    if(waiting) out->expires_at=(uint64_t)expires->valuedouble;
    if(polling) out->poll_after_ms=(uint32_t)poll->valuedouble;
    return 1;
}
static int error(const cJSON *v,ContractMessage *out)
{
    const char *keys[]={"code","retry_after_ms"};if(!object(v,keys,COUNT(keys))) return 0;
    const cJSON *code=field(v,"code"),*retry=field(v,"retry_after_ms");
    if(one_of(code,error_codes,COUNT(error_codes))<0) return 0;
    int needs=!strcmp(code->valuestring,"RATE_LIMITED") || !strcmp(code->valuestring,"STEAM_UNAVAILABLE");
    if(needs ? !number(retry,CONTRACT_MIN_POLL_MS,CONTRACT_MAX_RETRY_MS) : !null(retry)) return 0;
    copy(out->error_code,code);if(needs) out->retry_after_ms=(uint32_t)retry->valuedouble;return 1;
}
int contract_decode(const char *json,size_t length,const char *request_id,ContractMessage *out)
{
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    /* Optional native imports can remain empty in a homebrew title. */
    double (*volatile convert)(const char *,char **)=strtod;
    if(!convert) return CONTRACT_INVALID;
#endif
    if(!json || !out || !length || length>CONTRACT_MAX_BODY_BYTES ||
       (length>=3 && !memcmp(json,"\xef\xbb\xbf",3)) || !utf8((const unsigned char *)json,length) || !lexical(json,length)) return CONTRACT_INVALID;
    const char *end=NULL;
    cJSON *root=cJSON_ParseWithLengthOpts(json,length,&end,0);
    if(!root) return CONTRACT_INVALID;
    while(end<json+length && strchr(" \r\n\t",*end)) ++end;
    int result=CONTRACT_INVALID;unsigned nodes=0;
    const char *keys[]={"api_version","request_id","source","kind","data"};
    ContractMessage next;memset(&next,0,sizeof(next));
    if(end!=json+length || !tree(root,0,&nodes) || !object(root,keys,COUNT(keys))) goto done;
    if(!number(field(root,"api_version"),CONTRACT_API_VERSION,CONTRACT_API_VERSION)) {result=CONTRACT_VERSION;goto done;}
    const cJSON *id=field(root,"request_id"),*source=field(root,"source"),*kind=field(root,"kind");
    if(!hexid(id)) goto done;
    if(request_id && strcmp(id->valuestring,request_id)) {result=CONTRACT_REQUEST_ID;goto done;}
    if(!cJSON_IsString(source) || (strcmp(source->valuestring,"fixture") && strcmp(source->valuestring,"steam"))) goto done;
    next.is_fixture=!strcmp(source->valuestring,"fixture");copy(next.request_id,id);
    if(!cJSON_IsString(kind)) goto done;
    if(!strcmp(kind->valuestring,"library_page")) {next.kind=CONTRACT_LIBRARY_PAGE;if(!library(field(root,"data"),&next)) goto done;}
    else if(!strcmp(kind->valuestring,"licenses_page")) {next.kind=CONTRACT_LICENSES_PAGE;if(!licenses(field(root,"data"),&next)) goto done;}
    else if(!strcmp(kind->valuestring,"catalog_page")) {next.kind=CONTRACT_CATALOG_PAGE;if(!catalog(field(root,"data"),&next,0)) goto done;}
    else if(!strcmp(kind->valuestring,"playtime_page")) {next.kind=CONTRACT_PLAYTIME_PAGE;if(!catalog(field(root,"data"),&next,1)) goto done;}
    else if(!strcmp(kind->valuestring,"auth")) {next.kind=CONTRACT_AUTH;if(!auth(field(root,"data"),&next)) goto done;}
    else if(!strcmp(kind->valuestring,"error")) {next.kind=CONTRACT_ERROR;if(!error(field(root,"data"),&next)) goto done;}
    else goto done;
    *out=next;result=CONTRACT_OK;
done:
    cJSON_Delete(root);return result;
}
