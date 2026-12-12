import {test} from 'node:test';
import assert from 'node:assert/strict';
import {catalogApp} from '../src/catalog.ts';
import {OwnershipCache} from '../src/ownership.ts';
import {FakeClient,account} from './steam_fakes.ts';
import {encode,message} from '../src/contract.ts';
const meta=(name:unknown,type:unknown)=>({appinfo:{common:{name,type}}});
function own() {
 const c=new FakeClient(),ids=Array.from({length:70},(_,i)=>i+1);
 c.getOwnedApps=()=>[...ids,1];c.getOwnedPackages=()=>[1,2];
 c.picsCache={packages:{1:{packageinfo:{appids:ids}},2:{packageinfo:{appids:[1,2]}}}};
 (c.picsCache as any).apps=Object.fromEntries(ids.map(id=>[id,meta('Gra '+id,id%2?'Game':'DLC')]));
 const events:any[]=[];const cache=new OwnershipCache(c,(event,fields)=>events.push({event,...fields}));
 return {c,cache,events};
}
test('PICS names/types preserve every owned ID once, paginated immutable snapshot and complete totals',()=>{
 const {c,cache,events}=own();assert.throws(()=>cache.catalogPage(account,32,null),/STEAM_UNAVAILABLE/);cache.capture();
 const first=cache.catalogPage(account,32,null),second=cache.catalogPage(account,32,first.next_cursor),last=cache.catalogPage(account,32,second.next_cursor);
 assert.deepEqual(first.counts,[35,35,0,0,0,0]);assert.equal(first.total_count,70);assert.equal(first.package_count,2);
 assert.equal(last.apps.length,6);assert.equal(last.next_cursor,null);assert.equal(second.offset,32);
 const apps=[...first.apps,...second.apps,...last.apps];assert.equal(new Set(apps.map(a=>a.appid)).size,70);
 assert.equal(first.apps[0].name,'Gra 1');assert.equal(first.apps[0].app_type,'game');
 (c.picsCache as any).apps[1]=meta('Zmieniona','Tool');assert.equal(cache.catalogPage(account,32,null).apps[0].name,'Gra 1');
 for(const d of [first,second,last])encode(message('catalog_page',d,'0'.repeat(32)));
 assert(!JSON.stringify(events).includes('Gra 1'));assert(!JSON.stringify(events).includes(account));
 cache.loading();assert.throws(()=>cache.catalogPage(account,32,null),/STEAM_UNAVAILABLE/);cache.capture();
 assert.throws(()=>cache.catalogPage(account,32,first.next_cursor),/SNAPSHOT_EXPIRED/);
 cache.clear();assert.throws(()=>cache.catalogPage(account,32,null),/INTERNAL_ERROR/);
});
test('type mapping distinguishes games/DLC/demo/tools, preserves other source types, and exposes missing metadata',()=>{
 for(const [raw,type] of [['Game','game'],['DLC','dlc'],['Demo','demo'],['Tool','tool'],['DedicatedServer','tool'],['Config','tool'],['Application','other'],['Music','other'],['Video','other'],['FutureType','other'],['unknown','unknown'],['','unknown']]) {
  const a=catalogApp(1,meta('Nazwa',raw));assert.equal(a.app_type,type);
 }
 assert.deepEqual(catalogApp(8,undefined),{appid:8,name:null,app_type:'unknown',source_type:null});
 const {c,cache}=own();delete (c.picsCache as any).apps[1];(c.picsCache as any).apps[2]=meta('','DLC');cache.capture();
 const d=cache.catalogPage(account,32,null);assert.equal(d.apps[0].name,null);assert.equal(d.apps[0].app_type,'unknown');
 assert.equal(d.apps[1].name,null);assert.equal(d.apps[1].app_type,'dlc');assert.equal(d.missing_names,2);
 assert.deepEqual(d.counts,[34,35,0,0,0,1]);assert.equal(d.total_count,70);encode(message('catalog_page',d,'0'.repeat(32)));
});
test('names are bounded UTF-8, normalized, no control/surrogate characters; null remains an explicit missing name',()=>{
 const a=catalogApp(1,meta('  Zaz\u0307ółć\n\t\u0000 gęślą jaźń  ','GAME'));
 assert.equal(a.name,'Zażółć gęślą jaźń');
 const n=catalogApp(1,meta('ą'.repeat(200),'game')).name!;assert.equal(Buffer.byteLength(n),256);
 assert.equal(catalogApp(1,meta('\ud800\n','game')).name,null);
 assert.equal(catalogApp(1,meta('😀 Gra','game')).name,'😀 Gra');
});
test('catalog contract refuses unsorted/duplicate IDs, bad counts, inconsistent missing metadata and private fields',()=>{
 const {cache}=own();cache.capture();const d=cache.catalogPage(account,32,null);
 for(const mutate of [(x:any)=>x.apps.reverse(),(x:any)=>x.apps[1].appid=x.apps[0].appid,
  (x:any)=>x.counts[0]++, (x:any)=>x.counts=[70,0,0,0,0,0],(x:any)=>x.missing_names=71,
  (x:any)=>x.apps[0].name=null,(x:any)=>x.apps[0].name='ą'.repeat(129),
  (x:any)=>x.apps[0].source_type='private\n',(x:any)=>x.apps[0].refreshToken='secret']) {
  const copy=structuredClone(d);mutate(copy);assert.throws(()=>encode(message('catalog_page',copy,'0'.repeat(32))));
 }
});
