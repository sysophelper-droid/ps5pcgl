/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_CLIENT_BUILD_H
#define PS5PCGL_CLIENT_BUILD_H
/* One reviewed ABI. Adding another build requires verifying every private slot
 * and selecting the entire table by the measured hashes before LoadLibrary. */
#define SHC_BUILD "1792618285"
#define SHC_ARCHIVE "bins_win64.zip.1f91da2609327de9658146b01307e89a13cc1ef8"
#define SHC_ARCHIVE_SIZE 64309479u
#define SHC_ARCHIVE_SHA "f34b0d5924d0cca4c81775ed2fef0aee1ca060e2daa5c24270711267786c0236"
#define SHC_CLIENT64 "253e0a11a4415b38c78a42f7bdd6ecc426455f06c1ba6453a48090df3142dbbc"
#define SHC_CLIENT32 "a9b8b9905889888787f9da18aa91550814cc36708129b3956af66e5dc037dc3f"
#define SHC_SERVICE "599f368a0ac1c1cfdf1ee9bf21a1eeceae0f5d67d2361804bc2c2f2f301acfc4"

/* CLIENTENGINE_INTERFACE_VERSION005. Indices count pointers on both architectures. */
enum {
    kEngineCreateGlobalUser=2, kEngineGetUser=8, kEngineGetFriends=13, kEngineGetUtils=14,
    kEngineGetSharedConnection=69, kSharedAllocate=0, kSharedSendMessage=2,
    kUtilsSetAppIDForCurrentPipe=18, kUtilsGetAppID=19,
    kUserLogOn=1, kUserLogOff=3, kUserLoggedOn=4, kUserSetLanguage=44,
    kUserHasCachedCredentials=49, kUserSetAccountNameForCachedCredentialLogin=50,
    kUserSetLoginToken=56, kUserRequestCustomBinaries=71,
    kFriendsSetPersonaState=5, kFriendsNotifyLobbyJoinRequested=194
};
static inline int ShcSameHash(const char *actual,const char *pin)
{
    if(!actual)return 0;
    for(unsigned i=0;i<64;i++)if(!actual[i]||actual[i]!=pin[i])return 0;
    return !actual[64];
}
static inline int ShcClientAccepted(const char *client,const char *service,int ceg)
{
    return ceg ? ShcSameHash(client,SHC_CLIENT32)&&ShcSameHash(service,SHC_SERVICE)
               : ShcSameHash(client,SHC_CLIENT64);
}
#endif
