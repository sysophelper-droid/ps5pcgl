/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): LAN web page for importing games while the app is open | Strona WWW w sieci lokalnej do importu gier, gdy aplikacja jest otwarta */
/* "Dostęp przez sieć" (lan_web.h, docs/LAN_ACCESS.md). One thread, one connection at a time, HTTP/1.1 without keep-alive.
 * Pages are fixed (texts of the built-in Polish or English catalogue, lan.web.*, HTML-escaped); the script is a static
 * resource that puts every name into the page as text only. Files are written by path (the console's libkernel has no
 * mkdirat/renameat/unlinkat) below folders created by this module, every component checked with lstat and opened with
 * O_NOFOLLOW. Nothing is logged. */
#include "lan_web.h"
#include "i18n.h"
#include "lan_paste.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "storage_targets.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#define ACCEPT_SLICE_MS 200u
#define PAGE_MAX 12288u
#define PATHN STORAGE_PATH_MAX
enum {LANG_PL,LANG_EN};
typedef struct {char cookie[LAN_WEB_TOKEN_HEX+1],csrf[LAN_WEB_TOKEN_HEX+1];uint64_t born;int used;} Session;
typedef struct {uint32_t drive;char name[LAN_WEB_NAME_MAX+1];} Created;
struct LanWeb {
    pthread_t thread;pthread_mutex_t lock;atomic_int stop;
    int fd;uint32_t anchor;unsigned read_ms,first_ms,idle_ms,lock_ms;uint64_t slack;LanWebStats stats;
    char host[32],origin[48];
    char code[LAN_WEB_CODE_DIGITS+1];unsigned tries;uint64_t locked_until;
    Session sessions[LAN_WEB_SESSIONS];Created created[LAN_WEB_CREATED_MAX];unsigned created_count;
    char internal_parent[PATHN],local_dir[PATHN];int language;
    unsigned (*games)(void *,LanWebGame *,unsigned);int (*rescan)(void *);void *ctx;
    char page[2][PAGE_MAX];
    char head[LAN_WEB_HEADER_MAX+1];unsigned char *buf;   /* upload buffer, also the JSON answer of /api/state */
    StorageTargetList targets;LanWebGame list[LAN_WEB_GAMES_MAX];
    char path_a[PATHN],path_b[PATHN],path_c[PATHN],walk[PATHN];
};
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
#ifdef LAN_WEB_TEST
static char test_bind[16],test_anchor[16];static unsigned test_read_ms,test_idle_ms,test_lock_ms,test_port;static uint64_t test_slack=~0ull;
void lan_web_test_config(const char *bind_ip,const char *anchor_ip,unsigned read_ms,unsigned idle_ms,unsigned lock_ms,unsigned port,uint64_t slack){
    snprintf(test_bind,sizeof(test_bind),"%s",bind_ip?bind_ip:"");snprintf(test_anchor,sizeof(test_anchor),"%s",anchor_ip?anchor_ip:"");
    test_read_ms=read_ms;test_idle_ms=idle_ms;test_lock_ms=lock_ms;test_port=port;test_slack=slack;}
#endif
static int allowed(uint32_t ip){
#ifdef LAN_WEB_TEST
    if((ip>>24)==127)return 1;   /* loopback only in tests */
#endif
    return lan_paste_private(ip);
}
static void count(LanWeb *l,unsigned *field){pthread_mutex_lock(&l->lock);++*field;pthread_mutex_unlock(&l->lock);}
/* ---- names ---- */
static int safe_char(int c){return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||(c&&strchr(" _.,'()+&!#@=~[]{}-",c));}
int lan_web_name_check(const char *name,size_t n){
    if(!name||!n||n>LAN_WEB_NAME_MAX||name[0]=='.'||name[0]==' '||name[n-1]=='.'||name[n-1]==' ')return 0;
    for(size_t i=0;i<n;++i)if(!safe_char((unsigned char)name[i]))return 0;
    size_t p=sizeof(LAN_WEB_PART)-1;if(n>=p&&!strncasecmp(name+n-p,LAN_WEB_PART,p))return 0;
    return storage_name_component_check(name,n)==STORAGE_NAME_OK;
}
int lan_web_path_check(const char *path){
    if(!path)return 0;size_t n=strlen(path);if(!n||n>=LAN_WEB_REL_MAX)return 0;
    unsigned depth=0;const char *p=path;
    while(1){const char *s=strchr(p,'/');size_t k=s?(size_t)(s-p):strlen(p);if(!lan_web_name_check(p,k)||++depth>LAN_WEB_DEPTH_MAX)return 0;if(!s)return 1;p=s+1;}
}
/* An import folder name: a name that is not one of the folders the scan of local games skips or owns. */
static int folder_ok(const char *name){
    size_t n=strlen(name);
    return lan_web_name_check(name,n)&&strcasecmp(name,"ps5pcgamelauncher")&&strcasecmp(name,"ps5steam")&&strcasecmp(name,LAN_WEB_IMPORT_DIR)&&
           strcasecmp(name,"Games")&&strcasecmp(name,"System Volume Information");
}
/* ---- output ---- */
typedef struct {char *out;size_t cap,n;int fits;} Out;
static void put(Out *o,const char *s,size_t k){if(!o->fits||o->n+k>=o->cap){o->fits=0;return;}memcpy(o->out+o->n,s,k);o->n+=k;o->out[o->n]=0;}
static void puts_(Out *o,const char *s){put(o,s,strlen(s));}
static void put_html(Out *o,const char *s){
    for(;*s;++s){const char *e=*s=='&'?"&amp;":*s=='<'?"&lt;":*s=='>'?"&gt;":*s=='"'?"&quot;":*s=='\''?"&#39;":NULL;if(e)puts_(o,e);else put(o,s,1);}
}
/* JSON string body: quote, backslash, controls and <>&' as \u escapes (never markup, even if a browser sniffed it). */
static void put_json(Out *o,const char *s){
    char e[8];
    for(const unsigned char *p=(const unsigned char *)s;*p;++p){
        if(*p<32||*p=='"'||*p=='\\'||*p=='<'||*p=='>'||*p=='&'||*p=='\''||*p==127){snprintf(e,sizeof(e),"\\u%04x",*p);puts_(o,e);}
        else put(o,(const char *)p,1);
    }
}
static void put_u64(Out *o,uint64_t v){char t[24];snprintf(t,sizeof(t),"%llu",(unsigned long long)v);puts_(o,t);}
#ifdef LAN_WEB_TEST
size_t lan_web_test_json(const char *text,char *out,size_t capacity){Out o={out,capacity,0,capacity>0};if(capacity)out[0]=0;put_json(&o,text?text:"");return o.fits?o.n:0;}
#endif
/* ---- page ---- */
static const char style[]="body{font-family:sans-serif;margin:16px auto;max-width:760px;padding:0 12px;background:#111;color:#eee}"
    "h1{font-size:22px}h2{font-size:18px;margin-top:28px}button,input,select{font-size:16px;padding:8px;margin:4px 0;border-radius:6px;border:1px solid #555;"
    "background:#222;color:#eee}button{background:#7a3ff2;border:0;color:#fff;cursor:pointer}ul{padding-left:20px}li{margin:6px 0}"
    ".m{color:#aaa;font-size:14px}.w{color:#fc6}label{display:block;margin-top:10px}";
