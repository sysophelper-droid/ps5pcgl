import {randomBytes,createHash} from 'node:crypto';
import {coverPath} from './covers.ts';
import {catalogApp,catalogTypes} from './catalog.ts';
import type {CatalogApp} from './catalog.ts';
import type {Event} from './server.ts';
export type OwnFilter={excludeShared:true,excludeFree:false,excludeExpiring:false};
export const ownFilter:OwnFilter={excludeShared:true,excludeFree:false,excludeExpiring:false};
export interface OwnershipTransport {
 getOwnedApps(filter:OwnFilter):number[];
 getOwnedPackages(filter:OwnFilter):number[];
 picsCache:{apps?:Record<string,unknown>,packages:Record<string,{packageinfo?:{appids?:number[]}}>};
}
export class OwnershipCache {
 private client:OwnershipTransport;private event:Event;private now:()=>number;
 private deadline=0;private state='loading';private snapshot:{id:string,time:number,ids:number[],packages:number,apps:CatalogApp[],counts:number[],missing_names:number}|null=null;
 constructor(client:OwnershipTransport,event:Event,now=()=>performance.now()){this.client=client;this.event=event;this.now=now;this.loading();}
 loading():void {this.snapshot=null;this.state='loading';this.deadline=this.now()+180000;this.event('steam.ownership_loading',{});}
 capture():void {
  let stage=1;try {
   const packages=this.client.getOwnedPackages(ownFilter);
   if(!Array.isArray(packages)||packages.length>20000||!packages.every(n=>Number.isInteger(n)&&n>=0&&n<=4294967295))throw new Error();
   stage=2;const ids=new Set<number>();
   for(const p of new Set(packages)) {
    const info=this.client.picsCache.packages[p]?.packageinfo;if(!info)throw new Error();
    const apps=info.appids??[];
    // getOwnedApps can silently skip missing package metadata. Refuse a partial result.
    if(!Array.isArray(apps))throw new Error();
    stage=3;for(const id of apps) {if(!Number.isInteger(id)||id<1||id>4294967295)throw new Error();ids.add(id);if(ids.size>20000)throw new Error('LIMIT_EXCEEDED');}
   }
   stage=4;const raw=this.client.getOwnedApps(ownFilter);
   if(!Array.isArray(raw)||raw.length>20000||raw.some(id=>!Number.isInteger(id)||!ids.has(id))||new Set(raw).size!==ids.size)throw new Error();
   const sorted=[...ids].sort((a,b)=>a-b),apps=sorted.map(id=>catalogApp(id,this.client.picsCache.apps?.[id]));
   const counts=catalogTypes.map(type=>apps.filter(app=>app.app_type===type).length);
   const missing_names=apps.filter(app=>app.name===null).length;
   this.snapshot={apps,counts,missing_names,id:randomBytes(16).toString('hex'),time:Math.floor(Date.now()/1000),ids:[...ids].sort((a,b)=>a-b),packages:new Set(packages).size};
   this.event('steam.catalog_ready',Object.fromEntries([...catalogTypes.map((t,i)=>[t,counts[i]]),['missing_names',missing_names]]));
   this.state='ready';this.event('steam.ownership_ready',{apps:ids.size,packages:this.snapshot.packages});
  }catch(e){this.state=e instanceof Error&&e.message==='LIMIT_EXCEEDED'?'limit':'failed';this.snapshot=null;this.event('steam.ownership_failed',{stage});}
 }
 page(steamID:string,limit:number,cursor:string|null):any {
  if(!Number.isInteger(limit)||limit<1||limit>32)throw new Error('INVALID_REQUEST');
  if(this.state==='loading'&&this.now()>=this.deadline){this.state='failed';this.event('steam.ownership_failed',{stage:5});}
  if(this.state==='limit')throw new Error('LIMIT_EXCEEDED');
  if(this.state==='loading')throw new Error('STEAM_UNAVAILABLE');
  const s=this.snapshot;if(this.state!=='ready'||!s)throw new Error('INTERNAL_ERROR');
  const key=(offset:number)=>createHash('sha256').update(`${s.id}:${limit}:${offset}`).digest('hex').slice(0,32);
  let offset=0;
  if(cursor!==null){offset=-1;for(let i=limit;i<s.ids.length;i+=limit)if(key(i)===cursor){offset=i;break;}if(offset<0)throw new Error('SNAPSHOT_EXPIRED');}
  const appids=s.ids.slice(offset,offset+limit);
  return {account_steam_id:steamID,snapshot_id:s.id,synchronized_at:s.time,total_count:s.ids.length,package_count:s.packages,offset,appids,next_cursor:offset+appids.length<s.ids.length?key(offset+limit):null};
 }
 catalogPage(steamID:string,limit:number,cursor:string|null):any {
  const page=this.page(steamID,limit,cursor),s=this.snapshot!;
  const {appids,...fields}=page;
  return {...fields,apps:s.apps.slice(page.offset,page.offset+limit),counts:s.counts,missing_names:s.missing_names};
 }
 allApps(steamID:string):any {
  this.page(steamID,32,null);const s=this.snapshot!;
  return {account_steam_id:steamID,snapshot_id:s.id,synchronized_at:s.time,total_count:s.ids.length,package_count:s.packages,
   apps:s.apps.map(a=>({...a})),counts:[...s.counts],missing_names:s.missing_names};
 }
 coverPath(steamID:string,appid:number):string {
  this.page(steamID,32,null);if(!this.snapshot!.ids.includes(appid))throw Error('AUTH_REQUIRED');
  return coverPath(this.client.picsCache.apps?.[appid]);
 }
 clear():void {this.snapshot=null;this.state='failed';}
}
