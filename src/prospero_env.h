/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PROSPERO_ENV_H
#define PS5PCGL_PROSPERO_ENV_H
/* Rules of the pinned runtime parser (prospero-win v0.2.0 pw_game_profile.c, unchanged by the
 * fork patches) shared by the game profile editor/record (game_profile.c) and the .profile
 * generator (runtime_prospero.c). Header-only: no link dependency between the two.
 *
 * [debug] env = NAME=VALUE (debug_env_field): NAME [A-Z0-9_]{1,47} starting with PW_ DXVK_
 * MESA_ GALLIUM_ ZINK_ RADV_ VK_ or VKD3D_ (runtime .16) - or the one name LC_ALL (runtime .21, game_locale) with a locale
 * value [a-z]{2,3}(_[A-Z]{2})?(.UTF-8)? - or the one name WINE_D3D_CONFIG (runtime .23, wine_d3d_config) with wined3d's
 * settings (prospero_env_wine_d3d_config) -, never PW_QPC_TSC_* nor a variable the title sets itself
 * (PW_VK_BATCH, PW_INPUT_SHARED_FAST, GALLIUM_DRIVER; DXVK_HUD/GALLIUM_HUD while show_fps is
 * on); VALUE [A-Za-z0-9_+-,.=:/]{1,95}; at most 5 lines, every name once.
 * [application] arguments (pw_wine_launch_split): at most 512 bytes after trimming spaces,
 * printable strict UTF-8, balanced double quotes (a quote groups a word).
 * [debug] winedebug = <channels> (debug_field, since v0.2.0): WINEDEBUG of that game in place of the title's
 * err+all,+loaddll,+process; the parser takes [A-Za-z0-9_+-,=.]{1,127} once. We write a narrower set,
 * [a-z0-9_+-,]{1,95} (a Wine channel list, nothing else), and only for RUNTIME_CAP_WINE_DEBUG. */
#include <stddef.h>
#include "i18n.h"
#include <string.h>

#define PROSPERO_ENV_MAX 5
#define PROSPERO_ENV_NAME 48    /* bytes incl. NUL (PW_GAME_DEBUG_ENV_NAME): names up to 47 */
#define PROSPERO_ENV_VALUE 96   /* PW_GAME_DEBUG_ENV_VALUE: values up to 95 */
#define PROSPERO_ENV_ENTRY (PROSPERO_ENV_NAME + PROSPERO_ENV_VALUE) /* "NAME=VALUE" + NUL: 47+1+95+1 */
#define PROSPERO_ARGUMENTS_MAX 512
#define PROSPERO_WINEDEBUG_MAX 95   /* bytes of a [debug] winedebug value we write */
enum { PROSPERO_ENV_OK, PROSPERO_ENV_FORMAT, PROSPERO_ENV_NAME_CHARS, PROSPERO_ENV_FAMILY, PROSPERO_ENV_RESERVED,
       PROSPERO_ENV_VALUE_CHARS, PROSPERO_ENV_HUD, PROSPERO_ENV_DUPLICATE, PROSPERO_ENV_TOO_MANY, PROSPERO_ENV_LOCALE,
       PROSPERO_ENV_D3D_CONFIG };
enum { PROSPERO_ARGS_OK, PROSPERO_ARGS_LONG, PROSPERO_ARGS_CHARS, PROSPERO_ARGS_QUOTES };

