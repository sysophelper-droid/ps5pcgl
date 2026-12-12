#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Per-game fixes from Proton's community knowledge as data (docs/research/PEERS_2026-11-16.md C40).

assets/game_fixes.tsv (curated table, checked in) -> src/game_fixes_data.h (generated, do not edit), read by src/game_fixes.c.

The table holds only fixes whose action is something our runtime does - an [debug] env line inside the title's families, a DLL
load order (dll_overrides), words added to the arguments, a value or key in the prefix registry. It is made from
umu-protonfixes (Open-Wine-Components, BSD-2-Clause, Copyright (c) 2018 Chris Simons) by `extract`, which reads the fix files
with Python's ast (nothing of them is executed) and translates only unconditional calls with literal arguments; the mapping of
Proton's own switches and the deny-lists follow MihawkOS docs/PROTON_GAME_KNOWLEDGE.md (ee6f530, GPL-3.0-or-later: which
Proton/Wine switches act on a PS5, "carry as data, not code"). Everything else (winetricks verbs, Proton-only switches, Linux
host steps, conditional code) is skipped and counted in the table's header.

  python3 scripts/game_fixes_gen.py                         # assets/game_fixes.tsv -> src/game_fixes_data.h
  python3 scripts/game_fixes_gen.py --check                 # 0 identical, 1 differs or the table is invalid (make test)
  python3 -I scripts/game_fixes_gen.py extract <umu-protonfixes clone> [--commit <sha>]   # rewrite assets/game_fixes.tsv

Table (tab-separated, '#' lines are comments): store id kind key name value source
(a row whose source starts with "manual" is a hand row: extract keeps it; e.g. a runtime .23 switch for the games it is for)
  store  steam | gog | epic       id  Steam app id / GOG product id (decimal) / Epic appName
  env    key NAME, value VALUE                     ([debug] env line NAME=VALUE)
  dll    key dll name, value n | b | n,b | b,n | "" (disabled)
  args   value words (one row is added as a whole, rows in order; single spaces, no quotes; not for GOG, whose line is the
         FileTask's and the player's words)
  reg    key HKCU\\... | HKLM\\... | HKCR\\..., name value name ("" with value "": the key alone),
         value REG_SZ:<text> | REG_DWORD:<number> | REG_BINARY:<hex bytes>
