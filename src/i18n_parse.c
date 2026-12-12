/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(i18n): Parser of external .lang translation files (untrusted input) | Parser zewnętrznych plików tłumaczeń .lang (niezaufane wejście) */
/* Parser of .lang translation files (docs/I18N.md, design section 2.5): untrusted input (a file from USB), so every
 * limit is explicit, the whole file is rejected on any error (with its line), nothing is interpreted (no printf, no
 * expressions). Memory: memory_budget only - a temporary index and pool while parsing, then one block for the
 * catalogue (pool + offsets + masks); the counter returns to zero after i18n_catalog_free. Same rules as
 * scripts/i18n.py parse/compare (the tool checks the files of the package before they ship). */
#include "i18n_parse.h"
#include "memory_budget.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define B(c) (1u << (c))
typedef struct { const char *p; size_t n; } Span;
static Span trim(Span s){while(s.n&&(*s.p==' '||*s.p=='\t')){++s.p;--s.n;}while(s.n&&(s.p[s.n-1]==' '||s.p[s.n-1]=='\t'))--s.n;return s;}
static int span_is(Span s,const char *t){size_t n=strlen(t);return s.n==n&&!memcmp(s.p,t,n);}
/* Next code point of valid UTF-8 (no overlong forms, surrogates or > U+10FFFF); -1 invalid. */
static long utf8_at(const unsigned char *p,size_t n,size_t *len)
{
    if(!n)return -1;
    unsigned c=p[0];
    if(c<0x80u){*len=1;return (long)c;}
    size_t k=c>=0xc2u&&c<=0xdfu?2:c>=0xe0u&&c<=0xefu?3:c>=0xf0u&&c<=0xf4u?4:0;
    if(!k||n<k)return -1;
    unsigned long v=c&(k==2?0x1fu:k==3?0x0fu:0x07u);
    for(size_t i=1;i<k;++i){if((p[i]&0xc0u)!=0x80u)return -1;v=v<<6|(p[i]&0x3fu);}
    if((k==3&&v<0x800u)||(k==4&&(v<0x10000u||v>0x10ffffu))||(v>=0xd800u&&v<=0xdfffu))return -1;
    *len=k;return (long)v;
}
static int forbidden(long cp){return (cp<0x20&&cp!='\n')||(cp>=0x7f&&cp<0xa0)||(cp>=0x202a&&cp<=0x202e)||(cp>=0x2066&&cp<=0x2069);}
static int form_of(Span f){static const char *const N[I18N_FORMS]={"zero","one","two","few","many","other"};for(int i=0;i<I18N_FORMS;++i)if(span_is(f,N[i]))return i;return -1;}
static int declared(const I18nKeyInfo *k,const char *name,size_t len)
{
    for(const char *p=k->params;p&&*p;){const char *e=strchr(p,',');size_t n=e?(size_t)(e-p):strlen(p);if(n==len&&!memcmp(p,name,len))return 1;if(!e)break;p=e+1;}
    return 0;
}
static unsigned declared_count(const I18nKeyInfo *k){unsigned n=0;for(const char *p=k->params;p&&*p;++p)if(*p==',')++n;return k->params&&*k->params?n+1:0;}
static int contains(const char *s,size_t n,const char *t){size_t m=strlen(t);for(size_t i=0;i+m<=n;++i)if(!memcmp(s+i,t,m))return 1;return 0;}

