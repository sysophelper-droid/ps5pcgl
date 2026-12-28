/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(steam): Steam CM connection: server list, WebSocket, framed requests | Połączenie Steam CM: lista serwerów, WebSocket, żądania w ramkach
 * Wire definitions follow steam-user 5.3.0 and steam-session 1.9.4; see lock.
 */
#include "steam_cm.h"
#include "diagnostics.h"
#include "steam_inflate.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "../third_party/cjson/cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
struct SteamCM {SteamTLS *tls;atomic_int *cancelled;SteamNotification notify;void *context;uint64_t steamid,job,waiting;int session,result;unsigned char *reply;size_t reply_size;unsigned seen,expected;SteamReplyPart part;void *part_context;int broken;};
SteamCM *steam_cm_create(atomic_int *cancelled,SteamNotification cb,void *ctx){SteamCM *c=memory_calloc(1,sizeof(*c));if(c){c->cancelled=cancelled;c->notify=cb;c->context=ctx;c->job=1;}return c;}
static int endpoint(const char *value,char out[256],unsigned *port){size_t n=value?strlen(value):0;if(!n||n>=256)return -1;const char *colon=strchr(value,':');size_t host=colon?(size_t)(colon-value):n;if(host<17||host>=256)return -1;const char *suffix=".steamserver.net";if(host<strlen(suffix)||strncmp(value+host-strlen(suffix),suffix,strlen(suffix)))return -1;for(size_t i=0;i<host;++i)if(!((value[i]>='a'&&value[i]<='z')||(value[i]>='0'&&value[i]<='9')||value[i]=='-'||value[i]=='.'))return -1;memcpy(out,value,host);out[host]=0;*port=443;
 /* Any port: since 2026-10-26 evening the list held only WebSocket CMs on 27018-27024 and none on 443 (no CM tried). */
 if(colon){const char *d=colon+1;unsigned long v=0;size_t k=0;for(;d[k];++k){if(d[k]<'0'||d[k]>'9'||k>=5)return -1;v=v*10+(unsigned long)(d[k]-'0');}if(!k||!v||v>65535)return -1;*port=(unsigned)v;}
 return 0;}
