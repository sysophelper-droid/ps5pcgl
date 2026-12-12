/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_I18N_H
#define PS5PCGL_I18N_H
#include <stddef.h>
#include <stdint.h>
#ifdef I18N_KEYS_HEADER   /* tests: keys generated from fixture catalogues (scripts/i18n.py codegen --out-dir) */
#include I18N_KEYS_HEADER
#else
#include "i18n_keys.h"
#endif
/* Interface texts in several languages (docs/I18N.md; design docs/research/I18N_DESIGN.md).
 *
 * Keys: I18N_* (src/i18n_keys.h, generated from lang/pl.lang by scripts/i18n.py codegen). Polish and English are
 * compiled in (src/i18n_builtin.h) and always complete; further languages come from .lang files (stage E5) through
 * i18n_catalog_parse (src/i18n_parse.c) and i18n_use_catalog.
 *
 * Threads: i18n_text / i18n_format / i18n_plural / i18n_set_* / i18n_use_catalog run on the UI thread only (the
 * active catalogue can be replaced between frames). A returned pointer is valid until the end of the frame
 * (i18n_frame_end): never keep it in the model or across frames - keep the key (and parameters) instead. Worker
 * threads use i18n_builtin_text / i18n_builtin_format (constant tables, any thread) or hand codes to the UI.
 *
 * Fallback: active language -> English -> Polish; a text is never NULL or empty (Polish is complete by construction).
 * No IO and no allocation here (the parser and the ui-lang.txt store are separate units). */

enum { I18N_LANG_PL, I18N_LANG_EN, I18N_LANG_BUILTIN,   /* built-in tables (i18n_builtin_text) */
       I18N_LANG_PSEUDO = I18N_LANG_BUILTIN /* only with -DI18N_PSEUDO (tests): "xx-long" */ };
/* CLDR plural categories (form order in the tables and files). */
enum { I18N_ZERO, I18N_ONE, I18N_TWO, I18N_FEW, I18N_MANY, I18N_OTHER, I18N_FORMS };
/* Plural rules (src/i18n_plural.c, design section 2.3). */
enum { I18N_RULE_PL, I18N_RULE_EN, I18N_RULE_ES, I18N_RULE_FR, I18N_RULE_RU, I18N_RULE_HR, I18N_RULE_CS, I18N_RULE_SL,
       I18N_RULE_RO, I18N_RULE_NONE, I18N_RULE_COUNT };

/* Limits (design section 2.5). */
#define I18N_FILE_LIMIT (1u << 20)        /* one .lang file */
#define I18N_CONTENT_LIMIT (384u << 10)   /* texts of one parsed catalogue */
#define I18N_KEY_LIMIT 4096u
#define I18N_VALUE_LIMIT 1024u            /* one text after escapes */
#define I18N_LINE_LIMIT 2048u
#define I18N_PARAMS 8u                    /* parameters of one text */
#define I18N_PARAM_NAME 23u               /* [a-z_]{1,23} */
#define I18N_LANG_LIMIT 32u
#define I18N_CODE_BYTES 16u               /* "auto" or [a-z]{2,3}(-[A-Za-z0-9]{2,8})? + NUL */
#define I18N_PREF_FILE "ui-lang.txt"      /* private root: "auto" / "pl" / "en" / code, one line */
#define I18N_PREF_AUTO "auto"

/* Key metadata (generated). params: the declared parameter names, comma separated (NULL none); max: @max bytes
 * (0 none). */
enum { I18N_KEY_PLURAL = 1, I18N_KEY_PROTECTED = 2 /* login.* / lan.*: only from the built-in tables */ };
typedef struct { const char *name, *params; uint16_t max; uint8_t flags; } I18nKeyInfo;
/* One language: a pool of NUL-terminated texts, per key the offset of its (first) text, 0 = absent, and the mask of
 * its plural forms (0 = one text). */
typedef struct { const char *pool; size_t pool_size; const uint32_t *at; const uint8_t *mask; uint32_t count; int rule; } I18nTable;

/* ---- named parameters ----
 * Texts contain {name} placeholders declared in lang/pl.lang. Values are inserted as they are: no '%' or '{' in a
 * value is ever interpreted (game names are safe). A plural key picks its form by the parameter "count".
 *   char line[96];
 *   I18N_FORMAT(line, sizeof(line), I18N_LIBRARY_COUNT_GAMES, I18N_ARG_UINT("count", n));
 *   I18N_FORMAT(line, sizeof(line), I18N_SETTINGS_APP_LANGUAGE_AUTO, I18N_ARG_STR("language", "English")); */
