#!/usr/bin/env python3
"""Task 39: host-only game-candidate preflight on the real account (and task 41 checks).

Same credential path as native_account_preflight.py: the verified Keychain helper
(UI disabled) returns the session, the token goes to the C harness over stdin only.
The harness prints public app data (AppID, store name, sizes, file-name hints) and
aggregates; this script rejects any output field outside the whitelist and any
SteamID-shaped number, then renders docs/GAME_CANDIDATES.md (Polish).
"""
import argparse
import base64
import datetime
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
FILES = ['steam_native.c', 'steam_session_store.c', 'session_store.c', 'private_store.c', 'settings_platform.c', 'steam_catalog.c', 'steam_family.c', 'steam_artwork.c', 'steam_vdf.c',
         'steam_cm.c', 'steam_wire.c', 'steam_inflate.c', 'steam_transport.c', 'memory_budget.c', 'net_platform.c', 'tls_platform.c', 'qr_code.c',
         'contract_json.c', 'steam_depot.c', 'steam_manifest.c', 'steam_crypto.c']
TOP = {'login', 'catalog', 'apps', 'games', 'scan_rc', 'scan_batches', 'appinfo_parsed', 'games_with_windows_depots', 'single_player', 'cell_known',
       'candidates', 'servers_rc', 'servers', 'https_servers', 'unowned_probe', 'depot_failed_stage', 'depot_failed_error', 'managed_end'}
GAME = {'appid', 'name', 'appinfo_rc', 'windows_size', 'windows_download', 'single_player', 'multi_player', 'controller', 'deck', 'launch_windows',
        'launch_exe', 'drm_hint', 'cloud', 'cloud_rules', 'launch_options', 'depots'}
LAUNCH = {'exe', 'args', 'windows', 'other', 'arch', 'default', 'beta'}
DEPOT = {'depot', 'size', 'download', 'arch', 'language', 'dlc', 'from_app', 'owns_package', 'key_rc', 'key_eresult', 'code_rc', 'code_eresult', 'http',
         'attempts', 'manifest_rc', 'manifest_ok', 'manifest_bytes', 'fetch_ms', 'files', 'dirs', 'symlinks', 'case_collisions', 'max_path', 'bytes',
         'chunks', 'max_chunk', 'max_chunk_compressed', 'hints', 'top_exes'}
PROBE = {'appid', 'depot', 'owns_package', 'key_rc', 'eresult', 'key_buffer_zero'}
STEAMID = re.compile(r'7656119\d{10}')


SAVED = {'sanitizers_clean', 'exit_code', 'date', 'source_sha256'}


def validate(result, saved=False):
    """Raises ValueError unless the harness output has exactly the allowed shape."""
    keys = set(result)
    if not (keys == TOP or (saved and TOP <= keys <= TOP | SAVED)): raise ValueError('Unexpected top-level fields')
    for game in result['candidates']:
        if set(game) != GAME: raise ValueError('Unexpected candidate fields')
        for option in game['launch_options']:
            if set(option) != LAUNCH: raise ValueError('Unexpected launch fields')
        for depot in game['depots']:
            if not set(depot) <= DEPOT: raise ValueError('Unexpected depot fields')
    if result['unowned_probe'] is not None and set(result['unowned_probe']) != PROBE: raise ValueError('Unexpected probe fields')
    if STEAMID.search(json.dumps({k: v for k, v in result.items() if k != 'source_sha256'}, ensure_ascii=False)): raise ValueError('SteamID-shaped value in output')
    return result


def credential():
    sha = lambda b: hashlib.sha256(b).hexdigest()
    vault = ROOT / '.toolchain/session-vault'; helper = vault / 'ps5steam-keychain'; stamp = json.loads((vault / 'build.json').read_text())
    if stamp['binary'] != sha(helper.read_bytes()) or stamp['source'] != sha((ROOT / 'service/native/session_keychain.swift').read_bytes()):
        raise RuntimeError('Vault helper does not match its verified build')
    scope = sha((str(ROOT.resolve()) + '\0' + sha((ROOT / 'config/server-ca.pem').read_bytes())).encode())
    r = subprocess.run([str(helper)], input=json.dumps({'action': 'read', 'scope': scope}).encode(), capture_output=True, timeout=6)
    record = json.loads(r.stdout)  # never print helper output or stderr
    if r.returncode or record.get('status') != 0 or not record.get('data'):
        raise RuntimeError('Existing Keychain session is unavailable; no UI or plaintext fallback')
    secret = json.loads(base64.b64decode(record['data'])); value = bytearray(secret['refresh_token'].encode()); del secret, record, r
    return value


