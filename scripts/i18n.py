"""Translation catalogue tools (docs/I18N.md, design docs/research/I18N_DESIGN.md).

  codegen [--check]      lang/pl.lang + lang/en.lang -> src/i18n_keys.h, src/i18n_builtin.h (--check: headers current)
  check [file.lang ...]  syntax, UTF-8, limits, @max budgets, parameters, plural forms, markup, glyphs; without files the
                         built-in pl and en (both must be complete)
  extract [--check|--update] [--list]
                         Polish UI literals still in src/ and console/ (not yet in the catalogue); --check is the ratchet of
                         make test (the count may only go down, state in lang/extract-state.json), --update records the count
  pseudo [--out FILE]    the pseudo-language xx-long (+40%, accents, [brackets]) as a .lang file (tests only)
  capture [--lang L] [--view NAME] [--all] [--cut]
                         renders the screen-test views in L (xx-long by default) and lists the texts drawn without going
                         through the catalogue (in xx-long every catalogue text starts with '[')
No dependencies beyond the Python standard library."""
import argparse
import json
import math
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LANG = ROOT / 'lang'
KEYS_H = ROOT / 'src/i18n_keys.h'
BUILTIN_H = ROOT / 'src/i18n_builtin.h'
STATE = LANG / 'extract-state.json'
IGNORE = LANG / 'extract-ignore.txt'
MARKUP_ALLOW = LANG / 'markup-allow.txt'

# Limits (src/i18n.h; docs/research/I18N_DESIGN.md section 2.5)
FILE_LIMIT = 1 << 20
CONTENT_LIMIT = 384 << 10
KEY_LIMIT = 4096
VALUE_LIMIT = 1024
LINE_LIMIT = 2048
PARAMS_LIMIT = 8
PARAM_NAME = re.compile(r'[a-z_]{1,23}')
KEY_NAME = re.compile(r'[a-z0-9_]+(\.[a-z0-9_]+)+')
CODE = re.compile(r'[a-z]{2,3}(-[A-Za-z0-9]{2,8})?')
FORMS = ['zero', 'one', 'two', 'few', 'many', 'other']
PROTECTED = ('login.', 'lan.')
HEADERS = {'code', 'name', 'plural', 'decimal', 'group', 'format', 'source', 'license', 'max', 'script', 'keyboard'}
BIDI = set(range(0x202A, 0x202F)) | set(range(0x2066, 0x206A))


# ---- plural rules (mirror of src/i18n_plural.c; CLDR 42+, integers) ----
def _pl(n):
    return 'one' if n == 1 else 'few' if 2 <= n % 10 <= 4 and not 12 <= n % 100 <= 14 else 'many'


def _ru(n):
    return 'one' if n % 10 == 1 and n % 100 != 11 else 'few' if 2 <= n % 10 <= 4 and not 12 <= n % 100 <= 14 else 'many'


def _hr(n):
    c = _ru(n)
    return 'other' if c == 'many' else c


RULES = {
    'pl': (_pl, {'one', 'few', 'many'}),
    'en': (lambda n: 'one' if n == 1 else 'other', {'one', 'other'}),
    'es': (lambda n: 'one' if n == 1 else 'many' if n and n % 1000000 == 0 else 'other', {'one', 'many', 'other'}),
    'fr': (lambda n: 'one' if n in (0, 1) else 'many' if n and n % 1000000 == 0 else 'other', {'one', 'many', 'other'}),
    'ru': (_ru, {'one', 'few', 'many'}),
    'hr': (_hr, {'one', 'few', 'other'}),
    'cs': (lambda n: 'one' if n == 1 else 'few' if 2 <= n <= 4 else 'other', {'one', 'few', 'other'}),
    'sl': (lambda n: 'one' if n % 100 == 1 else 'two' if n % 100 == 2 else 'few' if n % 100 in (3, 4) else 'other',
           {'one', 'two', 'few', 'other'}),
    'ro': (lambda n: 'one' if n == 1 else 'few' if n == 0 or 1 <= n % 100 <= 19 else 'other', {'one', 'few', 'other'}),
    'none': (lambda n: 'other', {'other'}),
}
# Optional forms a rule accepts besides the required ones (pl/ru: 'other' is fractions only).
OPTIONAL = {'pl': {'other'}, 'ru': {'other'}}


