import {randomBytes,createHash} from 'node:crypto';
import type {Event} from './server.ts';
import type {OwnershipCache} from './ownership.ts';
export interface PlaytimeTransport {readOwnPlaytime(signal?:AbortSignal):Promise<any>;}
export class PlaytimeCache {
 private own:OwnershipCache;private client:PlaytimeTransport;private event:Event;
 private generation=0;private pending=false;private snapshot:any=null;private ownershipID='';
 private controller:AbortController|null=null;private timer:NodeJS.Timeout|null=null;private starts:number[]=[];
 constructor(own:OwnershipCache,client:PlaytimeTransport,event:Event){this.own=own;this.client=client;this.event=event;}
 refresh(steamID:string):void {
  const base=this.own.allApps(steamID),now=performance.now();
  this.starts=this.starts.filter(t=>t>now-60000);if(this.starts.length>=6)throw new Error('RATE_LIMITED');
  this.starts.push(now);this.clear();const generation=this.generation;this.ownershipID=base.snapshot_id;
  this.pending=true;const controller=new AbortController();this.controller=controller;this.event('steam.playtime_loading',{});
  const publish=(response:any,failed:boolean,error?:any)=>{
   if(this.generation!==generation||!this.pending)return;
   if(this.timer)clearTimeout(this.timer);this.timer=null;this.pending=false;
   if(failed)this.event('steam.playtime_error',{stage:Number.isInteger(error?.stage)?error.stage:0,result:Number.isInteger(error?.result)?error.result:0});
   const times=new Map<number,number|null>();
   if(!failed)try {
    if(!Array.isArray(response?.games)||response.games.length>20000)throw new Error();
    for(const row of response.games){
     if(!Number.isInteger(row?.appid)||row.appid<1||row.appid>4294967295||times.has(row.appid))throw new Error();
     const n=row.playtime_forever;
     if(n!==undefined&&n!==null&&(!Number.isInteger(n)||n<0||n>4294967295))throw new Error();
     times.set(row.appid,n??null);
    }
   }catch{failed=true;times.clear();this.event('steam.playtime_error',{stage:6,result:0});}
   const apps=base.apps.map((app:any)=>({...app,playtime_minutes:failed?null:times.get(app.appid)??null}));
   const known=apps.filter((a:any)=>a.playtime_minutes!==null).length,zero=apps.filter((a:any)=>a.playtime_minutes===0).length;
   this.snapshot={...base,snapshot_id:randomBytes(16).toString('hex'),apps,
    playtime_status:failed?'unavailable':'ready',playtime_counts:[known,zero,apps.length-known],playtime_synced_at:failed?null:Math.floor(Date.now()/1000)};
   this.event(failed?'steam.playtime_unavailable':'steam.playtime_ready',{known,zero,missing:apps.length-known});
  };
  this.timer=setTimeout(()=>{publish(null,true);controller.abort();},12000);this.timer.unref();
  Promise.resolve().then(()=>this.client.readOwnPlaytime(controller.signal)).then(r=>publish(r,false),e=>publish(null,true,e));
 }
 page(steamID:string,limit:number,cursor:string|null):any {
  if(!Number.isInteger(limit)||limit<1||limit>32)throw new Error('INVALID_REQUEST');
  const current=this.own.page(steamID,1,null);
  if(current.snapshot_id!==this.ownershipID){this.clear();if(!cursor)this.refresh(steamID);throw new Error(cursor?'SNAPSHOT_EXPIRED':'STEAM_UNAVAILABLE');}
  if(this.pending)throw new Error('STEAM_UNAVAILABLE');
  const s=this.snapshot;if(!s)throw new Error('STEAM_UNAVAILABLE');
  const key=(offset:number)=>createHash('sha256').update(`${s.snapshot_id}:${limit}:${offset}`).digest('hex').slice(0,32);
  let offset=0;if(cursor!==null){offset=-1;for(let i=limit;i<s.apps.length;i+=limit)if(key(i)===cursor){offset=i;break;}if(offset<0)throw new Error('SNAPSHOT_EXPIRED');}
  const apps=s.apps.slice(offset,offset+limit);
  return {...s,apps,offset,next_cursor:offset+apps.length<s.apps.length?key(offset+limit):null};
 }
 clear():void {++this.generation;this.pending=false;this.snapshot=null;this.ownershipID='';if(this.timer)clearTimeout(this.timer);this.timer=null;this.controller?.abort();this.controller=null;}
}
