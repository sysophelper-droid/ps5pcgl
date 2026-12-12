import {test} from 'node:test';
import assert from 'node:assert/strict';
import {EventEmitter} from 'node:events';
import {SteamConnection} from '../src/steam_connection.ts';
import {SteamQR} from '../src/steam_qr.ts';
import {clientFailure,createSteamClient} from '../src/steam_client.ts';
import {SessionVault} from '../src/session_vault.ts';
import {FakeClient,syntheticToken,account} from './steam_fakes.ts';
import {encode,message} from '../src/contract.ts';
const owner='a'.repeat(64),other='c'.repeat(64),id='b'.repeat(32);
const turn=async()=>new Promise(r=>setImmediate(r));
function setup(t:any,extra:any={}) {
 t.mock.timers.enable({apis:['setTimeout']});let now=0;const clients:FakeClient[]=[],states:string[]=[],events:any[]=[],saved:string[]=[];let invalid=0;
 const options={now:()=>now,random:()=>0.5,delays:[50,100,200],attemptMs:300,budgetMs:2000,stableMs:600,rateMs:600,...extra};
 const factory=()=>{const c=new FakeClient(false);clients.push(c);return c;};
 const s=new SteamConnection((e,f)=>events.push({event:e,...f}),state=>states.push(state),factory,{ready:token=>saved.push(token),invalid:()=>invalid++},options);
 const tick=(ms:number)=>{now+=ms;t.mock.timers.tick(ms);};
 return {s,clients,states,events,saved,tick,options,factory,get invalid(){return invalid;}};
}
test('CM failure classification separates revocation, Steam throttles, network errors and fatal failures',()=>{
 for(const r of [5,6,15,26,27,34,63,65,77,85,121,126])assert.equal(clientFailure(r),'invalid');
 for(const r of [25,84,87])assert.equal(clientFailure(r),'rate_limited');
 for(const r of [0,2,3,10,16,20,35,36,37,38,48,55])assert.equal(clientFailure(r),'transient');
 assert.equal(clientFailure(undefined,true),'transient');assert.equal(clientFailure(7),'fatal');assert.equal(clientFailure('5'),'fatal');
});
test('transient disconnect clears access until a new matching loggedOn, with no QR',t=>{
 const x=setup(t);x.s.start(syntheticToken(),account);x.clients[0].emit('loggedOn');x.clients[0].emit('error',{eresult:3});
 assert.deepEqual(x.states,['ready','reconnecting']);assert.throws(()=>x.s.catalogPage(32,null),/AUTH_REQUIRED/);
 x.tick(49);assert.equal(x.clients.length,1);x.tick(1);assert.equal(x.clients.length,2);
 x.clients[0].emit('loggedOn');x.clients[0].emit('refreshToken',syntheticToken({iat:99}));assert.equal(x.saved.length,1);
 x.clients[1].emit('loggedOn');assert.deepEqual(x.states,['ready','reconnecting','ready']);assert.equal(x.invalid,0);x.s.close();
});
test('persistent outage uses exactly initial plus three attempts, then stops despite polling/time',t=>{
 const x=setup(t);x.s.start(syntheticToken(),account);
 for(const delay of [50,100,200]) {x.clients.at(-1)!.emit('error',{eresult:3});x.tick(delay);}
 x.clients.at(-1)!.emit('error',{eresult:3});assert.equal(x.clients.length,4);assert.equal(x.states.at(-1),'failed');
 x.tick(10000);assert.equal(x.clients.length,4);assert.equal(x.invalid,0);
 assert.deepEqual(x.events.filter(e=>e.event==='steam.recovery_wait').map(e=>e.delay_ms),[50,100,200]);x.s.close();
});
test('manual retry starts a fresh bounded episode and close cancels pending work silently',t=>{
 const x=setup(t,{delays:[50]});x.s.start(syntheticToken(),account);x.clients[0].emit('error',{eresult:3});x.tick(50);x.clients[1].emit('error',{eresult:3});assert.equal(x.states.at(-1),'failed');
 x.s.retry();assert.equal(x.clients.length,3);x.clients[2].emit('loggedOn');x.clients[2].emit('error',{eresult:3});
 const count=x.states.length;x.s.close();x.tick(1000);assert.equal(x.clients.length,3);assert.equal(x.states.length,count);
});
test('Steam throttle enforces a minimum cooldown; neither repeated retry nor state polling resets it',t=>{
 const x=setup(t);x.s.start(syntheticToken(),account);x.clients[0].emit('error',{eresult:84});
 assert.equal(x.s.retryAfterMs(),600);for(let i=0;i<10;i++){x.s.retry();x.s.pollMs();}x.tick(599);assert.equal(x.clients.length,1);
 x.tick(1);assert.equal(x.clients.length,2);x.clients[1].emit('loggedOn');x.s.close();
});
test('jitter never shortens the throttle floor; total episode deadline can stop before the next retry',t=>{
 const x=setup(t,{random:()=>0,budgetMs:500,rateMs:600});x.s.start(syntheticToken(),account);x.clients[0].emit('error',{eresult:87});assert.equal(x.states.at(-1),'failed');x.s.retry();assert.equal(x.clients.length,1);x.tick(5000);assert.equal(x.clients.length,1);x.s.close();
});
test('invalid, revoked or mismatched tokens stop once and cannot be retried',t=>{
 const x=setup(t);x.s.start(syntheticToken(),account);x.clients[0].emit('loggedOn');x.clients[0].emit('error',{eresult:26});
 assert.equal(x.states.at(-1),'session_invalid');assert.equal(x.invalid,1);x.s.retry();x.tick(10000);assert.equal(x.clients.length,1);x.s.close();
});
test('an expired candidate never reaches any CM factory',t=>{
 const x=setup(t);x.s.start(syntheticToken({exp:1}),account);assert.equal(x.clients.length,0);assert.equal(x.states.at(-1),'session_invalid');assert.equal(x.invalid,1);x.s.close();
});
test('bounded individual connect timeout also participates in the attempt limit',t=>{
 const x=setup(t,{delays:[50],attemptMs:100});x.s.start(syntheticToken(),account);x.tick(100);assert.equal(x.states.at(-1),'reconnecting');x.tick(50);x.tick(100);assert.equal(x.states.at(-1),'failed');x.tick(1000);assert.equal(x.clients.length,2);x.s.close();
});
test('flapping ready connections do not reset retries until the stable interval',t=>{
 const x=setup(t,{delays:[50],stableMs:600});x.s.start(syntheticToken(),account);x.clients[0].emit('loggedOn');x.tick(200);x.clients[0].emit('error',{eresult:3});x.tick(50);x.clients[1].emit('loggedOn');x.tick(200);x.clients[1].emit('error',{eresult:3});assert.equal(x.states.at(-1),'failed');assert.equal(x.clients.length,2);x.s.close();
});
test('a stable session earns a new episode, using the newest rotated token',t=>{
 const x=setup(t,{delays:[50]});x.s.start(syntheticToken(),account);x.clients[0].emit('loggedOn');x.clients[0].emit('error',{eresult:3});x.tick(50);x.clients[1].emit('loggedOn');
 const token=syntheticToken({iat:77});x.clients[1].emit('refreshToken',token);x.tick(600);x.clients[1].emit('error',{eresult:3});x.tick(50);assert.equal(x.clients.length,3);assert.equal(x.clients[2].details!.refreshToken,token);x.s.close();
});
class QR extends EventEmitter {loginTimeout=0;refreshToken=syntheticToken();steamID={getSteamID64:()=>account};async startWithQR(){return {qrChallengeUrl:'https://s.team/q/1/123'};}cancelLoginAttempt(){return true;}}
test('reconnecting DTO has only known identity and poll hint, is owner isolated and never authorizes catalog',async t=>{
 const x=setup(t),q=new QR(),qr=new SteamQR(()=>{},()=>q,{clientFactory:x.factory,recovery:x.options});
 qr.start(owner,id);await turn();q.emit('authenticated');x.clients[0].emit('loggedOn');x.clients[0].emit('error',{eresult:3});
 const d=qr.status(owner);assert.equal(d.state,'reconnecting');assert.equal(d.attempt_id,null);assert.equal(d.challenge_uri,null);assert.equal(d.steam_id,account);encode(message('auth',d,'0'.repeat(32)));
 assert.equal(qr.status(other).state,'signed_out');assert.throws(()=>qr.catalogPage(owner,32,null),/STEAM_UNAVAILABLE/);assert(!JSON.stringify(d).includes(syntheticToken()));
 x.tick(50);x.clients[1].emit('loggedOn');assert.equal(qr.status(owner).state,'authenticated');qr.close();x.s.close();
});
test('library transport loss is retryable for its owner, while invalid or foreign sessions require login',async t=>{
 const x=setup(t),q=new QR(),qr=new SteamQR(()=>{},()=>q,{clientFactory:x.factory,recovery:x.options});
 qr.start(owner,id);await turn();q.emit('authenticated');x.clients[0].emit('loggedOn');x.clients[0].emit('error',{eresult:3});
 for(const read of [(o:string)=>qr.licensesPage(o,32,null),(o:string)=>qr.catalogPage(o,32,null),(o:string)=>qr.playtimePage(o,32,null,true)]){
  assert.throws(()=>read(owner),(e:any)=>e.message==='STEAM_UNAVAILABLE'&&e.retryAfterMs>=1000&&e.retryAfterMs<=30000);
  assert.throws(()=>read(other),/AUTH_REQUIRED/);
 }
 x.tick(50);x.clients[1].emit('loggedOn');assert.equal(qr.status(owner).state,'authenticated');
 x.clients[1].emit('error',{eresult:26});assert.throws(()=>qr.playtimePage(owner,32,null),/AUTH_REQUIRED/);
 qr.close();x.s.close();
});
test('exhausted transport needs no new QR: GET stays bounded and explicit library refresh resumes its saved session',async t=>{
 const x=setup(t,{delays:[50]}),q=new QR(),qr=new SteamQR(()=>{},()=>q,{clientFactory:x.factory,recovery:x.options});
 qr.start(owner,id);await turn();q.emit('authenticated');x.clients[0].emit('loggedOn');
 x.clients[0].emit('error',{eresult:3});x.tick(50);x.clients[1].emit('error',{eresult:3});
 assert.equal(qr.status(owner).state,'failed');
 for(let i=0;i<5;i++)assert.throws(()=>qr.playtimePage(owner,32,null),/STEAM_UNAVAILABLE/);
 assert.equal(x.clients.length,2);assert.throws(()=>qr.playtimePage(other,32,null,true),/AUTH_REQUIRED/);assert.equal(x.clients.length,2);
 assert.throws(()=>qr.playtimePage(owner,32,null,true),/STEAM_UNAVAILABLE/);assert.equal(x.clients.length,3);
 assert.throws(()=>qr.playtimePage(owner,32,null),/STEAM_UNAVAILABLE/);assert.equal(x.clients.length,3);
 x.clients[2].emit('loggedOn');assert.equal(qr.status(owner).state,'authenticated');assert.equal(x.clients[2].details!.steamID,account);
 x.clients[2].emit('error',{eresult:26});assert.equal(qr.status(owner).state,'session_invalid');assert.throws(()=>qr.playtimePage(owner,32,null,true),/AUTH_REQUIRED/);assert.equal(x.clients.length,3);
 qr.close();x.s.close();
});
test('starting QR cannot bypass a Steam throttle; revoke during backoff cancels all late work',async t=>{
 const x=setup(t),q=new QR(),qr=new SteamQR(()=>{},()=>q,{clientFactory:x.factory,recovery:x.options});qr.start(owner,id);await turn();q.emit('authenticated');x.clients[0].emit('loggedOn');x.clients[0].emit('error',{eresult:84});
 assert.throws(()=>qr.start(owner,'d'.repeat(32)),/RATE_LIMITED/);qr.cancel(owner,id);assert.throws(()=>qr.start(owner,'d'.repeat(32)),/RATE_LIMITED/);qr.cancelOwner(owner);x.tick(1000);assert.equal(x.clients.length,1);assert.equal(qr.status(owner).state,'signed_out');qr.close();x.s.close();
});
test('replacement cancels old retry; invalidation erases saved state rather than retrying it on boot',async t=>{
 const x=setup(t),q=new QR();let value:any=null;
 const vault=new SessionVault({read:async()=>value,write:async r=>{value={...r};},delete:async()=>{value=null;}},()=>true,()=>{});
 const qr=new SteamQR(()=>{},()=>q,{vault,clientFactory:x.factory,recovery:x.options});qr.start(owner,id);await turn();q.emit('authenticated');x.clients[0].emit('loggedOn');await vault.flush();assert(value);
 x.clients[0].emit('error',{eresult:26});await vault.flush();assert.equal(value,null);assert.equal(qr.status(owner).state,'session_invalid');x.tick(1000);assert.equal(x.clients.length,1);qr.close();x.s.close();
});
test('production pinned transport surfaces hidden retries and initial transient logon responses',async()=>{
 const c=createSteamClient(),errors:any[]=[];c.on('error',e=>errors.push(e));
 const internal=c as any;internal._connectionClosed=false;let ended=0;internal._connection={end:()=>ended++};
 await internal._handleLogOnResponse({eresult:20});assert.equal(errors[0].eresult,20);assert(ended>0);assert.equal(c.listenerCount('debug'),0);internal.dispose();
});

