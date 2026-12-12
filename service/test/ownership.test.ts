import {test} from 'node:test';
import assert from 'node:assert/strict';
import SteamID from 'steamid';
import {OwnershipCache,ownFilter} from '../src/ownership.ts';
import {createSteamClient} from '../src/steam_client.ts';
import {FakeClient,account,syntheticToken} from './steam_fakes.ts';
import {EventEmitter} from 'node:events';
import {SteamQR} from '../src/steam_qr.ts';
import {encode,message,fixture} from '../src/contract.ts';
function fake(ids:number[]) {const c=new FakeClient();c.getOwnedPackages=()=>[1];c.getOwnedApps=()=>ids;c.picsCache={packages:{1:{packageinfo:{appids:ids}}}};return c;}
test('ownershipCached snapshot is sorted, complete, paginated and invalidated by a new license list',()=>{
 const ids=Array.from({length:70},(_,i)=>70-i),c=fake(ids),events:any[]=[];let now=0;
 const own=new OwnershipCache(c,(event,fields)=>events.push({event,...fields}),()=>now);
 assert.throws(()=>own.page(account,32,null),/STEAM_UNAVAILABLE/);own.capture();
 const first=own.page(account,32,null);assert.deepEqual(first.appids,Array.from({length:32},(_,i)=>i+1));
 const second=own.page(account,32,first.next_cursor),last=own.page(account,32,second.next_cursor);
 assert.equal(second.offset,32);assert.deepEqual(last.appids,[65,66,67,68,69,70]);assert.equal(last.next_cursor,null);
 assert.equal(first.snapshot_id,last.snapshot_id);assert.equal(first.total_count,70);encode(message('licenses_page',first,'0'.repeat(32)));
 assert.throws(()=>own.page(account,16,first.next_cursor),/SNAPSHOT_EXPIRED/);
 own.loading();assert.throws(()=>own.page(account,32,null),/STEAM_UNAVAILABLE/);now=180001;
 assert.throws(()=>own.page(account,32,null),/INTERNAL_ERROR/);assert(events.some(x=>x.event==='steam.ownership_failed'));
 own.capture();assert.throws(()=>own.page(account,32,first.next_cursor),/SNAPSHOT_EXPIRED/);
 const log=JSON.stringify(events);assert(!log.includes(account));assert(!log.includes(first.snapshot_id));
});
test('production ownership filter excludes shared and expired licenses and includes own free/temporary rights',()=>{
 const c=createSteamClient(),s=new SteamID(account),a=c as any;c.steamID=s;
 try {
  a.licenses=[{package_id:1,owner_id:s.accountid,flags:0},{package_id:2,owner_id:s.accountid+1,flags:0},
   {package_id:3,owner_id:s.accountid,flags:8},{package_id:4,owner_id:s.accountid,flags:0},{package_id:5,owner_id:s.accountid,flags:0}];
  a.picsCache.ownershipModified=Date.now();a.picsCache.packages={1:{packageinfo:{appids:[20,10]}},2:{packageinfo:{appids:[9000,10]}},
   3:{packageinfo:{appids:[50]}},4:{packageinfo:{appids:[30,20],billingtype:12,extended:{expirytime:4102444800}}},5:{packageinfo:{depots:[123]}}};
  assert.deepEqual(c.getOwnedApps(ownFilter),[10,20,30]);const own=new OwnershipCache(c,()=>{});own.capture();
  const d=own.page(account,32,null);assert.deepEqual(d.appids,[10,20,30]);assert.equal(d.package_count,3);
 }finally{c.steamID=null;c.logOff();}
});
test('empty account is a ready zero result only after capture; incomplete or invalid cache is never partial',()=>{
 const empty=new OwnershipCache(new FakeClient(),()=>{});assert.throws(()=>empty.page(account,32,null),/STEAM_UNAVAILABLE/);
 empty.capture();assert.equal(empty.page(account,32,null).total_count,0);assert.deepEqual(empty.page(account,32,null).appids,[]);
 for(const mode of ['missing','mismatch','invalid','limit']) {
  const c=fake([1,2]);if(mode==='missing'){c.picsCache.packages={};c.getOwnedApps=()=>{throw new Error('must not silently skip a package');};}
  if(mode==='mismatch')c.getOwnedApps=()=>[1];if(mode==='invalid')c.picsCache.packages[1].packageinfo!.appids=[0];
  if(mode==='limit')c.picsCache.packages[1].packageinfo!.appids=Array.from({length:20001},(_,i)=>i+1);
  const own=new OwnershipCache(c,()=>{});own.capture();assert.throws(()=>own.page(account,32,null),mode==='limit'?/LIMIT_EXCEEDED/:/INTERNAL_ERROR/);
 }
});
test('license cache is exposed only after its event and only to the active session owner',async()=>{
 class Q extends EventEmitter {loginTimeout=0;refreshToken=syntheticToken();steamID={getSteamID64:()=>account};async startWithQR(){return{qrChallengeUrl:'https://s.team/q/1/1'};}cancelLoginAttempt(){return true;}}
 const q=new Q(),c=fake([10,20]),owner='a'.repeat(64),id='b'.repeat(32),qr=new SteamQR(()=>{},()=>q,{clientFactory:()=>c});
 try{
  assert.throws(()=>qr.licensesPage(owner,32,null),/AUTH_REQUIRED/);qr.start(owner,id);await new Promise(r=>setImmediate(r));q.emit('authenticated');
  assert.equal(qr.status(owner).state,'authenticated');assert.throws(()=>qr.licensesPage(owner,32,null),/STEAM_UNAVAILABLE/);
  c.emit('licenses',[]);assert.throws(()=>qr.licensesPage(owner,32,null),/STEAM_UNAVAILABLE/);c.emit('ownershipCached');
  assert.deepEqual(qr.licensesPage(owner,32,null).appids,[10,20]);assert.throws(()=>qr.licensesPage('c'.repeat(64),32,null),/AUTH_REQUIRED/);
  c.emit('licenses',[]);assert.throws(()=>qr.licensesPage(owner,32,null),/STEAM_UNAVAILABLE/);c.emit('ownershipCached');
  qr.cancelOwner(owner);assert.throws(()=>qr.licensesPage(owner,32,null),/AUTH_REQUIRED/);c.emit('ownershipCached');assert.throws(()=>qr.licensesPage(owner,32,null),/AUTH_REQUIRED/);
 }finally{qr.close();}
});
test('licenses contract refuses duplicate IDs, mixed page bounds and unexpected private fields',()=>{
 for(const change of [(d:any)=>d.appids=[2,1],(d:any)=>d.appids=[1,1],(d:any)=>d.offset=49,(d:any)=>d.next_cursor=null,(d:any)=>d.refresh_token='private']) {
  const v=fixture('licenses','0'.repeat(32));change(v.data);assert.throws(()=>encode(v));
 }
});
