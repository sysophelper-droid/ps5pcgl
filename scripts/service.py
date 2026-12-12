#!/usr/bin/env python3
"""Local HTTPS diagnostics and optional synthetic contract service."""
from local_env import setting
import argparse
import http.server
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import ssl
import subprocess
import threading
import time
import urllib.parse

ROOT=Path(__file__).resolve().parent.parent
PRIVATE=ROOT/'.local/service'
CONFIG=ROOT/'config'


def handler_type(event, fixture_adapter=None):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version='HTTP/1.1'
        def log_message(self,*a): pass
        def do_GET(self):
            u=urllib.parse.urlsplit(self.path)
            if u.path != '/v1/health':
                if fixture_adapter is None:
                    self.send_error(404);return
                from contract_http import route
                status,body=route(self.path,fixture_adapter)
                self.send_response(status);self.send_header('Content-Type','application/json; charset=utf-8')
                self.send_header('Content-Length',str(len(body)));self.send_header('Cache-Control','no-store')
                self.send_header('Connection','close');self.end_headers()
                try:
                    self.wfile.write(body)
                    event('contract.sent',status=status,bytes=len(body),peer=self.client_address[0])
                except (OSError,ssl.SSLError):event('contract.client_closed')
                return
            q=urllib.parse.parse_qs(u.query);nonce=q.get('nonce',[''])[0]
            if not re.fullmatch('[0-9a-f]{32}',nonce):
                self.send_error(400);return
            if self.server.kind=='slow':event('health.delay_started',peer=self.client_address[0]);time.sleep(10)
            body=('PS5STEAM/1 '+nonce+' READY\n').encode('ascii')
            self.send_response(200);self.send_header('Content-Type','text/plain; charset=us-ascii')
            self.send_header('Content-Length',str(len(body)));self.send_header('Cache-Control','no-store')
            self.send_header('Connection','close');self.end_headers()
            try:self.wfile.write(body);event('health.sent',listener=self.server.kind,bytes=len(body),peer=self.client_address[0])
            except (OSError,ssl.SSLError):event('health.client_closed',listener=self.server.kind)
    return Handler


def setup(host):
    host=str(ipaddress.IPv4Address(host))
    PRIVATE.mkdir(parents=True,exist_ok=True,mode=0o700);PRIVATE.chmod(0o700)
    CONFIG.mkdir(exist_ok=True)
    def run(*args): subprocess.run(['openssl',*map(str,args)],check=True,capture_output=True)
    if not (PRIVATE/'ca.key').exists():
        for prefix in ['ca','bad-ca']:
            run('genpkey','-algorithm','EC','-pkeyopt','ec_paramgen_curve:P-256','-out',PRIVATE/(prefix+'.key'))
            run('req','-new','-x509','-sha256','-days','3650','-key',PRIVATE/(prefix+'.key'),
                '-subj','/CN=PS5Steam local '+prefix,'-addext','basicConstraints=critical,CA:TRUE,pathlen:0',
                '-addext','keyUsage=critical,keyCertSign,cRLSign','-out',PRIVATE/(prefix+'.pem'))
    old={}
    if (CONFIG/'network.json').exists(): old=json.loads((CONFIG/'network.json').read_text())
    if old.get('host')!=host or not (PRIVATE/'server.pem').exists():
        for prefix,ca in [('server','ca'),('untrusted','bad-ca')]:
            run('genpkey','-algorithm','EC','-pkeyopt','ec_paramgen_curve:P-256','-out',PRIVATE/(prefix+'.key'))
            run('req','-new','-key',PRIVATE/(prefix+'.key'),'-subj','/CN=PS5Steam LAN','-out',PRIVATE/(prefix+'.csr'))
            ext=PRIVATE/(prefix+'.ext')
            ext.write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName=IP:'+host+',IP:127.0.0.1,DNS:ps5steam.test\n')
            run('x509','-req','-sha256','-days','30','-in',PRIVATE/(prefix+'.csr'),'-CA',PRIVATE/(ca+'.pem'),
                '-CAkey',PRIVATE/(ca+'.key'),'-set_serial',str(secrets.randbits(159)),
                '-extfile',ext,'-out',PRIVATE/(prefix+'.pem'))
    for path in PRIVATE.iterdir(): path.chmod(0o600)
    (CONFIG/'server-ca.pem').write_bytes((PRIVATE/'ca.pem').read_bytes())
    config={'host':host,'tls_name':host,'dns_probe':'example.com','port':8443,'untrusted_port':8444,
            'slow_port':8445,'connect_timeout_ms':2000,'request_timeout_ms':5000}
    (CONFIG/'network.json').write_text(json.dumps(config,indent=2)+'\n')
    print('Publiczny certyfikat zaufania: '+str(CONFIG/'server-ca.pem'),flush=True)
    return config


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=['setup','serve'])
    parser.add_argument('--host',default=setting('LOG_HOST','127.0.0.1'))
    parser.add_argument('--ps5',default=setting('PS5_HOST'),required=not setting('PS5_HOST'))
    parser.add_argument('--fixtures',action='store_true',help='Udostepnij wylacznie syntetyczne dane kontraktu v1.')
    args=parser.parse_args();config=setup(args.host)
    if args.action=='setup': return
    allowed={str(ipaddress.IPv4Address(args.ps5)),config['host'],'127.0.0.1'}
    logs=ROOT/'logs';logs.mkdir(exist_ok=True)
    log=(logs/('service-'+time.strftime('%Y%m%dT%H%M%SZ',time.gmtime())+'.jsonl')).open('x')
    lock=threading.Lock()
    def event(name,**fields):
        with lock:
            log.write(json.dumps({'event':name,**fields,'time':time.time()})+'\n');log.flush()
        print(name,fields,flush=True)
    adapter=None
    if args.fixtures:
        from steam_adapter import FixtureSteamAdapter
        adapter=FixtureSteamAdapter()
    Handler=handler_type(event,adapter)
    class Server(http.server.ThreadingHTTPServer):
        daemon_threads=True
        def get_request(self):
            sock,address=self.socket.accept()
            if address[0] not in allowed: sock.close();raise OSError('peer not allowed')
            sock.settimeout(12)
            try: return self.context.wrap_socket(sock,server_side=True),address
            except (OSError,ssl.SSLError):
                sock.close();event('tls.rejected',listener=self.kind);raise OSError('TLS rejected')
    servers=[]
    for kind,key in [('trusted','port'),('untrusted','untrusted_port'),('slow','slow_port')]:
        server=Server((config['host'],config[key]),Handler);server.kind=kind
        context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version=ssl.TLSVersion.TLSv1_2
        prefix='untrusted' if kind=='untrusted' else 'server'
        context.load_cert_chain(PRIVATE/(prefix+'.pem'),PRIVATE/(prefix+'.key'));server.context=context
        threading.Thread(target=server.serve_forever,daemon=True).start();servers.append(server)
        event('service.ready',listener=kind,host=config['host'],port=config[key])
    print('Log serwisu: '+str(log.name),flush=True)
    try:
        while True: time.sleep(.25)
    except KeyboardInterrupt: pass
    finally:
        for server in servers: server.shutdown();server.server_close()
        log.close()


if __name__=='__main__': main()
