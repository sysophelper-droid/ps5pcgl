/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(gog): GOG install script actions: registry keys and folders | Akcje skryptów instalacyjnych GOG: klucze rejestru i foldery */
/* GOG install script actions taken at a start (gog_script.h, docs/GOG_LAUNCH.md "Skrypt instalacyjny"). */
#include "gog_script.h"
#include "app_paths.h"
#include "memory_budget.h"
#include "storage_targets.h"
#include "gog_json.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define J(o,k) cJSON_GetObjectItemCaseSensitive(o,k)
#define KEY_CAP RUNTIME_REG_KEY_LIMIT
#define NAME_CAP RUNTIME_REG_NAME_LIMIT
#define DATA_CAP RUNTIME_REG_DATA_LIMIT
#define PATH_CAP 1024u
#define ARENA_CAP (GOG_SCRIPT_VALUES*(KEY_CAP*2u+NAME_CAP+DATA_CAP)+GOG_SCRIPT_FOLDERS*PATH_CAP)
#define PH_WIN "C:\\users\\" GOG_SCRIPT_USER
#define PH_REL "users/" GOG_SCRIPT_USER
/* {name}: its Windows path (NULL: the game folder) and its folder below drive_c. */
static const struct {const char *name,*win,*rel;} PH[]={
    {"{app}",NULL,NULL},{"{userdocs}",PH_WIN "\\Documents",PH_REL "/Documents"},{"{documents}",PH_WIN "\\Documents",PH_REL "/Documents"},
    {"{localappdata}",PH_WIN "\\AppData\\Local",PH_REL "/AppData/Local"},{"{localappdatalow}",PH_WIN "\\AppData\\LocalLow",PH_REL "/AppData/LocalLow"},
    {"{userappdata}",PH_WIN "\\AppData\\Roaming",PH_REL "/AppData/Roaming"},{"{appdata}",PH_WIN "\\AppData\\Roaming",PH_REL "/AppData/Roaming"},
    {"{savedgames}",PH_WIN "\\Saved Games",PH_REL "/Saved Games"},{"{userprofile}",PH_WIN,PH_REL},
    {"{commonappdata}","C:\\ProgramData","ProgramData"},{"{allusersappdata}","C:\\ProgramData","ProgramData"}};
typedef struct {uint8_t user;unsigned seq;const char *key,*name,*data;} Entry;   /* key: one '\' between names; name NULL = the key alone */
typedef struct {GogScriptPlan *p;GogScriptReport *r;Entry *e;unsigned n,seq;const char *language,*app;} Ctx;

static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static char *keep(GogScriptPlan *p,const char *s,size_t n){
    if(p->arena_used+n+1>ARENA_CAP){errno=E2BIG;return NULL;}char *d=p->arena+p->arena_used;memcpy(d,s,n);d[n]=0;p->arena_used+=n+1;return d;}
static int ph_find(const char *s){for(size_t i=0;i<sizeof(PH)/sizeof(PH[0]);++i)if(!strncasecmp(s,PH[i].name,strlen(PH[i].name)))return (int)i;return -1;}
/* "{word}" (letters only): a placeholder's shape; other braces ("{1234-...}" GUIDs) are text. */
static int ph_shape(const char *s){size_t k=1;while((s[k]>='a'&&s[k]<='z')||(s[k]>='A'&&s[k]<='Z'))++k;return k>1&&s[k]=='}';}
/* Placeholders -> Windows paths (UTF-8 out); -1 for an unknown placeholder or no room. */
static int expand_win(const char *in,const char *app,char *out,size_t cap){
    size_t o=0;
    for(const char *s=in;*s;){
        const char *add=NULL;size_t skip=1;char one[2]={*s,0};
        if(*s=='{'&&ph_shape(s)){int k=ph_find(s);if(k<0)return -1;add=PH[k].win?PH[k].win:app;skip=strlen(PH[k].name);}else add=one;
        size_t n=strlen(add);if(o+n>=cap)return -1;memcpy(out+o,add,n);o+=n;s+=skip;
    }
    out[o]=0;return 0;
}
static int printable(const char *s){for(;*s;++s)if((unsigned char)*s<0x20||(unsigned char)*s>0x7e)return 0;return 1;}
/* Wine's registry string: '\' and '"' escaped, other ASCII as is, the rest as \xXXXX UTF-16 units (Wine reads four hex
 * digits at most). -1: a control character, bad UTF-8 or no room. */
