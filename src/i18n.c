/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(i18n): Interface texts: built-in tables, active language, named parameters, plurals | Teksty interfejsu: tabele wbudowane, aktywny język, parametry nazwane, liczba mnoga */
/* Interface texts: built-in tables, active language, named parameters, plural forms (docs/I18N.md). Pure: no IO, no
 * allocation, no clocks. State is the UI thread's; i18n_builtin_* and the pure helpers touch only constant data. */
#include "i18n.h"
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#ifdef I18N_BUILTIN_HEADER
#include I18N_BUILTIN_HEADER
#else
#include "i18n_builtin.h"
#endif

#define B(c) (1u << (c))
#define RETIRED_MAX 4u
static const I18nTable *const BUILTIN[]={&i18n_table_pl,&i18n_table_en
#ifdef I18N_PSEUDO
    ,&i18n_table_pseudo
#endif
};
static const char *const BUILTIN_CODE[]={"pl","en","xx-long"};
#define BUILTIN_COUNT (sizeof(BUILTIN)/sizeof(BUILTIN[0]))
static int active=I18N_LANG_PL;          /* built-in table in use while !use_external */
static I18nCatalog *external, *retired[RETIRED_MAX];
static int use_external;
static unsigned generation;
static char preference[I18N_CODE_BYTES]=I18N_PREF_AUTO;
static int system_lang=-1;
static I18nStats stats;
static atomic_int builtin_now;          /* i18n_builtin_language(): written by the UI thread, read by any */
/* i18n_language_copy(): the active code for worker threads, a sequence lock over two words (UI thread writes). */
static atomic_uint code_seq;
static _Atomic unsigned long long code_word[2];
static const char *active_code(void);
static void builtin_update(void){
    atomic_store(&builtin_now,use_external&&external?I18N_LANG_EN:active);
    unsigned char b[16]={0};const char *c=active_code();size_t n=strnlen(c,sizeof(b)-1);memcpy(b,c,n);
    unsigned long long w[2]={0,0};for(unsigned i=0;i<16;++i)w[i/8]|=(unsigned long long)b[i]<<(8*(i%8));
    atomic_fetch_add(&code_seq,1u);atomic_store(&code_word[0],w[0]);atomic_store(&code_word[1],w[1]);atomic_fetch_add(&code_seq,1u);
}

/* ---- tables ---- */
/* Text of form cat (I18N_OTHER for a single text) of key in t; NULL when absent or empty. A missing plural form
 * falls back to 'other', then 'many', then the last form present. */
static const char *table_form(const I18nTable *t,unsigned key,int cat)
{
    if(!t||key>=t->count||key>=I18N_KEY_COUNT)return NULL;
    uint32_t at=t->at[key];unsigned mask=t->mask[key];
    if(!at||at>=t->pool_size)return NULL;
    const char *p=t->pool+at,*end=t->pool+t->pool_size;
    if(mask){
        if(cat<0||cat>=I18N_FORMS||!(mask&B(cat)))cat=mask&B(I18N_OTHER)?I18N_OTHER:mask&B(I18N_MANY)?I18N_MANY:-1;
        if(cat<0)for(int i=0;i<I18N_FORMS;++i)if(mask&B(i))cat=i;
        for(int i=0;i<cat;++i)if(mask&B(i)){size_t n=strnlen(p,(size_t)(end-p));if(p+n>=end)return NULL;p+=n+1;}
    }
    size_t n=strnlen(p,(size_t)(end-p));
    return n&&p+n<end?p:NULL;
}
/* Lookup order: the language, English, Polish (duplicates skipped). Protected keys never come from a file. */
static unsigned chain_of(const I18nTable *first,unsigned key,const I18nTable *out[3])
{
    unsigned n=0;
    const I18nKeyInfo *k=key<I18N_KEY_COUNT?&i18n_key_table[key]:NULL;
    if(first&&!(k&&(k->flags&I18N_KEY_PROTECTED)&&first!=&i18n_table_pl&&first!=&i18n_table_en))out[n++]=first;
    if(first!=&i18n_table_en)out[n++]=&i18n_table_en;
    if(first!=&i18n_table_pl)out[n++]=&i18n_table_pl;
    return n;
}
static const I18nTable *active_table(void){return use_external&&external?&external->table:BUILTIN[active];}
/* Text of key in the chain; for a plural key the form for n (has_n) else 'other'. *rank: position used. */
static const char *lookup(const I18nTable *first,unsigned key,int has_n,uint64_t n,unsigned *rank)
{
    const I18nTable *chain[3];unsigned count=chain_of(first,key,chain);
    for(unsigned i=0;i<count;++i){
        const char *s=table_form(chain[i],key,has_n?i18n_plural_select(chain[i]->rule,n):I18N_OTHER);
        if(s){if(rank)*rank=i;return s;}
    }
    return NULL;
}
static void count_rank(const I18nTable *first,unsigned key,unsigned rank)
{
    if(!rank)return;
    const I18nTable *chain[3];unsigned count=chain_of(first,key,chain);
    if(rank<count&&chain[rank]==&i18n_table_pl)++stats.fallback_pl;else ++stats.fallback_en;
}