/* Texts the script reads by name (data-k): the page holds them as escaped element text. */
static const struct {const char *name;unsigned key;} texts[]={
    {"code_wrong",I18N_LAN_WEB_CODE_WRONG},{"code_locked",I18N_LAN_WEB_CODE_LOCKED},{"session_gone",I18N_LAN_WEB_SESSION_GONE},
    {"drive_free",I18N_LAN_WEB_DRIVE_FREE},{"games_none",I18N_LAN_WEB_GAMES_NONE},{"imports_none",I18N_LAN_WEB_IMPORTS_NONE},
    {"add",I18N_LAN_WEB_ADD},{"added",I18N_LAN_WEB_ADDED},{"add_exists",I18N_LAN_WEB_ADD_EXISTS},{"add_partial",I18N_LAN_WEB_ADD_PARTIAL},
    {"upload_progress",I18N_LAN_WEB_UPLOAD_PROGRESS},{"upload_done",I18N_LAN_WEB_UPLOAD_DONE},{"upload_skipped",I18N_LAN_WEB_UPLOAD_SKIPPED},
    {"err_name",I18N_LAN_WEB_ERR_NAME},{"err_exists",I18N_LAN_WEB_ERR_EXISTS},{"err_space",I18N_LAN_WEB_ERR_SPACE},
    {"err_busy",I18N_LAN_WEB_ERR_BUSY},{"err_failed",I18N_LAN_WEB_ERR_FAILED},{"err_drive",I18N_LAN_WEB_ERR_DRIVE},{"err_empty",I18N_LAN_WEB_ERR_EMPTY},
};
static int page_make(char *out,size_t cap,int lang){
    int b=lang==LANG_PL?I18N_LANG_PL:I18N_LANG_EN;
#define L(key) i18n_builtin_text(b,(key))
    Out o={out,cap,0,cap>0};if(cap)out[0]=0;
    puts_(&o,lang==LANG_PL?"<!doctype html><html lang=\"pl\">":"<!doctype html><html lang=\"en\">");
    puts_(&o,"<head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>");
    put_html(&o,L(I18N_LAN_WEB_TITLE));puts_(&o,"</title><style>");puts_(&o,style);puts_(&o,"</style></head><body><h1>");
    put_html(&o,L(I18N_LAN_WEB_TITLE));puts_(&o,"</h1><p class=\"m\">");put_html(&o,L(I18N_LAN_WEB_NOTE));puts_(&o,"</p>");
    puts_(&o,"<form id=\"lf\" hidden><label for=\"code\">");put_html(&o,L(I18N_LAN_WEB_CODE_PROMPT));
    puts_(&o,"</label><input id=\"code\" inputmode=\"numeric\" autocomplete=\"off\" maxlength=\"6\" pattern=\"[0-9]{6}\" required> <button>");
    put_html(&o,L(I18N_LAN_WEB_CODE_SEND));puts_(&o,"</button><p id=\"lm\" class=\"w\"></p></form><div id=\"main\" hidden><h2>");
    put_html(&o,L(I18N_LAN_WEB_DRIVES));puts_(&o,"</h2><ul id=\"drives\"></ul><h2>");put_html(&o,L(I18N_LAN_WEB_UPLOAD));
    puts_(&o,"</h2><label for=\"drive\">");put_html(&o,L(I18N_LAN_WEB_UPLOAD_DRIVE));puts_(&o,"</label><select id=\"drive\"></select><label for=\"name\">");
    put_html(&o,L(I18N_LAN_WEB_UPLOAD_NAME));puts_(&o,"</label><input id=\"name\" maxlength=\"120\" autocomplete=\"off\"><label for=\"dir\">");
    put_html(&o,L(I18N_LAN_WEB_UPLOAD_FOLDER));puts_(&o,"</label><input id=\"dir\" type=\"file\" webkitdirectory multiple><label for=\"files\">");
    put_html(&o,L(I18N_LAN_WEB_UPLOAD_FILES));puts_(&o,"</label><input id=\"files\" type=\"file\" multiple><p><button id=\"send\" type=\"button\">");
    put_html(&o,L(I18N_LAN_WEB_UPLOAD_SEND));puts_(&o,"</button></p><p id=\"um\" class=\"w\"></p><p id=\"sk\" class=\"m\"></p><h2>");
    put_html(&o,L(I18N_LAN_WEB_IMPORTS));puts_(&o,"</h2><ul id=\"imports\"></ul><p id=\"am\" class=\"w\"></p><h2>");
    put_html(&o,L(I18N_LAN_WEB_GAMES));puts_(&o,"</h2><ul id=\"games\"></ul><p><button id=\"rf\" type=\"button\">");
    put_html(&o,L(I18N_LAN_WEB_REFRESH));puts_(&o,"</button></p></div><div id=\"t\" hidden>");
    for(unsigned i=0;i<sizeof(texts)/sizeof(texts[0]);++i){puts_(&o,"<span data-k=\"");puts_(&o,texts[i].name);puts_(&o,"\">");put_html(&o,L(texts[i].key));puts_(&o,"</span>");}
    puts_(&o,"</div><script src=\"/app.js\"></script></body></html>");
#undef L
    return o.fits?0:-1;
}
/* The script: names reach the page only through textContent; every change carries the CSRF token. */
static const char script[]=
"'use strict';const T={};document.querySelectorAll('#t span').forEach(s=>{T[s.dataset.k]=s.textContent;});\n"
"const $=i=>document.getElementById(i);let tok='',drives=[],busy=false;\n"
"function f(k,o){let s=T[k]||'';for(const n in (o||{}))s=s.split('{'+n+'}').join(String(o[n]));return s;}\n"
"function msg(i,k,o){$(i).textContent=k?f(k,o):'';}\n"
"function el(t,x,c){const e=document.createElement(t);if(x!==undefined)e.textContent=x;if(c)e.className=c;return e;}\n"
"async function api(m,u,b,h){let r;try{r=await fetch(u,{method:m,body:b,headers:Object.assign({'X-PCGL-Token':tok},h||{}),credentials:'same-origin',cache:'no-store'});}\n"
" catch(e){return{status:0,error:'gone'};}let j={};try{j=await r.json();}catch(e){}j.status=r.status;return j;}\n"
"const E={name:'err_name',exists:'err_exists',space:'err_space',busy:'err_busy',drive:'err_drive',locked:'code_locked',code:'code_wrong',\n"
" unauthorized:'session_gone',gone:'session_gone',add_exists:'add_exists',partial:'add_partial'};\n"
"function err(j){return E[j.error]||'err_failed';}\n"
"async function start(){const j=await api('GET','/api/session');const on=!!j.token;if(on)tok=j.token;$('lf').hidden=on;$('main').hidden=!on;\n"
" if(on)load();else if(j.status===0)msg('lm','session_gone');}\n"
"$('lf').addEventListener('submit',async e=>{e.preventDefault();\n"
" const j=await api('POST','/api/login','code='+encodeURIComponent($('code').value),{'Content-Type':'application/x-www-form-urlencoded'});\n"
" $('code').value='';if(j.token){tok=j.token;msg('lm');start();}else msg('lm',err(j));});\n"
"function gb(b){return (b/1e9).toFixed(1)+' GB';}\n"
"async function load(){const j=await api('GET','/api/state');if(j.status!==200){if(j.status===401||j.status===0){tok='';$('main').hidden=true;$('lf').hidden=false;msg('lm','session_gone');}return;}\n"
" drives=j.drives||[];const d=$('drives'),s=$('drive'),im=$('imports'),g=$('games'),keep=s.value;d.replaceChildren();s.replaceChildren();im.replaceChildren();g.replaceChildren();\n"
" let any=false;for(const x of drives){const li=el('li');li.append(el('b',x.label),el('div',f('drive_free',{free:gb(x.free),usable:gb(x.usable)}),'m'));d.append(li);\n"
"  const o=el('option',x.label);o.value=String(x.id);s.append(o);\n"
"  for(const n of x.imports){any=true;const r=el('li');r.append(el('b',n),el('span',' '),el('span',x.label,'m'),el('span',' '));const b=el('button',T.add);b.type='button';\n"
"   b.addEventListener('click',()=>add(x.id,n));r.append(b);im.append(r);}}\n"
" if(keep)s.value=keep;if(!any)im.append(el('li',T.imports_none,'m'));\n"
" for(const x of (j.games||[]))g.append(el('li',x.name));if(!(j.games||[]).length)g.append(el('li',T.games_none,'m'));}\n"
"async function add(id,n){if(busy)return;busy=true;const j=await api('POST','/api/add?d='+id+'&f='+encodeURIComponent(n));busy=false;msg('am',j.status===200?'added':err(j));load();}\n"
"const N=/^[A-Za-z0-9 _.,'()+&!#@=~\\[\\]{}-]+$/;\n"
"function ok(n){return n.length>0&&n.length<=120&&N.test(n)&&!/^[. ]/.test(n)&&!/[. ]$/.test(n)&&!/\\.pcgl-part$/i.test(n);}\n"
"$('dir').addEventListener('change',()=>{const x=$('dir').files[0];if(x&&!$('name').value)$('name').value=x.webkitRelativePath.split('/')[0];});\n"
"$('send').addEventListener('click',async()=>{if(busy)return;const files=[...$('files').files,...$('dir').files],name=$('name').value.trim(),id=$('drive').value;\n"
" msg('um');$('sk').textContent='';if(!ok(name)){msg('um','err_name');return;}if(!files.length){msg('um','err_empty');return;}\n"
" const list=[];let skipped=0,total=0;\n"
" for(const x of files){let p=(x.webkitRelativePath||x.name).split('/');if(x.webkitRelativePath)p=p.slice(1);\n"
"  if(!p.length||p.length>16||!p.every(ok)||p.join('/').length>=512){skipped++;continue;}list.push([p.join('/'),x]);total+=x.size;}\n"
" if(skipped)$('sk').textContent=f('upload_skipped',{count:skipped});if(!list.length){msg('um','err_empty');return;}\n"
" const dr=drives.find(x=>String(x.id)===id);if(!dr){msg('um','err_drive');return;}if(total>dr.usable){msg('um','err_space');return;}\n"
" busy=true;let j=await api('POST','/api/folder?d='+id+'&f='+encodeURIComponent(name));if(j.status!==201){busy=false;msg('um',err(j));return;}\n"
" let done=0;for(const [p,x] of list){msg('um','upload_progress',{done:done,total:list.length});\n"
"  j=await api('PUT','/api/file?d='+id+'&f='+encodeURIComponent(name)+'&p='+encodeURIComponent(p),x,{'Content-Type':'application/octet-stream'});\n"
"  if(j.status!==201){busy=false;msg('um',j.status===0?'err_failed':err(j));load();return;}done++;}\n"
" busy=false;msg('um','upload_done',{total:done});load();});\n"
"$('rf').addEventListener('click',load);start();\n";
/* ---- HTTP ---- */
typedef struct {
    char method[8];const char *target;size_t target_len;const char *query;size_t query_len;
    const char *host,*cookie,*token,*origin,*language,*ctype;int64_t length;int chunked,expect;size_t head_len,extra;
} Req;
static int send_all(LanWeb *l,int fd,const char *p,size_t n,uint64_t end){
    while(n){
        if(atomic_load(&l->stop)||np_milliseconds()>end)return -1;
        int k=np_send(fd,(const unsigned char *)p,n);
        if(k>0){p+=k;n-=(size_t)k;continue;}
        if(k<0&&!np_retry_error(np_error()))return -1;
        usleep(2000);
    }
    return 0;
}
static const char *reason(int status){
    switch(status){case 200:return "200 OK";case 201:return "201 Created";case 400:return "400 Bad Request";case 401:return "401 Unauthorized";
    case 403:return "403 Forbidden";case 404:return "404 Not Found";case 405:return "405 Method Not Allowed";case 408:return "408 Request Timeout";
    case 409:return "409 Conflict";case 411:return "411 Length Required";case 413:return "413 Payload Too Large";case 414:return "414 URI Too Long";
    case 417:return "417 Expectation Failed";case 421:return "421 Misdirected Request";case 429:return "429 Too Many Requests";
    case 431:return "431 Request Header Fields Too Large";case 501:return "501 Not Implemented";case 503:return "503 Service Unavailable";
    case 507:return "507 Insufficient Storage";default:return "500 Internal Server Error";}
}
static void respond(LanWeb *l,int fd,int status,const char *type,const char *extra,const char *body,size_t n){
    char head[1024];
    int k=snprintf(head,sizeof(head),"HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\nCache-Control: no-store\r\n"
        "Referrer-Policy: no-referrer\r\nX-Frame-Options: DENY\r\nX-Content-Type-Options: nosniff\r\nCross-Origin-Resource-Policy: same-origin\r\n"
        "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'unsafe-inline'; connect-src 'self'; form-action 'none'; "
        "frame-ancestors 'none'; base-uri 'none'\r\n%s\r\n",reason(status),type?type:"application/json; charset=utf-8",n,extra?extra:"");
    uint64_t end=np_milliseconds()+l->read_ms;
    if(k>0&&(size_t)k<sizeof(head)&&!send_all(l,fd,head,(size_t)k,end)&&n)(void)send_all(l,fd,body,n,end);
    wipe(head,sizeof(head));
}
/* {"error":"<name>"} (constant names only) */
static void fail(LanWeb *l,int fd,int status,const char *name){
    char b[64];int n=snprintf(b,sizeof(b),"{\"error\":\"%s\"}",name);respond(l,fd,status,NULL,NULL,b,n>0?(size_t)n:0);
}
static void ok_json(LanWeb *l,int fd,int status){respond(l,fd,status,NULL,NULL,"{\"ok\":1}",8);}
static int head_end(const char *b,size_t n,size_t from){for(size_t i=from>3?from-3:0;i+4<=n;++i)if(b[i]=='\r'&&b[i+1]=='\n'&&b[i+2]=='\r'&&b[i+3]=='\n')return (int)i;return -1;}
/* Reads the request head: -1 timeout/closed, -2 too large, else bytes read (head + some body). */
static long read_head(LanWeb *l,int fd,uint64_t end){
    size_t have=0;uint64_t first=np_milliseconds()+l->first_ms;if(first>end)first=end;   /* an idle connection goes after first_ms */
    while(1){
        if(have&&head_end(l->head,have,0)>=0)return (long)have;
        if(have>=LAN_WEB_HEADER_MAX)return -2;
        if(atomic_load(&l->stop)||np_milliseconds()>(have?end:first))return -1;
        int k=np_recv(fd,(unsigned char *)l->head+have,LAN_WEB_HEADER_MAX-have);
        if(k>0){have+=(size_t)k;continue;}
        if(k==0||!np_retry_error(np_error()))return -1;
        usleep(2000);
    }
}
static int tchar(int c){return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||(c&&strchr("!#$%&'*+-.^_`|~",c));}
/* Parses the head in l->head[0..got): request line, header lines (CRLF only, no folding, no controls, bounded count),
 * the few headers used. 0, or the HTTP status to answer. Header values end at '\r' (the buffer keeps the CRLFs). */
