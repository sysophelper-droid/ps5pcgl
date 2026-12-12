// Public Steam artwork only. Caller must authorize the AppID before every get,
// including cache hits. No console-supplied URL or credential reaches the CDN.
export const COVER_MAX_BYTES=1024*1024;
export function coverPath(info:unknown):string {
 const common=(info as any)?.appinfo?.common;
 const path=common?.library_assets_full?.library_capsule?.image?.english;
 return typeof path==='string'&&/^(?:[a-f0-9]{40}\/)?[a-zA-Z0-9_-]{1,80}\.(?:jpg|png)$/.test(path)?path:'library_600x900.jpg';
}
type Entry={body:Buffer|null,until:number};
export class Covers {
 private cache=new Map<string,Entry>();private bytes=0;private active=0;
 private fetcher:typeof fetch;private now:()=>number;
 constructor(fetcher:typeof fetch=fetch,now=()=>Date.now()){this.fetcher=fetcher;this.now=now;}
 async get(appid:number,path:string):Promise<Buffer|null> {
  if(!Number.isInteger(appid)||appid<1||appid>0xffffffff||! /^(?:[a-f0-9]{40}\/)?[a-zA-Z0-9_-]{1,80}\.(?:jpg|png)$/.test(path))throw Error('INVALID_REQUEST');
  const key=`${appid}/${path}`,old=this.cache.get(key);
  if(old&&old.until>this.now()){this.cache.delete(key);this.cache.set(key,old);return old.body;}
  if(old){this.bytes-=old.body?.length??0;this.cache.delete(key);}
  if(this.active>=2)throw Error('STEAM_UNAVAILABLE');
  ++this.active;let body:Buffer|null=null;
  const controller=new AbortController(),timer=setTimeout(()=>controller.abort(),3500);
  try {
   const r=await this.fetcher(`https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/${appid}/${path}`,{signal:controller.signal,redirect:'error',headers:{'Accept':'image/jpeg, image/png'}});
   const length=r.headers.get('content-length'),type=r.headers.get('content-type')?.split(';')[0];
   if(r.status!==200||!['image/jpeg','image/png'].includes(type??'')||(length!==null&&(!/^[0-9]{1,9}$/.test(length)||Number(length)>COVER_MAX_BYTES))){await r.body?.cancel();return null;}
   const reader=r.body?.getReader();if(!reader)return null;
   const parts:Uint8Array[]=[];let size=0;
   for(;;){const {done,value}=await reader.read();if(done)break;size+=value.length;if(size>COVER_MAX_BYTES){await reader.cancel();return null;}parts.push(value);}
   if(size&&(!length||Number(length)===size))body=Buffer.concat(parts);
   return body;
  }catch{return null;}
  finally {
   clearTimeout(timer);--this.active;
   // A concurrent fetch of the same key may have stored it already: replace, never double count.
   const stored=this.cache.get(key);if(stored){this.bytes-=stored.body?.length??0;this.cache.delete(key);}
   this.cache.set(key,{body,until:this.now()+(body?600000:30000)});this.bytes+=body?.length??0;
   while(this.cache.size>0&&(this.cache.size>32||this.bytes>8*COVER_MAX_BYTES)){const k=this.cache.keys().next().value!;this.bytes-=this.cache.get(k)?.body?.length??0;this.cache.delete(k);}
  }
 }
 stats(){return {entries:this.cache.size,bytes:this.bytes,active:this.active};}
}
