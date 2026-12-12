/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Minimal protobuf writer and reader | Minimalny zapis i odczyt protobuf */
#include "steam_wire.h"
#include <string.h>
#define MAX_FIELD 536870911u
uint32_t steam_le32(const void *p){const unsigned char *b=p;return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
void steam_put32(void *p,uint32_t v){unsigned char *b=p;for(unsigned i=0;i<4;++i)b[i]=(unsigned char)(v>>(i*8));}
static void byte(SteamWriter *w,unsigned char v){if(w->error||w->size>=w->capacity){w->error=1;return;}w->data[w->size++]=v;}
static void var(SteamWriter *w,uint64_t v){while(v>127){byte(w,(unsigned char)(v|128));v>>=7;}byte(w,(unsigned char)v);}
static int tag(SteamWriter *w,unsigned f,unsigned wire){if(!f||f>MAX_FIELD){w->error=1;return -1;}var(w,(uint64_t)f*8+wire);return w->error?-1:0;}
void sw_init(SteamWriter *w,void *out,size_t cap){*w=(SteamWriter){out,0,cap,!out&&cap};}
void sw_var(SteamWriter *w,unsigned f,uint64_t v){if(!tag(w,f,0))var(w,v);}
void sw_fixed(SteamWriter *w,unsigned f,uint64_t v){if(!tag(w,f,1))for(unsigned i=0;i<8;++i)byte(w,(unsigned char)(v>>(i*8)));}
void sw_bytes(SteamWriter *w,unsigned f,const void *p,size_t n){if(!p&&n){w->error=1;return;}if(tag(w,f,2))return;var(w,n);if(w->error||n>w->capacity-w->size){w->error=1;return;}if(n)memcpy(w->data+w->size,p,n);w->size+=n;}
void sw_string(SteamWriter *w,unsigned f,const char *s){if(!s){w->error=1;return;}sw_bytes(w,f,s,strlen(s));}
void sr_init(SteamReader *r,SteamSlice s){*r=(SteamReader){.input=s,.error=(!s.data&&s.size)};}
static int getvar(SteamReader *r,uint64_t *v){*v=0;for(unsigned i=0;i<10;++i){if(r->offset>=r->input.size)return -1;unsigned b=r->input.data[r->offset++];if(i==9&&b>1)return -1;*v|=(uint64_t)(b&127)<<(i*7);if(!(b&128))return 0;}return -1;}
int sr_next(SteamReader *r){
 if(r->error)return -1;if(r->offset==r->input.size)return 0;uint64_t t,n;if(getvar(r,&t)||!(t>>3)||(t>>3)>MAX_FIELD)goto bad;
 r->field=(unsigned)(t>>3);r->wire=t&7;r->number=0;r->bytes=(SteamSlice){0};
 if(r->wire==0){if(getvar(r,&r->number))goto bad;return 1;}
 if(r->wire==1||r->wire==5){n=r->wire==1?8:4;if(n>r->input.size-r->offset)goto bad;for(unsigned i=0;i<n;++i)r->number|=(uint64_t)r->input.data[r->offset+i]<<(8*i);r->offset+=(size_t)n;return 1;}
 if(r->wire==2){if(getvar(r,&n)||n>r->input.size-r->offset)goto bad;r->bytes=(SteamSlice){r->input.data+r->offset,(size_t)n};r->offset+=(size_t)n;return 1;}
 bad:r->error=1;return -1;
}
int sr_valid(SteamSlice s){SteamReader r;sr_init(&r,s);while(sr_next(&r)>0){}return !r.error;}
int sr_u64(SteamSlice s,unsigned f,uint64_t *v){SteamReader r;sr_init(&r,s);int found=0;uint64_t value=0;while(sr_next(&r)>0)if(r.field==f){if(found++||!(r.wire==0||r.wire==1||r.wire==5))return -1;value=r.number;}if(r.error)return -1;if(found)*v=value;return found;}
int sr_slice(SteamSlice s,unsigned f,SteamSlice *v){SteamReader r;sr_init(&r,s);int found=0;SteamSlice value={0};while(sr_next(&r)>0)if(r.field==f){if(found++||r.wire!=2)return -1;value=r.bytes;}if(r.error)return -1;if(found)*v=value;return found;}
int sr_string(SteamSlice s,unsigned f,char *out,size_t cap){SteamSlice value;int rc=sr_slice(s,f,&value);if(rc<=0)return rc;if(!out||!cap||value.size>=cap||memchr(value.data,0,value.size))return -1;memcpy(out,value.data,value.size);out[value.size]=0;return 1;}
