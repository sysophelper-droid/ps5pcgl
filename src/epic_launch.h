/* SPDX-License-Identifier: GPL-3.0-or-later
 * Epic launch command line for prospero-win (docs/research/DESIGN_H.md §3 "Start",
 * EPIC_RESEARCH.md §4, Legendary core.py get_launch_parameters) and EOS detection
 * flags for the UI. Pure C, no heap and no network: the exchange code comes from a
 * caller callback (epic_auth wires GET …/oauth/exchange later). The result obeys the
 * runtime [application] arguments rules (src/prospero_env.h): at most 512 bytes after
 * trimming, printable strict UTF-8, balanced double quotes, and at most
 * EPIC_LAUNCH_WORDS_MAX words as pw_wine_launch_split counts them (space/tab separated,
 * "..." groups a word and the quotes are removed, no backslash escapes; the runtime keeps
 * PW_WINE_LAUNCH_WORDS = 32 slots). Nothing here logs; the
 * exchange code, account id and display name stay in caller buffers that
 * epic_launch_args_wipe clears. */
#ifndef PS5PCGL_EPIC_LAUNCH_H
#define PS5PCGL_EPIC_LAUNCH_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "prospero_env.h"

#define EPIC_LAUNCH_EXCHANGE_MAX 128u   /* exchange code bytes incl. NUL ([A-Za-z0-9], 32 hex in practice) */
#define EPIC_LAUNCH_APP_NAME_MAX 128u   /* appName / namespace / deployment id, without NUL */
#define EPIC_LAUNCH_NAME_MAX 96u        /* display name bytes, without NUL */
#define EPIC_LAUNCH_LOCALE_MAX 16u
#define EPIC_LAUNCH_PATH_MAX 260u       /* OVT path (Windows MAX_PATH) */
#define EPIC_LAUNCH_DEFAULT_LOCALE "en"
/* Word budget of the line: PW_WINE_LAUNCH_WORDS (32, third_party/prospero-win-parsers
 * pw_wine_launch.h) minus one slot kept free in case the runtime counts the executable. */
#define EPIC_LAUNCH_WORDS_MAX 31u
/* Exchange code length assumed by epic_launch_prepare's pre-flight (real codes are 32 hex). */
#define EPIC_LAUNCH_EXCHANGE_TYPICAL 32u

/* Result codes (stable, usable as diagnostic error codes; no secrets). */
enum {
    EPIC_LAUNCH_OK = 0,
    EPIC_LAUNCH_INVALID,      /* missing/NULL required field or output */
    EPIC_LAUNCH_APP_NAME,     /* appName empty, too long or not [A-Za-z0-9._-] */
    EPIC_LAUNCH_ACCOUNT,      /* accountId is not 32 hex digits */
    EPIC_LAUNCH_SANDBOX,      /* namespace empty, too long or not [A-Za-z0-9._-] */
    EPIC_LAUNCH_LOCALE,       /* locale not [A-Za-z0-9_-]{1,15} */
    EPIC_LAUNCH_EXCHANGE,     /* exchange code missing/invalid or the callback failed */
    EPIC_LAUNCH_CANCELLED,    /* cancel flag set (before or during the exchange call) */
    EPIC_LAUNCH_COMMAND,      /* manifest launch command / profile arguments: control bytes, bad UTF-8, odd quotes */
    EPIC_LAUNCH_OVT_PATH,     /* OVT path too long, has a quote or a control byte */
    EPIC_LAUNCH_DEPLOYMENT,   /* deployment id not [A-Za-z0-9._-] */
    EPIC_LAUNCH_TOO_LONG,     /* even without -epicusername the line exceeds PROSPERO_ARGUMENTS_MAX */
    EPIC_LAUNCH_TOO_MANY_WORDS /* even without -epicusername the line has more than EPIC_LAUNCH_WORDS_MAX words */
};
/* EpicLaunchArgs.flags */
enum {
    EPIC_LAUNCH_USERNAME_DROPPED = 1u << 0, /* line too long / too many words with the name: -epicusername left out */
    EPIC_LAUNCH_USERNAME_UNSAFE = 1u << 1,  /* name empty/too long/quote/control/bad UTF-8: -epicusername left out */
    EPIC_LAUNCH_HAS_OVT = 1u << 2,
    EPIC_LAUNCH_HAS_DEPLOYMENT = 1u << 3
};

