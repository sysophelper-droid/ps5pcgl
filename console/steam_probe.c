/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(payload): Steam CM transport probe payload (QR session start) | Payload sondy transportu Steam CM (start sesji QR) */
#include "build_info.h"
#include "steam_cm.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "diagnostics.h"
#include "qr_code.h"
#include <stdio.h>
#include <string.h>
typedef struct {char reserved[45];char message[3075];} Notification;
int sceKernelSendNotificationRequest(int,Notification *,size_t,int);
int main(void){
 np_init();diag_init(PS5PCGL_BUILD_ID,PS5PCGL_SDK_VERSION,PS5PCGL_LOG_HOST,9022);
 Notification note={0};snprintf(note.message,sizeof(note.message),"PS5 PC Game Launcher: ELF dziala! Build %s\nNative Steam transport probe",PS5PCGL_BUILD_ID);int notify=sceKernelSendNotificationRequest(0,&note,sizeof(note),0);diag_emit(notify?DIAG_NOTIFICATION_FAILED:DIAG_NOTIFICATION_OK,notify,0);
 atomic_int cancelled;atomic_init(&cancelled,0);SteamCM *cm=steam_cm_create(&cancelled,NULL,NULL);int rc=cm?0:-7,stage=1,result=0;size_t size=0;
 diag_emit(DIAG_STEAM_STAGE,1,0);if(!rc)rc=steam_cm_connect(cm);
 if(!rc){stage=2;diag_emit(DIAG_STEAM_STAGE,2,0);unsigned char request[128],device[96];SteamWriter w,d;sw_init(&d,device,sizeof(device));sw_string(&d,1,"PS5 PC Game Launcher");sw_var(&d,2,1);sw_var(&d,3,20);sw_var(&d,4,1);sw_init(&w,request,sizeof(request));sw_bytes(&w,3,device,d.size);SteamSlice response;rc=steam_cm_request(cm,9804,(SteamSlice){request,w.size},"Authentication.BeginAuthSessionViaQR#1",10000,&response,&result);
  if(!rc){stage=3;char challenge[256];SteamSlice request_id;uint64_t client_id;size=response.size;SteamQRCode qr;
   if(result!=1||sr_string(response,2,challenge,sizeof(challenge))!=1||sr_slice(response,3,&request_id)!=1||!request_id.size||sr_u64(response,1,&client_id)!=1||!client_id||steam_qr_generate(challenge,&qr))rc=-6;
   memset(challenge,0,sizeof(challenge));memset(&qr,0,sizeof(qr));if(!rc)diag_emit(DIAG_STEAM_STAGE,3,0);
  }
 }
 if(rc)diag_emit(DIAG_STEAM_FAILED,stage,rc);diag_emit(DIAG_STEAM_RESULT,result,(int)size);steam_cm_destroy(cm);
 MemoryStats m;memory_stats(&m);diag_emit(DIAG_PERF_RELEASED,(int)m.current,(int)m.peak);diag_finish(rc||m.current||notify?1:0);return rc||m.current||notify?1:0;
}
