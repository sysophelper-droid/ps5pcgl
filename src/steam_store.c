/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Public Steam store client: search and short descriptions | Klient publicznego sklepu Steam: wyszukiwanie i krótkie opisy */
/* Public Steam store client (steam_store.h): search and short descriptions, no account, nothing logged. */
#include "steam_store.h"
#include "i18n.h"
#include "gog_json.h"
#include "html_text.h"
#include "game_id.h"
#include "memory_budget.h"
#include "steam_transport.h"
#include <stdio.h>
#include <string.h>

/* ---------------- UTF-8 ---------------- */
static size_t utf8_len(const unsigned char *s,size_t left){
    unsigned char c=s[0];size_t n=c<0x80?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:(c&0xf8)==0xf0?4:0;
    if(!n||n>left)return 0;for(size_t i=1;i<n;++i)if((s[i]&0xc0)!=0x80)return 0;
    if(n==2&&c<0xc2)return 0;if(n==3&&c==0xe0&&s[1]<0xa0)return 0;if(n==3&&c==0xed&&s[1]>=0xa0)return 0;
    if(n==4&&(c>0xf4||(c==0xf0&&s[1]<0x90)||(c==0xf4&&s[1]>=0x90)))return 0;return n;}
static uint32_t utf8_code(const unsigned char *s,size_t n){
    return n==1?s[0]:n==2?(uint32_t)(s[0]&0x1f)<<6|(s[1]&0x3f):n==3?(uint32_t)(s[0]&0x0f)<<12|(uint32_t)(s[1]&0x3f)<<6|(s[2]&0x3f):
           (uint32_t)(s[0]&0x07)<<18|(uint32_t)(s[1]&0x3f)<<12|(uint32_t)(s[2]&0x3f)<<6|(s[3]&0x3f);}
static size_t utf8_put(uint32_t c,char *o){
    if(c<0x80){o[0]=(char)c;return 1;}if(c<0x800){o[0]=(char)(0xc0|c>>6);o[1]=(char)(0x80|(c&0x3f));return 2;}
    if(c<0x10000){o[0]=(char)(0xe0|c>>12);o[1]=(char)(0x80|((c>>6)&0x3f));o[2]=(char)(0x80|(c&0x3f));return 3;}
    o[0]=(char)(0xf0|c>>18);o[1]=(char)(0x80|((c>>12)&0x3f));o[2]=(char)(0x80|((c>>6)&0x3f));o[3]=(char)(0x80|(c&0x3f));return 4;}
/* Name of a result: control bytes -> space, invalid UTF-8 -> '?', trimmed, cut on a character boundary. */
static void clean_name(const char *in,char *out,size_t cap){
    const unsigned char *s=(const unsigned char *)in;size_t left=strlen(in),at=0,o=0;out[0]=0;
    while(at<left){size_t n=utf8_len(s+at,left-at);char one;const char *p;size_t len;
        if(!n){one='?';p=&one;len=1;n=1;}else if(n==1&&(s[at]<0x20||s[at]==0x7f)){one=' ';p=&one;len=1;}else{p=(const char *)s+at;len=n;}
        if(o+len>=cap)break;memcpy(out+o,p,len);o+=len;at+=n;}
    out[o]=0;size_t b=0;while(out[b]==' ')++b;if(b){memmove(out,out+b,o-b+1);o-=b;}while(o&&out[o-1]==' ')out[--o]=0;}

