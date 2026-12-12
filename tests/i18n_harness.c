/* SPDX-License-Identifier: GPL-3.0-or-later */
/* tests/test_i18n.py: catalogue lookups, named parameters, plural rules, the .lang parser (untrusted files),
 * catalogue replacement between frames and ui-lang.txt (migration). Built with ASan/UBSan against the fixture
 * catalogue (tests/fixtures/i18n, -DI18N_KEYS_HEADER/-DI18N_BUILTIN_HEADER) or the real one ("real"). Keys are found
 * by name, so the same source serves both. */
#include "i18n.h"
#include "i18n_parse.h"
#ifdef I18N_HARNESS_STORE
#include "i18n_store.h"
#include "diagnostics.h"
#endif
#include "memory_budget.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef I18N_HARNESS_STORE
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
#endif
#define T(c) do{if(!(c)){fprintf(stderr,"check failed at line %d: %s\n",__LINE__,#c);return 1;}}while(0)
static unsigned K(const char *name){unsigned k=i18n_key_find(name);if(k>=I18N_KEY_COUNT){fprintf(stderr,"no key %s\n",name);exit(3);}return k;}
static void json(const char *s)
{
    putchar('"');
    for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c=='\n')printf("\\n");else if(c<0x20)printf("\\u%04x",c);else putchar(c);}
    putchar('"');
}
static char *read_file(const char *path,size_t *n)
{
    FILE *f=fopen(path,"rb");if(!f)return NULL;
    char *b=malloc((2u<<20)+1);size_t got=b?fread(b,1,2u<<20,f):0;fclose(f);
    if(b)b[got]=0;*n=got;return b;
}
static int memory_zero(void){MemoryStats m;memory_stats(&m);if(m.current)fprintf(stderr,"memory %llu\n",(unsigned long long)m.current);return m.current==0;}

/* CLDR categories of every rule for the numbers of the design's table (compared with scripts/i18n.py RULES). */
static int plural(void)
{
    static const uint64_t extra[]={1000,1001,1002,1011,1012,1021,1100,1101,1102,100000,1000000,1000001,2000000,10000000};
    printf("{");
    for(int r=0;r<I18N_RULE_COUNT;++r){
        printf("%s\"%s\":[",r?",":"",i18n_plural_rule_name(r));
        for(uint64_t n=0;n<=200;++n)printf("%s%d",n?",":"",i18n_plural_select(r,n));
        for(unsigned i=0;i<sizeof(extra)/sizeof(extra[0]);++i)printf(",%d",i18n_plural_select(r,extra[i]));
        printf("]");
        if(i18n_plural_rule(i18n_plural_rule_name(r))!=r)return 1;
        if((i18n_plural_required(r)&~i18n_plural_allowed(r))!=0)return 1;
    }
    printf("}\n");
    return i18n_plural_rule("ar")==-1&&i18n_plural_rule(NULL)==-1?0:1;
}

