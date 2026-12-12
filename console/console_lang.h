/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_CONSOLE_LANG_H
#define PS5PCGL_CONSOLE_LANG_H
/* Language of the one-shot console payloads (installer, updater, repair, Home tile re-registration; docs/I18N.md).
 * They carry no catalogue file and no private store: only the built-in Polish/English tables of src/i18n.c (keys
 * console.*, notification texts in ASCII). Choice:
 *  - the app's ui-lang.txt (plain one-line file of the private root, /data/ps5pcgamelauncher, else /download0/ps5steam)
 *    when it can be read: "pl" -> Polish, "en" or any other language -> English, "auto" -> the console's language.
 *    One read-only open, O_NOFOLLOW, a regular file of at most 23 bytes; a damaged file counts as "auto".
 *    CONSOLE_LANG_SYSTEM_ONLY skips the file (the re-registration payload promises never to open the private root);
 *  - otherwise the console's language (SCE_SYSTEM_SERVICE_PARAM_ID_LANG): Polish -> Polish, anything else or an
 *    unknown language -> English (i18n_resolve).
 * The fixed tool marker "PS5 PC Game Launcher: ELF dziala! Build <id>" is never translated (scripts/ps5.py,
 * tests/test_reregister.py); only the second line of a notification is. */
#include "i18n.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef CONSOLE_LANG_DIRS
#define CONSOLE_LANG_DIRS "/data/ps5pcgamelauncher", "/download0/ps5steam"
#endif
int sceSystemServiceParamGetInt(int param_id, int *value);
#define CONSOLE_MARKER "PS5 PC Game Launcher: ELF dziala! Build "

static int console_language(void)
{
    char pref[I18N_CODE_BYTES] = I18N_PREF_AUTO;
#ifndef CONSOLE_LANG_SYSTEM_ONLY
    static const char *const dirs[] = {CONSOLE_LANG_DIRS};
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        char path[256], data[I18N_CODE_BYTES + 8];
        int length = snprintf(path, sizeof(path), "%s/%s", dirs[i], I18N_PREF_FILE);
        if (length < 0 || (size_t)length >= sizeof(path)) continue;
        int fd = open(path, O_RDONLY | O_NOFOLLOW);
        if (fd < 0) continue;
        struct stat status;
        ssize_t n = -1;
        if (!fstat(fd, &status) && S_ISREG(status.st_mode) && status.st_size > 0 && (size_t)status.st_size < sizeof(data))
            n = read(fd, data, sizeof(data));
        close(fd);
        if (n <= 0 || i18n_pref_parse(data, (size_t)n, pref)) snprintf(pref, sizeof(pref), "%s", I18N_PREF_AUTO);
        break;   /* the first file found decides */
    }
#endif
    int system = -1;
    if (!strcmp(pref, I18N_PREF_AUTO) && (sceSystemServiceParamGetInt(1 /* SCE_SYSTEM_SERVICE_PARAM_ID_LANG */, &system) || system < 0))
        system = -1;
    return strcmp(i18n_resolve(pref, system), "pl") ? I18N_LANG_EN : I18N_LANG_PL;
}

/* "<marker><build>\n<text of key>" (the notification of a payload). */
static void console_notice(char *out, size_t capacity, const char *build, unsigned key, const I18nArg *args, unsigned count)
{
    char line[512];
    if (i18n_builtin_format(console_language(), line, sizeof(line), key, args, count) < 0) line[0] = 0;
    snprintf(out, capacity, CONSOLE_MARKER "%s\n%s", build, line);
}
#endif