static inline int prospero_env_prefix(const char *s, size_t n, const char *prefix)
{
    size_t k = strlen(prefix);
    return n >= k && !memcmp(s, prefix, k);
}
static inline int prospero_env_is(const char *s, size_t n, const char *name)
{
    return strlen(name) == n && !memcmp(s, name, n);
}
/* Length of the NAME part ('=' position), 0 when there is no '='. */
static inline size_t prospero_env_name_length(const char *entry)
{
    const char *eq = entry ? strchr(entry, '=') : NULL;
    return eq ? (size_t)(eq - entry) : 0;
}
/* Older profiles may contain this name. Keep them readable but never pass the variable to the title. */
static inline int prospero_env_pad_switch(const char *entry)
{
    return !strncmp(entry, "PW_PAD_SWITCH=", sizeof("PW_PAD_SWITCH=")-1);
}
/* Items of a DXVK_HUD value include "menu" (the title then sets no HUD variable of its own, fork 0056). */
static inline int prospero_hud_has_menu(const char *v)
{
    for(const char *item=v,*c=v;;++c) if(*c==','||!*c){if(c-item==4&&!memcmp(item,"menu",4))return 1;if(!*c)return 0;item=c+1;}
}
/* A custom HUD must have room for ",menu" including the terminator. */
static inline int prospero_env_allows_menu(const char (*entries)[PROSPERO_ENV_ENTRY], unsigned count)
{
    for (unsigned i = 0; i < count; ++i)
        if (!strncmp(entries[i], "DXVK_HUD=", 9))
            return prospero_hud_has_menu(entries[i]+9) || strlen(entries[i]+9)+5 < PROSPERO_ENV_VALUE;
    return 1;
}
/* A POSIX locale name as LC_ALL takes it: [a-z]{2,3}(_[A-Z]{2})?(.UTF-8)? ("pl_PL.UTF-8", "en_US.UTF-8", "fil_PH.UTF-8"). */
static inline int prospero_env_locale(const char *v)
{
    size_t n = 0;
    while (n < 3 && v[n] >= 'a' && v[n] <= 'z') ++n;
    if (n < 2) return 0;
    if (v[n] == '_') {
        if (!(v[n + 1] >= 'A' && v[n + 1] <= 'Z' && v[n + 2] >= 'A' && v[n + 2] <= 'Z')) return 0;
        n += 3;
    }
    return !v[n] || !strcmp(v + n, ".UTF-8");
}
/* WINE_D3D_CONFIG's value as the runtime .23 title takes it (fork src/pw_wine_d3d_config.h, PEERS B27): 1-3 items joined by
 * ',', each key once: renderer=vulkan|gl|no3d, VideoMemorySize=256..16384 (MiB, decimal, no leading zero), csmt=0|1. 1 yes. */
