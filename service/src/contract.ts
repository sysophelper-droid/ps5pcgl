import {readFileSync} from 'node:fs';
import {Ajv2020} from 'ajv/dist/2020.js';
export const root = new URL('../../', import.meta.url);
const read = (name: string) => JSON.parse(readFileSync(new URL(name,root),'utf8'));
export const limits = read('contract/limits.json');
export const enums = read('contract/enums.json');
const validator = new Ajv2020({strict:true}).compile(read('contract/v1.schema.json'));
export type Message = {api_version:1,request_id:string,source:'fixture'|'steam',kind:string,data:any};
export function encode(message: Message): Buffer {
  if (!validator(message)) throw new Error('INVALID_DTO');
  function walk(value: any): void {
    if (typeof value==='string' && (/[\u0000-\u001f\u007f\ud800-\udfff]/u.test(value))) throw new Error('INVALID_DTO');
    if (value && typeof value==='object') for (const [key,v] of Object.entries(value)) {
      if ((key==='steam_id'||key==='account_steam_id') && v!==null && (typeof v!=='string'||BigInt(v)>18446744073709551615n)) throw new Error('INVALID_DTO');
      if (key==='name' && v!==null && (typeof v!=='string'||Buffer.byteLength(v)>256||/^ *$/.test(v))) throw new Error('INVALID_DTO');
      if (key==='challenge_uri' && v!==null && (typeof v!=='string'||Buffer.byteLength(v)>2048||!v.startsWith('https://'))) throw new Error('INVALID_DTO');
      walk(v);
    }
  }
  walk(message);
  if(message.kind==='library_page') {
    const d=message.data;let last=0;
    for(const game of d.games) {if(game.appid<=last) throw new Error('INVALID_DTO');last=game.appid;}
    if(d.total_count<d.games.length || (!d.games.length && (d.total_count!==0||d.next_cursor!==null)) ||
       (d.next_cursor!==null && d.total_count<=d.games.length)) throw new Error('INVALID_DTO');
  }
  if(message.kind==='catalog_page'||message.kind==='playtime_page') {
    const d=message.data,ids=d.apps.map((a:any)=>a.appid),counts=[0,0,0,0,0,0];
    for(const app of d.apps) {
      if(app.name!==null&&(!app.name.trim()||Buffer.byteLength(app.name)>256))throw new Error('INVALID_DTO');
      const type=['game','dlc','tool','demo','other','unknown'].indexOf(app.app_type);counts[type]++;
    }
    if(ids.some((id:number,i:number)=>i>0&&id<=ids[i-1])||d.offset+ids.length>d.total_count||
      (d.total_count>0&&!ids.length)||(d.total_count===0&&d.offset!==0)||
      (d.next_cursor!==null)!==(d.offset+ids.length<d.total_count)||
      d.counts.reduce((a:number,b:number)=>a+b,0)!==d.total_count||d.missing_names>d.total_count||
      counts.some((n,i)=>n>d.counts[i])||d.apps.filter((a:any)=>a.name===null).length>d.missing_names)throw new Error('INVALID_DTO');
  }
  if(message.kind==='playtime_page') {
    const d=message.data,[known,zero,missing]=d.playtime_counts,apps=d.apps;
    if(known+missing!==d.total_count||zero>known||
       (d.playtime_status==='ready')!==(d.playtime_synced_at!==null)||
       (d.playtime_status==='unavailable'&&known!==0)||
       apps.filter((a:any)=>a.playtime_minutes!==null).length>known||
       apps.filter((a:any)=>a.playtime_minutes===0).length>zero||
       apps.filter((a:any)=>a.playtime_minutes===null).length>missing)throw new Error('INVALID_DTO');
  }
  if(message.kind==='licenses_page') {
    const d=message.data,ids=d.appids;
    if(ids.some((id:number,i:number)=>i>0&&id<=ids[i-1])||d.offset+ids.length>d.total_count||
       (d.total_count>0&&!ids.length)||(d.total_count===0&&d.offset!==0)||
       (d.next_cursor!==null)!==(d.offset+ids.length<d.total_count))throw new Error('INVALID_DTO');
  }
  if(message.kind==='auth') {
    const d=message.data,template=fixture('auth-'+d.state,'0'.repeat(32)).data;
    for(const key of ['attempt_id','steam_id','challenge_uri','expires_at','poll_after_ms']) {
      if((d[key]===null)!==(template[key]===null)) throw new Error('INVALID_DTO');
    }
  }
  if(message.kind==='error') {
    const retry=['RATE_LIMITED','STEAM_UNAVAILABLE'].includes(message.data.code);
    if(retry!==(message.data.retry_after_ms!==null)) throw new Error('INVALID_DTO');
  }
  const bytes=Buffer.from(JSON.stringify(message));
  if(bytes.length>limits.max_body_bytes) throw new Error('INVALID_DTO');
  return bytes;
}
export function message(kind:string,data:any,request_id:string,source:'fixture'|'steam'='steam'):Message {
  return {api_version:1,request_id,source,kind,data};
}
export function error(code:string,request_id:string,retryAfterMs=1000):Message {
  return message('error',{code,retry_after_ms:code==='RATE_LIMITED'||code==='STEAM_UNAVAILABLE'?retryAfterMs:null},request_id);
}
export function fixture(name:string,request_id:string):Message {
  const value=read(`contract/fixtures/${name}.json`);value.request_id=request_id;return value;
}
export interface SteamAdapter {
  source:'fixture'|'steam';
  session():Promise<any>;
  libraryPage(limit:number,cursor:string|null):Promise<any>;
}
export class SignedOutAdapter implements SteamAdapter {
  source='steam' as const;
  async session() {return fixture('auth-signed_out','0'.repeat(32)).data;}
  async libraryPage():Promise<any> {throw new Error('AUTH_REQUIRED');}
}
