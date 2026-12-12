/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(epic): Epic launch command line for prospero-win and EOS detection | Wiersz poleceń startu gry Epic dla prospero-win i wykrywanie EOS
 * Epic launch arguments for prospero-win and EOS detection (Epic B, DESIGN_H.md §3 "Start").
 * Argument order follows Legendary core.py get_launch_parameters (EPIC_RESEARCH.md §4); no code
 * was copied. The line is assembled in the caller's EpicLaunchArgs only (no heap, no other copy),
 * checked against prospero_arguments_check and wiped on every failure path. */
#include "epic_launch.h"
#include "app_paths.h"
#include "i18n.h"
#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#define SCAN_PATH 1024u
#ifdef EPIC_LAUNCH_TEST_WIPE_HOOK
void EPIC_LAUNCH_TEST_WIPE_HOOK(const void *data, size_t size);
#endif

void epic_launch_secure_zero(void *data, size_t size)
{
    volatile unsigned char *p = (volatile unsigned char *)data;
    if (!p) return;
    while (size--) *p++ = 0;
}
void epic_launch_args_wipe(EpicLaunchArgs *args) { if (args) epic_launch_secure_zero(args, sizeof(*args)); }

static int is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static int is_alnum(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
/* [A-Za-z0-9] plus the given extra characters, 1..max bytes. */
static int token_ok(const char *s, size_t max, const char *extra)
{
    if (!s || !*s) return 0;
    size_t n = 0;
    for (; s[n]; ++n) { if (n >= max || !(is_alnum(s[n]) || (s[n] && strchr(extra, s[n])))) return 0; }
    return 1;
}
static int account_ok(const char *s)
{
    if (!s) return 0;
    size_t n = 0;
    for (; s[n]; ++n) if (n >= 32 || !is_hex(s[n])) return 0;
    return n == 32;
}
static const char *trim(const char *s, size_t *n)
{
    if (!s) { *n = 0; return ""; }
    while (*s == ' ') ++s;
    size_t k = strlen(s);
    while (k && s[k - 1] == ' ') --k;
    *n = k;
    return s;
}
/* Free text taken verbatim (manifest command, profile): printable strict UTF-8, balanced quotes. */
static int text_check(const char *s)
{
    if (!s) return EPIC_LAUNCH_OK;
    int rc = prospero_arguments_check(s);
    return rc == PROSPERO_ARGS_OK ? EPIC_LAUNCH_OK : rc == PROSPERO_ARGS_LONG ? EPIC_LAUNCH_TOO_LONG : EPIC_LAUNCH_COMMAND;
}
/* Display name usable inside "...": non-empty, bounded, no quote, printable UTF-8. */
static int name_ok(const char *s)
{
    if (!s || !*s || strnlen(s, EPIC_LAUNCH_NAME_MAX + 1) > EPIC_LAUNCH_NAME_MAX || strchr(s, '"')) return 0;
    return prospero_arguments_check(s) == PROSPERO_ARGS_OK;
}
static int ovt_ok(const char *s)
{
    if (!s || !*s || strnlen(s, EPIC_LAUNCH_PATH_MAX + 1) > EPIC_LAUNCH_PATH_MAX || strchr(s, '"')) return 0;
    return prospero_arguments_check(s) == PROSPERO_ARGS_OK;
}
static int params_check(const EpicLaunchParams *p)
{
    if (!p || !p->app_name || !p->account_id || !p->sandbox_id) return EPIC_LAUNCH_INVALID;
    if (!token_ok(p->app_name, EPIC_LAUNCH_APP_NAME_MAX, "._-")) return EPIC_LAUNCH_APP_NAME;
    if (!account_ok(p->account_id)) return EPIC_LAUNCH_ACCOUNT;
    if (!token_ok(p->sandbox_id, EPIC_LAUNCH_APP_NAME_MAX, "._-")) return EPIC_LAUNCH_SANDBOX;
    if (p->locale && *p->locale && !token_ok(p->locale, EPIC_LAUNCH_LOCALE_MAX - 1, "_-")) return EPIC_LAUNCH_LOCALE;
    if (p->deployment_id && *p->deployment_id && !token_ok(p->deployment_id, EPIC_LAUNCH_APP_NAME_MAX, "._-")) return EPIC_LAUNCH_DEPLOYMENT;
    if (p->ovt_path && *p->ovt_path && !ovt_ok(p->ovt_path)) return EPIC_LAUNCH_OVT_PATH;
    int rc;
    if ((rc = text_check(p->launch_command)) || (rc = text_check(p->extra_command)) || (rc = text_check(p->profile_arguments))) return rc;
    return EPIC_LAUNCH_OK;
}

unsigned epic_launch_count_words(const char *t)
{
    unsigned n = 0;
    if (!t) return 0;
    for (;;) {
        while (*t == ' ' || *t == '\t') ++t;
        if (!*t) return n;
        ++n;
        for (int q = 0; *t && (q || (*t != ' ' && *t != '\t')); ++t) if (*t == '"') q = !q;
    }
}

/* Bounded writer into EpicLaunchArgs.arguments; over = the line no longer fits. */
typedef struct {char *buf;size_t len,cap;int over;} Line;
static void put(Line *l, const char *s, size_t n)
{
    if (l->over || n > l->cap - l->len) { l->over = 1; return; }
    memcpy(l->buf + l->len, s, n); l->len += n;
}
static void puts_(Line *l, const char *s) { put(l, s, strlen(s)); }
static void word(Line *l, const char *s, size_t n) { if (!n) return; if (l->len) put(l, " ", 1); put(l, s, n); }
static void opt(Line *l, const char *key, const char *value, int quoted)
{
    if (l->len) put(l, " ", 1);
    puts_(l, key);
    if (quoted) put(l, "\"", 1);
    puts_(l, value);
    if (quoted) put(l, "\"", 1);
}
static void compose(const EpicLaunchParams *p, const char *code, int with_name, Line *l)
{
    size_t n; const char *s;
    s = trim(p->launch_command, &n); word(l, s, n);
    s = trim(p->extra_command, &n); word(l, s, n);
    opt(l, "-AUTH_LOGIN=unused", "", 0);
    opt(l, "-AUTH_PASSWORD=", code, 0);
    opt(l, "-AUTH_TYPE=exchangecode", "", 0);
    opt(l, "-epicapp=", p->app_name, 0);
    opt(l, "-epicenv=Prod", "", 0);
    if (p->ovt_path && *p->ovt_path) opt(l, "-epicovt=", p->ovt_path, 1);
    opt(l, "-EpicPortal", "", 0);
    if (with_name) opt(l, "-epicusername=", p->display_name, 1);
    opt(l, "-epicuserid=", p->account_id, 0);
    opt(l, "-epiclocale=", p->locale && *p->locale ? p->locale : EPIC_LAUNCH_DEFAULT_LOCALE, 0);
    opt(l, "-epicsandboxid=", p->sandbox_id, 0);
    if (p->deployment_id && *p->deployment_id) opt(l, "-epicdeploymentid=", p->deployment_id, 0);
    s = trim(p->profile_arguments, &n); word(l, s, n);
}

int epic_launch_build(const EpicLaunchParams *params, const char *exchange_code, EpicLaunchArgs *out)
{
    if (!out) return EPIC_LAUNCH_INVALID;
    epic_launch_args_wipe(out);
    int rc = params_check(params);
    if (rc) return rc;
    if (!token_ok(exchange_code, EPIC_LAUNCH_EXCHANGE_MAX - 1, "")) return EPIC_LAUNCH_EXCHANGE;
    unsigned flags = 0;
    int with_name = params->display_name && *params->display_name;
    if (with_name && !name_ok(params->display_name)) { with_name = 0; flags |= EPIC_LAUNCH_USERNAME_UNSAFE; }
    if (params->ovt_path && *params->ovt_path) flags |= EPIC_LAUNCH_HAS_OVT;
    if (params->deployment_id && *params->deployment_id) flags |= EPIC_LAUNCH_HAS_DEPLOYMENT;
    for (;;) {
        Line l = {out->arguments, 0, PROSPERO_ARGUMENTS_MAX, 0};
        compose(params, exchange_code, with_name, &l);
        unsigned words = 0;
        if (!l.over) { out->arguments[l.len] = 0; words = epic_launch_count_words(out->arguments); }
        if (!l.over && words <= EPIC_LAUNCH_WORDS_MAX) { out->length = l.len; out->words = words; break; }
        epic_launch_args_wipe(out);
        if (!with_name) return l.over ? EPIC_LAUNCH_TOO_LONG : EPIC_LAUNCH_TOO_MANY_WORDS;
        with_name = 0; flags |= EPIC_LAUNCH_USERNAME_DROPPED;
    }
    out->flags = flags;
    /* Every piece was checked; the whole line must still satisfy the runtime parser. */
    rc = prospero_arguments_check(out->arguments);
    if (rc) { epic_launch_args_wipe(out); return rc == PROSPERO_ARGS_LONG ? EPIC_LAUNCH_TOO_LONG : EPIC_LAUNCH_COMMAND; }
    return EPIC_LAUNCH_OK;
}

int epic_launch_prepare(const EpicLaunchParams *params, EpicExchangeFn exchange, void *ctx, const char *access_token,
                        atomic_int *cancel, EpicLaunchArgs *out, int *exchange_error)
{
    if (exchange_error) *exchange_error = 0;
    if (!out) return EPIC_LAUNCH_INVALID;
    epic_launch_args_wipe(out);
    if (!exchange || !access_token || !*access_token) return EPIC_LAUNCH_INVALID;
    int rc = params_check(params);
    if (rc) return rc; /* a malformed request must not burn a single-use exchange code */
    /* Pre-flight with a typical-length placeholder: an over-long line fails here, not after the exchange. */
    char probe[EPIC_LAUNCH_EXCHANGE_TYPICAL + 1];
    memset(probe, '0', EPIC_LAUNCH_EXCHANGE_TYPICAL); probe[EPIC_LAUNCH_EXCHANGE_TYPICAL] = 0;
    rc = epic_launch_build(params, probe, out);
    epic_launch_args_wipe(out);
    if (rc) return rc;
    if (cancel && atomic_load(cancel)) return EPIC_LAUNCH_CANCELLED;
    char code[EPIC_LAUNCH_EXCHANGE_MAX];
    memset(code, 0, sizeof(code));
    int erc = exchange(ctx, access_token, code, sizeof(code), cancel);
    if (exchange_error) *exchange_error = erc;
    if (cancel && atomic_load(cancel)) rc = EPIC_LAUNCH_CANCELLED;
    else if (erc || !memchr(code, 0, sizeof(code))) rc = EPIC_LAUNCH_EXCHANGE;
    else rc = epic_launch_build(params, code, out);
    epic_launch_secure_zero(code, sizeof(code));
#ifdef EPIC_LAUNCH_TEST_WIPE_HOOK /* host tests: inspect the code buffer after the wipe, frame still live */
    EPIC_LAUNCH_TEST_WIPE_HOOK(code, sizeof(code));
#endif
    if (rc) epic_launch_args_wipe(out);
    return rc;
}

unsigned epic_launch_text_key(int code)
{
    switch (code) {
    case EPIC_LAUNCH_INVALID: return I18N_MOD_EPIC_LAUNCH_INVALID;
    case EPIC_LAUNCH_APP_NAME: return I18N_MOD_EPIC_LAUNCH_APP_NAME;
    case EPIC_LAUNCH_ACCOUNT: return I18N_MOD_EPIC_LAUNCH_ACCOUNT;
    case EPIC_LAUNCH_SANDBOX: return I18N_MOD_EPIC_LAUNCH_SANDBOX;
    case EPIC_LAUNCH_LOCALE: return I18N_MOD_EPIC_LAUNCH_LOCALE;
    case EPIC_LAUNCH_EXCHANGE: return I18N_MOD_EPIC_LAUNCH_EXCHANGE;
    case EPIC_LAUNCH_CANCELLED: return I18N_MOD_EPIC_LAUNCH_CANCELLED;
    case EPIC_LAUNCH_COMMAND: return I18N_MOD_EPIC_LAUNCH_COMMAND;
    case EPIC_LAUNCH_OVT_PATH: return I18N_MOD_EPIC_LAUNCH_OVT_PATH;
    case EPIC_LAUNCH_DEPLOYMENT: return I18N_MOD_EPIC_LAUNCH_DEPLOYMENT;
    case EPIC_LAUNCH_TOO_LONG: return I18N_MOD_EPIC_LAUNCH_TOO_LONG;
    case EPIC_LAUNCH_TOO_MANY_WORDS: return I18N_MOD_EPIC_LAUNCH_TOO_MANY_WORDS;
    default: return I18N_KEY_COUNT;
    }
}
const char *epic_launch_text(int code)
{
    unsigned k = epic_launch_text_key(code);
    return k < I18N_KEY_COUNT ? i18n_text(k) : "";
}

/* EOS detection ------------------------------------------------------------------------------------------- */
static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }
static int ci_prefix(const char *s, const char *p) { for (; *p; ++s, ++p) if (lower(*s) != *p) return 0; return 1; }
static int ci_equal(const char *a, const char *b) { for (; *a && *b; ++a, ++b) if (lower(*a) != lower(*b)) return 0; return !*a && !*b; }
static int ci_suffix(const char *s, const char *x)
{
    size_t n = strlen(s), k = strlen(x);
    return n >= k && ci_prefix(s + n - k, x);
}
static int sep(char c) { return c == '/' || c == '\\'; }
static const char *base_name(const char *p) { const char *b = p; for (; *p; ++p) if (sep(*p)) b = p + 1; return b; }

