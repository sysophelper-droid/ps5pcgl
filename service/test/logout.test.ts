import {test} from 'node:test';
import assert from 'node:assert/strict';
import {EventEmitter} from 'node:events';
import https from 'node:https';
import {readFileSync,mkdtempSync,rmSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {SteamQR} from '../src/steam_qr.ts';
import {SessionVault,VaultError} from '../src/session_vault.ts';
import type {Credential} from '../src/session_vault.ts';
import {Pairings,digest} from '../src/pairing.ts';
import {createService} from '../src/server.ts';
import {root} from '../src/contract.ts';
import {FakeClient,syntheticToken,account} from './steam_fakes.ts';
const key='ab'.repeat(32),fresh='cd'.repeat(32),unknown='ef'.repeat(32),owner=digest(key);
const credential=(o=owner):Credential=>({version:1,owner:o,steam_id:account,refresh_token:syntheticToken()});
class Memory {
 value:any=credential();fail=false;
 async read(){if(this.fail)throw new VaultError(-25308);return this.value;}
 async write(r:Credential){if(this.fail)throw new VaultError(-25308);this.value={...r};}
 async delete(){if(this.fail)throw new VaultError(-25308);this.value=null;}
}
async function setup(){
 const directory=mkdtempSync(join(tmpdir(),'ps5steam-logout-')),p=new Pairings(directory);p.approve(p.start(key).code!);p.approve(p.start(fresh).code!);
 const backend=new Memory(),events:any[]=[],clients:FakeClient[]=[];
 const event=(event:string,fields:any)=>events.push({event,...fields});
 const vault=new SessionVault(backend,h=>p.hasOwner(h),event);
 const qr=new SteamQR(event,undefined,{vault,clientFactory:()=>{const c=new FakeClient();clients.push(c);return c;}});await qr.restore();
 const server=createService({host:'127.0.0.1',port:0,cert:readFileSync(new URL('.local/service/server.pem',root)),key:readFileSync(new URL('.local/service/server.key',root)),pairings:p,allowed:['127.0.0.1'],event,qr});
 await new Promise<void>(r=>server.listen(0,'127.0.0.1',r));const port=(server.address() as {port:number}).port;
 const request=(path:string,token:string|null=key,method='GET',extraHeaders:any={})=>new Promise<{status:number,body:any}>((yes,no)=>{
  const req=https.request({hostname:'127.0.0.1',port,path:path+(path.includes('?')?'&':'?')+'request_id='+'0'.repeat(32),method,ca:readFileSync(new URL('config/server-ca.pem',root)),headers:{...(token?{Authorization:'Bearer '+token}:{}),...extraHeaders}},res=>{let body='';res.setEncoding('utf8');res.on('data',x=>body+=x);res.on('end',()=>yes({status:res.statusCode!,body:JSON.parse(body)}));});req.on('error',no);req.end();
 });
 const close=async()=>{qr.close();await vault.flush();server.closeAllConnections();await new Promise<void>(r=>server.close(()=>r()));rmSync(directory,{recursive:true,force:true});};
 return {p,backend,vault,qr,events,clients,request,close};
}
test('full logout revokes the old device, closes CM, erases Keychain and returns only signed_out',async()=>{
 const x=await setup();try{
  const c=x.clients[0];c.emit('ownershipCached');assert.equal((await x.request('/v1/catalog')).status,200);
  const done=await x.request('/v1/session/logout',key,'POST');assert.equal(done.status,200);assert.equal(done.body.data.state,'signed_out');
  assert(Object.values(done.body.data).slice(1).every(v=>v===null));assert(c.offCount);assert.equal(x.backend.value,null);assert.equal(x.vault.status(),'empty');assert(!x.p.authorized(key));
  for(const route of ['/v1/session','/v1/catalog','/v1/licenses','/v1/playtime'])assert.equal((await x.request(route)).status,403);
  const again=await x.request('/v1/session/logout',key,'POST');assert.equal(again.status,200);assert.equal(again.body.data.state,'signed_out');
  c.emit('loggedOn');c.emit('refreshToken',syntheticToken({iat:9}));c.emit('ownershipCached');assert.equal(x.qr.connectionState(),'signed_out');assert.equal(x.backend.value,null);
  const boot=new SteamQR(()=>{},undefined,{vault:new SessionVault(x.backend,h=>x.p.hasOwner(h),()=>{}),clientFactory:()=>{throw Error('must not restore');}});await boot.restore();assert.equal(boot.status(owner).state,'signed_out');boot.close();
  const log=JSON.stringify(x.events);for(const secret of [key,account,syntheticToken()])assert(!log.includes(secret));
 }finally{await x.close();}
});
test('unknown/other device cannot log out the active owner, and malformed/unsafe requests do not mutate',async()=>{
 const x=await setup();try{
  for(const token of [fresh,unknown])assert.equal((await x.request('/v1/session/logout',token,'POST')).body.data.state,'signed_out');
  assert.equal(x.qr.status(owner).state,'authenticated');assert(x.backend.value);assert(x.p.authorized(key));
  assert.equal((await x.request('/v1/session/logout',null,'POST')).status,403);
  assert.equal((await x.request('/v1/session/logout')).status,400);
  assert.equal((await x.request('/v1/session/logout?extra=1',key,'POST')).status,400);
  assert.equal((await x.request('/v1/session/logout',key,'POST',{Origin:'https://untrusted.invalid'})).status,400);
  assert.equal(x.qr.status(owner).state,'authenticated');assert(x.p.authorized(key));
 }finally{await x.close();}
});
test('old logout retries after a new device session cannot erase that new session',async()=>{
 const x=await setup();try{
  await x.request('/v1/session/logout',key,'POST');
  // A new process/device is paired explicitly and has its own protected record.
  x.backend.value=credential(digest(fresh));await x.qr.restore();assert.equal(x.qr.status(digest(fresh)).state,'authenticated');
  const out=await x.request('/v1/session/logout',key,'POST');assert.equal(out.body.data.state,'signed_out');assert(x.p.authorized(fresh));assert.equal(x.backend.value.owner,digest(fresh));assert.equal(x.qr.status(digest(fresh)).state,'authenticated');
  assert.equal((await x.request('/v1/session')).status,403);assert.equal((await x.request('/v1/session',fresh)).body.data.state,'authenticated');
 }finally{await x.close();}
});
test('failed secure-store erase never acknowledges success; revoked key can retry cleanup',async()=>{
 const x=await setup();try{
  x.backend.fail=true;const out=await x.request('/v1/session/logout',key,'POST');assert.equal(out.status,500);assert.equal(out.body.data.code,'INTERNAL_ERROR');
  assert.equal(x.qr.connectionState(),'signed_out');assert(!x.p.authorized(key));assert.equal((await x.request('/v1/catalog')).status,403);
  assert(x.backend.value);assert.equal(x.vault.status(),'unavailable');
  x.backend.fail=false;assert.equal((await x.request('/v1/session/logout',key,'POST')).status,200);assert.equal(x.backend.value,null);
 }finally{await x.close();}
});
test('concurrent logout and an older in-flight token write cannot resurrect the account',async()=>{
 const x=await setup();try{
  let release:()=>void=()=>{},entered:()=>void=()=>{};const gate=new Promise<void>(r=>release=r),started=new Promise<void>(r=>entered=r);
  const write=x.backend.write.bind(x.backend);x.backend.write=async r=>{entered();await gate;await write(r);};
  x.clients[0].emit('refreshToken',syntheticToken({iat:55}));await started;
  const first=x.request('/v1/session/logout',key,'POST'),second=x.request('/v1/session/logout',key,'POST');
  const deadline=Date.now()+2000;while(!x.events.some(e=>e.event==='session.logout_started')&&Date.now()<deadline)await new Promise(r=>setTimeout(r,5));assert.equal(x.qr.connectionState(),'signed_out');assert.equal((await x.request('/v1/catalog')).status,403);
  x.clients[0].emit('loggedOn');x.clients[0].emit('refreshToken',syntheticToken({iat:99}));release();
  assert.equal((await first).status,200);assert.equal((await second).status,200);assert.equal(x.backend.value,null);
 }finally{await x.close();}
});
test('logout cancels an unfinished QR; late approval never starts a new transport',async()=>{
 class QR extends EventEmitter {loginTimeout=0;refreshToken=syntheticToken();steamID={getSteamID64:()=>account};async startWithQR(){return {qrChallengeUrl:'https://s.team/q/1/123'};}cancelLoginAttempt(){return true;}}
 const q=new QR();let clients=0;const backend=new Memory();backend.value=null;const vault=new SessionVault(backend,()=>true,()=>{});
 const qr=new SteamQR(()=>{},()=>q,{vault,clientFactory:()=>{clients++;return new FakeClient();}});
 qr.start(owner,'a'.repeat(32));await new Promise(r=>setImmediate(r));await qr.logoutOwner(owner,()=>{});q.emit('authenticated');assert.equal(clients,0);assert.equal(qr.status(owner).state,'signed_out');assert.equal(backend.value,null);qr.close();
});

test('logout cancels queued CM recovery and prevents a late retry after the device is revoked',async t=>{
 t.mock.timers.enable({apis:['setTimeout']});const backend=new Memory();let clients=0;let client:FakeClient;
 const vault=new SessionVault(backend,()=>true,()=>{}),qr=new SteamQR(()=>{},undefined,{vault,clientFactory:()=>{clients++;client=new FakeClient();return client;}});
 await qr.restore();client!.emit('error',{eresult:3});assert.equal(qr.status(owner).state,'reconnecting');
 await qr.logoutOwner(owner,()=>{});t.mock.timers.tick(300000);assert.equal(clients,1);assert.equal(qr.connectionState(),'signed_out');assert.equal(backend.value,null);qr.close();
});
test('a failed revocation never acknowledges logout and blocks old-owner reauthentication until retry',async()=>{
 const x=await setup();try{
  await assert.rejects(x.qr.logoutOwner(owner,()=>{throw Error('synthetic disk failure');}),/INTERNAL_ERROR/);
  assert.equal(x.qr.connectionState(),'signed_out');assert(x.p.authorized(key));assert(x.backend.value);
  assert.throws(()=>x.qr.start(owner,'a'.repeat(32)),/STEAM_UNAVAILABLE/);
  await x.qr.logoutOwner(owner,()=>x.p.revoke(key));assert(!x.p.authorized(key));assert.equal(x.backend.value,null);
 }finally{await x.close();}
});
test('a backend that fails to actually delete is detected by readback, without a success response',async()=>{
 const x=await setup();try{
  x.backend.delete=async()=>{};const out=await x.request('/v1/session/logout',key,'POST');assert.equal(out.status,500);assert.equal(x.qr.connectionState(),'signed_out');assert(!x.p.authorized(key));assert(x.backend.value);
 }finally{await x.close();}
});
