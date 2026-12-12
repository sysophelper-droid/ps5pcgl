/* SPDX-License-Identifier: GPL-3.0-or-later
 * Steam2 stand-in (steam.dll, x86; docs/STEAM2.md). Pre-2008 Steam games (Shadowgrounds, Steam 2006 build) load the old
 * Steam2 API of the Steam client folder with LoadLibraryA("steam.dll") + GetProcAddress and refuse to start without it
 * ("failed to find steam") or when a call fails ("problem accessing steam"). Every call answers as a running Steam client
 * that owns the game would: __cdecl (STEAM_CALL), return 1 = success, TSteamError cleared. No CRT, no imports, no state.
 * Built by scripts/pe_helpers_build.py into src/steam2_stub_data.h; the app writes it into the prefix's syswow64 only for
 * 32-bit Steam games without their own steam.dll (src/game_launch.c steam2_standin). */
typedef struct {int eSteamError,eDetailedErrorType,nDetailedErrorCode;char szDesc[255];} TSteamError;
/* Marks the file as ours (the app replaces or removes only a steam.dll that carries it). */
__declspec(dllexport) const char PS5PCGL_STEAM2_STANDIN[]="ps5pcgl-steam2/1";
static void ok(TSteamError *e){if(e){volatile char *p=(volatile char *)e;for(unsigned i=0;i<sizeof(*e);++i)p[i]=0;}}
__declspec(dllexport) int __cdecl SteamStartup(unsigned mask,TSteamError *e){(void)mask;ok(e);return 1;}
__declspec(dllexport) int __cdecl SteamCleanup(TSteamError *e){ok(e);return 1;}
__declspec(dllexport) int __cdecl SteamIsAppSubscribed(unsigned app,int *sub,int *pending,TSteamError *e)
{(void)app;if(sub)*sub=1;if(pending)*pending=0;ok(e);return 1;}
__declspec(dllexport) int __cdecl SteamIsSubscribed(unsigned id,int *sub,int *pending,TSteamError *e)
{(void)id;if(sub)*sub=1;if(pending)*pending=0;ok(e);return 1;}
__declspec(dllexport) int __cdecl SteamIsLoggedIn(int *in,TSteamError *e){if(in)*in=1;ok(e);return 1;}
/* No address is known: an empty one (length 0). */
__declspec(dllexport) int __cdecl SteamGetCurrentEmailAddress(char *buf,unsigned size,unsigned *len,TSteamError *e)
{if(buf&&size)buf[0]=0;if(len)*len=0;ok(e);return 1;}
__declspec(dllexport) void __cdecl SteamClearError(TSteamError *e){ok(e);}
int __stdcall DllEntry(void *instance,unsigned reason,void *reserved){(void)instance;(void)reason;(void)reserved;return 1;}