typedef struct {
    I18nParseReport *r;
    uint32_t (*at)[I18N_FORMS];   /* temporary: offset+1 of each (key, form) in pool, 0 none */
    uint16_t *line;               /* first line of each key */
    uint8_t *skip;                /* key dropped (over budget) */
    char *pool;size_t used,cap;
    char code[I18N_CODE_BYTES],name[64];int rule,have_code,have_name,have_rule;
} Parse;
static int fail(Parse *s,int code,unsigned line){if(!s->r->code){s->r->code=code;s->r->line=line;}return -1;}
/* Escapes \n \\ \{ ; {name} parameters. out gets the text, *bad = an unescaped '{' not starting a parameter. */
static int unescape(Parse *s,Span v,unsigned line,const I18nKeyInfo *k,int form,char *out,size_t *outn)
{
    size_t o=0;unsigned seen=0;int count_seen=0;
    for(size_t i=0;i<v.n;){
        char c=v.p[i];
        if(c=='\\'){
            if(i+1>=v.n)return fail(s,I18N_E_SYNTAX,line);
            char e=v.p[i+1];
            if(e=='{'&&k){   /* a literal brace must not look like a declared parameter */
                size_t len=0;while(i+2+len<v.n&&((v.p[i+2+len]>='a'&&v.p[i+2+len]<='z')||v.p[i+2+len]=='_'))++len;
                if(len&&i+2+len<v.n&&v.p[i+2+len]=='}'&&declared(k,v.p+i+2,len))return fail(s,I18N_E_PARAM,line);
            }
            char put=e=='n'?'\n':e=='\\'?'\\':e=='{'?'{':0;
            if(!put)return fail(s,I18N_E_SYNTAX,line);
            if(o>=I18N_VALUE_LIMIT)return fail(s,I18N_E_LIMIT,line);
            out[o++]=put;i+=2;continue;
        }
        if(c=='{'){
            size_t len=0;while(i+1+len<v.n&&len<=I18N_PARAM_NAME&&((v.p[i+1+len]>='a'&&v.p[i+1+len]<='z')||v.p[i+1+len]=='_'))++len;
            if(!len||len>I18N_PARAM_NAME||i+1+len>=v.n||v.p[i+1+len]!='}')return fail(s,I18N_E_SYNTAX,line);
            if(k){
                if(!declared(k,v.p+i+1,len))return fail(s,I18N_E_PARAM,line);
                /* bit per declared parameter, by position in the list */
                unsigned at=0;const char *p=k->params;
                while(p&&*p){const char *e=strchr(p,',');size_t n=e?(size_t)(e-p):strlen(p);if(n==len&&!memcmp(p,v.p+i+1,len))break;++at;p=e?e+1:p+n;}
                if(at<32u)seen|=1u<<at;
                if(len==5&&!memcmp(v.p+i+1,"count",5))count_seen=1;
            }
            if(o+len+2>I18N_VALUE_LIMIT)return fail(s,I18N_E_LIMIT,line);
            memcpy(out+o,v.p+i,len+2);o+=len+2;i+=len+2;continue;
        }
        if(o>=I18N_VALUE_LIMIT)return fail(s,I18N_E_LIMIT,line);
        out[o++]=c;++i;
    }
    if(k){   /* the same set of parameters as the source; the 'one' form may leave out {count} */
        unsigned want=declared_count(k),all=want>=32u?0xffffffffu:(1u<<want)-1u;
        if(seen!=all){
            unsigned at=0,cbit=0;const char *p=k->params;
            while(p&&*p){const char *e=strchr(p,',');size_t n=e?(size_t)(e-p):strlen(p);if(n==5&&!memcmp(p,"count",5))cbit=1u<<at;++at;p=e?e+1:p+n;}
            if(!(form==I18N_ONE&&cbit&&!count_seen&&(seen|cbit)==all))return fail(s,I18N_E_PARAM,line);
        }
    }
    for(size_t i=0;i<o;){size_t len=1;long cp=utf8_at((const unsigned char *)out+i,o-i,&len);if(cp<0||forbidden(cp))return fail(s,I18N_E_UTF8,line);i+=len;}
    if(contains(out,o,"://")||contains(out,o,"www.")||memchr(out,'<',o))return fail(s,I18N_E_MARKUP,line);
    *outn=o;return 0;
}
static int header(Parse *s,Span name,Span value,unsigned line)
{
    if(span_is(name,"max")||span_is(name,"decimal")||span_is(name,"group")||span_is(name,"source")||span_is(name,"license")||
       span_is(name,"script")||span_is(name,"keyboard"))return 0;   /* budgets come from the source; the rest is E5/E6 */
    if(value.n>=sizeof(s->name))return fail(s,I18N_E_SYNTAX,line);
    char v[64];memcpy(v,value.p,value.n);v[value.n]=0;
    if(span_is(name,"code")){
        if(s->have_code||value.n>=I18N_CODE_BYTES||!i18n_code_valid(v)||!strcmp(v,I18N_PREF_AUTO))return fail(s,I18N_E_NAME,line);
        memcpy(s->code,v,value.n+1);s->have_code=1;return 0;
    }
    if(span_is(name,"name")){
        if(s->have_name||!value.n)return fail(s,I18N_E_SYNTAX,line);
        for(size_t i=0;i<value.n;){size_t len=1;long cp=utf8_at((const unsigned char *)v+i,value.n-i,&len);if(cp<0||forbidden(cp)||cp=='\n')return fail(s,I18N_E_UTF8,line);i+=len;}
        memcpy(s->name,v,value.n+1);s->have_name=1;return 0;
    }
    if(span_is(name,"plural")){
        int r=i18n_plural_rule(v);
        if(s->have_rule||r<0)return fail(s,I18N_E_PLURAL,line);
        s->rule=r;s->have_rule=1;return 0;
    }
    if(span_is(name,"format"))return span_is(value,"1")?0:fail(s,I18N_E_SYNTAX,line);
    return fail(s,I18N_E_SYNTAX,line);
}
static int entry(Parse *s,Span key,Span value,unsigned line,char *buffer)
{
    int form=-1;
    if(key.n&&key.p[key.n-1]==']'){
        const char *open=memchr(key.p,'[',key.n);
        if(!open)return fail(s,I18N_E_SYNTAX,line);
        form=form_of((Span){open+1,(size_t)(key.p+key.n-1-open-1)});
        if(form<0)return fail(s,I18N_E_PLURAL,line);
        key.n=(size_t)(open-key.p);
    }
    if(!key.n||key.n>=128)return fail(s,I18N_E_SYNTAX,line);
    int dot=0;
    for(size_t i=0;i<key.n;++i){char c=key.p[i];if(c=='.'){if(!i||i+1==key.n||key.p[i-1]=='.')return fail(s,I18N_E_SYNTAX,line);dot=1;}
        else if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'))return fail(s,I18N_E_SYNTAX,line);}
    if(!dot)return fail(s,I18N_E_SYNTAX,line);
    char name[128];memcpy(name,key.p,key.n);name[key.n]=0;
    unsigned id=i18n_key_find(name);
    const I18nKeyInfo *k=i18n_key_info(id);
    size_t n=0;
    if(k&&(k->flags&I18N_KEY_PROTECTED)){++s->r->protected_keys;return 0;}   /* never read: login steps, LAN page */
    if(unescape(s,value,line,k,form,buffer,&n))return -1;   /* unknown keys are still checked as text */
    if(!k){++s->r->unknown;return 0;}
    if(!n){++s->r->empty;return 0;}
    if(((k->flags&I18N_KEY_PLURAL)!=0)!=(form>=0))return fail(s,I18N_E_PLURAL,line);
    int slot=form>=0?form:I18N_OTHER;
    if(s->at[id][slot]||(form<0&&s->line[id]))return fail(s,I18N_E_DUP,line);
    if(!s->line[id])s->line[id]=(uint16_t)(line<65535u?line:65535u);
    if(k->max&&n>k->max){s->skip[id]=1;++s->r->over_budget;}
    if(s->used+n+1>s->cap)return fail(s,I18N_E_LIMIT,line);
    memcpy(s->pool+s->used,buffer,n);s->pool[s->used+n]=0;
    s->at[id][slot]=(uint32_t)s->used+1u;s->used+=n+1;
    return 0;
}
static void release(I18nCatalog *c){memory_free(c);}
I18nCatalog *i18n_catalog_parse(const char *data,size_t size,I18nParseReport *report)
{
    I18nParseReport local;if(!report)report=&local;
    memset(report,0,sizeof(*report));
    if(!data){report->code=I18N_E_IO;errno=EINVAL;return NULL;}
    if(size>I18N_FILE_LIMIT){report->code=I18N_E_SIZE;errno=EFBIG;return NULL;}
    if(size>=3&&!memcmp(data,"\xef\xbb\xbf",3)){data+=3;size-=3;}
    Parse s;memset(&s,0,sizeof(s));s.r=report;
    {   /* the whole file is UTF-8 */
        unsigned line=1;
        for(size_t i=0;i<size;){size_t len=1;long cp=utf8_at((const unsigned char *)data+i,size-i,&len);
            if(cp<0||cp==0){report->code=I18N_E_UTF8;report->line=line;errno=EILSEQ;return NULL;}
            if(cp=='\n')++line;i+=len;}
    }
    s.cap=size<I18N_CONTENT_LIMIT?size+1:I18N_CONTENT_LIMIT;
    s.at=memory_calloc(I18N_KEY_COUNT?I18N_KEY_COUNT:1,sizeof(*s.at));s.line=memory_calloc(I18N_KEY_COUNT?I18N_KEY_COUNT:1,sizeof(*s.line));
    s.skip=memory_calloc(I18N_KEY_COUNT?I18N_KEY_COUNT:1,1);s.pool=memory_alloc(s.cap);
    char *buffer=memory_alloc(I18N_VALUE_LIMIT+1);
    I18nCatalog *c=NULL;
    if(!s.at||!s.line||!s.skip||!s.pool||!buffer){report->code=I18N_E_LIMIT;errno=ENOMEM;goto done;}
    unsigned line=0,keys=0;
    for(size_t i=0;i<size;){
        ++line;
        const char *nl=memchr(data+i,'\n',size-i);size_t len=nl?(size_t)(nl-(data+i)):size-i;
        Span l={data+i,len};i+=len+(nl?1:0);
        if(l.n&&l.p[l.n-1]=='\r')--l.n;
        if(l.n>I18N_LINE_LIMIT){fail(&s,I18N_E_LIMIT,line);goto done;}
        l=trim(l);
        if(!l.n||l.p[0]=='#')continue;
        const char *eq=memchr(l.p,'=',l.n);
        if(!eq){fail(&s,I18N_E_SYNTAX,line);goto done;}
        Span k=trim((Span){l.p,(size_t)(eq-l.p)}),v=trim((Span){eq+1,(size_t)(l.p+l.n-eq-1)});
        if(k.n&&k.p[0]=='@'){
            ++k.p;--k.n;
            if(span_is(k,"source")){const char *h=memchr(v.p,'#',v.n);if(h)v=trim((Span){v.p,(size_t)(h-v.p)});}
            if(header(&s,k,v,line))goto done;
            continue;
        }
        if(++keys>I18N_KEY_LIMIT){fail(&s,I18N_E_LIMIT,line);goto done;}
        if(entry(&s,k,v,line,buffer))goto done;
    }
    if(!s.have_code||!s.have_name||!s.have_rule){fail(&s,!s.have_code?I18N_E_NAME:!s.have_rule?I18N_E_PLURAL:I18N_E_SYNTAX,0);goto done;}
    /* plural keys: only forms of the rule, and all of its required ones */
    unsigned required=i18n_plural_required(s.rule),allowed=i18n_plural_allowed(s.rule);
    size_t content=0;
    for(unsigned id=0;id<I18N_KEY_COUNT;++id){
        const I18nKeyInfo *k=i18n_key_info(id);unsigned mask=0;
        for(int f=0;f<I18N_FORMS;++f)if(s.at[id][f])mask|=B(f);
        if(!mask)continue;
        if(k->flags&I18N_KEY_PLURAL){
            if((mask&~allowed)||(mask&required)!=required){fail(&s,I18N_E_PLURAL,s.line[id]);goto done;}
        }
        if(s.skip[id])continue;
        ++report->keys;
        for(int f=0;f<I18N_FORMS;++f)if(s.at[id][f])content+=strlen(s.pool+s.at[id][f]-1)+1;
    }
    for(unsigned id=0;id<I18N_KEY_COUNT;++id){
        int any=0;for(int f=0;f<I18N_FORMS;++f)any|=s.at[id][f]!=0;
        if(!any||s.skip[id])++report->missing;
    }
    /* the catalogue: one block, forms of a key one after another in FORMS order (lookup of src/i18n.c) */
    size_t head=sizeof(I18nCatalog),offs=sizeof(uint32_t)*(I18N_KEY_COUNT?I18N_KEY_COUNT:1u),masks=I18N_KEY_COUNT?I18N_KEY_COUNT:1u;
    c=memory_calloc(1,head+offs+masks+content+1);
    if(!c){report->code=I18N_E_LIMIT;errno=ENOMEM;goto done;}
    uint32_t *at=(uint32_t *)(void *)((char *)c+head);uint8_t *mask=(uint8_t *)c+head+offs;char *pool=(char *)c+head+offs+masks;
    size_t used=1;   /* pool[0] = "" : offset 0 means absent */
    for(unsigned id=0;id<I18N_KEY_COUNT;++id){
        if(s.skip[id])continue;
        const I18nKeyInfo *k=i18n_key_info(id);int first=1;
        for(int f=0;f<I18N_FORMS;++f){
            if(!s.at[id][f])continue;
            const char *t=s.pool+s.at[id][f]-1;size_t n=strlen(t);
            if(first){at[id]=(uint32_t)used;first=0;}
            if(k->flags&I18N_KEY_PLURAL)mask[id]|=(uint8_t)B(f);
            memcpy(pool+used,t,n+1);used+=n+1;
        }
    }
    c->table=(I18nTable){pool,used,at,mask,I18N_KEY_COUNT,s.rule};
    memcpy(c->code,s.code,sizeof(c->code));memcpy(c->name,s.name,sizeof(c->name));c->release=release;
done:
    memory_free(s.at);memory_free(s.line);memory_free(s.skip);memory_free(s.pool);memory_free(buffer);
    if(report->code&&c){memory_free(c);c=NULL;}
    if(!c&&!report->code)report->code=I18N_E_LIMIT;
    if(c)report->code=I18N_OK;
    else if(!errno)errno=EINVAL;
    return c;
}
void i18n_catalog_free(I18nCatalog *c){if(c&&c->release)c->release(c);}
unsigned i18n_catalog_percent(const I18nParseReport *r){return r&&I18N_KEY_COUNT>0?(unsigned)((uint64_t)r->keys*100u/I18N_KEY_COUNT):0u;}
