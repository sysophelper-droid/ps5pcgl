/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pure data. Exercise the same PE, live RTTI and pre-token gate as both hosts. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include "../host/core/client_pe.h"
static unsigned char pe[0x1a000];
static unsigned w;
static uint64_t base;
static unsigned tokens;
static void put32(unsigned off,uint32_t v)
{
    assert(off<=sizeof(pe)-4);
    for(unsigned i=0;i<4;i++)pe[off+i]=(uint8_t)(v>>(8*i));
}
static void ptr(unsigned off,unsigned rva)
{
    put32(off,(uint32_t)(base+rva));
    if(w==8)put32(off+4,(uint32_t)((base+rva)>>32));
}
static void link_at(unsigned off,unsigned rva)
{
    put32(off,rva+(w==4?(uint32_t)base:0));
}
static unsigned vt(unsigned i){return 0x11000+0x900*i;}
static unsigned col(unsigned i){return 0x14000+i*0x200;}
static unsigned td(unsigned i){return 0x18000+i*0x200;}
static void hierarchy(unsigned i,const char *cls,const char *iface)
{
    unsigned c=col(i),d=td(i);
    strcpy((char *)pe+d+2*w,cls);strcpy((char *)pe+d+128+2*w,iface);
    put32(c,w==8);link_at(c+12,d);link_at(c+16,c+32);
    if(w==8)link_at(c+20,c);
    put32(c+40,2);link_at(c+44,c+48);
    link_at(c+48,c+64);link_at(c+52,c+96);
    link_at(c+64,d);put32(c+68,1);put32(c+76,UINT32_MAX);
    link_at(c+96,d+128);put32(c+108,UINT32_MAX);
    ptr(vt(i)-w,c);
    for(unsigned j=0;j<270;j++)ptr(vt(i)+w*j,0x1000);
}
static void section(unsigned off,const char *s,unsigned rva,unsigned n)
{
    strcpy((char *)pe+off,s);
    put32(off+8,n);put32(off+12,rva);put32(off+16,n);put32(off+20,rva);
}
static void fixture(unsigned width)
{
    w=width;base=w==8?UINT64_C(0x180000000):0x38000000;
    memset(pe,0,sizeof(pe));
    put32(0,0x5a4d);put32(60,0x80);put32(128,0x4550);
    put32(132,(3<<16)|(w==8?0x8664:0x14c));put32(148,0x200000f0);
    unsigned o=152;put32(o,w==8?523:267);ptr(o+(w==8?24:28),0);put32(o+56,sizeof(pe));
    put32(o+(w==8?112:96),0x10000);
    section(o+240,".text",4096,0xf000);section(o+280,".rdata",0x10000,0x8000);section(o+320,".data",0x18000,0x2000);
    put32(0x10014,1);put32(0x10018,1);put32(0x1001c,0x10040);put32(0x10020,0x10044);put32(0x10024,0x10048);
    put32(0x10040,0x1000);put32(0x10044,0x10050);strcpy((char *)pe+0x10050,"CreateInterface");
    strcpy((char *)pe+0x10080,"CLIENTENGINE_INTERFACE_VERSION005");
    hierarchy(0,".?AVCSteamClient@@",".?AVIClientEngine@@");
    hierarchy(1,".?AVIClientUserMap@@",".?AVIClientUser@@");
    hierarchy(2,".?AVIClientFriendsMap@@",".?AVIClientFriends@@");
    hierarchy(3,".?AVIClientUtilsMap@@",".?AVIClientUtils@@");
    hierarchy(4,".?AVIClientSharedConnectionMap@@",".?AVIClientSharedConnection@@");
    static const char *x64[]={"\x33\xc0\xeb\x17\x4c\x8d\x44\x24\x50","\x48\x8b\x43\x18","\x48\x8b\x43\x20",
        "\x48\x8b\x5c\x01\x18","\x48\x8b\x83\x18\x01"};
    static const char *x86[]={"\x33\xc0\xeb\x14\x8d\x45\xfc","\x8b\x46\x14\x5e","\x8b\x46\x18\x5e",
        "\x8b\x74\xc8\x14","\x8b\x86\x94\x00\x00\x00"};
    unsigned pos[]={2,8,13,14,69};
    for(unsigned i=0;i<kSlotCount;i++){
        unsigned f=0x2000+i*512,j=i<5?pos[i]:i==kUserSetLoginToken?260:i+17;
        ptr(vt(ShcClass(i))+j*w,f);
        if(i<5){
            const char *shape=w==8?x64[i]:x86[i];
            memcpy(pe+f,shape,w==4&&i==4?6:strlen(shape));
        }else{
            unsigned a=0x16000+64*i;
            strcpy((char *)pe+a,labels[i]);
            if(w==8){memcpy(pe+f,"\x48\x8d\x35",3);put32(f+3,a-f-7);}
            else {pe[f]=0x68;ptr(f+1,a);}
        }
    }
}
static int attempt(const Image *im,const ShcSlots *t,uint64_t *v,int user,int pipe)
{
    ShcGate g;
    if(!ShcBeforeLogin(im,t,v,user,pipe,&g))return 0;
    assert(g.entry[kUserSetLoginToken]==base+0x2000+kUserSetLoginToken*512);
    tokens++;return 1;
}
static void check(unsigned width)
{
    fixture(width);
    ShcSlots t={0};Image im;
    memset(t.client,'d',64);if(w==4)memset(t.service,'e',64);
    assert(!ShcAbi(t.client,t.service,w==4));
    assert(ShcResolve(&im,pe,sizeof(pe),w==4,&t)&&ShcTableValid(&t,t.client,t.service,w==4));
    for(unsigned i=5;i<kSlotCount;i++)assert(t.index[i]==(i==kUserSetLoginToken?260:i+17));
    uint64_t v[SHC_OBJECTS];
    for(unsigned i=0;i<SHC_OBJECTS;i++)v[i]=base+vt(i);
    ShcSlots disk=t,bound={0};
    for(unsigned k=0;k<kSlotCount;k++)for(unsigned byte=0;byte<2;byte++){
        disk=t;disk.index[k]^=(uint16_t)(1u<<(byte*8));
        assert(!ShcBind(&bound,&t,&disk));
    }
    disk=t;assert(ShcBind(&bound,&t,&disk));
    disk.index[kUserSetLoginToken]++;
    assert(bound.index[kUserSetLoginToken]==260&&attempt(&im,&bound,v,1,1));
    unsigned saved=tokens;
    assert(!attempt(&im,&t,v,0,1)&&!attempt(&im,&t,v,1,0));
    for(unsigned i=0;i<SHC_OBJECTS;i++){
        uint64_t original=v[i];v[i]=0;assert(!attempt(&im,&t,v,1,1));
        v[i]=base+sizeof(pe);assert(!attempt(&im,&t,v,1,1));
        v[i]=base+vt((i+1)%5);assert(!attempt(&im,&t,v,1,1));v[i]=original;
        unsigned c=col(i);
        put32(c+4,4);assert(!attempt(&im,&t,v,1,1));put32(c+4,0);
        put32(c+104,8);assert(!attempt(&im,&t,v,1,1));put32(c+104,0);
        put32(c+108,0);assert(!attempt(&im,&t,v,1,1));put32(c+108,UINT32_MAX);
        put32(c+40,UINT32_MAX);assert(!attempt(&im,&t,v,1,1));put32(c+40,2);
        pe[td(i)+128+2*w+5]^=1;assert(!attempt(&im,&t,v,1,1));pe[td(i)+128+2*w+5]^=1;
        link_at(c+16,sizeof(pe)-4);assert(!attempt(&im,&t,v,1,1));link_at(c+16,c+32);
    }
    ptr(vt(0)+w*2,0x2001);assert(!attempt(&im,&t,v,1,1));
    ptr(vt(0)+w*2,0x2000);ptr(vt(1)+w*t.index[kUserSetLoginToken],sizeof(pe)+1);
    assert(!attempt(&im,&t,v,1,1)&&tokens==saved);
    fixture(width);ptr(vt(1)+w,0x2000+kUserSetLoginToken*512);
    assert(!ShcResolve(&im,pe,sizeof(pe),w==4,&t));
    fixture(width);pe[0x2000]=0;assert(!ShcResolve(&im,pe,sizeof(pe),w==4,&t));
}
#include "host_trial_test.h"
int main(void)
{
    host_trial(4);host_trial(8);
    check(4);check(8);assert(tokens==2);
    puts("Client ABI: unseen x86 and x64 layouts accepted, invalid objects refused before token");
    return 0;
}