/* ---- formatting ---- */
typedef struct { char *out; size_t cap, used; int cut; } Out;
static void put(Out *o,const char *s,size_t n)
{
    if(o->cut)return;
    size_t room=o->cap-1-o->used;
    if(n>room){n=room;o->cut=1;}
    memcpy(o->out+o->used,s,n);o->used+=n;
}
/* After a cut: drop an incomplete UTF-8 sequence at the end. */
static void utf8_trim(Out *o)
{
    size_t i=o->used,lead=i;
    while(lead>0&&((unsigned char)o->out[lead-1]&0xc0u)==0x80u)--lead;
    if(!lead)return;
    unsigned char c=(unsigned char)o->out[lead-1];size_t want=c<0x80u?1:c>=0xf0u?4:c>=0xe0u?3:c>=0xc0u?2:1;
    if(i-(lead-1)<want)o->used=lead-1;
}
static int declared(const I18nKeyInfo *k,const char *name,size_t len)
{
    for(const char *p=k->params;p&&*p;){
        const char *e=strchr(p,',');size_t n=e?(size_t)(e-p):strlen(p);
        if(n==len&&!memcmp(p,name,len))return 1;
        if(!e)break;p=e+1;
    }
    return 0;
}
static int format_with(const I18nTable *first,char *out,size_t cap,unsigned key,const I18nArg *args,unsigned n,int ui)
{
    if(!out||!cap){errno=EINVAL;return -1;}
    out[0]=0;
    if(key>=I18N_KEY_COUNT||(n&&!args)||n>32u){if(ui)++stats.bad_key;errno=EINVAL;return -1;}
    const I18nKeyInfo *k=&i18n_key_table[key];
    int has_n=0;uint64_t count=0;
    for(unsigned i=0;i<n;++i){
        if(!args[i].name){errno=EINVAL;return -1;}
        if(!strcmp(args[i].name,"count")&&!has_n){
            has_n=1;count=args[i].kind==I18N_ARG_KIND_UINT?args[i].u:args[i].kind==I18N_ARG_KIND_INT?(args[i].i<0?(uint64_t)0-(uint64_t)args[i].i:(uint64_t)args[i].i):0u;
        }
    }
    unsigned rank=0;
    const char *t=lookup(first,key,has_n&&(k->flags&I18N_KEY_PLURAL),count,&rank);
    if(!t){errno=EINVAL;return -1;}
    if(ui)count_rank(first,key,rank);
    Out o={out,cap,0,0};
    for(const char *p=t;*p&&!o.cut;){
        const char *brace=strchr(p,'{');
        if(!brace){put(&o,p,strlen(p));break;}
        put(&o,p,(size_t)(brace-p));
        size_t len=0;
        while(len<=I18N_PARAM_NAME&&((brace[1+len]>='a'&&brace[1+len]<='z')||brace[1+len]=='_'))++len;
        const I18nArg *a=NULL;
        if(len&&len<=I18N_PARAM_NAME&&brace[1+len]=='}'&&declared(k,brace+1,len))
            for(unsigned i=0;i<n&&!a;++i)if(strlen(args[i].name)==len&&!memcmp(args[i].name,brace+1,len))a=&args[i];
        if(!a){put(&o,brace,1);p=brace+1;continue;}
        char number[24];
        if(a->kind==I18N_ARG_KIND_INT){int w=snprintf(number,sizeof(number),"%lld",(long long)a->i);put(&o,number,(size_t)w);}
        else if(a->kind==I18N_ARG_KIND_UINT){int w=snprintf(number,sizeof(number),"%llu",(unsigned long long)a->u);put(&o,number,(size_t)w);}
        else if(a->s)put(&o,a->s,strlen(a->s));
        p=brace+2+len;
    }
    if(o.cut){utf8_trim(&o);if(ui)++stats.truncated;}
    out[o.used]=0;
    return (int)o.used;
}