static int parse(LanWeb *l,size_t got,Req *r){
    memset(r,0,sizeof(*r));r->length=-1;
    int e=head_end(l->head,got,0);if(e<0)return 400;r->head_len=(size_t)e+4;r->extra=got-r->head_len;
    char *h=l->head;h[e+2]=0;   /* the head ends with one CRLF, then NUL (body bytes stay after it) */
    for(size_t i=0;i<(size_t)e+2;++i){unsigned char c=(unsigned char)h[i];if(c==0||c==127||(c<32&&c!='\r'&&c!='\n'&&c!='\t'))return 400;
        if(c=='\r'&&h[i+1]!='\n')return 400;if(c=='\n'&&(!i||h[i-1]!='\r'))return 400;}
    char *eol=strstr(h,"\r\n");if(!eol)return 400;if((size_t)(eol-h)>LAN_WEB_LINE_MAX)return 414;
    char *sp=memchr(h,' ',(size_t)(eol-h));if(!sp||sp==h||(size_t)(sp-h)>=sizeof(r->method))return 400;
    for(char *p=h;p<sp;++p)if(*p<'A'||*p>'Z')return 400;
    memcpy(r->method,h,(size_t)(sp-h));
    char *t=sp+1,*sp2=memchr(t,' ',(size_t)(eol-t));if(!sp2||*t!='/'||(size_t)(eol-sp2)!=9||strncmp(sp2+1,"HTTP/1.",7)||(sp2[8]!='0'&&sp2[8]!='1'))return 400;
    for(char *p=t;p<sp2;++p)if((unsigned char)*p<33||(unsigned char)*p>126||*p=='#')return 400;
    r->target=t;r->target_len=(size_t)(sp2-t);
    const char *q=memchr(t,'?',r->target_len);if(q){r->query=q+1;r->query_len=(size_t)(sp2-q-1);r->target_len=(size_t)(q-t);}
    unsigned lines=0;
    for(char *p=eol+2;*p;){
        char *end=strstr(p,"\r\n");if(!end)return 400;
        if(++lines>LAN_WEB_HEADER_LINES)return 431;
        if(*p==' '||*p=='\t')return 400;   /* obsolete line folding */
        char *colon=memchr(p,':',(size_t)(end-p));if(!colon||colon==p)return 400;
        for(char *c=p;c<colon;++c)if(!tchar((unsigned char)*c))return 400;
        const char *v=colon+1;while(*v==' '||*v=='\t')++v;size_t name=(size_t)(colon-p);
#define IS(s) (name==sizeof(s)-1&&!strncasecmp(p,s,name))
        if(IS("Host")){if(r->host)return 400;r->host=v;}
        else if(IS("Cookie")){if(r->cookie)return 400;r->cookie=v;}
        else if(IS("X-PCGL-Token")){if(r->token)return 400;r->token=v;}
        else if(IS("Origin")){if(r->origin)return 400;r->origin=v;}
        else if(IS("Accept-Language"))r->language=v;
        else if(IS("Content-Type"))r->ctype=v;
        else if(IS("Transfer-Encoding"))r->chunked=1;
        else if(IS("Expect"))r->expect=1;
        else if(IS("Content-Length")){
            if(r->length>=0)return 400;int64_t n=0;const char *d=v;unsigned digits=0;
            while(*d>='0'&&*d<='9'){if(++digits>15)return 413;n=n*10+(*d-'0');++d;}
            while(*d==' '||*d=='\t')++d;if(!digits||*d!='\r')return 400;r->length=n;
        }
#undef IS
        p=end+2;
    }
    if(!r->host)return 400;
    return 0;
}
/* A header value up to CR equals s exactly. */
static int value_is(const char *v,const char *s){size_t n=strlen(s);if(strncmp(v,s,n))return 0;const char *e=v+n;while(*e==' '||*e=='\t')++e;return *e=='\r';}
static int path_is(const Req *r,const char *s){return r->target_len==strlen(s)&&!memcmp(r->target,s,r->target_len);}
static int hexv(int c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
/* Decoded value of key in a query/form string: 0, -1 absent / bad escape / NUL / too long. */
static int field(const char *s,size_t n,const char *key,char *out,size_t cap){
    size_t k=strlen(key),at=0;int found=0;
    while(at<n){
        size_t end=at;while(end<n&&s[end]!='&')++end;
        if(end-at>k&&!memcmp(s+at,key,k)&&s[at+k]=='='){
            if(found)return -1;found=1;size_t o=0;
            for(size_t i=at+k+1;i<end;++i){int c=(unsigned char)s[i];
                if(c=='+')c=' ';else if(c=='%'){if(i+2>=end)return -1;int a=hexv(s[i+1]),b=hexv(s[i+2]);if(a<0||b<0)return -1;c=a*16+b;i+=2;}
                if(!c||o+1>=cap)return -1;out[o++]=(char)c;}
            out[o]=0;
        }
        at=end+1;
    }
    return found?0:-1;
}
static int hex_equal(const char *a,const char *v){   /* constant time over LAN_WEB_TOKEN_HEX bytes; v ends at CR/;/space */
    unsigned diff=0;size_t i=0;
    for(;i<LAN_WEB_TOKEN_HEX;++i){unsigned char c=(unsigned char)v[i];if(c=='\r'||c==';'||c==' '||!c){diff|=1;break;}diff|=(unsigned)(c^(unsigned char)a[i]);}
    if(i==LAN_WEB_TOKEN_HEX){unsigned char c=(unsigned char)v[i];diff|=!(c=='\r'||c==';'||c==' '||c=='\t'||!c);}
    return a[0]&&!diff;
}
/* The session of the request's cookie "pcgl=<hex>", -1 none. */
static int session_of(LanWeb *l,const Req *r){
    if(!r->cookie)return -1;
    for(const char *p=r->cookie;*p&&*p!='\r';){
        while(*p==' '||*p==';')++p;
        if(!strncmp(p,"pcgl=",5)){const char *v=p+5;int found=-1;
            pthread_mutex_lock(&l->lock);for(unsigned i=0;i<LAN_WEB_SESSIONS;++i)if(l->sessions[i].used&&hex_equal(l->sessions[i].cookie,v))found=(int)i;pthread_mutex_unlock(&l->lock);
            if(found>=0)return found;}
        while(*p&&*p!=';'&&*p!='\r')++p;
    }
    return -1;
}
static int csrf_ok(LanWeb *l,const Req *r,int s){
    if(s<0||!r->token)return 0;pthread_mutex_lock(&l->lock);int ok=hex_equal(l->sessions[s].csrf,r->token);pthread_mutex_unlock(&l->lock);return ok;
}
static int random_hex(char *out,size_t chars){
    unsigned char r[32];size_t bytes=chars/2;if(bytes>sizeof(r)||np_random(r,bytes))return -1;
    static const char h[]="0123456789abcdef";for(size_t i=0;i<bytes;++i){out[2*i]=h[r[i]>>4];out[2*i+1]=h[r[i]&15];}out[chars]=0;wipe(r,sizeof(r));return 0;
}
static int lang_of(LanWeb *l,const Req *r){
    for(const char *p=r->language;p&&*p&&*p!='\r';){
        while(*p==' '||*p==',')++p;
        if(!strncasecmp(p,"pl",2)&&(p[2]=='-'||p[2]==';'||p[2]==','||p[2]==' '||p[2]=='\r'))return LANG_PL;
        if(!strncasecmp(p,"en",2)&&(p[2]=='-'||p[2]==';'||p[2]==','||p[2]==' '||p[2]=='\r'))return LANG_EN;
        while(*p&&*p!=','&&*p!='\r')++p;
    }
    return l->language==I18N_LANG_PL?LANG_PL:LANG_EN;
}
/* Reads the rest of a small body (<= LAN_WEB_BODY_MAX) into out. 0 or -1. */
static int small_body(LanWeb *l,int fd,const Req *r,char *out,uint64_t end){
    size_t have=r->extra;if(have>(size_t)r->length)return -1;memcpy(out,l->head+r->head_len,have);
    while(have<(size_t)r->length){
        if(atomic_load(&l->stop)||np_milliseconds()>end)return -1;
        int k=np_recv(fd,(unsigned char *)out+have,(size_t)r->length-have);
        if(k>0){have+=(size_t)k;continue;}
        if(k==0||!np_retry_error(np_error()))return -1;
        usleep(2000);
    }
    out[have]=0;return 0;
}
/* ---- drives ---- */
static const StorageTarget *drive_of(LanWeb *l,uint32_t id){
    const StorageTarget *t=storage_targets_find(&l->targets,id);
    if(!t||t->status!=STORAGE_STATUS_READY)return NULL;
    if(t->kind==STORAGE_KIND_INTERNAL&&!l->internal_parent[0])return NULL;
    return t;
}
static int join(char *out,const char *a,const char *b){int n=snprintf(out,PATHN,"%s/%s",a,b);return n<0||n>=(int)PATHN?-1:0;}
/* A real directory (lstat: not a link). */
static int is_dir(const char *p){struct stat st;return !lstat(p,&st)&&S_ISDIR(st.st_mode);}
/* <import root of the drive> into out; create: made 0777 when missing. 0 or -1. */
static int import_root(LanWeb *l,const StorageTarget *t,char *out,int create){
    if(join(out,t->kind==STORAGE_KIND_INTERNAL?l->internal_parent:t->mount,LAN_WEB_IMPORT_DIR))return -1;
    if(create&&mkdir(out,0777)&&errno!=EEXIST)return -1;
    if(!is_dir(out)){errno=ENOTDIR;return -1;}
    if(create)(void)chmod(out,0777);
    return 0;
}
static uint64_t usable(LanWeb *l,const StorageTarget *t,const char *path){
    uint64_t free_bytes=t->free_bytes;if(path)(void)storage_space(path,&free_bytes,NULL,NULL);
    uint64_t keep=storage_target_reserve(t)+l->slack;return free_bytes>keep?free_bytes-keep:0;
}
static void drive_label(const StorageTarget *t,int lang,char *out,size_t cap){
    int b=lang==LANG_PL?I18N_LANG_PL:I18N_LANG_EN;
    if(t->kind==STORAGE_KIND_INTERNAL)snprintf(out,cap,"%s",i18n_builtin_text(b,I18N_LAN_WEB_DRIVE_INTERNAL));
    else if(t->kind==STORAGE_KIND_EXT)snprintf(out,cap,"%s",i18n_builtin_text(b,t->slot==STORAGE_EXT_SLOT_M2?I18N_LAN_WEB_DRIVE_M2:I18N_LAN_WEB_DRIVE_EXTENDED));
    else{I18nArg a=I18N_ARG_UINT("n",(unsigned)t->slot+1u);if(i18n_builtin_format(b,out,cap,I18N_LAN_WEB_DRIVE_USB,&a,1)<0)snprintf(out,cap,"USB");}
}
/* ---- API ---- */
static void api_state(LanWeb *l,int fd,int lang){
    (void)storage_targets_presence(&l->targets);
    Out o={(char *)l->buf,LAN_WEB_BUFFER,0,1};l->buf[0]=0;
    puts_(&o,"{\"drives\":[");int first=1;
    for(uint32_t i=0;i<l->targets.count&&i<STORAGE_TARGET_MAX;++i){
        const StorageTarget *t=drive_of(l,l->targets.targets[i].id);if(!t)continue;
        char label[64];drive_label(t,lang,label,sizeof(label));
        if(!first)puts_(&o,",");first=0;
        puts_(&o,"{\"id\":");put_u64(&o,t->id);puts_(&o,",\"label\":\"");put_json(&o,label);puts_(&o,"\",\"free\":");put_u64(&o,t->free_bytes);
        puts_(&o,",\"usable\":");put_u64(&o,usable(l,t,NULL));puts_(&o,",\"imports\":[");
        unsigned listed=0;
        if(!import_root(l,t,l->path_a,0)){
            DIR *d=opendir(l->path_a);struct dirent *e;
            while(d&&(e=readdir(d))&&listed<LAN_WEB_IMPORT_LIST_MAX&&o.n+1024<o.cap){   /* room for the games part */
                if(!folder_ok(e->d_name)||join(l->path_b,l->path_a,e->d_name)||!is_dir(l->path_b))continue;
                puts_(&o,listed?",\"":"\"");put_json(&o,e->d_name);puts_(&o,"\"");++listed;
            }
            if(d)closedir(d);
        }
        puts_(&o,"]}");
    }
    puts_(&o,"],\"games\":[");
    unsigned n=l->games?l->games(l->ctx,l->list,LAN_WEB_GAMES_MAX):0;if(n>LAN_WEB_GAMES_MAX)n=LAN_WEB_GAMES_MAX;
    for(unsigned i=0;i<n&&o.fits;++i){
        l->list[i].name[sizeof(l->list[i].name)-1]=0;
        size_t before=o.n;puts_(&o,i?",{\"name\":\"":"{\"name\":\"");put_json(&o,l->list[i].name);puts_(&o,"\",\"root\":");put_u64(&o,l->list[i].root?1:0);puts_(&o,"}");
        if(!o.fits||o.n+64>=o.cap){o.fits=1;o.n=before;o.out[o.n]=0;break;}   /* the list is cut, the answer stays valid */
    }
    puts_(&o,"]}");
    if(!o.fits){fail(l,fd,500,"failed");return;}
    respond(l,fd,200,NULL,NULL,(const char *)l->buf,o.n);
}
static int created_find(LanWeb *l,uint32_t drive,const char *name){
    for(unsigned i=0;i<l->created_count;++i)if(l->created[i].drive==drive&&!strcmp(l->created[i].name,name))return (int)i;return -1;
}
static int query_drive(const Req *r,uint32_t *drive,char *name,size_t cap){
    char d[12];char *e=NULL;
    if(!r->query||field(r->query,r->query_len,"d",d,sizeof(d))||field(r->query,r->query_len,"f",name,cap))return -1;
    unsigned long v=strtoul(d,&e,10);if(e==d||*e||v>255)return -1;*drive=(uint32_t)v;return 0;
}
static void api_folder(LanWeb *l,int fd,const Req *r){
    uint32_t id;char name[LAN_WEB_NAME_MAX+2];
    if(query_drive(r,&id,name,sizeof(name))||!folder_ok(name)){fail(l,fd,400,"name");return;}
    (void)storage_targets_presence(&l->targets);const StorageTarget *t=drive_of(l,id);
    if(!t){fail(l,fd,404,"drive");return;}
    if(l->created_count>=LAN_WEB_CREATED_MAX){fail(l,fd,429,"busy");return;}
    if(import_root(l,t,l->path_a,1)||join(l->path_b,l->path_a,name)){fail(l,fd,500,"failed");return;}
    struct stat st;if(!lstat(l->path_b,&st)){fail(l,fd,409,"exists");return;}
    if(errno!=ENOENT||mkdir(l->path_b,0777)){fail(l,fd,errno==EEXIST?409:500,errno==EEXIST?"exists":"failed");return;}
    (void)chmod(l->path_b,0777);
    l->created[l->created_count].drive=id;memcpy(l->created[l->created_count].name,name,strlen(name)+1);++l->created_count;
    count(l,&l->stats.folders);ok_json(l,fd,201);
}
/* Folders of rel below base (made 0777 when missing, every one a real directory), the file's full path into out. */
static int make_parents(char *out,const char *base,const char *rel){
    int n=snprintf(out,PATHN,"%s/%s",base,rel);if(n<0||n>=(int)PATHN){errno=ENAMETOOLONG;return -1;}
    size_t b=strlen(base)+1;
    for(char *p=out+b;(p=strchr(p,'/'));++p){
        *p=0;int rc=mkdir(out,0777);int ok=(!rc||errno==EEXIST)&&is_dir(out);if(!rc)(void)chmod(out,0777);*p='/';
        if(!ok){errno=ENOTDIR;return -1;}
    }
    return 0;
}
static void sync_parent(char *path);
static void set_uploading(LanWeb *l,int on){pthread_mutex_lock(&l->lock);l->stats.uploading=on;pthread_mutex_unlock(&l->lock);}
static void upload_failed(LanWeb *l,int fd,int status,const char *name){count(l,&l->stats.failed_uploads);fail(l,fd,status,name);}
static void api_file(LanWeb *l,int fd,const Req *r){
    uint32_t id;char name[LAN_WEB_NAME_MAX+2],rel[LAN_WEB_REL_MAX+1];
    if(query_drive(r,&id,name,sizeof(name))||!folder_ok(name)||!r->query||field(r->query,r->query_len,"p",rel,sizeof(rel))||!lan_web_path_check(rel)){
        upload_failed(l,fd,400,"name");return;}
    if(r->length<0){upload_failed(l,fd,411,"failed");return;}
    if(created_find(l,id,name)<0){upload_failed(l,fd,403,"name");return;}   /* uploads go only into folders made in this run */
    (void)storage_targets_presence(&l->targets);const StorageTarget *t=drive_of(l,id);
    if(!t){upload_failed(l,fd,404,"drive");return;}
    if(import_root(l,t,l->path_a,0)||join(l->path_b,l->path_a,name)||!is_dir(l->path_b)){upload_failed(l,fd,404,"drive");return;}
    if((uint64_t)r->length>usable(l,t,l->path_b)){upload_failed(l,fd,507,"space");return;}
    if(make_parents(l->path_c,l->path_b,rel)){upload_failed(l,fd,errno==ENAMETOOLONG?400:409,errno==ENAMETOOLONG?"name":"exists");return;}
    struct stat st;if(!lstat(l->path_c,&st)){upload_failed(l,fd,409,"exists");return;}
    char *part=l->path_a;int n=snprintf(part,PATHN,"%s%s",l->path_c,LAN_WEB_PART);
    if(n<0||n>=(int)PATHN){upload_failed(l,fd,400,"name");return;}
    if(!lstat(part,&st)&&!S_ISREG(st.st_mode)){upload_failed(l,fd,409,"exists");return;}
    int out=open(part,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0666);if(out<0){upload_failed(l,fd,500,"failed");return;}
    set_uploading(l,1);
    uint64_t left=(uint64_t)r->length,got=0;int broken=0,io=0;size_t have=r->extra<left?r->extra:(size_t)left;
    if(have){memcpy(l->buf,l->head+r->head_len,have);}
    uint64_t idle=np_milliseconds()+l->idle_ms;
    while(!broken&&!io){
        if(have){size_t w=0;while(w<have){ssize_t k=write(out,l->buf+w,have-w);if(k<=0){io=1;break;}w+=(size_t)k;}left-=have;got+=have;have=0;continue;}
        if(!left)break;
        if(atomic_load(&l->stop)||np_milliseconds()>idle){broken=1;break;}
        size_t want=left<LAN_WEB_BUFFER?(size_t)left:LAN_WEB_BUFFER;
        int k=np_recv(fd,l->buf,want);
        if(k>0){have=(size_t)k;idle=np_milliseconds()+l->idle_ms;continue;}
        if(k==0||!np_retry_error(np_error())){broken=1;break;}
        usleep(1000);
    }
    if(!broken&&!io&&fsync(out))io=1;
    if(close(out))io=1;
    set_uploading(l,0);
    if(broken||io){(void)unlink(part);if(io)upload_failed(l,fd,errno==ENOSPC?507:500,errno==ENOSPC?"space":"failed");else count(l,&l->stats.failed_uploads);return;}
    if(!lstat(l->path_c,&st)||errno!=ENOENT||rename(part,l->path_c)){(void)unlink(part);upload_failed(l,fd,500,"failed");return;}
    sync_parent(l->path_c);
    pthread_mutex_lock(&l->lock);++l->stats.files;l->stats.bytes+=got;pthread_mutex_unlock(&l->lock);
    ok_json(l,fd,201);
}
/* <drive>/Games into out: the folder the scan of local games uses (local_games.c find_games_dir: of the entries matching "Games"
 * case-folded, the smallest by byte order; it must be a real directory), created only when no entry matches. 0 or -1. */
static int games_root(const StorageTarget *t,char *out){
    DIR *d=opendir(t->mount);if(!d)return -1;struct dirent *e;int found=0;char best[256]="";
    while((e=readdir(d))){if(storage_name_compare_fold(e->d_name,"Games"))continue;
        if(!found||strcmp(e->d_name,best)<0){snprintf(best,sizeof(best),"%s",e->d_name);found=1;}}
    closedir(d);
    if(join(out,t->mount,found?best:"Games"))return -1;
    if(!found){if(mkdir(out,0777)&&errno!=EEXIST)return -1;(void)chmod(out,0777);}
    return is_dir(out)?0:-1;
}
/* fsync of a folder (a rename inside it reaches the disk); errors ignored (not every file system takes it). */
static void sync_dir(const char *dir){int fd=open(dir,O_RDONLY|O_DIRECTORY);if(fd>=0){(void)fsync(fd);close(fd);}}
static void sync_parent(char *path){char *s=strrchr(path,'/');if(!s||s==path)return;*s=0;sync_dir(path);*s='/';}
static int is_part(const char *name){size_t n=strlen(name),p=sizeof(LAN_WEB_PART)-1;return n>p&&!strcmp(name+n-p,LAN_WEB_PART);}
/* Walks l->walk (a real directory, len bytes) without following links (lstat; links and other entries are left alone): counts
 * .pcgl-part regular files, removes them when remove is set. Count, or -1 (E2BIG over LAN_WEB_WALK_MAX entries or
 * LAN_WEB_DEPTH_MAX+1 levels, IO errors). */
static long walk_parts(LanWeb *l,size_t len,unsigned depth,int remove,unsigned *budget){
    if(depth>LAN_WEB_DEPTH_MAX+1){errno=E2BIG;return -1;}
    DIR *d=opendir(l->walk);if(!d)return -1;struct dirent *e;long found=0;
    while((e=readdir(d))){
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
        if(!*budget){closedir(d);errno=E2BIG;return -1;}--*budget;
        size_t k=strlen(e->d_name);if(len+1+k>=PATHN)continue;
        l->walk[len]='/';memcpy(l->walk+len+1,e->d_name,k+1);
        struct stat st;
        if(!lstat(l->walk,&st)){
            if(S_ISDIR(st.st_mode)){long n=walk_parts(l,len+1+k,depth+1,remove,budget);if(n<0){l->walk[len]=0;closedir(d);return -1;}found+=n;}
            else if(S_ISREG(st.st_mode)&&is_part(e->d_name)){++found;if(remove)(void)unlink(l->walk);}
        }
        l->walk[len]=0;
    }
    closedir(d);return found;
}
static long parts_below(LanWeb *l,const char *dir,int remove){
    size_t n=strlen(dir);if(n>=PATHN||!is_dir(dir))return 0;memcpy(l->walk,dir,n+1);unsigned budget=LAN_WEB_WALK_MAX;
    return walk_parts(l,n,0,remove,&budget);
}
/* Server start: .pcgl-part files left below the import roots (power loss, crash during an upload) go. */
static void cleanup_parts(LanWeb *l){
    (void)storage_targets_presence(&l->targets);unsigned removed=0;
    for(uint32_t i=0;i<l->targets.count&&i<STORAGE_TARGET_MAX&&!atomic_load(&l->stop);++i){
        const StorageTarget *t=drive_of(l,l->targets.targets[i].id);
        if(!t||import_root(l,t,l->path_a,0))continue;
        long n=parts_below(l,l->path_a,1);if(n>0)removed+=(unsigned)n;
    }
    pthread_mutex_lock(&l->lock);l->stats.parts_removed=removed;pthread_mutex_unlock(&l->lock);
}
static void api_add(LanWeb *l,int fd,const Req *r){
    uint32_t id;char name[LAN_WEB_NAME_MAX+2];
    if(query_drive(r,&id,name,sizeof(name))||!folder_ok(name)){fail(l,fd,400,"name");return;}
    (void)storage_targets_presence(&l->targets);const StorageTarget *t=drive_of(l,id);
    if(!t){fail(l,fd,404,"drive");return;}
    if(import_root(l,t,l->path_a,0)||join(l->path_b,l->path_a,name)||!is_dir(l->path_b)){fail(l,fd,404,"drive");return;}
    if(t->kind==STORAGE_KIND_INTERNAL){if(!l->local_dir[0]||!is_dir(l->local_dir)||join(l->path_c,l->local_dir,name)){fail(l,fd,404,"drive");return;}}
    else if(games_root(t,l->path_a)||join(l->path_c,l->path_a,name)){fail(l,fd,500,"failed");return;}
    struct stat st;if(!lstat(l->path_c,&st)){fail(l,fd,409,"add_exists");return;}
    if(errno!=ENOENT){fail(l,fd,500,"failed");return;}
    long parts=parts_below(l,l->path_b,0);   /* an upload never finished in this folder: not a game yet */
    if(parts){fail(l,fd,409,parts>0?"partial":"failed");return;}
    if(rename(l->path_b,l->path_c)){fail(l,fd,500,"failed");return;}
    sync_parent(l->path_c);sync_parent(l->path_b);
    int c=created_find(l,id,name);if(c>=0){l->created[c]=l->created[--l->created_count];memset(&l->created[l->created_count],0,sizeof(Created));}
    count(l,&l->stats.adds);if(l->rescan)(void)l->rescan(l->ctx);
    ok_json(l,fd,200);
}
static void api_login(LanWeb *l,int fd,const Req *r,uint64_t end){
    uint64_t now=np_milliseconds();
    pthread_mutex_lock(&l->lock);uint64_t until=l->locked_until;if(until&&now>=until){l->locked_until=0;l->stats.locked=0;until=0;}pthread_mutex_unlock(&l->lock);
    if(until){char extra[48];snprintf(extra,sizeof(extra),"Retry-After: %llu\r\n",(unsigned long long)((until-now)/1000u+1u));
        respond(l,fd,429,NULL,extra,"{\"error\":\"locked\"}",18);return;}
    if(r->length<0){fail(l,fd,411,"code");return;}
    if(r->length>(int64_t)LAN_WEB_BODY_MAX){count(l,&l->stats.bad_requests);fail(l,fd,413,"code");return;}
    char body[LAN_WEB_BODY_MAX+1],code[16];
    if(small_body(l,fd,r,body,end)){count(l,&l->stats.bad_requests);fail(l,fd,408,"code");return;}
    int shape=!field(body,(size_t)r->length,"code",code,sizeof(code))&&strlen(code)==LAN_WEB_CODE_DIGITS;
    for(unsigned i=0;shape&&i<LAN_WEB_CODE_DIGITS;++i)if(code[i]<'0'||code[i]>'9')shape=0;
    unsigned diff=!shape;for(unsigned i=0;i<LAN_WEB_CODE_DIGITS;++i)diff|=(unsigned)(code[i]^l->code[i]);
    wipe(body,sizeof(body));wipe(code,sizeof(code));
    if(diff){
        pthread_mutex_lock(&l->lock);++l->stats.bad_codes;int lock=++l->tries>=LAN_WEB_TRIES;
        if(lock){l->tries=0;l->locked_until=np_milliseconds()+l->lock_ms;l->stats.locked=1;++l->stats.lockouts;}pthread_mutex_unlock(&l->lock);
        if(lock)respond(l,fd,429,NULL,NULL,"{\"error\":\"locked\"}",18);else fail(l,fd,403,"code");
        return;
    }
    /* right code: a new session (the oldest one goes when all are taken) */
    unsigned slot=0;pthread_mutex_lock(&l->lock);
    for(unsigned i=0;i<LAN_WEB_SESSIONS;++i){if(!l->sessions[i].used){slot=i;break;}if(l->sessions[i].born<l->sessions[slot].born)slot=i;}
    Session s={0};int bad=random_hex(s.cookie,LAN_WEB_TOKEN_HEX)||random_hex(s.csrf,LAN_WEB_TOKEN_HEX);
    if(!bad){s.used=1;s.born=np_milliseconds();l->sessions[slot]=s;l->tries=0;++l->stats.pairings;}
    pthread_mutex_unlock(&l->lock);
    if(bad){wipe(&s,sizeof(s));fail(l,fd,500,"failed");return;}
    char extra[128],body2[64];
    snprintf(extra,sizeof(extra),"Set-Cookie: pcgl=%s; Path=/; HttpOnly; SameSite=Strict\r\n",s.cookie);
    int n=snprintf(body2,sizeof(body2),"{\"token\":\"%s\"}",s.csrf);
    respond(l,fd,200,NULL,extra,body2,n>0?(size_t)n:0);wipe(extra,sizeof(extra));wipe(body2,sizeof(body2));wipe(&s,sizeof(s));
}
/* One request. */
static void serve(LanWeb *l,int fd){
    uint64_t end=np_milliseconds()+l->read_ms;
    long got=read_head(l,fd,end);
    if(got==-2){count(l,&l->stats.bad_requests);fail(l,fd,431,"bad_request");return;}
    if(got<0){count(l,&l->stats.bad_requests);fail(l,fd,408,"bad_request");return;}
    Req r;int st=parse(l,(size_t)got,&r);
    if(st){count(l,&l->stats.bad_requests);fail(l,fd,st,"bad_request");return;}
    if(!value_is(r.host,l->host)){count(l,&l->stats.bad_requests);fail(l,fd,421,"bad_request");return;}   /* DNS rebinding */
    if(r.chunked){count(l,&l->stats.bad_requests);fail(l,fd,501,"bad_request");return;}
    if(r.expect){count(l,&l->stats.bad_requests);fail(l,fd,417,"bad_request");return;}
    int get=!strcmp(r.method,"GET"),post=!strcmp(r.method,"POST"),put_=!strcmp(r.method,"PUT"),lang=lang_of(l,&r);
    if(path_is(&r,"/")){if(!get){fail(l,fd,405,"bad_request");return;}const char *p=l->page[lang];respond(l,fd,200,"text/html; charset=utf-8",NULL,p,strlen(p));return;}
    if(path_is(&r,"/app.js")){if(!get){fail(l,fd,405,"bad_request");return;}respond(l,fd,200,"text/javascript; charset=utf-8",NULL,script,sizeof(script)-1);return;}
    if(r.target_len<5||memcmp(r.target,"/api/",5)){fail(l,fd,404,"not_found");return;}
    /* every API call: same origin when the browser says where it comes from */
    if(r.origin&&!value_is(r.origin,l->origin)){count(l,&l->stats.unauthorized);fail(l,fd,403,"unauthorized");return;}
    if(path_is(&r,"/api/login")){if(!post){fail(l,fd,405,"bad_request");return;}api_login(l,fd,&r,end);return;}
    int s=session_of(l,&r);
    if(s<0){count(l,&l->stats.unauthorized);fail(l,fd,401,"unauthorized");return;}
    if(get&&path_is(&r,"/api/session")){char b[64];pthread_mutex_lock(&l->lock);int n=snprintf(b,sizeof(b),"{\"token\":\"%s\"}",l->sessions[s].csrf);pthread_mutex_unlock(&l->lock);
        respond(l,fd,200,NULL,NULL,b,n>0?(size_t)n:0);wipe(b,sizeof(b));return;}
    if(get&&path_is(&r,"/api/state")){api_state(l,fd,lang);return;}
    if(get){fail(l,fd,404,"not_found");return;}
    if(!csrf_ok(l,&r,s)){count(l,&l->stats.unauthorized);fail(l,fd,403,"unauthorized");return;}
    if(post&&path_is(&r,"/api/folder")){api_folder(l,fd,&r);return;}
    if(post&&path_is(&r,"/api/add")){api_add(l,fd,&r);return;}
    if(put_&&path_is(&r,"/api/file")){api_file(l,fd,&r);return;}
    fail(l,fd,post||put_?404:405,"not_found");
}
/* Reads what the client still sends (up to 100 ms, 64 KiB) before the close, so an early answer is not lost to a reset. */
static void drain(LanWeb *l,int fd){
    unsigned char sink[1024];size_t total=0;uint64_t end=np_milliseconds()+100;
    while(total<65536u&&np_milliseconds()<end&&!atomic_load(&l->stop)){int k=np_recv(fd,sink,sizeof(sink));if(k>0){total+=(size_t)k;continue;}if(!k||!np_retry_error(np_error()))break;usleep(2000);}
}
static void *run(void *arg){
    LanWeb *l=arg;
    cleanup_parts(l);   /* connections wait in the backlog meanwhile */
    while(!atomic_load(&l->stop)){
        uint32_t peer=0;int c=np_accept_timeout(l->fd,ACCEPT_SLICE_MS,&peer,&l->stop);
        if(c<0){if(errno==EAGAIN||errno==ECANCELED)continue;pthread_mutex_lock(&l->lock);l->stats.error=errno?errno:EIO;pthread_mutex_unlock(&l->lock);break;}
        count(l,&l->stats.connections);
        if(!allowed(peer)||(peer>>8)!=(l->anchor>>8)){count(l,&l->stats.refused);np_close(c);continue;}   /* no answer at all */
        serve(l,c);drain(l,c);np_close(c);wipe(l->head,sizeof(l->head));
    }
    np_close(l->fd);l->fd=-1;
    return NULL;
}
LanWeb *lan_web_start(const LanWebConfig *config,char *url,size_t url_capacity,char *code,size_t code_capacity){
    if(url&&url_capacity)url[0]=0;if(code&&code_capacity)code[0]=0;
    if(!config||!url||url_capacity<LAN_WEB_URL_MAX||!code||code_capacity<LAN_WEB_CODE_DIGITS+1){errno=EINVAL;return NULL;}
    if((config->internal_parent&&strlen(config->internal_parent)>=PATHN/2)||(config->local_dir&&strlen(config->local_dir)>=PATHN/2)){errno=EINVAL;return NULL;}
    char ip[16]={0},anchor_ip[16]={0};unsigned first=LAN_WEB_PORT,read_ms=LAN_WEB_READ_MS,idle_ms=LAN_WEB_IDLE_MS,lock_ms=LAN_WEB_LOCK_MS;uint64_t slack=LAN_WEB_SLACK;
#ifdef LAN_WEB_TEST
    if(test_bind[0])memcpy(ip,test_bind,sizeof(ip));if(test_anchor[0])memcpy(anchor_ip,test_anchor,sizeof(anchor_ip));
    if(test_read_ms)read_ms=test_read_ms;if(test_idle_ms)idle_ms=test_idle_ms;if(test_lock_ms)lock_ms=test_lock_ms;if(test_port)first=test_port;
    if(test_slack!=~0ull)slack=test_slack;
#endif
    if(!ip[0]&&(np_init()||np_local_ipv4(ip))){errno=EADDRNOTAVAIL;return NULL;}
    if(!anchor_ip[0])memcpy(anchor_ip,ip,sizeof(ip));
    struct in_addr a,b;if(inet_pton(AF_INET,ip,&a)!=1||inet_pton(AF_INET,anchor_ip,&b)!=1||!allowed(ntohl(a.s_addr))){errno=EADDRNOTAVAIL;return NULL;}
    LanWeb *l=memory_calloc(1,sizeof(*l));if(!l){errno=ENOMEM;return NULL;}
    l->buf=memory_alloc(LAN_WEB_BUFFER);if(!l->buf){memory_free(l);errno=ENOMEM;return NULL;}
    l->fd=-1;l->anchor=ntohl(b.s_addr);l->read_ms=read_ms;l->first_ms=read_ms<LAN_WEB_FIRST_MS?read_ms:LAN_WEB_FIRST_MS;l->idle_ms=idle_ms;l->lock_ms=lock_ms;l->slack=slack;atomic_init(&l->stop,0);
    snprintf(l->internal_parent,sizeof(l->internal_parent),"%s",config->internal_parent?config->internal_parent:"");
    snprintf(l->local_dir,sizeof(l->local_dir),"%s",config->local_dir?config->local_dir:"");
    l->language=config->language==I18N_LANG_PL?I18N_LANG_PL:I18N_LANG_EN;l->games=config->games;l->rescan=config->rescan;l->ctx=config->ctx;
    int error=EINVAL;unsigned char r[4];
    if(page_make(l->page[LANG_PL],PAGE_MAX,LANG_PL)||page_make(l->page[LANG_EN],PAGE_MAX,LANG_EN))goto fail;
    if(np_random(r,sizeof(r))){error=EIO;goto fail;}
    {uint32_t v=((uint32_t)r[0]<<24|(uint32_t)r[1]<<16|(uint32_t)r[2]<<8|r[3])%1000000u;snprintf(l->code,sizeof(l->code),"%06u",(unsigned)v);wipe(r,sizeof(r));}
    error=EADDRINUSE;
    for(unsigned i=0;i<LAN_WEB_PORTS&&l->fd<0;++i){l->fd=np_listen_tcp(ip,first+i,LAN_WEB_BACKLOG);if(l->fd>=0)l->stats.port=first+i;else if(errno!=EADDRINUSE){error=errno?errno:EIO;break;}}
    if(l->fd<0)goto fail;
    snprintf(l->host,sizeof(l->host),"%s:%u",ip,l->stats.port);snprintf(l->origin,sizeof(l->origin),"http://%s",l->host);
    int n=snprintf(url,url_capacity,"http://%s/",l->host);
    int rc=pthread_mutex_init(&l->lock,NULL);
    if(n<0||(size_t)n>=url_capacity||rc){if(!rc)pthread_mutex_destroy(&l->lock);error=rc?rc:EINVAL;np_close(l->fd);goto fail;}
    memcpy(code,l->code,LAN_WEB_CODE_DIGITS+1);
    pthread_attr_t at;rc=pthread_attr_init(&at);
    if(!rc){rc=pthread_attr_setstacksize(&at,256*1024);if(!rc)rc=pthread_create(&l->thread,&at,run,l);pthread_attr_destroy(&at);}
    if(rc){np_close(l->fd);pthread_mutex_destroy(&l->lock);wipe(url,url_capacity);wipe(code,code_capacity);error=rc;goto fail;}
    return l;
fail:
    memory_free(l->buf);wipe(l,sizeof(*l));memory_free(l);errno=error;return NULL;
}
int lan_web_state(LanWeb *l){
    if(!l)return LAN_WEB_STOPPED;pthread_mutex_lock(&l->lock);int s=l->stats.error?LAN_WEB_FAILED:LAN_WEB_RUNNING;pthread_mutex_unlock(&l->lock);return s;
}
void lan_web_stats(LanWeb *l,LanWebStats *out){
    if(!out)return;memset(out,0,sizeof(*out));if(!l)return;pthread_mutex_lock(&l->lock);
    if(l->locked_until&&np_milliseconds()>=l->locked_until){l->locked_until=0;l->stats.locked=0;}
    *out=l->stats;pthread_mutex_unlock(&l->lock);
}
void lan_web_stop(LanWeb *l){
    if(!l)return;atomic_store(&l->stop,1);pthread_join(l->thread,NULL);
    if(l->fd>=0)np_close(l->fd);pthread_mutex_destroy(&l->lock);
    memory_free(l->buf);wipe(l,sizeof(*l));memory_free(l);
}
