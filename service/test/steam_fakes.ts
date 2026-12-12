import {EventEmitter} from 'node:events';
import type {ClientTransport} from '../src/steam_client.ts';
export const account='76561198000000001';
export function syntheticToken(changes:Record<string,unknown>={}):string {
 const payload={iss:'steam',sub:account,aud:['web','client','derive'],exp:4102444800,...changes};
 return Buffer.from('{"alg":"synthetic-test-only"}').toString('base64url')+'.'+Buffer.from(JSON.stringify(payload)).toString('base64url')+'.synthetic-signature';
}
export class FakeClient extends EventEmitter implements ClientTransport {
 steamID:{getSteamID64():string}|null={getSteamID64:()=>account};
 details?:Parameters<ClientTransport['logOn']>[0];offCount=0;auto:boolean;
 constructor(auto=true){super();this.auto=auto;}
 logOn(details:Parameters<ClientTransport['logOn']>[0]) {this.details=details;if(this.auto)this.emit('loggedOn');}
 getOwnedApps():number[]{return [];}
 getOwnedPackages():number[]{return [];}
 picsCache:{packages:Record<string,{packageinfo?:{appids?:number[]}}>}={packages:{}};
 async readOwnPlaytime(_signal?:AbortSignal):Promise<any>{return {games:[]};}
 logOff(){++this.offCount;}
}