/* ---- UI thread ---- */
const char *i18n_text(unsigned key)
{
    if(key>=I18N_KEY_COUNT){++stats.bad_key;return "";}
    unsigned rank=0;const char *s=lookup(active_table(),key,0,0,&rank);
    count_rank(active_table(),key,rank);
    return s?s:"";
}
const char *i18n_plural(unsigned key,uint64_t n)
{
    if(key>=I18N_KEY_COUNT){++stats.bad_key;return "";}
    unsigned rank=0;const char *s=lookup(active_table(),key,1,n,&rank);
    count_rank(active_table(),key,rank);
    return s?s:"";
}
int i18n_format(char *out,size_t cap,unsigned key,const I18nArg *args,unsigned n){return format_with(active_table(),out,cap,key,args,n,1);}
int i18n_count(char *out,size_t cap,unsigned key,uint64_t n){I18nArg a=I18N_ARG_UINT("count",n);return i18n_format(out,cap,key,&a,1);}
int i18n_plural_category(uint64_t n){return i18n_plural_select(active_table()->rule,n);}
int i18n_set_language(const char *code)
{
    if(!code){errno=EINVAL;return -1;}
    int lang=-1,ext=0;
    for(unsigned i=0;i<BUILTIN_COUNT;++i)if(!strcmp(code,BUILTIN_CODE[i]))lang=(int)i;
    if(lang<0&&external&&!strcmp(code,external->code)){ext=1;lang=active;}
    if(lang<0){errno=ENOENT;return -1;}
    if(lang!=active||ext!=use_external){active=lang;use_external=ext;++generation;++stats.changes;}
    builtin_update();return 0;
}
static const char *active_code(void){return use_external&&external?external->code:BUILTIN_CODE[active];}
const char *i18n_language(void){return active_code();}
void i18n_language_copy(char out[I18N_CODE_BYTES])
{
    unsigned long long w[2];unsigned s1,s2,tries=0;
    do{s1=atomic_load(&code_seq);w[0]=atomic_load(&code_word[0]);w[1]=atomic_load(&code_word[1]);s2=atomic_load(&code_seq);}
    while((s1!=s2||(s1&1u))&&++tries<1000u);
    for(unsigned i=0;i<I18N_CODE_BYTES&&i<16;++i)out[i]=(char)(w[i/8]>>(8*(i%8)));
    out[I18N_CODE_BYTES-1]=0;
    if(!out[0]||s1!=s2||(s1&1u)) memcpy(out,"pl",3);   /* before any language was set (as i18n_language), or still changing */
}
/* POSIX locale of a language code (PEERS A21: LC_ALL of a game, Wine's Windows locale): a region of the code wins
 * ("pt-BR" -> pt_BR, "zh-Hant" -> zh_TW), else the language's usual one; English (en_US) for an unknown code. */
