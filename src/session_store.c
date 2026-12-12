/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(storage): Per-provider AES-256-GCM encrypted session store | Szyfrowany AES-256-GCM magazyn sesji per dostawca */
#include "session_store.h"
#include "game_id.h"
#include "private_store.h"
#include "net_platform.h"
#include <mbedtls/gcm.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
/* Record: magic[8] u32 version(1) u32 length, nonce[12], tag[16], zero[20] | ciphertext. AAD = the first 28 bytes. */
enum {HEADER=64,KEY_BYTES=32};
typedef struct {const char *magic;const unsigned char *marker;} Spec;
static const unsigned char steam_marker[16]="PS5LOGOUT1",epic_marker[16]="PS5EPICLOGOUT1",gog_marker[16]="PS5GOGLOGOUT1";
static const Spec specs[PROVIDER_COUNT]={{"PS5SESS1",steam_marker},{"PS5EPIC1",epic_marker},{"PS5GOG01",gog_marker},{NULL,NULL}};
typedef struct {PrivateStore store;const Spec *spec;char bin[32],bin_tmp[40],key[32],key_tmp[40],pending[32],pending_tmp[40];} Ctx;
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static void put32(unsigned char *p,uint32_t n){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(n>>(i*8));}
static uint32_t get32(const unsigned char *p){uint32_t n=0;for(unsigned i=0;i<4;++i)n|=(uint32_t)p[i]<<(i*8);return n;}
static int open_ctx(Ctx *c,const char *directory,unsigned provider){
 if(provider>=PROVIDER_COUNT||!specs[provider].magic)return -1;const char *k=game_id_provider_key(provider);char lock[32];c->spec=&specs[provider];
 snprintf(c->bin,sizeof(c->bin),"%s-session.bin",k);snprintf(c->bin_tmp,sizeof(c->bin_tmp),"%s-session.bin.tmp",k);snprintf(c->key,sizeof(c->key),"%s-session.key",k);
 snprintf(c->key_tmp,sizeof(c->key_tmp),"%s-session.key.tmp",k);snprintf(c->pending,sizeof(c->pending),"%s-logout.pending",k);snprintf(c->pending_tmp,sizeof(c->pending_tmp),"%s-logout.pending.tmp",k);
 snprintf(lock,sizeof(lock),"%s-session.lock",k);return private_store_open(&c->store,directory,lock)?-1:0;
}
static int pending(Ctx *c){unsigned char marker[16];size_t size=0;int rc=private_store_read(&c->store,c->pending,marker,sizeof(marker),&size);if(rc)return rc==1?0:-1;return size==sizeof(marker)&&!memcmp(marker,c->spec->marker,sizeof(marker))?1:-1;}
static int key_read(Ctx *c,unsigned char key[KEY_BYTES]){size_t size=0;int rc=private_store_read(&c->store,c->key,key,KEY_BYTES,&size);return !rc&&size!=KEY_BYTES?-1:rc;}
int session_store_load(const char *directory,unsigned provider,void *plain,size_t capacity,size_t *size){
 if(!plain||!size)return -1;wipe(plain,capacity);*size=0;Ctx c;if(open_ctx(&c,directory,provider))return -1;
 unsigned char record[HEADER+SESSION_STORE_MAX],key[KEY_BYTES];size_t got=0;uint32_t length=0;int rc=pending(&c);if(rc){rc=rc==1?2:-1;goto done;}
 rc=private_store_read(&c.store,c.bin,record,sizeof(record),&got);if(rc)goto done;rc=-1;
 if(got<HEADER||memcmp(record,c.spec->magic,8)||get32(record+8)!=1||!(length=get32(record+12))||length>SESSION_STORE_MAX||length>capacity||got!=HEADER+length)goto done;
 for(unsigned i=44;i<HEADER;++i)if(record[i])goto done;
 if(key_read(&c,key))goto done;
 mbedtls_gcm_context gcm;mbedtls_gcm_init(&gcm);int g=mbedtls_gcm_setkey(&gcm,MBEDTLS_CIPHER_ID_AES,key,256);
 if(!g)g=mbedtls_gcm_auth_decrypt(&gcm,length,record+16,12,record,28,record+28,16,record+HEADER,plain);
 mbedtls_gcm_free(&gcm);if(g)goto done;*size=length;rc=0;
 done:if(rc)wipe(plain,capacity);wipe(key,sizeof(key));wipe(record,sizeof(record));private_store_close(&c.store);return rc;
}
int session_store_save(const char *directory,unsigned provider,const void *plain,size_t size){
 if(!plain||!size||size>SESSION_STORE_MAX)return -1;Ctx c;if(open_ctx(&c,directory,provider))return -1;
 unsigned char record[HEADER+SESSION_STORE_MAX],key[KEY_BYTES];memset(record,0,sizeof(record));wipe(key,sizeof(key));int rc=-1;if(pending(&c))goto done;
 int loaded=key_read(&c,key);if(loaded<0)goto done;if(loaded==1&&(np_random(key,sizeof(key))||private_store_write(&c.store,c.key,key,sizeof(key))))goto done;
 memcpy(record,c.spec->magic,8);put32(record+8,1);put32(record+12,(uint32_t)size);if(np_random(record+16,12))goto done;
 mbedtls_gcm_context gcm;mbedtls_gcm_init(&gcm);int g=mbedtls_gcm_setkey(&gcm,MBEDTLS_CIPHER_ID_AES,key,256);
 if(!g)g=mbedtls_gcm_crypt_and_tag(&gcm,MBEDTLS_GCM_ENCRYPT,size,record+16,12,record,28,plain,record+HEADER,16,record+28);
 mbedtls_gcm_free(&gcm);if(g)goto done;rc=private_store_write(&c.store,c.bin,record,HEADER+size);
 done:wipe(key,sizeof(key));wipe(record,sizeof(record));private_store_close(&c.store);return rc;
}
int session_store_begin_logout(const char *directory,unsigned provider){
 Ctx c;if(open_ctx(&c,directory,provider))return -1;int rc=private_store_write(&c.store,c.pending,c.spec->marker,16);private_store_close(&c.store);return rc;
}
int session_store_clear_credentials(const char *directory,unsigned provider){
 Ctx c;if(open_ctx(&c,directory,provider))return -1;const char *names[]={c.bin,c.bin_tmp,c.key,c.key_tmp};int rc=0;
 for(unsigned i=0;i<4;++i)if(private_store_remove(&c.store,names[i]))rc=-1;
 private_store_close(&c.store);return rc;
}
int session_store_finish_logout(const char *directory,unsigned provider){
 Ctx c;if(open_ctx(&c,directory,provider))return -1;const char *names[]={c.bin,c.bin_tmp,c.key,c.key_tmp};int rc=0;
 for(unsigned i=0;i<4;++i){unsigned char byte;size_t size;if(private_store_read(&c.store,names[i],&byte,1,&size)!=1){rc=-1;break;}}
 if(!rc)rc=private_store_remove(&c.store,c.pending_tmp);if(!rc)rc=private_store_remove(&c.store,c.pending);private_store_close(&c.store);return rc;
}
