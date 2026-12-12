// Central log boundary: never accept caller-controlled string fields, IDs,
// credentials, URLs or errors. Unknown events/fields are dropped, not echoed.
const fields:Record<string,string[]>={
 'steam.client_failure':['kind','result'],
 'steam.recovery_attempt':['attempt'],'steam.recovery_wait':['retry','delay_ms','limited'],'steam.recovery_exhausted':['attempts'],'steam.diagnostic':['action','ok'],
 'api.response':['status','bytes'],'service.ready':['kind','host','port'],
 'pairing.approved':['ok'],'steam.qr_state':['state'],
 'steam.client_state':['state'],'steam.client_ready':['identity_match','individual'],
 'steam.ownership_ready':['apps','packages'],'steam.ownership_failed':['stage'],
 'steam.catalog_ready':['game','dlc','other','tool','demo','unknown','missing_names'],
 'steam.playtime_error':['stage','result'],'steam.playtime_ready':['known','zero','missing'],
 'steam.playtime_unavailable':['known','zero','missing'],'session.store_unavailable':['status']
};
const empty=new Set(['api.peer_rejected','pairing.revoked','pairing.revoked_all','pairing.started','access.denied','access.allowed','tls.rejected',
 'steam.qr_replaced','steam.qr_scanned','steam.qr_authenticated','steam.qr_started','steam.qr_ready','steam.client_identity_rejected','steam.client_connecting',
 'steam.ownership_loading','steam.playtime_loading','session.discarded','session.loaded','session.saved','session.rotated','session.deleted','session.restore_started','session.restore_ready','steam.recovery_stable','session.logout_started','session.logout_complete','session.logout_incomplete']);
export function safeEvent(name:string,input:Record<string,string|number>):{event:string,fields:Record<string,string|number>}|null {
 if(!empty.has(name)&&!Object.hasOwn(fields,name))return null;
 const result:Record<string,string|number>={};
 for(const key of fields[name]??[]) {
  const value=input[key];
  if(typeof value==='number'&&Number.isSafeInteger(value)&&Math.abs(value)<=0xffffffff)result[key]=value;
  else if(name==='service.ready'&&key==='kind'&&['trusted','untrusted','slow'].includes(String(value)))result[key]=value;
  else if(name==='service.ready'&&key==='host'&&typeof value==='string'&&/^(?:\d{1,3}\.){3}\d{1,3}$/.test(value))result[key]=value;
 }
 return {event:name,fields:result};
}