static int wine_text(const char *s,char *out,size_t cap,size_t *o){
    for(const unsigned char *p=(const unsigned char *)s;*p;){
        uint32_t c=*p;unsigned len=1;
        if(c<0x20||c==0x7f)return -1;
        if(c>=0x80){
            if(c>=0xc2&&c<=0xdf){len=2;c&=0x1f;}else if(c>=0xe0&&c<=0xef){len=3;c&=0x0f;}else if(c>=0xf0&&c<=0xf4){len=4;c&=0x07;}else return -1;
            for(unsigned i=1;i<len;++i){if((p[i]&0xc0)!=0x80)return -1;c=(c<<6)|(p[i]&0x3f);}
            if((len==3&&c<0x800)||(len==4&&(c<0x10000||c>0x10ffff))||(c>=0xd800&&c<=0xdfff))return -1;
        }
        char x[16];
        if(c=='\\'||c=='"')snprintf(x,sizeof(x),"\\%c",(char)c);
        else if(c<0x80)snprintf(x,sizeof(x),"%c",(char)c);
        else if(c<0x10000)snprintf(x,sizeof(x),"\\x%04x",(unsigned)c);
        else snprintf(x,sizeof(x),"\\x%04x\\x%04x",(unsigned)(0xd800+((c-0x10000)>>10)),(unsigned)(0xdc00+((c-0x10000)&0x3ff)));
        size_t n=strlen(x);if(*o+n>=cap)return -1;memcpy(out+*o,x,n+1);*o+=n;p+=len;
    }
    return 0;
}
/* "\"text\"" or "str(2):\"text\"" into out. */
static int reg_string(const char *text,int expand,char *out,size_t cap){
    size_t o=0;const char *head=expand?"str(2):\"":"\"";size_t h=strlen(head);if(cap<h+2)return -1;memcpy(out,head,h+1);o=h;
    if(wine_text(text,out,cap,&o)||o+2>cap)return -1;out[o++]='"';out[o]=0;return 0;
}
static int dword_of(const cJSON *v,uint32_t *out){
    if(cJSON_IsNumber(v)){double d=v->valuedouble;if(d!=(double)(int64_t)d||d<-2147483648.0||d>4294967295.0)return -1;*out=(uint32_t)(int64_t)d;return 0;}
    if(!cJSON_IsString(v)||!v->valuestring[0])return -1;
    const char *s=v->valuestring;int neg=*s=='-';if(neg)++s;char *end=NULL;errno=0;
    unsigned long long x=(s[0]=='0'&&(s[1]=='x'||s[1]=='X'))?strtoull(s+2,&end,16):strtoull(s,&end,10);
    if(errno||!end||*end||end==s||x>(neg?2147483648ull:4294967295ull))return -1;*out=neg?(uint32_t)(0u-(uint32_t)x):(uint32_t)x;return 0;
}
/* A key relative to its root: printable ASCII, '\' (or '/') between non-empty names, no ']' or '"'; into out. */
static int key_ok(const char *s,char *out,size_t cap){
    size_t n=0;if(!s||!*s)return -1;
    for(;*s;++s){char c=*s=='/'?'\\':*s;if((unsigned char)c<0x20||(unsigned char)c>0x7e||c==']'||c=='"'||n+1>=cap)return -1;
        if(c=='\\'&&(!n||out[n-1]=='\\'))return -1;out[n++]=c;}
    if(out[n-1]=='\\')return -1;out[n]=0;return 0;
}
static int lang_ok(const cJSON *a,const char *language){
    const cJSON *l=J(a,"languages"),*x;if(!cJSON_IsArray(l))return 1;
    size_t pl=language?strcspn(language,"-_"):0;
    cJSON_ArrayForEach(x,l){if(!cJSON_IsString(x))continue;const char *v=x->valuestring;
        if(!strcmp(v,"*")||!strcasecmp(v,"Neutral"))return 1;
        if(pl&&(!strcasecmp(v,language)||(strcspn(v,"-_")==pl&&!strncasecmp(v,language,pl))))return 1;}
    return 0;
}
static int add(Ctx *c,int user,const char *key,const char *name,const char *data){
    if(c->n>=GOG_SCRIPT_VALUES){++c->r->skipped;return 0;}
    Entry *e=&c->e[c->n];e->user=(uint8_t)user;e->seq=c->seq++;
    if(!(e->key=keep(c->p,key,strlen(key))))return -1;
    e->name=e->data=NULL;
    if(name&&(!(e->name=keep(c->p,name,strlen(name)))||!(e->data=keep(c->p,data,strlen(data)))))return -1;
    ++c->n;return 0;
}
static int set_registry(Ctx *c,const cJSON *args){
    const cJSON *root=J(args,"root"),*sub=J(args,"subkey"),*name=J(args,"valueName"),*type=J(args,"valueType"),*data=J(args,"valueData");
    char key[KEY_CAP],text[DATA_CAP],wine[DATA_CAP];int user;
    if(!cJSON_IsString(root)||!cJSON_IsString(sub)){++c->r->skipped;return 0;}
    if(!strcasecmp(root->valuestring,"HKEY_LOCAL_MACHINE")||!strcasecmp(root->valuestring,"HKLM"))user=0;
    else if(!strcasecmp(root->valuestring,"HKEY_CURRENT_USER")||!strcasecmp(root->valuestring,"HKCU"))user=1;
    else{++c->r->skipped;return 0;}
    /* 400 bytes leave room for the doubled '\' and Software\Wow6432Node\ of the hive's spelling */
    if(key_ok(sub->valuestring,key,400)||(!user&&!strncasecmp(key,"System\\",7))){++c->r->skipped;return 0;}
    if(!name||cJSON_IsNull(name))return add(c,user,key,NULL,NULL);
    if(!cJSON_IsString(name)||strlen(name->valuestring)>=NAME_CAP||!printable(name->valuestring)||
       (user&&(strpbrk(name->valuestring,"\"\\=")||!strcmp(name->valuestring,RUNTIME_REG_DEFAULT_VALUE)))){++c->r->skipped;return 0;}
    const char *t=cJSON_IsString(type)?type->valuestring:"string";
    if(!strcasecmp(t,"dword")){uint32_t d;if(dword_of(data,&d)){++c->r->skipped;return 0;}snprintf(wine,sizeof(wine),"dword:%08x",(unsigned)d);}
    else if(!strcasecmp(t,"string")||!strcasecmp(t,"expandString")){
        if(!cJSON_IsString(data)||expand_win(data->valuestring,c->app,text,sizeof(text))||reg_string(text,!strcasecmp(t,"expandString"),wine,sizeof(wine))){
            wipe(text,sizeof(text));++c->r->skipped;return 0;}
        wipe(text,sizeof(text));
    }
    else{++c->r->skipped;return 0;}
    int rc=add(c,user,key,name->valuestring,wine);wipe(wine,sizeof(wine));return rc;
}
static int support_data(Ctx *c,const cJSON *args){
    const cJSON *type=J(args,"type"),*target=J(args,"target"),*source=J(args,"source");
    if(cJSON_IsString(source)&&source->valuestring[0]){++c->r->skipped;return 0;}   /* files from {supportDir}: not downloaded */
    if(!cJSON_IsString(type)||strcasecmp(type->valuestring,"folder")||!cJSON_IsString(target)){++c->r->unsupported;return 0;}
    const char *s=target->valuestring;int k=s[0]=='{'?ph_find(s):-1;if(k<0){++c->r->skipped;return 0;}
    char rel[PATH_CAP],comp[256];size_t n=0;unsigned depth=0;   /* depth: components below the placeholder's folder */uint8_t base=PH[k].rel?GOG_SCRIPT_BASE_DRIVE_C:GOG_SCRIPT_BASE_APP;
    if(PH[k].rel){n=strlen(PH[k].rel);memcpy(rel,PH[k].rel,n+1);}else rel[0]=0;
    for(const char *p=s+strlen(PH[k].name);*p;){
        while(*p=='/'||*p=='\\')++p;if(!*p)break;size_t len=0;while(p[len]&&p[len]!='/'&&p[len]!='\\')++len;
        if(len>=sizeof(comp)||++depth>GOG_SCRIPT_DEPTH){++c->r->skipped;return 0;}memcpy(comp,p,len);comp[len]=0;p+=len;
        if(!strcmp(comp,".")||!strcmp(comp,"..")||strchr(comp,'{')||storage_name_component_check(comp,len)||n+1+len>=sizeof(rel)){++c->r->skipped;return 0;}
        if(n)rel[n++]='/';memcpy(rel+n,comp,len+1);n+=len;
    }
    if(!depth){++c->r->skipped;return 0;}   /* the placeholder's folder itself: there already */
    for(unsigned i=0;i<c->p->folder_count;++i)if(c->p->folders[i].base==base&&!storage_name_compare_fold(c->p->folders[i].rel,rel))return 0;
    if(c->p->folder_count>=GOG_SCRIPT_FOLDERS){++c->r->skipped;return 0;}
    const char *d=keep(c->p,rel,n);if(!d)return -1;
    c->p->folders[c->p->folder_count++]=(GogScriptFolder){base,d};return 0;
}
static int script(Ctx *c,const char *text,size_t size){
    int oom=0;cJSON *root=gog_json_parse(text,size,&oom);if(oom){errno=ENOMEM;return -1;}
    const cJSON *actions=J(root,"actions"),*a;int rc=0;
    if(!cJSON_IsObject(root)||!cJSON_IsArray(actions)){++c->r->skipped;cJSON_Delete(root);return 0;}
    ++c->r->scripts;
    cJSON_ArrayForEach(a,actions){
        if(++c->r->actions>GOG_SCRIPT_ACTIONS){errno=E2BIG;rc=-1;break;}
        const cJSON *in=J(a,"install"),*act=J(in,"action"),*args=J(in,"arguments");
        if(!cJSON_IsObject(in)||!lang_ok(a,c->language))continue;   /* uninstall-only actions, other languages */
        if(!cJSON_IsString(act)||!cJSON_IsObject(args)){++c->r->unsupported;continue;}
        if(!strcmp(act->valuestring,"setRegistry"))rc=set_registry(c,args);
        else if(!strcmp(act->valuestring,"supportData"))rc=support_data(c,args);
        else ++c->r->unsupported;
        if(rc)break;
    }
    cJSON_Delete(root);return rc;
}
/* Root, key, then the key alone before its values, the name, then the later action last. */
static int cmp_entry(const void *a,const void *b){
    const Entry *x=a,*y=b;if(x->user!=y->user)return x->user<y->user?-1:1;int c=strcasecmp(x->key,y->key);if(c)return c;
    if(!x->name!=!y->name)return x->name?1:-1;if(x->name&&(c=strcasecmp(x->name,y->name)))return c;return x->seq<y->seq?-1:x->seq>y->seq;}
