import https from 'node:https';
import {readFileSync,mkdtempSync,rmSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {Pairings} from '../src/pairing.ts';
import {createService} from '../src/server.ts';
import {test} from 'node:test';
import assert from 'node:assert/strict';
import {EventEmitter} from 'node:events';
import {SteamClientSession,createSteamClient,clientRefreshToken,individualSteamID} from '../src/steam_client.ts';
import {SteamQR} from '../src/steam_qr.ts';
import {encode,message,root} from '../src/contract.ts';
import {FakeClient,syntheticToken,account} from './steam_fakes.ts';
const owner='a'.repeat(64),attempt='b'.repeat(32),other='c'.repeat(64);
const flush=async()=>{await new Promise(r=>setImmediate(r));};
class FakeQR extends EventEmitter {
 loginTimeout=0;refreshToken=syntheticToken();steamID={getSteamID64:()=>account};
 async startWithQR(){return {qrChallengeUrl:'https://s.team/q/1/1234567890123456789'};}
 cancelLoginAttempt(){return true;}
}
test('only a non-expired individual SteamClient refresh token may reach logOn',()=>{
 const token=syntheticToken();assert(clientRefreshToken(token,account));assert(individualSteamID(account));
 for(const id of [null,1,'0','18446744073709551615','76561197960265728','9007199254740992']) assert(!individualSteamID(id));
 for(const t of [undefined,'bad',syntheticToken({iss:'web'}),syntheticToken({sub:'76561198000000002'}),
  syntheticToken({aud:['web','derive']}),syntheticToken({aud:['mobile','derive']}),syntheticToken({aud:['client']}),
  syntheticToken({exp:1}),syntheticToken({exp:'4102444800'})]) {
  let factories=0;const states:string[]=[];const s=new SteamClientSession(()=>{},state=>states.push(state),()=>{factories++;return new FakeClient();});
  s.start(t,account);assert.equal(factories,0);assert.deepEqual(states,['failed']);s.close();
 }
});
test('ready is emitted only after loggedOn verifies the expected individual SteamID',()=>{
 const c=new FakeClient(false),states:any[]=[],events:any[]=[];
 const s=new SteamClientSession((event,fields)=>events.push({event,...fields}),(state,id)=>states.push({state,id}),()=>c);
 try {
  s.start(syntheticToken(),account);assert.equal(states.length,0);assert(c.details);assert.equal(c.details!.steamID,account);
  assert.equal(c.details!.machineName,'PS5Steam');assert(c.details!.logonID>0);assert.equal(c.details!.refreshToken,syntheticToken());
  assert(!('password' in c.details!)&&!('anonymous' in c.details!));
  c.emit('loggedOn');assert.equal(states.length,1);assert.equal(states[0].state,'ready');assert.equal(states[0].id,account);c.emit('loggedOn');assert.equal(states.length,1);
  c.emit('error',new Error(syntheticToken()));assert.equal(states[1].state,'session_invalid');assert(c.offCount);
  c.emit('loggedOn');assert.equal(states.length,2);
  const log=JSON.stringify(events);assert(!log.includes(account));assert(!log.includes(syntheticToken()));
 }finally{s.close();}
});
test('mismatched or anonymous loggedOn, a guard fallback and thrown logOn fail closed',()=>{
 for(const mode of ['wrong','anonymous','throw-id','guard','throw-logon']) {
  const c=new FakeClient(false),states:string[]=[];
  if(mode==='wrong') c.steamID={getSteamID64:()=> '76561198000000002'};
  if(mode==='anonymous') c.steamID={getSteamID64:()=> '9007199254740992'};
  if(mode==='throw-id') c.steamID={getSteamID64:()=>{throw new Error('private');}};
  if(mode==='throw-logon') c.logOn=()=>{throw new Error('private');};
  const s=new SteamClientSession(()=>{},state=>states.push(state),()=>c);
  s.start(syntheticToken(),account);
  if(mode==='guard')c.emit('steamGuard','private-domain',()=>{throw new Error('must not prompt');});
  else if(mode!=='throw-logon')c.emit('loggedOn');
  assert.deepEqual(states,['failed']);assert(c.offCount);s.close();
 }
});
test('CM connection is bounded; a late loggedOn after timeout closes without becoming ready',async()=>{
 const c=new FakeClient(false),states:string[]=[];const s=new SteamClientSession(()=>{},state=>states.push(state),()=>c);
 s.start(syntheticToken(),account,10);await new Promise(r=>setTimeout(r,25));assert.deepEqual(states,['failed']);
 c.emit('loggedOn');assert.deepEqual(states,['failed']);assert(c.offCount>=2);s.close();
});
test('QR approval enters connecting without QR; CM identity determines the public session',async()=>{
 const q=new FakeQR(),c=new FakeClient(false),events:any[]=[];
 const qr=new SteamQR((event,fields)=>events.push({event,...fields}),()=>q,{clientFactory:()=>c});
 try {
  qr.start(owner,attempt);await flush();assert.equal(qr.poll(owner,attempt).state,'waiting_for_confirmation');
  q.emit('authenticated');let d=qr.poll(owner,attempt);assert.equal(d.state,'connecting');assert.equal(d.challenge_uri,null);assert.equal(d.steam_id,null);
  encode(message('auth',d,'0'.repeat(32)));assert.equal(qr.status(other).state,'signed_out');
  q.emit('error',{eresult:9});q.emit('timeout');assert.equal(qr.status(owner).state,'connecting');
  q.emit('authenticated');assert.equal(c.details!.steamID,account);
  c.emit('loggedOn');d=qr.status(owner);assert.equal(d.state,'authenticated');assert.equal(d.steam_id,account);assert.equal(d.attempt_id,null);
  encode(message('auth',d,'0'.repeat(32)));assert.equal(qr.status(other).steam_id,null);
  c.emit('error',{eresult:26,message:'private reason'});d=qr.status(owner);assert.equal(d.state,'session_invalid');assert.equal(d.steam_id,null);assert.equal(d.attempt_id,null);encode(message('auth',d,'0'.repeat(32)));
  for(const secret of [account,syntheticToken(),'private reason'])assert(!JSON.stringify(events).includes(secret));
 }finally{qr.close();}
});
test('cancel, replacement, revocation and deadline close connecting CM transports; late events cannot authenticate',async()=>{
 for(const mode of ['cancel','replace','revoke','expire']) {
  let now=0;const qs:FakeQR[]=[],cs:FakeClient[]=[];
  const qr=new SteamQR(()=>{},()=>{const q=new FakeQR();qs.push(q);return q;},{now:()=>now,recovery:{now:()=>now,budgetMs:120000},clientFactory:()=>{const c=new FakeClient(false);cs.push(c);return c;}});
  try {
   qr.start(owner,attempt);await flush();qs[0].emit('authenticated');assert.equal(qr.poll(owner,attempt).state,'connecting');
   if(mode==='cancel')qr.cancel(owner,attempt);
   if(mode==='replace'){qr.start(owner,'d'.repeat(32));await flush();}
   if(mode==='revoke')qr.cancelOwner(owner);
   if(mode==='expire')now=120001;
   cs[0].emit('loggedOn');cs[0].emit('error',new Error('old-private'));assert(cs[0].offCount);
   assert.equal(qr.status(owner).state,{cancel:'cancelled',replace:'waiting_for_confirmation',revoke:'signed_out',expire:'failed'}[mode]);
  }finally{qr.close();}
 }
});
test('production SteamUser has no disk storage, automatic relogin or raw debug listeners',()=>{
 const c=createSteamClient();
 try {
  assert.equal(c.options.dataDirectory,null);assert.equal(c.options.autoRelogin,false);assert.equal(c.options.renewRefreshTokens,true);
  assert.equal(c.options.saveAppTickets,false);assert.equal(c.options.changelistUpdateInterval,0);assert.equal(c.options.enablePicsCache,true);
  assert.equal(c.listenerCount('debug'),0);assert.equal((c as unknown as EventEmitter).listenerCount('debug-verbose'),0);
  assert.equal((c as any).storage,undefined);const s=(c as any)._getLoginSession();
  assert.equal(s.listenerCount('debug'),0);assert.equal(s.listenerCount('debug-handler'),0);
 }finally{c.logOff();}
});

test('protected HTTPS exposes only the owner CM session and revocation closes it',async()=>{
 const dir=mkdtempSync(join(tmpdir(),'ps5steam-cm-')),token='ab'.repeat(32),otherToken='cd'.repeat(32),id='0'.repeat(32);
 const p=new Pairings(dir);p.approve(p.start(token).code!);p.approve(p.start(otherToken).code!);
 const q=new FakeQR(),c=new FakeClient(false),qr=new SteamQR(()=>{},()=>q,{clientFactory:()=>c});
 const server=createService({host:'127.0.0.1',port:0,cert:readFileSync(new URL('.local/service/server.pem',root)),key:readFileSync(new URL('.local/service/server.key',root)),pairings:p,allowed:['127.0.0.1'],event:()=>{},qr});
 try {
  await new Promise<void>(r=>server.listen(0,'127.0.0.1',r));const port=(server.address() as {port:number}).port;
  const request=(path:string,key:string|null=token,method='GET')=>new Promise<{status:number,data:any}>((yes,no)=>{
   const req=https.request({hostname:'127.0.0.1',port,path:path+'?request_id='+id+(path.includes('/auth')?'&attempt_id='+attempt:''),method,ca:readFileSync(new URL('config/server-ca.pem',root)),headers:key?{Authorization:'Bearer '+key}:{}},res=>{
    let b='';res.setEncoding('utf8');res.on('data',x=>b+=x);res.on('end',()=>yes({status:res.statusCode!,data:JSON.parse(b).data}));
   });req.on('error',no);req.end();
  });
  assert.equal((await request('/v1/session/cancel',null,'POST')).status,403);
  assert.equal((await request('/v1/session/cancel',otherToken,'POST')).data.state,'signed_out');
  assert.equal((await request('/v1/session/retry',null,'POST')).status,403);
  assert.equal((await request('/v1/session/retry',otherToken,'POST')).data.state,'signed_out');
  assert.equal((await request('/v1/auth/qr',null,'POST')).status,403);
  assert.equal((await request('/v1/auth/qr',token,'POST')).data.state,'connecting');await flush();q.emit('authenticated');
  assert.equal((await request('/v1/session')).data.state,'connecting');assert.equal((await request('/v1/session',otherToken)).data.state,'signed_out');
  assert.equal((await request('/v1/auth',otherToken)).data.code,'STALE_ATTEMPT');
  c.emit('loggedOn');const ready=await request('/v1/session');assert.equal(ready.data.state,'authenticated');assert.equal(ready.data.steam_id,account);
  assert(!JSON.stringify(ready).includes(syntheticToken()));assert.equal((await request('/v1/session',otherToken)).data.steam_id,null);
  assert.equal((await request('/v1/catalog',null)).status,403);
  assert.equal((await request('/v1/catalog',otherToken)).status,401);
  assert.equal((await request('/v1/catalog')).status,503);
  assert.equal((await request('/v1/licenses',null)).status,403);
  assert.equal((await request('/v1/licenses',otherToken)).status,401);
  assert.equal((await request('/v1/licenses')).status,503);c.emit('ownershipCached');
  const catalog=await request('/v1/catalog');assert.equal(catalog.status,200);assert.equal(catalog.data.total_count,0);assert.deepEqual(catalog.data.counts,[0,0,0,0,0,0]);
  assert.equal((await request('/v1/playtime',null,'POST')).status,403);
  assert.equal((await request('/v1/playtime',otherToken,'POST')).status,401);
  assert.equal((await request('/v1/playtime',token,'POST')).status,503);await flush();
  const times=await request('/v1/playtime');assert.equal(times.status,200);assert.deepEqual(times.data.playtime_counts,[0,0,0]);assert.equal(times.data.playtime_status,'ready');
  const licenses=await request('/v1/licenses');assert.equal(licenses.status,200);assert.deepEqual(licenses.data.appids,[]);
  // Revoke endpoint intentionally returns its own plain-text bootstrap envelope.
  await new Promise<void>((yes,no)=>{const req=https.request({hostname:'127.0.0.1',port,path:'/v1/pairings/revoke?request_id='+id,method:'POST',ca:readFileSync(new URL('config/server-ca.pem',root)),headers:{Authorization:'Bearer '+token}},res=>{res.resume();res.on('end',()=>{assert.equal(res.statusCode,200);yes();});});req.on('error',no);req.end();});
  assert(c.offCount);assert.equal((await request('/v1/session')).status,403);assert.equal((await request('/v1/session',otherToken)).data.state,'signed_out');
 }finally{qr.close();server.closeAllConnections();await new Promise<void>(r=>server.close(()=>r()));rmSync(dir,{recursive:true,force:true});}
});