unsigned epic_eos_name_flags(const char *path)
{
    if (!path) return 0;
    const char *b = base_name(path);
    unsigned f = 0;
    if (ci_equal(b, "eossdk-win64-shipping.dll")) f |= EPIC_EOS_SDK64;
    if (ci_equal(b, "eossdk-win32-shipping.dll")) f |= EPIC_EOS_SDK32;
    if (ci_prefix(b, "eosbootstrapper") && ci_suffix(b, ".exe")) f |= EPIC_EOS_BOOTSTRAPPER;
    if (ci_prefix(b, "easyanticheat_eos")) f |= EPIC_EOS_ANTICHEAT;
    return f;
}
/* "<dir>/<stem>_game.exe" for launch "<dir>/<stem>.exe" (separators normalised to '/'). */
static int pair_name(const char *launch, char *out, size_t cap)
{
    if (!launch || !ci_suffix(launch, ".exe")) return 0;
    while (sep(*launch) || (launch[0] == '.' && sep(launch[1]))) launch += sep(*launch) ? 1 : 2;
    size_t n = strlen(launch) - 4;
    if (!n || n + sizeof("_game.exe") > cap || ci_suffix(launch, "_game.exe")) return 0;
    for (size_t i = 0; i < n; ++i) out[i] = sep(launch[i]) ? '/' : launch[i];
    memcpy(out + n, "_game.exe", sizeof("_game.exe"));
    return 1;
}
static int path_equal(const char *a, const char *b)
{
    while (sep(*a) || (a[0] == '.' && sep(a[1]))) a += sep(*a) ? 1 : 2;
    for (; *a && *b; ++a, ++b) { if (sep(*a) && sep(*b)) continue; if (lower(*a) != lower(*b)) return 0; }
    return !*a && !*b;
}
unsigned epic_eos_paths_flags(const char *const *paths, size_t count, const char *launch_exe)
{
    char pair[SCAN_PATH];
    int want = pair_name(launch_exe, pair, sizeof(pair));
    unsigned f = 0;
    for (size_t i = 0; paths && i < count; ++i) {
        if (!paths[i]) continue;
        f |= epic_eos_name_flags(paths[i]);
        if (want && path_equal(paths[i], pair)) f |= EPIC_EOS_BOOTSTRAP_PAIR;
    }
    return f;
}