static int put(char *o,size_t cap,size_t *n,const char *s){size_t k=strlen(s);if(*n+k>=cap){errno=E2BIG;return -1;}memcpy(o+*n,s,k+1);*n+=k;return 0;}
/* The hive's spelling of a key: '\' doubled. */
static int put_key(char *o,size_t cap,size_t *n,const char *key){
    for(const char *s=key;*s;++s){char x[3]={*s,0,0};if(*s=='\\')x[1]='\\';if(put(o,cap,n,x))return -1;}return 0;}
static int both_views(const char *key){
    return !strncasecmp(key,"Software\\",9)&&key[9]&&strncasecmp(key+9,"Wow6432Node",11)&&strncasecmp(key+9,"Classes",7);}
static int finish(Ctx *c){
    GogScriptPlan *p=c->p;
    qsort(c->e,c->n,sizeof(Entry),cmp_entry);
    /* one value of a name per key (the last); a key alone only when it has no value */
    unsigned k=0;
    for(unsigned i=0;i<c->n;++i){const Entry *e=&c->e[i],*nx=i+1<c->n?&c->e[i+1]:NULL;
        int same_key=nx&&nx->user==e->user&&!strcasecmp(nx->key,e->key);
        if(same_key&&(!e->name||(nx->name&&!strcasecmp(nx->name,e->name))))continue;
        c->e[k++]=*e;}
    c->n=k;
    size_t n=0;p->fragment[0]=0;
    for(int view=0;view<2;++view)
        for(unsigned i=0;i<c->n;++i){const Entry *e=&c->e[i];
            if(e->user||(view&&!both_views(e->key)))continue;
            if(!i||c->e[i-1].user||strcasecmp(c->e[i-1].key,e->key)){
                if(put(p->fragment,GOG_SCRIPT_FRAGMENT,&n,"\n[")||(view&&put(p->fragment,GOG_SCRIPT_FRAGMENT,&n,"Software\\\\Wow6432Node\\\\"))||
                   put_key(p->fragment,GOG_SCRIPT_FRAGMENT,&n,view?e->key+9:e->key)||put(p->fragment,GOG_SCRIPT_FRAGMENT,&n,"] 1700000000\n"))return -1;}
            if(!e->name)continue;
            if(!e->name[0]){if(put(p->fragment,GOG_SCRIPT_FRAGMENT,&n,"@="))return -1;}
            else{size_t o=0;char name[NAME_CAP*2+4];name[o++]='"';if(wine_text(e->name,name,sizeof(name)-2,&o))return -1;name[o++]='"';name[o++]='=';name[o]=0;
                 if(put(p->fragment,GOG_SCRIPT_FRAGMENT,&n,name))return -1;}
            if(put(p->fragment,GOG_SCRIPT_FRAGMENT,&n,e->data)||put(p->fragment,GOG_SCRIPT_FRAGMENT,&n,"\n"))return -1;
            if(!view)++c->r->values;
        }
    p->fragment_size=n;
    for(unsigned i=0;i<c->n;++i){const Entry *e=&c->e[i];if(!e->user)continue;
        char key[KEY_CAP];size_t o=0;if(put_key(key,sizeof(key),&o,e->key)){++c->r->skipped;continue;}
        const char *dk=keep(p,key,o);if(!dk)return -1;
        p->user[p->user_count++]=(RuntimeRegValue){dk,e->name?(e->name[0]?e->name:RUNTIME_REG_DEFAULT_VALUE):NULL,e->data};
        if(e->name)++c->r->user_values;}
    return 0;
}
void gog_script_plan_free(GogScriptPlan *p){
    if(!p)return;
    if(p->arena){wipe(p->arena,ARENA_CAP);memory_free(p->arena);}
    if(p->fragment){wipe(p->fragment,GOG_SCRIPT_FRAGMENT);memory_free(p->fragment);}
    memset(p,0,sizeof(*p));
}
int gog_script_plan(const char *const *texts,const size_t *sizes,unsigned count,const char *language,const char *app,GogScriptPlan *p,GogScriptReport *report){
    GogScriptReport r={0};if(report)*report=r;
    if(!p){errno=EINVAL;return -1;}memset(p,0,sizeof(*p));
    if((count&&(!texts||!sizes))||!app||!app[0]||strlen(app)>=PATH_CAP/2||count>GOG_SCRIPT_FILES){errno=EINVAL;return -1;}
    if(!language||strlen(language)>=32||!printable(language))language="";
    Entry *e=NULL;int rc=-1;
    if(!(p->arena=memory_alloc(ARENA_CAP))||!(p->fragment=memory_alloc(GOG_SCRIPT_FRAGMENT))||!(e=memory_calloc(GOG_SCRIPT_VALUES,sizeof(Entry)))){errno=ENOMEM;goto done;}
    p->fragment[0]=0;
    Ctx c={p,&r,e,0,0,language,app};
    for(unsigned i=0;i<count;++i){if(!texts[i]||sizes[i]>GOG_SCRIPT_MAX){++r.skipped;continue;}if(script(&c,texts[i],sizes[i]))goto done;}
    if(finish(&c))goto done;
    rc=0;
done:
    {int er=errno;memory_free(e);if(rc)gog_script_plan_free(p);if(report)*report=r;errno=er;}
    return rc;
}
static int read_script(const char *path,char **text,size_t *size){
    *text=NULL;*size=0;int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT||errno==ELOOP?1:-1;
    struct stat st;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size>(off_t)GOG_SCRIPT_MAX){close(fd);return 1;}
    char *t=memory_alloc((size_t)st.st_size+1);if(!t){close(fd);errno=ENOMEM;return -1;}
    size_t n=0;while(n<(size_t)st.st_size){ssize_t k=read(fd,t+n,(size_t)st.st_size-n);if(k<=0)break;n+=(size_t)k;}
    close(fd);if(n!=(size_t)st.st_size){memory_free(t);errno=EIO;return -1;}t[n]=0;*text=t;*size=n;return 0;
}
int gog_script_load(const char *game_dir,const uint64_t *products,unsigned count,const char *language,const char *app,GogScriptPlan *p,GogScriptReport *report){
    if(report)memset(report,0,sizeof(*report));
    if(!game_dir||!p||(count&&!products)){errno=EINVAL;return -1;}memset(p,0,sizeof(*p));
    char *texts[GOG_SCRIPT_FILES]={0};size_t sizes[GOG_SCRIPT_FILES]={0};unsigned n=0;int rc=0;
    for(unsigned i=0;i<count&&n<GOG_SCRIPT_FILES;++i){
        char path[PATH_CAP];if(!products[i]||snprintf(path,sizeof(path),"%s/goggame-%" PRIu64 ".script",game_dir,products[i])>=(int)sizeof(path))continue;
        int r=read_script(path,&texts[n],&sizes[n]);if(r<0){rc=-1;break;}if(!r)++n;
    }
    if(!rc&&!n)rc=1;
    if(!rc)rc=gog_script_plan((const char *const *)texts,sizes,n,language,app,p,report);
    {int er=errno;for(unsigned i=0;i<n;++i){wipe(texts[i],sizes[i]);memory_free(texts[i]);}errno=er;}
    return rc;
}
/* name: an existing entry of dir spelled otherwise (ignoring case) takes its spelling. */
static void fold(const char *dir,char *name){
    AppDir *d=app_dir_open(dir);if(!d)return;const char *e;unsigned type;
    while((e=app_dir_next(d,&type))!=NULL)if(strlen(e)==strlen(name)&&!storage_name_compare_fold(e,name)){memcpy(name,e,strlen(e)+1);break;}
    app_dir_close(d);
}
/* base/rel, every missing component made (0755); 1 something made, 0 all there, -1 errno (ENOTDIR a file or link in the way). */
static int make_folder(const char *base,const char *rel){
    char path[PATH_CAP*2],comp[256];size_t n=strlen(base);int made=0;struct stat st;
    if(n>=sizeof(path)){errno=ENAMETOOLONG;return -1;}memcpy(path,base,n+1);
    if(lstat(path,&st)||!S_ISDIR(st.st_mode)){errno=ENOENT;return -1;}
    for(const char *p=rel;*p;){
        size_t k=strcspn(p,"/");if(!k||k>=sizeof(comp)){errno=EINVAL;return -1;}memcpy(comp,p,k);comp[k]=0;p+=k+(p[k]=='/');
        fold(path,comp);if(n+1+strlen(comp)>=sizeof(path)){errno=ENAMETOOLONG;return -1;}
        path[n++]='/';memcpy(path+n,comp,strlen(comp)+1);n+=strlen(comp);
        if(!lstat(path,&st)){if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}continue;}
        if(errno!=ENOENT||mkdir(path,0755))return -1;made=1;
    }
    return made;
}
int gog_script_apply(const GogScriptPlan *p,const char *game_dir,const char *prefix_dir,unsigned *made){
    if(made)*made=0;if(!p||!game_dir||!prefix_dir){errno=EINVAL;return -1;}
    char drive[PATH_CAP];int rc=0,first=0;
    if(snprintf(drive,sizeof(drive),"%s/drive_c",prefix_dir)>=(int)sizeof(drive)){errno=ENAMETOOLONG;return -1;}
    for(unsigned i=0;i<p->folder_count;++i){
        int r=make_folder(p->folders[i].base==GOG_SCRIPT_BASE_APP?game_dir:drive,p->folders[i].rel);
        if(r<0){if(!rc){rc=-1;first=errno;}}else if(r&&made)++*made;
    }
    if(p->user_count&&runtime_prefix_reg_set(prefix_dir,"user.reg",p->user,p->user_count)<0&&!rc){rc=-1;first=errno;}
    if(rc)errno=first;return rc;
}
