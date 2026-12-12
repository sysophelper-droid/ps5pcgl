import {createRequire} from 'node:module';
const require=createRequire(import.meta.url);
// Pinned steam-user 5.3.0 already ships this Valve client-protocol schema.
const schema=require('steam-user/protobufs/generated/_load.js');
const EMsg=require('steam-user/enums/EMsg.js');
const method='Player.ClientGetLastPlayedTimes#1';
const rpc=schema.Player.methods.ClientGetLastPlayedTimes;
if(rpc?.requestType!=='.CPlayer_GetLastPlayedTimes_Request'||rpc?.responseType!=='.CPlayer_GetLastPlayedTimes_Response')throw new Error('UNSUPPORTED_PLAYTIME_SCHEMA');
export interface CMPlaytimeTransport {
 _currentJobID:number;
 _jobs:{delete(key:string):void};
 _send(header:any,body:Buffer,callback:(body:any,header:any)=>void):void;
}
export function readOwnPlaytime(client:CMPlaytimeTransport,signal?:AbortSignal,timeoutMs=10000):Promise<any> {
 return new Promise((resolve,reject)=>{
  let finished=false,job:string|undefined;
  const finish=(error:boolean,value?:any,stage=4,result=0)=>{if(finished)return;finished=true;clearTimeout(timer);signal?.removeEventListener('abort',abort);if(job)client._jobs.delete(job);error?reject(Object.assign(new Error('PLAYTIME_UNAVAILABLE'),{stage,result})):resolve(value);};
  const abort=()=>finish(true,undefined,2);
  const timer=setTimeout(()=>finish(true,undefined,1),timeoutMs);timer.unref();
  if(signal?.aborted){abort();return;}signal?.addEventListener('abort',abort,{once:true});
  try {
   const request=Buffer.from(schema.CPlayer_GetLastPlayedTimes_Request.encode({min_last_played:0}).finish());
   const before=client._currentJobID;
   client._send({msg:EMsg.ServiceMethodCallFromClient,proto:{target_job_name:method,realm:1}},request,(body,header)=>{
    if(finished)return;
    try {
     if(header?.proto?.eresult!==1){finish(true,undefined,3,Number.isInteger(header?.proto?.eresult)?header.proto.eresult:0);return;}
     if(header.proto.target_job_name!==method)throw new Error();
     const bytes=Buffer.isBuffer(body)?body:body.toBuffer();if(!Buffer.isBuffer(bytes)||bytes.length>4*1024*1024)throw new Error();
     // No defaults: an absent playtime_forever must not turn into zero.
     const result=schema.CPlayer_GetLastPlayedTimes_Response.toObject(schema.CPlayer_GetLastPlayedTimes_Response.decode(bytes),{longs:String});
     finish(false,{games:result.games??[]});
    }catch{finish(true,undefined,4);}
   });
   if(client._currentJobID===before+1){job=String(client._currentJobID);if(finished)client._jobs.delete(job);}else if(!finished)finish(true,undefined,5);
  }catch{finish(true,undefined,5);}
 });
}
