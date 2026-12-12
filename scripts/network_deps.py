#!/usr/bin/env python3
"""Build the same hash-pinned TLS implementation for the PS5 and host tests."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import subprocess
import tarfile
import urllib.request
import ps5

ROOT=ps5.ROOT
LOCK=json.loads((ROOT/'network-deps.lock.json').read_text())['mbedtls']
SOURCE=ps5.TOOLS/('mbedtls-'+LOCK['version'])


def setup():
    archive=ps5.TOOLS/'downloads'/('mbedtls-'+LOCK['version']+'.tar.bz2')
    archive.parent.mkdir(parents=True,exist_ok=True)
    if not archive.exists():
        with urllib.request.urlopen(LOCK['url'],timeout=60) as r: data=r.read(32*1024*1024)
        if hashlib.sha256(data).hexdigest()!=LOCK['sha256']: raise RuntimeError('Niezgodna suma Mbed TLS.')
        archive.write_bytes(data)
    if ps5.sha256(archive)!=LOCK['sha256']: raise RuntimeError('Niezgodna suma archiwum TLS.')
    if not SOURCE.exists():
        with tarfile.open(archive) as t: t.extractall(ps5.TOOLS,filter='data')


DEPOT_CODECS=('lzma','zstd')  # src/steam_lzma.c, src/steam_zstd.c (depot chunk decoders)


def verify_vendor(library):
    """Every file listed in third_party/<library>/UPSTREAM.json must match its pinned SHA-256."""
    vendor=ROOT/'third_party'/library
    files=json.loads((vendor/'UPSTREAM.json').read_text())['files_sha256']
    if not files: raise RuntimeError('Empty pinned source list: '+library)
    for name,digest in files.items():
        path=vendor/name
        if '..' in Path(name).parts or not path.is_file() or ps5.sha256(path)!=digest:
            raise RuntimeError('Changed pinned '+library+' source: '+name)


def verify_native_sources():
    verify_vendor('miniz')
    for library in DEPOT_CODECS: verify_vendor(library)
    certs=ROOT/'assets/certificates'
    upstream=json.loads((certs/'UPSTREAM.json').read_text())
    pem=(certs/'steam-roots.pem').read_text()
    if ps5.sha256(certs/'steam-roots.pem')!=upstream['sha256'] or 'PRIVATE KEY' in pem:
        raise RuntimeError('Invalid pinned public Steam trust bundle')
    generated=''.join(json.loads(line) for line in (ROOT/'src/steam_roots.h').read_text().splitlines() if line.startswith('"'))
    if generated!=pem: raise RuntimeError('Generated Steam trust header differs from pinned PEM')


def build(host=False):
    verify_native_sources()
    setup()
    llvm,_=ps5.environment()
    target='host' if host else 'ps5'
    out=ps5.TOOLS/'tls'/target
    out.mkdir(parents=True,exist_ok=True)
    config=ps5.sha256(ROOT/'src/tls_config.h')
    key=hashlib.sha256(json.dumps({'config':config,'source':LOCK,'target':target,
                                 'llvm':ps5.LOCK['llvm_version']},sort_keys=True).encode()).hexdigest()
    stamp=out/'manifest.json';archive=out/'libmbedtls.a'
    if stamp.exists() and archive.exists():
        m=json.loads(stamp.read_text())
        if m.get('key')==key and m.get('sha256')==ps5.sha256(archive): return SOURCE,archive
    flags=['-O2','-ffunction-sections','-fdata-sections','-I',str(SOURCE/'include'),
           '-I',str(ROOT/'src'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"']
    if host: compiler='/usr/bin/clang'
    else:
        compiler=str(llvm/'clang')
        flags+=['-target','x86_64-sie-ps5','-fvisibility-nodllstorageclass=default',
                '-isysroot',str(ps5.SDK),'-isystem',str(ps5.SDK/'target/include'),
                '-fno-stack-protector','-fno-plt','-femulated-tls']
    sources=sorted((SOURCE/'library').glob('*.c'))
    def compile_one(source):
        obj=out/(source.stem+'.o')
        subprocess.run([compiler,*flags,'-c',str(source),'-o',str(obj)],check=True,capture_output=True)
        return obj
    with ThreadPoolExecutor(max_workers=8) as pool: objects=list(pool.map(compile_one,sources))
    ps5.run([llvm/'llvm-ar','rcs',archive,*objects])
    stamp.write_text(json.dumps({'key':key,'sha256':ps5.sha256(archive),'config':config,'source':LOCK},indent=2)+'\n')
    print('TLS '+target+': '+str(archive),flush=True)
    return SOURCE,archive


# Public release (docs/RELEASE.md "Przed pierwszym wydaniem" 1): nothing of this computer - loopback, no service CA (the
# legacy service backend is unused with PS5PCGL_BACKEND_NATIVE; its TLS setup then fails cleanly on the empty CA).
RELEASE_NETWORK={'host':'127.0.0.1','tls_name':'127.0.0.1','dns_probe':'example.com','port':8443,'untrusted_port':8444,
                 'slow_port':8445,'connect_timeout_ms':2000,'request_timeout_ms':5000}


def configuration(directory,release=False):
    """Only public trust material enters the client build."""
    import ipaddress
    if not release and (not (ROOT/'config/network.json').exists() or not (ROOT/'config/server-ca.pem').exists()):
        raise RuntimeError('Brak config/network.json lub config/server-ca.pem (lokalne, nie w repozytorium) / missing local '
                           'network config: python3 scripts/service.py setup --host 127.0.0.1 --ps5 127.0.0.1')
    config=dict(RELEASE_NETWORK) if release else json.loads((ROOT/'config/network.json').read_text())
    host=str(ipaddress.IPv4Address(config['host']))
    if config['tls_name']!=host: raise RuntimeError('Nazwa TLS musi odpowiadac skonfigurowanemu adresowi.')
    lines=['#define PS5PCGL_BACKEND_NATIVE 1']
    for name,value in [('SERVICE_HOST',host),('TLS_NAME',config['tls_name']),('DNS_PROBE',config['dns_probe'])]:
        lines.append('#define PS5PCGL_'+name+' '+json.dumps(value))
    for name,key in [('SERVICE_PORT','port'),('UNTRUSTED_PORT','untrusted_port'),('SLOW_PORT','slow_port'),
                     ('CONNECT_TIMEOUT_MS','connect_timeout_ms'),('REQUEST_TIMEOUT_MS','request_timeout_ms')]:
        value=config[key]
        if type(value) is not int or not 0<value<65536: raise RuntimeError('Nieprawidlowa konfiguracja sieci.')
        lines.append('#define PS5PCGL_'+name+' '+str(value))
    ca='' if release else (ROOT/'config/server-ca.pem').read_text()
    if len(ca)>8192 or 'PRIVATE KEY' in ca: raise RuntimeError('Nieprawidlowy publiczny certyfikat CA.')
    lines.append('#define PS5PCGL_SERVICE_CA '+json.dumps(ca))
    directory.mkdir(parents=True,exist_ok=True)
    (directory/'network_config.h').write_text('\n'.join(lines)+'\n')


def main(argv):
    """network_deps.py [build [ps5|host|all]...] (no arguments: the PS5 library, as before)."""
    targets=[a for a in argv if a!='build'] or ['ps5']
    for t in targets:
        if t not in ('ps5','host','all'): raise SystemExit('usage: network_deps.py [build [ps5|host|all]...]')
    for t in targets:
        if t in ('host','all'): build(host=True)
        if t in ('ps5','all'): build()


if __name__=='__main__':
    import sys
    main(sys.argv[1:])