typedef struct {
    const char *app_name;          /* required: appName (-epicapp) */
    const char *account_id;        /* required: 32 hex (-epicuserid); secret */
    const char *display_name;      /* optional: quoted -epicusername; secret */
    const char *locale;            /* optional: -epiclocale, NULL/"" = EPIC_LAUNCH_DEFAULT_LOCALE */
    const char *sandbox_id;        /* required: namespace (-epicsandboxid) */
    const char *launch_command;    /* optional: manifest launch_command (goes first) */
    const char *extra_command;     /* optional: catalog additional command line (after launch_command) */
    const char *ovt_path;          /* optional: Windows path of the ownership token file (-epicovt, quoted) */
    const char *deployment_id;     /* optional: -epicdeploymentid */
    const char *profile_arguments; /* optional: user profile arguments, appended last (counted in the limit) */
} EpicLaunchParams;

typedef struct {
    char arguments[PROSPERO_ARGUMENTS_MAX + 1]; /* complete [application] arguments line; secret */
    size_t length;
    unsigned words;                             /* word count as pw_wine_launch_split sees it */
    unsigned flags;                             /* EPIC_LAUNCH_* flags above */
} EpicLaunchArgs;

/* Exchange code source: writes a NUL-terminated code (< capacity bytes) for the session
 * owning access_token. 0 = ok, anything else = failure. Must honour *cancel when set.
 * Implementations must not log the token or the code. */
typedef int (*EpicExchangeFn)(void *ctx, const char *access_token, char *code, size_t capacity, atomic_int *cancel);

/* Builds the line from params and an already acquired exchange code. On any failure
 * out is wiped (all zero). EPIC_LAUNCH_* code. */
int epic_launch_build(const EpicLaunchParams *params, const char *exchange_code, EpicLaunchArgs *out);
/* Validates params, pre-flights the line with a EPIC_LAUNCH_EXCHANGE_TYPICAL-byte
 * placeholder code (length/word limits), then calls exchange (once) and builds the line;
 * no invalid or oversized request burns the single-use code. The local code copy is
 * wiped before returning. *exchange_error (optional) = callback result (0 if not called
 * or ok). EPIC_LAUNCH_* code; out wiped on failure. */
int epic_launch_prepare(const EpicLaunchParams *params, EpicExchangeFn exchange, void *ctx, const char *access_token,
                        atomic_int *cancel, EpicLaunchArgs *out, int *exchange_error);
/* Words of a line by pw_wine_launch_split rules (space/tab separators, quotes group). */
unsigned epic_launch_count_words(const char *line);
/* Clears every byte of args (secure against dead-store elimination). */
void epic_launch_args_wipe(EpicLaunchArgs *args);
void epic_launch_secure_zero(void *data, size_t size);
/* UI texts of result codes: catalogue key (any thread; I18N_KEY_COUNT for OK / unknown) and its text in the active
 * language (UI thread only; "" for OK / unknown). */
unsigned epic_launch_text_key(int code);
const char *epic_launch_text(int code);

/* EOS detection ------------------------------------------------------------------------------------------- */
enum {
    EPIC_EOS_SDK64 = 1u << 0,        /* EOSSDK-Win64-Shipping.dll */
    EPIC_EOS_SDK32 = 1u << 1,        /* EOSSDK-Win32-Shipping.dll */
    EPIC_EOS_BOOTSTRAPPER = 1u << 2, /* EOSBootstrapper*.exe */
    EPIC_EOS_BOOTSTRAP_PAIR = 1u << 3, /* launch exe "<stem>.exe" with "<stem>_game.exe" beside it (Trine 4 style) */
    EPIC_EOS_ANTICHEAT = 1u << 4,    /* EasyAntiCheat_EOS* (EOS Easy Anti-Cheat: not expected to run) */
    EPIC_EOS_TRUNCATED = 1u << 5     /* scan stopped at a limit (depth/entries): flags may be incomplete */
};
#define EPIC_EOS_REQUIRED (EPIC_EOS_SDK64 | EPIC_EOS_SDK32 | EPIC_EOS_BOOTSTRAPPER | EPIC_EOS_BOOTSTRAP_PAIR | EPIC_EOS_ANTICHEAT)
#define EPIC_EOS_SCAN_DEPTH 8u
#define EPIC_EOS_SCAN_ENTRIES 200000u
/* Flags of one file name (last path component, '/' or '\\' separators, case-insensitive). */
unsigned epic_eos_name_flags(const char *path);
/* Flags over a file list (e.g. manifest FML paths, install-relative). launch_exe
 * (install-relative, optional) enables EPIC_EOS_BOOTSTRAP_PAIR. */
unsigned epic_eos_paths_flags(const char *const *paths, size_t count, const char *launch_exe);
/* Scans an installed game directory (no symlinks followed, depth/entry limits).
 * Returns the flags, or -1 with errno when game_dir cannot be opened. */
long epic_eos_scan_dir(const char *game_dir, const char *launch_exe);
/* Nonzero when the flags mean the game needs EOS (UI badge in details). */
static inline int epic_eos_required(unsigned flags) { return (flags & EPIC_EOS_REQUIRED) != 0; }
#endif
