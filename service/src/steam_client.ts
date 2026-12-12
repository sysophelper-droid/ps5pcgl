import SteamUser from 'steam-user';
import {readOwnPlaytime} from './playtime_transport.ts';
import type {CMPlaytimeTransport} from './playtime_transport.ts';
import {PlaytimeCache} from './playtime.ts';
import type {PlaytimeTransport} from './playtime.ts';
import type {EventEmitter} from 'node:events';
import {randomInt} from 'node:crypto';
import type {LoginSession} from 'steam-session';
import type {Event} from './server.ts';
import {OwnershipCache} from './ownership.ts';
import type {OwnershipTransport} from './ownership.ts';

export interface ClientTransport extends OwnershipTransport,PlaytimeTransport {
 dispose?():void;
 dropTransport?():boolean;
 steamID?:{getSteamID64():string}|null;
 logOn(details:{refreshToken:string,steamID:string,machineName:string,logonID:number}):void;
 logOff():void;
 on(name:'loggedOn'|'error'|'disconnected'|'steamGuard'|'licenses'|'ownershipCached'|'refreshToken',listener:(...args:any[])=>void):any;
}
export type ClientFactory=()=>ClientTransport;
export function createSteamClient():SteamUser & PlaytimeTransport {
 const client=new SteamUser({dataDirectory:null,autoRelogin:false,renewRefreshTokens:true,
  saveAppTickets:false,enablePicsCache:true,changelistUpdateInterval:0});
 // Web cookies are not needed for the CM-session milestone. The default method
 // has its own retry loop, so defer web logon until a feature actually needs it.
 client.webLogOn=()=>{};
 // Pinned steam-user 5.3.0 creates its own LoginSession after CM logon. Remove
 // upstream DEBUG listeners from that session before it processes any tokens.
 const internal=client as SteamUser & {_getLoginSession():LoginSession,_doConnection():Promise<void>,_handleLogOnResponse(body:any):Promise<void>,_handleConnectionClose(connection:any):void,_connection?:{end(ignore?:boolean):void},_disconnect(suppress:boolean):void};
 const get=internal._getLoginSession.bind(client);
 internal._getLoginSession=()=>{const s=get();s.removeAllListeners('debug');s.removeAllListeners('debug-handler');return s;};
 // The pinned library retries some initial failures internally even with
 // autoRelogin=false. Surface them so our single bounded scheduler owns retries.
 const connection=internal._doConnection.bind(client);let attempted=false;
 internal._doConnection=async()=>{
  if((client as any)._connectionClosed)return;
  if(attempted){internal._disconnect(true);client.emit('error',Object.assign(new Error('CM_RETRY_HANDOFF'),{eresult:3}));return;}
  attempted=true;await connection();
 };
 const response=internal._handleLogOnResponse.bind(client);
 internal._handleLogOnResponse=async body=>{
  if([2,20,48].includes(body.eresult)){internal._disconnect(true);client.emit('error',Object.assign(new Error('CM_TRANSIENT'),{eresult:body.eresult}));return;}
  await response(body);
 };
 const handleClose=internal._handleConnectionClose.bind(client);
 internal._handleConnectionClose=connection=>{
  if((client as any)._connection!==connection)return;
  // A queued LogOnResponse must run before its following socket close.
  if((client as any)._useMessageQueue){handleClose(connection);return;}
  internal._disconnect(true);client.emit('error',Object.assign(new Error('CM_CLOSED'),{eresult:3}));
 };
 client.removeAllListeners('debug');(client as unknown as EventEmitter).removeAllListeners('debug-verbose');
 return Object.assign(client,{dispose:()=>internal._disconnect(true),dropTransport:()=>{if(!internal._connection)return false;internal._connection.end(false);return true;},readOwnPlaytime:(signal?:AbortSignal)=>readOwnPlaytime(client as unknown as CMPlaytimeTransport,signal)});
}
export function individualSteamID(id:unknown):id is string {
 if(typeof id!=='string'||!/^[1-9][0-9]{0,19}$/.test(id)) return false;
 const n=BigInt(id);
 return n<=18446744073709551615n && n>>56n===1n && ((n>>52n)&15n)===1n && (n&0xffffffffn)!==0n;
}
export function clientRefreshToken(token:unknown,expected:string,now=Date.now()):token is string {
 if(typeof token!=='string'||token.length>16384||!individualSteamID(expected)||!/^[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+$/.test(token)) return false;
 try {
  const p=JSON.parse(Buffer.from(token.split('.')[1],'base64url').toString('utf8'));
  // These are preflight checks, not signature verification. Only a successful
  // Steam CM loggedOn response authenticates the token and its owner.
  return p?.iss==='steam' && p.sub===expected && Array.isArray(p.aud) && p.aud.includes('client') && p.aud.includes('derive') &&
   Number.isSafeInteger(p.exp) && p.exp>Math.floor(now/1000);
 }catch{return false;}
}
export type CredentialHooks={ready:(token:string,id:string)=>void,invalid:()=>void};
export type ClientFailure='transient'|'rate_limited'|'invalid'|'fatal';
export function clientFailure(result:unknown,network=false):ClientFailure {
 if([5,6,15,18,19,26,27,34,63,65,66,71,74,77,85,88,121,126].includes(result as number))return 'invalid';
 if([25,84,87].includes(result as number))return 'rate_limited';
 if([0,2,3,10,16,20,35,36,37,38,48,55].includes(result as number)||network)return 'transient';
 return 'fatal';
}
export type ClientState='connecting'|'ready'|'failed'|'session_invalid';
export class SteamClientSession {
 private client:ClientTransport|null=null;private timer:NodeJS.Timeout|null=null;
 private playtime:PlaytimeCache|null=null;
 private ownership:OwnershipCache|null=null;private ownershipPending=false;
 private closed=false;private state:ClientState='connecting';private expected='';
 private token='';private credentials?:CredentialHooks;
 private event:Event;private factory:ClientFactory;private changed:(state:ClientState,id?:string,failure?:ClientFailure)=>void;
 constructor(event:Event,changed:(state:ClientState,id?:string,failure?:ClientFailure)=>void,factory:ClientFactory=createSteamClient,credentials?:CredentialHooks) {
  this.event=event;this.changed=changed;this.factory=factory;this.credentials=credentials;
 }
 start(token:unknown,expected:string,timeoutMs=30000):void {
  if(this.closed||this.client) return;
  this.expected=expected;
  if(!clientRefreshToken(token,expected)) {this.credentials?.invalid();this.fail('failed','invalid');return;}
  this.token=token;
  let client:ClientTransport;
  try{client=this.factory();this.client=client;this.ownership=new OwnershipCache(client,this.event);this.playtime=new PlaytimeCache(this.ownership,client,this.event);}catch{this.fail('failed');return;}
  client.on('licenses',()=>{if(!this.closed){this.playtime?.clear();this.ownership?.loading();}});
  client.on('ownershipCached',()=>{if(this.closed)return;if(this.state==='ready')this.ownership?.capture();else this.ownershipPending=true;});
  client.on('loggedOn',()=>{
   if(this.closed) {try{client.logOff();}catch{}return;}
   if(this.state!=='connecting') return;
   let id:string|undefined;try{id=client.steamID?.getSteamID64();}catch{}
   if(!individualSteamID(id)||id!==this.expected) {this.event('steam.client_identity_rejected',{});this.credentials?.invalid();this.fail('failed','invalid');return;}
   this.state='ready';if(this.timer) clearTimeout(this.timer);this.timer=null;
   this.credentials?.ready(this.token,id);
   this.event('steam.client_ready',{identity_match:1,individual:1});this.changed('ready',id);if(this.ownershipPending)this.ownership?.capture();
  });
  client.on('refreshToken',(token:unknown)=>{
   if(this.closed)return;
   if(!clientRefreshToken(token,this.expected)){this.credentials?.invalid();this.fail(this.state==='ready'?'session_invalid':'failed','invalid');return;}
   this.token=token;if(this.state==='ready')this.credentials?.ready(token,this.expected);
  });
  client.on('error',(error:any)=>{
   if(this.closed)return;const failure=clientFailure(error?.eresult,['ECONNRESET','ECONNREFUSED','ENETUNREACH','EHOSTUNREACH','ETIMEDOUT','EAI_AGAIN','ENOTFOUND'].includes(error?.code));
   if(failure==='invalid')this.credentials?.invalid();this.fail(this.state==='ready'?'session_invalid':'failed',failure,Number.isInteger(error?.eresult)?error.eresult:0);
  });
  client.on('disconnected',(result:unknown)=>{if(this.closed)return;const failure=clientFailure(result);if(failure==='invalid')this.credentials?.invalid();this.fail(this.state==='ready'?'session_invalid':'failed',failure,typeof result==='number'?result:0);});
  client.on('steamGuard',()=>{if(this.closed)return;this.credentials?.invalid();this.fail('failed','invalid');});
  this.timer=setTimeout(()=>this.fail('failed','transient'),Math.max(1,Math.min(30000,timeoutMs)));this.timer.unref();
  this.event('steam.client_connecting',{});
  try{client.logOn({refreshToken:token,steamID:expected,machineName:'PS5Steam',logonID:randomInt(1,0x7fffffff)});}
  catch{this.fail('failed');}
 }
 licensesPage(limit:number,cursor:string|null):any {
  if(this.closed||this.state!=='ready'||!this.ownership)throw new Error('AUTH_REQUIRED');
  return this.ownership.page(this.expected,limit,cursor);
 }
 catalogPage(limit:number,cursor:string|null):any {
  if(this.closed||this.state!=='ready'||!this.ownership)throw new Error('AUTH_REQUIRED');
  return this.ownership.catalogPage(this.expected,limit,cursor);
 }
 coverPath(appid:number):string {
  if(this.closed||this.state!=='ready'||!this.ownership)throw Error('AUTH_REQUIRED');
  return this.ownership.coverPath(this.expected,appid);
 }
 playtimePage(limit:number,cursor:string|null,refresh=false):any {
  if(this.closed||this.state!=='ready'||!this.playtime)throw new Error('AUTH_REQUIRED');
  if(refresh)this.playtime.refresh(this.expected);
  return this.playtime.page(this.expected,limit,cursor);
 }
 dropTransport():boolean {return !this.closed&&(this.client?.dropTransport?.()??false);}
 private fail(state:'failed'|'session_invalid',failure:ClientFailure='fatal',result=0):void {
  if(this.closed) return;
  this.state=state;this.close();this.event('steam.client_failure',{kind:['transient','rate_limited','invalid','fatal'].indexOf(failure)+1,result});this.event('steam.client_state',{state:state==='failed'?1:2});this.changed(state,undefined,failure);
 }
 close():void {
  if(this.closed) return;this.closed=true;
  if(this.timer) clearTimeout(this.timer);this.timer=null;this.expected='';this.token='';this.playtime?.clear();this.playtime=null;this.ownership?.clear();this.ownership=null;
  try{if(this.client?.dispose)this.client.dispose();else this.client?.logOff();}catch{}this.client=null;
 }
}