class LangError(Exception):
    pass


def unescape(raw, where):
    """Value text -> (text, params in order). '\\{' is a literal brace; '{name}' a parameter."""
    out, params, i = [], [], 0
    while i < len(raw):
        ch = raw[i]
        if ch == '\\':
            nxt = raw[i + 1:i + 2]
            if nxt == 'n':
                out.append('\n')
            elif nxt == '\\':
                out.append('\\')
            elif nxt == '{':
                out.append('\x00{')   # literal brace (marker removed below)
            else:
                raise LangError(f'{where}: unknown escape \\{nxt}')
            i += 2
            continue
        if ch == '{':
            end = raw.find('}', i)
            name = raw[i + 1:end] if end > i else ''
            if end < 0 or not PARAM_NAME.fullmatch(name):
                raise LangError(f'{where}: "{{" must start a parameter {{name}} ([a-z_], up to 23) — a literal brace is \\{{')
            params.append(name)
            out.append('{' + name + '}')
            i = end + 1
            continue
        out.append(ch)
        i += 1
    text = ''.join(out)
    literal = [m.start() for m in re.finditer('\x00{', text)]
    return text, params, literal


class Catalog:
    def __init__(self, path):
        self.path = Path(path)
        self.header = {}
        self.values = {}      # key -> {form or None: text}
        self.params = {}      # key -> ordered unique parameter names (union of forms)
        self.form_params = {}  # (key, form) -> set
        self.max = {}         # key -> @max
        self.lines = {}       # key -> first line
        self.empty = 0