int steam_cm_connect(SteamCM *c){
 unsigned char *body=NULL;size_t length=0;int status=0,rc=steam_http_get("api.steampowered.com","/ISteamDirectory/GetCMListForConnect/v1/?cellid=0&cmtype=websockets&maxcount=20",131072,c->cancelled,&body,&length,&status);
 /* steam.result 60: CM list (transport rc, else HTTP status); 61/62: per CM attempt TLS open / WebSocket upgrade rc. */
 diag_emit(DIAG_STEAM_RESULT,60,rc?rc:status);
 if(rc||status!=200){memory_free(body);return rc?rc:STEAM_IO_ERROR;}
 cJSON *json=cJSON_ParseWithLength((const char *)body,length);memory_free(body);if(!json)return STEAM_IO_PROTOCOL;
 const cJSON *response=cJSON_GetObjectItemCaseSensitive(json,"response"),*list=cJSON_GetObjectItemCaseSensitive(response,"serverlist"),*success=cJSON_GetObjectItemCaseSensitive(response,"success");
 if(!cJSON_IsArray(list)||!(cJSON_IsTrue(success)||(cJSON_IsNumber(success)&&success->valueint==1))){cJSON_Delete(json);return STEAM_IO_PROTOCOL;}
 rc=STEAM_IO_ERROR;unsigned attempts=0;
 for(const cJSON *item=list->child;item&&attempts<4;item=item->next){const cJSON *kind=cJSON_GetObjectItemCaseSensitive(item,"type"),*realm=cJSON_GetObjectItemCaseSensitive(item,"realm"),*name=cJSON_GetObjectItemCaseSensitive(item,"endpoint");char host[256];unsigned port;
  if(!cJSON_IsString(kind)||strcmp(kind->valuestring,"websockets")||!cJSON_IsString(realm)||strcmp(realm->valuestring,"steamglobal")||!cJSON_IsString(name)||endpoint(name->valuestring,host,&port))continue;
  ++attempts;c->tls=steam_tls_create(c->cancelled);if(!c->tls){rc=STEAM_IO_LIMIT;break;}uint64_t end=np_milliseconds()+12000;rc=steam_tls_open(c->tls,host,port,end);diag_emit(DIAG_STEAM_RESULT,61,rc);if(!rc){rc=steam_ws_upgrade(c->tls,host,port,end);diag_emit(DIAG_STEAM_RESULT,62,rc);}if(!rc)break;steam_tls_destroy(c->tls);c->tls=NULL;if(rc==STEAM_IO_CANCELLED)break;
 }
 cJSON_Delete(json);if(rc)return rc;
 unsigned char hello[16];SteamWriter w;sw_init(&w,hello,sizeof(hello));sw_var(&w,1,65580);return steam_cm_send(c,9805,(SteamSlice){hello,w.size},0,NULL);
}
static int send_until(SteamCM *c,unsigned kind,SteamSlice body,uint64_t job,const char *method,uint64_t deadline){
 if(!c||!c->tls||body.size>STEAM_MESSAGE_LIMIT-1024)return STEAM_IO_PROTOCOL;
 unsigned char header[512];SteamWriter h;sw_init(&h,header,sizeof(header));sw_fixed(&h,1,(kind==9804||kind==9805)?0:c->steamid);sw_var(&h,2,(kind==9804||kind==9805)?0:(uint32_t)c->session);if(job)sw_fixed(&h,10,job);if(method)sw_string(&h,12,method);sw_var(&h,32,1);if(h.error)return STEAM_IO_LIMIT;
 size_t n=8+h.size+body.size;unsigned char *message=memory_alloc(n);if(!message)return STEAM_IO_LIMIT;steam_put32(message,kind|0x80000000u);steam_put32(message+4,(uint32_t)h.size);memcpy(message+8,header,h.size);if(body.size)memcpy(message+8+h.size,body.data,body.size);
 int rc=steam_ws_send(c->tls,2,message,n,deadline);memset(message,0,n);memory_free(message);if(rc)c->broken=1;return rc;
}
int steam_cm_send(SteamCM *c,unsigned kind,SteamSlice body,uint64_t job,const char *method){
 return send_until(c,kind,body,job,method,np_milliseconds()+8000);
}
static int dispatch(SteamCM *c,SteamSlice packet,unsigned depth){
 if(depth>4||packet.size<8)return STEAM_IO_PROTOCOL;uint32_t raw=steam_le32(packet.data),size=steam_le32(packet.data+4);unsigned kind=raw&0x7fffffffu;
 /* The flag selects the HEADER encoding. Unsolicited messages can still have
  * legacy binary bodies, e.g. ClientVACBanStatus, even in a protobuf envelope.
  * Only a consumer of a known body may impose that body's protobuf schema. */
 if(!(raw&0x80000000u)){
  if(packet.size<36||packet.data[4]!=36||packet.data[5]!=2||packet.data[6]!=0||packet.data[23]!=239)return STEAM_IO_PROTOCOL;
  uint64_t target=(uint64_t)steam_le32(packet.data+7)|(uint64_t)steam_le32(packet.data+11)<<32;
  if((c->waiting&&target==c->waiting)||kind==1||kind==751||kind==757||kind==780||kind==147||kind==8904||kind==8906)return STEAM_IO_PROTOCOL;
  return 0; /* Irrelevant legacy notification: bounded envelope, no body parse. */
 }
 if(size>4096||size>packet.size-8)return STEAM_IO_PROTOCOL;
 SteamSlice header={packet.data+8,size},body={packet.data+8+size,packet.size-8-size};if(!sr_valid(header))return STEAM_IO_PROTOCOL;
 uint64_t session=0,id=0;if(sr_u64(header,2,&session)<0||sr_u64(header,1,&id)<0)return STEAM_IO_PROTOCOL;if(session)c->session=(int)(uint32_t)session;if(id)c->steamid=id;
 if(kind==1){uint64_t unzipped=0;SteamSlice blob;if(sr_u64(body,1,&unzipped)<0||sr_slice(body,2,&blob)!=1||unzipped>STEAM_MESSAGE_LIMIT)return STEAM_IO_PROTOCOL;unsigned char *plain=NULL;SteamSlice all=blob;
  if(unzipped){plain=memory_alloc((size_t)unzipped);if(!plain)return STEAM_IO_LIMIT;if(steam_gunzip(blob.data,blob.size,plain,(size_t)unzipped)){memory_free(plain);return STEAM_IO_PROTOCOL;}all=(SteamSlice){plain,(size_t)unzipped};}
  size_t at=0;unsigned count=0;int rc=0;while(at<all.size){if(all.size-at<4||++count>4096){rc=STEAM_IO_PROTOCOL;break;}uint32_t n=steam_le32(all.data+at);at+=4;if(!n||n>all.size-at){rc=STEAM_IO_PROTOCOL;break;}rc=dispatch(c,(SteamSlice){all.data+at,n},depth+1);if(rc)break;at+=n;}if(plain)memset(plain,0,(size_t)unzipped);memory_free(plain);return rc;
 }
 uint64_t target=0;if(sr_u64(header,11,&target)<0)return STEAM_IO_PROTOCOL;
 if(c->waiting&&target==c->waiting){if(c->seen||kind!=c->expected)return STEAM_IO_PROTOCOL;if(c->part){int part_rc=c->part(c->part_context,body);if(part_rc<0)return part_rc;c->seen=part_rc==1;return 0;}uint64_t result=2;if(sr_u64(header,13,&result)<0||result>INT32_MAX)return STEAM_IO_PROTOCOL;c->result=(int)result;c->reply=memory_alloc(body.size+1);if(!c->reply)return STEAM_IO_LIMIT;memcpy(c->reply,body.data,body.size);c->reply[body.size]=0;c->reply_size=body.size;c->seen=1;}
 else if(c->notify)return c->notify(c->context,kind,header,body);
 return 0;
}
/* A failed send/receive may have stopped inside a WebSocket frame (framing
 * errors are STEAM_IO_PROTOCOL too): the stream is then unusable. Errors from
 * dispatching a complete frame leave it intact. Read by steam_depot.c. */