static inline int prospero_env_wine_d3d_config(const char *v)
{
    unsigned items = 0, seen = 0;
    if (!v || !*v) return 0;
    for (const char *item = v;;) {
        const char *end = strchr(item, ','), *eq;
        size_t n = end ? (size_t)(end - item) : strlen(item), key, data;
        if (!n || ++items > 3 || !(eq = memchr(item, '=', n))) return 0;
        key = (size_t)(eq - item); data = n - key - 1; ++eq;
        if (prospero_env_is(item, key, "renderer")) {
            if (seen & 1u) return 0;
            seen |= 1u;
            if (!prospero_env_is(eq, data, "vulkan") && !prospero_env_is(eq, data, "gl") && !prospero_env_is(eq, data, "no3d")) return 0;
        } else if (prospero_env_is(item, key, "VideoMemorySize")) {
            unsigned mib = 0;
            if ((seen & 2u) || !data || data > 5 || eq[0] == '0') return 0;
            seen |= 2u;
            for (size_t i = 0; i < data; ++i) { if (eq[i] < '0' || eq[i] > '9') return 0; mib = mib * 10u + (unsigned)(eq[i] - '0'); }
            if (mib < 256 || mib > 16384) return 0;
        } else if (prospero_env_is(item, key, "csmt")) {
            if ((seen & 4u) || !(prospero_env_is(eq, data, "0") || prospero_env_is(eq, data, "1"))) return 0;
            seen |= 4u;
        } else return 0;
        if (!end) return 1;
        item = end + 1;
        if (!*item) return 0;   /* a trailing ',' */
    }
}
/* One "NAME=VALUE" entry: PROSPERO_ENV_* (OK accepted). */
static inline int prospero_env_check(const char *entry, int show_fps)
{
    /* VKD3D_: a runtime .16 parser (RUNTIME_CAP_VKD3D_ENV) only; game_launch leaves those lines out for an older one. */
    static const char *const families[] = {"PW_", "DXVK_", "MESA_", "GALLIUM_", "ZINK_", "RADV_", "VK_", "VKD3D_"};
    static const char *const title_set[] = {"PW_VK_BATCH", "PW_INPUT_SHARED_FAST", "GALLIUM_DRIVER"};
    if (!entry) return PROSPERO_ENV_FORMAT;
    const char *eq = strchr(entry, '=');
    if (!eq) return PROSPERO_ENV_FORMAT;
    size_t name = (size_t)(eq - entry), value = strlen(eq + 1);
    if (!name || name >= PROSPERO_ENV_NAME) return PROSPERO_ENV_NAME_CHARS;
    if (!value || value >= PROSPERO_ENV_VALUE) return PROSPERO_ENV_VALUE_CHARS;
    for (size_t i = 0; i < name; ++i) {
        char c = entry[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return PROSPERO_ENV_NAME_CHARS;
    }
    int family = 0;
    for (size_t i = 0; i < sizeof(families) / sizeof(families[0]); ++i) family |= prospero_env_prefix(entry, name, families[i]);
    /* LC_ALL (runtime .21, game_locale; game_launch leaves it out for an older one): Wine's Windows locale of the game. */
    if (prospero_env_is(entry, name, "LC_ALL")) return prospero_env_locale(eq + 1) ? PROSPERO_ENV_OK : PROSPERO_ENV_LOCALE;
    /* WINE_D3D_CONFIG (runtime .23, wine_d3d_config; game_launch leaves it out for an older one): wined3d's renderer, memory. */
    if (prospero_env_is(entry, name, "WINE_D3D_CONFIG"))
        return value < PROSPERO_ENV_VALUE && prospero_env_wine_d3d_config(eq + 1) ? PROSPERO_ENV_OK : PROSPERO_ENV_D3D_CONFIG;
    if (!family) return PROSPERO_ENV_FAMILY;
    if (prospero_env_prefix(entry, name, "PW_QPC_TSC_")) return PROSPERO_ENV_RESERVED;
    for (size_t i = 0; i < sizeof(title_set) / sizeof(title_set[0]); ++i)
        if (prospero_env_is(entry, name, title_set[i])) return PROSPERO_ENV_RESERVED;
    for (const char *v = eq + 1; *v; ++v) {
        char c = *v;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '+' ||
              c == '-' || c == ',' || c == '.' || c == '=' || c == ':' || c == '/')) return PROSPERO_ENV_VALUE_CHARS;
    }
    /* show_fps sets the HUD variable itself: the parser refuses an explicit one (after the whole profile). */
    if (show_fps && (prospero_env_is(entry, name, "DXVK_HUD") || prospero_env_is(entry, name, "GALLIUM_HUD"))) return PROSPERO_ENV_HUD;
    return PROSPERO_ENV_OK;
}
/* Same NAME in two entries (the parser refuses the second line). */
static inline int prospero_env_same_name(const char *a, const char *b)
{
    size_t n = prospero_env_name_length(a);
    return n && n == prospero_env_name_length(b) && !memcmp(a, b, n);
}
/* A whole list (count <= PROSPERO_ENV_MAX, entries of PROSPERO_ENV_ENTRY bytes): PROSPERO_ENV_*;
 * *bad = index of the first refused entry. */
