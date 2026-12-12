"""Shared fake TLS server for the GOG tests (test_gog_auth, test_gog_library): a throwaway CA and one leaf for the
real GOG host names; the C harness connects to 127.0.0.1 (steam_test_connect_override) while SNI and hostname
verification keep the real names. Not a test module (no test_ prefix)."""
import json
import shutil
import socket
import ssl
import subprocess
import threading
import urllib.parse


def make_certs(work,hosts):
    openssl=shutil.which('openssl') or '/usr/bin/openssl'
    def run(*a):subprocess.run([openssl,*a],check=True,capture_output=True,cwd=work)
    run('ecparam','-name','prime256v1','-genkey','-noout','-out','ca.key')
    (work/'ca.ext').write_text('basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n')
    run('req','-new','-key','ca.key','-subj','/CN=PS5PCGL GOG test CA','-out','ca.csr')
    run('x509','-req','-in','ca.csr','-signkey','ca.key','-days','30','-sha256','-extfile','ca.ext','-out','ca.pem')
    for name,sans in [('leaf',','.join('DNS:'+h for h in hosts)),('wrong','DNS:www.example.org,DNS:gog.example')]:
        run('ecparam','-name','prime256v1','-genkey','-noout','-out',name+'.key')
        (work/(name+'.ext')).write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName='+sans+'\n')
        run('req','-new','-key',name+'.key','-subj','/CN='+sans.split(',')[0][4:],'-out',name+'.csr')
        run('x509','-req','-in',name+'.csr','-CA','ca.pem','-CAkey','ca.key','-set_serial',str(3000+len(name)),'-days','30','-sha256','-extfile',name+'.ext','-out',name+'.pem')


def trust_source(certs):
    return '#include <stddef.h>\nstatic const unsigned char pem[]='+json.dumps((certs/'ca.pem').read_text())+';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n'


def response(status=200,body=b'',headers=(),length=True,reason='OK'):
    if isinstance(body,(dict,list)):body=json.dumps(body).encode()
    if isinstance(body,str):body=body.encode()
    h=['HTTP/1.1 %d %s'%(status,reason),'Content-Type: application/json']+list(headers)
    if length:h.append('Content-Length: %d'%len(body))
    return ('\r\n'.join(h)+'\r\n\r\n').encode()+body


def reply(status=200,body=b'',headers=(),length=True):
    data=response(status,body,headers,length);return lambda tls,req:tls.sendall(data)


def read_request(tls):
    data=b''
    while b'\r\n\r\n' not in data:
        part=tls.recv(1)
        if not part:raise OSError('EOF')
        data+=part
        if len(data)>65536:raise OSError('request too long')
    return data


class Request:
    def __init__(self,raw):
        self.raw=raw;lines=raw.decode().split('\r\n');self.method,self.target,self.version=lines[0].split(' ')
        self.headers={}
        for line in lines[1:]:
            if line:k,_,v=line.partition(':');self.headers[k.strip().lower()]=v.strip()
        self.path,_,self.query_text=self.target.partition('?');self.host=self.headers.get('host')
        self.query=urllib.parse.parse_qs(self.query_text,keep_blank_values=True)
        self.pairs=urllib.parse.parse_qsl(self.query_text,keep_blank_values=True)


class FakeServer:
    """Sequential TLS connections on 127.0.0.1. handlers: list of handler(tls, request) used in order, or a single
    callable route(request) -> raw response bytes (None closes) used for every connection."""
    def __init__(self,certs,handlers,leaf='leaf'):
        self.sock=socket.socket();self.sock.bind(('127.0.0.1',0));self.sock.listen(16);self.sock.settimeout(0.2)
        self.port=self.sock.getsockname()[1];self.requests=[];self.sni=[];self.errors=[];self.stop=False
        if callable(handlers):
            route=handlers
            def handler(tls,req):
                data=route(req)
                if data:tls.sendall(data)
            self.handlers=None;self.route=handler
        else:self.handlers=list(handlers);self.route=None
        self.ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);self.ctx.load_cert_chain(certs/(leaf+'.pem'),certs/(leaf+'.key'))
        self.ctx.sni_callback=lambda s,name,c:self.sni.append(name)
        self.thread=threading.Thread(target=self.run,daemon=True);self.thread.start()

    def run(self):
        while not self.stop and (self.route or self.handlers):
            try:conn,_=self.sock.accept()
            except socket.timeout:continue
            except OSError:return
            handler=self.route or self.handlers.pop(0)
            try:
                conn.settimeout(5)
                with conn,self.ctx.wrap_socket(conn,server_side=True) as tls:
                    req=Request(read_request(tls));self.requests.append(req);handler(tls,req)
            except (OSError,ssl.SSLError):pass
            except Exception as e:self.errors.append(e)

    def close(self):
        self.stop=True;self.thread.join(8);self.sock.close();assert not self.thread.is_alive();assert not self.errors,self.errors
