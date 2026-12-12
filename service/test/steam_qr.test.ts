import {test} from 'node:test';
import assert from 'node:assert/strict';
import {EventEmitter} from 'node:events';
import {SteamQR,isSteamQR,createSteamQRSession} from '../src/steam_qr.ts';
import type {QRSession} from '../src/steam_qr.ts';
import {FakeClient,syntheticToken} from './steam_fakes.ts';
import {encode,message} from '../src/contract.ts';
const uri='https://s.team/q/1/1234567890123456789',owner='a'.repeat(64),id='b'.repeat(32);
class Fake extends EventEmitter implements QRSession {
 loginTimeout=0;cancelled=false;steamID={getSteamID64:()=> '76561198000000001'};
 // Test sentinels must remain private to the adapter/session object.
 refreshToken=syntheticToken();accessToken='synthetic-access-private';
 async startWithQR(){return {qrChallengeUrl:uri};}
 cancelLoginAttempt(){this.cancelled=true;return true;}
}
class TestQR extends SteamQR {
 constructor(event:ConstructorParameters<typeof SteamQR>[0],factory:ConstructorParameters<typeof SteamQR>[1],options:ConstructorParameters<typeof SteamQR>[2]={}) {
  super(event,factory,{clientFactory:()=>new FakeClient(),...options});
 }
}
const flush=async()=>{await new Promise(r=>setImmediate(r));};
test('SteamClient QR state produces bounded DTO without private token material',async()=>{
 const sessions:Fake[]=[];const events:any[]=[];
 const qr=new TestQR((e,f)=>events.push({event:e,...f}),()=>{const s=new Fake();sessions.push(s);return s;});
 try {
  const first=qr.start(owner,id);assert.equal(first.state,'connecting');assert.equal(sessions[0].loginTimeout,120000);
  await flush();const waiting=qr.poll(owner,id);assert.equal(waiting.state,'waiting_for_confirmation');assert.equal(waiting.challenge_uri,uri);assert.equal(waiting.poll_after_ms,1000);assert(waiting.expires_at*1000<=Date.now()+120000);
  assert.equal(qr.start(owner,id).attempt_id,id);assert.equal(sessions.length,1);
  assert.throws(()=>qr.poll('c'.repeat(64),id),/STALE_ATTEMPT/);
  assert.throws(()=>qr.start('c'.repeat(64),'d'.repeat(32)),/STALE_ATTEMPT/);
  assert.throws(()=>qr.poll(owner,'d'.repeat(32)),/STALE_ATTEMPT/);
  sessions[0].emit('remoteInteraction');assert(events.some(e=>e.event==='steam.qr_scanned'));
  const wire=encode(message('auth',waiting,'0'.repeat(32))).toString();assert(!wire.includes('synthetic-refresh'));assert(!wire.includes('synthetic-access'));
  sessions[0].emit('authenticated');const done=qr.poll(owner,id);assert.equal(done.state,'authenticated');assert.equal(done.steam_id,'76561198000000001');assert.equal(done.challenge_uri,null);encode(message('auth',done,'0'.repeat(32)));
  const log=JSON.stringify(events);for(const secret of [uri,id,owner,'76561198000000001','synthetic-refresh-private']) assert(!log.includes(secret));
 } finally {qr.close();}
});
test('cancel, timeout, denial and stale callbacks remove the QR and cannot authenticate a later attempt',async()=>{
 const sessions:Fake[]=[];const qr=new TestQR(()=>{},()=>{const s=new Fake();sessions.push(s);return s;});
 try {
  qr.start(owner,id);await flush();assert.equal(qr.cancel(owner,id).state,'cancelled');assert(sessions[0].cancelled);
  sessions[0].emit('authenticated');assert.equal(qr.poll(owner,id).state,'cancelled');
  qr.start(owner,'c'.repeat(32));await flush();sessions[0].emit('error',{eresult:9});assert.equal(qr.poll(owner,'c'.repeat(32)).state,'waiting_for_confirmation');
  sessions[1].emit('timeout');assert.equal(qr.poll(owner,'c'.repeat(32)).state,'expired');
  qr.start(owner,'d'.repeat(32));await flush();sessions[2].emit('error',{eresult:9});assert.equal(qr.poll(owner,'d'.repeat(32)).state,'denied');
  assert.throws(()=>qr.start(owner,'e'.repeat(32)),/RATE_LIMITED/);
 } finally {qr.close();}
});
test('unsafe challenge URLs and failed begin never produce a displayable QR',async()=>{
 for(const challenge of ['https://evil.invalid/q/1/1','http://s.team/q/1/1','https://s.team@evil.invalid/q/1/1','https://s.team/q/1/0',uri+'?x=secret',uri+'\n']) {
  assert.equal(isSteamQR(challenge),false);
  const s=new Fake();s.startWithQR=async()=>({qrChallengeUrl:challenge});const qr=new TestQR(()=>{},()=>s);
  try {qr.start(owner,id);await flush();assert.equal(qr.poll(owner,id).state,'failed');assert.equal(qr.poll(owner,id).challenge_uri,null);}finally{qr.close();}
 }
 const s=new Fake();s.startWithQR=async()=>{throw new Error('private upstream error');};const qr=new TestQR(()=>{},()=>s);
 try{qr.start(owner,id);await flush();assert.equal(qr.poll(owner,id).state,'failed');}finally{qr.close();}
});