static void *worker_text(void *arg)
{
    (void)arg;
    for(int i=0;i<20000;++i){
        const char *s=i18n_builtin_text(I18N_LANG_EN,(unsigned)i%I18N_KEY_COUNT);
        char out[64];if(!s[0]||i18n_builtin_format(I18N_LANG_PL,out,sizeof(out),(unsigned)i%I18N_KEY_COUNT,NULL,0)<0)return (void *)1;
    }
    return NULL;
}
/* Built-in tables: fallback, parameters, plural forms, truncation, languages, preferences. */
static int builtin(void)
{
    i18n_reset_for_test();
    T(!strcmp(i18n_language(),"pl")&&!strcmp(i18n_preference(),"auto")&&i18n_generation()==0);
    T(!strcmp(i18n_text(K("t.hello")),"Cześć"));
    T(!strcmp(i18n_text(K("t.multi")),"Linia 1\nLinia 2"));
    T(!strcmp(i18n_text(K("t.brace")),"Nawias { dosłowny"));
    T(!strcmp(i18n_text(I18N_KEY_COUNT),"")&&!strcmp(i18n_text(~0u),""));
    for(unsigned k=0;k<I18N_KEY_COUNT;++k){T(i18n_text(k)[0]);T(i18n_builtin_text(I18N_LANG_PL,k)[0]&&i18n_builtin_text(I18N_LANG_EN,k)[0]);}
    /* Polish plural: 1 gra, 2-4 gry (not 12-14), else gier */
    static const struct {uint64_t n;const char *pl,*en;} games[]={{0,"0 gier","0 games"},{1,"1 gra","1 game"},{2,"2 gry","2 games"},
        {4,"4 gry","4 games"},{5,"5 gier","5 games"},{12,"12 gier","12 games"},{14,"14 gier","14 games"},{22,"22 gry","22 games"},
        {25,"25 gier","25 games"},{101,"101 gier","101 games"},{102,"102 gry","102 games"},{112,"112 gier","112 games"},
        {1000001,"1000001 gier","1000001 games"}};
    char out[128];
    for(unsigned i=0;i<sizeof(games)/sizeof(games[0]);++i){
        T(i18n_count(out,sizeof(out),K("t.games"),games[i].n)==(int)strlen(games[i].pl)&&!strcmp(out,games[i].pl));
        T(i18n_builtin_format(I18N_LANG_EN,out,sizeof(out),K("t.games"),&I18N_ARG_UINT("count",games[i].n),1)>0&&!strcmp(out,games[i].en));
    }
    T(!strcmp(i18n_plural(K("t.games"),3),"{count} gry")&&i18n_plural_category(3)==I18N_FEW);
    /* named parameters in any order; a value is never interpreted ('{', '%', '}' stay as they are) */
    T(I18N_FORMAT(out,sizeof(out),K("t.greet"),I18N_ARG_INT("count",-3),I18N_ARG_STR("name","Gra {count} %s %n }"))>0);
    T(!strcmp(out,"Witaj, Gra {count} %s %n }! Masz -3 zadań."));
    /* a missing argument leaves its placeholder; an undeclared one is ignored; NULL text = "" */
    T(I18N_FORMAT(out,sizeof(out),K("t.greet"),I18N_ARG_STR("name",NULL),I18N_ARG_STR("other","x"))>0&&!strcmp(out,"Witaj, ! Masz {count} zadań."));
    T(i18n_format(out,sizeof(out),K("t.hello"),NULL,0)==(int)strlen("Cześć")&&!strcmp(out,"Cześć"));
    /* truncation on a character boundary: "Witaj, Łódź…" cut inside 'Ł' / 'ó' never leaves half a character */
    for(size_t cap=1;cap<=40;++cap){
        char small[48];memset(small,'#',sizeof(small));
        int n=I18N_FORMAT(small,cap,K("t.greet"),I18N_ARG_STR("name","Łódź"),I18N_ARG_UINT("count",7));
        T(n>=0&&(size_t)n<cap&&small[n]==0&&small[cap]=='#');
        for(int i=0;i<n;){unsigned char c=(unsigned char)small[i];int len=c<0x80?1:c>=0xf0?4:c>=0xe0?3:2;T(c<0x80||c>=0xc0);T(i+len<=n);i+=len;}
    }
    I18nStats st;i18n_stats(&st);T(st.truncated>=30);
    T(i18n_format(out,sizeof(out),I18N_KEY_COUNT,NULL,0)==-1&&errno==EINVAL&&out[0]==0);
    T(i18n_format(NULL,8,K("t.hello"),NULL,0)==-1&&i18n_format(out,0,K("t.hello"),NULL,0)==-1);
    T(i18n_format(out,sizeof(out),K("t.hello"),NULL,1)==-1);
    I18nArg nameless={NULL,I18N_ARG_KIND_STR,0,0,"x"};T(i18n_format(out,sizeof(out),K("t.hello"),&nameless,1)==-1);
    /* languages */
    unsigned g=i18n_generation();
    T(i18n_set_language("de")==-1&&errno==ENOENT&&i18n_generation()==g&&!strcmp(i18n_language(),"pl"));
    T(i18n_set_language(NULL)==-1);
    T(!i18n_set_language("pl")&&i18n_generation()==g);   /* same language: no change */
    T(!i18n_set_language("en")&&i18n_generation()==g+1&&!strcmp(i18n_text(K("t.hello")),"Hello"));
    T(!strcmp(i18n_plural(K("t.games"),3),"{count} games")&&i18n_plural_category(1)==I18N_ONE&&i18n_plural_category(3)==I18N_OTHER);
    T(!strcmp(i18n_language_name("pl"),"Polski")&&!strcmp(i18n_language_name("en"),"English")&&!strcmp(i18n_language_name("xq"),"xq"));
    /* preferences: auto follows the console (SCE index), other languages show English */
    i18n_set_system(16);T(!i18n_set_preference("auto")&&!strcmp(i18n_language(),"pl"));
    i18n_set_system(1);T(!i18n_set_preference("auto")&&!strcmp(i18n_language(),"en"));
    i18n_set_system(18);T(!strcmp(i18n_resolve("auto",18),"en"));   /* en-GB -> en */
    T(!strcmp(i18n_resolve("auto",4),"en")&&!strcmp(i18n_resolve("auto",-1),"en")&&!strcmp(i18n_resolve("auto",999),"en"));
    T(!strcmp(i18n_resolve("pl",1),"pl")&&!strcmp(i18n_resolve("pl-PL",1),"pl")&&!strcmp(i18n_resolve("de",16),"en")&&!strcmp(i18n_resolve("",16),"en"));
    T(!strcmp(i18n_system_code(16),"pl")&&!strcmp(i18n_system_code(20),"es-419")&&!strcmp(i18n_system_code(30),"uk")&&!strcmp(i18n_system_code(31),"en"));
    T(!i18n_set_preference("pl")&&!strcmp(i18n_preference(),"pl")&&!strcmp(i18n_language(),"pl"));
    T(i18n_set_preference("PL")==-1&&i18n_set_preference("p")==-1&&i18n_set_preference("pl_PL")==-1&&i18n_set_preference(NULL)==-1&&!strcmp(i18n_preference(),"pl"));
    T(i18n_choice_count()==3&&!strcmp(i18n_choice(0),"auto")&&!strcmp(i18n_choice(2),"en")&&!strcmp(i18n_choice(3),""));
    /* ui-lang.txt content */
    char pref[I18N_CODE_BYTES],line[I18N_CODE_BYTES+1];
    T(!i18n_pref_parse("en\r\n",4,pref)&&!strcmp(pref,"en")&&!i18n_pref_parse("auto",4,pref)&&!strcmp(pref,"auto"));
    T(!i18n_pref_parse("pt-BR \n",7,pref)&&!strcmp(pref,"pt-BR"));
    T(i18n_pref_parse("",0,pref)==-1&&i18n_pref_parse("\n",1,pref)==-1&&i18n_pref_parse("e n",3,pref)==-1&&i18n_pref_parse("en\0x",4,pref)==-1);
    T(i18n_pref_parse("abcdefghijklmnop",16,pref)==-1&&i18n_pref_parse("<script>",8,pref)==-1&&pref[0]==0);
    T(i18n_pref_encode("en",line)==3&&!strcmp(line,"en\n")&&i18n_pref_encode("bad code",line)==0&&line[0]==0);
    /* worker threads read the constant tables while the UI thread switches languages */
    pthread_t th[4];for(int i=0;i<4;++i)T(!pthread_create(&th[i],NULL,worker_text,NULL));
    for(int i=0;i<2000;++i){T(!i18n_set_language(i&1?"pl":"en"));T(i18n_text(K("t.hello"))[0]);}
    for(int i=0;i<4;++i){void *r;T(!pthread_join(th[i],&r)&&!r);}
    i18n_reset_for_test();
    printf("{\"builtin\":1}\n");
    return 0;
}

