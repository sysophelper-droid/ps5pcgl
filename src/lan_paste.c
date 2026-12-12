/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): One-time LAN page for pasting a login code from a phone | Jednorazowa strona w sieci lokalnej do wklejenia kodu logowania z telefonu */
/* One-time LAN page (lan_paste.h, docs/research/GOG_DESIGN.md 1.4). One thread, one connection at a time, HTTP/1.1
 * without keep-alive. Every answer is a fixed page: the pasted text, the token and the phone's address are never echoed,
 * logged or kept after the check. */
#include "lan_paste.h"
#include "i18n.h"
#include "net_platform.h"
#include "memory_budget.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#define ACCEPT_SLICE_MS 200u
#define PAGE_PART 2048u
struct LanPaste {
    pthread_t thread;pthread_mutex_t lock;atomic_int stop,cancel;
    int fd,state;uint32_t anchor;LanPasteStats stats;uint64_t expires_ms;unsigned read_ms;
    LanPasteCheck check;void *ctx;
    char token[LAN_PASTE_TOKEN_CHARS+1],login[LAN_PASTE_LOGIN_URL_MAX];
    char head[LAN_PASTE_HEADER_MAX+1];unsigned char body[LAN_PASTE_BODY_MAX+1];char text[LAN_PASTE_BODY_MAX+1];
    /* the pages, composed once at the start (pages_make) */
    char page_head[PAGE_PART],page_form_a[PAGE_PART],page_form_b[PAGE_PART],page_done[PAGE_PART/2],page_later[PAGE_PART/2],
         page_locked[PAGE_PART/2],note_rejected[PAGE_PART/2],note_input[PAGE_PART/2];
};
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
#ifdef LAN_PASTE_TEST
static char test_bind[16],test_anchor[16];static unsigned test_ttl_ms,test_read_ms,test_port;
void lan_paste_test_config(const char *bind_ip,const char *anchor_ip,unsigned ttl_ms,unsigned read_ms,unsigned port){
    snprintf(test_bind,sizeof(test_bind),"%s",bind_ip?bind_ip:"");snprintf(test_anchor,sizeof(test_anchor),"%s",anchor_ip?anchor_ip:"");
    test_ttl_ms=ttl_ms;test_read_ms=read_ms;test_port=port;}
#endif
int lan_paste_private(uint32_t ip){
    return (ip>>24)==10||(ip>>20)==((172u<<4)|1u)||(ip>>16)==((192u<<8)|168u)||(ip>>16)==((169u<<8)|254u);
}
static int allowed(uint32_t ip){
#ifdef LAN_PASTE_TEST
    if((ip>>24)==127)return 1;   /* loopback only in tests */
#endif
    return lan_paste_private(ip);
}
static void set_state(LanPaste *l,int s){pthread_mutex_lock(&l->lock);l->state=s;pthread_mutex_unlock(&l->lock);}
static void count(LanPaste *l,unsigned *field){pthread_mutex_lock(&l->lock);++*field;pthread_mutex_unlock(&l->lock);}
/* ---- pages ----
 * Fixed markup with texts of the built-in Polish or English catalogue (keys lan.*: protected, a language file never
 * replaces them), language of the UI when the page starts (i18n_builtin_language: the GOG login runs on the account
 * thread). Every text is HTML-escaped; no input is ever written into a page. */
static const char page_style[]="<head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>PS5 PC Game Launcher</title><style>body{font-family:sans-serif;margin:24px;max-width:560px;background:#111;color:#eee}"
    "a.b,button{display:block;width:100%;padding:14px;margin:12px 0;font-size:18px;text-align:center;border-radius:8px;border:0;"
    "background:#7a3ff2;color:#fff;text-decoration:none}textarea{width:100%;height:110px;font-size:15px;box-sizing:border-box}"
    ".w{color:#fc6}.m{color:#aaa;font-size:14px}</style></head><body><h2>";