test('production session disables upstream raw authentication debug listeners',()=>{
 const session=createSteamQRSession();try{assert.equal(session.listenerCount('debug'),0);assert.equal(session.listenerCount('debug-handler'),0);}finally{session.cancelLoginAttempt();}
});

test('monotonic deadline wins over delayed begin, timer and authenticated callbacks',async()=>{
 let now=0;const s=new Fake();let resolve!:(v:{qrChallengeUrl:string})=>void;
 s.startWithQR=()=>new Promise(r=>resolve=r);
 const qr=new TestQR(()=>{},()=>s,{now:()=>now,wall:()=>1700000000000});
 try {qr.start(owner,id);await flush();now=120000;resolve({qrChallengeUrl:uri});s.emit('authenticated');await flush();
  assert.equal(qr.poll(owner,id).state,'expired');assert.equal(qr.poll(owner,id).challenge_uri,null);assert(s.cancelled);
 }finally{qr.close();}
});
test('cancel-before-start, replaced IDs and late callbacks never resurrect an attempt',async()=>{
 let now=0;const sessions:Fake[]=[];const qr=new TestQR(()=>{},()=>{const s=new Fake();sessions.push(s);return s;},{now:()=>now});
 try {
  assert.equal(qr.cancel(owner,id).state,'cancelled');assert.throws(()=>qr.start(owner,id),/STALE_ATTEMPT/);
  qr.start(owner,'c'.repeat(32));await flush();qr.start(owner,'d'.repeat(32));await flush();
  assert.throws(()=>qr.start(owner,'c'.repeat(32)),/STALE_ATTEMPT/);
  sessions[0].emit('authenticated');sessions[0].emit('error',{eresult:9});sessions[0].emit('timeout');
  assert.equal(qr.poll(owner,'d'.repeat(32)).state,'waiting_for_confirmation');
  assert.equal(qr.cancel(owner,'c'.repeat(32)).state,'cancelled');
  sessions[1].emit('authenticated');assert.equal(qr.cancel(owner,'d'.repeat(32)).state,'authenticated');
  // First terminal outcome is immutable and its identity is captured once.
  sessions[1].steamID.getSteamID64=()=>{throw new Error('getter must not run again');};
  assert.equal(qr.poll(owner,'d'.repeat(32)).steam_id,'76561198000000001');
  now=60001;qr.start(owner,'e'.repeat(32));await flush();assert.equal(qr.poll(owner,'e'.repeat(32)).state,'waiting_for_confirmation');
 }finally{qr.close();}
});
test('factory failure retires the old session and history capacity fails closed',async()=>{
 let count=0,now=0;const s=new Fake();const qr=new TestQR(()=>{},()=>{if(count++)throw new Error('private');return s;},{now:()=>now,historyLimit:2});
 try {qr.start(owner,id);await flush();s.emit('authenticated');qr.start(owner,'c'.repeat(32));assert(s.cancelled);
  assert.equal(qr.poll(owner,'c'.repeat(32)).state,'failed');now=60001;
  assert.throws(()=>qr.start(owner,'d'.repeat(32)),/LIMIT_EXCEEDED/);
  assert.equal(qr.poll(owner,'c'.repeat(32)).state,'failed');
 }finally{qr.close();}
});
test('rate limit returns actual cooldown without cancelling the current attempt',async()=>{
 let now=0;const qr=new TestQR(()=>{},()=>new Fake(),{now:()=>now});
 try {qr.start(owner,id);qr.start(owner,'c'.repeat(32));qr.start(owner,'d'.repeat(32));now=10000;
  assert.throws(()=>qr.start(owner,'e'.repeat(32)),(e:any)=>e.message==='RATE_LIMITED'&&e.retryAfterMs===50000);
  await flush();assert.equal(qr.poll(owner,'d'.repeat(32)).state,'waiting_for_confirmation');
  now=60000;assert.equal(qr.start(owner,'e'.repeat(32)).state,'connecting');
 }finally{qr.close();}
});

test('late begin is expired without a poll, and cancellation closes a late transport again',async()=>{
 for(const cancel of [false,true]) {
  let now=0,cancels=0;const s=new Fake();let resolve!:(v:{qrChallengeUrl:string})=>void;
  s.startWithQR=()=>new Promise(r=>resolve=r);s.cancelLoginAttempt=()=>{++cancels;return true;};
  const qr=new TestQR(()=>{},()=>s,{now:()=>now});
  try {qr.start(owner,id);await flush();if(cancel)qr.cancel(owner,id);else now=120001;
   resolve({qrChallengeUrl:uri});await flush();assert.equal(qr.poll(owner,id).state,cancel?'cancelled':'expired');
   assert(cancels>=1);s.emit('authenticated');assert.equal(qr.poll(owner,id).state,cancel?'cancelled':'expired');
  }finally{qr.close();}
 }
});
test('unknown-attempt cancel tombstones are capped per owner and cannot exhaust login history',()=>{
 const qr=new TestQR(()=>{},()=>new Fake());
 for(let i=0;i<64;++i)assert.equal(qr.cancel(owner,i.toString(16).padStart(32,'0')).state,'cancelled');
 assert.throws(()=>qr.cancel(owner,'f'.repeat(32)),/LIMIT_EXCEEDED/);
 assert.equal(qr.start(owner,id).state,'connecting');
});
