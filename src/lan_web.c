/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): LAN web page for importing games while the app is open | Strona WWW w sieci lokalnej do importu gier, gdy aplikacja jest otwarta */
/* "Dostęp przez sieć" (lan_web.h, docs/LAN_ACCESS.md). One worker, one connection at a time, HTTP/1.1 without keep-alive.
 * All file operations use verified directory descriptors. Pages are static and names reach the browser as text. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#include "lan_web.h"
#include "lan_fs.h"
#include "lan_ftp.h"
#include "i18n.h"
#include "lan_paste.h"
#include "local_games.h"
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
#define ACCEPT_SLEEP_US 20000u
#define PAGE_MAX 12288u
#define PATHN STORAGE_PATH_MAX
#define TEMP_NAME_N (sizeof(LAN_FS_RECOVER_PREFIX)-1+LAN_WEB_TOKEN_HEX+sizeof(LAN_WEB_PART))
#define SPACE_RECHECK (16u*1024u*1024u)
enum {LANG_PL,LANG_EN};
typedef struct {char cookie[LAN_WEB_TOKEN_HEX+1],csrf[LAN_WEB_TOKEN_HEX+1];uint64_t serial;} Session;
typedef struct {char path[LAN_WEB_REL_MAX];LanFsStamp stamp;} ManifestEntry;
typedef struct {
    uint32_t drive;uint64_t session;LanFsNode root,node;char name[LAN_WEB_NAME_MAX+1];
    ManifestEntry *files,*subdirs;unsigned expected,complete,capacity,pending,dirs,dir_capacity,dirs_created;
    LanFsMetadata metadata;
} Created;
struct LanWeb {
    pthread_t thread;pthread_mutex_t lock;atomic_int stop,ready,ftp_writers;
    int fd;uint32_t anchor;unsigned read_ms,first_ms,idle_ms,lock_ms,grace_ms;uint64_t slack;LanWebStats stats;
    char host[32],origin[48],ip[16];unsigned ftp_first;LanFtp *ftp;
    char code[LAN_WEB_CODE_DIGITS+1];unsigned tries;uint64_t locked_until;
    Session sessions[LAN_WEB_SESSIONS];uint64_t session_serial;
    Created created[LAN_WEB_CREATED_MAX];unsigned created_count,manifest_slots,entries,entries_max;
    char internal_parent[PATHN],local_dir[PATHN];int language;
    unsigned (*games)(void *,LanWebGame *,unsigned);int (*rescan)(void *);void *ctx;
    char page[2][PAGE_MAX];
    char head[LAN_WEB_HEADER_MAX+1];unsigned char *buf;   /* upload buffer, also the JSON answer of /api/state */
    StorageTargetList targets;int mounts[STORAGE_TARGET_MAX];LanWebGame list[LAN_WEB_GAMES_MAX];
};
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
#ifdef LAN_WEB_TEST
static char test_bind[16],test_anchor[16];static unsigned test_read_ms,test_idle_ms,test_lock_ms,test_port;static uint64_t test_slack=~0ull;
static atomic_uint test_fault_flags;static unsigned test_grace_ms,test_entries_max;
void lan_web_test_faults(unsigned flags,unsigned grace_ms,unsigned entries_max){
    atomic_store(&test_fault_flags,flags);test_grace_ms=grace_ms;test_entries_max=entries_max;
    lan_fs_test_publish(flags&LAN_WEB_TEST_FAT?LAN_FS_METADATA_FAT:
                        flags&LAN_WEB_TEST_COARSE?LAN_FS_METADATA_SECONDS:LAN_FS_METADATA_EXACT,flags&LAN_WEB_TEST_UNLINK);
}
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
int lan_web_name_check(const char *name,size_t n){return lan_fs_name_check(name,n);}
int lan_web_path_check(const char *path){return lan_fs_path_check(path);}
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
    {"ftp_count",I18N_LAN_WEB_FTP_COUNT},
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
/* The script: names reach the page through textContent; the token is kept in origin-scoped tab storage. */
static const char script[]=
"'use strict';const T={};document.querySelectorAll('#t span').forEach(s=>{T[s.dataset.k]=s.textContent;});\n"
"const $=i=>document.getElementById(i);let tok='',drives=[],busy=false;\n"
"try{tok=sessionStorage.getItem('pcglToken')||'';}catch(e){}\n"
"function remember(t){tok=t;try{if(t)sessionStorage.setItem('pcglToken',t);else sessionStorage.removeItem('pcglToken');}catch(e){}}\n"
"function f(k,o){let s=T[k]||'';for(const n in (o||{}))s=s.split('{'+n+'}').join(String(o[n]));return s;}\n"
"function msg(i,k,o){$(i).textContent=k?f(k,o):'';}\n"
"function el(t,x,c){const e=document.createElement(t);if(x!==undefined)e.textContent=x;if(c)e.className=c;return e;}\n"
"async function api(m,u,b,h){let r;try{r=await fetch(u,{method:m,body:b,headers:Object.assign({'X-PCGL-Token':tok},h||{}),credentials:'same-origin',cache:'no-store'});}\n"
" catch(e){return{status:0,error:'gone'};}let j={};try{j=await r.json();}catch(e){}j.status=r.status;return j;}\n"
"const E={name:'err_name',exists:'err_exists',space:'err_space',busy:'err_busy',drive:'err_drive',locked:'code_locked',code:'code_wrong',\n"
" unauthorized:'session_gone',gone:'session_gone',add_exists:'add_exists',partial:'add_partial'};\n"
"function err(j){return E[j.error]||'err_failed';}\n"
"async function start(){const j=tok?await api('GET','/api/session'):{};const on=!!j.token;if(!on)remember('');$('lf').hidden=on;$('main').hidden=!on;\n"
" if(on)load();else if(j.status===0)msg('lm','session_gone');}\n"
"$('lf').addEventListener('submit',async e=>{e.preventDefault();\n"
" const j=await api('POST','/api/login','code='+encodeURIComponent($('code').value),{'Content-Type':'application/x-www-form-urlencoded'});\n"
" $('code').value='';if(j.token){remember(j.token);msg('lm');start();}else msg('lm',err(j));});\n"
"function gb(b){return (b/1e9).toFixed(1)+' GB';}\n"
"async function load(){const j=await api('GET','/api/state');if(j.status!==200){if(j.status===401||j.status===403||j.status===0){remember('');$('main').hidden=true;$('lf').hidden=false;msg('lm','session_gone');}return;}\n"
" drives=j.drives||[];const d=$('drives'),s=$('drive'),im=$('imports'),g=$('games'),keep=s.value;d.replaceChildren();s.replaceChildren();im.replaceChildren();g.replaceChildren();\n"
" let any=false;for(const x of drives){const li=el('li');li.append(el('b',x.label),el('div',f('drive_free',{free:gb(x.free),usable:gb(x.usable)}),'m'));d.append(li);\n"
"  const o=el('option',x.label);o.value=String(x.id);s.append(o);\n"
"  for(const [names,ftp] of [[x.imports,false],[x.ftp_imports,true]])for(const n of names){any=true;const r=el('li');r.append(el('b',n),el('span',' '),el('span',x.label,'m'),el('span',' '));const b=el('button',T.add);b.type='button';\n"
"   b.addEventListener('click',()=>add(x.id,n,ftp));r.append(b);im.append(r);}}\n"
" if(keep)s.value=keep;if(!any)im.append(el('li',T.imports_none,'m'));\n"
" for(const x of (j.games||[]))g.append(el('li',x.name));if(!(j.games||[]).length)g.append(el('li',T.games_none,'m'));}\n"
"async function add(id,n,ftp){if(busy)return;let q='';if(ftp){const count=prompt(T.ftp_count);if(count===null)return;\n"
" if(!/^[1-9][0-9]{0,3}$/.test(count)){msg('am','add_partial');return;}q='&n='+count;}\n"
" busy=true;const j=await api('POST','/api/add?d='+id+'&f='+encodeURIComponent(n)+q);busy=false;msg('am',j.status===200?'added':err(j));load();}\n"
"const N=/^[A-Za-z0-9 _.,'()+&!#@=~\\[\\]{}-]+$/;\n"
"function ok(n){return n.length>0&&n.length<=120&&N.test(n)&&!/^[. ]/.test(n)&&!/[. ]$/.test(n)&&!/\\.pcgl-part$/i.test(n);}\n"
"$('dir').addEventListener('change',()=>{const x=$('dir').files[0];if(x&&!$('name').value)$('name').value=x.webkitRelativePath.split('/')[0];});\n"
"$('send').addEventListener('click',async()=>{if(busy)return;const files=[...$('files').files,...$('dir').files],name=$('name').value.trim(),id=$('drive').value;\n"
" msg('um');$('sk').textContent='';if(!ok(name)){msg('um','err_name');return;}if(!files.length){msg('um','err_empty');return;}\n"
" const list=[];let skipped=0,total=0;\n"
" for(const x of files){let p=(x.webkitRelativePath||x.name).split('/');if(x.webkitRelativePath)p=p.slice(1);\n"
"  if(!p.length||p.length>16||!p.every(ok)||p.join('/').length>=512){skipped++;continue;}list.push([p.join('/'),x]);total+=x.size;}\n"
" if(skipped){msg('sk','upload_skipped',{count:skipped});return;}\n"
" const dr=drives.find(x=>String(x.id)===id);if(!dr){msg('um','err_drive');return;}if(total>dr.usable){msg('um','err_space');return;}\n"
" busy=true;let j=await api('POST','/api/folder?d='+id+'&f='+encodeURIComponent(name)+'&n='+list.length);if(j.status!==201){busy=false;msg('um',err(j));return;}\n"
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
    size_t have=0,scanned=0;uint64_t first=end-l->read_ms+l->first_ms;
    while(1){
        if(atomic_load(&l->stop)||np_milliseconds()>=(have?end:first))return -1;
        if(have&&head_end(l->head,have,scanned)>=0)return (long)have;
        scanned=have;
        if(have>=LAN_WEB_HEADER_MAX)return -2;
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
            for(unsigned i=0;i<LAN_WEB_SESSIONS;++i)if(l->sessions[i].serial&&hex_equal(l->sessions[i].cookie,v))found=(int)i;
            if(found>=0)return found;}
        while(*p&&*p!=';'&&*p!='\r')++p;
    }
    return -1;
}
static int csrf_ok(LanWeb *l,const Req *r,int s){
    return s>=0&&r->token&&hex_equal(l->sessions[s].csrf,r->token);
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
/* ---- verified directories ---- */
static int stopped(LanWeb *l){return lan_fs_stopped(&l->stop);}
static void close_mounts(LanWeb *l){
    for(unsigned i=0;i<STORAGE_TARGET_MAX;++i){lan_fs_close(l->mounts[i]);l->mounts[i]=-1;}
}
static void refresh_drives(LanWeb *l){
    close_mounts(l);storage_targets_locations(&l->targets);
    for(unsigned i=0;i<STORAGE_TARGET_MAX&&!stopped(l);++i)l->mounts[i]=lan_fs_mount(&l->stop,&l->targets.targets[i]);
}
static int mount_fd(LanWeb *l,const StorageTarget *t){return l->mounts[t-l->targets.targets];}
static const StorageTarget *drive_of(LanWeb *l,uint32_t id){
    const StorageTarget *t=storage_targets_find(&l->targets,id);
    if(!t||t->status!=STORAGE_STATUS_READY||stopped(l))return NULL;
    if(t->kind==STORAGE_KIND_INTERNAL&&(!l->internal_parent[0]||!l->local_dir[0]))return NULL;
    return t;
}
static uint64_t usable(LanWeb *l,const StorageTarget *t,uint64_t free_bytes){
    uint64_t reserve=storage_target_reserve(t);
    return free_bytes>reserve&&free_bytes-reserve>l->slack?free_bytes-reserve-l->slack:0;
}
static int require_space(LanWeb *l,const StorageTarget *t,int dir,uint64_t bytes,unsigned entries){
#ifdef LAN_WEB_TEST
    if(atomic_load(&test_fault_flags)&LAN_WEB_TEST_SPACE){errno=EIO;return -1;}
#endif
    return lan_fs_require_space(&l->stop,t,dir,bytes,entries,l->slack);
}
static int make_dir(LanWeb *l,const StorageTarget *t,int parent,const char *name){
    if(l->entries>=l->entries_max){errno=E2BIG;return -1;}
    if(require_space(l,t,parent,0,1)){if(errno!=ECANCELED)errno=ENOSPC;return -1;}
    if(stopped(l)||lan_fs_mkdirat(parent,name,0777))return -1;
    ++l->entries;(void)fsync(parent);return 0;
}
static int import_root(LanWeb *l,const StorageTarget *t,int create){
    int base=lan_fs_import_base(&l->stop,t,mount_fd(l,t),l->internal_parent);if(base<0)return -1;
    int fd=lan_fs_dir_at(base,LAN_WEB_IMPORT_DIR,t->dev);
    if(fd<0&&errno==ENOENT&&create&&(!make_dir(l,t,base,LAN_WEB_IMPORT_DIR)||errno==EEXIST))
        fd=lan_fs_dir_at(base,LAN_WEB_IMPORT_DIR,t->dev);
    lan_fs_close(base);return fd;
}
static int named_dir(int parent,const char *name,LanFsNode expected,int coarse){
    struct stat st;if(lan_fs_statat(parent,name,&st))return -1;
    if(!S_ISDIR(st.st_mode)||(uint64_t)st.st_dev!=expected.dev||
       (!coarse&&(uint64_t)st.st_ino!=expected.ino)){errno=ESTALE;return -1;}return 0;
}
static int open_import(int root,const Created *c){
    LanFsNode n;if(lan_fs_identify(root,&n)||n.dev!=c->root.dev||(!c->metadata&&n.ino!=c->root.ino)){errno=ESTALE;return -1;}
    int fd=lan_fs_dir_at(root,c->name,c->node.dev);if(fd<0)return -1;
    if(!c->metadata&&(lan_fs_identify(fd,&n)||!lan_fs_same(n,c->node))){lan_fs_close(fd);errno=ESTALE;return -1;}return fd;
}
static int temp_name(const char *name,const char *prefix){
    size_t off=strlen(prefix);
    return strlen(name)==off+LAN_WEB_TOKEN_HEX+sizeof(LAN_WEB_PART)-1&&!strncmp(name,prefix,off)&&
        !strcmp(name+off+LAN_WEB_TOKEN_HEX,LAN_WEB_PART)&&strspn(name+off,"0123456789abcdef")==LAN_WEB_TOKEN_HEX;
}
static void cleanup_parts(LanWeb *l){
    refresh_drives(l);unsigned removed=0;
    for(unsigned i=0;i<l->targets.count&&!stopped(l);++i){
        const StorageTarget *t=drive_of(l,l->targets.targets[i].id);if(!t)continue;
        int root=import_root(l,t,0);if(root<0)continue;
        DIR *d=lan_fs_read_dir(root,t->dev);unsigned budget=LAN_WEB_WALK_MAX,before=removed;struct dirent *e;
        while(d&&(e=lan_fs_next_entry(&l->stop,d,&budget))){
            int recover=temp_name(e->d_name,LAN_FS_RECOVER_PREFIX);struct stat st;
            if((recover||temp_name(e->d_name,LAN_FS_TEMP_PREFIX))&&!lan_fs_statat(root,e->d_name,&st)&&S_ISREG(st.st_mode)&&
               (uint64_t)st.st_dev==t->dev&&(st.st_nlink==1||(recover&&st.st_nlink==2))&&!stopped(l)&&
               !lan_fs_unlinkat(root,e->d_name,0))++removed;
        }
        if(d)closedir(d);if(removed!=before)(void)fsync(root);lan_fs_close(root);
    }
    close_mounts(l);pthread_mutex_lock(&l->lock);l->stats.parts_removed=removed;pthread_mutex_unlock(&l->lock);
}

static void drive_label(const StorageTarget *t,int lang,char *out,size_t cap){
    int b=lang==LANG_PL?I18N_LANG_PL:I18N_LANG_EN;
    if(t->kind==STORAGE_KIND_INTERNAL)snprintf(out,cap,"%s",i18n_builtin_text(b,I18N_LAN_WEB_DRIVE_INTERNAL));
    else if(t->kind==STORAGE_KIND_EXT)snprintf(out,cap,"%s",i18n_builtin_text(b,t->slot==STORAGE_EXT_SLOT_M2?I18N_LAN_WEB_DRIVE_M2:I18N_LAN_WEB_DRIVE_EXTENDED));
    else{I18nArg a=I18N_ARG_UINT("n",(unsigned)t->slot+1u);if(i18n_builtin_format(b,out,cap,I18N_LAN_WEB_DRIVE_USB,&a,1)<0)snprintf(out,cap,"USB");}
}
/* ---- API ---- */
static int complete_tree(LanWeb *l,Created *c,int game,unsigned expected);
static void api_state(LanWeb *l,int fd,int lang,uint64_t session){
    refresh_drives(l);
    Out o={(char *)l->buf,LAN_WEB_BUFFER,0,1};l->buf[0]=0;
    puts_(&o,"{\"drives\":[");int first=1;
    for(uint32_t i=0;i<l->targets.count&&i<STORAGE_TARGET_MAX;++i){
        const StorageTarget *t=drive_of(l,l->targets.targets[i].id);if(!t)continue;
        char label[64];drive_label(t,lang,label,sizeof(label));
        if(!first)puts_(&o,",");first=0;
        puts_(&o,"{\"id\":");put_u64(&o,t->id);puts_(&o,",\"label\":\"");put_json(&o,label);puts_(&o,"\",\"free\":");put_u64(&o,t->free_bytes);
        puts_(&o,",\"usable\":");put_u64(&o,usable(l,t,t->free_bytes));puts_(&o,",\"imports\":[");
        unsigned listed=0;
        int root=import_root(l,t,0);
        for(unsigned j=0;root>=0&&j<l->created_count&&!stopped(l);++j){
            Created *c=&l->created[j];
            if(c->drive!=t->id||c->session!=session||c->complete!=c->expected||c->metadata!=lan_fs_metadata(t))continue;
            int game=open_import(root,c);if(game<0)continue;
            int ready=complete_tree(l,c,game,c->expected);lan_fs_close(game);if(!ready)continue;
            puts_(&o,listed?",\"":"\"");put_json(&o,c->name);puts_(&o,"\"");++listed;
        }
        puts_(&o,"],\"ftp_imports\":[");listed=0;
        for(unsigned j=0;root>=0&&j<l->created_count&&!stopped(l);++j){
            const Created *c=&l->created[j];
            if(c->drive!=t->id||c->session||!c->complete||c->pending)continue;
            int game=open_import(root,c);if(game<0)continue;lan_fs_close(game);
            puts_(&o,listed?",\"":"\"");put_json(&o,c->name);puts_(&o,"\"");++listed;
        }
        lan_fs_close(root);puts_(&o,"]}");
    }
    puts_(&o,"],\"games\":[");
    if(stopped(l))return;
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
/* ---- imports ---- */
static Created *created_find(LanWeb *l,uint32_t drive,const char *name,uint64_t session){
    for(unsigned i=0;i<l->created_count;++i){Created *c=&l->created[i];
        if(c->drive==drive&&c->session==session&&!strcmp(c->name,name))return c;}
    return NULL;
}
static void created_free(LanWeb *l,Created *c){
    memory_free(c->subdirs);memory_free(c->files);l->manifest_slots-=c->capacity;*c=l->created[--l->created_count];
}
static Created *ftp_created(LanWeb *l,uint32_t drive,const char *path){
    size_t n=strcspn(path,"/");
    for(unsigned i=0;i<l->created_count;++i){Created *c=&l->created[i];
        if(c->drive==drive&&strlen(c->name)==n&&!strncasecmp(c->name,path,n))return c;}
    return NULL;
}
static int make_subdir(LanWeb *l,const StorageTarget *t,int parent,const char *name,Created *c,const char *rel,size_t len){
    if(!c)return make_dir(l,t,parent,name);
    if(c->dirs_created>=LAN_WEB_DIRS_MAX||len>=LAN_WEB_REL_MAX){errno=E2BIG;return -1;}
    if(c->dirs==c->dir_capacity){
        unsigned capacity=c->dir_capacity?c->dir_capacity*2u:8u;if(capacity>LAN_WEB_DIRS_MAX)capacity=LAN_WEB_DIRS_MAX;
        ManifestEntry *subdirs=memory_realloc(c->subdirs,capacity*sizeof(*subdirs));
        if(!subdirs){errno=ENOMEM;return -1;}
        c->subdirs=subdirs;c->dir_capacity=capacity;
    }
    if(make_dir(l,t,parent,name))return -1;
    ++c->dirs_created;struct stat st;
    if(lan_fs_statat(parent,name,&st))return -1;
    if(!S_ISDIR(st.st_mode)||(uint64_t)st.st_dev!=t->dev){errno=ESTALE;return -1;}
    ManifestEntry *entry=&c->subdirs[c->dirs++];entry->stamp=lan_fs_stamp(&st);
    memcpy(entry->path,rel,len);entry->path[len]=0;return 0;
}
int lan_web_ftp_mkdir(LanWeb *l,const StorageTarget *t,int parent,const char *leaf,const char *rel){
    if(!rel)return make_dir(l,t,parent,leaf);   /* common import root */
    Created *c=ftp_created(l,t->id,rel);
    const char *sub=strchr(rel,'/');
    if(sub){
        if(c&&c->session){errno=EPERM;return -1;}
        ++sub;return make_subdir(l,t,parent,leaf,c,sub,strlen(sub));
    }
    if(c){errno=EEXIST;return -1;}
    if(l->created_count>=LAN_WEB_CREATED_MAX){errno=E2BIG;return -1;}
    LanFsNode root,node;
    if(lan_fs_identify(parent,&root)||make_dir(l,t,parent,leaf))return -1;
    int game=lan_fs_dir_at(parent,leaf,t->dev);if(game<0)return -1;
    int rc=lan_fs_identify(game,&node);lan_fs_close(game);if(rc)return -1;
    c=&l->created[l->created_count++];
    *c=(Created){.drive=t->id,.root=root,.node=node,.metadata=lan_fs_metadata(t)};
    strcpy(c->name,leaf);count(l,&l->stats.folders);return 0;
}
int lan_web_ftp_temp(LanWeb *l,int root,const char *name){
    if(l->entries>=l->entries_max){errno=E2BIG;return -1;}
    if(stopped(l))return -1;
    int fd=lan_fs_openat(root,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_NONBLOCK,0666);
    if(fd>=0)++l->entries;return fd;
}
int lan_web_ftp_reserve(LanWeb *l,const StorageTarget *t,int root,const char *rel,void **entry){
    *entry=NULL;
    if(!strchr(rel,'/'))return 0;    /* standalone file, outside a game folder */
    Created *c=ftp_created(l,t->id,rel);if(!c)return 0;    /* uploads into pre-existing folders remain ordinary FTP files */
    if(c->session){errno=EPERM;return -1;}
    int game=open_import(root,c);if(game<0)return -1;lan_fs_close(game);
    if(c->complete+c->pending==c->capacity){
        unsigned extra=LAN_WEB_FILES_MAX-l->manifest_slots;
        unsigned grow=c->capacity?c->capacity:8u;if(grow>extra)grow=extra;
        if(!grow){errno=E2BIG;return -1;}
        ManifestEntry *files=memory_realloc(c->files,(c->capacity+grow)*sizeof(*files));
        if(!files){errno=ENOMEM;return -1;}c->files=files;c->capacity+=grow;l->manifest_slots+=grow;
    }
    ++c->pending;*entry=c;return 0;
}
static void record_file(LanWeb *l,Created *c,const char *path,const struct stat *st){
    if(c){
        ManifestEntry *file=&c->files[c->complete++];file->stamp=lan_fs_stamp(st);strcpy(file->path,path);
    }
    uint64_t size=(uint64_t)st->st_size;
    pthread_mutex_lock(&l->lock);++l->stats.files;
    l->stats.bytes=size>UINT64_MAX-l->stats.bytes?UINT64_MAX:l->stats.bytes+size;
    pthread_mutex_unlock(&l->lock);
}
void lan_web_ftp_stored(LanWeb *l,void *entry,const char *rel,const struct stat *st){
    Created *c=entry;if(c)--c->pending;
    if(st)record_file(l,c,c?strchr(rel,'/')+1:NULL,st);
}
static int edit_manifest(ManifestEntry *entries,unsigned *count,const char *old,const char *next,int done,int coarse,
                         const struct stat *before,const struct stat *after){
    size_t n=strlen(old),k=next?strlen(next):0;
    for(unsigned i=0;i<*count;){
        char *path=entries[i].path;size_t len=strlen(path);
        if(len<n||(coarse?strncasecmp(path,old,n):strncmp(path,old,n))||(path[n]&&path[n]!='/')){++i;continue;}
        if(next){
            char replacement[LAN_WEB_REL_MAX];
            if(k+len-n>=sizeof(replacement)){errno=E2BIG;return -1;}
            memcpy(replacement,next,k);memcpy(replacement+k,path+n,len-n+1);
            if(!lan_fs_path_check(replacement)){errno=E2BIG;return -1;}
            if(done){
                strcpy(path,replacement);
                /* The directory's inode can change on exFAT when its entry is moved. */
                if(len==n&&after&&lan_fs_same(entries[i].stamp.node,lan_fs_node(before)))entries[i].stamp.node=lan_fs_node(after);
            }
        }else if(done){entries[i]=entries[--*count];continue;}
        ++i;
    }
    return 0;
}
/* Keep file and directory records in sync with completed FTP mutations. */
int lan_web_ftp_edit(LanWeb *l,const StorageTarget *t,const char *from,const char *to,int done,
                     const struct stat *before,const struct stat *after){
    Created *c=ftp_created(l,t->id,from),*dest=to?ftp_created(l,t->id,to):NULL;
    if((c&&c->session)||(dest&&dest->session)){errno=EPERM;return -1;}
    const char *old=strchr(from,'/'),*next=to?strchr(to,'/'):NULL;
    if(to){
        int crosses_import=(old||next)?c!=dest:dest&&dest!=c;
        if(crosses_import||(c&&((old!=NULL)!=(next!=NULL)))){errno=EPERM;return -1;}
    }
    if(!c)return 0;
    if(!old){
        if(done){if(to)strcpy(c->name,to);else created_free(l,c);}return 0;
    }
    ++old;if(next)++next;
    if(edit_manifest(c->files,&c->complete,old,next,done,c->metadata,NULL,NULL))return -1;
    return edit_manifest(c->subdirs,&c->dirs,old,next,done,c->metadata,before,after);
}
static int query_number(const Req *r,const char *key,unsigned max,uint32_t *out){
    char num[12];if(!r->query||field(r->query,r->query_len,key,num,sizeof(num))||!num[0])return -1;
    unsigned long v=0;
    for(const char *p=num;*p;++p){if(*p<'0'||*p>'9')return -1;v=v*10+(unsigned)(*p-'0');if(v>max)return -1;}
    *out=(uint32_t)v;return 0;
}
static int query_drive(const Req *r,uint32_t *drive,char *name,size_t cap){
    return query_number(r,"d",255,drive)||field(r->query,r->query_len,"f",name,cap)||!lan_fs_folder_ok(name);
}
static void fs_fail(LanWeb *l,int fd,int error,int conflict){
    if(error==ENOSPC||error==EDQUOT)fail(l,fd,507,"space");
    else if(error==E2BIG)fail(l,fd,429,"busy");
    else if(error==EEXIST||error==ENOTDIR||error==ELOOP||error==EMLINK)fail(l,fd,409,conflict?"add_exists":"exists");
    else fail(l,fd,500,"failed");
}
static void api_folder(LanWeb *l,int fd,const Req *r,uint64_t session){
    uint32_t id,expected;char name[LAN_WEB_NAME_MAX+1];
    if(query_drive(r,&id,name,sizeof(name))||query_number(r,"n",UINT32_MAX,&expected)||!expected){fail(l,fd,400,"name");return;}
    if(l->created_count>=LAN_WEB_CREATED_MAX||expected>LAN_WEB_FILES_MAX-l->manifest_slots){fail(l,fd,429,"busy");return;}
    refresh_drives(l);const StorageTarget *t=drive_of(l,id);if(!t){fail(l,fd,404,"drive");return;}
    ManifestEntry *files=memory_alloc((size_t)expected*sizeof(*files));if(!files){fail(l,fd,503,"busy");return;}
    int root=import_root(l,t,1),game=-1;LanFsNode base,created;
    if(root>=0&&!lan_fs_identify(root,&base)&&!make_dir(l,t,root,name))game=lan_fs_dir_at(root,name,t->dev);
    int rc=game<0||lan_fs_identify(game,&created);
    lan_fs_close(game);lan_fs_close(root);
    if(rc){int e=errno;memory_free(files);fs_fail(l,fd,e,0);return;}
    Created *c=&l->created[l->created_count++];
    *c=(Created){.drive=id,.session=session,.root=base,.node=created,.files=files,.expected=expected,.capacity=expected,
                 .metadata=lan_fs_metadata(t)};
    memcpy(c->name,name,strlen(name)+1);l->manifest_slots+=expected;
    count(l,&l->stats.folders);ok_json(l,fd,201);
}
/* Lookup by components from the verified import directory. Filesystem comparison rules apply to names. */
static int file_parent(LanWeb *l,const StorageTarget *t,int game,const char *rel,Created *create,char leaf[LAN_WEB_NAME_MAX+1]){
    int fd=lan_fs_dir_at(game,".",t->dev);if(fd<0)return -1;
    for(const char *p=rel;;){
        const char *slash=strchr(p,'/');
        if(!slash){strcpy(leaf,p);return fd;}
        size_t n=(size_t)(slash-p);memcpy(leaf,p,n);leaf[n]=0;
        int child=stopped(l)?-1:lan_fs_dir_at(fd,leaf,t->dev);
        if(child<0&&errno==ENOENT&&create&&(!make_subdir(l,t,fd,leaf,create,rel,(size_t)(slash-rel))||errno==EEXIST))
            child=lan_fs_dir_at(fd,leaf,t->dev);
        lan_fs_close(fd);fd=child;if(fd<0)return -1;p=slash+1;
    }
}
static void set_uploading(LanWeb *l,int on){pthread_mutex_lock(&l->lock);l->stats.uploading=on;pthread_mutex_unlock(&l->lock);}
static int upload_body(LanWeb *l,const StorageTarget *t,int fd,const Req *r,int out,int parent,uint64_t start){
    uint64_t left=(uint64_t)r->length,got=0,last_probe=0,window_bytes=0,window=start+l->grace_ms,idle=start+l->idle_ms;
    uint64_t end=window+left*1000u/LAN_WEB_UPLOAD_RATE;
    size_t have=r->extra<left?r->extra:(size_t)left,at=0;
    if(have)memcpy(l->buf,l->head+r->head_len,have);
    for(;;){
        if(stopped(l))return -1;
        uint64_t now=np_milliseconds();
        if(now>=end){errno=ETIMEDOUT;return -1;}
        if(!left)break;
        if(now>=idle){errno=ETIMEDOUT;return -1;}
        if(now>=window){
            if(got+have-window_bytes<(uint64_t)LAN_WEB_UPLOAD_RATE*l->grace_ms/1000u){errno=ETIMEDOUT;return -1;}
            window=now+l->grace_ms;window_bytes=got+have;
        }
        if(got-last_probe>=SPACE_RECHECK){
            if(require_space(l,t,parent,left,1)){if(errno!=ECANCELED)errno=ENOSPC;return -1;}last_probe=got;
        }
        if(have){
            ssize_t k=write(out,l->buf+at,have);
            if(k<0&&errno==EINTR)continue;
            if(k<=0){if(!k)errno=EIO;return -1;}
            left-=(size_t)k;got+=(size_t)k;have-=(size_t)k;at+=(size_t)k;
            continue;
        }
        size_t want=left<LAN_WEB_BUFFER?(size_t)left:LAN_WEB_BUFFER;
        int k=np_recv(fd,l->buf,want);
        if(k>0){have=(size_t)k;at=0;idle=np_milliseconds()+l->idle_ms;continue;}
        if(k==0||!np_retry_error(np_error())){errno=ECONNRESET;return -1;}
        usleep(1000);
    }
    if(fsync(out))return -1;
    if(stopped(l))return -1;
    if(np_milliseconds()>=end){errno=ETIMEDOUT;return -1;}
    return 0;
}
static int manifest_cmp(const void *va,const void *vb){
    const ManifestEntry *a=va,*b=vb;return strcmp(a->path,b->path);
}
static int current_mount(LanWeb *l,const StorageTarget *t){
    return lan_fs_current_mount(&l->stop,t,mount_fd(l,t));
}
#ifdef LAN_WEB_TEST
static atomic_uint test_waiting;
/* Hold the worker like an in-flight media call until the harness releases it. */
static void test_pause(unsigned bit){
    if(!(atomic_load(&test_fault_flags)&bit))return;
    atomic_store(&test_waiting,bit);
    while(atomic_load(&test_fault_flags)&bit)usleep(1000);
    atomic_store(&test_waiting,0);
}
unsigned lan_web_test_waiting(void){return atomic_load(&test_waiting);}
#endif
static void api_file(LanWeb *l,int fd,const Req *r,uint64_t session){
    uint64_t start=np_milliseconds();uint32_t id;char name[LAN_WEB_NAME_MAX+1],rel[LAN_WEB_REL_MAX];
    if(query_drive(r,&id,name,sizeof(name))||field(r->query,r->query_len,"p",rel,sizeof(rel))||!lan_web_path_check(rel)){
        count(l,&l->stats.failed_uploads);fail(l,fd,400,"name");return;}
    if(r->length<0){count(l,&l->stats.failed_uploads);fail(l,fd,411,"failed");return;}
    Created *c=created_find(l,id,name,session);if(!c){count(l,&l->stats.failed_uploads);fail(l,fd,403,"name");return;}
    if(c->complete>=c->expected){count(l,&l->stats.failed_uploads);fail(l,fd,409,"exists");return;}
    refresh_drives(l);const StorageTarget *t=drive_of(l,id);if(!t){count(l,&l->stats.failed_uploads);fail(l,fd,404,"drive");return;}
    char leaf[LAN_WEB_NAME_MAX+1],temp[TEMP_NAME_N]="";struct stat st;LanFsNode temporary={0},parent_node,live_node;
    int root=import_root(l,t,0),game=-1,parent=-1,out=-1,live=-1,error=0,owns_temp=0;
    if(root<0||(game=open_import(root,c))<0)goto failed;
    if(require_space(l,t,game,(uint64_t)r->length,1)){if(errno!=ECANCELED)errno=ENOSPC;goto failed;}
    parent=file_parent(l,t,game,rel,c,leaf);
    if(parent<0||lan_fs_identify(parent,&parent_node)||lan_fs_absent(parent,leaf))goto failed;
    if(require_space(l,t,parent,(uint64_t)r->length,1)){if(errno!=ECANCELED)errno=ENOSPC;goto failed;}
    char random[LAN_WEB_TOKEN_HEX+1];if(random_hex(random,LAN_WEB_TOKEN_HEX)){errno=EIO;goto failed;}
    snprintf(temp,sizeof(temp),"%s%s%s",LAN_FS_RECOVER_PREFIX,random,LAN_WEB_PART);
    if((out=lan_web_ftp_temp(l,root,temp))<0)goto failed;
    if(fstat(out,&st))goto failed;
    temporary=lan_fs_node(&st);owns_temp=1;
    if(!S_ISREG(st.st_mode)||temporary.dev!=t->dev||st.st_nlink!=1){errno=ESTALE;goto failed;}
    set_uploading(l,1);
    if(upload_body(l,t,fd,r,out,parent,start)||fstat(out,&st))goto failed;
    if(close(out)){out=-1;goto failed;}out=-1;
#ifdef LAN_WEB_TEST
    test_pause(LAN_WEB_TEST_BEFORE_FILE);
#endif
    /* Reopen the named tree before publishing, so a moved or swapped parent cannot redirect the file. */
    if(current_mount(l,t))goto failed;
    live=import_root(l,t,0);int live_game=live>=0?open_import(live,c):-1;lan_fs_close(live);
    live=live_game>=0?file_parent(l,t,live_game,rel,0,leaf):-1;lan_fs_close(live_game);
    if(live<0||lan_fs_identify(live,&live_node))goto failed;
    if(!lan_fs_same(live_node,parent_node)||!lan_fs_same_staged(t,root,temp,&st)){errno=ESTALE;goto failed;}
    if(require_space(l,t,parent,0,1)){if(errno!=ECANCELED)errno=ENOSPC;goto failed;}
    struct stat published;
    if((uint64_t)st.st_size!=(uint64_t)r->length){errno=ESTALE;goto failed;}
    if(lan_fs_publish_file(&l->stop,t,root,temp,parent,leaf,&st,&published,&owns_temp))goto failed;
    record_file(l,c,rel,&published);
    (void)fsync(parent);(void)fsync(root);
    goto done;
failed:
    error=errno?errno:EIO;count(l,&l->stats.failed_uploads);
done:
    lan_fs_close(out);
    if(owns_temp&&lan_fs_same_file(root,temp,temporary))(void)lan_fs_unlinkat(root,temp,0);
    lan_fs_close(live);lan_fs_close(parent);lan_fs_close(game);lan_fs_close(root);set_uploading(l,0);
    if(!error)ok_json(l,fd,201);
    else if(error==ETIMEDOUT)fail(l,fd,408,"failed");
    else if(error!=ECANCELED&&error!=ECONNRESET)fs_fail(l,fd,error,0);
}
static const ManifestEntry *manifest_find(const ManifestEntry *entries,unsigned count,const char *path){
    unsigned lo=0,hi=count;
    while(lo<hi){unsigned mid=lo+(hi-lo)/2;if(strcmp(entries[mid].path,path)<0)lo=mid+1;else hi=mid;}
    return lo<count&&!strcmp(entries[lo].path,path)?&entries[lo]:NULL;
}
static int validate_tree(LanWeb *l,const Created *c,int dir,char path[LAN_WEB_REL_MAX],size_t len,unsigned depth,
                         unsigned *budget,unsigned *found,unsigned *dirs){
    DIR *d=lan_fs_read_dir(dir,c->node.dev);if(!d)return -1;
    struct dirent *e;int rc=-1;
    for(;;){
#ifdef LAN_WEB_TEST
        if(*found)test_pause(LAN_WEB_TEST_IN_WALK);
        if(*found&&(atomic_load(&test_fault_flags)&LAN_WEB_TEST_READDIR)){errno=EIO;break;}
#endif
        e=lan_fs_next_entry(&l->stop,d,budget);if(!e){rc=errno?-1:0;break;}
        size_t n=strlen(e->d_name);struct stat st;
#ifdef LAN_WEB_TEST
        if(atomic_load(&test_fault_flags)&LAN_WEB_TEST_STAT){errno=EIO;break;}
#endif
        if(!lan_web_name_check(e->d_name,n)||len+n>=LAN_WEB_REL_MAX||
           lan_fs_statat(dir,e->d_name,&st)||(uint64_t)st.st_dev!=c->node.dev)break;
        memcpy(path+len,e->d_name,n+1);
        if(S_ISDIR(st.st_mode)){
            if(depth+1>=LAN_WEB_DEPTH_MAX||len+n+1>=LAN_WEB_REL_MAX)break;
            const ManifestEntry *entry=manifest_find(c->subdirs,c->dirs,path);
            int exact=c->metadata==LAN_FS_METADATA_EXACT;
            if(!entry||(exact&&!lan_fs_same(entry->stamp.node,lan_fs_node(&st))))break;
            path[len+n]='/';path[len+n+1]=0;
            int child=lan_fs_dir_at(dir,e->d_name,c->node.dev);if(child<0)break;
            LanFsNode actual;int bad=(exact&&(lan_fs_identify(child,&actual)||!lan_fs_same(actual,entry->stamp.node)))||
                validate_tree(l,c,child,path,len+n+1,depth+1,budget,found,dirs);
            lan_fs_close(child);if(bad)break;++*dirs;
        }else{
            const ManifestEntry *f=manifest_find(c->files,c->complete,path);
            if(!S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_size<0||!f||
               !lan_fs_same_stamp(f->stamp,lan_fs_stamp(&st),c->metadata))break;
            ++*found;
        }
    }
    closedir(d);return rc;
}
static int complete_tree(LanWeb *l,Created *c,int game,unsigned expected){
    if(!expected||c->pending||c->complete!=expected)return 0;
    qsort(c->files,c->complete,sizeof(*c->files),manifest_cmp);
    if(c->dirs)qsort(c->subdirs,c->dirs,sizeof(*c->subdirs),manifest_cmp);
    unsigned budget=LAN_WEB_ENTRIES_MAX,found=0,dirs=0;char path[LAN_WEB_REL_MAX];
    return !validate_tree(l,c,game,path,0,0,&budget,&found,&dirs)&&found==expected&&dirs==c->dirs;
}
/* The library chooses the byte-order first case variant of Games. An invalid or unreadable chosen entry fails closed. */
static int games_root(LanWeb *l,const StorageTarget *t,char best[256]){
    return lan_fs_games_root(&l->stop,mount_fd(l,t),t->dev,best);
}
static int key_in_root(LanWeb *l,int dir,int kind,const char *wanted){
    DIR *d=lan_fs_read_dir(dir,0);if(!d)return -1;
    unsigned budget=LAN_WEB_WALK_MAX;int found=0;struct dirent *e;char key[LOCAL_KEY_MAX];
    while((e=lan_fs_next_entry(&l->stop,d,&budget))){
        if(!local_games_key(kind,e->d_name,key,sizeof(key))&&!storage_name_compare_fold(key,wanted)){found=1;break;}
    }
    if(!found&&errno)found=-1;closedir(d);return found;
}
static int known_key(LanWeb *l,const char *wanted){
    if(!l->internal_parent[0])return 0;   /* no persistent registry configured */
    int base=lan_fs_absolute_dir(&l->stop,l->internal_parent,NULL);if(base<0)return -1;
    int fd=lan_fs_openat(base,LOCAL_REGISTRY_FILE,O_RDONLY|O_NOFOLLOW|O_NONBLOCK,0);
    if(fd<0){int rc=errno==ENOENT?0:-1;lan_fs_close(base);return rc;}
    LanFsNode root;struct stat st;
    int rc=lan_fs_identify(base,&root)||fstat(fd,&st)||(uint64_t)st.st_dev!=root.dev?-1:local_registry_contains_fd(fd,wanted,&l->stop);
    lan_fs_close(fd);lan_fs_close(base);return rc;
}
static int collision(LanWeb *l,int kind,int local,const char *name){
    char wanted[LOCAL_KEY_MAX];if(local_games_key(kind,name,wanted,sizeof(wanted)))return -1;
    if(kind==LOCAL_ROOT_DATA){int rc=key_in_root(l,local,kind,wanted);if(rc)return rc;}
    else for(unsigned i=0;i<l->targets.count;++i){
        const StorageTarget *t=&l->targets.targets[i];if(!storage_kind_drive(t->kind))continue;
        if(t->status==STORAGE_STATUS_IO_ERROR||stopped(l))return -1;
        if(!storage_target_listable(t))continue;
        char best[256];int dir=games_root(l,t,best);
        if(dir<0){if(errno!=ENOENT)return -1;continue;}
        int rc=key_in_root(l,dir,kind,wanted);lan_fs_close(dir);if(rc)return rc;
    }
    return known_key(l,wanted);
}
static void api_add(LanWeb *l,int fd,const Req *r,uint64_t session){
    uint32_t id;char name[LAN_WEB_NAME_MAX+1],best[256];
    if(query_drive(r,&id,name,sizeof(name))){fail(l,fd,400,"name");return;}
    Created *c=created_find(l,id,name,session);if(!c)c=created_find(l,id,name,0);
    if(!c){fail(l,fd,404,"drive");return;}
    uint32_t expected=c->expected;
    if((!c->session&&query_number(r,"n",LAN_WEB_FILES_MAX,&expected))||!expected||c->complete!=expected){
        fail(l,fd,409,"partial");return;}
    refresh_drives(l);const StorageTarget *t=drive_of(l,id);if(!t){fail(l,fd,404,"drive");return;}
    int root=import_root(l,t,0),game=-1,dest=-1,error=0,partial=0;
    int kind=t->kind==STORAGE_KIND_INTERNAL?LOCAL_ROOT_DATA:LOCAL_ROOT_USB;
    if(root<0||(game=open_import(root,c))<0)goto failed;
    if(kind==LOCAL_ROOT_DATA){
        LanFsNode n;dest=lan_fs_absolute_dir(&l->stop,l->local_dir,NULL);if(dest<0||lan_fs_identify(dest,&n))goto failed;
        if(n.dev!=t->dev){errno=EXDEV;goto failed;}
    }
    int rc=collision(l,kind,dest,name);
    if(rc){errno=rc>0?EEXIST:EIO;goto failed;}
    if(c->metadata!=lan_fs_metadata(t)||!complete_tree(l,c,game,expected)){partial=1;goto done;}
    if(kind==LOCAL_ROOT_USB){
        dest=games_root(l,t,best);
        if(dest<0&&errno==ENOENT&&!make_dir(l,t,mount_fd(l,t),LOCAL_GAMES_DIR)){
            memcpy(best,LOCAL_GAMES_DIR,sizeof(LOCAL_GAMES_DIR));dest=lan_fs_dir_at(mount_fd(l,t),best,t->dev);}
        if(dest<0)goto failed;
    }
    if(require_space(l,t,dest,0,1)){if(errno!=ECANCELED)errno=ENOSPC;goto failed;}
    LanFsNode destination;if(lan_fs_identify(dest,&destination))goto failed;
    if(kind==LOCAL_ROOT_USB&&named_dir(mount_fd(l,t),best,destination,c->metadata))goto failed;
    if(current_mount(l,t))goto failed;
    int live=import_root(l,t,0);LanFsNode import;if(live<0)goto failed;
    rc=lan_fs_identify(live,&import);lan_fs_close(live);
    if(rc||import.dev!=c->root.dev||(!c->metadata&&import.ino!=c->root.ino)){errno=ESTALE;goto failed;}
    if(named_dir(root,c->name,c->node,c->metadata)||lan_fs_rename(&l->stop,root,c->name,dest,name))goto failed;
    (void)fsync(dest);(void)fsync(root);
    created_free(l,c);count(l,&l->stats.adds);if(l->rescan)(void)l->rescan(l->ctx);
    goto done;
failed:
    error=errno?errno:EIO;
done:
    lan_fs_close(dest);lan_fs_close(game);lan_fs_close(root);
    if(partial)fail(l,fd,409,"partial");
    else if(error)fs_fail(l,fd,error,1);
    else ok_json(l,fd,200);
}

/* One counter for both listeners. The lock also protects the console's lockout snapshot. */
static uint64_t pair_until(LanWeb *l,uint64_t now){
    if(l->locked_until&&now>=l->locked_until){l->locked_until=0;l->stats.locked=0;}
    return l->locked_until;
}
int lan_web_ftp_pair(LanWeb *l,const char *code,int account_ok){
    char candidate[LAN_WEB_CODE_DIGITS]={0};
    size_t n=strnlen(code,LAN_WEB_CODE_DIGITS+1u);if(n==sizeof(candidate))memcpy(candidate,code,n);
    unsigned diff=!account_ok||(n!=sizeof(candidate));
    for(unsigned i=0;i<sizeof(candidate);++i)diff|=(unsigned)(candidate[i]^l->code[i]);
    wipe(candidate,sizeof(candidate));
    pthread_mutex_lock(&l->lock);
    uint64_t now=np_milliseconds();int result=LAN_FTP_PAIR_LOCKED;
    if(!pair_until(l,now)){
        result=diff?LAN_FTP_PAIR_DENIED:LAN_FTP_PAIR_OK;
        if(!diff)l->tries=0;
        else {
            ++l->stats.bad_codes;
            if(++l->tries>=LAN_WEB_TRIES){
                l->tries=0;l->locked_until=now+l->lock_ms;l->stats.locked=1;++l->stats.lockouts;
                result=LAN_FTP_PAIR_LOCKED;
            }
        }
    }
    pthread_mutex_unlock(&l->lock);return result;
}
static void api_login(LanWeb *l,int fd,const Req *r,uint64_t end){
    uint64_t now=np_milliseconds();
    pthread_mutex_lock(&l->lock);uint64_t until=pair_until(l,now);pthread_mutex_unlock(&l->lock);
    if(until){char extra[48];snprintf(extra,sizeof(extra),"Retry-After: %llu\r\n",(unsigned long long)((until-now)/1000u+1u));
        respond(l,fd,429,NULL,extra,"{\"error\":\"locked\"}",18);return;}
    if(r->length<0){fail(l,fd,411,"code");return;}
    if(r->length>(int64_t)LAN_WEB_BODY_MAX){count(l,&l->stats.bad_requests);fail(l,fd,413,"code");return;}
    char body[LAN_WEB_BODY_MAX+1],code[16]={0};
    if(small_body(l,fd,r,body,end)){count(l,&l->stats.bad_requests);fail(l,fd,408,"code");return;}
    int shape=!field(body,(size_t)r->length,"code",code,sizeof(code));
    int auth=lan_web_ftp_pair(l,code,shape);
    wipe(body,sizeof(body));wipe(code,sizeof(code));
    if(auth!=LAN_FTP_PAIR_OK){
        if(auth==LAN_FTP_PAIR_LOCKED)respond(l,fd,429,NULL,NULL,"{\"error\":\"locked\"}",18);else fail(l,fd,403,"code");
        return;
    }
    /* right code: a new session (the oldest one goes when all are taken) */
    unsigned slot=0;
    for(unsigned i=0;i<LAN_WEB_SESSIONS;++i){if(!l->sessions[i].serial){slot=i;break;}if(l->sessions[i].serial<l->sessions[slot].serial)slot=i;}
    Session s={0};int bad=random_hex(s.cookie,LAN_WEB_TOKEN_HEX)||random_hex(s.csrf,LAN_WEB_TOKEN_HEX);
    if(bad){wipe(&s,sizeof(s));fail(l,fd,500,"failed");return;}
    s.serial=++l->session_serial;l->sessions[slot]=s;count(l,&l->stats.pairings);
    char extra[128],body2[64];
    snprintf(extra,sizeof(extra),"Set-Cookie: pcgl=%s; Path=/; HttpOnly; SameSite=Strict\r\n",s.cookie);
    int n=snprintf(body2,sizeof(body2),"{\"token\":\"%s\"}",s.csrf);
    respond(l,fd,200,NULL,extra,body2,n>0?(size_t)n:0);wipe(extra,sizeof(extra));wipe(body2,sizeof(body2));wipe(&s,sizeof(s));
}
/* One request. */
static void serve(LanWeb *l,int fd,uint64_t accepted){
    uint64_t end=accepted+l->read_ms;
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
    if(!csrf_ok(l,&r,s)){count(l,&l->stats.unauthorized);fail(l,fd,403,"unauthorized");return;}
    uint64_t session=l->sessions[s].serial;
    if(get&&path_is(&r,"/api/session")){char b[64];int n=snprintf(b,sizeof(b),"{\"token\":\"%s\"}",l->sessions[s].csrf);
        respond(l,fd,200,NULL,NULL,b,n>0?(size_t)n:0);wipe(b,sizeof(b));return;}
    if(get&&path_is(&r,"/api/state")){
        if(lan_fs_try_write()){fail(l,fd,429,"busy");return;}
        api_state(l,fd,lang,session);lan_fs_end_write();return;
    }
    if(get){fail(l,fd,404,"not_found");return;}
    int folder=post&&path_is(&r,"/api/folder"),add=post&&path_is(&r,"/api/add"),file=put_&&path_is(&r,"/api/file");
    if(folder||add||file){
        if(lan_fs_try_write()){fail(l,fd,429,"busy");return;}
        if(atomic_load(&l->ftp_writers))fail(l,fd,429,"busy");
        else if(folder)api_folder(l,fd,&r,session);
        else if(add)api_add(l,fd,&r,session);
        else api_file(l,fd,&r,session);
        lan_fs_end_write();return;
    }
    fail(l,fd,post||put_?404:405,"not_found");
}
/* Reads what the client still sends (up to 100 ms, 64 KiB) before the close, so an early answer is not lost to a reset. */
static void drain(LanWeb *l,int fd){
    unsigned char sink[1024];size_t total=0;uint64_t end=np_milliseconds()+100;
    while(total<65536u&&np_milliseconds()<end&&!atomic_load(&l->stop)){int k=np_recv(fd,sink,sizeof(sink));if(k>0){total+=(size_t)k;continue;}if(!k||!np_retry_error(np_error()))break;usleep(2000);}
}
/* The listener lock is held only across nonblocking socket operations. An owner
 * can close it while the worker is in a filesystem call or handling a request. */
static void close_listener(LanWeb *l){
    if(l->fd>=0){np_close(l->fd);l->fd=-1;}
}
static void *run(void *arg){
    LanWeb *l=arg;
    lan_fs_begin_write();cleanup_parts(l);lan_fs_end_write();   /* connections wait in the backlog meanwhile */
    atomic_store(&l->ready,1);
    while(!atomic_load(&l->stop)){
        uint32_t peer=0;pthread_mutex_lock(&l->lock);
        int c=stopped(l)?-1:np_accept_timeout(l->fd,0,&peer,&l->stop),e=errno;
        pthread_mutex_unlock(&l->lock);
        if(c<0){if(e==EAGAIN){usleep(ACCEPT_SLEEP_US);continue;}if(e==ECANCELED)break;
            pthread_mutex_lock(&l->lock);l->stats.error=e?e:EIO;pthread_mutex_unlock(&l->lock);break;}
        uint64_t accepted=np_milliseconds();if(stopped(l)){np_close(c);break;}
        count(l,&l->stats.connections);
        if(!allowed(peer)||(peer>>8)!=(l->anchor>>8)){count(l,&l->stats.refused);np_close(c);continue;}   /* no answer at all */
        serve(l,c,accepted);close_mounts(l);drain(l,c);np_close(c);wipe(l->head,sizeof(l->head));
    }
    pthread_mutex_lock(&l->lock);close_listener(l);pthread_mutex_unlock(&l->lock);close_mounts(l);
    pthread_mutex_lock(&l->lock);l->stats.finished=1;pthread_mutex_unlock(&l->lock);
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
    l->grace_ms=LAN_WEB_UPLOAD_GRACE_MS;l->entries_max=LAN_WEB_ENTRIES_MAX;
    atomic_init(&l->ready,0);atomic_init(&l->ftp_writers,0);
    for(unsigned i=0;i<STORAGE_TARGET_MAX;++i)l->mounts[i]=-1;
#ifdef LAN_WEB_TEST
    if(test_grace_ms)l->grace_ms=test_grace_ms;if(test_entries_max)l->entries_max=test_entries_max;
#endif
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
    memcpy(l->ip,ip,sizeof(l->ip));l->ftp_first=first+LAN_WEB_PORTS;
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
int lan_web_enable_ftp(LanWeb *l){
    if(!l){errno=EINVAL;return -1;}if(l->ftp)return 0;
    LanFtpConfig c={l->ip,l->internal_parent,l->local_dir,l->anchor,l->ftp_first,l->slack,&l->ready,&l->ftp_writers,l};
    l->ftp=lan_ftp_start(&c);return l->ftp?0:-1;
}
void lan_web_ftp_address(LanWeb *l,char *out,size_t cap){
    if(!out||!cap)return;out[0]=0;if(!l)return;
    LanFtpStats st;lan_ftp_stats(l->ftp,&st);
    if(st.port&&!st.error&&!st.finished){int n=snprintf(out,cap,"ftp://%s:%u",l->ip,st.port);if(n<0||(size_t)n>=cap)out[0]=0;}
}
int lan_web_state(LanWeb *l){
    LanWebStats s;lan_web_stats(l,&s);return s.error?LAN_WEB_FAILED:!l||s.finished?LAN_WEB_STOPPED:LAN_WEB_RUNNING;
}
void lan_web_stats(LanWeb *l,LanWebStats *out){
    if(!out)return;memset(out,0,sizeof(*out));if(!l)return;pthread_mutex_lock(&l->lock);
    (void)pair_until(l,np_milliseconds());
    *out=l->stats;pthread_mutex_unlock(&l->lock);
    LanFtpStats ftp;lan_ftp_stats(l->ftp,&ftp);
    out->ftp_uploading=ftp.uploading;
    out->stopping=atomic_load(&l->stop);if(l->ftp&&!ftp.finished)out->finished=0;

}
void lan_web_request_stop(LanWeb *l){
    if(!l)return;lan_ftp_request_stop(l->ftp);atomic_store(&l->stop,1);
    pthread_mutex_lock(&l->lock);close_listener(l);pthread_mutex_unlock(&l->lock);
}
void lan_web_stop(LanWeb *l){
    if(!l)return;lan_web_request_stop(l);pthread_join(l->thread,NULL);lan_ftp_stop(l->ftp);pthread_mutex_destroy(&l->lock);
    while(l->created_count)created_free(l,&l->created[l->created_count-1]);
    memory_free(l->buf);wipe(l,sizeof(*l));memory_free(l);
}