int i18n_posix_locale(const char *code,char *out,size_t capacity)
{
    static const char *const map[][2]={{"pl","pl_PL"},{"en","en_US"},{"de","de_DE"},{"fr","fr_FR"},{"es","es_ES"},{"it","it_IT"},
        {"pt","pt_PT"},{"ru","ru_RU"},{"uk","uk_UA"},{"cs","cs_CZ"},{"sk","sk_SK"},{"nl","nl_NL"},{"sv","sv_SE"},{"da","da_DK"},
        {"fi","fi_FI"},{"nb","nb_NO"},{"no","nb_NO"},{"nn","nn_NO"},{"tr","tr_TR"},{"hu","hu_HU"},{"ro","ro_RO"},{"bg","bg_BG"},
        {"el","el_GR"},{"ja","ja_JP"},{"ko","ko_KR"},{"zh","zh_CN"},{"th","th_TH"},{"vi","vi_VN"},{"id","id_ID"},{"ar","ar_SA"},
        {"he","he_IL"},{"lt","lt_LT"},{"lv","lv_LV"},{"et","et_EE"},{"hr","hr_HR"},{"sl","sl_SI"},{"sr","sr_RS"},{"ca","ca_ES"},
        {"eu","eu_ES"},{"gl","gl_ES"},{"be","be_BY"},{"kk","kk_KZ"},{"ms","ms_MY"},{"hi","hi_IN"},{"fa","fa_IR"},{"is","is_IS"}};
    char lang[4],region[3];size_t n=0;
    if(!out||capacity<sizeof("en_US.UTF-8")) return -1;
    while(code&&n<3&&code[n]>='a'&&code[n]<='z'){lang[n]=code[n];++n;}
    lang[n]=0;region[0]=0;
    int known=n>=2&&(!code[n]||code[n]=='-');
    if(known&&code[n]=='-'){
        const char *s=code+n+1;
        if(strlen(s)==2&&s[0]>='A'&&s[0]<='Z'&&s[1]>='A'&&s[1]<='Z'){region[0]=s[0];region[1]=s[1];region[2]=0;}
        else if(!strcmp(s,"Hant"))memcpy(region,"TW",3);
        else if(!strcmp(s,"Hans"))memcpy(region,"CN",3);
        else if(!strcmp(s,"419"))memcpy(region,"MX",3);
    }
    const char *base=NULL;
    for(size_t i=0;known&&i<sizeof(map)/sizeof(map[0]);++i) if(!strcmp(map[i][0],lang)) base=map[i][1];
    if(base&&region[0]) snprintf(out,capacity,"%s_%s.UTF-8",lang,region);
    else if(base) snprintf(out,capacity,"%s.UTF-8",base);
    else{snprintf(out,capacity,"en_US.UTF-8");return 0;}
    return 1;
}
unsigned i18n_generation(void){return generation;}
int i18n_set_preference(const char *pref)
{
    if(!pref||!i18n_code_valid(pref)){errno=EINVAL;return -1;}
    snprintf(preference,sizeof(preference),"%s",pref);
    (void)i18n_set_language(i18n_resolve(pref,system_lang));
    return 0;
}
const char *i18n_preference(void){return preference;}
unsigned i18n_choice_count(void){return 3u;}
const char *i18n_choice(unsigned i){static const char *const C[]={I18N_PREF_AUTO,"pl","en"};return i<3u?C[i]:"";}
const char *i18n_language_name(const char *code)
{
    if(!code)return "";
    if(external&&!strcmp(code,external->code)&&external->name[0])return external->name;
    char name[I18N_CODE_BYTES+16];
    if(snprintf(name,sizeof(name),"lang.name.%s",code)>=(int)sizeof(name))return code;
    unsigned key=i18n_key_find(name);
    return key<I18N_KEY_COUNT?i18n_text(key):code;
}
void i18n_set_system(int sce_lang){system_lang=sce_lang;}
int i18n_system(void){return system_lang;}
void i18n_use_catalog(I18nCatalog *catalog)
{
    if(catalog==external)return;
    if(external){
        if(retired[RETIRED_MAX-1]&&retired[RETIRED_MAX-1]->release)retired[RETIRED_MAX-1]->release(retired[RETIRED_MAX-1]);
        memmove(retired+1,retired,sizeof(retired[0])*(RETIRED_MAX-1));retired[0]=external;
    }
    external=catalog;use_external=catalog!=NULL;++generation;++stats.changes;builtin_update();
}
void i18n_frame_end(void)
{
    for(unsigned i=0;i<RETIRED_MAX;++i)if(retired[i]){if(retired[i]->release)retired[i]->release(retired[i]);retired[i]=NULL;}
}
void i18n_stats(I18nStats *out){if(out)*out=stats;}
void i18n_reset_for_test(void)
{
    i18n_use_catalog(NULL);i18n_frame_end();
    active=I18N_LANG_PL;use_external=0;generation=0;system_lang=-1;builtin_update();
    snprintf(preference,sizeof(preference),"%s",I18N_PREF_AUTO);memset(&stats,0,sizeof(stats));
}

/* ---- any thread ---- */
static const char *const SCE_CODES[]={"ja","en-US","fr","es","de","it","nl","pt-PT","ru","ko","zh-TW","zh-CN","fi","sv","da",
    "no","pl","pt-BR","en-GB","tr","es-419","ar","fr-CA","cs","hu","el","ro","th","vi","id","uk"};
