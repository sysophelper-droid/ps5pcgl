/* Test driver for the production server and Pairings, never used by make service. */
import {readFileSync} from 'node:fs';
import readline from 'node:readline';
import {Pairings} from '../service/src/pairing.ts';
import {createService} from '../service/src/server.ts';
import {root} from '../service/src/contract.ts';
const pairings=new Pairings(process.argv[2]);
const server=createService({host:'127.0.0.1',port:0,cert:readFileSync(new URL('.local/service/server.pem',root)),key:readFileSync(new URL('.local/service/server.key',root)),
 pairings,allowed:['127.0.0.1'],event:()=>{},fixtures:true});
server.listen(Number(process.argv[3]??0),'127.0.0.1',()=>console.log(JSON.stringify({port:(server.address() as {port:number}).port})));
readline.createInterface({input:process.stdin}).on('line',line=>{
 try {const command=JSON.parse(line);console.log(JSON.stringify({ok:pairings.approve(command.code)}));}catch {console.log('{"ok":false}');}
});
process.once('SIGTERM',()=>{server.closeAllConnections();server.close(()=>process.exit(0));});
