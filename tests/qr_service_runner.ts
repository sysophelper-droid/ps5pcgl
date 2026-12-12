/* Synthetic QR session driver for the real HTTPS server; never used in production. */
import {readFileSync} from 'node:fs';
import readline from 'node:readline';
import {EventEmitter} from 'node:events';
import {Pairings} from '../service/src/pairing.ts';
import {createService} from '../service/src/server.ts';
import {QRFailure,SteamQR} from '../service/src/steam_qr.ts';
import type {QRSession} from '../service/src/steam_qr.ts';
import {FakeClient,syntheticToken} from '../service/test/steam_fakes.ts';
import {Covers} from '../service/src/covers.ts';
import {root} from '../service/src/contract.ts';
class Fake extends EventEmitter implements QRSession {
 refreshToken=syntheticToken();loginTimeout=0;steamID={getSteamID64:()=> '76561198000000001'};
 async startWithQR(){return {qrChallengeUrl:'https://s.team/q/1/1234567890123456789'};}
 cancelLoginAttempt(){return true;}
}
const p=new Pairings(process.argv[2]),token='ab'.repeat(32);p.approve(p.start(token).code!);
let client:FakeClient;let current:Fake;const sessions:Fake[]=[];let now=performance.now();const events:any[]=[];
// --reconnect: the first CM retry waits 16-24 s (real timer), so the harness reads RECONNECTING and cancels it
// before the automatic retry can log on again; a 300 ms window lost that race under a loaded host (code 124).
const qr=new SteamQR((event,fields)=>events.push({event,...fields}),()=>{current=new Fake();sessions.push(current);return current;},{now:()=>now,recovery:process.argv.includes('--reconnect')?{delays:[20000,600,1000],attemptMs:1000}:undefined,clientFactory:()=>client=new FakeClient(!process.argv.includes('--manual-client'))});
const server=createService({host:'127.0.0.1',port:0,cert:readFileSync(new URL('.local/service/server.pem',root)),key:readFileSync(new URL('.local/service/server.key',root)),
 covers:process.argv.includes('--covers')?new Covers((async(url)=>{
  const id=Number(String(url).split('/').at(-2));if(id===7||id===8||(process.argv.includes('--large-ownership')&&id>=10))await new Promise(r=>setTimeout(r,350));
  return id===3?new Response(null,{status:404}):new Response(id===4?Buffer.from('invalid image'):readFileSync(new URL(`tests/fixtures/covers/${id%2?'red.png':'green.jpg'}`,root)),{headers:{'content-type':id%2?'image/png':'image/jpeg'}});
 }) as typeof fetch):undefined,
 pairings:p,allowed:['127.0.0.1'],event:()=>{},qr});