def run(output):
    sys.path.insert(0, str(ROOT / 'scripts')); import network_deps
    work = ROOT / 'build/steam-candidates'; work.mkdir(parents=True, exist_ok=True)
    source, archive = network_deps.build(host=True); program = work / 'candidates'
    subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-pthread', '-I', str(ROOT / 'src'),
                    '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"', str(ROOT / 'tests/steam_candidates_preflight.c'),
                    *[str(ROOT / 'src' / f) for f in FILES], str(archive), '-o', str(program)], check=True, capture_output=True)
    secret = credential()
    try: r = subprocess.run([str(program)], input=secret, capture_output=True, timeout=1800)
    finally: secret[:] = b'\0' * len(secret)
    try: result = validate(json.loads(r.stdout))
    except (ValueError, UnicodeError): raise RuntimeError('Candidate preflight did not return the expected aggregate shape') from None
    result['sanitizers_clean'] = b'runtime error' not in r.stderr and b'ERROR: AddressSanitizer' not in r.stderr
    result['exit_code'] = r.returncode
    result['date'] = datetime.date.today().isoformat()
    result['source_sha256'] = {f: hashlib.sha256((ROOT / 'src' / f).read_bytes()).hexdigest() for f in FILES}
    output.parent.mkdir(parents=True, exist_ok=True); output.write_text(json.dumps(result, indent=2, ensure_ascii=False) + '\n')
    summary = {k: result[k] for k in ('login', 'catalog', 'apps', 'games', 'appinfo_parsed', 'games_with_windows_depots', 'servers', 'https_servers', 'managed_end', 'sanitizers_clean', 'exit_code')}
    summary['candidates'] = len(result['candidates']); summary['manifests_parsed'] = sum(d.get('manifest_ok', False) for g in result['candidates'] for d in g['depots'])
    summary['unowned_refused'] = bool(result['unowned_probe'] and result['unowned_probe']['key_rc'] != 0)
    print(json.dumps(summary), flush=True)
    return result


def size(n):
    if not n: return 'brak danych'
    for unit in ('B', 'KiB', 'MiB', 'GiB', 'TiB'):
        if n < 1024 or unit == 'TiB': return f'{n:.0f} {unit}' if unit == 'B' else f'{n:.1f} {unit}'
        n /= 1024


def arch_text(values):
    names = sorted({'x64' if a == 64 else 'x86' if a == 32 else 'dowolna' for a in values})
    return ', '.join(names) if names else 'brak danych'


CONTROLLER = {0: 'brak danych', 1: 'częściowe', 2: 'pełne'}
DECK = {0: 'brak danych', 1: 'nieobsługiwana', 2: 'grywalna', 3: 'zweryfikowana'}


def files_state(game):
    depots = game['depots']
    if game['appinfo_rc']: return 'appinfo niedostępne'
    if not depots: return 'brak depotów Windows'
    if any(d['key_rc'] for d in depots): return 'odmowa klucza depotu'
    if all(d.get('manifest_ok') for d in depots): return 'dostępne (klucz + manifest)'
    if any(d.get('manifest_rc') == -7 for d in depots): return 'klucz OK; manifest > 8 MiB — do uzupełnienia (WP-C)'
    return 'klucz OK; manifest — do uzupełnienia'


def hints(game):
    found = []
    for d in game['depots']:
        for h in d.get('hints', []):
            if h not in found: found.append(h)
    return found


