/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_I18N_PARSE_H
#define PS5PCGL_I18N_PARSE_H
#include "i18n.h"
/* .lang parser for languages beyond the built-in ones (docs/I18N.md "Format pliku"; loading from the package / USB is
 * stage E5). Rejects the whole file on: size/line/value/content/key limits, invalid UTF-8 (overlong, surrogates,
 * > U+10FFFF, NUL), control or direction-control characters, "://", "www." or "<" in a text, a duplicate key, bad
 * header or syntax, an unknown @plural rule, a parameter set different from lang/pl.lang, a plural form outside the
 * rule or a missing required one. Skips and counts: unknown keys (another app version), protected keys (login.*,
 * lan.*), texts over the key's @max (English is shown instead), empty values. Diagnostics carry only the code and
 * counters (the line number is for the screen, not the logs). */
enum { I18N_OK, I18N_E_SIZE, I18N_E_UTF8, I18N_E_SYNTAX, I18N_E_PARAM, I18N_E_PLURAL, I18N_E_DUP, I18N_E_LIMIT, I18N_E_IO,
       I18N_E_FONT, I18N_E_MARKUP, I18N_E_NAME };
typedef struct {
    int code;              /* I18N_OK / I18N_E_* */
    unsigned line;         /* line of the first error, 0 none / whole file */
    uint32_t keys;         /* keys taken */
    uint32_t missing;      /* keys of this build without a text in the file */
    uint32_t unknown, protected_keys, over_budget, empty;
} I18nParseReport;
/* Parses data[0..size) (the file stays the caller's). Returns a catalogue for i18n_use_catalog, NULL on error
 * (report->code, errno). */
I18nCatalog *i18n_catalog_parse(const char *data, size_t size, I18nParseReport *report);
void i18n_catalog_free(I18nCatalog *catalog);
unsigned i18n_catalog_percent(const I18nParseReport *report);   /* completeness shown next to the language */
#endif