def parse(path, markup_allow=frozenset()):
    path = Path(path)
    data = path.read_bytes()
    if len(data) > FILE_LIMIT:
        raise LangError(f'{path.name}: file larger than {FILE_LIMIT} B')
    if data.startswith(b'\xef\xbb\xbf'):
        data = data[3:]
    try:
        text = data.decode('utf-8', errors='strict')
    except UnicodeDecodeError as e:
        raise LangError(f'{path.name}: invalid UTF-8 at byte {e.start}') from None
    cat = Catalog(path)
    pending_max = None
    content = 0
    for number, line in enumerate(text.split('\n'), 1):
        where = f'{path.name}:{number}'
        if line.endswith('\r'):
            line = line[:-1]
        if len(line.encode()) > LINE_LIMIT:
            raise LangError(f'{where}: line longer than {LINE_LIMIT} B')
        stripped = line.strip()
        if not stripped or stripped.startswith('#'):
            continue
        if stripped.startswith('@'):
            name, sep, value = stripped[1:].partition('=')
            name, value = name.strip(), value.split('#', 1)[0].strip() if name.strip() == 'source' else value.strip()
            if not sep or name not in HEADERS:
                raise LangError(f'{where}: unknown header @{name}')
            if name == 'max':
                if not value.isdigit() or not 0 < int(value) <= VALUE_LIMIT:
                    raise LangError(f'{where}: @max must be 1..{VALUE_LIMIT}')
                pending_max = int(value)
                continue
            if name in cat.header:
                raise LangError(f'{where}: header @{name} twice')
            cat.header[name] = value
            continue
        key, sep, raw = line.partition('=')
        key, raw = key.strip(), raw.strip()
        if not sep:
            raise LangError(f'{where}: expected "key = text"')
        form = None
        m = re.fullmatch(r'(.+)\[(\w+)\]', key)
        if m:
            key, form = m.group(1), m.group(2)
            if form not in FORMS:
                raise LangError(f'{where}: unknown plural form [{form}]')
        if not KEY_NAME.fullmatch(key):
            raise LangError(f'{where}: bad key name "{key}" (area.element[.variant], [a-z0-9_])')
        value, params, literal = unescape(raw, where)
        for ch in value:
            cp = ord(ch)
            if (cp < 0x20 and ch not in '\n\x00') or 0x7f <= cp < 0xa0:
                raise LangError(f'{where}: control character U+{cp:04X}')
            if cp in BIDI:
                raise LangError(f'{where}: direction control U+{cp:04X}')
        plain = value.replace('\x00', '')
        if key not in markup_allow and ('://' in plain or 'www.' in plain or '<' in plain):
            raise LangError(f'{where}: addresses and markup ("://", "www.", "<") are not allowed in texts')
        if len(plain.encode()) > VALUE_LIMIT:
            raise LangError(f'{where}: text longer than {VALUE_LIMIT} B')
        if len(set(params)) > PARAMS_LIMIT:
            raise LangError(f'{where}: more than {PARAMS_LIMIT} parameters')
        if not plain:
            cat.empty += 1   # an empty value is a missing key
            pending_max = None
            continue
        forms = cat.values.setdefault(key, {})
        if form in forms or (form is None and forms) or (form is not None and None in forms):
            raise LangError(f'{where}: key {key}{"[" + form + "]" if form else ""} twice')
        forms[form] = value
        cat.form_params[(key, form)] = set(params)
        cat.params.setdefault(key, [])
        for p in params:
            if p not in cat.params[key]:
                cat.params[key].append(p)
        cat.lines.setdefault(key, number)
        if pending_max is not None:
            cat.max[key] = pending_max
            pending_max = None
        content += len(plain.encode()) + 1
        if len(cat.values) > KEY_LIMIT:
            raise LangError(f'{where}: more than {KEY_LIMIT} keys')
        if content > CONTENT_LIMIT:
            raise LangError(f'{where}: texts larger than {CONTENT_LIMIT} B')
    code = cat.header.get('code', '')
    if not CODE.fullmatch(code):
        raise LangError(f'{path.name}: @code missing or not a language code')
    if not cat.header.get('name'):
        raise LangError(f'{path.name}: @name missing')
    rule = cat.header.get('plural', '')
    if rule not in RULES:
        raise LangError(f'{path.name}: @plural must be one of {", ".join(RULES)}')
    if cat.header.get('format', '1') != '1':
        raise LangError(f'{path.name}: @format {cat.header.get("format")} not supported')
    required, allowed = RULES[rule][1], RULES[rule][1] | OPTIONAL.get(rule, set())
    for key, forms in cat.values.items():
        if None in forms:
            continue
        extra = set(forms) - allowed
        if extra:
            raise LangError(f'{path.name}:{cat.lines[key]}: {key}: form(s) {sorted(extra)} not used by @plural {rule}')
        missing = required - set(forms)
        if missing:
            raise LangError(f'{path.name}:{cat.lines[key]}: {key}: missing plural form(s) {sorted(missing)} of @plural {rule}')
    return cat


def markup_allow():
    if not MARKUP_ALLOW.exists():
        return frozenset()
    return frozenset(l.strip() for l in MARKUP_ALLOW.read_text().splitlines() if l.strip() and not l.startswith('#'))


def atlas_codes():
    text = (ROOT / 'assets/font_data.h').read_text()
    m = re.search(r'ui_glyphs_small\[\] = \{(.*?)\};', text, re.S)
    return {int(c) for c in re.findall(r'\{(\d+),', m.group(1))}


