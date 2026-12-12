// Ownership stays the authority: metadata never adds or removes an entitlement.
export const catalogTypes=['game','dlc','tool','demo','other','unknown'] as const;
export type CatalogApp={appid:number,name:string|null,app_type:typeof catalogTypes[number],source_type:string|null};
export function catalogApp(appid:number,entry:any):CatalogApp {
 const common=entry?.appinfo?.common;
 let name:string|null=null;
 if(typeof common?.name==='string') {
  const clean=common.name.normalize('NFC').replace(/[\u0000-\u001f\u007f\ud800-\udfff]/gu,' ').replace(/\s+/gu,' ').trim();
  let bounded='';for(const c of clean){if(Buffer.byteLength(bounded+c)>256)break;bounded+=c;}
  if(bounded)name=bounded;
 }
 const raw=typeof common?.type==='string'?common.type.trim().toLowerCase():'';
 const source_type=/^[a-z0-9_]{1,48}$/.test(raw)?raw:null;
 const app_type=source_type===null||source_type==='unknown'?'unknown':
  source_type==='game'?'game':source_type==='dlc'?'dlc':source_type==='demo'?'demo':
  ['tool','server','dedicatedserver','config'].includes(source_type)?'tool':'other';
 return {appid,name,app_type,source_type};
}
