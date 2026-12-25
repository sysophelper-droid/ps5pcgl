/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Read Valve interface tables from PE data | Odczyt tablic interfejsów Valve z danych PE */
#include "internal.h"
#include "host/core/client_build.h"

/* No image mapping, disassembler, imported code or pointers into virtual tails.
 * A section view contains only file-backed bytes. RVA arithmetic stays wide. */
typedef const unsigned char *Bytes;
typedef struct {Bytes p;uint32_t va,n;} Section;
typedef struct {Section text,ro,data;uint64_t base;unsigned w;uint32_t exports;} Image;
static unsigned word(Bytes p){return p[0]+256u*p[1];}
static uint64_t pointer(Bytes p,unsigned w)
{
    return steam_le32(p)+(w==8?(uint64_t)steam_le32(p+4)<<32:0);
}
static Bytes at(Section s,uint64_t va,unsigned n)
{
    return va>=s.va&&n<=s.n&&va-s.va<=s.n-n?s.p+(va-s.va):NULL;
}
static int image(Image *im,Bytes p,size_t size,int wide)
{
    if(!p||size<256||size>64u<<20||word(p)!=0x5a4d)return 0;
    uint32_t off=steam_le32(p+60);
    if(off<64||off>size-24)return 0;
    Bytes pe=p+off,o=pe+24;
    unsigned count=word(pe+6),len=word(pe+20);
    if(steam_le32(pe)!=0x4550||word(pe+4)!=(wide?0x8664:0x14c)||!(word(pe+22)&0x2000)||
       !count||count>32||len<(wide?120:104)||off+24+len+40*count>size||word(o)!=(wide?523:267))return 0;
    im->w=wide?8:4;im->base=pointer(o+(wide?24:28),im->w);
    im->exports=steam_le32(o+(wide?112:96));
    if(!im->base||im->base>UINT64_MAX-UINT32_MAX)return 0;
    for(unsigned i=0;i<count;i++){
        Bytes s=o+len+40*i;
        uint32_t vs=steam_le32(s+8),va=steam_le32(s+12),n=steam_le32(s+16),raw=steam_le32(s+20);
        if(raw>size||n>size-raw||vs>UINT32_MAX-va)return 0;
        Section *dest=!memcmp(s,".text\0",6)?&im->text:!memcmp(s,".rdata\0",7)?&im->ro:
                      !memcmp(s,".data\0",6)?&im->data:NULL;
        if(!dest)continue;
        if(dest->p||!va||!vs||!n||(va&7))return 0;
        *dest=(Section){p+raw,va,n<vs?n:vs};
    }
    return im->text.n&&im->ro.n&&im->data.n;
}
static int exported(const Image *im,const char *name)
{
    Section r=im->ro;
    Bytes e=at(r,im->exports,40);if(!e)return 0;
    unsigned n=steam_le32(e+24),count=steam_le32(e+20),len=(unsigned)strlen(name)+1;
    if(!n||n>8192||!count||count>8192)return 0;
    Bytes names=at(r,steam_le32(e+32),4*n),ord=at(r,steam_le32(e+36),2*n),fn=at(r,steam_le32(e+28),4*count);
    if(!names||!ord||!fn)return 0;
    for(unsigned i=0;i<n;i++){
        Bytes s=at(r,steam_le32(names+i*4),len);
        unsigned j=word(ord+2*i);
        if(s&&!memcmp(s,name,len))return j<count&&at(im->text,steam_le32(fn+4*j),1);
    }
    return 0;
}
static int contains(Bytes p,unsigned n,const char *bytes,unsigned len)
{
    for(unsigned i=0;i+len<=n;i++)if(!memcmp(p+i,bytes,len))return 1;
    return 0;
}
/* MSVC primary CompleteObjectLocator. Require one type descriptor, one
 * zero-offset locator and one reference. Never nest whole-section searches. */
