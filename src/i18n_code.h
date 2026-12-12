/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_I18N_CODE_H
#define PS5PCGL_I18N_CODE_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "i18n.h"
/* A text as a catalogue key + parameters (docs/I18N.md "Zasady"): worker threads fill it instead of a finished sentence,
 * the UI thread resolves it in the active language (i18n_code_text). i18n_code_builtin gives the built-in Polish/English
 * text on any thread (logs, the deprecated fixed-text fields kept for older readers). Plain data: copied with memcpy,
 * all zero = no text. The key is a compile-time index (src/i18n_keys.h): in memory only, never written to disk.
 * A parameter is a string, a number, or another key (its text in the same language: "{why}" of a SteamStub reason).
 *   I18nCode c; i18n_code_set(&c, I18N_MOD_LAUNCH_REASON_GENERATOR); i18n_code_int(&c, "code", 7);
 *   char line[96]; i18n_code_text(&c, line, sizeof(line));   (UI thread) */
#define I18N_CODE_ARGS 3u
#define I18N_CODE_VALUE 96u   /* bytes of a string parameter incl. NUL (cut on a UTF-8 character boundary) */
enum { I18N_CODE_STR, I18N_CODE_INT, I18N_CODE_KEY };
typedef struct {
    char name[I18N_PARAM_NAME + 1];
    uint8_t kind;                        /* I18N_CODE_* */
    uint16_t key;                        /* KEY: catalogue key of the value */
    int64_t number;                      /* INT */
    char value[I18N_CODE_VALUE];         /* STR */
} I18nCodeArg;
typedef struct I18nCode {
    uint16_t id;                         /* catalogue key + 1, 0 = no text */
    uint8_t count, reserved;
    I18nCodeArg args[I18N_CODE_ARGS];
} I18nCode;

static inline void i18n_code_clear(I18nCode *c) { if (c) memset(c, 0, sizeof(*c)); }
static inline void i18n_code_set(I18nCode *c, unsigned key)
{
    if (!c) return;
    memset(c, 0, sizeof(*c));
    if (key < I18N_KEY_COUNT) c->id = (uint16_t)(key + 1u);
}
static inline int i18n_code_ok(const I18nCode *c) { return c && c->id && c->id <= I18N_KEY_COUNT && c->count <= I18N_CODE_ARGS; }
/* Key of the text, I18N_KEY_COUNT for none. */
static inline unsigned i18n_code_key(const I18nCode *c) { return i18n_code_ok(c) ? c->id - 1u : (unsigned)I18N_KEY_COUNT; }
static inline I18nCodeArg *i18n_code_slot_(I18nCode *c, const char *name, int kind)
{
    if (!c || !c->id || !name || c->count >= I18N_CODE_ARGS || strlen(name) > I18N_PARAM_NAME) return NULL;
    I18nCodeArg *a = &c->args[c->count++];
    memset(a, 0, sizeof(*a));
    memcpy(a->name, name, strlen(name));
    a->kind = (uint8_t)kind;
    return a;
}
static inline void i18n_code_str(I18nCode *c, const char *name, const char *value)
{
    I18nCodeArg *a = i18n_code_slot_(c, name, I18N_CODE_STR);
    if (!a || !value) return;
    size_t n = strlen(value);
    if (n >= sizeof(a->value)) { n = sizeof(a->value) - 1; while (n && ((unsigned char)value[n] & 0xc0) == 0x80) --n; }
    memcpy(a->value, value, n);
    a->value[n] = 0;
}
static inline void i18n_code_int(I18nCode *c, const char *name, int64_t value)
{
    I18nCodeArg *a = i18n_code_slot_(c, name, I18N_CODE_INT);
    if (a) a->number = value;
}
static inline void i18n_code_key_arg(I18nCode *c, const char *name, unsigned key)
{
    I18nCodeArg *a = i18n_code_slot_(c, name, I18N_CODE_KEY);
    if (a && key < I18N_KEY_COUNT) a->key = (uint16_t)key;
    else if (a) a->kind = I18N_CODE_STR;   /* invalid key: an empty value */
}
/* lang < 0: the active language (UI thread only); I18N_LANG_PL / I18N_LANG_EN: built-in tables (any thread).
 * out = "" and 0 for no text; otherwise i18n_format's result. */
static inline int i18n_code_resolve_(int lang, const I18nCode *c, char *out, size_t cap)
{
    if (!out || !cap) return -1;
    out[0] = 0;
    if (!i18n_code_ok(c)) return 0;
    I18nArg a[I18N_CODE_ARGS];
    unsigned n = 0;
    for (unsigned i = 0; i < c->count; ++i) {
        const I18nCodeArg *x = &c->args[i];
        if (!memchr(x->name, 0, sizeof(x->name)) || !x->name[0]) continue;
        if (x->kind == I18N_CODE_INT) a[n++] = I18N_ARG_INT(x->name, x->number);
        else if (x->kind == I18N_CODE_KEY && x->key < I18N_KEY_COUNT)
            a[n++] = I18N_ARG_STR(x->name, lang < 0 ? i18n_text(x->key) : i18n_builtin_text(lang, x->key));
        else a[n++] = I18N_ARG_STR(x->name, memchr(x->value, 0, sizeof(x->value)) ? x->value : "");
    }
    return lang < 0 ? i18n_format(out, cap, c->id - 1u, a, n) : i18n_builtin_format(lang, out, cap, c->id - 1u, a, n);
}
static inline int i18n_code_text(const I18nCode *c, char *out, size_t cap) { return i18n_code_resolve_(-1, c, out, cap); }
static inline int i18n_code_builtin(int lang, const I18nCode *c, char *out, size_t cap) { return i18n_code_resolve_(lang, c, out, cap); }
#endif