const char *i18n_system_code(int sce){return sce>=0&&(size_t)sce<sizeof(SCE_CODES)/sizeof(SCE_CODES[0])?SCE_CODES[sce]:"en";}
/* Code of an available language equal to code or to its primary subtag; NULL none. Only the UI thread sees an
 * external catalogue (i18n_resolve from another thread considers the built-in languages). */
static const char *available(const char *code)
{
    for(unsigned i=0;i<BUILTIN_COUNT;++i)if(!strcmp(code,BUILTIN_CODE[i]))return BUILTIN_CODE[i];
    if(external&&!strcmp(code,external->code))return external->code;
    const char *dash=strchr(code,'-');size_t n=dash?(size_t)(dash-code):strlen(code);
    for(unsigned i=0;i<2u;++i)if(strlen(BUILTIN_CODE[i])==n&&!memcmp(code,BUILTIN_CODE[i],n))return BUILTIN_CODE[i];
    if(external&&strlen(external->code)==n&&!memcmp(code,external->code,n))return external->code;
    return NULL;
}
const char *i18n_resolve(const char *pref,int sce)
{
    if(!pref||!i18n_code_valid(pref))return "en";
    const char *code=strcmp(pref,I18N_PREF_AUTO)?pref:i18n_system_code(sce),*found=available(code);
    return found?found:"en";
}
int i18n_code_valid(const char *c)
{
    if(!c)return 0;
    if(!strcmp(c,I18N_PREF_AUTO))return 1;
    size_t i=0;while(c[i]>='a'&&c[i]<='z')++i;
    if(i<2||i>3)return 0;
    if(!c[i])return 1;
    if(c[i]=='-'){
        if(!strcmp(c+i,"-long")&&i==2&&!memcmp(c,"xx",2))return 1;   /* pseudo-language of the tests */
        size_t j=0;const char *s=c+i+1;
        while((s[j]>='a'&&s[j]<='z')||(s[j]>='A'&&s[j]<='Z')||(s[j]>='0'&&s[j]<='9'))++j;
        return j>=2&&j<=8&&!s[j];
    }
    return 0;
}
int i18n_pref_parse(const char *data,size_t n,char out[I18N_CODE_BYTES])
{
    if(!data||!out)return -1;
    out[0]=0;
    while(n&&(data[n-1]=='\n'||data[n-1]=='\r'||data[n-1]==' '||data[n-1]=='\t'))--n;
    if(!n||n>=I18N_CODE_BYTES||memchr(data,0,n))return -1;
    char v[I18N_CODE_BYTES];memcpy(v,data,n);v[n]=0;
    if(!i18n_code_valid(v))return -1;
    memcpy(out,v,n+1);
    return 0;
}
size_t i18n_pref_encode(const char *pref,char out[I18N_CODE_BYTES+1])
{
    if(!out)return 0;
    out[0]=0;
    if(!pref||!i18n_code_valid(pref))return 0;
    int n=snprintf(out,I18N_CODE_BYTES+1,"%s\n",pref);
    return n>0&&(size_t)n<=I18N_CODE_BYTES?(size_t)n:(out[0]=0,0);
}
int i18n_builtin_language(void){return atomic_load(&builtin_now);}
const char *i18n_builtin_text(int lang,unsigned key)
{
    if(lang<0||(unsigned)lang>=BUILTIN_COUNT||key>=I18N_KEY_COUNT)return "";
    const char *s=lookup(BUILTIN[lang],key,0,0,NULL);return s?s:"";
}
int i18n_builtin_format(int lang,char *out,size_t cap,unsigned key,const I18nArg *args,unsigned n)
{
    if(lang<0||(unsigned)lang>=BUILTIN_COUNT){if(out&&cap)out[0]=0;errno=EINVAL;return -1;}
    return format_with(BUILTIN[lang],out,cap,key,args,n,0);
}
const I18nKeyInfo *i18n_key_info(unsigned key){return key<I18N_KEY_COUNT?&i18n_key_table[key]:NULL;}
unsigned i18n_key_find(const char *name)
{
    if(!name)return I18N_KEY_COUNT;
    unsigned lo=0,hi=I18N_KEY_COUNT;   /* keys are generated in name order */
    while(lo<hi){unsigned mid=(lo+hi)/2u;int c=strcmp(name,i18n_key_table[mid].name);if(!c)return mid;if(c<0)hi=mid;else lo=mid+1u;}
    return I18N_KEY_COUNT;
}

