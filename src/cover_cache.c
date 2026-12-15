/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Per-provider cache of 180x270 cover thumbnails | Pamięć podręczna miniatur okładek 180x270 per dostawca */
#include "cover_cache.h"
#include "private_store.h"
#include "memory_budget.h"
#include "game_id.h"
#include <mbedtls/sha256.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
/* One layout per kind: the thumbnail files are byte-compatible with earlier builds. Item 66: one set of files per
 * provider (the provider is in the top bits of the game id): Steam keeps the names below, the others prefix them with
 * "<key>-" (epic-cover-index.bin, epic-cover-007.bin ...) with their own quota, owner and LRU, so logging out of one
 * platform clears only its covers. */
enum {INDEX_HEADER=96,ENTRY_SIZE=52,IMAGE_HEADER=96,MAX_SLOTS=COVER_DISK_SLOTS,NAME_MAX_BYTES=48};
/* legacy: slot count of an earlier index of the same kind (thumbnails: 256 until 2026-10-27, item 3 - an Epic library
 * of 500+ games lost its covers past the 256th). Such an index loads as is (its slots keep their files) and is written
 * back with the current count on the next save; 0 = none. */
typedef struct {const char *index,*slot,*index_magic;unsigned slots,legacy,width,height;} Kind;
static const Kind THUMB={"cover-index.bin","cover-%03u.bin","PS5CVIX1",COVER_DISK_SLOTS,COVER_DISK_SLOTS_V1,COVER_WIDTH,COVER_HEIGHT};
static const Kind LARGE={"cover-large-index.bin","cover-large-%02u.bin","PS5CVLX1",COVER_LARGE_DISK_SLOTS,0,COVER_DETAIL_WIDTH,COVER_DETAIL_HEIGHT};
static const Kind HERO={"cover-hero-index.bin","cover-hero-%u.bin","PS5CVHX1",COVER_HERO_DISK_SLOTS,0,COVER_HERO_WIDTH,COVER_HERO_HEIGHT};
_Static_assert(COVER_DISK_SLOTS_V1<COVER_DISK_SLOTS&&COVER_LARGE_DISK_SLOTS<=MAX_SLOTS&&COVER_HERO_DISK_SLOTS<=MAX_SLOTS,"the thumbnail index only grows, every index fits MAX_SLOTS");
typedef struct {const char *slot,*index_magic,*prefix;char index[NAME_MAX_BYTES];unsigned slots,legacy,width,height;} Layout;
static const Kind *kind_of(int kind){return kind==COVER_KIND_THUMB?&THUMB:kind==COVER_KIND_DETAIL?&LARGE:kind==COVER_KIND_HERO?&HERO:NULL;}
/* 0 with *l the files of provider's kind, -1 unknown kind/provider. */
static int layout_of(unsigned provider,int kind,Layout *l){
 const Kind *k=kind_of(kind);if(!k||provider>=PROVIDER_COUNT)return -1;
 l->slot=k->slot;l->index_magic=k->index_magic;l->slots=k->slots;l->legacy=k->legacy;l->width=k->width;l->height=k->height;
 l->prefix=provider==PROVIDER_STEAM?"":provider==PROVIDER_EPIC?"epic-":provider==PROVIDER_GOG?"gog-":"local-";
 snprintf(l->index,sizeof(l->index),"%s%s",l->prefix,k->index);return 0;
}
static size_t index_bytes(const Layout *l){return INDEX_HEADER+(size_t)l->slots*ENTRY_SIZE;}
static size_t pixel_count(const Layout *l){return (size_t)l->width*l->height;}
static size_t image_bytes(const Layout *l){return IMAGE_HEADER+pixel_count(l)*4;}
typedef struct {uint32_t appid;uint64_t used,stored;unsigned char digest[32];} Entry;
/* key: cache key of the files (index header and every image header); never an account id in clear text. */
typedef struct {uint64_t clock;unsigned char key[32];Entry entries[MAX_SLOTS];} Index;
static void put(unsigned char *p,uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)p[i]=(unsigned char)(v>>(i*8));}
static uint64_t get(const unsigned char *p,unsigned n){uint64_t v=0;for(unsigned i=0;i<n;++i)v|=(uint64_t)p[i]<<(i*8);return v;}
/* Account check of a writer: Steam 17-digit SteamID; other providers Epic 32 lowercase hex (account id), GOG 1..20 digits,
 * local "local". Since 2026-10-28 the images are public data kept across sign-outs (docs/GAME_COVERS.md "Okładki na dysku"):
 * the account only authorizes a write; the cache key in the index is the key it was created with (earlier builds:
 * SHA-256 of the SteamID / "<key>:" + owner, kept so their covers stay valid), a new index gets SHA-256("<key>:public"). */
