import {test} from 'node:test';
import assert from 'node:assert/strict';
import {mkdtempSync,rmSync,readFileSync,statSync,chmodSync,symlinkSync,writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import https from 'node:https';
import {Pairings,digest} from '../src/pairing.ts';
import {createService} from '../src/server.ts';
import {encode,fixture,root} from '../src/contract.ts';
const token='ab'.repeat(32),other='cd'.repeat(32),id='1'.repeat(32);
const temporary=()=>mkdtempSync(join(tmpdir(),'ps5steam-pair-'));
test('approval, expiry, restart and revocation preserve authorization boundaries',()=>{
 const dir=temporary();try {
  let now=100000;const p=new Pairings(dir,()=>now);
  const pending=p.start(token);assert.match(pending.code!,/^[1-9][0-9]{5}$/);assert.equal(p.authorized(token),false);
  assert.deepEqual(p.start(token),pending);assert.equal(p.approve('000000'),false);
  now+=120001;assert.equal(p.approve(pending.code!),false);assert.equal(p.authorized(token),false);
  const next=p.start(token);assert.equal(p.approve(next.code!),true);assert.equal(p.approve(next.code!),false);
  assert.equal(p.authorized(token),true);assert.equal(p.authorized(other),false);
  const state=readFileSync(join(dir,'devices.json'),'utf8');assert(!state.includes(token));assert(state.includes(digest(token)));
  assert.equal(statSync(join(dir,'devices.json')).mode&0o777,0o600);
  const restarted=new Pairings(dir);assert(restarted.authorized(token));restarted.revoke(token);assert(!restarted.authorized(token));assert(!new Pairings(dir).authorized(token));
 } finally {rmSync(dir,{recursive:true,force:true});}
});
test('pending enrollments do not survive restart; limits cannot silently authorize',()=>{
 const dir=temporary();try {
  const p=new Pairings(dir);const code=p.start(token).code!;assert(!new Pairings(dir).approve(code));
  for(let i=0;i<5;i++) p.start(i.toString(16).padStart(64,'0'));
  assert.throws(()=>p.start('f'.repeat(64)),/RATE_LIMITED/);assert(!p.authorized(token));
 } finally {rmSync(dir,{recursive:true,force:true});}
});
test('unsafe state, directories, symlinks and corrupt records fail closed',()=>{
 const dir=temporary();const file=join(dir,'devices.json');try {
  chmodSync(dir,0o755);assert.throws(()=>new Pairings(dir),/UNSAFE/);chmodSync(dir,0o700);
  writeFileSync(file,'{}',{mode:0o644});assert.throws(()=>new Pairings(dir),/UNSAFE/);
  chmodSync(file,0o600);assert.throws(()=>new Pairings(dir),/INVALID_STATE/);
  rmSync(file);symlinkSync('/etc/passwd',file);assert.throws(()=>new Pairings(dir));
 } finally {rmSync(dir,{recursive:true,force:true});}
});
test('contract validator accepts all fixtures and refuses accidental secret fields',()=>{
 for(const name of ['library',...['signed_out','waiting_for_confirmation','connecting','authenticated','denied','cancelled','expired','reconnecting','session_invalid','failed'].map(s=>'auth-'+s)]) assert(encode(fixture(name,id)).length>0);
 const value=fixture('auth-signed_out',id);value.data.refresh_token='not-for-client';assert.throws(()=>encode(value));
 const auth=fixture('auth-waiting_for_confirmation',id);auth.data.attempt_id=null;assert.throws(()=>encode(auth));
});
test('actual HTTPS protects adapter before access, rejects malformed auth and revokes immediately',async()=>{
 const dir=temporary();let server:ReturnType<typeof createService>|undefined;
 try {
  const p=new Pairings(dir),events:any[]=[];let calls=0;
  const adapter={source:'steam' as const,async session(){calls++;return fixture('auth-signed_out',id).data;},async libraryPage(){calls++;return fixture('library',id).data;}};
  server=createService({host:'127.0.0.1',port:0,key:readFileSync(new URL('.local/service/server.key',root)),cert:readFileSync(new URL('.local/service/server.pem',root)),pairings:p,allowed:['127.0.0.1'],event:(e,f)=>events.push({e,...f}),adapter,fixtures:true});
  await new Promise<void>(r=>server!.listen(0,'127.0.0.1',r));const address=server.address() as {port:number};
  async function request(path:string,auth?:string,method='GET',extra:Record<string,string>={}) {
   return await new Promise<{status:number,body:string,headers:any}>((yes,no)=>{
    const req=https.request({hostname:'127.0.0.1',port:address.port,path,method,ca:readFileSync(new URL('config/server-ca.pem',root)),headers:{...(auth===undefined?{}:{Authorization:auth}),...extra}},res=>{let body='';res.setEncoding('utf8');res.on('data',x=>body+=x);res.on('end',()=>yes({status:res.statusCode!,body,headers:res.headers}));});req.on('error',no);req.end();
   });
  }
  for(const auth of [undefined,'Bearer '+other,'Basic '+token,'Bearer '+token+' extra','Bearer '+token.toUpperCase()]) {
   const r=await request('/v1/library?request_id='+id,auth);assert.equal(r.status,403);assert.equal(JSON.parse(r.body).data.code,'PAIRING_REQUIRED');
   assert(!r.body.includes('account_steam_id'));assert.equal(calls,0);
  }
  const start=await request('/v1/pairings?request_id='+id,'Bearer '+token,'POST');assert.equal(start.status,200);
  const code=/PENDING ([1-9][0-9]{5})\n$/.exec(start.body)![1];
  assert.equal((await request('/v1/session?request_id='+id,'Bearer '+token)).status,403);assert.equal(calls,0);
  assert(p.approve(code));
  const allowed=await request('/v1/library?request_id='+id,'Bearer '+token);assert.equal(allowed.status,200);assert.equal(JSON.parse(allowed.body).data.account_steam_id,'76561198000000001');assert.equal(calls,1);
  const session=await request('/v1/session?request_id='+id,'Bearer '+token);assert.equal(session.status,200);assert.equal(calls,2);assert.equal(session.headers['cache-control'],'no-store');
  const deniedOrigin=await request('/v1/session?request_id='+id,'Bearer '+token,'GET',{Origin:'https://evil.invalid'});assert.equal(deniedOrigin.status,400);assert.equal(calls,2);
  const badQuery=await request('/v1/session?request_id='+id+'&request_id='+id,'Bearer '+token);assert.equal(badQuery.status,400);
  const version=await request('/v2/session?request_id='+id,'Bearer '+token);assert.equal(version.status,426);
  const revoked=await request('/v1/pairings/revoke?request_id='+id,'Bearer '+token,'POST');assert.equal(revoked.status,200);assert(!p.authorized(token));
  assert.equal((await request('/v1/library?request_id='+id,'Bearer '+token)).status,403);assert.equal(calls,2);
  const pub=await request('/v1/fixtures/library?request_id='+id);assert.equal(pub.status,200);assert.equal(JSON.parse(pub.body).source,'fixture');assert.equal(calls,2);
  const log=JSON.stringify(events);for(const secret of [token,other,code,'account_steam_id',id]) assert(!log.includes(secret));
 } finally {if(server) {server.closeAllConnections();await new Promise<void>(r=>server!.close(()=>r()));}rmSync(dir,{recursive:true,force:true});}
});