/* ---------------- text ---------------- */
static int lower(int c){return c>='A'&&c<='Z'?c+32:c;}
static int ieq(const char *a,const char *b,size_t n){for(size_t i=0;i<n;++i)if(lower((unsigned char)a[i])!=lower((unsigned char)b[i]))return 0;return 1;}
/* Entity at s (after '&', up to ';' within 10 bytes): code point, 0 unknown. *used = bytes after '&' incl. ';'. */
static uint32_t entity(const char *s,size_t left,size_t *used){
    size_t n=0;while(n<left&&n<10&&s[n]!=';')++n;if(n>=left||s[n]!=';'||!n)return 0;*used=n+1;
    static const struct {const char *name;uint32_t code;} known[]={{"amp",'&'},{"lt",'<'},{"gt",'>'},{"quot",'"'},{"apos",'\''},{"nbsp",' '},
        {"ndash",0x2013},{"mdash",0x2014},{"hellip",0x2026},{"trade",0x2122},{"reg",0xae},{"copy",0xa9},{"rsquo",0x2019},{"lsquo",0x2018},
        {"rdquo",0x201d},{"ldquo",0x201c}};
    if(s[0]=='#'){uint32_t v=0;size_t i=1;int hex=i<n&&(s[i]=='x'||s[i]=='X');if(hex)++i;if(i>=n)return 0;
        for(;i<n;++i){int c=(unsigned char)s[i],d=c>='0'&&c<='9'?c-'0':hex&&lower(c)>='a'&&lower(c)<='f'?lower(c)-'a'+10:-1;if(d<0)return 0;v=v*(hex?16u:10u)+(uint32_t)d;if(v>0x10ffff)return 0;}
        if(v<0x20&&v!='\t'&&v!='\n'&&v!='\r')return 0;if(v>=0xd800&&v<=0xdfff)return 0;return v==0x7f?0:v;}
    for(size_t i=0;i<sizeof(known)/sizeof(known[0]);++i)if(strlen(known[i].name)==n&&ieq(s,known[i].name,n))return known[i].code;
    return 0;}