static int owner_hash(unsigned provider,const char *owner,unsigned char hash[32]){
 if(!owner)return -1;size_t n=strlen(owner);
 if(provider==PROVIDER_STEAM){if(n!=17)return -1;for(unsigned i=0;i<17;++i)if(owner[i]<'0'||owner[i]>'9')return -1;
  return mbedtls_sha256((const unsigned char *)owner,17,hash,0);}
 if(provider==PROVIDER_EPIC){if(n!=32)return -1;for(size_t i=0;i<n;++i)if(!((owner[i]>='0'&&owner[i]<='9')||(owner[i]>='a'&&owner[i]<='f')))return -1;}
 else if(provider==PROVIDER_GOG){if(!n||n>20||owner[0]=='0')return -1;for(size_t i=0;i<n;++i)if(owner[i]<'0'||owner[i]>'9')return -1;}
 else if(provider!=PROVIDER_LOCAL||strcmp(owner,"local"))return -1;
 char text[48];int length=snprintf(text,sizeof(text),"%s:%s",game_id_provider_key(provider),owner);
 if(length<0||(size_t)length>=sizeof(text))return -1;
 int rc=mbedtls_sha256((const unsigned char *)text,(size_t)length,hash,0);memset(text,0,sizeof(text));return rc;
}
static int public_hash(unsigned provider,unsigned char hash[32]){
 char text[24];int length=snprintf(text,sizeof(text),"%s:public",game_id_provider_key(provider));
 return length<0||(size_t)length>=sizeof(text)?-1:mbedtls_sha256((const unsigned char *)text,(size_t)length,hash,0);
}
static void slot_name(const Layout *l,unsigned slot,char name[NAME_MAX_BYTES]){char base[32];snprintf(base,sizeof(base),l->slot,slot);snprintf(name,NAME_MAX_BYTES,"%s%s",l->prefix,base);}
/* Ascending in place: heapsort, no allocation and no libc, at most ~2 n log2 n comparisons for any input. */
static void id_sift(uint32_t *a,size_t root,size_t n){for(;;){size_t c=2*root+1;if(c>=n)return;if(c+1<n&&a[c+1]>a[c])++c;if(a[root]>=a[c])return;uint32_t t=a[root];a[root]=a[c];a[c]=t;root=c;}}
static void id_sort(uint32_t *a,size_t n){if(n<2)return;for(size_t i=n/2;i-->0;)id_sift(a,i,n);for(size_t i=n-1;i>0;--i){uint32_t t=a[0];a[0]=a[i];a[i]=t;id_sift(a,0,i);}}
/* Validates an index file read into bytes[0..size) (untrusted: any size, any content) into *index (zeroed by the caller):
 * 0 or -2 corrupt. Duplicate ids (O6, research/PEERS_2026-12-12.md): the used ids are copied to a 4 KiB local array
 * (cover workers have >= 512 KiB stacks), heapsorted and adjacent pairs compared - O(n log n) for any content, at most
 * MAX_SLOTS ids (was a pairwise scan, 523 776 comparisons at 1024 slots, then a hash set with its own allocation and
 * long probe chains). Accepts and rejects exactly what the pairwise scan did (tests/cover_index_diff_harness.c); with
 * no allocation here a load under memory pressure answers 0/-2 where the 1.4.3 hash set could answer -1 (intended). */
