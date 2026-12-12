/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Steam VDF/KeyValues parser (app names, oslist) | Parser VDF/KeyValues Steam (nazwy aplikacji, oslist) */
#include "steam_vdf.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
typedef struct {SteamSlice s;size_t at;int error,truncated;} Tokens;
static int space(unsigned char c){return c==' '||c=='\t'||c=='\r'||c=='\n';}
static int token(Tokens *t,char *out,size_t cap){
 out[0]=0;t->truncated=0;
 for(;;){while(t->at<t->s.size&&space(t->s.data[t->at]))++t->at;if(t->at+1<t->s.size&&t->s.data[t->at]=='/'&&t->s.data[t->at+1]=='/'){while(t->at<t->s.size&&t->s.data[t->at]!='\n')++t->at;}else break;}
 if(t->at==t->s.size||(t->at+1==t->s.size&&t->s.data[t->at]==0)){t->at=t->s.size;return 0;}
 unsigned char c=t->s.data[t->at++];if(c=='{')return 1;if(c=='}')return 2;int quoted=c=='"',closed=!quoted;size_t n=0;
 if(!quoted)--t->at;
 while(t->at<t->s.size){c=t->s.data[t->at];if(quoted&&c=='"'){++t->at;closed=1;break;}if(!quoted&&(space(c)||c=='{'||c=='}'))break;++t->at;if(!c){t->error=1;return -1;}
  if(quoted&&c=='\\'){if(t->at==t->s.size){t->error=1;return -1;}c=t->s.data[t->at++];if(c=='n')c='\n';else if(c=='t')c='\t';else if(c=='r')c='\r';}
  if(n+1<cap)out[n++]=(char)c;else t->truncated=1;
 }
 out[n]=0;if(!closed||(!quoted&&!n)){t->error=1;return -1;}return 3;
}
int steam_vdf_clean_name(char *name,int truncated){
 unsigned char out[257];size_t in=0,n=0;int previous_space=1;
 while(name[in]){unsigned char c=(unsigned char)name[in];if(c<128){if(n>=256)break;++in;if(c<32||c==127||space(c))c=' ';if(c==' '&&previous_space)continue;previous_space=c==' ';out[n++]=c;continue;}
  unsigned bytes=c>=0xc2&&c<=0xdf?2:c>=0xe0&&c<=0xef?3:c>=0xf0&&c<=0xf4?4:0;uint32_t cp=c&((1u<<(7-bytes))-1u);if(!bytes)return -1;
  unsigned i;for(i=1;i<bytes;++i){unsigned char d=(unsigned char)name[in+i];if(!d){if(truncated)goto done;return -1;}if((d&0xc0)!=0x80)return -1;cp=(cp<<6)|(d&63);}
  if((bytes==3&&cp<0x800)||(bytes==4&&cp<0x10000)||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff))return -1;if(n+bytes>256)break;memcpy(out+n,name+in,bytes);n+=bytes;in+=bytes;previous_space=0;
 }
 done:while(n&&out[n-1]==' ')--n;out[n]=0;memcpy(name,out,n+1);return 0;
}
int steam_artwork_path_valid(const char *path){
 if(!path||!path[0]||strlen(path)>128)return 0;const char *p=path,*slash=strchr(p,'/');if(slash){if(slash-p!=40)return 0;for(unsigned i=0;i<40;++i)if(!((p[i]>='0'&&p[i]<='9')||(p[i]>='a'&&p[i]<='f')))return 0;p=slash+1;}
 const char *dot=strrchr(p,'.');if(!dot||dot==p||dot-p>80||(strcmp(dot,".jpg")&&strcmp(dot,".png")))return 0;for(;p<dot;++p)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='_'||*p=='-'))return 0;return 1;
}
int steam_vdf_app(SteamSlice input,ContractApp *app,char artwork[129]){return steam_vdf_app_os(input,app,artwork,NULL);}
/* oslist token match: "windows" as one comma-separated entry (case-insensitive). */
static int os_windows(const char *list){
 for(const char *p=list;;){const char *end=p;while(*end&&*end!=',')++end;const char *a=p,*b=end;while(a<b&&*a==' ')++a;while(b>a&&b[-1]==' ')--b;
  if(b-a==7){char word[8];memcpy(word,a,7);word[7]=0;if(steam_vdf_key(word,"windows"))return 1;}if(!*end)return 0;p=end+1;}
}
int steam_vdf_app_os(SteamSlice input,ContractApp *app,char artwork[129],signed char *windows){
 if(windows)*windows=-1;
 if(!input.data||!input.size||input.size>2u*1024u*1024u)return -1;
 Tokens t={.s=input};char path[32][65],key[257],value[257];unsigned depth=0;int name_seen=0,type_seen=0,root_seen=0;app->name[0]=app->source_type[0]=0;app->app_type=5;strcpy(artwork,"library_600x900.jpg");
 for(;;){int k=token(&t,key,sizeof(key));if(!k)break;if(k==2){if(!depth)return -1;--depth;continue;}if(k!=3)return -1;int key_truncated=t.truncated;int v=token(&t,value,sizeof(value));if(v==1){if(depth==32)return -1;if(!depth){if(root_seen++||strcmp(key,"appinfo"))return -1;}if(key_truncated||strlen(key)>64)strcpy(path[depth],"?");else strcpy(path[depth],key);++depth;continue;}if(v!=3||!depth)return -1;
  if(depth==1&&!strcmp(key,"appid")){char *end;unsigned long n=strtoul(value,&end,10);if(!*value||*end||n!=app->appid)return -1;}
  if(depth==2&&!strcmp(path[1],"common")){
   if(!strcmp(key,"name")){if(name_seen++||steam_vdf_clean_name(value,t.truncated))return -1;memcpy(app->name,value,strlen(value)+1);}
   if(windows&&!strcmp(key,"oslist")&&value[0])*windows=(signed char)os_windows(value);
   if(!strcmp(key,"type")){if(type_seen++)return -1;size_t n=strlen(value);if(n&&n<=48){int valid=1;for(size_t i=0;i<n;++i){if(value[i]>='A'&&value[i]<='Z')value[i]+=32;if(!((value[i]>='a'&&value[i]<='z')||(value[i]>='0'&&value[i]<='9')||value[i]=='_'))valid=0;}if(valid)strcpy(app->source_type,value);}}
  }
  if(depth==5&&!strcmp(path[1],"common")&&!strcmp(path[2],"library_assets_full")&&!strcmp(path[3],"library_capsule")&&!strcmp(path[4],"image")&&!strcmp(key,"english")&&steam_artwork_path_valid(value))strcpy(artwork,value);
 }
 if(t.error||depth||root_seen!=1)return -1;const char *s=app->source_type;
 app->app_type=!s[0]||!strcmp(s,"unknown")?5:!strcmp(s,"game")?0:!strcmp(s,"dlc")?1:!strcmp(s,"demo")?3:!strcmp(s,"tool")||!strcmp(s,"server")||!strcmp(s,"dedicatedserver")||!strcmp(s,"config")?2:4;return 0;
}
typedef struct {SteamSlice data;size_t at,items;uint32_t package;uint32_t *ids;size_t capacity,count;uint32_t *depots;size_t depot_capacity,depot_count;int root_seen;int64_t billing;} BinaryKV;
static int cstring(BinaryKV *b,char *out,size_t cap){size_t start=b->at;while(b->at<b->data.size&&b->data.data[b->at])++b->at;if(b->at==b->data.size)return -1;size_t n=b->at-start;if(out){if(n>=cap)return -1;memcpy(out,b->data.data+start,n);out[n]=0;}++b->at;return 0;}
static int kv_object(BinaryKV *b,unsigned depth,int list){
 if(depth>32)return -1;unsigned children=0;
 while(b->at<b->data.size){if(++b->items>200000)return -1;unsigned type=b->data.data[b->at++];if(type==8||type==11)return 0;char name[129];if(cstring(b,name,sizeof(name)))return -1;if(type==0&&!name[0]&&!children){if(cstring(b,name,sizeof(name)))return -1;}
  if(!depth){char expected[16];snprintf(expected,sizeof(expected),"%u",b->package);if(type!=0||strcmp(name,expected)||b->root_seen++)return -1;}
  ++children;if(list&&type!=2)return -1;if(type==0){if(kv_object(b,depth+1,!strcmp(name,"appids")?1:b->depots&&!strcmp(name,"depotids")?2:0))return -1;continue;}
  if(type==1){if(cstring(b,NULL,0))return -1;continue;}
  size_t n=type==2||type==3||type==4||type==6?4:type==7||type==10?8:0;if(!n||n>b->data.size-b->at)return -1;
  if(list==1){if(type!=2||b->count>=b->capacity)return -1;uint32_t id=steam_le32(b->data.data+b->at);if(!id)return -1;b->ids[b->count++]=id;}
  if(list==2){if(type!=2||b->depot_count>=b->depot_capacity)return -1;uint32_t id=steam_le32(b->data.data+b->at);if(!id)return -1;b->depots[b->depot_count++]=id;}
  if(depth==1&&type==2&&!strcmp(name,"billingtype"))b->billing=steam_le32(b->data.data+b->at);
  b->at+=n;
 }return -1;
}
int steam_kv_package_ids(SteamSlice input,uint32_t package,uint32_t *ids,size_t cap,size_t *count,uint32_t *depots,size_t depot_cap,size_t *depot_count){return steam_kv_package_billing(input,package,ids,cap,count,depots,depot_cap,depot_count,NULL);}
int steam_kv_package_billing(SteamSlice input,uint32_t package,uint32_t *ids,size_t cap,size_t *count,uint32_t *depots,size_t depot_cap,size_t *depot_count,int64_t *billing){
 /* PICS prefixes package BinaryKV with a little-endian uint32 version.
  * SteamKit skips four bytes here; steamclient requires marker 1. */
 if(!input.data||input.size<5||input.size>2u*1024u*1024u||steam_le32(input.data)!=1||!ids||!count||(depots&&!depot_count))return -1;BinaryKV b={.data=input,.at=4,.package=package,.ids=ids,.capacity=cap,.depots=depots,.depot_capacity=depot_cap,.billing=-1};if(kv_object(&b,0,0)||!b.root_seen)return -1;while(b.at<input.size){unsigned c=input.data[b.at++];if(c!=0&&c!=8&&c!=11)return -1;}*count=b.count;if(depots)*depot_count=b.depot_count;if(billing)*billing=b.billing;return 0;
}
int steam_kv_package(SteamSlice input,uint32_t package,uint32_t *ids,size_t cap,size_t *count){return steam_kv_package_ids(input,package,ids,cap,count,NULL,0,NULL);}
int steam_vdf_key(const char *a,const char *b){
 for(;;++a,++b){unsigned char x=(unsigned char)*a,y=(unsigned char)*b;if(x>='A'&&x<='Z')x+=32;if(y>='A'&&y<='Z')y+=32;if(x!=y)return 0;if(!x)return 1;}
}
/* Generic text KeyValues walk for sections the catalog does not need (depots,
 * config/launch, ufs). Same tokenizer and limits as steam_vdf_app. */