def compare(source, target):
    """Errors of target against the source catalogue (parameters, forms); returns (errors, unknown keys)."""
    errors, unknown = [], []
    for key, forms in target.values.items():
        if key not in source.values:
            unknown.append(key)
            continue
        src_plural, tgt_plural = None not in source.values[key], None not in forms
        if src_plural != tgt_plural:
            errors.append(f'{target.path.name}:{target.lines[key]}: {key}: {"plural forms" if src_plural else "a single text"} expected')
            continue
        want = set(source.params[key])
        for form in forms:
            have = target.form_params[(key, form)]
            ok = have == want or (form == 'one' and have == want - {'count'})
            if not ok:
                errors.append(f'{target.path.name}:{target.lines[key]}: {key}{"[" + form + "]" if form else ""}: parameters '
                              f'{sorted(have)} differ from {sorted(want)}')
        for form, value in forms.items():
            for at in (m.start() for m in re.finditer('\x00{', value)):
                name = re.match(r'\{([a-z_]+)\}', value[at + 1:])
                if name and name.group(1) in want:
                    errors.append(f'{target.path.name}:{target.lines[key]}: {key}: \\{{{name.group(1)}}} looks like a parameter')
    return errors, unknown


def budgets(source, cat):
    errors = []
    for key, limit in source.max.items():
        for form, value in cat.values.get(key, {}).items():
            size = len(value.replace('\x00', '').encode())
            if size > limit:
                errors.append(f'{cat.path.name}:{cat.lines[key]}: {key}{"[" + form + "]" if form else ""}: {size} B > @max {limit}')
    return errors


def glyphs(cat, codes):
    missing = {}
    for key, forms in cat.values.items():
        for value in forms.values():
            for ch in value.replace('\x00', ''):
                if ch != '\n' and ord(ch) not in codes:
                    missing.setdefault(ch, key)
    return [f'{cat.path.name}: {key}: no glyph for U+{ord(ch):04X} {ch!r} in the font atlas' for ch, key in missing.items()]


def builtin(lang_dir=None):
    allow = markup_allow()
    folder = Path(lang_dir) if lang_dir else LANG
    pl, en = parse(folder / 'pl.lang', allow), parse(folder / 'en.lang', allow)
    if pl.header['code'] != 'pl' or en.header['code'] != 'en':
        raise LangError('lang/pl.lang and lang/en.lang must declare @code pl / en')
    return pl, en


def check_builtin(pl, en):
    errors, unknown = compare(pl, en)
    errors += [f'en.lang: key {k} not in pl.lang' for k in unknown]
    errors += [f'en.lang: key {k} missing (built-in English must be complete)' for k in pl.values if k not in en.values]
    errors += budgets(pl, pl) + budgets(pl, en)
    codes = atlas_codes()
    errors += glyphs(pl, codes) + glyphs(en, codes)
    for key in pl.values:
        if key in en.max:
            errors.append(f'en.lang: @max for {key} belongs in pl.lang')
    return errors


# ---- code generation ----
def c_string(text):
    out = []
    for ch in text:
        if ch == '\\':
            out.append('\\\\')
        elif ch == '"':
            out.append('\\"')
        elif ch == '\n':
            out.append('\\n')
        elif ch == '?':
            out.append('\\?')
        else:
            out.append(ch)
    return '"' + ''.join(out) + '"'


def enum_name(key):
    return 'I18N_' + key.upper().replace('.', '_')


PSEUDO_MAP = str.maketrans('acegiklnorstuwyzACEGINOSUYZ', 'áçéĝîķļñöŕšţûŵýžÅÇÉĜÎÑÖŠÛÝŽ')


def pseudo_text(text):
    parts = re.split(r'(\{[a-z_]+\}|\n)', text)
    body = ''.join(p if p.startswith('{') or p == '\n' else p.translate(PSEUDO_MAP) for p in parts)
    return '[' + body + ' ' + '~' * max(1, math.ceil(len(text.replace('\x00', '')) * 0.4)) + ']'