def launch_state(game):
    h = set(hints(game))
    notes = []
    if h & {'EasyAntiCheat', 'BattlEye'}: notes.append('anti-cheat w plikach → prawdopodobnie niewspierane')
    if game['drm_hint']: notes.append('DRM w appinfo: ' + game['drm_hint'])
    if not game['launch_windows']: notes.append('brak opcji uruchomienia Windows')
    notes.append('SteamStub: sprawdzane po pobraniu (zadanie 51/52a)')
    return 'nieznana — ' + '; '.join(notes)


def render(result):
    date = result.get('date', datetime.date.today().isoformat())
    lines = [
        '# Kandydaci do pierwszych gier (zadanie 39)', '',
        f'Wygenerowano: {date} przez `scripts/steam_candidates.py` (preflight hosta na prawdziwym koncie, '
        'poświadczenie z Pęku kluczy przez stdin, bez SteamID/tokenów/kluczy w wynikach).', '',
        'Macierz **rozróżnia dostępność plików** (licencja depotu potwierdzona kluczem, manifest pobrany i sparsowany) '
        'od **zgodności uruchomienia** (wymaga analizy PE — zadanie 51, SteamStub — 52a, próby na PS5 — 57). '
        'Wskazówki o silniku/API graficznym pochodzą wyłącznie z nazw plików w manifeście.', '',
        '## Podsumowanie konta (agregaty)', '',
        '| Miara | Wartość |', '| --- | --- |',
        f"| Aplikacje w bibliotece | {result['apps']} |",
        f"| Gry (typ `game`) | {result['games']} |",
        f"| Gry z appinfo sparsowanym przez `steam_appinfo_parse` | {result['appinfo_parsed']} |",
        f"| Gry z depotami Windows wybranymi przez `steam_depot_select` | {result['games_with_windows_depots']} |",
        f"| Gry jednoosobowe (kategoria 2) | {result['single_player']} |",
        f"| Serwery CDN (HTTPS) | {result['servers']} ({result['https_servers']}) |",
        f"| `cell_id` z logowania | {'tak' if result['cell_known'] else 'brak (0)'} |",
        f"| Pamięć zarządzana po zakończeniu | {result['managed_end']} B |", '',
    ]
    probe = result['unowned_probe']
    lines += ['## Depot bez licencji (DoD zadania 41)', '']
    if probe:
        refused = probe['key_rc'] != 0
        lines.append(f"AppID {probe['appid']}, depot {probe['depot']}: pakiety konta zawierają depot: "
                     f"{'tak' if probe['owns_package'] == 1 else 'nie' if probe['owns_package'] == 0 else 'błąd ' + str(probe['owns_package'])}; "
                     f"żądanie klucza: {'**odrzucone**' if refused else '**przyjęte (BŁĄD)**'} (kod {probe['key_rc']}, EResult {probe['eresult']}); "
                     f"bufor klucza wyzerowany: {'tak' if probe['key_buffer_zero'] else 'nie'}.")
    else:
        lines.append('Nie wykonano (brak kandydata nieposiadanego lub brak sesji).')
    lines += ['', '## Macierz', '',
              '| Gra (AppID) | Rozmiar Windows | Arch | Pliki | Dostępność plików | Steam API | Silnik / API (nazwy plików) | Pad | Steam Deck | Zgodność uruchomienia |',
              '| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |']
    for g in result['candidates']:
        files = sum(d.get('files', 0) for d in g['depots'] if d.get('manifest_ok'))
        h = hints(g); api = [x for x in h if x.startswith('steam_api')]; other = [x for x in h if not x.startswith('steam_api')]
        files_text = str(files) if any(d.get('manifest_ok') for d in g['depots']) else 'do uzupełnienia'
        lines.append(f"| {g['name'] or 'brak nazwy'} ({g['appid']}) | {size(g['windows_size'])} | {arch_text([d['arch'] for d in g['depots']])} | {files_text} | "
                     f"{files_state(g)} | {', '.join(api) if api else ('nie wykryto' if files else 'do uzupełnienia')} | {', '.join(other) if other else 'brak wskazówek'} | "
                     f"{CONTROLLER.get(g['controller'], '?')} | {DECK.get(g['deck'], '?')} | {launch_state(g)} |")
    if not result['candidates']: lines.append('| — | — | — | — | brak kandydatów | — | — | — | — | — |')
    lines += ['', '## Szczegóły kandydatów', '']
    for g in result['candidates']:
        lines += [f"### {g['name'] or 'brak nazwy'} ({g['appid']})", '',
                  f"- Jednoosobowa: {'tak' if g['single_player'] else 'nie'}, wieloosobowa: {'tak' if g['multi_player'] else 'nie'}; Steam Cloud: {'tak' if g['cloud'] else 'nie'} (reguły plików zapisu: {g['cloud_rules']}).",
                  f"- Uruchomienie (appinfo): " + ('; '.join(f"`{o['exe']}`{' ' + o['args'] if o['args'] else ''} ({'Windows' if o['windows'] or not o['other'] else 'inny OS'}, {arch_text([o['arch']])}{', domyślna' if o['default'] else ''}{', gałąź ' + o['beta'] if o['beta'] else ''})" for o in g['launch_options']) or 'brak'), '']
        for d in g['depots']:
            line = (f"- Depot {d['depot']}: {size(d['size'])}, arch {arch_text([d['arch']])}, język `{d['language'] or 'wszystkie'}`"
                    f"{', DLC ' + str(d['dlc']) if d['dlc'] else ''}{', z aplikacji ' + str(d['from_app']) if d['from_app'] else ''}; pakiet: {d['owns_package']}; "
                    f"klucz: {d['key_rc']} (EResult {d['key_eresult']}); kod manifestu: {d['code_rc']}; HTTP: {d['http']}; manifest: {d['manifest_rc']}")
            if d.get('manifest_ok'):
                line += (f"; manifest {size(d['manifest_bytes'])} (ZIP), pobranie+parsowanie {d['fetch_ms']} ms; plików {d['files']}, katalogów {d['dirs']}, dowiązań {d['symlinks']}, "
                         f"kolizji wielkości liter {d['case_collisions']}, najdłuższa ścieżka {d['max_path']} B, fragmentów {d['chunks']}, "
                         f"największy fragment {size(d['max_chunk'])} ({size(d['max_chunk_compressed'])} na CDN); exe w katalogu głównym: {', '.join('`' + e + '`' for e in d['top_exes']) or 'brak'}")
            lines.append(line)
        lines.append('')
    lines += ['## Legenda i ograniczenia', '',
              '- „Dostępność plików”: klucz depotu (EMsg 5438/5439, EResult 1) + kod manifestu + manifest pobrany przez HTTPS (`steam_http_get`, limit 8 MiB) i '
              'sparsowany przez `steam_manifest_parse` (CRC, odszyfrowanie nazw, walidacja ścieżek). Manifesty większe niż 8 MiB czekają na klienta CDN (WP-C).',
              '- „Zgodność uruchomienia”: zawsze „nieznana” do czasu analizy PE (zadanie 51), SteamStub (52a) i prób na PS5 (57). Wskazówki anti-cheat/DRM obniżają szanse.',
              '- Kolumna „Pad” pochodzi z `common/controller_support` i kategorii 18/28; „Steam Deck” z `common/steam_deck_compatibility/category` (1–3) — tylko orientacyjnie (Proton ≠ prospero-win).',
              '- Kandydaci: najmniejsze gry jednoosobowe z treścią Windows ≤ 8 GiB (gdy jest ich mniej niż 3 — dowolne gry).', '']
    return '\n'.join(lines)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output', type=Path, default=ROOT / 'build/steam-candidates/result.json')
    p.add_argument('--doc', type=Path, default=ROOT / 'docs/GAME_CANDIDATES.md')
    p.add_argument('--from-json', type=Path, help='Render the document from a saved result (no network)')
    a = p.parse_args()
    try:
        result = validate(json.loads(a.from_json.read_text()), saved=True) if a.from_json else run(a.output)
        a.doc.write_text(render(result) + '\n')
        sys.exit(0 if result.get('exit_code', 0) == 0 else 1)
    except Exception as e:
        # Generic error only: never stringify exceptions that may contain child output.
        print('Candidate preflight unavailable (' + type(e).__name__ + '). No credential output.', file=sys.stderr); sys.exit(2)