/* Where the phone's browser lands after the GOG login (a parameter: a translation never holds an address). */
static const char gog_success[]="https://embed.gog.com/on_login_success";
typedef struct {char *out;size_t cap,n;int fits;} Page;
static void put(Page *p,const char *s){size_t k=strlen(s);if(!p->fits||p->n+k>=p->cap){p->fits=0;return;}memcpy(p->out+p->n,s,k);p->n+=k;p->out[p->n]=0;}
/* & < > " ' as entities: safe in element text and in a quoted attribute. */
static void put_text(Page *p,const char *s){
    char one[2]={0};
    for(;*s;++s){const char *e=*s=='&'?"&amp;":*s=='<'?"&lt;":*s=='>'?"&gt;":*s=='"'?"&quot;":*s=='\''?"&#39;":NULL;
        if(e)put(p,e);else{one[0]=*s;put(p,one);}}
}
static int compose(char *out,size_t cap,const char *const *parts,unsigned count){
    Page p={out,cap,0,cap>0};if(cap)out[0]=0;
    for(unsigned i=0;i<count;++i){if(i%2)put_text(&p,parts[i]);else put(&p,parts[i]);}   /* odd parts are texts */
    return p.fits?0:-1;
}
#ifdef LAN_PASTE_TEST
size_t lan_paste_test_escape(const char *text,char *out,size_t capacity){
    Page p={out,capacity,0,capacity>0};if(capacity)out[0]=0;put_text(&p,text?text:"");return p.fits?p.n:0;
}
#endif
static int pages_make(LanPaste *l){
    int lang=i18n_builtin_language()==I18N_LANG_PL?I18N_LANG_PL:I18N_LANG_EN;
#define L(key) i18n_builtin_text(lang,(key))
    char step2[512];I18nArg a=I18N_ARG_STR("address",gog_success);
    if(i18n_builtin_format(lang,step2,sizeof(step2),I18N_LAN_PAGE_STEP2,&a,1)<0)return -1;
    const char *head[]={lang==I18N_LANG_PL?"<!doctype html><html lang=\"pl\">":"<!doctype html><html lang=\"en\">",
        "",page_style,L(I18N_LAN_PAGE_TITLE),"</h2>"};
    const char *form_a[]={"<p>",L(I18N_LAN_PAGE_STEP1),"</p><a class=\"b\" target=\"_blank\" rel=\"noreferrer noopener\" href=\""};
    const char *form_b[]={"\">",L(I18N_LAN_PAGE_SIGN_IN),"</a><p>",step2,"</p><form method=\"post\">"
        "<textarea name=\"v\" maxlength=\"2000\" autocomplete=\"off\" placeholder=\"",L(I18N_LAN_PAGE_PLACEHOLDER),
        "\"></textarea><button type=\"submit\">",L(I18N_LAN_PAGE_SEND),"</button></form><p class=\"m\">",L(I18N_LAN_PAGE_NOTE),
        "</p></body></html>"};
    const char *done[]={"<p>",L(I18N_LAN_PAGE_DONE),"</p></body></html>"};
    const char *later[]={"<p class=\"w\">",L(I18N_LAN_PAGE_LATER),"</p></body></html>"};
    const char *locked[]={"<p class=\"w\">",L(I18N_LAN_PAGE_LOCKED),"</p></body></html>"};
    const char *rejected[]={"<p class=\"w\">",L(I18N_LAN_PAGE_REJECTED),"</p>"};
    const char *input[]={"<p class=\"w\">",L(I18N_LAN_PAGE_INPUT),"</p>"};
#undef L
    return compose(l->page_head,sizeof(l->page_head),head,5)||compose(l->page_form_a,sizeof(l->page_form_a),form_a,3)||
        compose(l->page_form_b,sizeof(l->page_form_b),form_b,11)||compose(l->page_done,sizeof(l->page_done),done,3)||
        compose(l->page_later,sizeof(l->page_later),later,3)||compose(l->page_locked,sizeof(l->page_locked),locked,3)||
        compose(l->note_rejected,sizeof(l->note_rejected),rejected,3)||compose(l->note_input,sizeof(l->note_input),input,3)?-1:0;
}
/* Writes everything within the read deadline (non-blocking socket). */
static int send_all(LanPaste *l,int fd,const char *p,size_t n,uint64_t end){
    while(n){
        if(atomic_load(&l->stop)||np_milliseconds()>end)return -1;
        int k=np_send(fd,(const unsigned char *)p,n);
        if(k>0){p+=k;n-=(size_t)k;continue;}
        if(k<0&&!np_retry_error(np_error()))return -1;
        usleep(5000);
    }
    return 0;
}
static void respond(LanPaste *l,int fd,int status,const char *const *parts,unsigned count_parts){
    static const char *const reasons[]={"200 OK","400 Bad Request","404 Not Found","405 Method Not Allowed","408 Request Timeout",
        "411 Length Required","413 Payload Too Large","415 Unsupported Media Type","417 Expectation Failed","431 Request Header Fields Too Large"};
    static const int codes[]={200,400,404,405,408,411,413,415,417,431};
    const char *reason=reasons[1];for(unsigned i=0;i<sizeof(codes)/sizeof(codes[0]);++i)if(codes[i]==status)reason=reasons[i];
    size_t length=0;for(unsigned i=0;i<count_parts;++i)length+=strlen(parts[i]);
    char head[512];int n=snprintf(head,sizeof(head),"HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\n"
        "Connection: close\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Frame-Options: DENY\r\nX-Content-Type-Options: nosniff\r\n"
        "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; form-action 'self'\r\n\r\n",reason,length);
    uint64_t end=np_milliseconds()+l->read_ms;
    if(n>0&&(size_t)n<sizeof(head)&&!send_all(l,fd,head,(size_t)n,end))
        for(unsigned i=0;i<count_parts;++i)if(send_all(l,fd,parts[i],strlen(parts[i]),end))break;
}
static void form_page(LanPaste *l,int fd,const char *note){
    const char *parts[]={l->page_head,note?note:"",l->page_form_a,l->login,l->page_form_b};respond(l,fd,200,parts,5);
}
static void short_page(LanPaste *l,int fd,const char *body){const char *parts[]={l->page_head,body};respond(l,fd,200,parts,2);}
static void empty(LanPaste *l,int fd,int status){respond(l,fd,status,NULL,0);}
static int ends(const char *b,size_t n){for(size_t i=0;i+4<=n;++i)if(b[i]=='\r'&&b[i+1]=='\n'&&b[i+2]=='\r'&&b[i+3]=='\n')return 1;return 0;}
/* Reads into buf until want bytes (or, want 0: the end of the headers) or the deadline. Bytes read, -1 timeout/error,
 * -2 over the capacity (headers). */
