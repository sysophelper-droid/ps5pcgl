import {test} from 'node:test';
import assert from 'node:assert/strict';
import {Covers,coverPath,COVER_MAX_BYTES} from '../src/covers.ts';
import {OwnershipCache} from '../src/ownership.ts';
import {FakeClient,account} from './steam_fakes.ts';
const path='a'.repeat(40)+'/library_capsule.jpg';
test('PICS artwork paths accept hash/current and legacy, reject traversal and arbitrary URLs',()=>{
 for(const v of [path,'library_600x900.jpg','library_capsule.png'])assert.equal(coverPath({appinfo:{common:{library_assets_full:{library_capsule:{image:{english:v}}}}}}),v);
 for(const v of ['https://evil.invalid/a.jpg','../a.jpg','a%2fb.jpg','x/y.jpg','a.jpg?secret','a.jpg\r\n'])assert.equal(coverPath({appinfo:{common:{library_assets_full:{library_capsule:{image:{english:v}}}}}}),'library_600x900.jpg');
});
test('cover fetch uses fixed HTTPS source, omits credentials, caches and expires failures',async()=>{
 let hits=0,now=0;const seen:any[]=[];
 const c=new Covers((async(url,opts)=>{seen.push([url,opts]);++hits;return new Response(Buffer.from('public image'),{headers:{'content-type':'image/jpeg'}});}) as typeof fetch,()=>now);
 assert.equal((await c.get(440,path))?.toString(),'public image');await c.get(440,path);assert.equal(hits,1);
 assert.equal(seen[0][0],`https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/440/${path}`);
 assert.equal(seen[0][1].redirect,'error');assert.deepEqual(seen[0][1].headers,{'Accept':'image/jpeg, image/png'});
 now=600001;await c.get(440,path);assert.equal(hits,2);
 for(let i=1;i<40;++i)await c.get(i,path);assert.equal(c.stats().entries,32);
 const bad=new Covers((async()=>{++hits;return new Response(null,{status:404});}) as typeof fetch,()=>now);const before=hits;
 assert.equal(await bad.get(440,path),null);await bad.get(440,path);assert.equal(hits,before+1);now+=30001;await bad.get(440,path);assert.equal(hits,before+2);
});
test('cover bodies, dimensions later on console, redirects, types and streaming bytes are bounded',async()=>{
 for(const make of [()=>new Response('no',{headers:{'content-type':'text/html'}}),()=>new Response(null,{status:302}),()=>new Response('x',{headers:{'content-type':'image/jpeg','content-length':String(COVER_MAX_BYTES+1)}}),()=>new Response(new Uint8Array(COVER_MAX_BYTES+1),{headers:{'content-type':'image/png'}}),()=>new Response('x',{headers:{'content-type':'image/jpeg','content-length':'2'}})]){
  const c=new Covers((async()=>make()) as typeof fetch);assert.equal(await c.get(1,path),null);assert.equal(c.stats().bytes,0);
 }
 const c=new Covers((async()=>new Response(new Uint8Array(COVER_MAX_BYTES),{headers:{'content-type':'image/jpeg'}})) as typeof fetch);
 for(let i=1;i<12;++i)await c.get(i,path);assert(c.stats().bytes<=8*COVER_MAX_BYTES);assert.equal(c.stats().entries,8);
 await assert.rejects(c.get(0,path),/INVALID_REQUEST/);await assert.rejects(c.get(1,'https://evil/'),/INVALID_REQUEST/);
});
test('only owned AppIDs from complete authenticated ownership can resolve artwork',()=>{
 const c=new FakeClient();c.getOwnedPackages=()=>[1];c.getOwnedApps=()=>[440];(c.picsCache as any)={packages:{1:{packageinfo:{appids:[440]}}},apps:{440:{appinfo:{common:{library_assets_full:{library_capsule:{image:{english:path}}}}}}}};
 const own=new OwnershipCache(c,()=>{});assert.throws(()=>own.coverPath(account,440),/STEAM_UNAVAILABLE/);own.capture();assert.equal(own.coverPath(account,440),path);assert.throws(()=>own.coverPath(account,570),/AUTH_REQUIRED/);own.clear();assert.throws(()=>own.coverPath(account,440));
});

test('protected binary route checks ownership before fetch/cache and binds request nonce with AppID',async()=>{
 const {createService}=await import('../src/server.ts'),{Pairings}=await import('../src/pairing.ts');
 const {readFileSync,mkdtempSync,rmSync}=await import('node:fs'),{tmpdir}=await import('node:os'),{join}=await import('node:path'),https=await import('node:https');
 const {root}=await import('../src/contract.ts');const dir=mkdtempSync(join(tmpdir(),'ps5steam-cover-'));
 const pairings=new Pairings(dir),token='ab'.repeat(32);pairings.approve(pairings.start(token).code!);
 let fetches=0,checked=0;
 const covers=new Covers((async()=>{++fetches;return new Response(Buffer.from('image bytes'),{headers:{'content-type':'image/jpeg'}});}) as typeof fetch);
 const qr={coverPath(_owner:string,id:number){++checked;if(id!==440)throw Error('AUTH_REQUIRED');return 'library_600x900.jpg';}} as any;
 const server=createService({host:'127.0.0.1',port:0,cert:readFileSync(new URL('.local/service/server.pem',root)),key:readFileSync(new URL('.local/service/server.key',root)),pairings,allowed:['127.0.0.1'],event:()=>{},qr,covers});
 await new Promise<void>(r=>server.listen(0,'127.0.0.1',r));const port=(server.address() as {port:number}).port;
 function request(app:string,auth=true){return new Promise<{status:number,body:Buffer}>((yes,no)=>{
  const r=https.request({host:'127.0.0.1',port,path:'/v1/covers?request_id='+'1'.repeat(32)+'&appid='+app,ca:readFileSync(new URL('config/server-ca.pem',root)),headers:auth?{Authorization:'Bearer '+token}:{}},res=>{const parts:Buffer[]=[];res.on('data',b=>parts.push(b));res.on('end',()=>yes({status:res.statusCode!,body:Buffer.concat(parts)}));});r.on('error',no);r.end();
 });}
 try{
  assert.equal((await request('440',false)).status,403);assert.equal(checked,0);assert.equal(fetches,0);
  const r=await request('440');assert.equal(r.status,200);assert.equal(r.body.toString(),`PS5COVER/1 ${'1'.repeat(32)} 440\nimage bytes`);assert.equal(fetches,1);
  assert.equal((await request('570')).status,401);assert.equal(fetches,1);
  assert.equal((await request('440&url=https://evil.invalid')).status,400);assert.equal((await request('0')).status,400);
  pairings.revoke(token);assert.equal((await request('440')).status,403);assert.equal(fetches,1);
 }finally{server.closeAllConnections();await new Promise<void>(r=>server.close(()=>r()));rmSync(dir,{recursive:true,force:true});}
});
test('concurrent fetches of one cover replace a single entry and never drift the byte count',async()=>{
 let release:()=>void=()=>{};const gate=new Promise<void>(r=>{release=r;});
 const c=new Covers((async()=>{await gate;return new Response(Buffer.from('public image'),{headers:{'content-type':'image/jpeg'}});}) as typeof fetch);
 const both=Promise.all([c.get(440,path),c.get(440,path)]);release();await both;
 assert.deepEqual(c.stats(),{entries:1,bytes:'public image'.length,active:0});
});
