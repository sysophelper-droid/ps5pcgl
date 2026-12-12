/* SPDX-License-Identifier: GPL-3.0-or-later
 * Minimal link boundary for steam_native.c so tests/test_steam_depot.py can
 * check the logon cell_id and the owned-depot cache lifetime in isolation. */
#include "steam_native_internal.h"
#include "steam_session_store.h"
#include "steam_artwork.h"
#include "qr_code.h"
#include "net_platform.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <string.h>
void diag_emit(diag_event e,int r,int x){(void)e;(void)r;(void)x;}
uint64_t np_milliseconds(void){return 1000;}
int np_random(unsigned char *p,size_t n){memset(p,7,n);return 0;}
int steam_qr_uri_valid(const char *u){(void)u;return 1;}
int steam_session_store_begin_logout(const char *d){(void)d;return 0;}
int steam_session_store_clear_credentials(const char *d){(void)d;return 0;}
int steam_session_store_finish_logout(const char *d){(void)d;return 0;}
int steam_session_store_load(const char *d,char t[STEAM_STORED_TOKEN_MAX+1]){(void)d;(void)t;return 1;}
int steam_session_store_save(const char *d,const char *t){(void)d;(void)t;return 0;}
SteamCM *steam_cm_create(atomic_int *c,SteamNotification n,void *x){(void)c;(void)n;(void)x;return NULL;}
int steam_cm_connect(SteamCM *c){(void)c;return STEAM_IO_ERROR;}
void steam_cm_destroy(SteamCM *c){(void)c;}
int steam_cm_send(SteamCM *c,unsigned k,SteamSlice b,uint64_t j,const char *m){(void)c;(void)k;(void)b;(void)j;(void)m;return STEAM_IO_ERROR;}
int steam_cm_request(SteamCM *c,unsigned k,SteamSlice b,const char *m,unsigned t,SteamSlice *r,int *x){(void)c;(void)k;(void)b;(void)m;(void)t;(void)r;(void)x;return STEAM_IO_ERROR;}
void steam_cm_forget_reply(SteamCM *c){(void)c;}
int steam_cm_pump(SteamCM *c,unsigned t){(void)c;(void)t;return STEAM_IO_ERROR;}
int steam_cm_poll(SteamCM *c){(void)c;return STEAM_IO_ERROR;}
void steam_cm_identity(SteamCM *c,uint64_t id,int s){(void)c;(void)id;(void)s;}
uint64_t steam_cm_steamid(const SteamCM *c){(void)c;return 0;}
uint32_t stub_cell(const SteamNative *s){return s->cell_id;}
int stub_logged_on(const SteamNative *s){return s->logged_on;}
int stub_fill_owned(SteamNative *s,size_t n){s->owned_depots=memory_calloc(n,sizeof(uint32_t));if(!s->owned_depots)return -1;s->owned_depot_count=n;s->owned_depot_ready=1;return 0;}
int stub_owned_ready(const SteamNative *s){return s->owned_depot_ready+(s->owned_depots?2:0);}
uint64_t stub_memory(void){MemoryStats m;memory_stats(&m);return m.current;}