/* Parses argv[2]; prints the report and, when accepted, the texts with the catalogue active. */
static int parse_file(const char *path)
{
    i18n_reset_for_test();
    size_t n=0;char *data=read_file(path,&n);T(data);
    I18nParseReport r;
    I18nCatalog *c=i18n_catalog_parse(data,n,&r);
    printf("{\"code\":%d,\"line\":%u,\"keys\":%u,\"missing\":%u,\"unknown\":%u,\"protected\":%u,\"over_budget\":%u,\"empty\":%u,\"percent\":%u",
           r.code,r.line,r.keys,r.missing,r.unknown,r.protected_keys,r.over_budget,r.empty,i18n_catalog_percent(&r));
    free(data);   /* the catalogue keeps its own copy */
    if(c){
        printf(",\"language\":");json(c->code);printf(",\"name\":");json(c->name);
        i18n_use_catalog(c);
        printf(",\"active\":");json(i18n_language());
        static const char *const keys[]={"t.hello","t.short","t.multi","t.brace","login.step","lan.title"};
        printf(",\"texts\":{");
        for(unsigned i=0;i<sizeof(keys)/sizeof(keys[0]);++i){printf("%s",i?",":"");json(keys[i]);putchar(':');json(i18n_text(K(keys[i])));}
        char out[160];
        for(uint64_t v=0;v<=5;++v){I18N_FORMAT(out,sizeof(out),K("t.games"),I18N_ARG_UINT("count",v));printf(",\"games%llu\":",(unsigned long long)v);json(out);}
        I18N_FORMAT(out,sizeof(out),K("t.greet"),I18N_ARG_STR("name","<b>"),I18N_ARG_UINT("count",2));printf(",\"greet\":");json(out);
        printf("}");
        T(!i18n_set_language("pl")&&!i18n_set_language(c->code));   /* switch away and back */
        i18n_use_catalog(NULL);i18n_frame_end();
    }
    printf("}\n");
    T(memory_zero());
    return 0;
}

