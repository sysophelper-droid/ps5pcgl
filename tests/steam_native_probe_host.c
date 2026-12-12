/* Anonymous real Steam endpoints. Never exports a challenge or account data. */
#include "steam_native.h"
#include "cover_image.h"
#include "memory_budget.h"
#include "diagnostics.h"
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
#include <stdio.h>
int main(void){atomic_int cancelled;atomic_init(&cancelled,0);SteamNative *s=steam_native_create(&cancelled);int auth=s?steam_native_begin(s):STEAM_IO_LIMIT;SteamNativeStatus state={0};steam_native_status(s,&state);int qr=!auth&&state.state==1;steam_native_destroy(s);
 unsigned char *body=NULL;size_t size=0;int status=0;int image=steam_http_get("shared.fastly.steamstatic.com","/store_item_assets/steam/apps/440/library_600x900.jpg",COVER_MAX_BYTES,&cancelled,&body,&size,&status);uint32_t *pixels=memory_alloc(COVER_PIXELS*sizeof(uint32_t));int decoded=!image&&status==200&&pixels&&!cover_image_decode(body,size,pixels);memory_free(pixels);memory_free(body);MemoryStats m;memory_stats(&m);printf("{\"native_QR_created\":%s,\"auth_result\":%d,\"CDN_TLS_result\":%d,\"HTTP_status\":%d,\"image_decoded\":%s,\"managed_end\":%llu}\n",qr?"true":"false",auth,image,status,decoded?"true":"false",(unsigned long long)m.current);return !qr||!decoded||m.current?1:0;}