def table(name, keys, cat, rule, transform=lambda t: t):
    pool, at, masks, size = ['"\\0"'], [], [], 1
    for key in keys:
        forms = cat.values[key]
        if None in forms:
            text = transform(forms[None].replace('\x00', ''))
            at.append(size); masks.append(0)
            pool.append(c_string(text + '\0').replace('\x00', '\\0'))
            size += len(text.encode()) + 1
            continue
        at.append(size)
        mask = 0
        for i, form in enumerate(FORMS):
            if form in forms:
                text = transform(forms[form].replace('\x00', ''))
                mask |= 1 << i
                pool.append(c_string(text + '\0').replace('\x00', '\\0'))
                size += len(text.encode()) + 1
        masks.append(mask)
    lines = [f'static const char i18n_pool_{name}[{size + 1}] =']
    lines += ['    ' + p for p in pool]
    lines[-1] += ';'
    lines.append(f'static const uint32_t i18n_at_{name}[I18N_KEY_COUNT] = {{' + ','.join(map(str, at)) + '};')
    lines.append(f'static const uint8_t i18n_mask_{name}[I18N_KEY_COUNT] = {{' + ','.join(map(str, masks)) + '};')
    lines.append(f'static const I18nTable i18n_table_{name} = {{i18n_pool_{name}, sizeof(i18n_pool_{name}), i18n_at_{name}, '
                 f'i18n_mask_{name}, I18N_KEY_COUNT, I18N_RULE_{rule.upper()}}};')
    return lines


def generated(pl, en):
    keys = sorted(pl.values)
    head = ['/* SPDX-License-Identifier: GPL-3.0-or-later */',
            '/* Generated by scripts/i18n.py codegen from lang/pl.lang; do not edit (docs/I18N.md). */']
    keys_h = head + ['#ifndef PS5PCGL_I18N_KEYS_H', '#define PS5PCGL_I18N_KEYS_H',
                     '/* Catalogue keys: compile-time indexes only - never stored on disk or sent anywhere (they change when keys are',
                     ' * added). Persistent data keeps its own codes (e.g. GAME_REASON_*) and resolves texts on the UI thread. */',
                     'enum {']
    keys_h += [f'    {enum_name(k)},   /* {k}{" [plural]" if None not in pl.values[k] else ""} */' for k in keys]
    keys_h += ['    I18N_KEY_COUNT', '};', '#endif', '']
    info = []
    for k in keys:
        params = ','.join(pl.params[k])
        flags = ['0']
        if None not in pl.values[k]:
            flags.append('I18N_KEY_PLURAL')
        if k.startswith(PROTECTED):
            flags.append('I18N_KEY_PROTECTED')
        info.append(f'    {{{c_string(k)}, {c_string(params) if params else "NULL"}, {pl.max.get(k, 0)}, {"|".join(flags[1:]) or "0"}}},')
    body = head + ['/* Included only by src/i18n.c: key metadata and the built-in Polish and English tables (one string pool per',
                   ' * language, offsets instead of pointers: no relocations). Plural keys keep their forms one after another in',
                   ' * FORMS order; mask = the forms present (bit = I18N_ZERO..I18N_OTHER), 0 = a single text. */',
                   '#ifndef PS5PCGL_I18N_BUILTIN_H', '#define PS5PCGL_I18N_BUILTIN_H',
                   f'static const I18nKeyInfo i18n_key_table[I18N_KEY_COUNT] = {{']
    body += info + ['};']
    body += table('pl', keys, pl, pl.header['plural'])
    body += table('en', keys, en, en.header['plural'])
    body += ['#ifdef I18N_PSEUDO   /* tests only: xx-long = English with accents, [brackets] and +40% (scripts/i18n.py pseudo) */']
    body += table('pseudo', keys, en, 'en', pseudo_text)
    body += ['#endif', '#endif', '']
    return '\n'.join(keys_h), '\n'.join(body)


