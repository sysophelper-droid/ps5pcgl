import {constants as F, closeSync, existsSync, fstatSync, fsyncSync, lstatSync, mkdirSync, openSync, readFileSync, renameSync, unlinkSync, writeFileSync} from 'node:fs';
import {createHash, randomInt, timingSafeEqual} from 'node:crypto';
import {join} from 'node:path';
export const tokenPattern=/^[0-9a-f]{64}$/;
export const digest=(token:string)=>createHash('sha256').update(token).digest('hex');
const equal=(a:string,b:string)=>a.length===b.length && timingSafeEqual(Buffer.from(a),Buffer.from(b));
export function privateDirectory(path:string):void {
  mkdirSync(path,{mode:0o700,recursive:true});
  const s=lstatSync(path);
  if(!s.isDirectory()||s.isSymbolicLink()||(s.mode&0o777)!==0o700||s.uid!==process.getuid!()) throw new Error('UNSAFE_DIRECTORY');
}
export function safeRead(path:string):Buffer {
  const fd=openSync(path,F.O_RDONLY|F.O_NOFOLLOW);
  try {const s=fstatSync(fd);if(!s.isFile()||s.nlink!==1||(s.mode&0o777)!==0o600||s.uid!==process.getuid!()||s.size>65536) throw new Error('UNSAFE_FILE');return readFileSync(fd);}
  finally {closeSync(fd);}
}
export function atomicWrite(path:string,bytes:Buffer):void {
  if(existsSync(path)) safeRead(path);
  const tmp=path+'.tmp';
  // A previous interrupted write must be a private regular file before cleanup.
  if(existsSync(tmp)) {safeRead(tmp);unlinkSync(tmp);}
  const fd=openSync(tmp,F.O_WRONLY|F.O_CREAT|F.O_EXCL|F.O_NOFOLLOW,0o600);
  try {writeFileSync(fd,bytes);fsyncSync(fd);} finally {closeSync(fd);}
  renameSync(tmp,path);
  const dir=openSync(join(path,'..'),F.O_RDONLY);try {fsyncSync(dir);} finally {closeSync(dir);}
}
type Pending={hash:string,code:string,expires:number};
export class Pairings {
  readonly path:string;
  private approved:string[]=[];
  private pending:Pending[]=[];
  private starts:number[]=[];
  private now:()=>number;
  constructor(directory:string, now=()=>Date.now()) {
    privateDirectory(directory);this.path=join(directory,'devices.json');this.now=now;
    if(existsSync(this.path)) {
      const state=JSON.parse(safeRead(this.path).toString());
      if(Object.keys(state).sort().join(',')!=='devices,version'||state.version!==1||!Array.isArray(state.devices)||state.devices.length>8||
         !state.devices.every((x:any)=>typeof x==='string'&&tokenPattern.test(x))||new Set(state.devices).size!==state.devices.length) throw new Error('INVALID_STATE');
      this.approved=state.devices;
    }
  }
  private persist(devices:string[]) {atomicWrite(this.path,Buffer.from(JSON.stringify({version:1,devices})));this.approved=devices;}
  private expire() {this.pending=this.pending.filter(p=>p.expires>this.now());}
  authorized(token:string):boolean {return tokenPattern.test(token)&&this.approved.some(h=>equal(h,digest(token)));}
  start(token:string):{state:'paired'|'pending',code?:string} {
    if(!tokenPattern.test(token)) throw new Error('INVALID_REQUEST');
    if(this.authorized(token)) return {state:'paired'};
    this.expire();const hash=digest(token);const prior=this.pending.find(p=>equal(p.hash,hash));
    if(prior) return {state:'pending',code:prior.code};
    this.starts=this.starts.filter(t=>t>this.now()-60000);
    if(this.starts.length>=6||this.pending.length>=8||this.approved.length>=8) throw new Error('RATE_LIMITED');
    this.starts.push(this.now());let code:string;
    do {code=String(randomInt(100000,1000000));} while(this.pending.some(p=>p.code===code));
    this.pending.push({hash,code,expires:this.now()+120000});return {state:'pending',code};
  }
  approve(code:string):boolean {
    this.expire();const index=this.pending.findIndex(p=>equal(p.code,code));
    if(index<0||this.approved.length>=8) return false;
    this.persist([...this.approved,this.pending[index].hash]);this.pending.splice(index,1);return true;
  }
  revoke(token:string):void {
    if(!tokenPattern.test(token)) throw new Error('INVALID_REQUEST');
    const h=digest(token);this.persist(this.approved.filter(x=>!equal(x,h)));this.pending=this.pending.filter(x=>!equal(x.hash,h));
  }
  revokeAll():void {this.persist([]);this.pending=[];}
  hasOwner(hash:string):boolean {return tokenPattern.test(hash)&&this.approved.some(h=>equal(h,hash));}
  count():number {return this.approved.length;}
}
