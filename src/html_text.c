/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Store HTML to plain UTF-8 text for game descriptions | HTML sklepu na zwykły tekst UTF-8 dla opisów gier */
/* Store HTML -> plain text (html_text.h, docs/GAME_DESCRIPTIONS.md section 3). Pure; bounded scans only. */
#include "html_text.h"
#include <stdint.h>
#include <string.h>

static size_t u8len(const unsigned char *s,size_t left){
    unsigned char c=s[0];size_t n=c<0x80?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:(c&0xf8)==0xf0?4:0;
    if(!n||n>left)return 0;for(size_t i=1;i<n;++i)if((s[i]&0xc0)!=0x80)return 0;
    if(n==2&&c<0xc2)return 0;if(n==3&&c==0xe0&&s[1]<0xa0)return 0;if(n==3&&c==0xed&&s[1]>=0xa0)return 0;
    if(n==4&&(c>0xf4||(c==0xf0&&s[1]<0x90)||(c==0xf4&&s[1]>=0x90)))return 0;return n;}
static uint32_t u8code(const unsigned char *s,size_t n){
    return n==1?s[0]:n==2?(uint32_t)(s[0]&0x1f)<<6|(s[1]&0x3f):n==3?(uint32_t)(s[0]&0x0f)<<12|(uint32_t)(s[1]&0x3f)<<6|(s[2]&0x3f):
           (uint32_t)(s[0]&0x07)<<18|(uint32_t)(s[1]&0x3f)<<12|(uint32_t)(s[2]&0x3f)<<6|(s[3]&0x3f);}
static size_t u8put(uint32_t c,char *o){
    if(c<0x80){o[0]=(char)c;return 1;}if(c<0x800){o[0]=(char)(0xc0|c>>6);o[1]=(char)(0x80|(c&0x3f));return 2;}
    if(c<0x10000){o[0]=(char)(0xe0|c>>12);o[1]=(char)(0x80|((c>>6)&0x3f));o[2]=(char)(0x80|(c&0x3f));return 3;}
    o[0]=(char)(0xf0|c>>18);o[1]=(char)(0x80|((c>>12)&0x3f));o[2]=(char)(0x80|((c>>6)&0x3f));o[3]=(char)(0x80|(c&0x3f));return 4;}
