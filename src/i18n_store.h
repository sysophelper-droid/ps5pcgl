/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_I18N_STORE_H
#define PS5PCGL_I18N_STORE_H
#include "i18n.h"
/* Interface language choice on disk (docs/I18N.md "Wybór języka"; design section 2.6): ui-lang.txt in the private root,
 * one line "auto" / "pl" / "en" / code. Read synchronously before the first frame (not through the bridge's
 * JOB_PREFS_LOAD), so the start never flashes in another language; written by the bridge's worker after a change
 * (UiBridgeOps.favorites_write, same lock). ui-prefs.bin stays as it is: older builds ignore the new file.
 *
 * Migration (first start of a build with i18n): without ui-lang.txt, an existing installation - any persistent file
 * or folder in the private root (a provider session, install records, metadata/description caches, favourites,
 * ui-prefs.bin, game profiles, ...) - keeps Polish ("pl" is written); a new one follows the console ("auto" is
 * written). A damaged file means "auto" without an error. */
typedef struct {
    char preference[I18N_CODE_BYTES];   /* what Ustawienia show: "auto" / "pl" / "en" / code */
    const char *language;               /* active language after the start (i18n_language) */
    int file;                           /* 1 ui-lang.txt read, 0 absent, -1 unreadable/unsafe, 2 present but invalid */
    int traces;                         /* migration only: 1 existing installation, 0 new, -1 unknown */
    int written;                        /* 1: the migration stored its decision */
} I18nStartup;
/* Reads (or decides and writes) the preference of root, then i18n_set_system(sce_lang) + i18n_set_preference.
 * Returns 0 (the language is always set; IO problems fall back to "auto"). */
int i18n_store_startup(const char *root, int sce_lang, I18nStartup *out);
/* 1: root holds a persistent trace of an earlier installation, 0: none (or no folder), -1 unreadable. */
int i18n_store_traces(const char *root);
/* Console language (SCE_SYSTEM_SERVICE_PARAM_ID_LANG index), -1 unavailable (host builds). */
int i18n_store_system_language(void);
#endif