static int space_code(uint32_t c){return c==' '||c=='\t'||c=='\n'||c=='\r'||c==0xa0;}
void steam_store_text_clean(const char *html,char *out,size_t cap){
    if(!out||!cap)return;out[0]=0;if(!html||cap<2)return;
    const char *s=html;size_t left=strlen(html),at=0,o=0;int pending_space=0,truncated=0;
    while(at<left&&!truncated){
        char piece[4];size_t len=0;uint32_t code=0;unsigned char c=(unsigned char)s[at];
        if(c=='<'){const char *end=memchr(s+at,'>',left-at);if(!end){at=left;break;}
            pending_space=1;at=(size_t)(end-s)+1;continue;}
        if(c=='&'){size_t used=0;code=entity(s+at+1,left-at-1,&used);if(code){at+=1+used;}else{code='&';++at;}}
        else{size_t n=utf8_len((const unsigned char *)s+at,left-at);if(!n){code='?';++at;}else{code=utf8_code((const unsigned char *)s+at,n);at+=n;}}
        if(space_code(code)){pending_space=1;continue;}
        if(code<0x20||code==0x7f||(code>=0x80&&code<0xa0))continue;
        len=utf8_put(code,piece);
        size_t need=len+(pending_space&&o?1:0);
        if(o+need>=cap){truncated=1;break;}
        if(pending_space&&o)out[o++]=' ';pending_space=0;memcpy(out+o,piece,len);o+=len;}
    if(truncated||at<left){ /* "…" in the space that is left, on a character boundary */
        int more=0;for(size_t i=at;i<left&&!more;++i)more=!(s[i]==' '||s[i]=='\t'||s[i]=='\n'||s[i]=='\r');
        if(truncated||more){while(o&&o+3>=cap){--o;while(o&&((unsigned char)out[o]&0xc0)==0x80)--o;}
            while(o&&out[o-1]==' ')--o;if(o+3<cap){memcpy(out+o,"\xe2\x80\xa6",3);o+=3;}}}
    out[o]=0;
}
void steam_store_normalize(const char *name,char *out,size_t cap){
    if(!out||!cap)return;out[0]=0;if(!name)return;
    const unsigned char *s=(const unsigned char *)name;size_t left=strlen(name),at=0,o=0;
    while(at<left){size_t n=utf8_len(s+at,left-at);if(!n){++at;continue;}
        if(n==1){int c=lower(s[at]);if(((c>='a'&&c<='z')||(c>='0'&&c<='9'))&&o+1<cap)out[o++]=(char)c;at+=1;continue;}
        uint32_t code=utf8_code(s+at,n);
        int drop=(code>=0xa0&&code<=0xbf)||(code>=0x2000&&code<=0x206f)||(code>=0x2100&&code<=0x214f)||code==0xd7||code==0xf7;
        if(!drop&&o+n<cap){memcpy(out+o,s+at,n);o+=n;}at+=n;}
    out[o]=0;
}
int steam_store_match(const char *query,const SteamStoreResult *r,unsigned count){
    char q[STEAM_STORE_NAME_MAX*2],k[STEAM_STORE_NAME_MAX*2];steam_store_normalize(query,q,sizeof(q));if(!q[0]||!r)return -1;
    int found=-1;for(unsigned i=0;i<count;++i){steam_store_normalize(r[i].name,k,sizeof(k));if(!strcmp(q,k)){if(found>=0)return -1;found=(int)i;}}
    return found;
}
void steam_store_term_from_folder(const char *folder,char *out,size_t cap){
    if(!out||!cap)return;out[0]=0;if(!folder)return;
    size_t limit=cap<STEAM_STORE_TERM_MAX+1?cap:STEAM_STORE_TERM_MAX+1,o=0;int depth=0;char close=0;
    char *tmp=out;
    for(const char *p=folder;*p;++p){char c=*p;
        if(!depth&&(c=='['||c=='('||c=='{')){depth=1;close=c=='['?']':c=='('?')':'}';continue;}
        if(depth){if(c==close)depth=0;continue;}
        if(c=='_'||c=='.')c=' ';
        if(c==' '&&(!o||tmp[o-1]==' '))continue;
        if(o+1>=limit)break;tmp[o++]=c;}
    while(o&&tmp[o-1]==' ')--o;
    while(o&&((unsigned char)tmp[o-1]&0xc0)==0x80){size_t b=o-1;while(b&&((unsigned char)tmp[b]&0xc0)==0x80)--b;
        if(utf8_len((const unsigned char *)tmp+b,o-b)==o-b)break;o=b;}
    tmp[o]=0;
    char clean[STEAM_STORE_TERM_MAX+1];clean_name(tmp,clean,sizeof(clean)<cap?sizeof(clean):cap);memcpy(out,clean,strlen(clean)+1);
}
int steam_store_urlencode(const char *in,char *out,size_t cap){
    static const char hex[]="0123456789ABCDEF";size_t o=0;if(!in||!out||!cap)return -1;
    for(const unsigned char *p=(const unsigned char *)in;*p;++p){unsigned char c=*p;
        int keep=(c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~';
        if(keep){if(o+1>=cap){out[0]=0;return -1;}out[o++]=(char)c;}
        else{if(o+3>=cap){out[0]=0;return -1;}out[o++]='%';out[o++]=hex[c>>4];out[o++]=hex[c&15];}}
    out[o]=0;return 0;
}

/* ---------------- JSON ---------------- */
static const cJSON *item(const cJSON *o,const char *k){return cJSON_GetObjectItemCaseSensitive(o,k);}
static cJSON *parse(const char *json,size_t size,size_t limit,int *rc){
    *rc=STEAM_IO_PROTOCOL;if(!json||!size||size>limit)return NULL;int alloc=0;cJSON *j=gog_json_parse(json,size,&alloc);
    if(!j&&alloc)*rc=STEAM_IO_LIMIT;return j;}
int steam_store_parse_search(const char *json,size_t size,SteamStoreResult *out,unsigned capacity,unsigned *count){
    if(count)*count=0;if(!count||(capacity&&!out))return STEAM_IO_PROTOCOL;
    int rc;cJSON *root=parse(json,size,STEAM_STORE_SEARCH_LIMIT,&rc);if(!root)return rc;
    const cJSON *items=item(root,"items");
    if(!cJSON_IsObject(root)||!cJSON_IsArray(items)){cJSON_Delete(root);return STEAM_IO_PROTOCOL;}
    unsigned n=0,cap=capacity<STEAM_STORE_RESULTS_MAX?capacity:STEAM_STORE_RESULTS_MAX;const cJSON *e;
    cJSON_ArrayForEach(e,items){if(n>=cap)break;
        const cJSON *type=item(e,"type"),*name=item(e,"name"),*id=item(e,"id");
        if(!cJSON_IsObject(e)||!cJSON_IsString(type)||strcmp(type->valuestring,"app")||!cJSON_IsString(name)||!cJSON_IsNumber(id))continue;
        double d=id->valuedouble;if(!(d>=1&&d<=(double)GAME_ID_LOCAL_MAX)||(double)(uint32_t)d!=d)continue;
        uint32_t appid=(uint32_t)d;int dup=0;for(unsigned i=0;i<n;++i)dup|=out[i].appid==appid;if(dup)continue;
        SteamStoreResult r;memset(&r,0,sizeof(r));r.appid=appid;clean_name(name->valuestring,r.name,sizeof(r.name));if(!r.name[0])continue;
        out[n++]=r;}
    *count=n;cJSON_Delete(root);return 0;
}
int steam_store_parse_descriptions(const char *json,size_t size,uint32_t appid,char *out,size_t capacity,char *full,size_t full_capacity){
    if(out&&capacity)out[0]=0;if(full&&full_capacity)full[0]=0;if(!out||capacity<2||(full&&full_capacity<2)||!game_id_steam_appid(appid))return STEAM_IO_PROTOCOL;
    int rc;cJSON *root=parse(json,size,STEAM_STORE_DETAILS_LIMIT,&rc);if(!root)return rc;
    char key[16];snprintf(key,sizeof(key),"%u",(unsigned)appid);const cJSON *app=item(root,key);
    if(!cJSON_IsObject(root)||!cJSON_IsObject(app)){cJSON_Delete(root);return STEAM_IO_PROTOCOL;}
    rc=STEAM_IO_NOT_FOUND;const cJSON *data=item(app,"data"),*text=data?item(data,"short_description"):NULL;
    if(cJSON_IsTrue(item(app,"success"))&&cJSON_IsObject(data)){
        if(cJSON_IsString(text)){steam_store_text_clean(text->valuestring,out,capacity);if(out[0])rc=0;}
        /* The full text: about_the_game ("Informacje o grze"), else detailed_description (may carry banners only). */
        static const char *const keys[]={"about_the_game","detailed_description"};
        for(unsigned i=0;full&&i<2&&!full[0];++i){const cJSON *f=item(data,keys[i]);
            if(cJSON_IsString(f))(void)html_text_convert(f->valuestring,strlen(f->valuestring),full,full_capacity,HTML_TEXT_MULTILINE,NULL);}
        if(full&&full[0])rc=0;}
    cJSON_Delete(root);return rc;
}
int steam_store_parse_details(const char *json,size_t size,uint32_t appid,char *out,size_t capacity){
    return steam_store_parse_descriptions(json,size,appid,out,capacity,NULL,0);
}

int steam_store_parse_name(const char *json,size_t size,uint32_t appid,char *out,size_t capacity){
    if(out&&capacity)out[0]=0;if(!out||capacity<2||!game_id_steam_appid(appid))return STEAM_IO_PROTOCOL;
    int rc;cJSON *root=parse(json,size,STEAM_STORE_DETAILS_LIMIT,&rc);if(!root)return rc;
    char key[16];snprintf(key,sizeof(key),"%u",(unsigned)appid);const cJSON *app=item(root,key);
    if(!cJSON_IsObject(root)||!cJSON_IsObject(app)){cJSON_Delete(root);return STEAM_IO_PROTOCOL;}
    rc=STEAM_IO_NOT_FOUND;const cJSON *data=item(app,"data"),*name=data?item(data,"name"):NULL;
    if(cJSON_IsTrue(item(app,"success"))&&cJSON_IsObject(data)&&cJSON_IsString(name)){clean_name(name->valuestring,out,capacity);if(out[0])rc=0;}
    cJSON_Delete(root);return rc;
}

/* ---------------- transport ---------------- */
static int get(const char *path,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size){
    atomic_int local;atomic_init(&local,0);int status=0;*body=NULL;*size=0;unsigned char *data=NULL;size_t used=0;
    int rc=steam_http_get_headers(STEAM_STORE_HOST,path,"application/json",NULL,limit,cancel?cancel:&local,&data,&used,&status);
    if(!rc&&status!=200)rc=status==429||status>=500?STEAM_IO_ERROR:STEAM_IO_PROTOCOL;
    if(rc){memory_free(data);return rc;}*body=data;*size=used;return 0;
}
int steam_store_search(const char *term,SteamStoreResult *out,unsigned capacity,unsigned *count,atomic_int *cancel){
    if(count)*count=0;if(!term||!count||(capacity&&!out))return STEAM_IO_PROTOCOL;
    char trimmed[STEAM_STORE_TERM_MAX+1];size_t a=0,n=strlen(term);while(a<n&&term[a]==' ')++a;while(n>a&&term[n-1]==' ')--n;
    if(n==a||n-a>STEAM_STORE_TERM_MAX)return STEAM_IO_PROTOCOL;
    memcpy(trimmed,term+a,n-a);trimmed[n-a]=0;
    for(size_t i=0;trimmed[i];){size_t k=utf8_len((const unsigned char *)trimmed+i,strlen(trimmed+i));if(!k||(k==1&&(unsigned char)trimmed[i]<0x20))return STEAM_IO_PROTOCOL;i+=k;}
    char encoded[3*STEAM_STORE_TERM_MAX+1],path[3*STEAM_STORE_TERM_MAX+64];
    if(steam_store_urlencode(trimmed,encoded,sizeof(encoded)))return STEAM_IO_PROTOCOL;
    snprintf(path,sizeof(path),"/api/storesearch/?term=%s&l=english&cc=US",encoded);
    unsigned char *body=NULL;size_t size=0;int rc=get(path,STEAM_STORE_SEARCH_LIMIT,cancel,&body,&size);
    if(!rc)rc=steam_store_parse_search((const char *)body,size,out,capacity,count);
    memory_free(body);return rc;
}
int steam_store_descriptions(uint32_t appid,int lang,char *out,size_t capacity,char *full,size_t full_capacity,atomic_int *cancel){
    if(out&&capacity)out[0]=0;if(full&&full_capacity)full[0]=0;
    if(!out||capacity<2||(full&&full_capacity<2)||!game_id_steam_appid(appid))return STEAM_IO_PROTOCOL;
    static const char *const languages[]={"polish","english"};int rc=STEAM_IO_NOT_FOUND;
    for(unsigned i=lang==I18N_LANG_PL?0u:1u;i<2&&rc==STEAM_IO_NOT_FOUND;++i){   /* the app language first, English as the fallback */
        char path[96];snprintf(path,sizeof(path),"/api/appdetails?appids=%u&filters=basic&l=%s",(unsigned)appid,languages[i]);
        unsigned char *body=NULL;size_t size=0;rc=get(path,STEAM_STORE_DETAILS_LIMIT,cancel,&body,&size);
        if(!rc)rc=steam_store_parse_descriptions((const char *)body,size,appid,out,capacity,full,full_capacity);
        memory_free(body);}
    if(rc){out[0]=0;if(full)full[0]=0;}return rc;
}
int steam_store_description(uint32_t appid,char *out,size_t capacity,atomic_int *cancel){return steam_store_descriptions(appid,I18N_LANG_PL,out,capacity,NULL,0,cancel);}
int steam_store_app_name(uint32_t appid,char *out,size_t capacity,atomic_int *cancel){
    if(out&&capacity)out[0]=0;if(!out||capacity<2||!game_id_steam_appid(appid))return STEAM_IO_PROTOCOL;
    char path[96];snprintf(path,sizeof(path),"/api/appdetails?appids=%u&filters=basic&l=english",(unsigned)appid);
    unsigned char *body=NULL;size_t size=0;int rc=get(path,STEAM_STORE_DETAILS_LIMIT,cancel,&body,&size);
    if(!rc)rc=steam_store_parse_name((const char *)body,size,appid,out,capacity);
    memory_free(body);if(rc)out[0]=0;return rc;
}
