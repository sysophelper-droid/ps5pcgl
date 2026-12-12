/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Steam refresh token on the per-provider session store | Token odświeżania Steam w magazynie sesji per dostawca */
/* Steam's session (refresh token) on the per-provider store (session_store.c): files steam-session.bin/.key,
 * steam-logout.pending and the PS5SESS1 record exactly as before the provider split. */
#include "steam_session_store.h"
#include "session_store.h"
#include "game_id.h"
#include <string.h>
_Static_assert(STEAM_STORED_TOKEN_MAX<=SESSION_STORE_MAX,"Steam token fits the session store");
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
int steam_session_store_load(const char *directory,char token[STEAM_STORED_TOKEN_MAX+1]){
 if(!token)return -1;wipe(token,STEAM_STORED_TOKEN_MAX+1);size_t size=0;
 int rc=session_store_load(directory,PROVIDER_STEAM,token,STEAM_STORED_TOKEN_MAX,&size);
 if(!rc&&memchr(token,0,size))rc=-1;
 if(rc)wipe(token,STEAM_STORED_TOKEN_MAX+1);else token[size]=0;return rc;
}
int steam_session_store_save(const char *directory,const char *token){
 if(!token)return -1;size_t length=strlen(token);if(!length||length>STEAM_STORED_TOKEN_MAX)return -1;
 return session_store_save(directory,PROVIDER_STEAM,token,length);
}
int steam_session_store_begin_logout(const char *directory){return session_store_begin_logout(directory,PROVIDER_STEAM);}
int steam_session_store_clear_credentials(const char *directory){return session_store_clear_credentials(directory,PROVIDER_STEAM);}
int steam_session_store_finish_logout(const char *directory){return session_store_finish_logout(directory,PROVIDER_STEAM);}
