import {randomBytes} from 'node:crypto';
import type {SessionVault} from './session_vault.ts';
import {LoginSession,EAuthTokenPlatformType} from 'steam-session';
import type {Event} from './server.ts';
import {SteamConnection} from './steam_connection.ts';
import type {RecoveryOptions} from './steam_connection.ts';
import {individualSteamID} from './steam_client.ts';
import type {ClientFactory} from './steam_client.ts';
// Internal transport boundary; refreshToken is never included in public DTOs.
export interface QRSession {
 loginTimeout:number;
 refreshToken?:string;
 startWithQR():Promise<{qrChallengeUrl?:string}>;
 cancelLoginAttempt():boolean;
 on(name:'error'|'timeout'|'authenticated'|'remoteInteraction',listener:(...args:any[])=>void):any;
 steamID?:{getSteamID64():string}|null;
}
export type QRFactory=()=>QRSession;
export function createSteamQRSession():LoginSession {
 const session=new LoginSession(EAuthTokenPlatformType.SteamClient,{machineFriendlyName:'PS5Steam',machineId:true});
 // Upstream attaches a DEBUG listener that can print QR challenges and tokens.
 // This service uses only its fixed, redacted events, including with DEBUG=*.
 session.removeAllListeners('debug');session.removeAllListeners('debug-handler');
 return session;
}
const productionFactory:QRFactory=createSteamQRSession;
export const isSteamQR=(uri:string)=>uri.length<=64 && /^https:\/\/s\.team\/q\/1\/[1-9][0-9]{0,19}$/.test(uri);
export class QRFailure extends Error {
 readonly retryAfterMs?:number;
 constructor(code:string,retryAfterMs?:number){super(code);this.retryAfterMs=retryAfterMs;}
}
type Attempt={owner:string,id:string,state:string,uri:string|null,expires:number,deadline:number,
 session:QRSession|null,client:SteamConnection|null,epoch:number,restoring:boolean,handoff:boolean,timer:NodeJS.Timeout|null,steamID:string|null};
