import {test} from 'node:test';
import assert from 'node:assert/strict';
import {EventEmitter} from 'node:events';
import {randomBytes} from 'node:crypto';
import {fileURLToPath} from 'node:url';
import {SessionVault,KeychainBackend,VaultError,validCredential} from '../src/session_vault.ts';
import type {Credential,VaultBackend} from '../src/session_vault.ts';
import {SteamClientSession} from '../src/steam_client.ts';
import {SteamQR} from '../src/steam_qr.ts';
import {encode,message} from '../src/contract.ts';
import {safeEvent} from '../src/safe_events.ts';
import {account,syntheticToken,FakeClient} from './steam_fakes.ts';
const owner='a'.repeat(64),other='c'.repeat(64);
const record=(token=syntheticToken()):Credential=>({version:1,owner,steam_id:account,refresh_token:token});
const flush=async()=>{await new Promise(r=>setImmediate(r));};
class MemoryBackend implements VaultBackend {
 value:unknown=null;fail=false;writes=0;deletes=0;
 async read(){if(this.fail)throw new VaultError(-25308);return this.value;}
 async write(r:Credential){if(this.fail)throw new VaultError(-25308);this.writes++;this.value={...r};}
 async delete(){if(this.fail)throw new VaultError(-25308);this.deletes++;this.value=null;}
}
test('vault rejects expired/malformed credentials, wrong owners, extra fields and unknown versions',async()=>{
 for(const r of [{...record(),version:2},{...record(),owner:'bad'},{...record(),password:'secret'},record(syntheticToken({exp:1})),record(syntheticToken({sub:'76561198000000002'})),{...record(),owner:other}]) {
  const backend=new MemoryBackend();backend.value=r;const v=new SessionVault(backend,h=>h===owner,()=>{});
  assert.equal(await v.load(),null);assert.equal(backend.value,null);assert.equal(v.status(),'empty');
 }
 assert(validCredential(record()));
});
test('vault persists rotation and a fresh instance reads only the latest credential',async()=>{
 const b=new MemoryBackend(),events:any[]=[],event=(name:string,fields:any)=>events.push({name,...fields});
 const v=new SessionVault(b,()=>true,event),epoch=v.begin();
 v.remember(epoch,record());await v.flush();assert.equal(v.status(),'saved');
 const rotated=syntheticToken({iat:123});v.remember(epoch,record(rotated));await v.flush();
 const next=new SessionVault(b,()=>true,event),loaded=await next.load();assert.equal(loaded?.record.refresh_token,rotated);
 assert(events.some(x=>x.name==='session.rotated'));assert(!JSON.stringify(events).includes(rotated));assert(!JSON.stringify(events).includes(account));
});
test('an in-flight old write cannot survive revocation; stale callbacks cannot resurrect it',async()=>{
 const b=new MemoryBackend();let release:()=>void=()=>{},entered:()=>void=()=>{};
 const started=new Promise<void>(r=>entered=r),gate=new Promise<void>(r=>release=r);
 const write=b.write.bind(b);b.write=async r=>{entered();await gate;await write(r);};
 const v=new SessionVault(b,()=>true,()=>{}),epoch=v.begin();v.remember(epoch,record());await started;
 v.forget();v.remember(epoch,record(syntheticToken({iat:999})));release();await v.flush();assert.equal(b.value,null);assert.equal(v.status(),'empty');
});
test('overlapping rotations are coalesced to the newest token, including replacement epochs',async()=>{
 const b=new MemoryBackend();let release:()=>void=()=>{},entered:()=>void=()=>{};
 const started=new Promise<void>(r=>entered=r),gate=new Promise<void>(r=>release=r),write=b.write.bind(b);
 b.write=async r=>{entered();await gate;await write(r);};
 const v=new SessionVault(b,()=>true,()=>{}),epoch=v.begin();v.remember(epoch,record());await started;
 for(let i=1;i<=100;i++)v.remember(epoch,record(syntheticToken({iat:i})));
 const newer=v.begin();v.remember(epoch,record());const last=record(syntheticToken({iat:200}));v.remember(newer,last);
 release();await v.flush();assert.deepEqual(b.value,last);assert.equal(b.writes,2);
});
test('locked or denied Keychain is reported without a plaintext fallback or raw error data',async()=>{
 const b=new MemoryBackend();b.fail=true;const events:any[]=[];
 const v=new SessionVault(b,()=>true,(name,fields)=>events.push({name,...fields}));
 assert.equal(await v.load(),null);assert.equal(v.status(),'unavailable');
 const epoch=v.begin();v.remember(epoch,record());await v.flush();assert.equal(v.status(),'unavailable');assert.equal(b.value,null);
 assert.deepEqual(events.at(-1),{name:'session.store_unavailable',status:-25308});
});
test('CM persists only after identity confirmation, with rotations both before and after loggedOn',()=>{
 const c=new FakeClient(false),saved:string[]=[],s=new SteamClientSession(()=>{},()=>{},()=>c,{ready:(token,id)=>{assert.equal(id,account);saved.push(token);},invalid:()=>assert.fail('unexpected invalidation')});
 s.start(syntheticToken(),account);const before=syntheticToken({iat:1}),after=syntheticToken({iat:2});
 c.emit('refreshToken',before);assert.deepEqual(saved,[]);c.emit('loggedOn');assert.deepEqual(saved,[before]);
 c.emit('refreshToken',after);assert.deepEqual(saved,[before,after]);s.close();c.emit('refreshToken',syntheticToken({iat:3}));c.emit('error',{eresult:5});c.emit('steamGuard');assert.equal(saved.length,2);
});
test('wrong identity, invalid rotation and auth rejection invalidate storage; a network error preserves it',()=>{
 for(const mode of ['identity','rotation','auth','network']) {
  const c=new FakeClient(false);let invalid=0,saves=0;
  const s=new SteamClientSession(()=>{},()=>{},()=>c,{ready:()=>saves++,invalid:()=>invalid++});s.start(syntheticToken(),account);
  if(mode==='identity'){c.steamID={getSteamID64:()=> '76561198000000002'};c.emit('loggedOn');assert.equal(saves,0);}
  else {c.emit('loggedOn');if(mode==='rotation')c.emit('refreshToken',syntheticToken({sub:'76561198000000002'}));else c.emit('error',{eresult:mode==='auth'?5:2,message:syntheticToken()});}
  assert.equal(invalid,mode==='network'?0:1);s.close();
 }
});
test('restart restores the paired owner without QR, authenticates CM and keeps the saved token on close',async()=>{
 const b=new MemoryBackend();b.value=record();const c=new FakeClient(false),events:any[]=[];
 const v=new SessionVault(b,h=>h===owner,(e,f)=>events.push({e,...f}));let qrCalls=0;
 const qr=new SteamQR((e,f)=>events.push({e,...f}),()=>{qrCalls++;throw Error('must not request QR');},{vault:v,clientFactory:()=>c});
 await qr.restore();const waiting=qr.status(owner);assert.equal(waiting.state,'connecting');assert.equal(waiting.challenge_uri,null);assert.equal(waiting.steam_id,null);
 encode(message('auth',waiting,'0'.repeat(32)));assert(!JSON.stringify(waiting).includes(syntheticToken()));
 assert.equal(qr.status(other).state,'signed_out');assert.throws(()=>qr.catalogPage(owner,32,null),/STEAM_UNAVAILABLE/);assert.throws(()=>qr.catalogPage(other,32,null),/AUTH_REQUIRED/);
 c.emit('loggedOn');assert.equal(qr.status(owner).state,'authenticated');assert.equal(qr.status(owner).steam_id,account);
 encode(message('auth',qr.status(owner),'0'.repeat(32)));assert(!JSON.stringify(qr.status(owner)).includes(syntheticToken()));
 assert.equal(qr.status(other).steam_id,null);assert.equal(qrCalls,0);qr.close();await v.flush();assert(validCredential(b.value));
 const next=new SteamQR(()=>{},undefined,{vault:new SessionVault(b,()=>true,()=>{}),clientFactory:()=>new FakeClient()});await next.restore();assert.equal(next.status(owner).state,'authenticated');next.cancelOwner(owner);await v.flush();
 // cancelOwner uses the *next* vault: allow its queued delete to run.
 await flush();assert.equal(b.value,null);next.close();
 assert(!JSON.stringify(events).includes(syntheticToken()));assert(!JSON.stringify(events).includes(account));
});
test('new QR retires a restored credential and ignores late old-client rotation',async()=>{
 const b=new MemoryBackend();b.value=record();const c=new FakeClient(),v=new SessionVault(b,()=>true,()=>{});
 class QR extends EventEmitter {loginTimeout=0;async startWithQR(){return {qrChallengeUrl:'https://s.team/q/1/123'};}cancelLoginAttempt(){return true;}}
 const qr=new SteamQR(()=>{},()=>new QR(),{vault:v,clientFactory:()=>c});await qr.restore();await v.flush();
 qr.start(owner,'b'.repeat(32));c.emit('refreshToken',syntheticToken({iat:1}));await v.flush();assert.equal(b.value,null);qr.close();
});
test('central log boundary drops arbitrary credential fields, error strings, IDs and unknown events',()=>{
 const secrets={refreshToken:syntheticToken(),steam_id:account,owner,challenge_uri:'https://s.team/q/1/123',error:'private'};
 assert.equal(safeEvent(syntheticToken(),{}),null);
 assert.deepEqual(safeEvent('steam.client_ready',{identity_match:1,...secrets}),{event:'steam.client_ready',fields:{identity_match:1}});
 assert.deepEqual(safeEvent('steam.playtime_error',{stage:1,result:syntheticToken(),...secrets}),{event:'steam.playtime_error',fields:{stage:1}});
 assert.deepEqual(safeEvent('service.ready',{host:syntheticToken(),kind:account,port:8443}),{event:'service.ready',fields:{port:8443}});
});
test('real macOS Keychain roundtrip, rotation, separate helper processes and deletion', {skip:process.platform!=='darwin'},async()=>{
 const base=fileURLToPath(new URL('../../',import.meta.url));await KeychainBackend.prepare(base);
 const scope=randomBytes(32).toString('hex'),path=base+'.toolchain/session-vault/ps5steam-keychain';
 const b=new KeychainBackend(path,scope);try {
  assert.equal(await b.read(),null);await b.write(record());assert.deepEqual(await b.read(),record());
  const rotated=record(syntheticToken({iat:777}));await b.write(rotated);
  assert.deepEqual(await new KeychainBackend(path,scope).read(),rotated);
  await b.delete();assert.equal(await b.read(),null);await b.delete();
 }finally{await b.delete();}
});
