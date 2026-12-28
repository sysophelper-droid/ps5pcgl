/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Private, bounded, versioned cache of library metadata | Prywatna, ograniczona, wersjonowana pamięć podręczna metadanych biblioteki */
#include "metadata_cache.h"
#include "memory_budget.h"
#include "library_merge.h"   /* LIBRARY_EPIC_MAX only (no link dependency) */
#include "settings_store.h"
#include "app_paths.h"
#include "game_id.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
enum { HEADER=192, RECORD=322, BLOCK=RECORD*200 };
#ifdef METADATA_CACHE_TEST
int metadata_cache_checkpoint(int stage);
#define checkpoint(n) metadata_cache_checkpoint(n)
#else
#define checkpoint(n) 0
#endif
static const uint32_t crc_table[256]={
    0x00000000u,0x77073096u,0xee0e612cu,0x990951bau,0x076dc419u,0x706af48fu,0xe963a535u,0x9e6495a3u,
    0x0edb8832u,0x79dcb8a4u,0xe0d5e91eu,0x97d2d988u,0x09b64c2bu,0x7eb17cbdu,0xe7b82d07u,0x90bf1d91u,
    0x1db71064u,0x6ab020f2u,0xf3b97148u,0x84be41deu,0x1adad47du,0x6ddde4ebu,0xf4d4b551u,0x83d385c7u,
    0x136c9856u,0x646ba8c0u,0xfd62f97au,0x8a65c9ecu,0x14015c4fu,0x63066cd9u,0xfa0f3d63u,0x8d080df5u,
    0x3b6e20c8u,0x4c69105eu,0xd56041e4u,0xa2677172u,0x3c03e4d1u,0x4b04d447u,0xd20d85fdu,0xa50ab56bu,
    0x35b5a8fau,0x42b2986cu,0xdbbbc9d6u,0xacbcf940u,0x32d86ce3u,0x45df5c75u,0xdcd60dcfu,0xabd13d59u,
    0x26d930acu,0x51de003au,0xc8d75180u,0xbfd06116u,0x21b4f4b5u,0x56b3c423u,0xcfba9599u,0xb8bda50fu,
    0x2802b89eu,0x5f058808u,0xc60cd9b2u,0xb10be924u,0x2f6f7c87u,0x58684c11u,0xc1611dabu,0xb6662d3du,
    0x76dc4190u,0x01db7106u,0x98d220bcu,0xefd5102au,0x71b18589u,0x06b6b51fu,0x9fbfe4a5u,0xe8b8d433u,
    0x7807c9a2u,0x0f00f934u,0x9609a88eu,0xe10e9818u,0x7f6a0dbbu,0x086d3d2du,0x91646c97u,0xe6635c01u,
    0x6b6b51f4u,0x1c6c6162u,0x856530d8u,0xf262004eu,0x6c0695edu,0x1b01a57bu,0x8208f4c1u,0xf50fc457u,
    0x65b0d9c6u,0x12b7e950u,0x8bbeb8eau,0xfcb9887cu,0x62dd1ddfu,0x15da2d49u,0x8cd37cf3u,0xfbd44c65u,
    0x4db26158u,0x3ab551ceu,0xa3bc0074u,0xd4bb30e2u,0x4adfa541u,0x3dd895d7u,0xa4d1c46du,0xd3d6f4fbu,
    0x4369e96au,0x346ed9fcu,0xad678846u,0xda60b8d0u,0x44042d73u,0x33031de5u,0xaa0a4c5fu,0xdd0d7cc9u,
    0x5005713cu,0x270241aau,0xbe0b1010u,0xc90c2086u,0x5768b525u,0x206f85b3u,0xb966d409u,0xce61e49fu,
    0x5edef90eu,0x29d9c998u,0xb0d09822u,0xc7d7a8b4u,0x59b33d17u,0x2eb40d81u,0xb7bd5c3bu,0xc0ba6cadu,
    0xedb88320u,0x9abfb3b6u,0x03b6e20cu,0x74b1d29au,0xead54739u,0x9dd277afu,0x04db2615u,0x73dc1683u,
    0xe3630b12u,0x94643b84u,0x0d6d6a3eu,0x7a6a5aa8u,0xe40ecf0bu,0x9309ff9du,0x0a00ae27u,0x7d079eb1u,
    0xf00f9344u,0x8708a3d2u,0x1e01f268u,0x6906c2feu,0xf762575du,0x806567cbu,0x196c3671u,0x6e6b06e7u,
    0xfed41b76u,0x89d32be0u,0x10da7a5au,0x67dd4accu,0xf9b9df6fu,0x8ebeeff9u,0x17b7be43u,0x60b08ed5u,
    0xd6d6a3e8u,0xa1d1937eu,0x38d8c2c4u,0x4fdff252u,0xd1bb67f1u,0xa6bc5767u,0x3fb506ddu,0x48b2364bu,
    0xd80d2bdau,0xaf0a1b4cu,0x36034af6u,0x41047a60u,0xdf60efc3u,0xa867df55u,0x316e8eefu,0x4669be79u,
    0xcb61b38cu,0xbc66831au,0x256fd2a0u,0x5268e236u,0xcc0c7795u,0xbb0b4703u,0x220216b9u,0x5505262fu,
    0xc5ba3bbeu,0xb2bd0b28u,0x2bb45a92u,0x5cb36a04u,0xc2d7ffa7u,0xb5d0cf31u,0x2cd99e8bu,0x5bdeae1du,
    0x9b64c2b0u,0xec63f226u,0x756aa39cu,0x026d930au,0x9c0906a9u,0xeb0e363fu,0x72076785u,0x05005713u,
    0x95bf4a82u,0xe2b87a14u,0x7bb12baeu,0x0cb61b38u,0x92d28e9bu,0xe5d5be0du,0x7cdcefb7u,0x0bdbdf21u,
    0x86d3d2d4u,0xf1d4e242u,0x68ddb3f8u,0x1fda836eu,0x81be16cdu,0xf6b9265bu,0x6fb077e1u,0x18b74777u,
    0x88085ae6u,0xff0f6a70u,0x66063bcau,0x11010b5cu,0x8f659effu,0xf862ae69u,0x616bffd3u,0x166ccf45u,
    0xa00ae278u,0xd70dd2eeu,0x4e048354u,0x3903b3c2u,0xa7672661u,0xd06016f7u,0x4969474du,0x3e6e77dbu,
    0xaed16a4au,0xd9d65adcu,0x40df0b66u,0x37d83bf0u,0xa9bcae53u,0xdebb9ec5u,0x47b2cf7fu,0x30b5ffe9u,
    0xbdbdf21cu,0xcabac28au,0x53b39330u,0x24b4a3a6u,0xbad03605u,0xcdd70693u,0x54de5729u,0x23d967bfu,
    0xb3667a2eu,0xc4614ab8u,0x5d681b02u,0x2a6f2b94u,0xb40bbe37u,0xc30c8ea1u,0x5a05df1bu,0x2d02ef8du,
};
static uint32_t crc(uint32_t state,const unsigned char *p,size_t n)
{for(size_t i=0;i<n;++i)state=(state>>8)^crc_table[(state^p[i])&255];return state;}
static void put(unsigned char *p,uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint64_t get(const unsigned char *p,unsigned n){uint64_t v=0;for(unsigned i=0;i<n;++i)v|=(uint64_t)p[i]<<(8*i);return v;}
static int hex(char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');}
/* Item 66: one cache file per provider. Steam keeps metadata.bin with the SteamID digits in the owner field; the
 * other providers write metadata-<key>.bin with the key in the owner field and the account (Epic 32 lowercase hex,
 * GOG 1..20 digits, local "local") in the 32 header bytes at 160, every id tagged with the provider. */
typedef struct {unsigned provider;const char *file,*temporary;char key[8],account[33];} Target;
static int target_of(unsigned provider,const char *owner,Target *t)
{
 static const char *const files[PROVIDER_COUNT][2]={{"metadata.bin","metadata.tmp"},{"metadata-epic.bin","metadata-epic.tmp"},
  {"metadata-gog.bin","metadata-gog.tmp"},{"metadata-local.bin","metadata-local.tmp"}};
 memset(t,0,sizeof(*t));if(provider>=PROVIDER_COUNT)return 0;
 t->provider=provider;t->file=files[provider][0];t->temporary=files[provider][1];
 if(!owner)return 1;size_t n=strlen(owner);
 if(provider==PROVIDER_STEAM)return 1;   /* digits checked by identity() */
 if(provider==PROVIDER_EPIC){if(n!=32)return 0;for(size_t i=0;i<n;++i)if(!hex(owner[i]))return 0;}
 else if(provider==PROVIDER_GOG){if(!n||n>20||owner[0]=='0')return 0;for(size_t i=0;i<n;++i)if(owner[i]<'0'||owner[i]>'9')return 0;}
 else if(strcmp(owner,"local"))return 0;
 snprintf(t->key,sizeof(t->key),"%s",game_id_provider_key(provider));memcpy(t->account,owner,n+1);return 1;
}
static int identity(const Target *t,const char *owner,const char *binding)
{
 if(!owner||!binding||strlen(binding)!=64)return 0;
 for(unsigned i=0;i<64;++i)if(!hex(binding[i]))return 0;
 if(t->provider!=PROVIDER_STEAM)return 1;   /* account checked by target_of() */
 if(strlen(owner)<1||strlen(owner)>20||owner[0]=='0')return 0;
 uint64_t n=0;for(const char *p=owner;*p;++p){if(*p<'0'||*p>'9'||n>(UINT64_MAX-(unsigned)(*p-'0'))/10)return 0;n=n*10+(unsigned)(*p-'0');}
 return 1;
}
static int text_valid(const char *p,size_t capacity,int source)
{
 size_t length=0;while(length<capacity&&p[length])++length;if(length==capacity)return 0;
 if(source){for(size_t i=0;i<length;++i)if(!((p[i]>='a'&&p[i]<='z')||(p[i]>='0'&&p[i]<='9')||p[i]=='_'))return 0;return 1;}
 const unsigned char *s=(const unsigned char *)p;size_t i=0;
 while(i<length){uint32_t code=s[i++];unsigned rest=0;
  if(code<0x20||code==0x7f)return 0;
  if(code<0x80)continue;
  if(code>=0xc2&&code<=0xdf){rest=1;code&=31;}
  else if(code>=0xe0&&code<=0xef){rest=2;code&=15;}
  else if(code>=0xf0&&code<=0xf4){rest=3;code&=7;}else return 0;
  if(i+rest>length)return 0;
  for(unsigned j=0;j<rest;++j){unsigned b=s[i++];if((b&0xc0)!=0x80)return 0;code=(code<<6)|(b&63);}
  if((rest==1&&code<0x80)||(rest==2&&code<0x800)||(rest==3&&code<0x10000)||(code>=0xd800&&code<=0xdfff)||code>0x10ffff)return 0;
 }
 return 1;
}
static int validate(const MetadataSnapshot *s,unsigned provider)
{
 if(!s||s->count>CONTRACT_MAX_LIBRARY_GAMES||(provider==PROVIDER_EPIC&&s->count>LIBRARY_EPIC_MAX)||s->packages>CONTRACT_MAX_LIBRARY_GAMES||(!s->apps&&s->count)||s->show_playtime<0||s->show_playtime>1||s->playtime_ready<0||s->playtime_ready>1||s->synchronized_at>253402300799ULL||s->playtime_sync>253402300799ULL||s->updated_at>253402300799ULL)return 0;
 uint32_t counts[6]={0},missing=0,known=0,zero=0;
 for(uint32_t i=0;i<s->count;++i){const ContractApp *a=&s->apps[i];
  if(!a->appid||(i&&a->appid<=s->apps[i-1].appid)||a->app_type<0||a->app_type>5||(a->has_playtime!=0&&a->has_playtime!=1)||!text_valid(a->name,sizeof(a->name),0)||!text_valid(a->source_type,sizeof(a->source_type),1)||(!a->has_playtime&&a->playtime_minutes))return 0;
  if(provider==PROVIDER_STEAM?!game_id_steam_appid(a->appid):(!game_id_valid(a->appid)||GAME_ID_PROVIDER(a->appid)!=provider))return 0;   /* Steam: AppID < 2^28 (game_id.h) */
  if(a->entitlement&&(provider!=PROVIDER_STEAM||a->app_type||a->entitlement!=CONTRACT_FAMILY))return 0;
  counts[a->app_type]++;missing+=!a->name[0];known+=a->has_playtime;zero+=a->has_playtime&&!a->playtime_minutes;
 }
 return !memcmp(counts,s->counts,sizeof(counts))&&missing==s->missing_names&&(!s->show_playtime?(!known&&!s->playtime_ready&&!s->playtime_sync):
   s->playtime_counts[0]==known&&s->playtime_counts[1]==zero&&s->playtime_counts[2]==s->count-known&&
   (s->playtime_ready?(s->playtime_sync>0):(!known&&!s->playtime_sync)));
}
static void encode_app(unsigned char out[RECORD],const ContractApp *a)
{memset(out,0,RECORD);put(out,a->appid,4);put(out+4,(unsigned)a->app_type,3);out[7]=a->entitlement;put(out+8,(unsigned)a->has_playtime,4);put(out+12,a->playtime_minutes,4);memcpy(out+16,a->name,strlen(a->name));memcpy(out+273,a->source_type,strlen(a->source_type));}
static int safe_file(const char *directory,const char *name,int flags,unsigned owner)
{
 char p[1200];snprintf(p,sizeof(p),"%s/%s",directory,name);int fd=open(p,flags|O_NOFOLLOW,0600);if(fd<0)return -1;
 struct stat s;if(fstat(fd,&s)||!S_ISREG(s.st_mode)||(s.st_mode&0777)!=0600||s.st_uid!=owner||!settings_file_links_valid(directory,s.st_nlink)){close(fd);errno=EPERM;return -1;}return fd;
}
static int directory_open(const char *directory,int *lock,unsigned *owner)
{
 *lock=-1;if(!directory||directory[0]!='/'||strlen(directory)>1000){errno=EINVAL;return -1;}
 int fd=open(directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return -1;struct stat s;if(fstat(fd,&s)){close(fd);return -1;}
 int allowed=s.st_uid==geteuid();
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
 allowed|=s.st_uid==0&&app_paths_is_private_root(directory);
#endif
 if(!S_ISDIR(s.st_mode)||(s.st_mode&0777)!=0700||!allowed){close(fd);errno=EPERM;return -1;}
 *owner=s.st_uid;*lock=safe_file(directory,"metadata.lock",O_RDWR|O_CREAT,*owner);
 if(*lock<0||settings_lock_wait(*lock)){if(*lock>=0)close(*lock);close(fd);*lock=-1;return -1;}return fd;
}
static int remove_file(const char *directory,const char *name,unsigned owner)
{
 int fd=safe_file(directory,name,O_RDONLY,owner);if(fd<0)return errno==ENOENT?0:-1;close(fd);
 char p[1200];snprintf(p,sizeof(p),"%s/%s",directory,name);return unlink(p);
}
static int transfer(int fd,void *buffer,size_t n,int writing)
{
 unsigned char *p=buffer;size_t used=0;while(used<n){ssize_t done=writing?write(fd,p+used,n-used):read(fd,p+used,n-used);
  if(done<0&&errno==EINTR)continue;if(done<=0){if(!done)errno=EIO;return -1;}used+=(size_t)done;}return 0;
}
int metadata_cache_clear_provider(const char *directory,unsigned provider)
{
 Target t;if(!target_of(provider,NULL,&t)){errno=EINVAL;return -1;}
 int lock;unsigned owner;int dir=directory_open(directory,&lock,&owner);if(dir<0)return -1;
 int rc=remove_file(directory,t.file,owner);if(!rc)rc=remove_file(directory,t.temporary,owner);if(!rc)rc=fsync(dir);
 int error=errno;close(lock);close(dir);errno=error;return rc;
}
int metadata_cache_clear(const char *directory){return metadata_cache_clear_provider(directory,PROVIDER_STEAM);}
int metadata_cache_load(const char *directory,const char *owner,const char *binding,MetadataSnapshot *out)
{return metadata_cache_load_provider(directory,PROVIDER_STEAM,owner,binding,out);}
int metadata_cache_save(const char *directory,const char *owner,const char *binding,const MetadataSnapshot *value)
{return metadata_cache_save_provider(directory,PROVIDER_STEAM,owner,binding,value);}
int metadata_cache_load_provider(const char *directory,unsigned provider,const char *owner,const char *binding,MetadataSnapshot *out)
{
 Target t;if(!out||!target_of(provider,owner,&t)||!identity(&t,owner,binding)){errno=EINVAL;return -1;}
 int lock,fd=-1,rc=-1;unsigned uid;int dir=directory_open(directory,&lock,&uid);if(dir<0)return -1;
 MetadataSnapshot value={0};unsigned char h[HEADER],buffer[BLOCK];struct stat st;
 fd=safe_file(directory,t.file,O_RDONLY,uid);if(fd<0){rc=errno==ENOENT?1:-1;goto done;}
 if(fstat(fd,&st)||transfer(fd,h,HEADER,0))goto done;
 if(memcmp(h,"PS5META1",8)||get(h+8,4)!=1||get(h+12,4)!=HEADER||get(h+16,4)>CONTRACT_MAX_LIBRARY_GAMES||get(h+156,4)!=(uint32_t)~crc(~0u,h,156)){errno=EINVAL;goto done;}
 if(provider==PROVIDER_STEAM){for(unsigned i=160;i<HEADER;++i)if(h[i]){errno=EINVAL;goto done;}}
 if(h[77]||h[78]||h[79]||h[145]||h[146]||h[147]||!memchr(h+56,0,21)||!memchr(h+80,0,65)){errno=EINVAL;goto done;}
 if(strcmp((char *)h+56,provider==PROVIDER_STEAM?owner:t.key)||strcmp((char *)h+80,binding)){rc=2;goto done;}
 if(provider!=PROVIDER_STEAM&&memcmp(h+160,t.account,32)){rc=2;goto done;}   /* zero-padded account */
 value.count=(uint32_t)get(h+16,4);value.packages=(uint32_t)get(h+20,4);value.synchronized_at=get(h+24,8);
 value.show_playtime=(int)get(h+32,4);value.playtime_ready=(int)get(h+36,4);value.playtime_sync=get(h+40,8);value.updated_at=get(h+48,8);
 if(st.st_size!=(off_t)(HEADER+value.count*RECORD)||get(h+148,4)!=value.count*RECORD){errno=EINVAL;goto done;}
 value.apps=memory_calloc(value.count?value.count:1,sizeof(ContractApp));if(!value.apps)goto done;
 uint32_t checksum=~0u;
 for(uint32_t index=0;index<value.count;){uint32_t count=value.count-index;if(count>200)count=200;size_t bytes=(size_t)count*RECORD;
  if(transfer(fd,buffer,bytes,0))goto done;checksum=crc(checksum,buffer,bytes);
  for(uint32_t j=0;j<count;++j){const unsigned char *p=buffer+j*RECORD;ContractApp *a=&value.apps[index+j];
   a->appid=(uint32_t)get(p,4);a->app_type=(int)get(p+4,3);a->entitlement=p[7];a->has_playtime=(int)get(p+8,4);a->playtime_minutes=(uint32_t)get(p+12,4);memcpy(a->name,p+16,257);memcpy(a->source_type,p+273,49);
   if(a->app_type>=0&&a->app_type<6)value.counts[a->app_type]++;value.missing_names+=!a->name[0];
   value.playtime_counts[0]+=a->has_playtime==1;value.playtime_counts[1]+=a->has_playtime==1&&!a->playtime_minutes;
  }index+=count;
 }
 value.playtime_counts[2]=value.count-value.playtime_counts[0];
 if((uint32_t)~checksum!=get(h+152,4)||!validate(&value,provider)){errno=EINVAL;goto done;}
 *out=value;value.apps=NULL;rc=0;
done:
 {int error=errno;memory_free(value.apps);if(fd>=0)close(fd);close(lock);close(dir);errno=error;}return rc;
}
int metadata_cache_save_provider(const char *directory,unsigned provider,const char *owner,const char *binding,const MetadataSnapshot *value)
{
 Target t;if(!target_of(provider,owner,&t)||!identity(&t,owner,binding)||!validate(value,provider)){errno=EINVAL;return -1;}
 int lock,fd=-1,rc=-1;unsigned uid;int dir=directory_open(directory,&lock,&uid);if(dir<0)return -1;
 unsigned char h[HEADER]={0},buffer[BLOCK],row[RECORD];uint32_t checksum=~0u;
 for(uint32_t i=0;i<value->count;++i){encode_app(row,&value->apps[i]);checksum=crc(checksum,row,RECORD);}
 memcpy(h,"PS5META1",8);put(h+8,1,4);put(h+12,HEADER,4);put(h+16,value->count,4);put(h+20,value->packages,4);put(h+24,value->synchronized_at,8);
 put(h+32,(unsigned)value->show_playtime,4);put(h+36,(unsigned)value->playtime_ready,4);put(h+40,value->playtime_sync,8);put(h+48,value->updated_at,8);
 if(provider==PROVIDER_STEAM)memcpy(h+56,owner,strlen(owner));else{memcpy(h+56,t.key,strlen(t.key));memcpy(h+160,t.account,strlen(t.account));}
 memcpy(h+80,binding,64);put(h+148,value->count*RECORD,4);put(h+152,(uint32_t)~checksum,4);put(h+156,(uint32_t)~crc(~0u,h,156),4);
 /* A future schema is never silently overwritten. */
 fd=safe_file(directory,t.file,O_RDONLY,uid);
 if(fd>=0){unsigned char prefix[12];int read=transfer(fd,prefix,sizeof(prefix),0);close(fd);fd=-1;if(!read&&!memcmp(prefix,"PS5META1",8)&&get(prefix+8,4)>1){errno=ENOTSUP;goto done;}}
 else if(errno!=ENOENT)goto done;
 if(remove_file(directory,t.temporary,uid))goto done;
 fd=safe_file(directory,t.temporary,O_WRONLY|O_CREAT|O_EXCL,uid);if(fd<0||checkpoint(1)||transfer(fd,h,HEADER,1))goto done;
 for(uint32_t index=0;index<value->count;){uint32_t count=value->count-index;if(count>200)count=200;
  for(uint32_t i=0;i<count;++i)encode_app(buffer+i*RECORD,&value->apps[index+i]);
  if(checkpoint(2)||transfer(fd,buffer,(size_t)count*RECORD,1))goto done;index+=count;
 }
 if(fsync(fd)||checkpoint(3))goto done;close(fd);fd=-1;
 char from[1200],to[1200];snprintf(from,sizeof(from),"%s/%s",directory,t.temporary);snprintf(to,sizeof(to),"%s/%s",directory,t.file);
 if(checkpoint(4)||rename(from,to)||fsync(dir))goto done;rc=0;
done:
 {int error=errno;if(fd>=0)close(fd);if(rc)remove_file(directory,t.temporary,uid);close(lock);close(dir);errno=error;}return rc;
}

void metadata_cache_release(MetadataSnapshot *snapshot){if(snapshot){if(snapshot->apps)memset(snapshot->apps,0,(size_t)snapshot->count*sizeof(*snapshot->apps));memory_free(snapshot->apps);memory_free(snapshot->family_allowed);memset(snapshot,0,sizeof(*snapshot));}}

int metadata_cache_clear_all(const char *directory)
{int rc=0,error=0;for(unsigned p=0;p<PROVIDER_COUNT;++p)if(metadata_cache_clear_provider(directory,p)){rc=-1;if(!error)error=errno;}if(rc)errno=error?error:EIO;return rc;}
/* titles.bin: header "PS5TITL1", version 1, count, CRC of the records, CRC of the 20 bytes before it; records as in
 * metadata.bin (RECORD bytes; playtime and source zero). */
enum {TITLES_HEADER=24};
static int title_valid(const ContractApp *a,const ContractApp *previous)
{return game_id_valid(a->appid)&&(!previous||a->appid>previous->appid)&&a->app_type>=0&&a->app_type<=5&&a->name[0]&&text_valid(a->name,sizeof(a->name),0);}
int metadata_titles_load(const char *directory,ContractApp **apps,uint32_t *count)
{
 if(!apps||!count){errno=EINVAL;return -1;}*apps=NULL;*count=0;
 int lock,fd=-1,rc=-1;unsigned uid;int dir=directory_open(directory,&lock,&uid);if(dir<0)return -1;
 unsigned char h[TITLES_HEADER],row[RECORD];ContractApp *list=NULL;struct stat st;
 fd=safe_file(directory,"titles.bin",O_RDONLY,uid);if(fd<0){rc=errno==ENOENT?1:-1;goto done;}
 if(fstat(fd,&st)||transfer(fd,h,TITLES_HEADER,0))goto done;
 uint32_t n=(uint32_t)get(h+12,4);
 if(memcmp(h,"PS5TITL1",8)||get(h+8,4)!=1||n>METADATA_TITLES_MAX||get(h+20,4)!=(uint32_t)~crc(~0u,h,20)||st.st_size!=(off_t)(TITLES_HEADER+(size_t)n*RECORD)){errno=EINVAL;goto done;}
 list=memory_calloc(n?n:1,sizeof(*list));if(!list)goto done;uint32_t checksum=~0u;
 for(uint32_t i=0;i<n;++i){if(transfer(fd,row,RECORD,0))goto done;checksum=crc(checksum,row,RECORD);ContractApp *a=&list[i];
  a->appid=(uint32_t)get(row,4);a->app_type=(int)get(row+4,4);memcpy(a->name,row+16,257);
  if(get(row+8,4)||get(row+12,4)||row[273]||!title_valid(a,i?&list[i-1]:NULL)){errno=EINVAL;goto done;}}
 if((uint32_t)~checksum!=get(h+16,4)){errno=EINVAL;goto done;}
 *apps=list;*count=n;list=NULL;rc=0;
done:
 {int error=errno;if(list)memset(list,0,sizeof(*list));memory_free(list);if(fd>=0)close(fd);close(lock);close(dir);memset(row,0,sizeof(row));errno=error;}return rc;
}
int metadata_titles_save(const char *directory,const ContractApp *apps,uint32_t count)
{
 if((!apps&&count)||count>METADATA_TITLES_MAX){errno=EINVAL;return -1;}
 for(uint32_t i=0;i<count;++i)if(!title_valid(&apps[i],i?&apps[i-1]:NULL)){errno=EINVAL;return -1;}
 int lock,fd=-1,rc=-1;unsigned uid;int dir=directory_open(directory,&lock,&uid);if(dir<0)return -1;
 unsigned char h[TITLES_HEADER]={0},row[RECORD];uint32_t checksum=~0u;
 if(!count){rc=remove_file(directory,"titles.bin",uid);if(!rc)rc=remove_file(directory,"titles.tmp",uid);if(!rc)rc=fsync(dir);goto done;}
 for(uint32_t i=0;i<count;++i){ContractApp a;memset(&a,0,sizeof(a));a.appid=apps[i].appid;a.app_type=apps[i].app_type;memcpy(a.name,apps[i].name,sizeof(a.name));encode_app(row,&a);checksum=crc(checksum,row,RECORD);}
 memcpy(h,"PS5TITL1",8);put(h+8,1,4);put(h+12,count,4);put(h+16,(uint32_t)~checksum,4);put(h+20,(uint32_t)~crc(~0u,h,20),4);
 if(remove_file(directory,"titles.tmp",uid))goto done;
 fd=safe_file(directory,"titles.tmp",O_WRONLY|O_CREAT|O_EXCL,uid);if(fd<0||transfer(fd,h,TITLES_HEADER,1))goto done;
 for(uint32_t i=0;i<count;++i){ContractApp a;memset(&a,0,sizeof(a));a.appid=apps[i].appid;a.app_type=apps[i].app_type;memcpy(a.name,apps[i].name,sizeof(a.name));encode_app(row,&a);if(transfer(fd,row,RECORD,1))goto done;}
 if(fsync(fd))goto done;close(fd);fd=-1;
 {char from[1200],to[1200];snprintf(from,sizeof(from),"%s/titles.tmp",directory);snprintf(to,sizeof(to),"%s/titles.bin",directory);if(rename(from,to)||fsync(dir))goto done;}
 rc=0;
done:
 {int error=errno;if(fd>=0)close(fd);if(rc)remove_file(directory,"titles.tmp",uid);close(lock);close(dir);memset(row,0,sizeof(row));errno=error;}return rc;
}
