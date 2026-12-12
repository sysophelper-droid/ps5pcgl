import {SteamClientSession,clientRefreshToken} from './steam_client.ts';
import type {ClientFactory,CredentialHooks,ClientFailure} from './steam_client.ts';
import type {Event} from './server.ts';
export type ConnectionState='connecting'|'ready'|'reconnecting'|'failed'|'session_invalid';
export type RecoveryOptions={now?:()=>number,random?:()=>number,delays?:readonly number[],attemptMs?:number,budgetMs?:number,stableMs?:number,rateMs?:number};
// One scheduler owns all CM retries. Closing or replacing it invalidates both
// timers and late transport callbacks. Polling a DTO never resets its budget.
export class SteamConnection {
 private client:SteamClientSession|null=null;private retryTimer:NodeJS.Timeout|null=null;private stableTimer:NodeJS.Timeout|null=null;
 private closed=false;private state:ConnectionState='connecting';private token='';private id='';private generation=0;
 private retries=0;private deadline=0;private next=0;private cooldown=0;
 private event:Event;private changed:(state:ConnectionState,id?:string)=>void;private factory?:ClientFactory;private hooks?:CredentialHooks;
 private now:()=>number;private random:()=>number;private delays:readonly number[];private attemptMs:number;private budgetMs:number;private stableMs:number;private rateMs:number;
 constructor(event:Event,changed:(state:ConnectionState,id?:string)=>void,factory?:ClientFactory,hooks?:CredentialHooks,options:RecoveryOptions={}) {
  this.event=event;this.changed=changed;this.factory=factory;this.hooks=hooks;this.now=options.now??(()=>performance.now());this.random=options.random??Math.random;
  this.delays=options.delays??[5000,10000,20000];this.attemptMs=options.attemptMs??30000;this.budgetMs=options.budgetMs??240000;this.stableMs=options.stableMs??60000;this.rateMs=options.rateMs??60000;
  if(this.delays.length>3||this.delays.some(x=>!Number.isFinite(x)||x<1||x>300000)||this.attemptMs<1||this.attemptMs>30000||this.budgetMs<1||this.budgetMs>300000||this.stableMs<1||this.rateMs<1)throw Error('INVALID_RECOVERY_OPTIONS');
 }
 start(token:unknown,id:string):void {
  if(this.closed||this.client||this.retryTimer||this.id)return;
  this.id=id;if(!clientRefreshToken(token,id)){this.invalid();return;}this.token=token;this.deadline=this.now()+this.budgetMs;this.connect();
 }
 private connect():void {
  if(this.closed)return;
  if(!clientRefreshToken(this.token,this.id)){this.invalid();return;}
  if(this.now()>=this.deadline){this.stop('failed');return;}
  const generation=++this.generation;this.next=0;
  const current=()=>!this.closed&&this.generation===generation;
  const client=new SteamClientSession(this.event,(state,_id,failure)=>{
   if(!current())return;
   if(state==='ready') {
    if(this.deadline&&this.now()>=this.deadline){this.stop('failed');return;}
    this.state='ready';this.changed('ready',this.id);
    this.stableTimer=setTimeout(()=>{if(current()&&this.state==='ready'){this.retries=0;this.deadline=0;this.event('steam.recovery_stable',{});}},this.stableMs);this.stableTimer.unref();
   }else this.failed(failure??'fatal');
  },this.factory,{
   ready:(token,id)=>{if(current()&&(!this.deadline||this.now()<this.deadline)){this.token=token;this.hooks?.ready(token,id);}},
   invalid:()=>{if(current())this.hooks?.invalid();}
  });
  this.client=client;this.event('steam.recovery_attempt',{attempt:this.retries+1});client.start(this.token,this.id,Math.min(this.attemptMs,this.deadline-this.now()));
 }
 private failed(failure:ClientFailure):void {
  if(this.closed)return;
  ++this.generation;this.client?.close();this.client=null;
  if(this.stableTimer)clearTimeout(this.stableTimer);this.stableTimer=null;
  if(failure==='invalid'){this.stop('session_invalid');return;}
  if(failure==='fatal'){this.stop('failed');return;}
  if(!this.deadline)this.deadline=this.now()+this.budgetMs;
  if(this.retries>=this.delays.length){this.event('steam.recovery_exhausted',{attempts:this.retries+1});this.stop('failed');return;}
  let delay=Math.round(this.delays[this.retries]*(0.8+Math.max(0,Math.min(1,this.random()))*0.4));
  if(failure==='rate_limited'){this.cooldown=Math.max(this.cooldown,this.now()+this.rateMs);delay=Math.max(delay,this.cooldown-this.now());}
  if(this.now()+delay>=this.deadline){this.event('steam.recovery_exhausted',{attempts:this.retries+1});this.stop('failed');return;}
  this.retries++;this.next=this.now()+delay;this.state='reconnecting';
  this.event('steam.recovery_wait',{retry:this.retries,delay_ms:delay,limited:Number(failure==='rate_limited')});this.changed('reconnecting',this.id);
  this.retryTimer=setTimeout(()=>{this.retryTimer=null;this.connect();},delay);this.retryTimer.unref();
 }
 pause():void {if(this.state==='reconnecting')this.stop('failed');}
 retryAfterMs():number{return Math.max(0,Math.ceil(this.cooldown-this.now()));}
 pollMs():number{return Math.max(1000,Math.min(30000,Math.ceil(this.next-this.now())||1000));}
 retry():void {
  if(this.closed||this.state!=='failed'||!this.token)return;
  if(this.now()<this.cooldown)return;
  this.retries=0;this.deadline=this.now()+this.budgetMs;this.state='connecting';this.changed('connecting');this.connect();
 }
 // Local-only diagnostic: closes the actual CM socket. No synthetic event.
 dropTransport():boolean{return this.client?.dropTransport()??false;}
 // Exercise a genuine Steam rejection using a bad signature, never saved.
 // Does not revoke other Steam devices or change the account's password.
 rejectCredential():boolean {
  if(this.closed||!this.token||this.state!=='ready')return false;
  ++this.generation;this.client?.close();this.client=null;if(this.stableTimer)clearTimeout(this.stableTimer);this.stableTimer=null;
  const parts=this.token.split('.');parts[2]=(parts[2][0]==='A'?'B':'A')+parts[2].slice(1);this.token=parts.join('.');
  this.retries=0;this.deadline=this.now()+this.budgetMs;this.state='reconnecting';this.changed('reconnecting',this.id);this.connect();return true;
 }
 licensesPage(limit:number,cursor:string|null):any {if(this.state!=='ready'||!this.client)throw Error('AUTH_REQUIRED');return this.client.licensesPage(limit,cursor);}
 catalogPage(limit:number,cursor:string|null):any {if(this.state!=='ready'||!this.client)throw Error('AUTH_REQUIRED');return this.client.catalogPage(limit,cursor);}
 coverPath(appid:number):string {if(this.state!=='ready'||!this.client)throw Error('AUTH_REQUIRED');return this.client.coverPath(appid);}
 playtimePage(limit:number,cursor:string|null,refresh=false):any {if(this.state!=='ready'||!this.client)throw Error('AUTH_REQUIRED');return this.client.playtimePage(limit,cursor,refresh);}
 private invalid():void {this.hooks?.invalid();this.stop('session_invalid');}
 private stop(state:'failed'|'session_invalid'):void {
  if(this.retryTimer)clearTimeout(this.retryTimer);this.retryTimer=null;if(this.stableTimer)clearTimeout(this.stableTimer);this.stableTimer=null;
  ++this.generation;this.client?.close();this.client=null;this.state=state;if(state==='session_invalid')this.token='';if(!this.closed)this.changed(state);
 }
 close():void {if(this.closed)return;this.closed=true;this.stop('failed');this.token='';this.id='';}
}