enum { I18N_ARG_KIND_INT, I18N_ARG_KIND_UINT, I18N_ARG_KIND_STR };
typedef struct { const char *name; int kind; int64_t i; uint64_t u; const char *s; } I18nArg;
#define I18N_ARG_INT(n, v) ((I18nArg){(n), I18N_ARG_KIND_INT, (int64_t)(v), 0u, NULL})
#define I18N_ARG_UINT(n, v) ((I18nArg){(n), I18N_ARG_KIND_UINT, 0, (uint64_t)(v), NULL})
#define I18N_ARG_STR(n, v) ((I18nArg){(n), I18N_ARG_KIND_STR, 0, 0u, (v)})
#define I18N_FORMAT(out, cap, key, ...) i18n_format((out), (cap), (key), (const I18nArg[]){__VA_ARGS__}, \
    (unsigned)(sizeof((const I18nArg[]){__VA_ARGS__}) / sizeof(I18nArg)))

/* ---- UI thread ---- */
/* Text of key in the active language (fallback en -> pl); "" only for an invalid key. A plural key gives its 'other'
 * (or last) form - use i18n_plural / i18n_format for those. Placeholders are left as they are. */
const char *i18n_text(unsigned key);
/* Writes the text with its parameters into out (always NUL-terminated when cap > 0, cut at a UTF-8 character
 * boundary). Returns the bytes written; -1 with out = "" for an invalid key/argument (EINVAL). A placeholder without
 * an argument stays as "{name}"; an argument the key does not declare is ignored. Truncations are counted
 * (i18n_stats). */
int i18n_format(char *out, size_t cap, unsigned key, const I18nArg *args, unsigned n);
/* Form of a plural key for n in the active language (placeholders unexpanded); a single-text key gives its text. */
const char *i18n_plural(unsigned key, uint64_t n);
/* "{count} ..." form of key for n, formatted: I18N_FORMAT with I18N_ARG_UINT("count", n). */
int i18n_count(char *out, size_t cap, unsigned key, uint64_t n);
/* CLDR category (I18N_ONE..I18N_OTHER) of n in the active language. */
int i18n_plural_category(uint64_t n);

/* Language: "pl", "en" (built in), a catalogue installed by i18n_use_catalog (its code), tests "xx-long".
 * 0 ok (the generation grows when the language really changes), -1 ENOENT unknown code (nothing changes). */
int i18n_set_language(const char *code);
const char *i18n_language(void);        /* active code, "pl" before any call */
/* The active code for any thread (copied under a sequence lock; "pl" before any call). */
void i18n_language_copy(char out[I18N_CODE_BYTES]);
/* POSIX locale with UTF-8 ("pl_PL.UTF-8") of a language code ("pl", "pt-BR", "zh-Hant", a community catalogue's code):
 * 1 mapped, 0 unknown (out = "en_US.UTF-8"), -1 out too small. Pure; any thread (PEERS A21, LC_ALL of a game). */
int i18n_posix_locale(const char *code, char *out, size_t capacity);
unsigned i18n_generation(void);         /* grows with every change of the active texts: models re-derive cached texts */
/* Preference of Ustawienia -> "Język aplikacji": "auto" (system), "pl", "en" or a code. i18n_set_preference stores it
 * and activates i18n_resolve(pref, system); 0 ok, -1 EINVAL (bad value: nothing changes). */
int i18n_set_preference(const char *pref);
const char *i18n_preference(void);      /* "auto" before any call */
/* Values of Ustawienia -> "Język aplikacji" in order: "auto", "pl", "en" (stage E5 appends the installed files). */
unsigned i18n_choice_count(void);
const char *i18n_choice(unsigned index);   /* "" past the end */
/* Endonym of a language code ("Polski", "English"; key lang.name.<code>, an external catalogue's @name), else the
 * code itself. */