test('pause stops a recovery timer; explicit resume preserves token and identity',t=>{
 const x=setup(t);x.s.start(syntheticToken(),account);x.clients[0].emit('loggedOn');x.clients[0].emit('error',{eresult:3});x.s.pause();x.tick(1000);assert.equal(x.clients.length,1);x.s.retry();assert.equal(x.clients.length,2);x.clients[1].emit('loggedOn');assert.equal(x.states.at(-1),'ready');assert.equal(x.invalid,0);x.s.close();
});

test('queued LogOnResponse is processed before socket close, preserving an authentication rejection',async()=>{
 const c=createSteamClient(),internal=c as any,errors:any[]=[];c.on('error',e=>errors.push(e));
 let ended=0;const connection={connectionType:'TCP',connectionId:1,end:()=>ended++};internal._connection=connection;internal._connectionClosed=false;internal._useMessageQueue=true;internal._incomingMessageQueue=[];
 internal._handleConnectionClose(connection);assert.equal(ended,0);assert.equal(errors.length,0);assert.equal(internal._incomingMessageQueue[0][0],'__CLOSE__');
 internal._useMessageQueue=false;await internal._handleLogOnResponse({eresult:5});assert.equal(errors.length,1);assert.equal(errors[0].eresult,5);internal.dispose();
});