static long read_until(LanPaste *l,int fd,char *buf,size_t capacity,size_t have,size_t want,uint64_t end){
    while(1){
        if(want?have>=want:ends(buf,have))return (long)have;
        if(have>=capacity)return -2;
        if(atomic_load(&l->stop)||np_milliseconds()>end)return -1;
        int k=np_recv(fd,(unsigned char *)buf+have,capacity-have);
        if(k>0){have+=(size_t)k;continue;}
        if(k==0)return -1;
        if(!np_retry_error(np_error()))return -1;
        usleep(5000);
    }
}
static const char *header(const char *head,const char *name){
    size_t n=strlen(name);const char *p=strstr(head,"\r\n");
    while(p&&p[2]&&!(p[2]=='\r'&&p[3]=='\n')){p+=2;if(!strncasecmp(p,name,n)&&p[n]==':'){p+=n+1;while(*p==' '||*p=='\t')++p;return p;}p=strstr(p,"\r\n");}
    return NULL;
}
static int hexval(int c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
/* Field "v" of a form body -> l->text (decoded). 0, or -1 (absent, bad %XX, NUL). */
static int field_v(LanPaste *l,size_t n){
    const char *b=(const char *)l->body;size_t at=0;
    while(at<n){
        size_t end=at;while(end<n&&b[end]!='&')++end;
        if(end-at>=2&&b[at]=='v'&&b[at+1]=='='){
            size_t o=0;for(size_t i=at+2;i<end;++i){int c=(unsigned char)b[i];
                if(c=='+')c=' ';else if(c=='%'){if(i+2>=end)return -1;int h=hexval(b[i+1]),k=hexval(b[i+2]);if(h<0||k<0)return -1;c=h*16+k;i+=2;}
                if(!c||o>=LAN_PASTE_BODY_MAX)return -1;l->text[o++]=(char)c;}
            l->text[o]=0;return o?0:-1;
        }
        at=end+1;
    }
    return -1;
}
static int token_equal(const LanPaste *l,const char *p,size_t n){
    unsigned diff=n!=LAN_PASTE_TOKEN_CHARS;
    for(size_t i=0;i<LAN_PASTE_TOKEN_CHARS;++i)diff|=(unsigned)((unsigned char)l->token[i]^(unsigned char)(i<n?p[i]:0));
    return diff==0;
}
/* One request; 1 when the page is done (accepted or locked). */
static int serve(LanPaste *l,int fd){
    uint64_t end=np_milliseconds()+l->read_ms;
    long got=read_until(l,fd,l->head,LAN_PASTE_HEADER_MAX,0,0,end),rc=0;
    if(got==-2){count(l,&l->stats.oversized);empty(l,fd,431);return 0;}
    if(got<0){count(l,&l->stats.oversized);empty(l,fd,408);return 0;}
    l->head[got]=0;char *stop=strstr(l->head,"\r\n\r\n");size_t head_len=(size_t)(stop-l->head)+4,extra=(size_t)got-head_len;
    char saved=stop[2];stop[2]=0;   /* headers end with one CRLF for header() */
    char method[8]={0};const char *sp=strchr(l->head,' ');const char *sp2=sp?strchr(sp+1,' '):NULL;
    if(!sp||!sp2||(size_t)(sp-l->head)>=sizeof(method)||strncmp(sp2+1,"HTTP/1.",7)){empty(l,fd,400);return 0;}
    memcpy(method,l->head,(size_t)(sp-l->head));const char *target=sp+1;size_t tn=(size_t)(sp2-target);
    if(tn<3||memcmp(target,"/g/",3)){empty(l,fd,404);return 0;}
    if(!token_equal(l,target+3,tn-3)){count(l,&l->stats.bad_token);empty(l,fd,404);return 0;}
    if(!strcmp(method,"GET")){form_page(l,fd,NULL);return 0;}
    if(strcmp(method,"POST")){empty(l,fd,405);return 0;}
    const char *te=header(l->head,"Transfer-Encoding"),*ex=header(l->head,"Expect"),*cl=header(l->head,"Content-Length"),*ct=header(l->head,"Content-Type");
    if(ex){count(l,&l->stats.oversized);empty(l,fd,417);return 0;}
    if(te||!cl){count(l,&l->stats.oversized);empty(l,fd,411);return 0;}
    char *e=NULL;unsigned long length=strtoul(cl,&e,10);if(e==cl||(*e!='\r'&&*e!=' ')){empty(l,fd,400);return 0;}
    if(length>LAN_PASTE_BODY_MAX){count(l,&l->stats.oversized);empty(l,fd,413);return 0;}
    if(!ct||strncasecmp(ct,"application/x-www-form-urlencoded",33)){count(l,&l->stats.bad_posts);empty(l,fd,415);goto counted;}
    if(extra>length){empty(l,fd,400);return 0;}
    stop[2]=saved;memcpy(l->body,l->head+head_len,extra);
    if(read_until(l,fd,(char *)l->body,LAN_PASTE_BODY_MAX,extra,length,end)<0){count(l,&l->stats.oversized);empty(l,fd,408);wipe(l->body,sizeof(l->body));return 0;}
    if(field_v(l,length)){wipe(l->body,sizeof(l->body));wipe(l->text,sizeof(l->text));count(l,&l->stats.bad_posts);form_page(l,fd,l->note_input);goto counted;}
    wipe(l->body,sizeof(l->body));wipe(l->head,sizeof(l->head));
    set_state(l,LAN_PASTE_CHECKING);
    int verdict=l->check?l->check(l->ctx,l->text,&l->cancel):LAN_PASTE_CHECK_LATER;wipe(l->text,sizeof(l->text));
    set_state(l,LAN_PASTE_RUNNING);
    if(verdict==LAN_PASTE_CHECK_ACCEPTED){short_page(l,fd,l->page_done);set_state(l,LAN_PASTE_ACCEPTED);return 1;}
    if(verdict==LAN_PASTE_CHECK_LATER){short_page(l,fd,l->page_later);return 0;}
    count(l,&l->stats.bad_posts);if(verdict==LAN_PASTE_CHECK_REJECTED)count(l,&l->stats.rejected);
    pthread_mutex_lock(&l->lock);rc=l->stats.bad_posts>=LAN_PASTE_POSTS_MAX;pthread_mutex_unlock(&l->lock);
    if(rc){short_page(l,fd,l->page_locked);set_state(l,LAN_PASTE_LOCKED);return 1;}
    form_page(l,fd,verdict==LAN_PASTE_CHECK_REJECTED?l->note_rejected:l->note_input);return 0;
counted:
    pthread_mutex_lock(&l->lock);rc=l->stats.bad_posts>=LAN_PASTE_POSTS_MAX;pthread_mutex_unlock(&l->lock);
    if(rc)set_state(l,LAN_PASTE_LOCKED);
    return (int)rc;
}
/* Reads what the client still sends (up to 100 ms, 64 KiB) before the close, so an early answer (431, 413) is not lost to a
 * reset of the unread request. */
static void drain(LanPaste *l,int fd){
    unsigned char sink[1024];size_t total=0;uint64_t end=np_milliseconds()+100;
    while(total<65536u&&np_milliseconds()<end&&!atomic_load(&l->stop)){int k=np_recv(fd,sink,sizeof(sink));if(k>0){total+=(size_t)k;continue;}if(!k||!np_retry_error(np_error()))break;usleep(5000);}
    wipe(sink,sizeof(sink));
}
static void *run(void *arg){
    LanPaste *l=arg;
    while(!atomic_load(&l->stop)){
        if(np_milliseconds()>=l->expires_ms){set_state(l,LAN_PASTE_EXPIRED);break;}
        uint32_t peer=0;int c=np_accept_timeout(l->fd,ACCEPT_SLICE_MS,&peer,&l->stop);
        if(c<0){if(errno==EAGAIN||errno==ECANCELED)continue;pthread_mutex_lock(&l->lock);l->stats.error=errno?errno:EIO;l->state=LAN_PASTE_FAILED;pthread_mutex_unlock(&l->lock);break;}
        count(l,&l->stats.connections);
        if(!allowed(peer)||(peer>>8)!=(l->anchor>>8)){count(l,&l->stats.refused);np_close(c);peer=0;continue;}   /* no answer at all */
        peer=0;int done=serve(l,c);drain(l,c);np_close(c);
        wipe(l->head,sizeof(l->head));wipe(l->body,sizeof(l->body));wipe(l->text,sizeof(l->text));
        if(done)break;
        pthread_mutex_lock(&l->lock);int full=l->stats.connections>=LAN_PASTE_CONNECTIONS_MAX;if(full)l->state=LAN_PASTE_LOCKED;pthread_mutex_unlock(&l->lock);
        if(full)break;
    }
    np_close(l->fd);l->fd=-1;   /* the port is free as soon as the page is over */
    return NULL;
}
static int token_make(char out[LAN_PASTE_TOKEN_CHARS+1]){
    static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";unsigned char r[17]={0};
    if(np_random(r,16))return -1;
    for(unsigned i=0;i<LAN_PASTE_TOKEN_CHARS;++i){unsigned bit=i*5,byte=bit/8,shift=bit%8;
        unsigned v=((unsigned)r[byte]<<8|r[byte+1])>>(11-shift);out[i]=alphabet[v&31u];}
    out[LAN_PASTE_TOKEN_CHARS]=0;wipe(r,sizeof(r));return 0;
}
LanPaste *lan_paste_start(const char *login_url,LanPasteCheck check,void *ctx,char *url,size_t capacity){
    if(url&&capacity)url[0]=0;
    if(!login_url||strncmp(login_url,"https://",8)||strlen(login_url)>=LAN_PASTE_LOGIN_URL_MAX||!check||!url||capacity<LAN_PASTE_URL_MAX){errno=EINVAL;return NULL;}
    for(const char *p=login_url;*p;++p)if((unsigned char)*p<33||(unsigned char)*p>126||*p=='"'||*p=='<'||*p=='>'){errno=EINVAL;return NULL;}
    char ip[16]={0},anchor_ip[16]={0};unsigned first=LAN_PASTE_PORT,ttl_ms=LAN_PASTE_TTL_S*1000u,read_ms=LAN_PASTE_READ_MS;
#ifdef LAN_PASTE_TEST
    if(test_bind[0])memcpy(ip,test_bind,sizeof(ip));if(test_anchor[0])memcpy(anchor_ip,test_anchor,sizeof(anchor_ip));
    if(test_ttl_ms)ttl_ms=test_ttl_ms;if(test_read_ms)read_ms=test_read_ms;if(test_port)first=test_port;
#endif
    if(!ip[0]&&(np_init()||np_local_ipv4(ip))){errno=EADDRNOTAVAIL;return NULL;}
    if(!anchor_ip[0])memcpy(anchor_ip,ip,sizeof(ip));
    struct in_addr a,b;if(inet_pton(AF_INET,ip,&a)!=1||inet_pton(AF_INET,anchor_ip,&b)!=1||!allowed(ntohl(a.s_addr))){errno=EADDRNOTAVAIL;return NULL;}
    LanPaste *l=memory_calloc(1,sizeof(*l));if(!l){errno=ENOMEM;return NULL;}
    l->fd=-1;l->anchor=ntohl(b.s_addr);l->check=check;l->ctx=ctx;l->read_ms=read_ms;atomic_init(&l->stop,0);atomic_init(&l->cancel,0);
    memcpy(l->login,login_url,strlen(login_url)+1);
    /* "&" of the login address as an HTML attribute */
    { char escaped[LAN_PASTE_LOGIN_URL_MAX];size_t o=0;int fits=1;
      for(const char *p=login_url;*p&&fits;++p){const char *s=*p=='&'?"&amp;":NULL;size_t k=s?5:1;if(o+k>=sizeof(escaped)){fits=0;break;}if(s)memcpy(escaped+o,s,k);else escaped[o]=*p;o+=k;}
      if(!fits){memory_free(l);errno=EINVAL;return NULL;}escaped[o]=0;memcpy(l->login,escaped,o+1);}
    if(pages_make(l)){wipe(l,sizeof(*l));memory_free(l);errno=EINVAL;return NULL;}
    if(token_make(l->token)){wipe(l,sizeof(*l));memory_free(l);errno=EIO;return NULL;}
    int error=EADDRINUSE;
    for(unsigned i=0;i<LAN_PASTE_PORTS&&l->fd<0;++i){l->fd=np_listen_tcp(ip,first+i,4);if(l->fd>=0)l->stats.port=first+i;else if(errno!=EADDRINUSE){error=errno?errno:EIO;break;}}
    if(l->fd<0){wipe(l,sizeof(*l));memory_free(l);errno=error;return NULL;}
    int n=snprintf(url,capacity,"http://%s:%u/g/%s",ip,l->stats.port,l->token);
    int rc=pthread_mutex_init(&l->lock,NULL);
    if(n<0||(size_t)n>=capacity||rc){if(!rc)pthread_mutex_destroy(&l->lock);np_close(l->fd);wipe(url,capacity);wipe(l,sizeof(*l));memory_free(l);errno=rc?rc:EINVAL;return NULL;}
    l->state=LAN_PASTE_RUNNING;l->expires_ms=np_milliseconds()+ttl_ms;
    pthread_attr_t at;rc=pthread_attr_init(&at);
    if(!rc){rc=pthread_attr_setstacksize(&at,128*1024);if(!rc)rc=pthread_create(&l->thread,&at,run,l);pthread_attr_destroy(&at);}
    if(rc){np_close(l->fd);pthread_mutex_destroy(&l->lock);wipe(url,capacity);wipe(l,sizeof(*l));memory_free(l);errno=rc;return NULL;}
    return l;
}
int lan_paste_state(LanPaste *l){if(!l)return LAN_PASTE_STOPPED;pthread_mutex_lock(&l->lock);int s=l->state;pthread_mutex_unlock(&l->lock);return s;}
void lan_paste_stats(LanPaste *l,LanPasteStats *out){if(!out)return;memset(out,0,sizeof(*out));if(!l)return;pthread_mutex_lock(&l->lock);*out=l->stats;pthread_mutex_unlock(&l->lock);}
void lan_paste_stop(LanPaste *l){
    if(!l)return;atomic_store(&l->stop,1);atomic_store(&l->cancel,1);pthread_join(l->thread,NULL);
    if(l->fd>=0)np_close(l->fd);pthread_mutex_destroy(&l->lock);wipe(l,sizeof(*l));memory_free(l);
}