static int lower(int c){return c>='A'&&c<='Z'?c+32:c;}
static int alnum(int c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9');}
static int ieq(const char *a,const char *b,size_t n){for(size_t i=0;i<n;++i)if(lower((unsigned char)a[i])!=lower((unsigned char)b[i]))return 0;return 1;}
#define DROP 0xFFFFFFFFu   /* entity decoded to nothing (&shy;) */
/* Entity after '&' (up to ';' within 10 bytes): code point, DROP, or 0 unknown (kept as text). *used = bytes incl. ';'. */
static uint32_t entity(const char *s,size_t left,size_t *used){
    size_t n=0;while(n<left&&n<10&&s[n]!=';'&&s[n])++n;if(n>=left||s[n]!=';'||!n)return 0;*used=n+1;
    static const struct {const char *name;uint32_t code;} known[]={{"amp",'&'},{"lt",'<'},{"gt",'>'},{"quot",'"'},{"apos",'\''},{"nbsp",0xa0},
        {"ndash",0x2013},{"mdash",0x2014},{"hellip",0x2026},{"trade",0x2122},{"reg",0xae},{"copy",0xa9},{"rsquo",0x2019},{"lsquo",0x2018},
        {"rdquo",0x201d},{"ldquo",0x201c},{"bdquo",0x201e},{"laquo",0xab},{"raquo",0xbb},{"bull",0x2022},{"middot",0xb7},{"deg",0xb0},
        {"euro",0x20ac},{"times",0xd7},{"shy",DROP}};
    if(s[0]=='#'){uint32_t v=0;size_t i=1;int hex=i<n&&(s[i]=='x'||s[i]=='X');if(hex)++i;if(i>=n)return 0;
        for(;i<n;++i){int c=(unsigned char)s[i],d=c>='0'&&c<='9'?c-'0':hex&&lower(c)>='a'&&lower(c)<='f'?lower(c)-'a'+10:-1;if(d<0)return 0;v=v*(hex?16u:10u)+(uint32_t)d;if(v>0x10ffff)return 0;}
        if(v<0x20&&v!='\t'&&v!='\n'&&v!='\r')return 0;if((v>=0xd800&&v<=0xdfff)||v==0x7f||(v>=0x80&&v<0xa0))return 0;return v;}
    for(size_t i=0;i<sizeof(known)/sizeof(known[0]);++i)if(strlen(known[i].name)==n&&ieq(s,known[i].name,n))return known[i].code;
    return 0;}
/* Elements removed with everything inside them. */
static int skipped(const char *name){
    static const char *const list[]={"script","style","noscript","template","svg","video","audio","object","iframe","head","title","select","textarea"};
    for(size_t i=0;i<sizeof(list)/sizeof(list[0]);++i)if(!strcmp(name,list[i]))return 1;return 0;}
/* Line breaks a tag asks for: 2 an empty line (paragraph), 1 a new line, 0 none (inline), -1 a space (cells). */
static int breaks(const char *name){
    static const char *const para[]={"p","h1","h2","h3","h4","h5","h6","ul","ol","dl","table","blockquote","hr","section","article",
                                     "header","footer","figure","pre","main","aside","nav"};
    static const char *const line[]={"div","tr","dt","dd","center","li","caption","figcaption","summary","details"};
    for(size_t i=0;i<sizeof(para)/sizeof(para[0]);++i)if(!strcmp(name,para[i]))return 2;
    for(size_t i=0;i<sizeof(line)/sizeof(line[0]);++i)if(!strcmp(name,line[i]))return 1;
    if(!strcmp(name,"td")||!strcmp(name,"th"))return -1;return 0;}
/* Case-insensitive search of needle in s[at..left). */
static size_t find(const char *s,size_t left,size_t at,const char *needle){
    size_t k=strlen(needle);for(size_t i=at;i+k<=left;++i)if(ieq(s+i,needle,k))return i;return left;}
typedef struct {char *out;size_t cap,o;int lines,space,full,multi;} Out;
static void put(Out *w,const char *piece,size_t len){
    if(w->full)return;
    char sep[2];size_t sl=0;
    if(w->o){if(w->lines){sep[0]=w->multi?'\n':' ';sl=1;if(w->multi&&w->lines>1){sep[1]='\n';sl=2;}}
             else if(w->space&&w->out[w->o-1]!='\n'){sep[0]=' ';sl=1;}}
    if(w->o+sl+len>w->cap-1){w->full=1;return;}
    memcpy(w->out+w->o,sep,sl);w->o+=sl;memcpy(w->out+w->o,piece,len);w->o+=len;w->lines=0;w->space=0;
}
static void brk(Out *w,int n){if(n<0){w->space=1;return;}if(n>w->lines)w->lines=n>2?2:n;}
size_t html_text_convert(const char *html,size_t size,char *out,size_t cap,unsigned flags,int *truncated){
    if(truncated)*truncated=0;if(!out||!cap)return 0;out[0]=0;if(!html||cap<2)return 0;
    size_t left=0;while(left<size&&html[left])++left;
    const char *s=html;size_t at=0;Out w={out,cap,0,0,0,0,(flags&HTML_TEXT_MULTILINE)!=0};int more=0;
    while(at<left){
        if(w.full){more=1;break;}
        unsigned char c=(unsigned char)s[at];
        if(c=='<'&&at+1<left){
            unsigned char d=(unsigned char)s[at+1];
            if(d=='!'&&at+3<left&&s[at+2]=='-'&&s[at+3]=='-'){size_t e=find(s,left,at+4,"-->");at=e>=left?left:e+3;continue;}
            int closing=d=='/';size_t p=at+1+(size_t)closing;
            if(d=='!'||d=='?'||(p<left&&alnum((unsigned char)s[p])&&!(s[p]>='0'&&s[p]<='9'))){
                char name[16];size_t nl=0;while(p<left&&alnum((unsigned char)s[p])){if(nl<sizeof(name)-1)name[nl++]=(char)lower((unsigned char)s[p]);++p;}name[nl]=0;
                char quote=0;size_t e=p;for(;e<left;++e){char x=s[e];if(quote){if(x==quote)quote=0;}else if(x=='"'||x=='\'')quote=x;else if(x=='>')break;}
                if(e>=left){at=left;break;}   /* unterminated tag: the rest is dropped */
                int self=e>at&&s[e-1]=='/';at=e+1;
                if(d=='!'||d=='?')continue;
                if(!closing&&!self&&skipped(name)){char end[20];end[0]='<';end[1]='/';memcpy(end+2,name,nl+1);
                    size_t k=at;for(;;){k=find(s,left,k,end);if(k>=left||k+2+nl>=left||!alnum((unsigned char)s[k+2+nl]))break;++k;}
                    if(k>=left){at=left;break;}size_t g=k;while(g<left&&s[g]!='>')++g;at=g<left?g+1:left;brk(&w,-1);continue;}
                if(!strcmp(name,"br")){brk(&w,w.lines?2:1);continue;}   /* a second <br> in a row: an empty line */
                int b=breaks(name);
                if(!strcmp(name,"li")&&!closing){brk(&w,1);put(&w,"\xe2\x80\x93",3);w.space=1;continue;}
                brk(&w,b);continue;
            }
        }
        uint32_t code;size_t n;
        if(c=='&'){size_t used=0;code=entity(s+at+1,left-at-1,&used);if(code){at+=1+used;}else{code='&';++at;}if(code==DROP)continue;}
        else{n=u8len((const unsigned char *)s+at,left-at);if(!n){code='?';++at;}else{code=u8code((const unsigned char *)s+at,n);at+=n;}}
        if(code==' '||code=='\t'||code=='\n'||code=='\r'||code=='\f'||code=='\v'||code==0xa0||code==0x3000||(code>=0x2000&&code<=0x200a)){w.space=1;continue;}
        if(code==0x2028||code==0x2029){brk(&w,code==0x2029?2:1);continue;}
        if(code<0x20||code==0x7f||(code>=0x80&&code<0xa0)||code==0xad||(code>=0x200b&&code<=0x200f)||code==0xfeff||(code>=0x202a&&code<=0x202e))continue;
        if(code==0x2022||code==0x25cf||code==0x25aa)code=0x2013;   /* bullets: the UI font has none ("– " like <li>) */
        char piece[4];size_t len=u8put(code,piece);put(&w,piece,len);
    }
    size_t o=w.o;
    if(w.full||more){   /* "…" in the room that is left, on a character boundary */
        while(o&&o+3>cap-1){--o;while(o&&((unsigned char)out[o]&0xc0)==0x80)--o;}
        while(o&&(out[o-1]==' '||out[o-1]=='\n'))--o;
        if(o+3<=cap-1){memcpy(out+o,"\xe2\x80\xa6",3);o+=3;}
        if(truncated)*truncated=1;}
    out[o]=0;return o;
}
int html_text_valid(const char *s,size_t n){
    if(!s)return !n;
    for(size_t i=0;i<n;){size_t k=u8len((const unsigned char *)s+i,n-i);if(!k)return 0;
        if(k==1&&(((unsigned char)s[i]<0x20&&s[i]!='\n')||s[i]==0x7f))return 0;i+=k;}
    return 1;
}
