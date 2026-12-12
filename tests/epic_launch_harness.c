/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for src/epic_launch.c (tests/test_epic_launch.py). Prints one JSON object.
 *   build   key=value...   (code=<exchange>)
 *   prepare key=value...   (fake=ok|fail|nonul|cancel_before|cancel_during, fcode=<code>, token=<t>)
 *   wipe                   epic_launch_args_wipe clears a filled struct
 *   names   <path>...      epic_eos_name_flags per path
 *   paths   <launch|-> <path>...
 *   scan    <dir> [launch]
 *   words   <line>         epic_launch_count_words vs the runtime's pw_wine_launch_split
 * Results carry "split": the built line as pw_wine_launch_split (pinned prospero-win parser,
 * PW_WINE_LAUNCH_WORDS slots) cuts it, so tests see the argv the game receives.
 * Keys: app account name locale sandbox cmd extra ovt deploy profile; absent = NULL, "k=" = "". */
#include "epic_launch.h"
#include "pw_wine_launch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* app_paths.c (directory listing for the scans) reports runtime stages; not part of these tests. */
#include "diagnostics.h"
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}

static int hook_calls, hook_zero = -1;
static const void *callback_buffer;
static const void *hook_buffer;
void epic_test_wipe_hook(const void *data, size_t size)
{
    const unsigned char *p = data;
    int zero = 1;
    for (size_t i = 0; i < size; ++i) zero &= p[i] == 0;
    ++hook_calls; hook_zero = zero; hook_buffer = data;
}

static void json_str(const char *s)
{
    putchar('"');
    for (; s && *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') printf("\\%c", c);
        else if (c < 0x20 || c == 0x7f) printf("\\u%04x", c);
        else putchar(c);
    }
    putchar('"');
}
static const char *arg(int argc, char **argv, const char *key)
{
    size_t k = strlen(key);
    for (int i = 2; i < argc; ++i) if (!strncmp(argv[i], key, k) && argv[i][k] == '=') return argv[i] + k + 1;
    return NULL;
}
static int all_zero(const void *data, size_t size)
{
    const unsigned char *p = data;
    for (size_t i = 0; i < size; ++i) if (p[i]) return 0;
    return 1;
}

/* "split":[words...] or "split":null when the runtime splitter refuses the line. */
static void print_split(const char *line)
{
    const char *words[PW_WINE_LAUNCH_WORDS];
    char storage[PROSPERO_ARGUMENTS_MAX + 2];
    int n = pw_wine_launch_split(line, storage, sizeof(storage), words, PW_WINE_LAUNCH_WORDS);
    printf("\"split\":");
    if (n < 0) { printf("null"); return; }
    putchar('[');
    for (int i = 0; i < n; ++i) { if (i) putchar(','); json_str(words[i]); }
    putchar(']');
}

static int fake_calls;
static const char *fake_mode, *fake_code;
static int fake_exchange(void *ctx, const char *token, char *code, size_t capacity, atomic_int *cancel)
{
    ++fake_calls; callback_buffer = code;
    if (!ctx || strcmp((const char *)ctx, "ctx") || !token) return 99;
    if (!strcmp(fake_mode, "fail")) { snprintf(code, capacity, "%s", "PARTIALSECRET"); return 7; }
    if (!strcmp(fake_mode, "nonul")) { memset(code, 'A', capacity); return 0; }
    snprintf(code, capacity, "%s", fake_code ? fake_code : "0123456789abcdef0123456789abcdef");
    if (!strcmp(fake_mode, "cancel_during") && cancel) atomic_store(cancel, 1);
    return 0;
}

static void print_result(int rc, const EpicLaunchArgs *out)
{
    printf("{\"rc\":%d,\"flags\":%u,\"words\":%u,\"length\":%zu,\"strlen\":%zu,\"arguments\":", rc, out->flags, out->words, out->length, strlen(out->arguments));
    json_str(out->arguments);
    printf(",\"zero\":%d,\"check\":%d,\"text\":", all_zero(out, sizeof(*out)), prospero_arguments_check(out->arguments));
    json_str(epic_launch_text(rc));
    putchar(','); print_split(out->arguments);
    printf(",\"fake_calls\":%d,\"hook_calls\":%d,\"hook_zero\":%d,\"hook_same\":%d}\n", fake_calls, hook_calls, hook_zero,
           hook_calls ? hook_buffer == callback_buffer : 0);
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    const char *mode = argv[1];
    EpicLaunchParams p = {arg(argc, argv, "app"), arg(argc, argv, "account"), arg(argc, argv, "name"), arg(argc, argv, "locale"),
                          arg(argc, argv, "sandbox"), arg(argc, argv, "cmd"), arg(argc, argv, "extra"), arg(argc, argv, "ovt"),
                          arg(argc, argv, "deploy"), arg(argc, argv, "profile")};
    EpicLaunchArgs out;
    memset(&out, 0x5a, sizeof(out)); /* garbage: failures must leave it all zero */
    if (!strcmp(mode, "build")) {
        int rc = epic_launch_build(arg(argc, argv, "nullparams") ? NULL : &p, arg(argc, argv, "code"), &out);
        print_result(rc, &out);
    } else if (!strcmp(mode, "prepare")) {
        fake_mode = arg(argc, argv, "fake"); fake_code = arg(argc, argv, "fcode");
        if (!fake_mode) fake_mode = "ok";
        atomic_int cancel = !strcmp(fake_mode, "cancel_before");
        int exchange_error = -1;
        const char *token = arg(argc, argv, "token");
        int rc = epic_launch_prepare(&p, arg(argc, argv, "nofn") ? NULL : fake_exchange, "ctx", token ? token : "accesstoken",
                                     &cancel, &out, &exchange_error);
        print_result(rc, &out);
        fflush(stdout);
        fprintf(stderr, "exchange_error=%d\n", exchange_error);
        if (rc == EPIC_LAUNCH_EXCHANGE && !strcmp(fake_mode, "fail") && exchange_error != 7) return 3;
    } else if (!strcmp(mode, "wipe")) {
        memset(&out, 0x41, sizeof(out));
        epic_launch_args_wipe(&out);
        epic_launch_args_wipe(NULL);
        printf("{\"zero\":%d}\n", all_zero(&out, sizeof(out)));
    } else if (!strcmp(mode, "names")) {
        printf("[");
        for (int i = 2; i < argc; ++i) printf("%s%u", i > 2 ? "," : "", epic_eos_name_flags(argv[i]));
        printf("]\n");
    } else if (!strcmp(mode, "paths")) {
        const char *launch = argc > 2 && strcmp(argv[2], "-") ? argv[2] : NULL;
        unsigned f = epic_eos_paths_flags(argc > 3 ? (const char *const *)argv + 3 : NULL, argc > 3 ? (size_t)(argc - 3) : 0, launch);
        printf("{\"flags\":%u,\"required\":%d}\n", f, epic_eos_required(f));
    } else if (!strcmp(mode, "words")) {
        printf("{\"count\":%u,", epic_launch_count_words(argc > 2 ? argv[2] : NULL));
        print_split(argc > 2 ? argv[2] : ""); printf("}\n");
    } else if (!strcmp(mode, "scan")) {
        long f = epic_eos_scan_dir(argc > 2 ? argv[2] : NULL, argc > 3 ? argv[3] : NULL);
        printf("{\"flags\":%ld,\"required\":%d}\n", f, f >= 0 ? epic_eos_required((unsigned)f) : 0);
    } else return 2;
    return 0;
}
