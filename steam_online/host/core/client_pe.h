/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_CLIENT_PE_H
#define PS5PCGL_CLIENT_PE_H
#include "client_build.h"
/* No image mapping, disassembler, imported code or pointers into virtual tails.
 * A section view contains only file-backed bytes. RVA arithmetic stays wide. */
typedef const unsigned char *Bytes;
typedef struct {Bytes p;uint32_t va,n;} Section;
typedef struct {
    Section text,ro,data;
    uint64_t base;
    unsigned w;
    uint32_t exports,size,engine,methods[5];
} Image;
static unsigned pe_len(const char *s){unsigned i=0;while(s[i])++i;return i;}
static int pe_diff(const void *p,const void *q,size_t n)
{
    Bytes a=p,b=q;
    for(size_t i=0;i<n;i++)if(a[i]!=b[i])return 1;
    return 0;
}
static uint32_t pe32(Bytes p)
{
    return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static unsigned word(Bytes p){return p[0]+256u*p[1];}
static uint64_t pointer(Bytes p,unsigned w)
{
    return pe32(p)+(w==8?(uint64_t)pe32(p+4)<<32:0);
}
static Bytes at(Section s,uint64_t va,unsigned n)
{
    return va>=s.va&&n<=s.n&&va-s.va<=s.n-n?s.p+(va-s.va):NULL;
}
static int image(Image *im,Bytes p,size_t size,int wide)
{
    if(!p||size<256||size>64u<<20||word(p)!=0x5a4d)return 0;
    uint32_t off=pe32(p+60);
    if(off<64||off>size-24)return 0;
    Bytes pe=p+off,o=pe+24;
    unsigned count=word(pe+6),len=word(pe+20);
    if(pe32(pe)!=0x4550||word(pe+4)!=(wide?0x8664:0x14c)||!(word(pe+22)&0x2000)||
       !count||count>32||len<(wide?120:104)||off+24+len+40*count>size||word(o)!=(wide?523:267))return 0;
    im->w=wide?8:4;im->base=pointer(o+(wide?24:28),im->w);
    im->size=pe32(o+56);
    if(!im->size||im->size>(128u<<20))return 0;
    im->exports=pe32(o+(wide?112:96));
    if(!im->base||im->base>UINT64_MAX-UINT32_MAX)return 0;
    for(unsigned i=0;i<count;i++){
        Bytes s=o+len+40*i;
        uint32_t vs=pe32(s+8),va=pe32(s+12),n=pe32(s+16),raw=pe32(s+20);
        if(raw>size||n>size-raw||va>im->size||vs>im->size-va)return 0;
        Section *dest=!pe_diff(s,".text\0",6)?&im->text:!pe_diff(s,".rdata\0",7)?&im->ro:
                      !pe_diff(s,".data\0",6)?&im->data:NULL;
        if(!dest)continue;
        if(dest->p||!va||!vs||!n||(va&7))return 0;
        *dest=(Section){p+raw,va,n<vs?n:vs};
    }
    return im->text.n&&im->ro.n&&im->data.n&&im->text.va+im->text.n<=im->ro.va&&
           im->ro.va+im->ro.n<=im->data.va;
}
static int exported(const Image *im,const char *name)
{
    Section r=im->ro;
    Bytes e=at(r,im->exports,40);if(!e)return 0;
    unsigned n=pe32(e+24),count=pe32(e+20),len=(unsigned)pe_len(name)+1;
    if(!n||n>8192||!count||count>8192)return 0;
    Bytes names=at(r,pe32(e+32),4*n),ord=at(r,pe32(e+36),2*n),fn=at(r,pe32(e+28),4*count);
    if(!names||!ord||!fn)return 0;
    for(unsigned i=0;i<n;i++){
        Bytes s=at(r,pe32(names+i*4),len);
        unsigned j=word(ord+2*i);
        if(s&&!pe_diff(s,name,len))return j<count&&at(im->text,pe32(fn+4*j),1);
    }
    return 0;
}
static int contains(Bytes p,unsigned n,const char *bytes,unsigned len)
{
    for(unsigned i=0;i+len<=n;i++)if(!pe_diff(p+i,bytes,len))return 1;
    return 0;
}
/* MSVC primary CompleteObjectLocator. Require one type descriptor, one
 * zero-offset locator and one reference. Never nest whole-section searches. */
static uint32_t table(const Image *im,const char *cls)
{
    Section d=im->data,r=im->ro;unsigned w=im->w,len=(unsigned)pe_len(cls)+1;
    uint64_t td=0,col=0;uint32_t vt=0;
    for(unsigned i=2*w;i+len<=d.n;i+=w)if(!pe_diff(d.p+i,cls,len)){
        if(td)return 0;
        td=d.va+i-2*w+(w==4?im->base:0);
    }
    if(!td)return 0;
    for(unsigned i=0;i+24<=r.n;i+=4){
        Bytes c=r.p+i;
        if(pe32(c+12)!=td||pe32(c)!=(w==8)||pe32(c+4)||pe32(c+8)||
           (w==8&&pe32(c+20)!=r.va+i))continue;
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
    unsigned slot=0;
    for(;slot<SHC_SLOT_LIMIT;slot++){
        uint64_t f=method(im,vt,slot);if(!f)break;
        Bytes p=at(im->text,f,320);if(!p)continue;
        /* The IPC wrappers materialise their method label with LEA [RIP+d]
         * or PUSH imm32. Stop at padding. Reject aliases across slots. */
        for(unsigned j=0;j+7<=320;j++){
            if(p[j]==0xcc&&p[j+1]==0xcc)break;
            uint64_t r;
            if(im->w==8){
                if((p[j]!=0x48&&p[j]!=0x4c)||p[j+1]!=0x8d||(p[j+2]&0xc7)!=5)continue;
                r=f+j+7+(int32_t)pe32(p+j+3);
            }else{
                if(p[j]!=0x68)continue;
                r=pe32(p+j+1)-im->base;
            }
            for(unsigned k=lo;k<=hi;k++){
                unsigned len=(unsigned)pe_len(labels[k])+1;
                Bytes s=at(im->ro,r,len);
                if(!s||pe_diff(s,labels[k],len))continue;
                if(t->index[k]!=UINT16_MAX&&t->index[k]!=slot)return 0;
                t->index[k]=(uint16_t)slot;
            }
        }
    }
    if(slot==SHC_SLOT_LIMIT&&method(im,vt,slot))return 0;
    for(unsigned k=lo;k<=hi;k++)if(t->index[k]==UINT16_MAX)return 0;
    return 1;
}
static int engine(Image *im,ShcSlots *t)
{
    static const char version[]="CLIENTENGINE_INTERFACE_VERSION005";
    /* Necessary static checks. Confirm the engine and each live result below. */
    if(!contains(im->ro.p,im->ro.n,version,sizeof(version)))return 0;
    uint32_t vt=table(im,".?AVCSteamClient@@");
    im->engine=vt;
    static const unsigned char slots[]={2,8,13,14,69};
    static const char *const x64[]={"\x33\xc0\xeb\x17\x4c\x8d\x44\x24\x50","\x48\x8b\x43\x18",
        "\x48\x8b\x43\x20","\x48\x8b\x5c\x01\x18","\x48\x8b\x83\x18\x01"};
    static const char *const x86[]={"\x33\xc0\xeb\x14\x8d\x45\xfc","\x8b\x46\x14\x5e",
        "\x8b\x46\x18\x5e","\x8b\x74\xc8\x14","\x8b\x86\x94\x00\x00\x00"};
    for(unsigned i=0;i<sizeof(slots);i++){
        im->methods[i]=(uint32_t)method(im,vt,slots[i]);
        Bytes code=at(im->text,im->methods[i],224);
        const char *shape=im->w==8?x64[i]:x86[i];
        if(!code||!contains(code,i==3?224:128,shape,im->w==4&&i==4?6:(unsigned)pe_len(shape)))return 0;
        t->index[i]=slots[i];
    }
    return 1;
}
static int ShcResolve(Image *im,Bytes p,size_t n,unsigned kind,ShcSlots *t)
{
    *im=(Image){0};
    if(kind>2||!image(im,p,n,kind==0))return 0;
    if(kind==2)return exported(im,"SteamService_StartThread");
    memset(t->index,255,sizeof(t->index));
    return exported(im,"CreateInterface")&&engine(im,t)&&
        named(im,t,".?AVIClientUserMap@@",kUserLogOn,kUserRequestCustomBinaries)&&
        named(im,t,".?AVIClientUserMap@@",kOwnershipProbe,kOwnershipProbe)&&
        named(im,t,".?AVIClientFriendsMap@@",kFriendsSetPersonaState,kFriendsNotifyLobbyJoinRequested)&&
        named(im,t,".?AVIClientSharedConnectionMap@@",kSharedAllocate,kSharedSendMessage)&&
        named(im,t,".?AVIClientUtilsMap@@",kUtilsSetAppIDForCurrentPipe,kUtilsGetAppID);
}

/* The disk table is only a cross-check. Dispatch uses the resolver's
 * output, including every byte of each 16-bit index. */
static inline int ShcBind(ShcSlots *bound,const ShcSlots *actual,const ShcSlots *disk)
{
    if(pe_diff(actual->index,disk->index,sizeof actual->index)||
       pe_diff(actual->client,disk->client,sizeof actual->client)||
       pe_diff(actual->service,disk->service,sizeof actual->service))return 0;
    *bound=*actual;
    return 1;
}

/* MSVC stores absolute pointers on i386, image-relative references on AMD64.
 * The vptr and vtable entries themselves are absolute on both. */
static inline uint64_t pe_link(const Image *im,Bytes p)
{
    return (uint64_t)pe32(p)-(im->w==4?im->base:0);
}
static inline int pe_type(const Image *im,uint64_t desc,const char *name)
{
    unsigned n=pe_len(name)+1;
    Bytes p=at(im->data,desc,2*im->w+n);
    return p&&!pe_diff(p+2*im->w,name,n);
}
/* Follow only the first nonvirtual base at each level, using the preorder
 * subtree counts. A sibling, secondary subobject or virtual base is no proof. */
static inline int ShcPrimary(const Image *im,uint32_t vt,const char *wanted)
{
    unsigned w=im->w;
    if(vt<w||vt%w)return 0;
    Bytes top=at(im->ro,vt-w,w);if(!top)return 0;
    uint64_t col=pointer(top,w)-im->base;
    Bytes c=at(im->ro,col,w==8?24:20);
    if(!c||col%4||pe32(c)!=(w==8)||pe32(c+4)||pe32(c+8)||(w==8&&pe32(c+20)!=col))return 0;
    Bytes h=at(im->ro,pe_link(im,c+16),16);
    if(!h||pe32(h))return 0;
    unsigned count=pe32(h+8);
    if(!count||count>256)return 0;
    Bytes array=at(im->ro,pe_link(im,h+12),4*count);if(!array)return 0;
    unsigned end=count;
    for(unsigned i=0;i<end;i++){
        Bytes b=at(im->ro,pe_link(im,array+4*i),24);
        if(!b||pe32(b+8)||pe32(b+12)!=UINT32_MAX||pe32(b+16)||(pe32(b+20)&0x3f))return 0;
        unsigned nested=pe32(b+4);
        uint64_t type=pe_link(im,b);
        if(nested>=end-i||!at(im->data,type,2*w+1))return 0;
        if(!i&&(type!=pe_link(im,c+12)||nested!=count-1))return 0;
        if(!i&&vt==im->engine&&!pe_type(im,type,".?AVCSteamClient@@"))return 0;
        if(pe_type(im,type,wanted))return 1;
        end=i+1+nested;
    }
    return 0;
}
enum { SHC_ENGINE, SHC_USER, SHC_FRIENDS, SHC_UTILS, SHC_SHARED, SHC_OBJECTS };
typedef struct {uint64_t vptr[SHC_OBJECTS],entry[kSlotCount];} ShcGate;
static inline unsigned ShcClass(unsigned k)
{
    return k<kSharedAllocate?SHC_ENGINE:k<kUtilsSetAppIDForCurrentPipe?SHC_SHARED:
        k<kUserLogOn?SHC_UTILS:k<kFriendsSetPersonaState||k==kOwnershipProbe?SHC_USER:SHC_FRIENDS;
}
/* The live image is rebased to its actual load address. Only the single
 * vptr word comes from a possibly heap-allocated object (checked OS copy).
 * No method may be dispatched via a pointer read directly from the object. */
static inline int ShcObject(const Image *im,const ShcSlots *t,unsigned kind,uint64_t address,ShcGate *gate)
{
    static const char *const names[]={".?AVIClientEngine@@",".?AVIClientUser@@",".?AVIClientFriends@@",
        ".?AVIClientUtils@@",".?AVIClientSharedConnection@@"};
    if(kind>=SHC_OBJECTS||address<im->base||address-im->base>=im->size)return 0;
    uint32_t vt=(uint32_t)(address-im->base);
    if((kind==SHC_ENGINE&&vt!=im->engine)||!ShcPrimary(im,vt,names[kind]))return 0;
    for(unsigned k=0;k<kSlotCount;k++)if(ShcClass(k)==kind){
        uint64_t f=method(im,vt,t->index[k]);
        if(!f||(kind==SHC_ENGINE&&im->methods[k]!=f))return 0;
        gate->entry[k]=im->base+f;
    }
    gate->vptr[kind]=address;return 1;
}
static inline int ShcBeforeLogin(const Image *im,const ShcSlots *t,const uint64_t vptr[SHC_OBJECTS],
                                 int user,int pipe,ShcGate *out)
{
    ShcGate next={0};
    if(!user||!pipe)return 0;
    for(unsigned i=0;i<SHC_OBJECTS;i++)if(!ShcObject(im,t,i,vptr[i],&next))return 0;
    *out=next;return 1;
}
#endif
