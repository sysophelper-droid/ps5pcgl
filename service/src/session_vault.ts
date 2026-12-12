import {spawn,execFile} from 'node:child_process';
import {promisify} from 'node:util';
import {createHash} from 'node:crypto';
import {readFileSync,lstatSync,chmodSync,writeFileSync,realpathSync} from 'node:fs';
import {join} from 'node:path';
import {privateDirectory,tokenPattern} from './pairing.ts';
import {clientRefreshToken} from './steam_client.ts';
import type {Event} from './server.ts';
const exec=promisify(execFile);
export type Credential={version:1,owner:string,steam_id:string,refresh_token:string};
export interface VaultBackend {read():Promise<unknown|null>;write(record:Credential):Promise<void>;delete():Promise<void>;}
export class VaultError extends Error {readonly status:number;constructor(status=1){super('KEYCHAIN_UNAVAILABLE');this.status=status;}}
export function validCredential(value:unknown):value is Credential {
 const r=value as Credential;
 return !!r&&typeof r==='object'&&Object.keys(r).sort().join(',')==='owner,refresh_token,steam_id,version'&&
  r.version===1&&typeof r.owner==='string'&&tokenPattern.test(r.owner)&&clientRefreshToken(r.refresh_token,r.steam_id);
}
const sha=(b:string|Buffer)=>createHash('sha256').update(b).digest('hex');
export class KeychainBackend implements VaultBackend {
 private binary:string;private scope:string;
 constructor(binary:string,scope:string) {if(!tokenPattern.test(scope))throw new VaultError();this.binary=binary;this.scope=scope;}
 static async prepare(base:string):Promise<KeychainBackend> {
  if(process.platform!=='darwin')throw new VaultError();
  const dir=join(base,'.toolchain/session-vault');privateDirectory(dir);
  const binary=join(dir,'ps5steam-keychain'),stamp=join(dir,'build.json');
  const source=join(base,'service/native/session_keychain.swift'),sourceHash=sha(readFileSync(source));
  let matched=false;
  try {const m=JSON.parse(readFileSync(stamp,'utf8')),s=lstatSync(binary);matched=s.isFile()&&!s.isSymbolicLink()&&s.uid===process.getuid!()&&(s.mode&0o022)===0&&m.source===sourceHash&&m.binary===sha(readFileSync(binary));}catch{}
  if(!matched) {
   try {
    await exec('/usr/bin/swiftc',['-O','-framework','Security',source,'-o',binary],{timeout:60000,maxBuffer:65536});
    await exec('/usr/bin/codesign',['--force','--sign','-','--identifier','org.ps5steam.session-vault',binary],{timeout:10000,maxBuffer:65536});
    chmodSync(binary,0o700);writeFileSync(stamp,JSON.stringify({source:sourceHash,binary:sha(readFileSync(binary))}),{mode:0o600});
   }catch{throw new VaultError();}
  }
  // Different projects / local CAs must not restore one another's credentials.
  const scope=sha(realpathSync(base)+'\0'+sha(readFileSync(join(base,'config/server-ca.pem'))));
  return new KeychainBackend(binary,scope);
 }
 private call(action:string,data?:Credential):Promise<any> {
  return new Promise((resolve,reject)=>{
   let output=Buffer.alloc(0),done=false;
   const child=spawn(this.binary,[],{stdio:['pipe','pipe','pipe'],env:{PATH:'/usr/bin:/bin'}});
   const finish=(error?:VaultError,result?:any)=>{if(done)return;done=true;clearTimeout(timer);output=Buffer.alloc(0);if(error)reject(error);else resolve(result);};
   const timer=setTimeout(()=>{child.kill('SIGKILL');finish(new VaultError());},5000);timer.unref();
   child.on('error',()=>finish(new VaultError()));child.stdin.on('error',()=>finish(new VaultError()));
   // Never relay stderr or include the child result in an exception / logger.
   child.stderr.resume();child.stdout.on('data',b=>{if(output.length+b.length>65536){child.kill('SIGKILL');finish(new VaultError());}else output=Buffer.concat([output,b]);});
   child.on('close',code=>{if(done)return;try{const r=JSON.parse(output.toString());if(code!==0||!Number.isInteger(r.status)||r.status!==0)throw new VaultError(Number.isInteger(r.status)?r.status:1);finish(undefined,r);}catch(e){finish(e instanceof VaultError?e:new VaultError());}});
   child.stdin.end(JSON.stringify({action,scope:this.scope,...(data?{data:Buffer.from(JSON.stringify(data)).toString('base64')}: {})}));
  });
 }
 async read():Promise<unknown|null> {const r=await this.call('read');if(r.data===null)return null;try{if(typeof r.data!=='string'||r.data.length>44000)throw 0;return JSON.parse(Buffer.from(r.data,'base64').toString('utf8'));}catch{throw new VaultError();}}
 async write(record:Credential):Promise<void> {await this.call('write',record);const r=await this.read();if(JSON.stringify(r)!==JSON.stringify(record))throw new VaultError();}
 async delete():Promise<void> {await this.call('delete');if(await this.read()!==null)throw new VaultError();}
}
// At most one Keychain operation is in flight. Newer desired state supersedes
// pending writes; a revoked/replaced epoch can never overwrite the new token.
export class SessionVault {
 private backend:VaultBackend;private allowed:(owner:string)=>boolean;private event:Event;
 private epoch=0;private revision=0;private applied=0;private desired:Credential|null=null;
 private worker:Promise<void>|null=null;private state='empty';private saved=false;
 constructor(backend:VaultBackend,allowed:(owner:string)=>boolean,event:Event){this.backend=backend;this.allowed=allowed;this.event=event;}
 status():string{return this.state;}
 async load():Promise<{epoch:number,record:Credential}|null> {
  try {
   const r=await this.backend.read();if(r===null){this.state='empty';return null;}
   if(!validCredential(r)||!this.allowed(r.owner)){this.event('session.discarded',{});this.forget();await this.flush();return null;}
   this.state='saved';this.saved=true;this.desired=r;this.event('session.loaded',{});
   return {epoch:++this.epoch,record:r};
  }catch(e){this.unavailable(e);return null;}
 }
 begin():number {this.forget();return this.epoch;}
 remember(epoch:number,record:Credential):void {
  if(epoch!==this.epoch||!validCredential(record)||!this.allowed(record.owner))return;
  if(this.state==='saved'&&this.desired&&JSON.stringify(this.desired)===JSON.stringify(record))return;
  this.desired={...record};this.revision++;this.state='saving';this.kick();
 }
 forget():void {this.epoch++;this.desired=null;this.revision++;this.state='clearing';this.kick();}
 forgetIf(epoch:number):void {if(epoch===this.epoch)this.forget();}
 private unavailable(e:unknown):void {this.state='unavailable';this.event('session.store_unavailable',{status:e instanceof VaultError?e.status:1});}
 private kick():void {
  if(this.worker)return;
  this.worker=Promise.resolve().then(async()=>{
   while(this.applied<this.revision) {
    const revision=this.revision,record=this.desired;
    try {
     if(record)await this.backend.write(record);else await this.backend.delete();
     this.event(record?(this.saved?'session.rotated':'session.saved'):'session.deleted',{});
     this.saved=record!==null;if(revision===this.revision)this.state=record?'saved':'empty';
    }catch(e){if(revision===this.revision)this.unavailable(e);}
    this.applied=revision;
   }
  }).finally(()=>{this.worker=null;if(this.applied<this.revision)this.kick();});
 }
 async eraseOwner(owner:string,knownCurrent=false):Promise<boolean> {
  // Callers block new logins while this is running. Invalidate the epoch before
  // waiting for any older queued write, so late CM events cannot resurrect it.
  if(knownCurrent||this.desired?.owner===owner)this.forget();
  await this.flush();
  try {
   const record=await this.backend.read();
   if(record===null){this.state='empty';return true;}
   if(typeof record!=='object'||typeof (record as any).owner!=='string'){this.unavailable(new VaultError());return false;}
   if((record as any).owner!==owner)return true;
   this.forget();await this.flush();
   if(await this.backend.read()!==null){this.unavailable(new VaultError());return false;}
   this.state='empty';return true;
  }catch(e){this.unavailable(e);return false;}
 }
 async flush():Promise<void>{while(this.worker)await this.worker;}
}