int steam_cm_broken(const SteamCM *c){return !c||!c->tls||c->broken;}
int steam_cm_pump(SteamCM *c,unsigned ms){unsigned char *message=NULL;size_t n=0;int rc=steam_ws_receive(c->tls,&message,&n,np_milliseconds()+ms);if(rc)c->broken=1;else rc=dispatch(c,(SteamSlice){message,n},0);if(message)memset(message,0,n);memory_free(message);return rc;}
int steam_cm_poll(SteamCM *c){if(!c||!c->tls)return STEAM_IO_ERROR;int ready=steam_tls_pending(c->tls);if(ready!=1)return ready;int rc=steam_cm_pump(c,8000);return rc?rc:1;}
/* Request EMsg -> the only reply EMsg accepted for its job id. 5438/5439
 * depot key, 857/858 app ownership ticket, 5526/5527 encrypted app ticket. */
static unsigned expected_reply(unsigned kind){
 switch(kind){case 9804:case 151:return 147;case 8903:return 8904;case 8905:return 8906;case 5438:return 5439;case 857:return 858;case 5526:return 5527;default:return 0;}
}
int steam_cm_request(SteamCM *c,unsigned kind,SteamSlice body,const char *method,unsigned timeout,SteamSlice *reply,int *result){
 if(c->reply)memset(c->reply,0,c->reply_size);memory_free(c->reply);c->reply=NULL;c->reply_size=0;c->seen=0;c->waiting=++c->job;c->expected=expected_reply(kind);
 uint64_t start=np_milliseconds(),end=start+timeout;
 int rc=send_until(c,kind,body,c->waiting,method,timeout<8000?end:start+8000);if(rc){c->waiting=0;return rc;}
 while(!c->seen){uint64_t now=np_milliseconds();if(now>=end){rc=STEAM_IO_TIMEOUT;break;}rc=steam_cm_pump(c,(unsigned)(end-now));if(rc)break;}
 c->waiting=0;if(rc)return rc;*reply=(SteamSlice){c->reply,c->reply_size};*result=c->result;return 0;
}
int steam_cm_stream(SteamCM *c,unsigned kind,SteamSlice body,SteamReplyPart part,void *ctx,unsigned timeout){
 c->part=part;c->part_context=ctx;SteamSlice ignored;int result;int rc=steam_cm_request(c,kind,body,NULL,timeout,&ignored,&result);c->part=NULL;c->part_context=NULL;return rc;
}
void steam_cm_identity(SteamCM *c,uint64_t id,int session){if(c){c->steamid=id;c->session=session;}}
uint64_t steam_cm_steamid(const SteamCM *c){return c?c->steamid:0;}
int steam_cm_session(const SteamCM *c){return c?c->session:0;}
void steam_cm_forget_reply(SteamCM *c){if(!c)return;if(c->reply)memset(c->reply,0,c->reply_size);memory_free(c->reply);c->reply=NULL;c->reply_size=0;}
void steam_cm_destroy(SteamCM *c){if(!c)return;steam_tls_destroy(c->tls);if(c->reply)memset(c->reply,0,c->reply_size);memory_free(c->reply);memset(c,0,sizeof(*c));memory_free(c);}