const char *i18n_language_name(const char *code);
/* Console language: SCE_SYSTEM_SERVICE_PARAM_ID_LANG index (-1 unknown -> English). Set once at the start. */
void i18n_set_system(int sce_lang);
int i18n_system(void);
/* ---- any thread (pure) ---- */
/* BCP-47 code of an SCE language index ("ja", "en-US", ... "pl", "uk"); "en" for an unknown index. */
const char *i18n_system_code(int sce_lang);
/* Language a preference shows: "pl"/"en" (or an available catalogue's code) as they are; "auto" -> the console's
 * language when a catalogue exists for it (exact code, then its primary subtag), else "en". Unknown codes -> "en". */
const char *i18n_resolve(const char *pref, int sce_lang);
/* Valid preference value: "auto" or a language code [a-z]{2,3}(-[A-Za-z0-9]{2,8})?. */
int i18n_code_valid(const char *code);
/* Content of ui-lang.txt for a preference ("en\n"); bytes, 0 (out = "") for an invalid preference. */
size_t i18n_pref_encode(const char *preference, char out[I18N_CODE_BYTES + 1]);
/* Parses the content of ui-lang.txt (trailing spaces/CR/LF allowed) into out; 0 ok, -1 invalid. */
int i18n_pref_parse(const char *data, size_t n, char out[I18N_CODE_BYTES]);
/* Built-in table matching the active language, for worker threads and the UI 1.0 fallback renderer (any thread):
 * I18N_LANG_PL for Polish, I18N_LANG_EN for English and for every external catalogue (tests: the pseudo-language).
 * Follows i18n_set_language / i18n_use_catalog of the UI thread. */
int i18n_builtin_language(void);
/* Built-in Polish/English text (and the pseudo-language in tests): constant tables, safe from any thread. */
const char *i18n_builtin_text(int lang, unsigned key);
int i18n_builtin_format(int lang, char *out, size_t cap, unsigned key, const I18nArg *args, unsigned n);
const I18nKeyInfo *i18n_key_info(unsigned key);   /* NULL for an invalid key */
unsigned i18n_key_find(const char *name);          /* key of "area.element", I18N_KEY_COUNT if none */

/* ---- external catalogues (stage E5; the parser: src/i18n_parse.c) ---- */
typedef struct I18nCatalog I18nCatalog;
struct I18nCatalog {
    I18nTable table;
    char code[I18N_CODE_BYTES], name[64];
    void (*release)(I18nCatalog *);  /* frees the catalogue (memory_budget), set by the parser */
};
/* Makes catalog the active language (UI thread; takes ownership, NULL returns to i18n_set_language rules). The
 * previous external catalogue is released at the next i18n_frame_end, so texts drawn in this frame stay valid. */
void i18n_use_catalog(I18nCatalog *catalog);
/* End of a drawn frame (UI thread): releases a replaced catalogue. */
void i18n_frame_end(void);

/* Counters for diagnostics and tests (aggregates only, never texts). */
typedef struct { uint32_t truncated, fallback_en, fallback_pl, bad_key, changes; } I18nStats;
void i18n_stats(I18nStats *out);
/* Tests: back to Polish, no catalogue, counters cleared. */
void i18n_reset_for_test(void);

/* ---- plural rules (src/i18n_plural.c) ---- */
int i18n_plural_rule(const char *name);             /* I18N_RULE_* of "pl", "en", ...; -1 unknown */
const char *i18n_plural_rule_name(int rule);
int i18n_plural_select(int rule, uint64_t n);       /* I18N_ONE..I18N_OTHER */
unsigned i18n_plural_required(int rule);            /* mask (bit = category) of the forms a file must give */
unsigned i18n_plural_allowed(int rule);             /* required + optional ('other' of pl/ru) */

/* ---- formats (UI thread; design section 2.8; keys fmt.*) ----
 * Return the bytes written (out always NUL-terminated), -1 EINVAL for out NULL / cap 0. */
int i18n_number(uint64_t n, char *out, size_t cap);          /* "567", "20 000" (pl) / "20,000" (en) */
int i18n_bytes(uint64_t bytes, char *out, size_t cap);       /* 1024-based, rounded: "512 MB", "2,4 GB" / "2.4 GB", "0 B" */
int i18n_playtime(int known, uint32_t minutes, char *out, size_t cap);   /* "Brak danych" (unknown, never 0), "45 min", "12 h 05 min" */
int i18n_duration(uint32_t seconds, char *out, size_t cap);  /* "45 s", "12 min", "1 h 05 min"; UINT32_MAX: "nieznany" */
#endif
