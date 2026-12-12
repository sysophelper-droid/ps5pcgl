import {RequestBudget} from './request_budget.ts';
import {Covers} from './covers.ts';
import https from 'node:https';
import type {Socket} from 'node:net';
import type {IncomingMessage,ServerResponse} from 'node:http';
import {Pairings,tokenPattern,digest} from './pairing.ts';
import {encode,error,message,fixture,enums,root,SignedOutAdapter} from './contract.ts';
import type {SteamAdapter} from './contract.ts';
import {createHash} from 'node:crypto';
import {QRFailure} from './steam_qr.ts';
import type {SteamQR} from './steam_qr.ts';
export type Event=(name:string,fields:Record<string,string|number>)=>void;
export type Options={host:string,port:number,cert:Buffer,key:Buffer,pairings:Pairings,allowed:string[],event:Event,fixtures?:boolean,adapter?:SteamAdapter,kind?:string,qr?:SteamQR,covers?:Covers};
export function createService(o:Options):https.Server {
  const adapter=o.adapter??new SignedOutAdapter();const budget=new RequestBudget();const covers=o.covers??new Covers();
  const server=https.createServer({cert:o.cert,key:o.key,minVersion:'TLSv1.2',maxHeaderSize:4096},async(req,res)=>{
    const peer=req.socket.remoteAddress??'';
    function send(status:number,body:Buffer,type='application/json; charset=utf-8') {
      res.writeHead(status,{'Content-Length':body.length,'Content-Type':type,'Cache-Control':'no-store','Connection':'close','X-Content-Type-Options':'nosniff'});
      res.end(body);o.event('api.response',{status,bytes:body.length});
    }
    let id='0'.repeat(32);
    const fail=(code:string,retryAfterMs=1000)=>send(enums.error_http_status[code]??500,encode(error(code,id,retryAfterMs)));
    try {
      // Close every request after one response, never log request paths, headers or bodies.
      if(!o.allowed.includes(peer)) {res.destroy();o.event('api.peer_rejected',{});return;}
      if(req.headers.origin!==undefined) {fail('INVALID_REQUEST');return;}
      if(!req.url||Buffer.byteLength(req.url)>1024||!req.url.startsWith('/')) {fail('INVALID_REQUEST');return;}
      const u=new URL(req.url,'https://local.invalid');
      const auth=req.headers.authorization;
      const count=req.rawHeaders.filter((_,i)=>i%2===0).filter(h=>h.toLowerCase()==='authorization').length;
      const token=typeof auth==='string'&&count===1&&/^Bearer [0-9a-f]{64}$/.test(auth)?auth.slice(7):'';
      const authorized=o.pairings.authorized(token);
      const transfer=authorized&&req.method==='GET'&&['/v1/licenses','/v1/catalog','/v1/playtime','/v1/covers'].includes(u.pathname);
      const retryAfter=budget.take(transfer);
      if(u.pathname==='/v1/health') {
        if(retryAfter){res.destroy();return;}
        const nonce=u.searchParams.get('nonce');
        if(req.method!=='GET'||!nonce||!/^[0-9a-f]{32}$/.test(nonce)) {fail('INVALID_REQUEST');return;}
        if(o.kind==='slow') await new Promise(r=>setTimeout(r,10000));
        send(200,Buffer.from(`PS5STEAM/1 ${nonce} READY\n`),'text/plain; charset=us-ascii');return;
      }
      const values=[...u.searchParams];
      if(values.some(([k])=>u.searchParams.getAll(k).length!==1)) {fail('INVALID_REQUEST');return;}
      const candidate=u.searchParams.get('request_id');
      if(!candidate||!/^[0-9a-f]{32}$/.test(candidate)) {fail('INVALID_REQUEST');return;}id=candidate;
      if(retryAfter) {fail('RATE_LIMITED',retryAfter);return;}
      // No request bodies or transfer coding are accepted by these bootstrap routes.
      if(req.headers['transfer-encoding']!==undefined || (req.headers['content-length']!==undefined && req.headers['content-length']!=='0')) {fail('INVALID_REQUEST');return;}
      if(u.pathname==='/v1/session/logout') {
        if(req.method!=='POST'||values.length!==1||!o.qr){fail('INVALID_REQUEST');return;}
        if(!tokenPattern.test(token)){fail('PAIRING_REQUIRED');return;}
        // Idempotent even after its key is revoked (e.g. response lost). An
        // unknown valid-format key can only revoke itself and sees signed_out.
        const data=await o.qr.logoutOwner(digest(token),()=>o.pairings.revoke(token));
        send(200,encode(message('auth',data,id)));return;
      }
      if(u.pathname==='/v1/pairings' || u.pathname==='/v1/pairings/revoke') {
        if(req.method!=='POST'||values.length!==1||!tokenPattern.test(token)) {fail('INVALID_REQUEST');return;}
        let text:string;
        if(u.pathname.endsWith('/revoke')) {if(o.qr)await o.qr.logoutOwner(digest(token),()=>o.pairings.revoke(token));else o.pairings.revoke(token);text='REVOKED';o.event('pairing.revoked',{});}
        else {const result=o.pairings.start(token);text=result.state==='paired'?'PAIRED':`PENDING ${result.code}`;o.event('pairing.started',{});}
        send(200,Buffer.from(`PS5PAIR/1 ${id} ${text}\n`),'text/plain; charset=us-ascii');return;
      }
      if(o.fixtures && u.pathname.startsWith('/v1/fixtures/')) {
        if(req.method!=='GET') {fail('INVALID_REQUEST');return;}
        if(u.pathname==='/v1/fixtures/library') {
          if(values.some(([k])=>!['request_id','limit','cursor'].includes(k))) {fail('INVALID_REQUEST');return;}
          const raw=u.searchParams.get('limit')??'32';const limit=Number(raw);
          const data=fixture('library',id).data;
          if(!/^[1-9][0-9]?$/.test(raw)||limit>32) {fail('INVALID_REQUEST');return;}
          const cursor=u.searchParams.get('cursor');let offset=0;
          const key=(i:number)=>createHash('sha256').update(`${data.snapshot_id}:${limit}:${i}`).digest('hex').slice(0,32);
          if(cursor!==null) {offset=-1;for(let i=limit;i<data.games.length;i+=limit) if(key(i)===cursor) offset=i;if(offset<0) {fail('INVALID_CURSOR');return;}}
          const games=data.games;data.games=games.slice(offset,offset+limit);data.next_cursor=offset+limit<games.length?key(offset+limit):null;
          send(200,encode(message('library_page',data,id,'fixture')));return;
        }
        if(u.pathname==='/v1/fixtures/auth' && values.length===2 && enums.auth_states.includes(u.searchParams.get('state'))) {
          send(200,encode(fixture('auth-'+u.searchParams.get('state'),id)));return;
        }
        fail('INVALID_REQUEST');return;
      }
      // Every non-public route passes this gate before any adapter call, even unknown/versioned paths.
      if(!authorized) {o.event('access.denied',{});fail('PAIRING_REQUIRED');return;}
      o.event('access.allowed',{});
      if(!u.pathname.startsWith('/v1/')) {fail('UNSUPPORTED_VERSION');return;}
      if(['/v1/auth/qr','/v1/auth','/v1/auth/cancel'].includes(u.pathname)) {
        const attempt=u.searchParams.get('attempt_id');
        if(!o.qr || values.length!==2 || !attempt || !/^[0-9a-f]{32}$/.test(attempt) ||
           req.method!==(u.pathname==='/v1/auth'?'GET':'POST')) {fail('INVALID_REQUEST');return;}
        const owner=digest(token);
        const data=u.pathname==='/v1/auth/qr'?o.qr.start(owner,attempt):u.pathname==='/v1/auth'?o.qr.poll(owner,attempt):o.qr.cancel(owner,attempt);
        send(200,encode(message('auth',data,id)));return;
      }
      if(u.pathname==='/v1/session/retry'||u.pathname==='/v1/session/cancel') {
        if(!o.qr||req.method!=='POST'||values.length!==1){fail('INVALID_REQUEST');return;}
        send(200,encode(message('auth',u.pathname.endsWith('/cancel')?o.qr.cancelSession(digest(token)):o.qr.retry(digest(token)),id)));return;
      }
      if(u.pathname==='/v1/covers') {
        const raw=u.searchParams.get('appid')??'';
        if(req.method!=='GET'||values.length!==2||!o.qr||!/^[1-9][0-9]{0,9}$/.test(raw)||Number(raw)>0xffffffff){fail('INVALID_REQUEST');return;}
        const appid=Number(raw),owner=digest(token),path=o.qr.coverPath(owner,appid);
        const body=await covers.get(appid,path);
        // Recheck ownership/session after the asynchronous fetch, before publishing.
        if(!o.pairings.authorized(token)||o.qr.coverPath(owner,appid)!==path){fail('AUTH_REQUIRED');return;}
        if(!body){send(404,Buffer.alloc(0),'application/octet-stream');return;}
        send(200,Buffer.concat([Buffer.from(`PS5COVER/1 ${id} ${appid}\n`),body]),'application/octet-stream');return;
      }
      if(u.pathname==='/v1/playtime') {
        if(!o.qr||!['GET','POST'].includes(req.method??'')||values.some(([k])=>!['request_id','limit','cursor'].includes(k))){fail('INVALID_REQUEST');return;}
        const raw=u.searchParams.get('limit')??'32',cursor=u.searchParams.get('cursor');
        if(!/^[1-9][0-9]?$/.test(raw)||Number(raw)>32||(cursor!==null&&!/^[0-9a-f]{32}$/.test(cursor))||(req.method==='POST'&&cursor!==null)){fail('INVALID_REQUEST');return;}
        send(200,encode(message('playtime_page',o.qr.playtimePage(digest(token),Number(raw),cursor,req.method==='POST'),id)));return;
      }
      if(req.method!=='GET') {fail('INVALID_REQUEST');return;}
      if(u.pathname==='/v1/session' && values.length===1) {
        send(200,encode(message('auth',o.qr?o.qr.status(digest(token)):await adapter.session(),id,adapter.source)));return;
      }
      if(u.pathname==='/v1/licenses'||u.pathname==='/v1/catalog') {
        if(!o.qr||values.some(([k])=>!['request_id','limit','cursor'].includes(k))) {fail('INVALID_REQUEST');return;}
        const raw=u.searchParams.get('limit')??'32',cursor=u.searchParams.get('cursor');
        if(!/^[1-9][0-9]?$/.test(raw)||Number(raw)>32||(cursor!==null&&!/^[0-9a-f]{32}$/.test(cursor))) {fail('INVALID_REQUEST');return;}
        send(200,encode(message(u.pathname==='/v1/catalog'?'catalog_page':'licenses_page',u.pathname==='/v1/catalog'?o.qr.catalogPage(digest(token),Number(raw),cursor):o.qr.licensesPage(digest(token),Number(raw),cursor),id)));return;
      }
      if(u.pathname==='/v1/library') {
        if(values.some(([k])=>!['request_id','limit','cursor'].includes(k))) {fail('INVALID_REQUEST');return;}
        const raw=u.searchParams.get('limit')??'32';const cursor=u.searchParams.get('cursor');
        if(!/^[1-9][0-9]?$/.test(raw)||Number(raw)>32||(cursor!==null&&!/^[0-9a-f]{32}$/.test(cursor))) {fail('INVALID_REQUEST');return;}
        send(200,encode(message('library_page',await adapter.libraryPage(Number(raw),cursor),id,adapter.source)));return;
      }
      fail('INVALID_REQUEST');
    } catch(e) {
      if(!res.headersSent && e instanceof QRFailure) fail(e.message,e.retryAfterMs);
      else if(!res.headersSent) fail(e instanceof Error && ['AUTH_REQUIRED','RATE_LIMITED','INVALID_REQUEST','STALE_ATTEMPT','STEAM_UNAVAILABLE','LIMIT_EXCEEDED','SNAPSHOT_EXPIRED'].includes(e.message)?e.message:'INTERNAL_ERROR');
      else res.destroy();
    }
  });
  server.headersTimeout=5000;server.requestTimeout=5000;server.timeout=6000;server.keepAliveTimeout=1;server.maxRequestsPerSocket=1;server.maxHeadersCount=32;
  server.on('tlsClientError',()=>o.event('tls.rejected',{}));
  server.on('clientError',(_,socket)=>socket.destroy());
  server.on('connection',socket=>{if(!o.allowed.includes((socket as Socket).remoteAddress??'')) socket.destroy();});
  return server;
}
