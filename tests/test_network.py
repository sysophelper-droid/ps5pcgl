import datetime
import json
from pathlib import Path
import re
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps


class Listener:
    def __init__(self,cert,key):
        self.context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.load_cert_chain(cert,key)
        self.socket=socket.socket();self.socket.bind(('127.0.0.1',0));self.port=self.socket.getsockname()[1]
        self.socket.listen();self.socket.settimeout(.1);self.stop=False;self.mode='good';self.requests=0
        self.thread=threading.Thread(target=self.accept,daemon=True);self.thread.start()

    def accept(self):
        while not self.stop:
            try: conn,_=self.socket.accept()
            except socket.timeout: continue
            except OSError: break
            threading.Thread(target=self.handle,args=(conn,),daemon=True).start()

    def handle(self,conn):
        try:
            conn.settimeout(5)
            with self.context.wrap_socket(conn,server_side=True) as tls:
                request=b''
                while b'\r\n\r\n' not in request:
                    chunk=tls.recv(1024)
                    if not chunk:return
                    request+=chunk
                self.requests+=1
                nonce=re.search(rb'nonce=([0-9a-f]{32})',request).group(1)
                if self.mode=='slow':time.sleep(3)
                body=b'PS5STEAM/1 '+nonce+b' READY\n'
                if self.mode=='wrong_nonce':body=b'PS5STEAM/1 '+b'0'*32+b' READY\n'
                headers=b'HTTP/1.1 200 OK\r\nContent-Length: '+str(len(body)).encode()+b'\r\n'
                if self.mode=='duplicate_length':headers+=b'Content-Length: '+str(len(body)).encode()+b'\r\n'
                if self.mode=='redirect':headers=b'HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1/\r\nContent-Length: 0\r\n';body=b''
                if self.mode=='oversized':headers+=b'X-Padding: '+b'a'*3000+b'\r\n'
                tls.sendall(headers+b'Connection: close\r\n\r\n'+body)
        except (OSError,ssl.SSLError,AttributeError):conn.close()

    def close(self):self.stop=True;self.socket.close();self.thread.join(timeout=1)


class NetworkTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.work=Path(cls.tmp.name)
        subprocess.run([sys.executable,str(ROOT/'scripts/service.py'),'setup'],check=True,capture_output=True)
        private=ROOT/'.local/service'
        cls.good=Listener(private/'server.pem',private/'server.key')
        cls.bad=Listener(private/'untrusted.pem',private/'untrusted.key')
        cls.slow=Listener(private/'server.pem',private/'server.key');cls.slow.mode='slow'
        cls.default_context=cls.good.context
        cls.invalid_contexts={}
        for kind,san,days in [('name','DNS:wrong.invalid','1'),('expired','IP:127.0.0.1','-1')]:
            key=cls.work/(kind+'.key');csr=cls.work/(kind+'.csr');cert=cls.work/(kind+'.pem');ext=cls.work/(kind+'.ext')
            def openssl(*args): subprocess.run(['openssl',*map(str,args)],check=True,capture_output=True)
            openssl('genpkey','-algorithm','EC','-pkeyopt','ec_paramgen_curve:P-256','-out',key)
            openssl('req','-new','-key',key,'-subj','/CN=wrong.invalid','-out',csr)
            ext.write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName='+san+'\n')
            if kind=='expired':
                (cls.work/'index').write_text('');(cls.work/'serial').write_text('1000\n');(cls.work/'certs').mkdir()
                ca_config=cls.work/'ca.cnf'
                ca_config.write_text('[ca]\ndefault_ca=local\n[local]\ndatabase='+str(cls.work/'index')+
                    '\nnew_certs_dir='+str(cls.work/'certs')+'\nserial='+str(cls.work/'serial')+
                    '\ncertificate='+str(private/'ca.pem')+'\nprivate_key='+str(private/'ca.key')+
                    '\ndefault_md=sha256\npolicy=policy\nx509_extensions=leaf\n[policy]\ncommonName=supplied\n[leaf]\n'+ext.read_text())
                openssl('ca','-batch','-notext','-config',ca_config,'-in',csr,'-out',cert,
                        '-startdate','20000101000000Z','-enddate','20000102000000Z')
            else:
                openssl('x509','-req','-in',csr,'-CA',private/'ca.pem','-CAkey',private/'ca.key',
                        '-set_serial','123'+str(len(kind)),'-days',days,'-sha256','-extfile',ext,'-out',cert)
            context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);context.load_cert_chain(cert,key);cls.invalid_contexts[kind]=context
        ca=(ROOT/'config/server-ca.pem').read_text()
        config={
            'SERVICE_HOST':'127.0.0.1','TLS_NAME':'127.0.0.1','DNS_PROBE':'localhost','SERVICE_CA':ca,
            'SERVICE_PORT':cls.good.port,'UNTRUSTED_PORT':cls.bad.port,'SLOW_PORT':cls.slow.port,
            'CONNECT_TIMEOUT_MS':500,'REQUEST_TIMEOUT_MS':1200}
        (cls.work/'network_config.h').write_text('\n'.join('#define PS5PCGL_'+k+' '+(json.dumps(v) if isinstance(v,str) else str(v)) for k,v in config.items())+'\n')
        source,archive=network_deps.build(host=True)
        cls.program=cls.work/'network-test'
        subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-pthread',
                        '-I',str(cls.work),'-I',str(ROOT/'src'),'-I',str(source/'include'),
                        '-DMBEDTLS_CONFIG_FILE="tls_config.h"',str(ROOT/'tests/network_harness.c'),
                        str(ROOT/'src/network_client.c'),str(ROOT/'src/tls_platform.c'),str(ROOT/'src/library_index.c'),str(ROOT/'src/library_merge.c'),str(ROOT/'src/memory_budget.c'),str(ROOT/'src/metadata_cache.c'),str(ROOT/'src/library_search.c'),str(ROOT/'src/library_sort.c'),str(ROOT/'src/i18n.c'),str(ROOT/'src/i18n_plural.c'),str(ROOT/'src/game_details.c'),str(ROOT/'src/playtime_display.c'),str(ROOT/'src/cover_image.c'),str(ROOT/'src/performance.c'),str(ROOT/'src/net_platform.c'),
                        str(ROOT/'src/contract.c'),str(ROOT/'src/contract_json.c'),str(ROOT/'src/qr_code.c'),str(ROOT/'src/pairing_store.c'),str(ROOT/'src/settings_platform.c'),str(ROOT/'src/app_paths.c'),
                        str(ROOT/'src/navigation.c'),str(archive),'-o',str(cls.program)],check=True)

    @classmethod
    def tearDownClass(cls):
        cls.good.close();cls.bad.close();cls.slow.close();cls.tmp.cleanup()

    def setUp(self):self.good.mode='good';self.good.context=self.default_context

    def tearDown(self):self.good.context=self.default_context

    def run_client(self,mode=0,cancel=None):
        args=[self.program,str(mode)]
        if cancel is not None:args.append(str(cancel))
        r=subprocess.run(args,check=True,capture_output=True,text=True,timeout=15)
        return json.loads(r.stdout)

    def test_real_tls_and_challenge_response(self):
        r=self.run_client();self.assertEqual(r['phase'],5,r);self.assertEqual(r['verify_flags'],0)
        self.assertEqual(r['dns_ok'],1)

    def test_untrusted_certificate_rejected_before_http(self):
        before=self.bad.requests;r=self.run_client(1)
        self.assertEqual(r['phase'],6,r);self.assertNotEqual(r['verify_flags'],0)
        self.assertEqual(self.bad.requests,before)

    def test_certificate_name_and_expiration_are_checked(self):
        for kind,context in self.invalid_contexts.items():
            with self.subTest(kind=kind):
                self.good.context=context;before=self.good.requests;r=self.run_client()
                self.assertEqual(r['phase'],6,r);self.assertNotEqual(r['verify_flags'],0)
                self.assertTrue(r['verify_flags'] & (4 if kind=='name' else 1),r)
                self.assertEqual(self.good.requests,before)

    def test_slow_peer_times_out_while_navigation_continues(self):
        r=self.run_client(2);self.assertEqual(r['phase'],7,r)
        self.assertGreater(r['moves'],10);self.assertGreater(r['ticks'],100)
        self.assertGreaterEqual(r['elapsed_ms'],1200);self.assertLess(r['elapsed_ms'],1800)

    def test_cancellation_does_not_wait_for_slow_peer(self):
        r=self.run_client(2,cancel=100);self.assertEqual(r['phase'],10,r)
        self.assertLess(r['elapsed_ms'],500)

    def test_invalid_wire_responses_are_rejected(self):
        for mode in ['wrong_nonce','duplicate_length','redirect','oversized']:
            with self.subTest(mode=mode):
                self.good.mode=mode;r=self.run_client();self.assertEqual(r['phase'],8,r)


if __name__=='__main__':unittest.main()