def write_or_check(files, check_only):
    stale = [p for p, text in files if not p.exists() or p.read_text() != text]
    if check_only:
        if stale:
            raise LangError('Stale ' + ', '.join(str(p.relative_to(ROOT)) for p in stale) + '; run python3 scripts/i18n.py codegen.')
        return
    for p, text in files:
        if p in stale:
            p.write_text(text)


def cmd_codegen(args):
    pl, en = builtin(args.lang_dir)
    errors = check_builtin(pl, en)
    if errors:
        raise LangError('\n'.join(errors))
    keys_h, builtin_h = generated(pl, en)
    out = Path(args.out_dir) if args.out_dir else None
    files = [((out or KEYS_H.parent) / KEYS_H.name, keys_h), ((out or BUILTIN_H.parent) / BUILTIN_H.name, builtin_h)]
    write_or_check(files, args.check)
    if not args.check:
        print(f'i18n codegen: {len(pl.values)} keys')


def unused_keys(pl):
    """Keys no source names: by I18N_* constant (src/, console/; not the generated headers) or by the quoted key name
    (i18n.c looks the fmt.* keys up by name, i18n_language_name builds "lang.name.<code>")."""
    sources = [p for p in sorted((ROOT / 'src').glob('*.[ch]')) if p.name not in (KEYS_H.name, BUILTIN_H.name)]
    sources += sorted((ROOT / 'console').rglob('*.[ch]'))
    sources += sorted((ROOT / 'steam_online').glob('*.[ch]'))
    used = ' '.join(p.read_text(errors='replace') for p in sources)
    # scripts/lan_assets.py converts {{key}} into an I18N_LAN_WEB_* reference at build time.
    markup = (ROOT / 'assets/lan/index.html').read_text()
    used += ' ' + ' '.join(enum_name('lan.web.' + key) for key in re.findall(r'\{\{([a-z0-9_]+)\}\}', markup))
    return [k for k in pl.values if enum_name(k) not in used and f'"{k}"' not in used and not k.startswith('lang.name.')]


def cmd_check(args):
    pl, en = builtin()
    errors = check_builtin(pl, en)
    report = {'keys': len(pl.values), 'pl': 100, 'en': 100}
    allow = markup_allow()
    codes = atlas_codes()
    for name in args.files:
        cat = parse(name, allow)
        errs, unknown = compare(pl, cat)
        errs += budgets(pl, cat) + glyphs(cat, codes)
        for key in cat.values:
            if key.startswith(PROTECTED):
                errs.append(f'{cat.path.name}: {key}: login.* and lan.* come only from the built-in Polish and English')
        done = sum(1 for k in pl.values if k in cat.values)
        report[cat.header['code']] = round(100 * done / max(1, len(pl.values)))
        report[cat.header['code'] + '_unknown'] = len(unknown)
        errors += errs
    report['unused_keys'] = len(unused_keys(pl))
    if errors:
        raise LangError('\n'.join(errors))
    print(json.dumps(report))


# ---- extract: Polish literals left in the sources ----
POLISH_CHARS = set('ąćęłńóśźżĄĆĘŁŃÓŚŹŻ')
POLISH_WORDS = set('''nie tak brak jest oraz albo lub gry gra gier konto konta kont zapisz wstecz anuluj wybierz pobierz zainstaluj
graj ustawienia biblioteka biblioteki szukaj zamknij wszystkie zmien wartosc dziala polaczono logowanie pobieranie instalacja
nosnik plik pliki sesja ponownie uruchom wyloguj zaloguj pomoc przez jako dla bez przy kafelek ekran okladka nieznany gotowe
wczytywanie zapisywanie odinstaluj sprawdz aktualizuj ulubione synchronizacja chmura wersja blad bledu kafelka zainstalowano
uprawnienia poprawione nietkniete rejestracja nieudana etap dane aplikacji sterowanie gotowe testu wylaczone wlaczone
nazwa ostatnio rozmiar miejsca wolne zajete uruchamianie odinstalowano zakladka'''.split())
SOURCES_GLOBS = ['src/*.c', 'src/*.h', 'console/*.c', 'console/*.h']
SKIP = {'steam_roots.h', 'font_data.h', 'i18n_builtin.h', 'i18n_keys.h'}


