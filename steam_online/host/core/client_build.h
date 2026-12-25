/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_CLIENT_BUILD_H
#define PS5PCGL_CLIENT_BUILD_H
#include <stdint.h>
/* Only the explicitly offered fallback uses this package descriptor. */
#define SHC_BUILD "1792618285"
#define SHC_ARCHIVE "bins_win64.zip.1f91da2609327de9658146b01307e89a13cc1ef8"
#define SHC_ARCHIVE_SIZE 64309479u
#define SHC_ARCHIVE_SHA "f34b0d5924d0cca4c81775ed2fef0aee1ca060e2daa5c24270711267786c0236"
#define SHC_CLIENT64 "253e0a11a4415b38c78a42f7bdd6ecc426455f06c1ba6453a48090df3142dbbc"
#define SHC_CLIENT32 "a9b8b9905889888787f9da18aa91550814cc36708129b3956af66e5dc037dc3f"
#define SHC_SERVICE "599f368a0ac1c1cfdf1ee9bf21a1eeceae0f5d67d2361804bc2c2f2f301acfc4"

#define SHC_NEXT64 "86733271337f4da121be79dbf1112373ffe1dc96484e4f5d8882f4bdafe0a8b1"
#define SHC_NEXT32 "60af67757a081fd4d63d62f17640abe9c50dca307580768f442df75ce4f12fc8"
#define SHC_NEXT_SERVICE "823f54585357554321bf5308d02b3413f68c9488b8fb6c4a5e6f542d26394e34"

/* Little-endian wire record. The helpers independently reconstruct it from
 * the measured DLL. Known layouts supply an additional regression check. */
enum {
    kEngineCreateGlobalUser,
    kEngineGetUser,
    kEngineGetFriends,
    kEngineGetUtils,
    kEngineGetSharedConnection,
    kSharedAllocate,
    kSharedSendMessage,
    kUtilsSetAppIDForCurrentPipe,
    kUtilsGetAppID,
    kUserLogOn,
    kUserLogOff,
    kUserLoggedOn,
    kUserSetLanguage,
    kUserHasCachedCredentials,
    kUserSetAccountNameForCachedCredentialLogin,
    kUserSetLoginToken,
    kUserRequestCustomBinaries,
    kFriendsSetPersonaState,
    kFriendsNotifyLobbyJoinRequested,
    kOwnershipProbe, kSlotCount
};
/* Durable result byte plus the measured client hash. The adjacent byte
 * in each pair represents the 32-bit host. */
enum { SHC_BEGIN='S', SHC_PASSED='P', SHC_LOAD_FAILED='L', SHC_RETRY='I',
       SHC_MISMATCH='a', SHC_READY='A' };
#define SHC_SLOT_LIMIT 512
typedef struct { char client[65],service[65]; uint16_t index[kSlotCount]; } ShcSlots;
static inline int ShcSameHash(const char *actual,const char *pin)
{
    if(!actual)return 0;
    for(unsigned i=0;i<64;i++)if(!actual[i]||actual[i]!=pin[i])return 0;
    return !actual[64];
}
static inline int ShcAbi(const char *client,const char *service,int ceg)
{
    if(ceg){
        if(ShcSameHash(client,SHC_CLIENT32)&&ShcSameHash(service,SHC_SERVICE))return 1;
        if(ShcSameHash(client,SHC_NEXT32)&&ShcSameHash(service,SHC_NEXT_SERVICE))return 2;
    }else{
        if(ShcSameHash(client,SHC_CLIENT64))return 1;
        if(ShcSameHash(client,SHC_NEXT64))return 2;
    }
    return 0;
}
static inline int ShcClientAccepted(const char *client,const char *service,int ceg)
{
    const char *hashes[2]={client,service};
    for(unsigned k=0;k<=(unsigned)!!ceg;k++){
        const char *p=hashes[k];if(!p)return 0;
        for(unsigned j=0;j<64;j++)if(!((p[j]>='0'&&p[j]<='9')||(p[j]>='a'&&p[j]<='f')))return 0;
        if(p[64])return 0;
    }
    if(ceg&&(ShcSameHash(service,SHC_CLIENT32)||ShcSameHash(service,SHC_NEXT32)||
             ShcSameHash(service,SHC_CLIENT64)||ShcSameHash(service,SHC_NEXT64)))return 0;
    if(ShcSameHash(client,SHC_CLIENT32)||ShcSameHash(client,SHC_NEXT32))return ceg;
    if(ShcSameHash(client,SHC_CLIENT64)||ShcSameHash(client,SHC_NEXT64))return !ceg;
    return 1;
}
static inline int ShcTableValid(const ShcSlots *t,const char *client,const char *service,int ceg)
{
    /* Explicit complete records, including the diagnostic ownership slot.
     * The public SteamApps interface performs the actual ownership check. */
    static const unsigned char expected[][kSlotCount]={
        {2,8,13,14,69,0,2,18,19,1,3,4,44,49,50,56,71,5,194,181},
        {2,8,13,14,69,0,2,18,19,1,3,4,44,49,50,56,71,5,194,182}
    };
    int abi=ShcAbi(client,service,ceg);
    if(!ShcClientAccepted(client,service,ceg)||!ShcSameHash(t->client,client))return 0;
    /* A service-only update cannot waive a known client layout. */
    if(ceg&&!abi)abi=ShcSameHash(client,SHC_CLIENT32)?1:ShcSameHash(client,SHC_NEXT32)?2:0;
    if(ceg){if(!ShcSameHash(t->service,service))return 0;}
    else for(unsigned i=0;i<65;i++)if(t->service[i])return 0;
    if((unsigned)abi>sizeof(expected)/sizeof(*expected))return 0;
    for(unsigned i=0;i<kSlotCount;i++){
        if(t->index[i]>=SHC_SLOT_LIMIT)return 0;
        if((abi||i<kSharedAllocate)&&t->index[i]!=expected[abi?abi-1:0][i])return 0;
        unsigned start=i<kSharedAllocate?0:i<kUtilsSetAppIDForCurrentPipe?kSharedAllocate:
                       i<kUserLogOn?kUtilsSetAppIDForCurrentPipe:i<kFriendsSetPersonaState?kUserLogOn:kFriendsSetPersonaState;
        if(i==kOwnershipProbe)start=kUserLogOn;
        for(unsigned j=start;j<i&&(i!=kOwnershipProbe||j<kFriendsSetPersonaState);j++)if(t->index[i]==t->index[j])return 0;
    }
    return 1;
}
#endif