static uint32_t table(const Image *im,const char *cls)
{
    Section d=im->data,r=im->ro;unsigned w=im->w,len=(unsigned)strlen(cls)+1;
    uint64_t td=0,col=0;uint32_t vt=0;
    for(unsigned i=2*w;i+len<=d.n;i+=w)if(!memcmp(d.p+i,cls,len)){
        if(td)return 0;
        td=d.va+i-2*w+(w==4?im->base:0);
    }
    if(!td)return 0;
    for(unsigned i=0;i+24<=r.n;i+=4){
        Bytes c=r.p+i;
        if(steam_le32(c+12)!=td||steam_le32(c)!=(w==8)||steam_le32(c+4)||steam_le32(c+8)||
           (w==8&&steam_le32(c+20)!=r.va+i))continue;
        if(col)return 0;
        col=im->base+r.va+i;
    }
    if(!col)return 0;
    for(unsigned i=0;i+2*w<=r.n;i+=w)if(pointer(r.p+i,w)==col){
        if(vt)return 0;
        vt=r.va+i+w;
    }
    return vt;
}
static uint64_t method(const Image *im,uint32_t vt,unsigned slot)
{
    Bytes a=at(im->ro,(uint64_t)vt+slot*im->w,im->w);
    if(!vt||!a)return 0;
    uint64_t va=pointer(a,im->w)-im->base;
    return at(im->text,va,1)?va:0;
}
static const char *const labels[kSlotCount]={
    [kSharedAllocate]="AllocateSharedConnection",[kSharedSendMessage]="SendMessage",
    [kUtilsSetAppIDForCurrentPipe]="SetAppIDForCurrentPipe",[kUtilsGetAppID]="GetAppID",
    [kUserLogOn]="LogOn",[kUserLogOff]="LogOff",[kUserLoggedOn]="BLoggedOn",
    [kUserSetLanguage]="SetLanguage",[kUserHasCachedCredentials]="BHasCachedCredentials",
    [kUserSetAccountNameForCachedCredentialLogin]="SetAccountNameForCachedCredentialLogin",
    [kUserSetLoginToken]="SetLoginToken",[kUserRequestCustomBinaries]="RequestCustomBinaries",
    [kFriendsSetPersonaState]="SetPersonaState",[kFriendsNotifyLobbyJoinRequested]="NotifyLobbyJoinRequested",
    [kOwnershipProbe]="BIsSubscribedApp"
};
static int named(const Image *im,ShcSlots *t,const char *cls,unsigned lo,unsigned hi)
{
    uint32_t vt=table(im,cls);if(!vt)return 0;
    for(unsigned slot=0;slot<512;slot++){
        uint64_t f=method(im,vt,slot);if(!f)break;
        Bytes p=at(im->text,f,320);if(!p)continue;
        /* The IPC wrappers materialise their method label with LEA [RIP+d]
         * or PUSH imm32. Stop at padding. Reject aliases across slots. */
        for(unsigned j=0;j+7<=320;j++){
            if(p[j]==0xcc&&p[j+1]==0xcc)break;
            uint64_t r;
            if(im->w==8){
                if((p[j]!=0x48&&p[j]!=0x4c)||p[j+1]!=0x8d||(p[j+2]&0xc7)!=5)continue;
                r=f+j+7+(int32_t)steam_le32(p+j+3);
            }else{
                if(p[j]!=0x68)continue;
                r=steam_le32(p+j+1)-im->base;
            }
            for(unsigned k=lo;k<=hi;k++){
                unsigned len=(unsigned)strlen(labels[k])+1;
                Bytes s=at(im->ro,r,len);
                if(!s||memcmp(s,labels[k],len))continue;
                if(slot>=255||(t->index[k]!=255&&t->index[k]!=slot))return 0;
                t->index[k]=(unsigned char)slot;
            }
        }
    }
    for(unsigned k=lo;k<=hi;k++)if(t->index[k]==255)return 0;
    return 1;
}
static int engine(const Image *im,ShcSlots *t)
{
    static const char version[]="CLIENTENGINE_INTERFACE_VERSION005";
    /* These shapes alone cannot certify an unseen build. The caller also
     * requires the exact reviewed DLL identity, including CreateGlobalUser. */
    if(!contains(im->ro.p,im->ro.n,version,sizeof(version)))return 0;
    uint32_t vt=table(im,".?AVCSteamClient@@");
    static const unsigned char slots[]={2,8,13,14,69};
    static const char *const x64[]={"\x33\xc0\xeb\x17\x4c\x8d\x44\x24\x50","\x48\x8b\x43\x18",
        "\x48\x8b\x43\x20","\x48\x8b\x5c\x01\x18","\x48\x8b\x83\x18\x01"};
    static const char *const x86[]={"\x33\xc0\xeb\x14\x8d\x45\xfc","\x8b\x46\x14\x5e",
        "\x8b\x46\x18\x5e","\x8b\x74\xc8\x14","\x8b\x86\x94\x00\x00\x00"};
    for(unsigned i=0;i<sizeof(slots);i++){
        Bytes code=at(im->text,method(im,vt,slots[i]),224);
        const char *shape=im->w==8?x64[i]:x86[i];
        if(!code||!contains(code,i==3?224:128,shape,im->w==4&&i==4?6:(unsigned)strlen(shape)))return 0;
        t->index[i]=slots[i];
    }
    return 1;
}
int so_pe_read(const unsigned char *p,size_t n,unsigned kind,ShcSlots *t)
{
    Image im={0};
    if(kind>2||!image(&im,p,n,kind==0))return SO_UNSUPPORTED;
    if(kind==2)return exported(&im,"SteamService_StartThread")?0:SO_UNSUPPORTED;
    memset(t->index,255,sizeof(t->index));
    return exported(&im,"CreateInterface")&&engine(&im,t)&&
        named(&im,t,".?AVIClientUserMap@@",kUserLogOn,kUserRequestCustomBinaries)&&
        named(&im,t,".?AVIClientUserMap@@",kOwnershipProbe,kOwnershipProbe)&&
        named(&im,t,".?AVIClientFriendsMap@@",kFriendsSetPersonaState,kFriendsNotifyLobbyJoinRequested)&&
        named(&im,t,".?AVIClientSharedConnectionMap@@",kSharedAllocate,kSharedSendMessage)&&
        named(&im,t,".?AVIClientUtilsMap@@",kUtilsSetAppIDForCurrentPipe,kUtilsGetAppID)?0:SO_UNSUPPORTED;
}
static int inspect(int d,const char *name,unsigned kind,ShcSlots *t,atomic_int *flag)
{
    int fd=so_file(d,name);if(fd<0)return SO_UNSUPPORTED;
    struct stat st;unsigned char *buf=NULL;int rc=SO_IO;
    if(fstat(fd,&st))goto done;
    if(st.st_size<=0||st.st_size>(64<<20)){rc=SO_UNSUPPORTED;goto done;}
    size_t n=(size_t)st.st_size;
    buf=memory_alloc(n);if(!buf){rc=SO_LIMIT;goto done;}
    for(size_t off=0;off<n;){
        if(so_stop(flag)){rc=SO_CANCEL;goto done;}
        ssize_t got=read(fd,buf+off,n-off>262144?262144:n-off);
        if(got<=0)goto done;
        off+=(size_t)got;
    }
    rc=so_pe_read(buf,n,kind,t);
    if(!rc){
        unsigned char hash[32];runtime_sha256(buf,n,hash);
        runtime_sha256_hex(hash,kind==2?t->service:t->client);
    }
done:
    memory_free(buf);close(fd);return rc;
}
int so_resolve(int dir,int ceg,ShcSlots *t,atomic_int *flag)
{
    *t=(ShcSlots){0};
    int rc=inspect(dir,ceg?"steamclient.dll":"steamclient64.dll",ceg,t,flag);
    if(!rc&&ceg){
        int bin=so_dir(dir,"bin",0);if(bin<0)return SO_IO;
        rc=inspect(bin,"SteamService.dll",2,t,flag);close(bin);
    }
    if(rc)return rc;
    return ShcTableValid(t,t->client,t->service,ceg)?0:SO_UNSUPPORTED;
}
