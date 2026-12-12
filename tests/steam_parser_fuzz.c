/* SPDX-License-Identifier: GPL-3.0-or-later
 * Deterministic malformed-input corpus under address/undefined sanitizers. */
#include "steam_wire.h"
#include "steam_vdf.h"
#include "steam_inflate.h"
#include <stdint.h>
#include <string.h>
static uint32_t rng=0x533344;
static unsigned next(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
int main(void){
 unsigned char data[1024],out[1024];uint32_t ids[32];char path[129];
 const unsigned char binary[]={1,0,0,0,0,'1','0',0,0,'a','p','p','i','d','s',0,2,'0',0,20,0,0,0,8,8,8};
 const char seed[]="\"appinfo\" { \"common\" { \"name\" \"Name\" \"type\" \"game\" } }";
 for(unsigned i=0;i<30000;++i){size_t size=next()%sizeof(data);for(size_t j=0;j<size;++j)data[j]=(unsigned char)next();
  if(i%3==0){size=sizeof(seed)-1;memcpy(data,seed,size);for(unsigned j=0;j<1+next()%8;++j)data[next()%size]=(unsigned char)next();}
  if(i%3==1){size=sizeof(binary);memcpy(data,binary,size);for(unsigned j=0;j<1+next()%8;++j)data[next()%size]=(unsigned char)next();}
  SteamSlice bytes={data,size};(void)sr_valid(bytes);uint64_t value=0;SteamSlice blob;(void)sr_u64(bytes,1,&value);(void)sr_slice(bytes,2,&blob);
  ContractApp app={.appid=20};(void)steam_vdf_app(bytes,&app,path);size_t count=0;(void)steam_kv_package(bytes,10,ids,32,&count);
  (void)steam_gunzip(data,size,out,1+next()%sizeof(out));
 }
 return 0;
}