static inline int prospero_env_list_check(const char (*entries)[PROSPERO_ENV_ENTRY], unsigned count, int show_fps, unsigned *bad)
{
    if (bad) *bad = 0;
    if (count > PROSPERO_ENV_MAX) { if (bad) *bad = PROSPERO_ENV_MAX; return PROSPERO_ENV_TOO_MANY; }
    for (unsigned i = 0; i < count; ++i) {
        if (!memchr(entries[i], 0, PROSPERO_ENV_ENTRY)) { if (bad) *bad = i; return PROSPERO_ENV_FORMAT; }
        int rc = prospero_env_check(entries[i], show_fps);
        if (rc) { if (bad) *bad = i; return rc; }
        for (unsigned j = 0; j < i; ++j)
            if (prospero_env_same_name(entries[i], entries[j])) { if (bad) *bad = i; return PROSPERO_ENV_DUPLICATE; }
    }
    return PROSPERO_ENV_OK;
}
/* [debug] winedebug value: 1 when it is a channel list we write ([a-z0-9_+-,]{1,95}), else 0. */
static inline int prospero_winedebug_check(const char *s)
{
    if (!s || !*s) return 0;
    size_t n = 0;
    for (; s[n]; ++n) {
        char c = s[n];
        if (n >= PROSPERO_WINEDEBUG_MAX || !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '+' || c == '-' || c == ','))
            return 0;
    }
    return 1;
}
/* Launch arguments as the generator writes them (trimmed spaces): PROSPERO_ARGS_*. */
static inline int prospero_arguments_check(const char *s)
{
    if (!s) return PROSPERO_ARGS_CHARS;
    while (*s == ' ') ++s;
    size_t n = strlen(s);
    while (n && s[n - 1] == ' ') --n;
    if (n > PROSPERO_ARGUMENTS_MAX) return PROSPERO_ARGS_LONG;
    unsigned quotes = 0;
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7f) return PROSPERO_ARGS_CHARS;
        if (c < 0x80) { quotes += c == '"'; ++i; continue; }
        size_t k = c >= 0xc2 && c <= 0xdf ? 1 : c >= 0xe0 && c <= 0xef ? 2 : c >= 0xf0 && c <= 0xf4 ? 3 : 0;
        if (!k || k > n - i - 1) return PROSPERO_ARGS_CHARS;
        unsigned long cp = c & (k == 1 ? 0x1fu : k == 2 ? 0x0fu : 0x07u);
        for (size_t j = 1; j <= k; ++j) {
            unsigned char x = (unsigned char)s[i + j];
            if ((x & 0xc0u) != 0x80u) return PROSPERO_ARGS_CHARS;
            cp = cp << 6 | (x & 0x3fu);
        }
        if ((k == 2 && cp < 0x800) || (k == 3 && (cp < 0x10000 || cp > 0x10ffff)) || (cp >= 0xd800 && cp <= 0xdfff)) return PROSPERO_ARGS_CHARS;
        i += k + 1;
    }
    return quotes & 1u ? PROSPERO_ARGS_QUOTES : PROSPERO_ARGS_OK;
}
/* Texts for the editor: catalogue keys (any thread; I18N_KEY_COUNT for OK/invalid) and their text in the active language
 * (UI thread only; "" for OK/invalid). */
static inline unsigned prospero_env_key(int code)
{
    switch (code) {
    case PROSPERO_ENV_FORMAT: return I18N_MOD_PROFILE_ENV_FORMAT;
    case PROSPERO_ENV_NAME_CHARS: return I18N_MOD_PROFILE_ENV_NAME_CHARS;
    case PROSPERO_ENV_FAMILY: return I18N_MOD_PROFILE_ENV_FAMILY;
    case PROSPERO_ENV_RESERVED: return I18N_MOD_PROFILE_ENV_RESERVED;
    case PROSPERO_ENV_VALUE_CHARS: return I18N_MOD_PROFILE_ENV_VALUE_CHARS;
    case PROSPERO_ENV_HUD: return I18N_MOD_PROFILE_ENV_HUD;
    case PROSPERO_ENV_DUPLICATE: return I18N_MOD_PROFILE_ENV_DUPLICATE;
    case PROSPERO_ENV_TOO_MANY: return I18N_MOD_PROFILE_ENV_TOO_MANY;
    case PROSPERO_ENV_LOCALE: return I18N_MOD_PROFILE_ENV_LOCALE;
    case PROSPERO_ENV_D3D_CONFIG: return I18N_MOD_PROFILE_ENV_D3D_CONFIG;
    default: return I18N_KEY_COUNT;
    }
}
static inline unsigned prospero_arguments_key(int code)
{
    switch (code) {
    case PROSPERO_ARGS_LONG: return I18N_MOD_PROFILE_ARGS_LONG;
    case PROSPERO_ARGS_CHARS: return I18N_MOD_PROFILE_ARGS_CHARS;
    case PROSPERO_ARGS_QUOTES: return I18N_MOD_PROFILE_ARGS_QUOTES;
    default: return I18N_KEY_COUNT;
    }
}
static inline const char *prospero_env_text(int code)
{
    unsigned k = prospero_env_key(code);
    return k < I18N_KEY_COUNT ? i18n_text(k) : "";
}
static inline const char *prospero_arguments_text(int code)
{
    unsigned k = prospero_arguments_key(code);
    return k < I18N_KEY_COUNT ? i18n_text(k) : "";
}
#endif
