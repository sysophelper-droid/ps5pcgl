/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Local QR code generation for sign-in and reporting | Lokalne generowanie kodów QR do logowania i zgłoszeń */
#include "qr_code.h"
#include <string.h>
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
/* The native libc does not export FreeBSD __assert. Retain invariant checks
 * using an internal trap, without adding an unavailable runtime import. */
static void qr_assert_stop(const char *function,const char *file,int line,const char *expression) __attribute__((noreturn));
static void qr_assert_stop(const char *function,const char *file,int line,const char *expression)
{ (void)function;(void)file;(void)line;(void)expression;__builtin_trap(); }
#define __assert qr_assert_stop
#endif
#include "../third_party/qrcodegen/qrcodegen.c"
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#undef __assert
#endif

int steam_qr_uri_valid(const char *uri)
{
    const char prefix[]="https://s.team/q/1/";
    if(!uri || strncmp(uri,prefix,sizeof(prefix)-1)) return 0;
    const char *p=uri+sizeof(prefix)-1;size_t digits=strlen(p);
    if(!digits || digits>20 || p[0]=='0') return 0;
    for(size_t i=0;i<digits;++i) if(p[i]<'0'||p[i]>'9') return 0;
    return 1;
}
int qr_https_uri_valid(const char *uri)
{
    if(!uri || strncmp(uri,"https://",8)) return 0;
    size_t n=strlen(uri);if(n<=8 || n>QR_HTTPS_MAX) return 0;
    for(size_t i=8;i<n;++i) if((unsigned char)uri[i]<33 || (unsigned char)uri[i]>126) return 0;
    return 1;
}
int qr_lan_uri_valid(const char *uri)
{
    if(!uri || strncmp(uri,"http://",7)) return 0;
    const char *p=uri+7;
    for(int part=0;part<4;++part){
        unsigned v=0,digits=0;while(*p>='0'&&*p<='9'&&digits<4){v=v*10u+(unsigned)(*p-'0');++p;++digits;}
        if(!digits||digits>3||v>255) return 0;
        if(part<3){if(*p!='.') return 0;++p;}
    }
    if(*p++!=':') return 0;
    unsigned port=0,digits=0;while(*p>='0'&&*p<='9'&&digits<6){port=port*10u+(unsigned)(*p-'0');++p;++digits;}
    if(!digits||digits>5||!port||port>65535||strncmp(p,"/g/",3)) return 0;
    p+=3;size_t n=strlen(p);if(n!=26) return 0;
    for(size_t i=0;i<n;++i) if(!((p[i]>='A'&&p[i]<='Z')||(p[i]>='2'&&p[i]<='7'))) return 0;
    return 1;
}
static int generate(const char *uri,SteamQRCode *out);
/* "http://" + IPv4 + ":" + port, then rest ("" or the end of a URI): the end of the host part, NULL when not one. */
static const char *lan_host(const char *uri)
{
    if(!uri || strncmp(uri,"http://",7)) return NULL;
    const char *p=uri+7;
    for(int part=0;part<4;++part){
        unsigned v=0,digits=0;while(*p>='0'&&*p<='9'&&digits<4){v=v*10u+(unsigned)(*p-'0');++p;++digits;}
        if(!digits||digits>3||v>255) return NULL;
        if(part<3){if(*p!='.') return NULL;++p;}
    }
    if(*p++!=':') return NULL;
    unsigned port=0,digits=0;while(*p>='0'&&*p<='9'&&digits<6){port=port*10u+(unsigned)(*p-'0');++p;++digits;}
    return !digits||digits>5||!port||port>65535?NULL:p;
}
int qr_lan_web_uri_valid(const char *uri){const char *p=lan_host(uri);return p&&!strcmp(p,"/");}
int qr_generate_lan_web(const char *uri,SteamQRCode *out){return out&&qr_lan_web_uri_valid(uri)?generate(uri,out):-1;}
int qr_generate_lan(const char *uri,SteamQRCode *out){return out&&qr_lan_uri_valid(uri)?generate(uri,out):-1;}
int steam_qr_generate(const char *uri,SteamQRCode *out){return out&&steam_qr_uri_valid(uri)?generate(uri,out):-1;}
int qr_generate_https(const char *uri,SteamQRCode *out){return out&&qr_https_uri_valid(uri)?generate(uri,out):-1;}
static int generate(const char *uri,SteamQRCode *out)
{
    uint8_t temporary[qrcodegen_BUFFER_LEN_FOR_VERSION(10)],encoded[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
    if(!qrcodegen_encodeText(uri,temporary,encoded,qrcodegen_Ecc_MEDIUM,1,10,qrcodegen_Mask_AUTO,true)) return -1;
    SteamQRCode next={0};next.size=(uint32_t)qrcodegen_getSize(encoded);
    if(next.size>STEAM_QR_MAX_SIDE) return -1;
    for(unsigned y=0;y<next.size;++y) for(unsigned x=0;x<next.size;++x)
        next.modules[y*next.size+x]=(uint8_t)qrcodegen_getModule(encoded,(int)x,(int)y);
    *out=next;memset(temporary,0,sizeof(temporary));memset(encoded,0,sizeof(encoded));return 0;
}

int qr_generate_issue(const char *uri,IssueQRCode *out)
{
    const size_t base=sizeof(QR_ISSUE_BASE)-1;
    if(!out) return -1;
    out->size=0;
    if(!uri||strncmp(uri,QR_ISSUE_BASE,base)) return -1;
    size_t n=base;
    for(;n<=QR_ISSUE_MAX&&uri[n];++n) if((unsigned char)uri[n]<33||(unsigned char)uri[n]>126||uri[n]=='#') return -1;
    if(n==base||n>QR_ISSUE_MAX) return -1;
    uint8_t scratch[2][qrcodegen_BUFFER_LEN_FOR_VERSION(QR_ISSUE_MAX_VERSION)];
    uint8_t *temp=scratch[0],*encoded=scratch[1];memcpy(temp,uri,n);
    int ok=qrcodegen_encodeBinary(temp,n,encoded,qrcodegen_Ecc_LOW,1,QR_ISSUE_MAX_VERSION,qrcodegen_Mask_AUTO,false);
    unsigned size=ok?(unsigned)qrcodegen_getSize(encoded):0;
    for(unsigned y=0;y<size;++y) for(unsigned x=0;x<size;++x)
        out->modules[y*size+x]=(uint8_t)qrcodegen_getModule(encoded,(int)x,(int)y);
    for(size_t i=0;i<sizeof(scratch);++i)((volatile uint8_t *)(void *)scratch)[i]=0;
    out->size=size;return ok?0:-1;
}
