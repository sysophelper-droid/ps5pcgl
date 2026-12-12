import {test} from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {readOwnPlaytime} from '../src/playtime_transport.ts';
import {PlaytimeCache} from '../src/playtime.ts';
import {OwnershipCache} from '../src/ownership.ts';
import {FakeClient,account} from './steam_fakes.ts';
import {encode,message} from '../src/contract.ts';
const require=createRequire(import.meta.url),schema=require('steam-user/protobufs/generated/_load.js');
const tick=()=>new Promise(r=>setImmediate(r));
function setup() {
 const client=new FakeClient(),ids=Array.from({length:70},(_,i)=>i+1);
 client.getOwnedApps=()=>ids;client.getOwnedPackages=()=>[1];client.picsCache={packages:{1:{packageinfo:{appids:ids}}}};
 const own=new OwnershipCache(client,()=>{});own.capture();const events:any[]=[];
 const cache=new PlaytimeCache(own,client,(event,fields)=>events.push({event,...fields}));return {client,own,cache,events};
}
test('raw own-client protobuf request has no foreign SteamID and preserves absent playtime versus explicit zero',async()=>{
 let callback:any;const deleted:string[]=[],sent:any[]=[];
 const client={_currentJobID:41,_jobs:{delete:(id:string)=>deleted.push(id)},_send:(header:any,body:Buffer,cb:any)=>{client._currentJobID++;sent.push({header,body});callback=cb;}};
 const pending=readOwnPlaytime(client);assert.equal(sent[0].header.proto.target_job_name,'Player.ClientGetLastPlayedTimes#1');
 const methodName=sent[0].header.proto.target_job_name.split('.')[1].split('#')[0];
 const rpc=schema.Player.methods[methodName];assert(rpc,'RPC must exist in the pinned service declaration');
 assert.equal(rpc.requestType,'.CPlayer_GetLastPlayedTimes_Request');assert.equal(rpc.responseType,'.CPlayer_GetLastPlayedTimes_Response');
 const request=schema.CPlayer_GetLastPlayedTimes_Request.toObject(schema.CPlayer_GetLastPlayedTimes_Request.decode(sent[0].body));assert.deepEqual(request,{min_last_played:0});
 const body=Buffer.from(schema.CPlayer_GetLastPlayedTimes_Response.encode({games:[{appid:1,playtime_forever:0},{appid:2,playtime_forever:125},{appid:3}]}).finish());
 callback({toBuffer:()=>body},{proto:{eresult:1,target_job_name:'Player.ClientGetLastPlayedTimes#1'}});
 const result=await pending;assert.equal(result.games[0].playtime_forever,0);assert.equal(result.games[1].playtime_forever,125);assert(!Object.hasOwn(result.games[2],'playtime_forever'));assert.deepEqual(deleted,['42']);
});
test('playtime transport timeout, abort, denial, mismatched method and invalid bytes fail without leftover jobs',async()=>{
 for(const mode of ['timeout','abort','denied','wrong-method','bad-proto']) {
  let cb:any;const deleted:string[]=[];const client={_currentJobID:0,_jobs:{delete:(id:string)=>deleted.push(id)},_send:(_h:any,_b:Buffer,c:any)=>{client._currentJobID++;cb=c;}};
  const controller=new AbortController(),p=readOwnPlaytime(client,controller.signal,20);
  if(mode==='abort')controller.abort();
  if(['denied','wrong-method','bad-proto'].includes(mode))cb(mode==='bad-proto'?Buffer.from([0xff]):Buffer.alloc(0),{proto:{eresult:mode==='denied'?15:1,target_job_name:mode==='wrong-method'?'Wrong#1':'Player.ClientGetLastPlayedTimes#1'}});
  const keepAlive=setTimeout(()=>{},40);await assert.rejects(p,/PLAYTIME_UNAVAILABLE/);clearTimeout(keepAlive);assert.deepEqual(deleted,['1']);
  cb(Buffer.alloc(0),{proto:{eresult:1,target_job_name:'Player.ClientGetLastPlayedTimes#1'}});assert.deepEqual(deleted,['1']);
 }
});
test('playtime joins only owned AppIDs; zero, missing entry/field, UTF-8 metadata and page counts remain distinct',async()=>{
 const {client,cache,events}=setup();client.readOwnPlaytime=async()=>({games:[{appid:1,playtime_forever:0},{appid:2,playtime_forever:125},{appid:3},{appid:900,playtime_forever:40}]});
 try {
  cache.refresh(account);assert.throws(()=>cache.page(account,32,null),/STEAM_UNAVAILABLE/);await tick();
  const first=cache.page(account,32,null),second=cache.page(account,32,first.next_cursor),last=cache.page(account,32,second.next_cursor);
  assert.equal(first.apps[0].playtime_minutes,0);assert.equal(first.apps[1].playtime_minutes,125);assert.equal(first.apps[2].playtime_minutes,null);assert.equal(first.apps[3].playtime_minutes,null);
  assert.deepEqual(first.playtime_counts,[2,1,68]);assert.equal(last.apps.length,6);assert.equal(last.next_cursor,null);assert.equal(first.total_count,70);
  for(const d of [first,second,last])encode(message('playtime_page',d,'0'.repeat(32)));
  client.readOwnPlaytime=async()=>({games:[{appid:1,playtime_forever:60}]});cache.refresh(account);await tick();
  assert.equal(cache.page(account,32,null).apps[0].playtime_minutes,60);assert.throws(()=>cache.page(account,32,first.next_cursor),/SNAPSHOT_EXPIRED/);
  const log=JSON.stringify(events);assert(!log.includes(account));assert(!log.includes('playtime_forever'));assert(!log.includes(first.snapshot_id));
 }finally{cache.clear();}
});
test('failed/malformed playtime keeps all owned names and types but publishes null, never synthetic zero',async()=>{
 for(const response of [null,{games:[{appid:1,playtime_forever:-1}]},{games:[{appid:1,playtime_forever:2},{appid:1,playtime_forever:3}]},{games:[{appid:1,playtime_forever:4294967296}]}]) {
  const {client,cache}=setup();client.readOwnPlaytime=async()=>{if(response===null)throw new Error('raw secret');return response;};
  try{cache.refresh(account);await tick();const d=cache.page(account,32,null);assert.equal(d.playtime_status,'unavailable');assert.equal(d.playtime_synced_at,null);assert.deepEqual(d.playtime_counts,[0,0,70]);assert(d.apps.every((a:any)=>a.playtime_minutes===null));encode(message('playtime_page',d,'0'.repeat(32)));}finally{cache.clear();}
 }
});
test('late playtime cannot cross invalidation, replacement or a closed owner; refresh is bounded',async()=>{
 const {client,cache,own}=setup();let resolve:any;let signal:AbortSignal|undefined;
 client.readOwnPlaytime=s=>{signal=s;return new Promise(r=>resolve=r);};cache.refresh(account);await tick();cache.clear();assert(signal?.aborted);
 resolve({games:[{appid:1,playtime_forever:5}]});await tick();
 client.readOwnPlaytime=async()=>({games:[]});cache.refresh(account);await tick();assert.equal(cache.page(account,32,null).apps[0].playtime_minutes,null);
 const first=cache.page(account,32,null);own.loading();own.capture();assert.throws(()=>cache.page(account,32,first.next_cursor),/SNAPSHOT_EXPIRED/);
 for(let i=0;i<4;i++)cache.refresh(account);assert.throws(()=>cache.refresh(account),/RATE_LIMITED/);cache.clear();
});