type QROptions={now?:()=>number,wall?:()=>number,durationMs?:number,historyLimit?:number,clientFactory?:ClientFactory,vault?:SessionVault,recovery?:RecoveryOptions};
const active=(a:Attempt)=>a.state==='connecting'||a.state==='waiting_for_confirmation'||a.state==='reconnecting';
export class SteamQR {
 private cleanup:{owner:string,promise:Promise<void>}|null=null;private logoutBlocked=new Set<string>();
 private rateUntil=0;private recovery?:RecoveryOptions;private current:Attempt|null=null;private vault?:SessionVault;
 // IDs are never evicted and reused within this process. Capacity fails closed.
 private seen=new Map<string,{owner:string,state:string}>();
 private starts:number[]=[];
 // Cancel-before-start tombstones per owner; bounded so they cannot exhaust `seen`.
 private tombstones=new Map<string,number>();
 private event:Event;private factory:QRFactory;private clientFactory?:ClientFactory;
 private now:()=>number;private wall:()=>number;private duration:number;private historyLimit:number;
 constructor(event:Event,factory:QRFactory=productionFactory,options:QROptions={}) {
  this.recovery=options.recovery;this.vault=options.vault;this.event=event;this.factory=factory;this.clientFactory=options.clientFactory;this.now=options.now??(()=>performance.now());this.wall=options.wall??(()=>Date.now());
  this.duration=options.durationMs??120000;this.historyLimit=options.historyLimit??4096;
  if(this.duration<50||this.duration>120000||this.historyLimit<1||this.historyLimit>4096) throw new Error('INVALID_QR_OPTIONS');
 }
 private retire(a:Attempt,dropSession=true) {
  this.rateUntil=Math.max(this.rateUntil,this.now()+(a.client?.retryAfterMs()??0));
  if(a.timer) clearTimeout(a.timer);a.timer=null;a.uri=null;
  try{a.session?.cancelLoginAttempt();}catch{}
  if(dropSession) a.session=null;
  const client=a.client;a.client=null;client?.close();
 }
 private terminal(a:Attempt,state:string) {
  if(this.current!==a || !active(a)) return;
  a.state=state;this.seen.set(a.id,{owner:a.owner,state});this.retire(a);
  this.event('steam.qr_state',{state:['expired','denied','failed','cancelled'].indexOf(state)+1});
 }
 private live(a:Attempt):boolean {
  if(this.current!==a || !active(a)) return false;
  if(this.now()>=a.deadline) {this.terminal(a,'expired');return false;}
  return true;
 }
 private data(a:Attempt):any {
  const d={state:a.state,attempt_id:null as string|null,steam_id:null as string|null,challenge_uri:null as string|null,expires_at:null as number|null,poll_after_ms:null as number|null};
  if(a.state==='authenticated'||a.state==='reconnecting') {d.steam_id=a.steamID;if(a.state==='reconnecting')d.poll_after_ms=a.client?.pollMs()??1000;}
  else if(a.state!=='session_invalid') {d.attempt_id=a.id;if(active(a)) d.poll_after_ms=1000;}
  if(a.state==='waiting_for_confirmation') {d.challenge_uri=a.uri;d.expires_at=Math.floor(a.expires/1000);}
  return d;
 }
 private remember(id:string,owner:string,state:string) {
  if(this.seen.size>=this.historyLimit) throw new QRFailure('LIMIT_EXCEEDED');
  this.seen.set(id,{owner,state});
 }
 start(owner:string,id:string):any {
  if(this.cleanup||this.logoutBlocked.has(owner))throw new QRFailure('STEAM_UNAVAILABLE',1000);
  if(!/^[0-9a-f]{32}$/.test(id)) throw new QRFailure('INVALID_REQUEST');
  const old=this.current;
  const cooldown=Math.max(old?.client?.retryAfterMs()??0,this.rateUntil-this.now());if(cooldown>0)throw new QRFailure('RATE_LIMITED',cooldown);
  if(old?.owner===owner && old.id===id) {this.live(old);return this.data(old);}
  if(this.seen.has(id)) throw new QRFailure('STALE_ATTEMPT');
  if(old) this.live(old);
  if(old && old.owner!==owner && (active(old)||old.state==='authenticated')) throw new QRFailure('STALE_ATTEMPT');
  const now=this.now();this.starts=this.starts.filter(t=>t>now-60000);
  if(this.starts.length>=3) throw new QRFailure('RATE_LIMITED',Math.max(1000,Math.ceil(this.starts[0]+60000-now)));
  this.remember(id,owner,'connecting');this.starts.push(now);
  if(old) {if(active(old)) this.terminal(old,'cancelled');else this.retire(old);this.event('steam.qr_replaced',{});}
  const a:Attempt={owner,id,state:'connecting',uri:null,expires:this.wall()+this.duration,deadline:now+this.duration,
   session:null,client:null,epoch:this.vault?.begin()??0,restoring:false,handoff:false,timer:null,steamID:null};
  this.current=a;
  a.timer=setTimeout(()=>this.terminal(a,'expired'),this.duration);a.timer.unref();
  let session:QRSession;
  try{session=this.factory();session.loginTimeout=this.duration;a.session=session;}catch{this.terminal(a,'failed');return this.data(a);}
  session.on('error',(e:any)=>{if(!a.handoff&&this.live(a)) this.terminal(a,e?.eresult===9?'denied':'failed');});
  session.on('timeout',()=>{if(!a.handoff&&this.live(a)) this.terminal(a,'expired');});
  session.on('remoteInteraction',()=>{if(this.live(a)&&a.state==='waiting_for_confirmation') this.event('steam.qr_scanned',{});});
  session.on('authenticated',()=>{
   if(a.handoff||!this.live(a)) return;
   let steamID:string|undefined;
   try{steamID=session.steamID?.getSteamID64();}catch{}
   if(!individualSteamID(steamID)) {this.terminal(a,'failed');return;}
   // QR approval is a credential handoff, not an authenticated CM session.
   // Clear the challenge and keep polling in connecting until loggedOn verifies ID.
   a.handoff=true;a.state='connecting';a.uri=null;this.event('steam.qr_authenticated',{});
   const token=session.refreshToken;
   try{session.cancelLoginAttempt();}catch{}a.session=null;
   this.connect(a,token,steamID);
  });
  this.event('steam.qr_started',{});
  Promise.resolve().then(()=>{if(this.live(a)) return session.startWithQR();}).then(result=>{
   if(!this.live(a)) {if(this.current!==a||a.state!=='authenticated') {try{session.cancelLoginAttempt();}catch{}this.retire(a);}return;}
   if(a.handoff) return;
   if(!result?.qrChallengeUrl||!isSteamQR(result.qrChallengeUrl)) {this.terminal(a,'failed');return;}
   a.uri=result.qrChallengeUrl;a.state='waiting_for_confirmation';this.event('steam.qr_ready',{});
  }).catch(()=>{if(!a.handoff&&this.live(a)) this.terminal(a,'failed');});
  return this.data(a);
 }
 private connect(a:Attempt,token:unknown,steamID:string):void {
  if(a.timer)clearTimeout(a.timer);a.timer=null;a.deadline=Infinity;a.handoff=true;a.steamID=steamID;
  const client=new SteamConnection(this.event,(state,id)=>{
   if(this.current!==a)return;
   if(state==='ready') {
    if(!this.live(a)){client.close();return;}
    a.steamID=id!;a.state='authenticated';this.seen.set(a.id,{owner:a.owner,state:'authenticated'});
    if(a.restoring){a.restoring=false;this.event('session.restore_ready',{});}
   }else if(state==='reconnecting'||state==='connecting') {
    a.state=state;if(state==='reconnecting')a.steamID=id!;this.seen.set(a.id,{owner:a.owner,state});
   }else {
    a.state=state;a.steamID=null;this.seen.set(a.id,{owner:a.owner,state});
   }
  },this.clientFactory,{
   ready:(refresh_token,id)=>{if(this.current===a&&(this.live(a)||a.state==='authenticated'))this.vault?.remember(a.epoch,{version:1,owner:a.owner,steam_id:id,refresh_token});},
   invalid:()=>{if(this.current===a)this.vault?.forgetIf(a.epoch);}
  },this.recovery);
  a.client=client;client.start(token,steamID);
 }
 cancelSession(owner:string):any {const a=this.current;if(a?.owner===owner&&a.state==='reconnecting'){a.client?.pause();a.state='cancelled';this.seen.set(a.id,{owner,state:'cancelled'});}return this.status(owner);}
 retry(owner:string):any {if(this.cleanup||this.logoutBlocked.has(owner))throw new QRFailure('STEAM_UNAVAILABLE',1000);if(this.current?.owner===owner)this.current.client?.retry();return this.status(owner);}
 diagnostic(action:string):boolean {const a=this.current;if(!a?.client)return false;return action==='cm-drop'?a.client.dropTransport():action==='cm-reject'?a.client.rejectCredential():false;}
 async restore():Promise<void> {
  if(!this.vault||this.current||this.cleanup)return;
  const loaded=await this.vault.load();if(!loaded)return;
  const {record,epoch}=loaded,id=randomBytes(16).toString('hex');
  const a:Attempt={owner:record.owner,id,state:'connecting',uri:null,expires:0,deadline:this.now()+30000,
   session:null,client:null,epoch,restoring:true,handoff:true,timer:null,steamID:null};
  this.remember(id,a.owner,'connecting');this.current=a;
  this.event('session.restore_started',{});
  this.connect(a,record.refresh_token,record.steam_id);
 }
 async logoutOwner(owner:string,revoke:()=>void):Promise<any> {
  if(this.cleanup){if(this.cleanup.owner!==owner)throw new QRFailure('STEAM_UNAVAILABLE',1000);await this.cleanup.promise;return this.status(owner);}
  const own=this.current?.owner===owner;
  if(own)this.logoutBlocked.add(owner);
  if(own){const a=this.current!;this.current=null;this.retire(a);a.steamID=null;}
  for(const [id,entry] of this.seen)if(entry.owner===owner)this.seen.delete(id);
  this.event('session.logout_started',{});
  const promise=Promise.resolve().then(async()=>{
   revoke();
   if(this.vault&&!await this.vault.eraseOwner(owner,own))throw Error('CLEANUP_INCOMPLETE');
   this.logoutBlocked.delete(owner);this.event('session.logout_complete',{});
  }).catch(()=>{this.event('session.logout_incomplete',{});throw new QRFailure('INTERNAL_ERROR');}).finally(()=>{this.cleanup=null;});
  this.cleanup={owner,promise};await promise;return this.status(owner);
 }
 connectionState():string{return this.current?.state??'signed_out';}
 clearSaved():void {this.vault?.forget();this.close();}
 poll(owner:string,id:string):any {
  const a=this.current;if(!a||a.owner!==owner||a.id!==id) throw new QRFailure('STALE_ATTEMPT');
  this.live(a);return this.data(a);
 }
 cancel(owner:string,id:string):any {
  if(!/^[0-9a-f]{32}$/.test(id)) throw new QRFailure('INVALID_REQUEST');
  const a=this.current;
  if(a?.owner===owner&&a.id===id) {this.live(a);this.terminal(a,'cancelled');return this.data(a);}
  const prior=this.seen.get(id);
  if(prior&&prior.owner!==owner) throw new QRFailure('STALE_ATTEMPT');
  // Cancel-before-start is a tombstone, so a delayed POST cannot resurrect it.
  if(!prior) {const n=this.tombstones.get(owner)??0;if(n>=64) throw new QRFailure('LIMIT_EXCEEDED');this.remember(id,owner,'cancelled');this.tombstones.set(owner,n+1);}
  return {state:'cancelled',attempt_id:id,steam_id:null,challenge_uri:null,expires_at:null,poll_after_ms:null};
 }
 status(owner:string):any {
  if(this.current?.owner===owner) return this.poll(owner,this.current.id);
  return {state:'signed_out',attempt_id:null,steam_id:null,challenge_uri:null,expires_at:null,poll_after_ms:null};
 }
 private dataClient(owner:string,resume=false):SteamConnection {
  const a=this.current;
  if(!a||a.owner!==owner||!a.client)throw new Error('AUTH_REQUIRED');
  // A known owner's transport outage is recoverable without a fresh QR.
  // A different owner must not learn whether this session is reconnecting.
  if(a.state==='failed'&&resume){
   const wait=a.client.retryAfterMs();
   if(wait)throw new QRFailure('RATE_LIMITED',Math.max(1000,wait));
   a.client.retry();
  }
  if(['connecting','reconnecting','failed'].includes(a.state))throw new QRFailure('STEAM_UNAVAILABLE',a.client.pollMs());
  if(a.state!=='authenticated')throw new Error('AUTH_REQUIRED');
  return a.client;
 }
 licensesPage(owner:string,limit:number,cursor:string|null):any {
  return this.dataClient(owner).licensesPage(limit,cursor);
 }
 catalogPage(owner:string,limit:number,cursor:string|null):any {
  return this.dataClient(owner).catalogPage(limit,cursor);
 }
 coverPath(owner:string,appid:number):string {
  const a=this.current;if(!a||a.owner!==owner||a.state!=='authenticated'||!a.client)throw Error('AUTH_REQUIRED');
  return a.client.coverPath(appid);
 }
 playtimePage(owner:string,limit:number,cursor:string|null,refresh=false):any {
  return this.dataClient(owner,refresh).playtimePage(limit,cursor,refresh);
 }
 cancelOwner(owner:string):void {if(this.current?.owner===owner) {this.vault?.forget();this.terminal(this.current,'cancelled');this.retire(this.current);this.current=null;}}
 close():void {if(this.current) {this.terminal(this.current,'cancelled');this.retire(this.current);this.current=null;}}
}