def c_literals(text):
    """(line, literal) of every string literal (adjacent literals joined), comments and char literals skipped."""
    out, i, n, line = [], 0, len(text), 1
    current, start, last_end = None, 0, -1
    while i < n:
        c = text[i]
        if c == '\n':
            line += 1; i += 1; continue
        if text.startswith('//', i):
            j = text.find('\n', i); i = n if j < 0 else j; continue
        if text.startswith('/*', i):
            j = text.find('*/', i + 2); j = n if j < 0 else j + 2
            line += text.count('\n', i, j); i = j; continue
        if c == "'":
            j = i + 1
            while j < n and text[j] != "'":
                j += 2 if text[j] == '\\' else 1
            i = j + 1; continue
        if c == '"':
            j, buf = i + 1, []
            while j < n and text[j] != '"':
                if text[j] == '\\' and j + 1 < n:
                    e = text[j + 1]
                    buf.append({'n': '\n', 't': '\t', '"': '"', '\\': '\\', '0': '\0'}.get(e, e)); j += 2
                else:
                    if text[j] == '\n':
                        line += 1
                    buf.append(text[j]); j += 1
            s = ''.join(buf)
            if current is not None and text[last_end:i].strip() == '':
                current += s
            else:
                if current is not None:
                    out.append((start, current))
                current, start = s, line
            last_end = j + 1
            i = j + 1; continue
        if current is not None and not c.isspace():
            out.append((start, current)); current = None
        i += 1
    if current is not None:
        out.append((start, current))
    return out


def load_ignore():
    rules, strips = [], []
    if IGNORE.exists():
        for raw in IGNORE.read_text().splitlines():
            if not raw.strip() or raw.startswith('#'):
                continue
            glob, rest = raw.split('\t', 1) if '\t' in raw else raw.split(None, 1)
            if glob == 'strip':
                strips.append(rest)
            else:
                rules.append((glob, re.compile(rest, re.S)))
    return rules, strips


def is_ui_polish(s):
    if any(ch in POLISH_CHARS for ch in s):
        return True
    words = re.findall(r'[A-Za-z]+', s)
    if not any(w.lower() in POLISH_WORDS for w in words):
        return False
    if ' ' not in s and re.search(r'[/_.=]', s):   # a path, file name or identifier
        return False
    return True


def extract():
    rules, strips = load_ignore()
    found = []
    for pattern in SOURCES_GLOBS:
        for path in sorted(ROOT.glob(pattern)):
            if path.name in SKIP:
                continue
            rel = str(path.relative_to(ROOT))
            for line, lit in c_literals(path.read_text(errors='replace')):
                s = lit
                for strip in strips:
                    s = s.replace(strip, '')
                if not is_ui_polish(s):
                    continue
                if any(Path(rel).match(g) and r.fullmatch(lit) for g, r in rules):
                    continue
                found.append((rel, line, lit))
    return found


def cmd_extract(args):
    found = extract()
    files = {}
    for rel, _, _ in found:
        files[rel] = files.get(rel, 0) + 1
    state = {'total': len(found), 'files': dict(sorted(files.items()))}
    if args.list:
        for rel, line, lit in found:
            print(f'{rel}:{line}: {json.dumps(lit, ensure_ascii=False)}')
    if args.update:
        STATE.write_text(json.dumps(state, indent=1, ensure_ascii=False) + '\n')
    if args.check:
        saved = json.loads(STATE.read_text())
        if len(found) > saved['total']:
            grown = {f: c - saved['files'].get(f, 0) for f, c in files.items() if c > saved['files'].get(f, 0)}
            raise LangError(f'i18n extract: {len(found)} Polish UI literals outside lang/ (ratchet {saved["total"]}); new in '
                            f'{grown}. Move them to lang/*.lang (docs/I18N.md) or, for a non-UI string, lang/extract-ignore.txt.')
        if len(found) < saved['total']:
            print(f'i18n extract: {len(found)} < ratchet {saved["total"]} - lower it with: python3 scripts/i18n.py extract --update')
    if not args.list:
        print(json.dumps(state, ensure_ascii=False))