/* ---- formats (UI thread; design section 2.8): numbers, sizes, play time, durations ----
 * Keys by name (fmt.*): this unit is also built against the test fixtures' catalogues, where they are absent (out = ""). */
static int fmt_text(char *out,size_t cap,const char *name,const I18nArg *args,unsigned n){return i18n_format(out,cap,i18n_key_find(name),args,n);}
int i18n_number(uint64_t n,char *out,size_t cap)
{
    if(!out||!cap){errno=EINVAL;return -1;}
    if(n<1000u){int w=snprintf(out,cap,"%llu",(unsigned long long)n);return w<0?-1:(size_t)w<cap?w:(int)cap-1;}
    char high[24],low[8];
    snprintf(high,sizeof(high),"%llu",(unsigned long long)(n/1000u));snprintf(low,sizeof(low),"%03u",(unsigned)(n%1000u));
    const I18nArg a[]={I18N_ARG_STR("high",high),I18N_ARG_STR("low",low)};
    return fmt_text(out,cap,"fmt.number.thousands",a,2);
}
int i18n_bytes(uint64_t bytes,char *out,size_t cap)
{
    static const char *const units[]={"B","KB","MB","GB","TB"};
    if(!out||!cap){errno=EINVAL;return -1;}
    unsigned unit=0;uint64_t scale=1;
    while(unit<4&&bytes>=scale*1024u){scale*=1024u;++unit;}
    char whole[24],tenth[4];
    if(!unit){snprintf(whole,sizeof(whole),"%llu",(unsigned long long)bytes);const I18nArg a[]={I18N_ARG_STR("value",whole),I18N_ARG_STR("unit",units[0])};return fmt_text(out,cap,"fmt.bytes.whole",a,2);}
    uint64_t tenths=(bytes*10u+scale/2u)/scale;   /* rounded, as ui_format_bytes always did */
    if(bytes>UINT64_MAX/10u)tenths=bytes/scale*10u;
    if(tenths>=1000u){snprintf(whole,sizeof(whole),"%llu",(unsigned long long)((tenths+5u)/10u));const I18nArg a[]={I18N_ARG_STR("value",whole),I18N_ARG_STR("unit",units[unit])};return fmt_text(out,cap,"fmt.bytes.whole",a,2);}
    snprintf(whole,sizeof(whole),"%llu",(unsigned long long)(tenths/10u));snprintf(tenth,sizeof(tenth),"%u",(unsigned)(tenths%10u));
    const I18nArg a[]={I18N_ARG_STR("whole",whole),I18N_ARG_STR("tenth",tenth),I18N_ARG_STR("unit",units[unit])};
    return fmt_text(out,cap,"fmt.bytes.decimal",a,3);
}
/* "12 h 05 min" / "45 min" (minutes of the hour always two digits). */
static int hours_minutes(uint32_t hours,uint32_t minutes,char *out,size_t cap)
{
    char m[16];
    if(!hours){const I18nArg a[]={I18N_ARG_UINT("minutes",minutes)};return fmt_text(out,cap,"fmt.time.minutes",a,1);}
    snprintf(m,sizeof(m),"%02u",(unsigned)minutes);
    const I18nArg a[]={I18N_ARG_UINT("hours",hours),I18N_ARG_STR("minutes",m)};
    return fmt_text(out,cap,"fmt.time.hours",a,2);
}
int i18n_playtime(int known,uint32_t minutes,char *out,size_t cap)
{
    if(!out||!cap){errno=EINVAL;return -1;}
    if(!known)return fmt_text(out,cap,"fmt.playtime.unknown",NULL,0);
    return minutes<60u?hours_minutes(0,minutes,out,cap):hours_minutes(minutes/60u,minutes%60u,out,cap);
}
int i18n_duration(uint32_t seconds,char *out,size_t cap)
{
    if(!out||!cap){errno=EINVAL;return -1;}
    if(seconds==UINT32_MAX)return fmt_text(out,cap,"fmt.duration.unknown",NULL,0);
    if(seconds<60u){const I18nArg a[]={I18N_ARG_UINT("seconds",seconds)};return fmt_text(out,cap,"fmt.time.seconds",a,1);}
    if(seconds<3600u)return hours_minutes(0,(seconds+30u)/60u,out,cap);
    return hours_minutes(seconds/3600u,seconds%3600u/60u,out,cap);
}