int steam_vdf_walk(SteamSlice input,size_t limit,SteamVdfVisitor visit,void *ctx){
 if(!input.data||!input.size||input.size>STEAM_VDF_TEXT_LIMIT||!visit||limit<64||limit>65536)return -1;
 while(input.size&&!input.data[input.size-1])--input.size;if(!input.size)return -1;
 char names[STEAM_VDF_DEPTH][65],key[257],value[65536];const char *path[STEAM_VDF_DEPTH];for(unsigned i=0;i<STEAM_VDF_DEPTH;++i)path[i]=names[i];
 Tokens t={.s=input};unsigned depth=0;int root_seen=0,rc;
 for(;;){
  int k=token(&t,key,sizeof(key));if(!k)break;
  if(k==2){if(!depth)return -1;--depth;SteamVdfNode node={depth,path,names[depth],NULL,0};if((rc=visit(ctx,STEAM_VDF_CLOSE,&node)))return rc;continue;}
  if(k!=3)return -1;int key_truncated=t.truncated;int v=token(&t,value,limit);
  if(v==1){if(depth==STEAM_VDF_DEPTH)return -1;if(!depth&&root_seen++)return -1;if(key_truncated||strlen(key)>64)strcpy(names[depth],"?");else strcpy(names[depth],key);
   SteamVdfNode node={depth,path,names[depth],NULL,key_truncated};++depth;if((rc=visit(ctx,STEAM_VDF_OPEN,&node)))return rc;continue;}
  if(v!=3||!depth)return -1;SteamVdfNode node={depth,path,key,value,t.truncated||key_truncated};if((rc=visit(ctx,STEAM_VDF_VALUE,&node)))return rc;
 }
 return t.error||depth||root_seen!=1?-1:0;
}