if(process.argv.includes('--covers'))server.on('request',(req,res)=>{
 if(req.url?.includes('&appid=5')){const end=res.end.bind(res);res.end=((body:Buffer)=>{const broken=Buffer.from(body);broken.fill(48,11,43);return end(broken);}) as typeof res.end;}
 if(req.url?.includes('&appid=6')){const write=res.writeHead.bind(res);res.writeHead=((status:number,headers:any)=>write(status,{...headers,'Content-Length':1049000})) as typeof res.writeHead;}
});
if(process.argv.includes('--session-rate')){const status=qr.status.bind(qr);let limited=false;qr.status=owner=>{if(limited)throw new QRFailure('RATE_LIMITED',3000);return status(owner);};(qr as any).limitSession=()=>{limited=true;};}
if(process.argv.includes('--logout-fail-once')){const logout=qr.logoutOwner.bind(qr);let fail=true;qr.logoutOwner=async(owner,revoke)=>{if(fail){fail=false;throw new QRFailure('INTERNAL_ERROR');}return logout(owner,revoke);};}
if(process.argv.includes('--logout-drop-response')){let drop=true;server.on('request',(req,res)=>{if(drop&&req.url?.startsWith('/v1/session/logout')){drop=false;res.end=(()=>{res.destroy();return res;}) as typeof res.end;}});}
let mixedPlaytime=process.argv.includes('--mixed-playtime');
if(mixedPlaytime) {const page=qr.playtimePage.bind(qr);qr.playtimePage=(owner,limit,cursor,refresh)=>{const d=page(owner,limit,cursor,refresh);if(mixedPlaytime&&d.offset)d.playtime_counts=[4,1,66];return d;};}
if(process.argv.includes('--mixed-catalog')) {const page=qr.catalogPage.bind(qr);qr.catalogPage=(owner,limit,cursor)=>{const d=page(owner,limit,cursor);if(d.offset)d.snapshot_id='f'.repeat(32);return d;};}
if(process.argv.includes('--mixed-snapshot')) {const page=qr.licensesPage.bind(qr);qr.licensesPage=(owner,limit,cursor)=>{const d=page(owner,limit,cursor);if(d.offset)d.snapshot_id='f'.repeat(32);return d;};}
// Local synthetic fault injection uses the production protected routes.
let libraryFault='none',libraryReads=0;
if(process.argv.includes('--library-errors')){
 const page=qr.playtimePage.bind(qr);
 qr.playtimePage=(owner,limit,cursor,refresh)=>{
  ++libraryReads;
  if(['STEAM_UNAVAILABLE','RATE_LIMITED','AUTH_REQUIRED','AUTH_EXPIRED','AUTH_DENIED','PAIRING_REQUIRED','SNAPSHOT_EXPIRED','UNSUPPORTED_VERSION','INTERNAL_ERROR'].includes(libraryFault))throw new QRFailure(libraryFault,1000);
  const d=page(owner,limit,cursor,refresh);
  if(libraryFault==='mixed'&&d.offset)d.snapshot_id='f'.repeat(32);
  return d;
 };
 server.prependListener('request',(req,res)=>{
  if(!req.url?.startsWith('/v1/playtime?'))return;
  const fault=libraryFault,end=res.end.bind(res);
  if(['json','truncated','nonce','version','timeout'].includes(fault))res.end=((body:Buffer)=>{
   if(fault==='timeout'){setTimeout(()=>end(body),2500);return res;}
   if(fault==='json')return end(Buffer.alloc(body.length,120));
   if(fault==='truncated')return end(body.subarray(0,body.length/2));
   const d=JSON.parse(body.toString());if(fault==='nonce')d.request_id='f'.repeat(32);else d.api_version=2;
   const changed=Buffer.from(JSON.stringify(d));return end(changed);
  }) as typeof res.end;
 });
}
let cacheFault='none';
if(process.argv.includes('--cache-faults')){
 const page=qr.playtimePage.bind(qr);
 qr.playtimePage=(owner,limit,cursor,refresh)=>{
  const d=page(owner,limit,cursor,refresh);
  if(cacheFault==='mixed'&&d.offset)d.snapshot_id='f'.repeat(32);
  if(cacheFault==='wait'&&d.offset)throw new QRFailure('STEAM_UNAVAILABLE',3000);
  return d;
 };
}
let listeningPort=0;server.listen(0,'127.0.0.1',()=>{listeningPort=(server.address() as {port:number}).port;console.log(JSON.stringify({port:listeningPort}));});
readline.createInterface({input:process.stdin}).on('line',line=>{
 const req=JSON.parse(line);
 if(req.action==='cache-fault'){cacheFault=req.fault;console.log(JSON.stringify({ok:true}));}
 else if(req.action==='library-fault'){libraryFault=req.fault;libraryReads=0;console.log(JSON.stringify({ok:true}));}
 else if(req.action==='library-reads')console.log(JSON.stringify({reads:libraryReads}));
 else if(req.action==='authenticate') {current.emit('remoteInteraction');current.emit('authenticated');console.log(JSON.stringify({ok:true}));}
 else if(req.action==='client-logon') {client.emit('loggedOn');console.log(JSON.stringify({ok:true}));}
 else if(req.action==='client-disconnect') {client.emit('error',{eresult:3});console.log(JSON.stringify({ok:true}));}
 else if(req.action==='session-rate') {(qr as any).limitSession();console.log(JSON.stringify({ok:true}));}
 else if(req.action==='client-invalidate') {client.emit('error',{eresult:26});console.log(JSON.stringify({ok:true}));}
 else if(req.action==='ownership') {const ids=process.argv.includes('--empty-ownership')?[]:Array.from({length:process.argv.includes('--large-ownership')?20000:70},(_,i)=>i+1);client.getOwnedApps=()=>ids;client.getOwnedPackages=()=>ids.length?[1]:[];client.picsCache={packages:{1:{packageinfo:{appids:ids}}}};(client.picsCache as any).apps=Object.fromEntries(ids.map(id=>[id,{appinfo:{common:{name:id===70?undefined:'Gra '+id,type:id%2?'Game':'DLC'}}}]));client.readOwnPlaytime=async()=>{if(process.argv.includes('--failed-playtime'))throw new Error('Synthetic unavailable');return {games:[{appid:1,playtime_forever:0},{appid:2,playtime_forever:125},{appid:3},{appid:4,playtime_forever:0},{appid:5,playtime_forever:3600},{appid:6,playtime_forever:4294967295},{appid:999,playtime_forever:50}]};};client.emit('licenses',[]);client.emit('ownershipCached');console.log(JSON.stringify({ok:true}));}
 else if(req.action==='advance') {now+=60001;console.log(JSON.stringify({ok:true}));}
 else if(req.action==='repair-playtime') {mixedPlaytime=false;console.log(JSON.stringify({ok:true}));}
 else if(req.action==='late') {for(const s of sessions.slice(0,-1)) s.emit('authenticated');console.log(JSON.stringify({ok:true}));}
 else if(req.action==='deny') {current.emit('error',{eresult:9});console.log(JSON.stringify({ok:true}));}
 else if(req.action==='expire') {current.emit('timeout');console.log(JSON.stringify({ok:true}));}
 else if(req.action==='offline') {server.closeAllConnections();server.close(()=>console.log(JSON.stringify({ok:true})));}
 else if(req.action==='online') {server.listen(listeningPort,'127.0.0.1',()=>console.log(JSON.stringify({ok:true})));}
 else if(req.action==='logout-state') {console.log(JSON.stringify({devices:p.count(),session:qr.connectionState()}));}
 else if(req.action==='events') console.log(JSON.stringify(events));
});
process.once('SIGTERM',()=>{qr.close();server.closeAllConnections();server.close(()=>process.exit(0));});