static int parse_index(const Layout *l,const unsigned char *bytes,size_t size,Index *index){
 uint32_t ids[MAX_SLOTS];
 unsigned slots=size>=INDEX_HEADER?(unsigned)get(bytes+12,4):0;   /* the current count, or an earlier index (l->legacy) */
 if(size<INDEX_HEADER||memcmp(bytes,l->index_magic,8)||get(bytes+8,4)!=1||(slots!=l->slots&&(!l->legacy||slots!=l->legacy))||
    size!=INDEX_HEADER+(size_t)slots*ENTRY_SIZE||slots>MAX_SLOTS)return -2;
 unsigned char hash[32];mbedtls_sha256(bytes+INDEX_HEADER,size-INDEX_HEADER,hash,0);
 if(memcmp(hash,bytes+56,32)||get(bytes+88,8))return -2;
 memcpy(index->key,bytes+16,32);
 index->clock=get(bytes+48,8);if(index->clock==UINT64_MAX)return -2;
 unsigned used=0;
 for(unsigned i=0;i<slots;++i){const unsigned char *p=bytes+INDEX_HEADER+i*ENTRY_SIZE;Entry *e=&index->entries[i];e->appid=(uint32_t)get(p,4);e->used=get(p+4,8);e->stored=get(p+12,8);memcpy(e->digest,p+20,32);
  if((e->appid&&(!e->used||e->used>index->clock||!e->stored||e->stored>253402300799ULL))||(!e->appid&&(e->used||e->stored)))return -2;
  if(e->appid)ids[used++]=e->appid;
 }
 id_sort(ids,used);for(unsigned i=1;i<used;++i)if(ids[i]==ids[i-1])return -2;
 return 0;
}
/* -2 is corrupt cache content; safe file/IO failures remain -1; 1 absent. Whatever key the index was written with is
 * accepted (index->key); an absent or damaged index starts empty with the public key. */
static int load_index(const Layout *l,PrivateStore *store,unsigned provider,Index *index){
 size_t total=index_bytes(l);unsigned char *bytes=memory_alloc(total);if(!bytes)return -1;
 size_t size=0;int rc=private_store_read(store,l->index,bytes,total,&size);memset(index,0,sizeof(*index));
 if(!rc)rc=parse_index(l,bytes,size,index);
 memory_free(bytes);if(rc){memset(index,0,sizeof(*index));if(rc!=-1&&public_hash(provider,index->key))rc=-1;}return rc;
}
/* bytes: a buffer of index_bytes(l), reserved by the caller (a save reserves it before replacing an image, so a lack of
 * memory cannot leave the old index naming a new image). */
static int save_index_in(const Layout *l,PrivateStore *store,const Index *index,unsigned char *bytes){
 size_t total=index_bytes(l);memset(bytes,0,total);memcpy(bytes,l->index_magic,8);put(bytes+8,1,4);put(bytes+12,l->slots,4);memcpy(bytes+16,index->key,32);put(bytes+48,index->clock,8);
 for(unsigned i=0;i<l->slots;++i){unsigned char *p=bytes+INDEX_HEADER+i*ENTRY_SIZE;const Entry *e=&index->entries[i];put(p,e->appid,4);put(p+4,e->used,8);put(p+12,e->stored,8);memcpy(p+20,e->digest,32);}
 mbedtls_sha256(bytes+INDEX_HEADER,total-INDEX_HEADER,bytes+56,0);return private_store_write(store,l->index,bytes,total);
}
static int save_index(const Layout *l,PrivateStore *store,const Index *index){
 unsigned char *bytes=memory_alloc(index_bytes(l));if(!bytes)return -1;int rc=save_index_in(l,store,index,bytes);memory_free(bytes);return rc;
}
/* Loads need no account (public images, also of a provider that is signed out); stored images never expire - a newer
 * one replaces them only through a save (manual choice, "Wyczyść cache"). */