"""
import argparse
import ast
import collections
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TABLE = ROOT / 'assets/game_fixes.tsv'
HEADER = ROOT / 'src/game_fixes_data.h'
COLUMNS = ['store', 'id', 'kind', 'key', 'name', 'value', 'source']
STORES = {'steam': 0, 'epic': 1, 'gog': 2}           # = PROVIDER_* of src/game_id.h
KINDS = {'env': 1, 'dll': 2, 'args': 3, 'reg_user': 4, 'reg_system': 5}   # = GAME_FIX_* of src/game_fixes.h

# ---- limits (src/game_fixes.h repeats them; tests/test_game_fixes.py checks both agree) ----
ROWS_MAX = 4096          # rows of the whole table
GAMES_MAX = 2048         # games of the whole table
PER_GAME_MAX = 32        # rows of one game
ENV_PER_GAME = 2         # env lines of one game ([debug] env holds 5 for everything)
ARGS_MAX = 160           # bytes of one game's words joined by spaces (engine_args of game_launch.c holds 191)
DLL_MAX = 160            # bytes of one game's dll_overrides entries joined by ';' (257 with the graphics table's 52)
REG_KEY_MAX = 400        # bytes of a hive key with doubled backslashes (RUNTIME_REG_KEY_LIMIT 512)
REG_NAME_MAX = 200       # RUNTIME_REG_NAME_LIMIT 256
REG_DATA_MAX = 900       # RUNTIME_REG_DATA_LIMIT 1024
EPIC_NAME_MAX = 63       # EPIC_NAME_MAX - 1 of src/epic_library.h
GOG_ID_MIN = 1000000000  # a GOG product id; smaller umu ids in gamefixes-gog are Steam app ids of the GOG copy

# ---- the title's [debug] env rules (src/prospero_env.h; pinned parser + runtime .16/.21/.23 names) ----
ENV_FAMILIES = ('PW_', 'DXVK_', 'MESA_', 'GALLIUM_', 'ZINK_', 'RADV_', 'VK_', 'VKD3D_')
ENV_TITLE_SET = {'PW_VK_BATCH', 'PW_INPUT_SHARED_FAST', 'GALLIUM_DRIVER', 'DXVK_HUD', 'GALLIUM_HUD'}
ENV_NAME = re.compile(r'^[A-Z0-9_]{1,47}$')
ENV_VALUE = re.compile(r'^[A-Za-z0-9_+\-,.=:/]{1,95}$')
# Lines the app writes itself (capability-gated or per launch) and names nothing reads: never from the table. The runtime .23
# switches meant per game (PW_REAL_NETTABLES, PW_SAFE_SUSPEND, PW_SMALL_SECTIONS, PW_THREAD_PRIORITY_CEILING, PW_XINPUT_HID) may
# be hand rows ("manual" source, kept by extract): the night plan's per-game path for them (app-core NOTES, GAME_PROFILES 2g).
ENV_APP_OWNED = ('PW_QPC_TSC_', 'PW_HANDOFF', 'PW_CHILDREN', 'PW_GAME_FIXES', 'PW_CHROMIUM_MEMORY',
                 'PW_MEDIA_GE',   # .23 (Wine 1191-1193, the fold of 2026-11-17): the player's opt-in only, never from the table
                 'DXVK_CONFIG', 'DXVK_CONFIG_FILE')
# Proton compat switches whose effect is a line our title takes (MihawkOS PROTON_GAME_KNOWLEDGE.md section 2; Proton's
# "oldglstr": __GL_ExtensionStringVersion=17700 for NVIDIA - not here - and MESA_EXTENSION_MAX_YEAR=2003, which Zink honours:
# our engine rule for pre-2006 OpenGL programs uses the same line).
ENV_COMPAT = {('PROTON_OLD_GL_STRING', '1'): ('MESA_EXTENSION_MAX_YEAR', '2003')}
# Names that act only in a Linux host piece (MihawkOS section 3: Pulse, Steam Deck, gamescope, radeonsi, X11, NVIDIA, SDL).
ENV_LINUX = re.compile(r'^(PULSE_|SteamDeck$|SDL_|ENABLE_GAMESCOPE|radeonsi|AMD_DEBUG$|__GL_|vk_x11|taskset$|DOTNET_BUNDLE)')

# ---- DLLs we never take a load order for: the graphics table of runtime_prospero.c, the console's pad and Steam paths, Wine's
# core, AMD's GPU services (RUNTIME_CAP_AMD_AGS writes its own), NVIDIA. ----
DLL_RESERVED = re.compile(r'^\*?(d3d8|d3d9|d3d10|d3d10_1|d3d10core|d3d11|d3d12|d3d12core|dxgi|opengl32|vulkan|winevulkan|'
                          r'amd_ags_x64|nvapi|nvapi64|nvcuda|nvngx|xinput1_[1-4]|xinput9_1_0|xinputuap|steam_api|steam_api64|'
                          r'steamclient|steamclient64|gameoverlayrenderer|gameoverlayrenderer64|ntdll|kernel32|kernelbase|win32u|'
                          r'user32|gdi32|wow64|wow64cpu|wow64win|winebus|hidclass|winex11|winewayland)(\.dll)?$', re.I)
DLL_NAME = re.compile(r'^\*?[A-Za-z0-9_.\-]{1,63}$')
DLL_BUILTIN_ONLY = re.compile(r'^\*?vulkan-1(\.dll)?$', re.I)   # Wine's loader over a copy the game ships: "b" only


def _dll_reserved(dll, order):
    return bool(DLL_RESERVED.match(dll)) or (bool(DLL_BUILTIN_ONLY.match(dll)) and order != 'b')
ORDERS = {'DISABLED': '', 'NATIVE': 'n', 'BUILTIN': 'b', 'NATIVE_BUILTIN': 'n,b', 'BUILTIN_NATIVE': 'b,n'}

# ---- registry ----
HIVES = {'HKCU': ('reg_user', ''), 'HKEY_CURRENT_USER': ('reg_user', ''), 'HKLM': ('reg_system', ''),
         'HKEY_LOCAL_MACHINE': ('reg_system', ''), 'HKCR': ('reg_system', 'Software\\Classes\\'),
         'HKEY_CLASSES_ROOT': ('reg_system', 'Software\\Classes\\')}
REG_DENY = [(re.compile(r'^System\\CurrentControlSet\\Services\\winebus(\\|$)', re.I), 'registry_linux_pad'),
            (re.compile(r'^System\\MountedDevices(\\|$)', re.I), 'registry_host_drive'),
            (re.compile(r'^Software\\Wine\\(X11 Driver|Wayland Driver|Mac Driver)(\\|$)', re.I), 'registry_host_driver'),
            (re.compile(r'^System\\CurrentControlSet\\Services\\BEService(\\|$)', re.I), 'registry_anticheat')]
REG_NAME_BAD = re.compile(r'["\\=]')
WINVER = {'win11', 'win10', 'win81', 'win8', 'win7', 'win2008r2', 'win2008', 'vista', 'win2003', 'winxp', 'winxp64', 'win2k',
          'winme', 'win98', 'win95', 'nt40', 'nt351', 'win31', 'win30', 'win20'}

# Calls of the fix files, grouped as the header's skip list shows them.
SKIP_CALLS = {
    'protontricks': 'winetricks_verb', 'checkinstalled': 'winetricks_verb', 'is_custom_verb': 'winetricks_verb',
    'disable_esync': 'proton_switch', 'disable_fsync': 'proton_switch', 'disable_ntsync': 'proton_switch',
    'disable_nvapi': 'proton_switch', 'set_game_drive': 'proton_switch',
    'set_cpu_topology': 'cpu_topology', 'set_cpu_topology_nosmt': 'cpu_topology', 'set_cpu_topology_limit': 'cpu_topology',
    'replace_command': 'start_file_replacement', 'wineexe_override': 'exe_override', 'del_environment': 'env_delete',
    'set_dxvk_option': 'dxvk_option',
    'set_ini_options': 'host_step', 'set_xml_options': 'host_step', 'create_dosbox_conf': 'host_step',
    'import_saves_folder': 'host_step', 'install_eac_runtime': 'host_step', 'install_battleye_runtime': 'host_step',
    'install_all_from_tgz': 'host_step', 'install_from_zip': 'host_step', 'create_dos_device': 'host_step',
    'create_backup_config': 'host_step', 'try_show_gui_error': 'host_step',
}
HOST_MODULES = ('os.', 'shutil.', 'subprocess.', 'Path', 'open', 'threading.')
ACTIONS = {'set_environment', 'winedll_override', 'append_argument', 'regedit_add', 'protontricks'}
SKIP_STORES = {'amazon', 'battlenet', 'ea', 'humble', 'itchio', 'ubisoft', 'umu', 'zoomplatform'}


class TableError(Exception):
    pass


# ======================================================================= extract (umu-protonfixes -> table)

def _literal(node):
    """str / int of a literal argument (also 'a' 'b' and 'a' + 'b'), else None."""
    try:
        value = ast.literal_eval(node)
    except (ValueError, SyntaxError, TypeError):
        return None
    return value if isinstance(value, (str, int)) and not isinstance(value, bool) else None


def _order(node):
    """util.OverrideOrder.X -> load order text, else None."""
    if isinstance(node, ast.Attribute) and isinstance(node.value, ast.Attribute) and node.value.attr == 'OverrideOrder':
        return ORDERS.get(node.attr)
    return None


def _call_name(call):
    func = call.func
    if isinstance(func, ast.Attribute):
        return func.attr, ast.unparse(func)
    if isinstance(func, ast.Name):
        return func.id, func.id
    return '', ast.unparse(func)


def _env_row(name, value):
    """(key, value) of an env line our title takes, or (None, skip category)."""
    if (name, value) in ENV_COMPAT:
        return ENV_COMPAT[(name, value)]
    if name == 'LC_ALL':
        return None, 'env_locale'          # the player's "Jezyk gry" decides LC_ALL (A21)
    if ENV_LINUX.match(name):
        return None, 'env_linux_only'
    if name.startswith(('PROTON_', 'UMU_', 'STEAM_', 'WINE', 'OPENSSL_')):
        return None, 'env_proton_or_wine'  # the title passes only its families ([debug] env)
    if not ENV_NAME.match(name) or not name.startswith(ENV_FAMILIES):
        return None, 'env_outside_families'
    if name in ENV_TITLE_SET or name.startswith(ENV_APP_OWNED):
        return None, 'env_app_owned'
    if not ENV_VALUE.match(value):
        return None, 'env_value'
    return name, value


def _reg_row(args, keywords):
    """(key, name, value) or (None, category)."""
    vals = [_literal(a) for a in args]
    if any(v is None for v in vals) or any(k.arg != 'arch' for k in keywords):
        return None, 'registry_computed'
    folder = vals[0] if vals else None
    if not isinstance(folder, str) or '\\' not in folder:
        return None, 'registry_computed'
    root, rest = folder.split('\\', 1)
    if root.upper() not in HIVES:
        return None, 'registry_hive'
    for pattern, category in REG_DENY:
        if pattern.search(rest):
            return None, category
    if len(vals) == 1:
        return (folder, '', ''), None
    if len(vals) != 4:
        return None, 'registry_computed'
    name, typ, value = vals[1], vals[2], vals[3]
    if not isinstance(name, str) or not isinstance(typ, str):
        return None, 'registry_computed'
    if typ not in ('REG_SZ', 'REG_DWORD', 'REG_BINARY'):
        return None, 'registry_type'
    return (folder, name, f'{typ}:{value}'), None


def extract_file(path, text):
    """Rows and skip categories of one fix file: ([(kind, key, name, value)], Counter(category -> calls))."""
    tree = ast.parse(text, filename=str(path))
    rows, skipped = [], collections.Counter()
    funcs = {n.name: n for n in tree.body if isinstance(n, ast.FunctionDef)}
    if 'main_with_id' in funcs or 'early_with_id' in funcs:
        for fn in ('main_with_id', 'early_with_id'):
            for node in ast.walk(funcs.get(fn, ast.Module(body=[], type_ignores=[]))):
                if isinstance(node, ast.Call) and _call_name(node)[0] in ACTIONS | set(SKIP_CALLS):
                    skipped['per_id_code'] += 1
        return [], skipped
    calls = []           # (call, unconditional)
    for fn in ('early', 'main'):
        if fn not in funcs:
            continue
        guarded = False
        for st in funcs[fn].body:
            if isinstance(st, ast.Expr) and isinstance(st.value, ast.Constant):
                continue                       # docstring
            if isinstance(st, ast.Expr) and isinstance(st.value, ast.Call) and not guarded:
                calls.append((st.value, True))
                for inner in ast.walk(st.value):
                    if inner is not st.value and isinstance(inner, ast.Call):
                        calls.append((inner, False))
                continue
            if isinstance(st, (ast.If, ast.For, ast.While, ast.With, ast.Try, ast.Return, ast.Raise)):
                guarded = True                 # what follows a condition may depend on it
            for inner in ast.walk(st):
                if isinstance(inner, ast.Call):
                    calls.append((inner, False))
    names = [(_call_name(c), top) for c, top in calls]
    replaced = any(n == 'replace_command' and top for (n, _), top in names)
    host = any(SKIP_CALLS.get(n) == 'host_step' or full.startswith(HOST_MODULES) for (n, full), _ in names)
    # A file whose registry calls are not all literal (a computed screen size) keeps none of them.
    reg_partial = any(n == 'regedit_add' and (not top or _reg_row(c.args, c.keywords)[0] is None and
                                               _reg_row(c.args, c.keywords)[1] == 'registry_computed')
                      for (c, top), ((n, _), _t) in zip(calls, names))
    for (call, top), ((name, full), _) in zip(calls, names):
        if name not in ACTIONS and name not in SKIP_CALLS:
            continue
        if not top and name in ACTIONS | set(SKIP_CALLS):
            skipped['conditional'] += 1
            continue
        if name in SKIP_CALLS and name != 'protontricks':
            skipped[SKIP_CALLS[name]] += 1
            continue
        args = [_literal(a) for a in call.args]
        if name == 'set_environment':
            if len(args) != 2 or not all(isinstance(a, str) for a in args):
                skipped['env_computed'] += 1
                continue
            key, value = _env_row(args[0], args[1])
            if key is None:
                skipped[value] += 1
            else:
                rows.append(('env', key, '', value))
        elif name == 'winedll_override':
            order = _order(call.args[1]) if len(call.args) == 2 else None
            dll = args[0] if args else None
            if not isinstance(dll, str) or order is None:
                skipped['dll_computed'] += 1
            elif not DLL_NAME.match(dll):
                skipped['dll_name'] += 1
            elif _dll_reserved(dll, order):
                skipped['dll_reserved'] += 1
            else:
                rows.append(('dll', dll.lower(), '', order))
        elif name == 'append_argument':
            if len(args) != 1 or not isinstance(args[0], str):
                skipped['args_computed'] += 1
            elif replaced:
                skipped['args_with_start_file_replacement'] += 1   # the words belong to the program it starts instead
            elif host:
                skipped['args_with_host_step'] += 1                # they name a file the fix writes
            else:
                rows.append(('args', '', '', args[0].strip()))
        elif name == 'regedit_add':
            row, category = _reg_row(call.args, call.keywords)
            if reg_partial:
                skipped['registry_computed'] += 1
            elif row is None:
                skipped[category] += 1
            else:
                rows.append(('reg', *row))
        elif name == 'protontricks':
            verb = args[0] if args else None
            if isinstance(verb, str) and verb in WINVER:
                rows.append(('reg', 'HKCU\\Software\\Wine', 'Version', f'REG_SZ:{verb}'))   # winetricks' Windows version
            elif isinstance(verb, str) and '=' in verb:
                skipped['winetricks_setting'] += 1
            else:
                skipped['winetricks_verb'] += 1
    return rows, skipped


def extract(clone, commit):
    """Rows (store, id, kind, key, name, value, source) and the header lines of the table."""
    clone = Path(clone)
    rows, skipped, files = [], collections.Counter(), collections.Counter()
    for folder in sorted(clone.glob('gamefixes-*')):
        store = folder.name[len('gamefixes-'):]
        for path in sorted(folder.glob('*.py')):
            if path.name == '__init__.py':
                continue
            rel = f'{folder.name}/{path.name}'
            stem = path.stem
            if store in SKIP_STORES:
                skipped['other_store'] += 1
                files['other_store'] += 1
                continue
            if stem == 'default':
                skipped['store_defaults'] += 1        # every game of a store: not per game
                files['store_defaults'] += 1
                continue
            key = None
            if store == 'steam' and stem.isdigit():
                key = ('steam', stem)
            elif store == 'gog' and stem.startswith('umu-') and stem[4:].isdigit():
                if int(stem[4:]) >= GOG_ID_MIN:
                    key = ('gog', stem[4:])
                else:
                    category = 'gog_keyed_by_steam_id'   # needs umu-database's GOG id -> umu id mapping
            elif store == 'egs' and stem.startswith('umu-') and re.fullmatch(r'[0-9a-f]{32}', stem[4:]):
                key = ('epic', stem[4:])
            elif store == 'egs':
                category = 'epic_keyed_by_steam_id'
            else:
                category = 'unknown_key'
            if key is None:
                skipped[category] += 1
                files[category] += 1
                continue
            target = path.resolve()
            file_rows, file_skipped = extract_file(rel, target.read_text(encoding='utf-8'))
            skipped.update(file_skipped)
            for category in file_skipped:
                files[category] += 1
            source = rel if target == path.absolute() else f'{rel} -> {target.parent.name}/{target.name}'
            for kind, k, n, v in file_rows:
                if key[0] == 'gog' and kind == 'args':
                    skipped['args_gog_line'] += 1      # GOG's line is the FileTask's and the player's (gog_launch_line)
                    continue
                rows.append((key[0], key[1], kind, k, n, v, source))
            files['translated' if file_rows else 'nothing_translated'] += 1
    head = ['# Per-game fixes (docs/research/PEERS_2026-11-16.md C40): source of src/game_fixes_data.h '
            '(python3 scripts/game_fixes_gen.py).',
            f'# Made by: python3 -I scripts/game_fixes_gen.py extract <umu-protonfixes> --commit {commit}',
            f'# Source: umu-protonfixes (github.com/Open-Wine-Components/umu-protonfixes) {commit}, '
            'BSD-2-Clause, Copyright (c) 2018, Chris Simons;',
            '#   data only (env names/values, DLL load orders, arguments, registry values), no Python is carried.',
            '# Mapping and deny-lists: MihawkOS docs/PROTON_GAME_KNOWLEDGE.md ee6f530 (GPL-3.0-or-later).',
            '# Licence notice of the source (BSD-2-Clause): see THIRD_PARTY.md and the header of src/game_fixes_data.h.',
            '# Hand edits: keep the columns; --check refuses a row our runtime cannot take.']
    keyed = ('translated', 'nothing_translated')
    unkeyed = ('other_store', 'store_defaults', 'gog_keyed_by_steam_id', 'epic_keyed_by_steam_id', 'unknown_key')
    head.append(f'# Fix files: {sum(files[k] for k in keyed + unkeyed)}; keyed by a store id we know: '
                f'{files["translated"] + files["nothing_translated"]} ({files["translated"]} with rows); not keyed: ' +
                ', '.join(f'{k} {files[k]}' for k in unkeyed if files[k]))
    head.append('# Files with skipped calls: ' + ', '.join(f'{k} {files[k]}' for k in sorted(files)
                                                           if k not in keyed + unkeyed))
    head.append('# Skipped calls: ' + ', '.join(f'{k} {skipped[k]}' for k in sorted(skipped) if k not in unkeyed))
    return rows, head


def write_table(path, rows, head):
    def order(row):
        store, ident = row[0], row[1]
        return (STORES[store], int(ident) if ident.isdigit() else 0, ident)
    stable = sorted(rows, key=order)            # stable: rows of one game keep their order
    lines = head + ['\t'.join(COLUMNS)] + ['\t'.join(r) for r in stable]
    path.write_text('\n'.join(lines) + '\n', encoding='ascii')


# ======================================================================= table -> header

def _printable(text):
    return all(0x20 <= ord(c) < 0x7f for c in text)


def _reg_data(value):
    typ, _, data = value.partition(':')
    if typ == 'REG_SZ':
        if not _printable(data):
            raise TableError('REG_SZ data must be printable ASCII')
        return '"' + data.replace('\\', '\\\\').replace('"', '\\"') + '"'
    if typ == 'REG_DWORD':
        number = int(data, 0)
        if not 0 <= number <= 0xffffffff:
            raise TableError('REG_DWORD out of range')
        return f'dword:{number:08x}'
    if typ == 'REG_BINARY':
        if not re.fullmatch(r'([0-9a-fA-F]{2})+', data):
            raise TableError('REG_BINARY needs hex bytes')
        return 'hex:' + ','.join(data[i:i + 2].lower() for i in range(0, len(data), 2))
    raise TableError(f'registry type {typ!r} (REG_SZ, REG_DWORD, REG_BINARY)')


def parse_table(text):
    """Games in table order: [((store, id), [(kind, key, name, value, source)])]; raises TableError."""
    games, seen_header = collections.OrderedDict(), False
    for number, line in enumerate(text.splitlines(), 1):
        if not line or line.startswith('#'):
            continue
        cells = line.split('\t')
        if not seen_header:
            if cells != COLUMNS:
                raise TableError(f'line {number}: header must be {" ".join(COLUMNS)}')
            seen_header = True
            continue
        if len(cells) != len(COLUMNS):
            raise TableError(f'line {number}: {len(cells)} columns, {len(COLUMNS)} expected')
        store, ident, kind, key, name, value, source = cells
        try:
            row = check_row(store, ident, kind, key, name, value)
        except (TableError, ValueError) as e:
            raise TableError(f'line {number}: {e}') from None
        games.setdefault((store, ident), []).append((*row, source))
    if not seen_header:
        raise TableError('no header line')
    return games


def check_row(store, ident, kind, key, name, value):
    """(kind, key, name, value) as the C table holds them; raises TableError."""
    if store not in STORES:
        raise TableError(f'store {store!r}')
    if store in ('steam', 'gog'):
        if not re.fullmatch(r'[1-9][0-9]{0,9}', ident) or (store == 'steam' and int(ident) > 0x0fffffff) or int(ident) > 0xffffffff:
            raise TableError(f'{store} id {ident!r}')
    elif not re.fullmatch(r'[A-Za-z0-9._\-]{1,%d}' % EPIC_NAME_MAX, ident):
        raise TableError(f'epic appName {ident!r}')
    for cell in (key, name, value):
        if not _printable(cell):
            raise TableError('cells must be printable ASCII')
    if kind == 'env':
        got, why = _env_row(key, value)
        if got is None or (got, why) != (key, value) or name:
            raise TableError(f'env line {key}={value} is not one our title takes')
        return 'env', key, '', value
    if kind == 'dll':
        if not DLL_NAME.match(key) or _dll_reserved(key, value) or name or value not in ORDERS.values():
            raise TableError(f'dll override {key}={value}')
        return 'dll', key, '', value
    if kind == 'args':
        if store == 'gog':
            raise TableError("GOG arguments: the launch line is the FileTask's and the player's words (gog_launch_line)")
        if key or name or not value or value != value.strip() or '"' in value or '  ' in value:
            raise TableError('arguments: one trimmed value, single spaces, no quotes (the launch adds a row as words)')
        return 'args', '', '', value
    if kind == 'reg':
        root, sep, rest = key.partition('\\')
        if not sep or root.upper() not in HIVES or not rest or rest.endswith('\\') or '\\\\' in rest:
            raise TableError(f'registry key {key!r}')
        for pattern, category in REG_DENY:
            if pattern.search(rest):
                raise TableError(f'registry key {key!r} ({category})')
        hive, prefix = HIVES[root.upper()]
        hive_key = (prefix + rest).replace('\\', '\\\\')
        if len(hive_key) >= REG_KEY_MAX or any(c in hive_key for c in '[]'):
            raise TableError('registry key too long or with brackets')
        if not name and not value:
            return hive, hive_key, '', ''
        if not name or REG_NAME_BAD.search(name) or len(name) >= REG_NAME_MAX:
            raise TableError(f'registry value name {name!r}')
        data = _reg_data(value)
        if len(data) >= REG_DATA_MAX:
            raise TableError('registry data too long')
        return hive, hive_key, name, data
    raise TableError(f'kind {kind!r}')


def check_games(games):
    if len(games) > GAMES_MAX or sum(len(r) for r in games.values()) > ROWS_MAX:
        raise TableError('table larger than GAMES_MAX / ROWS_MAX')
    for (store, ident), rows in games.items():
        where = f'{store} {ident}'
        if len(rows) > PER_GAME_MAX:
            raise TableError(f'{where}: {len(rows)} rows (at most {PER_GAME_MAX})')
        env = [r for r in rows if r[0] == 'env']
        if len(env) > ENV_PER_GAME or len({r[1] for r in env}) != len(env):
            raise TableError(f'{where}: at most {ENV_PER_GAME} env lines, each name once')
        words = ' '.join(r[3] for r in rows if r[0] == 'args')
        if len(words) > ARGS_MAX:
            raise TableError(f'{where}: arguments longer than {ARGS_MAX} bytes')
        dlls = [r for r in rows if r[0] == 'dll']
        if len({r[1].lstrip('*') for r in dlls}) != len(dlls):
            raise TableError(f'{where}: a DLL named twice')
        if len(';'.join(f'{r[1]}={r[3]}' for r in dlls)) > DLL_MAX:
            raise TableError(f'{where}: DLL overrides longer than {DLL_MAX} bytes')
        regs = [(r[0], r[1].lower(), r[2].lower()) for r in rows if r[0].startswith('reg_') and r[2]]
        if len(set(regs)) != len(regs):
            raise TableError(f'{where}: a registry value set twice')


def c_string(text):
    return '"' + text.replace('\\', '\\\\').replace('"', '\\"') + '"'


BSD = """Copyright (c) 2018, Chris Simons

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE."""


def render(text):
    """src/game_fixes_data.h of the table text."""
    games = parse_table(text)
    check_games(games)
    meta = [l[2:] for l in text.splitlines() if l.startswith('# Source:') or l.startswith('# Made by:') or
            l.startswith('#   data only')]
    def order(item):
        (store, ident), _ = item
        return (STORES[store], int(ident) if store != 'epic' else 0, ident if store == 'epic' else '')
    ordered = sorted(games.items(), key=order)
    out = ['/* SPDX-License-Identifier: GPL-3.0-or-later AND BSD-2-Clause',
           ' * Generated by scripts/game_fixes_gen.py from assets/game_fixes.tsv - do not edit (PEERS C40, src/game_fixes.c).']
    out += [' * ' + m for m in meta]
    out += [' * The fixes are data derived from umu-protonfixes; its licence notice:', ' *']
    out += [(' * ' + l).rstrip() for l in BSD.splitlines()]
    out += [' */', '#ifndef PS5PCGL_GAME_FIXES_DATA_H', '#define PS5PCGL_GAME_FIXES_DATA_H']
    rows, index = [], []
    for (store, ident), game_rows in ordered:
        first = len(rows)
        for kind, key, name, value, source in game_rows:
            rows.append(f'    {{{KINDS[kind]},{c_string(key)},{c_string(name)},{c_string(value)}}},')
        number = ident if store != 'epic' else '0'
        epic = c_string(ident) if store == 'epic' else 'NULL'
        index.append(f'    {{{STORES[store]},{number}u,{epic},{first}u,{len(game_rows)}u}},')
    out.append(f'#define GAME_FIXES_DATA_GAMES {len(index)}u')
    out.append(f'#define GAME_FIXES_DATA_ROWS {len(rows)}u')
    out.append('/* {kind (GAME_FIX_*), key, name, value}: one game\'s rows in table order. */')
    out.append('static const GameFix game_fixes_rows[GAME_FIXES_DATA_ROWS+1]={')
    out += rows
    out.append('    {0,"","",""}};')
    out.append('/* {provider (PROVIDER_*), Steam app id / GOG product id, Epic appName, first row, rows}: sorted by provider,')
    out.append(' * number, then appName (game_fixes_find searches it in halves). */')
    out.append('static const GameFixGame game_fixes_games[GAME_FIXES_DATA_GAMES+1]={')
    out += index
    out.append('    {255,0u,NULL,0u,0u}};')
    out.append('#endif')
    return '\n'.join(out) + '\n'


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest='command')
    ex = sub.add_parser('extract', help='rewrite the table from an umu-protonfixes clone (read with ast, never executed)')
    ex.add_argument('clone')
    ex.add_argument('--commit', default='unknown')
    ex.add_argument('--out', default=str(TABLE))
    ap.add_argument('--check', action='store_true', help='compare with src/game_fixes_data.h instead of writing it')
    ap.add_argument('--table', default=str(TABLE))
    ap.add_argument('--header', default=str(HEADER))
    args = ap.parse_args(argv)
    if args.command == 'extract':
        rows, head = extract(args.clone, args.commit)
        out = Path(args.out)
        if out.exists():   # hand rows (source "manual...") stay
            kept = [tuple(l.split('\t')) for l in out.read_text(encoding='ascii').splitlines()
                    if l and not l.startswith('#') and l.split('\t')[-1].startswith('manual')]
            rows += kept
            if kept:
                head.append(f'# Hand rows (source "manual..."): {len(kept)}')
        write_table(Path(args.out), rows, head)
        games = len({(r[0], r[1]) for r in rows})
        print(f'game_fixes_gen: {len(rows)} rows of {games} games -> {args.out}')
        return 0
    try:
        text = render(Path(args.table).read_text(encoding='ascii'))
    except (TableError, UnicodeDecodeError, OSError) as e:
        print(f'game_fixes_gen: {args.table}: {e}', file=sys.stderr)
        return 1
    header = Path(args.header)
    if args.check:
        if not header.exists() or header.read_text(encoding='ascii') != text:
            print(f'game_fixes_gen: {header} differs from {args.table} (python3 scripts/game_fixes_gen.py)', file=sys.stderr)
            return 1
        return 0
    header.write_text(text, encoding='ascii')
    return 0


if __name__ == '__main__':
    sys.exit(main())
