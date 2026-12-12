/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_CM_H
#define PS5PCGL_STEAM_CM_H
#include "steam_transport.h"
typedef struct SteamCM SteamCM;
typedef int (*SteamNotification)(void *,unsigned,SteamSlice,SteamSlice);
SteamCM *steam_cm_create(atomic_int *cancelled,SteamNotification notify,void *context);
int steam_cm_connect(SteamCM *);
void steam_cm_destroy(SteamCM *);
int steam_cm_send(SteamCM *,unsigned kind,SteamSlice body,uint64_t job,const char *method);
int steam_cm_request(SteamCM *,unsigned kind,SteamSlice body,const char *method,unsigned timeout_ms,SteamSlice *reply,int *result);
/* Wipes and frees the last reply now (it may hold a credential). */
void steam_cm_forget_reply(SteamCM *);
typedef int (*SteamReplyPart)(void *,SteamSlice);
int steam_cm_stream(SteamCM *,unsigned,SteamSlice,SteamReplyPart,void *,unsigned timeout_ms);
int steam_cm_poll(SteamCM *);
int steam_cm_pump(SteamCM *,unsigned timeout_ms);
void steam_cm_identity(SteamCM *,uint64_t id,int session);
uint64_t steam_cm_steamid(const SteamCM *);
int steam_cm_session(const SteamCM *);
#endif