typedef struct {char path[SCAN_PATH];size_t root;unsigned flags;unsigned long entries;int want;char pair[SCAN_PATH];} Scan;
/* Opening follows symlinks: accept the listing only if it is the directory lstat saw. app_dir_* (not
 * opendir/dirfd, which the native app cannot import) lists through getdents on the console. */
static AppDir *open_same(const char *path, const struct stat *seen)
{
    AppDir *d = app_dir_open(path);
    struct stat st;
    if (d && (fstat(app_dir_fd(d), &st) || st.st_dev != seen->st_dev || st.st_ino != seen->st_ino || !S_ISDIR(st.st_mode))) { app_dir_close(d); d = NULL; }
    return d;
}
static void walk(Scan *s, size_t len, unsigned depth, const struct stat *seen)
{
    AppDir *d = open_same(s->path, seen);
    if (!d) return;
    const char *name;
    while ((name = app_dir_next(d, NULL))) {
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (++s->entries > EPIC_EOS_SCAN_ENTRIES) { s->flags |= EPIC_EOS_TRUNCATED; break; }
        size_t n = strlen(name);
        if (len + 1 + n >= sizeof(s->path)) { s->flags |= EPIC_EOS_TRUNCATED; continue; }
        s->path[len] = '/'; memcpy(s->path + len + 1, name, n + 1);
        struct stat st;
        if (lstat(s->path, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                if (depth + 1 < EPIC_EOS_SCAN_DEPTH) walk(s, len + 1 + n, depth + 1, &st);
                else s->flags |= EPIC_EOS_TRUNCATED;
            } else if (S_ISREG(st.st_mode)) {
                s->flags |= epic_eos_name_flags(name);
                if (s->want && path_equal(s->path + s->root + 1, s->pair)) s->flags |= EPIC_EOS_BOOTSTRAP_PAIR;
            }
        }
        s->path[len] = 0;
    }
    app_dir_close(d);
}
long epic_eos_scan_dir(const char *game_dir, const char *launch_exe)
{
    if (!game_dir || !*game_dir) { errno = EINVAL; return -1; }
    Scan s;
    memset(&s, 0, sizeof(s));
    size_t n = strlen(game_dir);
    while (n > 1 && game_dir[n - 1] == '/') --n;
    if (n >= sizeof(s.path) - 2) { errno = ENAMETOOLONG; return -1; }
    memcpy(s.path, game_dir, n); s.path[n] = 0; s.root = n;
    struct stat st;
    if (lstat(s.path, &st)) return -1;
    if (!S_ISDIR(st.st_mode)) { errno = ENOTDIR; return -1; }
    errno = 0;
    AppDir *probe = open_same(s.path, &st);
    if (!probe) { if (!errno) errno = ENOTDIR; return -1; }
    app_dir_close(probe);
    s.want = pair_name(launch_exe, s.pair, sizeof(s.pair));
    walk(&s, n, 0, &st);
    return (long)s.flags;
}