int cover_cache_load_kind(const char *directory,const char *owner,uint32_t appid,int kind,uint32_t *pixels){
 (void)owner;Layout layout,*l=&layout;unsigned provider=GAME_ID_PROVIDER(appid);if(!appid||!pixels||layout_of(provider,kind,l))return -1;PrivateStore store;if(private_store_open(&store,directory,"cover-cache.lock"))return -1;
 Index *index=memory_alloc(sizeof(*index));unsigned char *image=NULL;int rc;if(!index){rc=-1;goto done;}rc=load_index(l,&store,provider,index);if(rc){rc=rc==-1?-1:1;goto done;}
 unsigned slot;for(slot=0;slot<l->slots&&index->entries[slot].appid!=appid;++slot){}if(slot==l->slots){rc=1;goto done;}
 Entry *e=&index->entries[slot];size_t bytes=image_bytes(l),count=pixel_count(l);
 image=memory_alloc(bytes);if(!image){rc=-1;goto done;}char name[NAME_MAX_BYTES];slot_name(l,slot,name);size_t size=0;rc=private_store_read(&store,name,image,bytes,&size);if(rc)goto done;
 if(size!=bytes){rc=1;goto done;}unsigned char digest[32];mbedtls_sha256(image+IMAGE_HEADER,count*4,digest,0);
 if(memcmp(image,"PS5CVIM1",8)||get(image+8,4)!=1||get(image+12,4)!=appid||memcmp(image+16,index->key,32)||get(image+48,8)!=e->stored||memcmp(image+56,e->digest,32)||memcmp(digest,e->digest,32)||get(image+88,4)!=l->width||get(image+92,4)!=l->height){rc=1;goto done;}
 for(size_t i=0;i<count;++i)if(image[IMAGE_HEADER+i*4+3]){rc=1;goto done;}
 for(size_t i=0;i<count;++i)pixels[i]=(uint32_t)get(image+IMAGE_HEADER+i*4,4);
 /* Persist LRU order only when the hit is not already among recent uses:
  * avoids an fsync'd index rewrite on every view of the same covers. */
 if(index->clock-e->used>=(l->slots/8?l->slots/8:1)){e->used=++index->clock;(void)save_index(l,&store,index);}rc=0;
 done:memory_free(image);memory_free(index);private_store_close(&store);return rc;
}
int cover_cache_save_kind_if(const char *directory,const char *owner,uint32_t appid,int kind,const uint32_t *pixels,int (*authorized)(const char *,uint32_t)){
 Layout layout,*l=&layout;unsigned char hash[32];unsigned provider=GAME_ID_PROVIDER(appid);
 if(!appid||!pixels||layout_of(provider,kind,l)||owner_hash(provider,owner,hash))return -1;size_t count=pixel_count(l),bytes=image_bytes(l);
 for(size_t i=0;i<count;++i)if(pixels[i]&0xff000000u)return -1;
 PrivateStore store;if(private_store_open(&store,directory,"cover-cache.lock"))return -1;Index *index=NULL;int rc=-1;unsigned char *image=NULL,*buffer=NULL;if(authorized&&!authorized(owner,appid))goto done;
 if(!(index=memory_alloc(sizeof(*index))))goto done;rc=load_index(l,&store,provider,index);if(rc==-1)goto done;
 unsigned slot=0;for(unsigned i=0;i<l->slots;++i){if(index->entries[i].appid==appid){slot=i;break;}if(index->entries[i].used<index->entries[slot].used)slot=i;}
 /* everything that can fail for lack of memory comes before the image file is replaced */
 image=memory_calloc(1,bytes);buffer=memory_alloc(index_bytes(l));if(!image||!buffer){rc=-1;goto done;}uint64_t now=(uint64_t)time(NULL);if(!now||now>253402300799ULL)now=1;
 memcpy(image,"PS5CVIM1",8);put(image+8,1,4);put(image+12,appid,4);memcpy(image+16,index->key,32);put(image+48,now,8);put(image+88,l->width,4);put(image+92,l->height,4);
 for(size_t i=0;i<count;++i)put(image+IMAGE_HEADER+i*4,pixels[i],4);mbedtls_sha256(image+IMAGE_HEADER,count*4,image+56,0);
 char name[NAME_MAX_BYTES];slot_name(l,slot,name);rc=private_store_write(&store,name,image,bytes);if(rc)goto done;
 Entry *e=&index->entries[slot];e->appid=appid;e->stored=now;e->used=++index->clock;memcpy(e->digest,image+56,32);rc=save_index_in(l,&store,index,buffer);
 done:memset(hash,0,sizeof(hash));memory_free(buffer);memory_free(image);memory_free(index);private_store_close(&store);return rc;
}
int cover_cache_forget_kind(const char *directory,const char *owner,uint32_t appid,int kind){
 (void)owner;Layout layout,*l=&layout;unsigned provider=GAME_ID_PROVIDER(appid);if(!appid||layout_of(provider,kind,l))return -1;PrivateStore store;if(private_store_open(&store,directory,"cover-cache.lock"))return -1;
 Index *index=memory_alloc(sizeof(*index));int rc=-1;if(!index)goto done;rc=load_index(l,&store,provider,index);
 if(rc){rc=rc==-1?-1:0;goto done;}   /* no index (or a damaged one, which loads as a miss anyway) */
 for(unsigned i=0;i<l->slots;++i)if(index->entries[i].appid==appid){
  memset(&index->entries[i],0,sizeof(index->entries[i]));rc=save_index(l,&store,index);
  if(!rc){char name[NAME_MAX_BYTES];slot_name(l,i,name);(void)private_store_remove(&store,name);}
  goto done;}
 rc=0;
 done:memory_free(index);private_store_close(&store);return rc;
}
int cover_cache_load(const char *directory,const char *owner,uint32_t appid,uint32_t pixels[COVER_PIXELS]){return cover_cache_load_kind(directory,owner,appid,COVER_KIND_THUMB,pixels);}
int cover_cache_save_if(const char *directory,const char *owner,uint32_t appid,const uint32_t pixels[COVER_PIXELS],int (*authorized)(const char *,uint32_t)){return cover_cache_save_kind_if(directory,owner,appid,COVER_KIND_THUMB,pixels,authorized);}
int cover_cache_save(const char *directory,const char *owner,uint32_t appid,const uint32_t pixels[COVER_PIXELS]){return cover_cache_save_if(directory,owner,appid,pixels,NULL);}
int cover_cache_list(const char *directory,unsigned provider,int kind,uint32_t *ids,unsigned capacity,unsigned *count){
 if(count)*count=0;Layout layout,*l=&layout;if(!count||(!ids&&capacity)||layout_of(provider,kind,l))return -1;
 PrivateStore store;if(private_store_open(&store,directory,"cover-cache.lock"))return -1;
 Index *index=memory_alloc(sizeof(*index));int rc=-1;if(!index)goto done;rc=load_index(l,&store,provider,index);
 if(rc){rc=rc==-1?-1:0;goto done;}
 for(unsigned i=0;i<l->slots;++i)if(index->entries[i].appid&&*count<capacity)ids[(*count)++]=index->entries[i].appid;
 id_sort(ids,*count);rc=0;
 done:memory_free(index);private_store_close(&store);return rc;
}
int cover_cache_clear_provider(const char *directory,unsigned provider){
 if(provider>=PROVIDER_COUNT)return -1;
 PrivateStore store;if(private_store_open(&store,directory,"cover-cache.lock"))return -1;int rc=0;char name[NAME_MAX_BYTES],temporary[NAME_MAX_BYTES+8];
 const int kinds[]={COVER_KIND_THUMB,COVER_KIND_DETAIL,COVER_KIND_HERO};
 for(unsigned k=0;k<3&&!rc;++k){Layout layout,*l=&layout;if(layout_of(provider,kinds[k],l)){rc=-1;break;}
  /* The index goes first: an interrupted clear leaves slot files no index names (overwritten by later saves). */
  rc=private_store_remove(&store,l->index);if(!rc){snprintf(temporary,sizeof(temporary),"%s.tmp",l->index);rc=private_store_remove(&store,temporary);}
  for(unsigned i=0;i<l->slots&&!rc;++i){slot_name(l,i,name);rc=private_store_remove(&store,name);if(!rc){snprintf(temporary,sizeof(temporary),"%s.tmp",name);rc=private_store_remove(&store,temporary);}}
 }
 private_store_close(&store);return rc;
}
int cover_cache_clear(const char *directory){return cover_cache_clear_provider(directory,PROVIDER_STEAM);}
int cover_cache_clear_all(const char *directory){int rc=0;for(unsigned p=0;p<PROVIDER_COUNT;++p)if(cover_cache_clear_provider(directory,p))rc=-1;return rc;}
