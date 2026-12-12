import {readFileSync,closeSync,openSync,writeFileSync,unlinkSync,existsSync,lstatSync,chmodSync} from 'node:fs';
import {join,resolve} from 'node:path';
import net from 'node:net';
import {Pairings,privateDirectory,safeRead} from './pairing.ts';
import {createService} from './server.ts';
import {root} from './contract.ts';
import {SessionVault,KeychainBackend,VaultError} from './session_vault.ts';
import {safeEvent} from './safe_events.ts';
import {SteamQR} from './steam_qr.ts';
import {fileURLToPath} from 'node:url';
const base=fileURLToPath(root);
const directory=resolve(base,'.local/service');
const command=process.argv[2]??'serve';
const socketPath=join(directory,'admin.sock');
if(process.version!=='v22.23.2') throw new Error('Use pinned Node.js 22.23.2');
if(command!=='serve') {
  // Local-only administration: no HTTP endpoint can approve a device.
  const action=command==='approve'?'approve':command==='revoke-all'?'revoke-all':command==='status'?'status':['cm-drop','cm-reject'].includes(command)?command:'';
  if(!action || (action==='approve'&&!/^[1-9][0-9]{5}$/.test(process.argv[3]??''))) throw new Error('Usage: approve <TV-code> | revoke-all | status | cm-drop | cm-reject');
  const client=net.createConnection(socketPath);
  client.setTimeout(3000);client.on('timeout',()=>{client.destroy();process.exitCode=1;});
  client.on('connect',()=>client.end(JSON.stringify({action,code:action==='approve'?process.argv[3]:null})));
  client.on('data',b=>process.stdout.write(b));
  client.on('error',()=>{console.error('Serwis administracyjny niedostępny.');process.exitCode=1;});
} else {
  privateDirectory(directory);
  const lock=join(directory,'service.lock');
  if(existsSync(lock)) {
    const pid=Number(safeRead(lock).toString());if(!Number.isInteger(pid)||pid<=1) throw new Error('INVALID_LOCK');
    try {process.kill(pid,0);throw new Error('SERVICE_ALREADY_RUNNING');}
    catch(e) {if((e as NodeJS.ErrnoException).code!=='ESRCH') throw e;}
    unlinkSync(lock);
  }
  const fd=openSync(lock,'wx',0o600);writeFileSync(fd,String(process.pid));closeSync(fd);
  let vault:SessionVault|undefined;let qr:SteamQR|undefined;let admin:net.Server|undefined;const servers:ReturnType<typeof createService>[]=[];
  function cleanup() {qr?.close();for(const s of servers) s.closeAllConnections();for(const s of servers) s.close();admin?.close();}
  function releaseLock(){if(existsSync(socketPath))unlinkSync(socketPath);if(existsSync(lock))unlinkSync(lock);}
  try {
    if(existsSync(socketPath)) {const s=lstatSync(socketPath);if(!s.isSocket()||s.uid!==process.getuid!()) throw new Error('UNSAFE_SOCKET');unlinkSync(socketPath);}
    const config=JSON.parse(readFileSync(join(base,'config/network.json'),'utf8'));
    const host=config.host,ps5=process.env.PS5_HOST??'127.0.0.1';
    if(!/^10\.|^192\.168\.|^172\.(1[6-9]|2[0-9]|3[01])\.|^127\./.test(host)||net.isIPv4(host)===false||!net.isIPv4(ps5)) throw new Error('LAN_CONFIG_REQUIRED');
    const pairings=new Pairings(directory);
    const log=join(base,'logs',`service-node-${new Date().toISOString().replace(/[-:]/g,'').replace(/\.\d+Z/,'Z')}.jsonl`);
    const logFd=openSync(log,'wx',0o600);
    const event=(name:string,fields:Record<string,string|number>)=>{const safe=safeEvent(name,fields);if(!safe)return;writeFileSync(logFd,JSON.stringify({event:safe.event,...safe.fields,time:Date.now()})+'\n');console.log(safe.event,JSON.stringify(safe.fields));};
    try {vault=new SessionVault(await KeychainBackend.prepare(base),owner=>pairings.hasOwner(owner),event);}
    catch {const unavailable=async()=>{throw new VaultError();};vault=new SessionVault({read:unavailable,write:unavailable,delete:unavailable},owner=>pairings.hasOwner(owner),event);}
    qr=new SteamQR(event,undefined,{vault});await qr.restore();
    admin=net.createServer({allowHalfOpen:true},client=>{
      let data=Buffer.alloc(0);client.setTimeout(3000,()=>client.destroy());
      client.on('data',chunk=>{data=Buffer.concat([data,chunk]);if(data.length>256) client.destroy();});
      client.on('end',()=>{
        try {
          const req=JSON.parse(data.toString());let ok=false;
          if(req.action==='approve' && /^[1-9][0-9]{5}$/.test(req.code)) {ok=pairings.approve(req.code);event('pairing.approved',{ok:Number(ok)});}
          else if(req.action==='revoke-all') {pairings.revokeAll();qr?.clearSaved();ok=true;event('pairing.revoked_all',{});}
          else if(req.action==='status') ok=true;
          else if(process.argv.includes('--diagnostics')&&['cm-drop','cm-reject'].includes(req.action)){ok=qr?.diagnostic(req.action)??false;event('steam.diagnostic',{action:req.action==='cm-drop'?1:2,ok:Number(ok)});}
          client.end(JSON.stringify({ok,devices:pairings.count(),session_store:vault?.status()??'unavailable',session_state:qr?.connectionState()??'signed_out'})+'\n');
        } catch {client.end('{"ok":false}\n');}
      });
      client.on('error',()=>{});
    });
    // umask prevents the short interval between bind and chmod from exposing the admin socket.
    const previous=process.umask(0o077);await new Promise<void>((yes,no)=>{admin!.once('error',no);admin!.listen(socketPath,yes);});process.umask(previous);chmodSync(socketPath,0o600);
    for(const [kind,portKey,prefix] of [['trusted','port','server'],['untrusted','untrusted_port','untrusted'],['slow','slow_port','server']]) {
      const server=createService({host,port:config[portKey],cert:readFileSync(join(directory,prefix+'.pem')),key:safeRead(join(directory,prefix+'.key')),
        pairings,allowed:[host,ps5,'127.0.0.1'],event,fixtures:process.argv.includes('--fixtures'),kind,qr});
      servers.push(server);await new Promise<void>((yes,no)=>{server.once('error',no);server.listen(config[portKey],host,yes);});event('service.ready',{kind,host,port:config[portKey]});
    }
    console.log('Log serwisu: '+log);
    let stopping=false;
    for(const signal of ['SIGINT','SIGTERM'] as const)process.once(signal,()=>{
      if(stopping)return;stopping=true;cleanup();
      // Finish a pending atomic Keychain update before closing the logger.
      void vault?.flush().finally(()=>{releaseLock();closeSync(logFd);process.exit(0);});
    });
  } catch {cleanup();await vault?.flush();releaseLock();throw new Error('SERVICE_START_FAILED');}
}