/* Catalogue replacement: a text returned in this frame stays readable until i18n_frame_end (ASan checks the reads). */
static int swap(const char *a_path,const char *b_path)
{
    i18n_reset_for_test();
    size_t na,nb;char *a=read_file(a_path,&na),*b=read_file(b_path,&nb);T(a&&b);
    for(int round=0;round<50;++round){
        I18nCatalog *ca=i18n_catalog_parse(a,na,NULL),*cb=i18n_catalog_parse(b,nb,NULL);T(ca&&cb);
        unsigned g=i18n_generation();
        i18n_use_catalog(ca);T(i18n_generation()==g+1);
        const char *first=i18n_text(K("t.hello"));char keep[64];snprintf(keep,sizeof(keep),"%s",first);
        i18n_use_catalog(cb);
        T(!strcmp(first,keep));              /* the old catalogue lives until the end of the frame */
        const char *second=i18n_text(K("t.hello"));T(strcmp(second,keep));
        i18n_frame_end();                    /* ca released here */
        T(!strcmp(i18n_text(K("t.hello")),second));
        i18n_use_catalog(NULL);T(!strcmp(i18n_language(),"pl"));
        i18n_frame_end();
    }
    free(a);free(b);
    T(memory_zero());
    printf("{\"swap\":1}\n");
    return 0;
}

/* Random mutations of a valid file (fixed seed): never a crash, a leak or a read past the buffer. */
static int fuzz(const char *path,unsigned seed,unsigned rounds)
{
    i18n_reset_for_test();
    size_t n;char *base=read_file(path,&n);T(base&&n);
    unsigned accepted=0,rejected=0;uint32_t x=seed?seed:1;
    char *buf=malloc(n+64);T(buf);
    for(unsigned r=0;r<rounds;++r){
        memcpy(buf,base,n);size_t len=n;
        unsigned edits=1+(x%6);
        for(unsigned e=0;e<edits;++e){
            x^=x<<13;x^=x>>17;x^=x<<5;
            size_t at=x%len;unsigned op=(x>>8)%5;
            if(op==0)buf[at]=(char)(x>>16);
            else if(op==1&&len>1){memmove(buf+at,buf+at+1,len-at-1);--len;}
            else if(op==2&&len<n+60){memmove(buf+at+1,buf+at,len-at);buf[at]="{}\\=\n[#@\xc4\xff"[(x>>20)%10];++len;}
            else if(op==3)buf[at]='\n';
            else len=at+1;
        }
        char *exact=malloc(len?len:1);T(exact);memcpy(exact,buf,len);   /* ASan: the parser must stay inside len */
        I18nParseReport rep;I18nCatalog *c=i18n_catalog_parse(exact,len,&rep);
        if(c){++accepted;i18n_use_catalog(c);for(unsigned k=0;k<I18N_KEY_COUNT;++k)T(i18n_text(k)[0]);i18n_use_catalog(NULL);i18n_frame_end();}
        else{++rejected;T(rep.code!=I18N_OK);}
        free(exact);
    }
    free(buf);free(base);
    T(memory_zero());
    printf("{\"fuzz\":%u,\"accepted\":%u,\"rejected\":%u}\n",rounds,accepted,rejected);
    return 0;
}

