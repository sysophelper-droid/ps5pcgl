#!/usr/bin/env python3
"""Explicit host-only preflight with the existing Keychain credential.

Never starts the relay or transfers credentials to PS5. The trusted vault helper
has Keychain UI disabled. Only aggregate C results reach stdout or output files.
"""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import network_deps
import ps5
ROOT=ps5.ROOT

def run(output, reject_only=False, covers_only=False, cover_appid=None, canonical_artwork=False):
    work=ROOT/'build/native-account-preflight';work.mkdir(parents=True,exist_ok=True)
    source,archive=network_deps.build(host=True)
    files=['steam_native.c','steam_session_store.c','session_store.c','private_store.c','settings_platform.c','steam_catalog.c','steam_family.c','steam_artwork.c','steam_vdf.c','steam_cm.c','steam_wire.c','steam_inflate.c','steam_transport.c','memory_budget.c','net_platform.c','tls_platform.c','qr_code.c','contract_json.c','cover_image.c','performance.c']
    program=work/'client'
    subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-pthread','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',str(ROOT/'tests/steam_account_preflight.c'),*[str(ROOT/'src'/f) for f in files],str(archive),'-o',str(program)],check=True,capture_output=True)
    vault=ROOT/'.toolchain/session-vault';helper=vault/'ps5steam-keychain';stamp=json.loads((vault/'build.json').read_text())
    sha=lambda b:hashlib.sha256(b).hexdigest()
    if stamp['binary']!=sha(helper.read_bytes()) or stamp['source']!=sha((ROOT/'service/native/session_keychain.swift').read_bytes()):raise RuntimeError('Vault helper does not match its verified build')
    scope=sha((str(ROOT.resolve())+'\0'+sha((ROOT/'config/server-ca.pem').read_bytes())).encode())
    r=subprocess.run([str(helper)],input=json.dumps({'action':'read','scope':scope}).encode(),capture_output=True,timeout=6)
    # Do not expose helper output, stderr, record, token or subprocess exception.
    record=json.loads(r.stdout)
    if r.returncode or record.get('status')!=0 or not record.get('data'):raise RuntimeError('Existing Keychain session is unavailable; no UI or plaintext fallback')
    secret=json.loads(base64.b64decode(record['data']));credential=bytearray(secret['refresh_token'].encode());del secret,record,r
    try:r=subprocess.run([str(program)]+(['--reject-only'] if reject_only else ['--covers-only']+([str(cover_appid)] if cover_appid else [])+(['--canonical-artwork'] if canonical_artwork else []) if covers_only else []),input=credential,capture_output=True,timeout=600)
    finally:credential[:]=b'\0'*len(credential)
    try:result=json.loads(r.stdout)
    except (ValueError,UnicodeError):raise RuntimeError('Native preflight did not return aggregate results') from None
    allowed={'CM_login','catalog_result','catalog_ms','refetch_ms','failure_stage','failure_code','apps','packages','types','time_ready','known_time','zero_time','missing_time','images_attempted','images_decoded','reconnected_without_QR','refetch_result','refetch_matches','logout_RAM_cleared','managed_end'}
    if reject_only:allowed={'CM_login','auth_result','invalid_token_rejected','managed_end'}
    if covers_only:allowed={'CM_login','catalog_result','catalog_ms','sampled_games','mixed_success_games','fetched','decoded','decode_failed','fetch_failed','changed_image_bytes','protocol_errors','size_errors','other_fetch_errors','catalog_refreshes','managed_end'}
    if set(result)!=allowed:raise RuntimeError('Unexpected preflight output fields')
    result['sanitizers_clean']=b'runtime error' not in r.stderr and b'ERROR: AddressSanitizer' not in r.stderr
    result['exit_code']=r.returncode
    result['source_sha256']={f:sha((ROOT/'src'/f).read_bytes()) for f in files}
    output.parent.mkdir(parents=True,exist_ok=True);output.write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps({k:v for k,v in result.items() if k!='source_sha256'}),flush=True)
    return r.returncode
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True);mode=p.add_mutually_exclusive_group();mode.add_argument('--reject-only',action='store_true',help='One controlled invalid-signature attempt; never changes the stored token');mode.add_argument('--covers-only',action='store_true',help='Repeat public artwork fetch/decode without printing titles, AppIDs, URLs or body hashes');p.add_argument('--cover-appid',type=int,help='Public app identifier to audit across repeated catalog refreshes');p.add_argument('--canonical-artwork',action='store_true',help='Audit canonical artwork used by restored metadata');a=p.parse_args()
    if a.cover_appid is not None and (not a.covers_only or not 0<a.cover_appid<=0xffffffff):p.error('--cover-appid requires --covers-only and a valid public identifier')
    if a.canonical_artwork and not a.cover_appid:p.error('--canonical-artwork requires --cover-appid')
    try:sys.exit(run(a.output,a.reject_only,a.covers_only,a.cover_appid,a.canonical_artwork))
    except Exception as e:
        # Generic error only: never stringify exceptions containing child output.
        print('Host account preflight unavailable ('+type(e).__name__+'). No credential output.',file=sys.stderr);sys.exit(2)
