/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "steam_cm.h"
#include "memory_budget.h"
#include <string.h>
#include <stdlib.h>
static unsigned char *queued[20];static size_t lengths[20];static unsigned used,total;static uint64_t now;
void cm_fake_reset(void){for(unsigned i=used;i<total;++i)memory_free(queued[i]);used=total=0;now=0;}
void cm_fake_queue(const void *data,size_t size){if(total==20)abort();queued[total]=memory_alloc(size);memcpy(queued[total],data,size);lengths[total++]=size;}
uint64_t np_milliseconds(void){return ++now;}
SteamTLS *steam_tls_create(atomic_int *c){(void)c;return (SteamTLS *)memory_alloc(1);}
void steam_tls_destroy(SteamTLS *s){memory_free(s);}
unsigned cm_fake_port;
int steam_tls_open(SteamTLS *s,const char *h,unsigned p,uint64_t d){(void)s;(void)h;(void)d;cm_fake_port=p;return 0;}
int steam_ws_upgrade(SteamTLS *s,const char *h,unsigned p,uint64_t d){(void)s;(void)h;(void)p;(void)d;return 0;}
int steam_ws_send(SteamTLS *s,unsigned op,const void *p,size_t n,uint64_t d){(void)s;(void)op;(void)p;(void)n;(void)d;return 0;}
int steam_tls_pending(SteamTLS *s){(void)s;return used<total;}
int steam_ws_receive(SteamTLS *s,unsigned char **out,size_t *size,uint64_t d){(void)s;(void)d;if(used==total)return STEAM_IO_TIMEOUT;*out=queued[used];*size=lengths[used++];return 0;}
int steam_http_get(const char *h,const char *p,size_t limit,atomic_int *c,unsigned char **out,size_t *size,int *status){(void)h;(void)p;(void)limit;(void)c;const char response[]="{\"response\":{\"success\":true,\"serverlist\":[{\"type\":\"websockets\",\"realm\":\"steamglobal\",\"endpoint\":\"bad.steamserver.net:99999\"},{\"type\":\"websockets\",\"realm\":\"steamglobal\",\"endpoint\":\"evil.example.com:443\"},{\"type\":\"websockets\",\"realm\":\"steamglobal\",\"endpoint\":\"cmp2-fra2.steamserver.net:27023\"}]}}";*out=memory_alloc(sizeof(response));memcpy(*out,response,sizeof(response));*size=sizeof(response)-1;*status=200;return 0;}

/* Diagnostics are not under test here. */
void diag_emit(int event,int result,int error){(void)event;(void)result;(void)error;}