/* The real catalogue: every key has Polish and English, formats without crashing. */
static int real(void)
{
    i18n_reset_for_test();
    char out[I18N_VALUE_LIMIT+64];
    for(int lang=0;lang<I18N_LANG_BUILTIN;++lang)
        for(unsigned k=0;k<I18N_KEY_COUNT;++k){
            const I18nKeyInfo *info=i18n_key_info(k);T(info&&info->name&&i18n_key_find(info->name)==k);
            T(i18n_builtin_text(lang,k)[0]);
            T(i18n_builtin_format(lang,out,sizeof(out),k,&I18N_ARG_UINT("count",3),1)>0);
            if(info->max)T(strlen(i18n_builtin_text(lang,k))<=info->max);
        }
    printf("{\"real\":%u}\n",(unsigned)I18N_KEY_COUNT);
    return 0;
}

#ifdef I18N_HARNESS_STORE
static int store(const char *root,int sce)
{
    i18n_reset_for_test();
    I18nStartup s;T(!i18n_store_startup(root,sce,&s));
    printf("{\"preference\":\"%s\",\"language\":\"%s\",\"file\":%d,\"traces\":%d,\"written\":%d,\"traces_now\":%d}\n",
           s.preference,s.language,s.file,s.traces,s.written,i18n_store_traces(root));
    T(!strcmp(s.language,i18n_language())&&!strcmp(s.preference,i18n_preference()));
    T(memory_zero());
    return 0;
}
#endif

/* night 2026-11-16 (PEERS A21): POSIX locales of language codes, and the active code copied by another thread */
static int locales(int argc,char **argv)
{
    printf("{\"locales\":[");
    for(int i=2;i<argc;++i){char out[32];int rc=i18n_posix_locale(argv[i],out,sizeof(out));printf("%s[%d,",i>2?",":"",rc);json(out);printf("]");}
    char small[8];printf("],\"small\":%d}\n",i18n_posix_locale("pl",small,sizeof(small)));
    return 0;
}
static atomic_int copy_stop;static int copy_bad,copy_reads;
static void *copy_reader(void *arg)
{
    (void)arg;
    while(!atomic_load(&copy_stop)){char c[I18N_CODE_BYTES];i18n_language_copy(c);++copy_reads;if(strcmp(c,"pl")&&strcmp(c,"en"))++copy_bad;}
    return NULL;
}
static int langcopy(void)
{
    char c[I18N_CODE_BYTES];i18n_language_copy(c);printf("{\"first\":");json(c);
    T(!i18n_set_language("en"));i18n_language_copy(c);printf(",\"en\":");json(c);
    pthread_t th;atomic_store(&copy_stop,0);T(!pthread_create(&th,NULL,copy_reader,NULL));
    for(int i=0;i<20000;++i)(void)i18n_set_language(i&1?"en":"pl");
    atomic_store(&copy_stop,1);pthread_join(th,NULL);
    i18n_language_copy(c);printf(",\"last\":");json(c);printf(",\"bad\":%d,\"reads\":%d}\n",copy_bad,copy_reads>0);
    return 0;
}

int main(int argc,char **argv)
{
    if(argc>=2&&!strcmp(argv[1],"locale"))return locales(argc,argv);
    if(argc>=2&&!strcmp(argv[1],"langcopy"))return langcopy();
    if(argc<2)return 2;
    if(!strcmp(argv[1],"plural"))return plural();
    if(!strcmp(argv[1],"builtin"))return builtin();
    if(!strcmp(argv[1],"parse")&&argc>2)return parse_file(argv[2]);
    if(!strcmp(argv[1],"swap")&&argc>3)return swap(argv[2],argv[3]);
    if(!strcmp(argv[1],"fuzz")&&argc>4)return fuzz(argv[2],(unsigned)strtoul(argv[3],NULL,10),(unsigned)strtoul(argv[4],NULL,10));
    if(!strcmp(argv[1],"real"))return real();
#ifdef I18N_HARNESS_STORE
    if(!strcmp(argv[1],"store")&&argc>3)return store(argv[2],atoi(argv[3]));
#endif
    return 2;
}