def cmd_pseudo(args):
    pl, en = builtin()
    lines = ['# Pseudo-language for tests (scripts/i18n.py pseudo): English with accents, [brackets], +40%.',
             '@code = xx-long', '@name = [Pšéûðö]', '@plural = en', '@decimal = .', '@format = 1', '']
    for key in sorted(en.values):
        for form, value in en.values[key].items():
            text = pseudo_text(value.replace('\x00', '')).replace('\\', '\\\\').replace('\n', '\\n')
            lines.append(f'{key}{"[" + form + "]" if form else ""} = {text}')
    out = '\n'.join(lines) + '\n'
    if args.out:
        Path(args.out).write_text(out)
    else:
        sys.stdout.write(out)


def cmd_capture(args):
    sys.path.insert(0, str(ROOT / 'tests'))
    from test_ui_screens import SOURCES   # noqa: E402 (the screens harness and its sources)
    with tempfile.TemporaryDirectory() as tmp:
        program = Path(tmp) / 'ui-screens-capture'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-DI18N_PSEUDO', '-I', str(ROOT / 'src'),
                        *[str(ROOT / s) for s in SOURCES], '-o', str(program)], check=True)
        result = subprocess.run([str(program), 'capture', args.lang], capture_output=True, text=True, timeout=900)
        if result.returncode not in (0, 1):
            raise LangError(result.stderr[-2000:])
        report = json.loads(result.stdout.strip().splitlines()[-1])
    total, unique = 0, set()
    for view in report['capture']:
        if args.view and view['name'] != args.view:
            continue
        unique.update(view['literals'])
        texts = view['literals'] if not args.all else view['literals'] + view['catalog']
        total += len(view['literals'])
        cut = view.get('cut', []) if args.cut else []
        if texts or cut:
            print(f'== {view["name"]} ({len(view["literals"])} outside the catalogue)')
            for t in texts:
                print('   ' + json.dumps(t, ensure_ascii=False))
            for t in cut:
                print('   cut: ' + json.dumps(t, ensure_ascii=False))
    print(json.dumps({'lang': args.lang, 'views': len(report['capture']), 'outside_catalogue': total, 'unique': len(unique),
                      'truncated': report.get('truncated', 0)}))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    p = sub.add_parser('codegen'); p.add_argument('--check', action='store_true'); p.add_argument('--out-dir')
    p.add_argument('--lang-dir', help='catalogues to generate from (tests: fixtures); default lang/')
    p = sub.add_parser('check'); p.add_argument('files', nargs='*')
    p = sub.add_parser('extract'); p.add_argument('--check', action='store_true'); p.add_argument('--update', action='store_true')
    p.add_argument('--list', action='store_true')
    p = sub.add_parser('pseudo'); p.add_argument('--out')
    p = sub.add_parser('capture'); p.add_argument('--lang', default='xx-long'); p.add_argument('--view'); p.add_argument('--all', action='store_true')
    p.add_argument('--cut', action='store_true', help='also list the catalogue texts drawn shortened')
    args = parser.parse_args()
    try:
        {'codegen': cmd_codegen, 'check': cmd_check, 'extract': cmd_extract, 'pseudo': cmd_pseudo, 'capture': cmd_capture}[args.command](args)
    except LangError as e:
        print(e, file=sys.stderr)
        sys.exit(1)


if __name__ == '__main__':
    main()
