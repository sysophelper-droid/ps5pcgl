/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_RUNTIME_PROSPERO_H
#define PS5PCGL_RUNTIME_PROSPERO_H
#include <stddef.h>
#include <stdint.h>
#include "prospero_env.h"

/* prospero-win runtime integration (docs/GAME_RUNTIME.md):
 * - generator of .profile / input presets / profiles.lst exactly in the
 *   schema of the pinned runtime (v0.2.0 + capabilities of our fork),
 * - runtime folder check against our package manifest,
 * - per-game Wine prefix from the template (space check, version stamp,
 *   resumable copy),
 * - small shared helpers: SHA-256, bounded JSON reader, atomic file write.
 * No network, no mbedTLS: compiled into every build flavour. */

/* ---- SHA-256 ------------------------------------------------------------- */
typedef struct {uint32_t h[8];uint64_t length;unsigned char block[64];size_t used;} RuntimeSha256;
void runtime_sha256_init(RuntimeSha256 *c);
void runtime_sha256_update(RuntimeSha256 *c,const void *data,size_t size);
void runtime_sha256_final(RuntimeSha256 *c,unsigned char digest[32]);
void runtime_sha256(const void *data,size_t size,unsigned char digest[32]);
/* Lower-case hex of a digest into out[65]. */
void runtime_sha256_hex(const unsigned char digest[32],char out[65]);

/* ---- bounded JSON reader (no allocation; offsets into the buffer) ------- */
#define RUNTIME_JSON_DEPTH 32
/* Whole buffer is exactly one valid JSON value (+ whitespace). 0 or -1. */
int runtime_json_validate(const char *s,size_t n);
/* Value of key in the object starting at object_at: 0 found, 1 absent, -1 malformed/not an object. */
int runtime_json_find(const char *s,size_t n,size_t object_at,const char *key,size_t *value_at);
/* Iterate an array: *cursor starts at the array offset. 1 element, 0 end, -1 malformed. */
int runtime_json_next(const char *s,size_t n,size_t *cursor,size_t *value_at);
/* Decoded string (\uXXXX -> UTF-8, surrogate pairs; \u0000 refused). 0, or -1 (type, size, malformed). */
int runtime_json_string(const char *s,size_t n,size_t at,char *out,size_t capacity);
int runtime_json_u64(const char *s,size_t n,size_t at,uint64_t *out);   /* non-negative integer only */
int runtime_json_bool(const char *s,size_t n,size_t at,int *out);
/* Append a JSON string literal (quoted, escaped) at *used; -1 if it does not fit. */
int runtime_json_put_string(char *out,size_t capacity,size_t *used,const char *text);

/* ---- files ---------------------------------------------------------------- */
/* tmp + fsync + rename + fsync(dir); never follows a link at path. mode is the
 * final file mode (0666 for files the runtime title reads/writes). 0 written,
 * 1 identical content already present (untouched), -1 errno. */
int runtime_write_atomic(const char *path,const void *data,size_t size,unsigned mode);
/* Only for replaceable, non-secret install metadata on possibly mode-less media. */
int runtime_write_game_cache(const char *path,const void *data,size_t size);
/* Read a whole regular file (no links) of at most limit bytes into a
 * memory_budget buffer (+ NUL). 0, 1 absent, -1 errno (EFBIG over limit). */
int runtime_read_file(const char *path,size_t limit,char **data,size_t *size);

/* ---- capabilities of the installed runtime -------------------------------- */
enum {
    RUNTIME_CAP_RETURN=1u<<0,     /* return=<TITLE>, session=<uuid> (our fork patch 1) */
    RUNTIME_CAP_EXIT=1u<<1,       /* exit=1 closes to Home (PC5 0012 semantics) */
    RUNTIME_CAP_STICK_KEYS=1u<<2, /* [input] left_stick_up..right_stick_right (PC5 0003) */
    RUNTIME_CAP_DUALSENSE=1u<<3,  /* [input] mode = dualsense (PC5 0004) */
    RUNTIME_CAP_MENU=1u<<4,       /* [display] menu (upstream after v0.2.0) */
    RUNTIME_CAP_LIBRARY128=1u<<5, /* profiles.lst limit 128 instead of 32 */
    RUNTIME_CAP_VKD3D=1u<<6,      /* D3D12 DLLs available to prefixes */
    RUNTIME_CAP_HUD=1u<<7,        /* cursor-plane HUD (PC5 0008): first declared by runtime .37 (fork 0107, RADV 0016) for [hud] show,
                                   * corner, size (the performance overlay on VideoOut's second cursor, every renderer) and
                                   * [display] fps_limit (docs/PERF_OVERLAY.md, docs/RUNTIME_37.md section 0) */
    RUNTIME_CAP_DEADZONE=1u<<8,   /* [input] stick_deadzone, trigger_deadzone (0..50), rumble (0..100): runtime 0.2.0-ps5steam.4
                                   * (names and ranges of Playden's "settings-input-tuning"); before it the title refuses them */
    RUNTIME_CAP_WINE_DEBUG=1u<<9, /* [debug] winedebug = <channels>: the title's own key since v0.2.0
                                   * (pw_game_profile.c debug_field, wine64_main.c), so every runtime of
                                   * version 0.2.0 / 0.2.0-* has it; a later runtime declares "wine_debug" */
    RUNTIME_CAP_MEDIA=1u<<10,     /* Media Foundation on FFmpeg (winegstreamer, PC5 0009/0011/0037) + <runtime>/prefix-media.reg,
                                   * merged once into system.reg of every prefix (runtime_prefix_registry) */
    RUNTIME_CAP_DOTNET=1u<<11,    /* .NET registry of winemono-support (InstallRoot ...) as <runtime>/prefix-dotnet.reg, same way */
    /* Runtime 0.2.0-ps5steam.5 (docs/RUNTIME_05.md section 0): a .4 parser refuses the whole profile with these keys. */
    RUNTIME_CAP_DS_EXTRAS=1u<<12, /* [input] trigger_rumble, trigger_resistance (0..100), light_bar = RRGGBB */
    RUNTIME_CAP_DS_SUMMARY=1u<<13,/* session-N.log "PW_WINE64 dualsense summary ..." at the end of a game (no profile key) */
    RUNTIME_CAP_INPUT_SWITCH=1u<<14,/* [input] switch = 0/1, switch_preset = <preset>: Create + Triangle in the game */
    /* Runtime 0.2.0-ps5steam.6 (docs/RUNTIME_06.md section 0): <button> = mouse_x1|mouse_x2|mouse_wheel_up|_down|_left|_right
     * (a .5 parser refuses them): the generator writes them only for a runtime declaring it (RUNTIME_E_UNSUPPORTED otherwise;
     * game_launch drops them first, docs/GAME_PAD.md section 8). */
    RUNTIME_CAP_MOUSE_WHEEL=1u<<15,
    /* runtime .15 (Wine 1045 from PC5 0978, Proton's): Wine's own amd_ags_x64.dll, which reports a driver to AMD-sponsored
     * games that ship AMD's (Spider-Man Remastered "driver below requirements", TLOU II "Driver Supported: NO"):
     * dll_overrides amd_ags_x64=b when the game's folder has one (RuntimeLaunchSpec.ags_builtin) */
    RUNTIME_CAP_AMD_AGS=1u<<16,
    /* runtime .16 (fork 0051): [debug] env takes VKD3D-Proton's VKD3D_ variables (RuntimeLaunchSpec.vkd3d_no_present_wait) */
    RUNTIME_CAP_VKD3D_ENV=1u<<17,
    /* Runtime 0.2.0-ps5steam.19 (docs/RUNTIME_19.md section 0): a .18 parser refuses the profile with any of these sections or
     * keys, so the generator writes them only for a runtime declaring the capability (docs/RUNTIME_INTEGRATION_19.md). */
    RUNTIME_CAP_MEMORY_GUARD=1u<<18,  /* [guard]: memory and frame guard, session state file (A1, fork 0054) */
    RUNTIME_CAP_AUDIO_SURROUND=1u<<19,/* [audio] speakers = stereo|5.1|7.1 (A1) */
    RUNTIME_CAP_REFRESH_120=1u<<20,   /* [display] refresh = 120|60 reaches the display (A1; the key was taken and ignored before) */
    RUNTIME_CAP_PLAYERS4=1u<<21,      /* [input] players = 2..4 (A2, fork 0055) */
    RUNTIME_CAP_PAD_PLAYSTATION=1u<<22,/* [input] mode = playstation: a wired DualShock 4 (A2, Wine 1081) */
    RUNTIME_CAP_OVERLAY=1u<<23,       /* [overlay] menu + text_<key>: in-game menu on Options + Create (A3, fork 0056) */
    RUNTIME_CAP_BASE_LAYERS=1u<<24,   /* [prefix] base = <dir>: read-only Windows base layers of a thin prefix (A4, fork 0057) */
    /* Runtime 0.2.0-ps5steam.20 (docs/RUNTIME_20.md section 0): a .19 parser refuses the profile with [stall]. */
    RUNTIME_CAP_STALL_TEXT=1u<<25,    /* [stall] text_<key>: the stall overlay's words in the app language (R1, fork 0058) */
    RUNTIME_CAP_URL_OPEN=1u<<26,      /* [url] open + text_<key>: a game's web address as a QR code (R2, fork 0059, Wine 1084) */
    /* Runtime 0.2.0-ps5steam.21 (docs/RUNTIME_21.md section 0, night 2026-11-16 PEERS A7/A20/A21). */
    RUNTIME_CAP_CHROMIUM_MEMORY=1u<<27,/* [debug] env PW_CHROMIUM_MEMORY=1 turns on Wine's V8/Chromium memory rules (cleared pages
                                        * beside guarded ones, STATUS_COMMITMENT_LIMIT): written for NW.js games only (A20) */
    RUNTIME_CAP_GAME_LOCALE=1u<<28,   /* [debug] env LC_ALL=<ll_CC>.UTF-8: the title takes that one name besides the families
                                       * (A21); Wine's Windows locale of the game. An older parser refuses the profile with it. */
    /* Runtime 0.2.0-ps5steam.23 (night 2026-11-16/17, PEERS B/C; docs/NIGHT_PLAN_2026-11-16_BC.md). */
    RUNTIME_CAP_CHILD_PROCESSES=1u<<29,/* C39: [debug] env PW_CHILDREN=1 lets a game start helper processes (a second Wine process
                                        * on the title's server); written only for a game whose profile turns it on */
    RUNTIME_CAP_WINE_D3D_CONFIG=1u<<30,/* B27: [debug] env WINE_D3D_CONFIG=<wined3d settings> (prospero_env_wine_d3d_config): the
                                        * title takes that one name besides the families; an older parser refuses the profile */
    RUNTIME_CAP_DXVK3=1u<<31           /* C37: <runtime>/dxvk3/{x64,x86}, DXVK 3.1.1 that dxvk_select.c copies into the prefix of a
                                        * game whose profile asks for it (the template keeps DXVK 2.6.2); no profile key */
};
/* Capability bit for a manifest name ("return", "stick_keys", ...), 0 unknown. */
uint32_t runtime_capability_bit(const char *name);
/* Capabilities a runtime version has without declaring them (RUNTIME_CAP_WINE_DEBUG for 0.2.0 and
 * 0.2.0-*: upstream features of the pinned title); 0 for any other version. */
uint32_t runtime_version_capabilities(const char *version);
/* Profiles allowed in profiles.lst for these capabilities (32 or 128). */
unsigned runtime_library_limit(uint32_t caps);

/* ---- launch spec -> .profile ---------------------------------------------- */
#define RUNTIME_BUTTONS 17
#define RUNTIME_STICK_KEYS 8
#define RUNTIME_KEY_SIZE 24   /* "mouse_wheel_right" + NUL (runtime .6) */
#define RUNTIME_ENV_MAX PROSPERO_ENV_MAX      /* [debug] env lines (pinned parser limit) */
#define RUNTIME_ENV_SIZE PROSPERO_ENV_ENTRY   /* "NAME=VALUE" + NUL */
/* WINED3D (B27): Wine's own Direct3D 8-11 and DXGI (dll_overrides d3d8,d3d9,d3d10core,d3d11,dxgi=b) without OpenGL (graphics =
 * dxvk: no Zink) - wined3d draws with Vulkan through [debug] env WINE_D3D_CONFIG=renderer=vulkan (game_launch). */
enum {RUNTIME_GFX_AUTO,RUNTIME_GFX_GDI,RUNTIME_GFX_DXVK,RUNTIME_GFX_OPENGL,RUNTIME_GFX_D3D12,RUNTIME_GFX_WINED3D,RUNTIME_GFX_COUNT};
/* Control modes of the game profile (task 54/55/55a). MIXED = XInput pad and
 * the bound keys/mouse at once; KEYBOARD_MOUSE = keys/mouse only (USB keyboard
 * and mouse always work in every mode, prospero-win pw_hid_ps5). */
/* PLAYSTATION (runtime .19, RUNTIME_CAP_PAD_PLAYSTATION): like DUALSENSE, but the game sees a wired DualShock 4. */
enum {RUNTIME_INPUT_XINPUT,RUNTIME_INPUT_DUALSENSE,RUNTIME_INPUT_KEYBOARD_MOUSE,RUNTIME_INPUT_MIXED,RUNTIME_INPUT_PLAYSTATION,RUNTIME_INPUT_COUNT};
/* Runtime .19 sections (docs/RUNTIME_19.md section 0). Limits of the title's parser. */
#define RUNTIME_PLAYERS_MAX 4u
#define RUNTIME_GUARD_MARKS 6u            /* resident_warn, resident_stop, direct_warn, direct_stop, flexible_warn, flexible_stop */
#define RUNTIME_GUARD_MIB_MAX 65535u
#define RUNTIME_GUARD_STOP_AFTER_MAX 600u
#define RUNTIME_GUARD_NO_FRAME_MAX 3600u
#define RUNTIME_GUARD_PATH 188u           /* [guard] state: at most 187 bytes + NUL */
#define RUNTIME_GUARD_TEXT 160u           /* warn_text, close_text, stall_text: 1..159 bytes + NUL */
#define RUNTIME_GUARD_TEXTS 3u
#define RUNTIME_OVERLAY_TEXTS 26u
#define RUNTIME_OVERLAY_TEXT 96u          /* text_<key>: 1..95 bytes + NUL */
#define RUNTIME_BASE_MAX 4u
#define RUNTIME_BASE_PATH 192u            /* [prefix] base: under 192 bytes + NUL */
/* Runtime .20 [stall] (docs/RUNTIME_20.md section 0, src/pw_stall_text.h of fork 0058). */
#define RUNTIME_STALL_HINT 5u             /* text_hint (manifest capability stall_hint) */
#define RUNTIME_STALL_TEXTS 6u            /* first, first_note, frozen, close, close_menu, hint */
#define RUNTIME_STALL_TEXT 128u           /* text_<key>: 1..127 bytes + NUL */
#define RUNTIME_STALL_TIME "{time}"       /* where the title puts M:SS: at most once in first and frozen, never elsewhere */
/* Runtime .20 [url] (docs/RUNTIME_20.md section 0.2, src/pw_url_text.h of fork 0059). */
#define RUNTIME_URL_TEXTS 4u              /* title, scan, code, close */
#define RUNTIME_URL_TEXT 128u             /* text_<key>: 1..127 bytes + NUL */
#define RUNTIME_URL_CODE "{code}"         /* where the title puts the sign-in code: at most once in code, never elsewhere */
#define RUNTIME_KEEP 0xffffu              /* a guard number left to the title (no line) */
/* text_<key> names of [overlay] in the title's order (src/pw_overlay_text.h of fork 0056). */
extern const char *const runtime_overlay_text_keys[RUNTIME_OVERLAY_TEXTS];
/* [guard] state / [prefix] base path rules of the title: absolute, letters, digits and _ - . /, no "//", no "." or ".."
 * element, no trailing '/', shorter than limit. 1 accepted, 0 refused. */
int runtime_profile_path_ok(const char *path,size_t limit);
/* A [guard]/[overlay] text: UTF-8 without control characters, 1..limit-1 bytes. 1 accepted, 0 refused. */
int runtime_profile_text_ok(const char *text,size_t limit);
/* text_<key> names of [stall] in the title's order; a [stall] text by the title's rule (pw_stall_text_valid): UTF-8 without
 * control characters (C0, DEL, C1), 1..RUNTIME_STALL_TEXT-1 bytes, RUNTIME_STALL_TIME at most once for first/frozen (0, 2)
 * and never for the others. 1 accepted, 0 refused. */
extern const char *const runtime_stall_text_keys[RUNTIME_STALL_TEXTS];
int runtime_stall_text_ok(unsigned key,const char *text);
/* text_<key> names of [url] in the title's order; a [url] text by the title's rule (pw_url_text_valid): [stall]'s rule without
 * "{time}", RUNTIME_URL_CODE at most once for code (2) and never for the others. 1 accepted, 0 refused. */
extern const char *const runtime_url_text_keys[RUNTIME_URL_TEXTS];
int runtime_url_text_ok(unsigned key,const char *text);
/* INHERIT: no mouse line (preset decides); NONE writes mouse = none. */
enum {RUNTIME_STICK_INHERIT,RUNTIME_STICK_NONE,RUNTIME_STICK_LEFT,RUNTIME_STICK_RIGHT};
enum {RUNTIME_SCALING_FIT,RUNTIME_SCALING_INTEGER,RUNTIME_SCALING_STRETCH};
enum {RUNTIME_CPU_DEFAULT,RUNTIME_CPU_NATIVE,RUNTIME_CPU_TRANSLATOR};
/* Button order = prospero-win PW_GAME_BUTTON order. */
extern const char *const runtime_button_names[RUNTIME_BUTTONS];
extern const char *const runtime_stick_key_names[RUNTIME_STICK_KEYS];
/* Wave-1 input of the generator (integrator maps game_profile -> this). */
typedef struct {
    uint32_t appid;
    char name[257];                 /* display name, UTF-8 (cut to 96 bytes) */
    char install_dir[512];          /* POSIX game folder (/data/..., /mnt/usbN/... or /mnt/extN/...) */
    char executable[260];           /* relative to install_dir, '/' or '\\' */
    char working_dir[260];          /* relative to install_dir, "" = folder of the executable */
    uint8_t working_dir_root;       /* use install_dir itself */
    char arguments[513];
    char extra_dll_overrides[257];  /* appended after the graphics table, WINEDLLOVERRIDES syntax */
    uint8_t arch;                   /* 32 or 64 */
    uint8_t graphics;               /* RUNTIME_GFX_* */
    uint8_t input_mode;             /* RUNTIME_INPUT_* */
    uint8_t mouse_stick;            /* RUNTIME_STICK_* */
    uint32_t mouse_speed;           /* px/s at full tilt, 0 = runtime default (1200) */
    char preset[33];                /* "" or a runtime_preset_name() */
    char buttons[RUNTIME_BUTTONS][RUNTIME_KEY_SIZE];       /* "" unset, "none", key, mouse_*, vk:0xNN */
    char stick_keys[RUNTIME_STICK_KEYS][RUNTIME_KEY_SIZE]; /* needs RUNTIME_CAP_STICK_KEYS */
    uint16_t desktop_width,desktop_height;                 /* 0 = 1920x1080 */
    uint8_t scaling,view_desktop,show_fps,menu;
    uint8_t cpu,thread_scheduling,shared_input,fast_clock;
    uint8_t deadzone;               /* stick dead zone percent 1..50, 0 = runtime default; written only with RUNTIME_CAP_DEADZONE */
    uint8_t trigger_deadzone;       /* L2/R2 dead zone percent 1..50, 0 = runtime default; RUNTIME_CAP_DEADZONE */
    uint8_t rumble;                 /* rumble strength percent 0..100, RUNTIME_RUMBLE_DEFAULT (100, runtime_spec_init) = not
                                       written; RUNTIME_CAP_DEADZONE */
    uint8_t ddraw_builtin;          /* 1: Wine's own ddraw.dll ("ddraw=b", replaces any ddraw entry of extra_dll_overrides) */
    uint8_t vkd3d_no_present_wait;  /* 1: env VKD3D_DISABLE_EXTENSIONS=VK_KHR_present_wait,VK_EXT_descriptor_buffer (one of
                                     * the 5 lines), only with RUNTIME_CAP_VKD3D_ENV, a free line and no such line of the
                                     * profile: Horizon Zero Dawn stayed black on .15 and .16 (VKD3D-Proton then neither waits
                                     * on presents nor uses RADV's descriptor buffers) */
    uint8_t ags_builtin;            /* 1: Wine's own amd_ags_x64.dll ("amd_ags_x64=b"); 2: none ("amd_ags_x64=d": the game ships
                                     * no AGS, as on Windows, where LoadLibrary finds none - Wine's copy without a version resource
                                     * recursed into itself to a stack overflow, Blade of Darkness); only with RUNTIME_CAP_AMD_AGS */
    uint8_t env_count;              /* [debug] env lines used (0..RUNTIME_ENV_MAX) */
    char env[RUNTIME_ENV_MAX][RUNTIME_ENV_SIZE]; /* "NAME=VALUE", rules of prospero_env.h (show_fps included) */
    char winedebug[PROSPERO_WINEDEBUG_MAX+1];   /* "" = the title's WINEDEBUG; else [debug] winedebug (prospero_winedebug_check),
                                                   written only with RUNTIME_CAP_WINE_DEBUG */
    /* RUNTIME_CAP_DS_EXTRAS (runtime .5): 0 = no line; light_bar only with light_bar_set (0xRRGGBB, 0 = dark). */
    uint8_t trigger_rumble,trigger_resistance,light_bar_set;
    uint32_t light_bar;
    /* RUNTIME_CAP_INPUT_SWITCH (runtime .5): switch = 1 when input_switch; switch_preset ("" = none) a runtime_preset_name(). */
    uint8_t input_switch;
    char switch_preset[33];
    /* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md section 3): "" = the game runs from Z:\<install_dir>; else the Windows
     * folder that shows install_dir (runtime_prefix_steam_link: C:\Program Files (x86)\Steam\steamapps\common\<installdir>),
     * used for exe and cwd. No runtime capability needed (plain paths). */
    char windows_dir[260];
    /* Runtime .19 (docs/RUNTIME_19.md section 0), each written only for a runtime declaring its capability (else left out:
     * the game still starts with the runtime's defaults). */
    uint8_t players;                /* RUNTIME_CAP_PLAYERS4: 2..4 writes [input] players; 0/1 = one controller (no line) */
    uint8_t speakers;               /* RUNTIME_CAP_AUDIO_SURROUND: 6 or 8 writes [audio] speakers = 5.1/7.1; 0/2 = stereo (no section) */
    uint8_t refresh;                /* RUNTIME_CAP_REFRESH_120: 120 or 60 writes [display] refresh; 0 = no line */
    uint8_t guard;                  /* RUNTIME_CAP_MEMORY_GUARD: 1 writes [guard] (the fields below), 0 none */
    uint8_t guard_memory;           /* 0 = memory = off (the frame watch stays), 1 = the title's default (no line) */
    uint16_t guard_stop_after_s;    /* 1..600, RUNTIME_KEEP = no line */
    uint16_t guard_no_frame_s;      /* 0..3600 (0 = off), RUNTIME_KEEP = no line */
    uint16_t guard_marks[RUNTIME_GUARD_MARKS]; /* MiB 0..65535 (0 = off), RUNTIME_KEEP = no line */
    char guard_state[RUNTIME_GUARD_PATH];      /* "" = no session state file */
    char guard_text[RUNTIME_GUARD_TEXTS][RUNTIME_GUARD_TEXT]; /* warn, close, stall: "" = the title's English */
    uint8_t pad_switch;             /* opted in and declared by the installed runtime */
    uint8_t overlay;                /* RUNTIME_CAP_OVERLAY: 1 writes [overlay] menu = on and the texts, 0 none */
    char overlay_text[RUNTIME_OVERLAY_TEXTS][RUNTIME_OVERLAY_TEXT]; /* runtime_overlay_text_keys order, "" = the title's English */
    uint8_t base_count;             /* RUNTIME_CAP_BASE_LAYERS: [prefix] base lines (search order) */
    char base[RUNTIME_BASE_MAX][RUNTIME_BASE_PATH];
    /* Runtime .20: RUNTIME_CAP_STALL_TEXT writes [stall] with the non-empty texts (runtime_stall_text_keys order, "" = the title's
     * English); the title uses close_menu instead of close when [overlay] menu = on. */
    char stall_text[RUNTIME_STALL_TEXTS][RUNTIME_STALL_TEXT];
    /* Runtime .20 (R2): RUNTIME_CAP_URL_OPEN with url_open 1 writes [url] open = on and the non-empty texts
     * (runtime_url_text_keys order, "" = the title's English); 0 writes nothing (Wine refuses winebrowser as before). */
    uint8_t url_open;
    char url_text[RUNTIME_URL_TEXTS][RUNTIME_URL_TEXT];
    /* Runtime .37 (docs/RUNTIME_37.md section 0), only with RUNTIME_CAP_HUD: hud 1 writes [hud] show = on, corner
     * (RUNTIME_HUD_*) and size (hud_size 1, 2 or 3 with hud_xl; 0 = the title's 2); fps_limit 1..RUNTIME_FPS_LIMIT_MAX writes [display]
     * fps_limit, 0 none. */
    uint8_t hud,hud_corner,hud_size,hud_xl;
    uint8_t fps_limit;
} RuntimeLaunchSpec;
enum {RUNTIME_HUD_TOP_LEFT,RUNTIME_HUD_TOP_RIGHT,RUNTIME_HUD_BOTTOM_LEFT,RUNTIME_HUD_BOTTOM_RIGHT,RUNTIME_HUD_CORNERS};
#define RUNTIME_FPS_LIMIT_MAX 240u
/* Render errors (also diag profile.stage error values). */
enum {RUNTIME_OK=0,RUNTIME_E_ARGUMENT=1,RUNTIME_E_APPID,RUNTIME_E_NAME,RUNTIME_E_INSTALL_DIR,RUNTIME_E_EXECUTABLE,
      RUNTIME_E_WORKING_DIR,RUNTIME_E_PATH_LONG,RUNTIME_E_ARGUMENTS,RUNTIME_E_DLL_OVERRIDES,RUNTIME_E_ARCH,
      RUNTIME_E_GRAPHICS,RUNTIME_E_INPUT,RUNTIME_E_KEY,RUNTIME_E_PRESET,RUNTIME_E_UNSUPPORTED,RUNTIME_E_DISPLAY,
      RUNTIME_E_TOO_LARGE,RUNTIME_E_ENV};
#define RUNTIME_DEADZONE_MAX 50u
#define RUNTIME_RUMBLE_DEFAULT 100u
void runtime_spec_init(RuntimeLaunchSpec *spec);
/* WINEDLLOVERRIDES list (";" entries of ","-separated names "=" load order): drops every
 * mention of dll (any case, optional ".dll" suffix or "*" prefix; an entry left without
 * names goes away) and appends "dll=order". 0, or -1 (EINVAL bad input, ENAMETOOLONG
 * result does not fit capacity; text unchanged). */
int runtime_dll_overrides_set(char *text,size_t capacity,const char *dll,const char *order);
/* 1 if a binding value is accepted by the runtime parser ("" counts as unset -> 1); the runtime .6 mouse values too
 * (runtime_key_mouse_wheel tells them apart: they need RUNTIME_CAP_MOUSE_WHEEL). */
int runtime_key_valid(const char *key);
/* 1 for mouse_x1, mouse_x2, mouse_wheel_up/_down/_left/_right (capability mouse_wheel), else 0. */
int runtime_key_mouse_wheel(const char *key);
/* POSIX folder -> Windows path through Z: (Z: maps to /). 0, or RUNTIME_E_* . */
int runtime_windows_path(const char *posix_dir,const char *relative,char *out,size_t capacity);
/* L2: relative (may be NULL) below a Windows folder "C:\..." (drive letter, '\'-separated, Windows-safe names). 0 or RUNTIME_E_*. */
int runtime_windows_path_at(const char *windows_dir,const char *relative,char *out,size_t capacity);
/* L2 steamapps path (Playden #826): <prefix>/drive_c/Program Files (x86)/Steam/steamapps/common/<installdir> becomes a link to
 * game_dir (an older link to another folder - the game moved - is replaced; parents made 0777) and windows_dir gets
 * "C:\Program Files (x86)\Steam\steamapps\common\<installdir>". installdir: one Windows-safe name (appinfo config/installdir).
 * 0 ready, 1 not possible (a real folder/file of that name, bad name: the game keeps Z:\, windows_dir ""),
 * -1 errno. Wine must not run (prepare stage). */
#define RUNTIME_STEAM_COMMON "drive_c/Program Files (x86)/Steam/steamapps/common"
#define RUNTIME_STEAM_COMMON_WINDOWS "C:\\Program Files (x86)\\Steam\\steamapps\\common"
int runtime_prefix_steam_link(const char *prefix_dir,const char *installdir,const char *game_dir,char *windows_dir,size_t capacity);
/* Only the online library may use Wine's virtual link fallback. */
int runtime_prefix_steam_link_offline(const char *,const char *,const char *,char *,size_t);
int runtime_prefix_steam_unlink(const char *prefix_dir);
/* Profile id / file name for a game: its game_id_stem (steam-<appid>), <stem>.profile. -1 invalid game id. */
int runtime_profile_id(uint32_t appid,char out[32]);
/* 1 when the generator leaves the preset line out: a pad mode (xinput, dualsense) is the pad alone, so a
 * keyboard preset (bindings, stick cursor) is not written; under dualsense neither is ps5steam-xinput. */
int runtime_preset_dropped(unsigned input_mode,int preset);
/* Render the whole .profile text (<= 8192 bytes). RUNTIME_OK or RUNTIME_E_*. */
int runtime_profile_render(const RuntimeLaunchSpec *spec,uint32_t caps,char *out,size_t capacity,size_t *length);
/* Render and write the active <stem>.profile atomically;
 * sha256_hex (optional) gets the content digest for the launch journal. */
int runtime_profile_install(const RuntimeLaunchSpec *spec,uint32_t caps,char sha256_hex[65]);

/* ---- shared input presets (<root>/input/<name>.input) --------------------- */
enum {RUNTIME_PRESET_XINPUT,RUNTIME_PRESET_WASD,RUNTIME_PRESET_MOUSE,RUNTIME_PRESET_ARROWS,RUNTIME_PRESET_COUNT};
const char *runtime_preset_name(int preset);       /* ps5steam-xinput ... */
/* Preset text; WASD needs RUNTIME_CAP_STICK_KEYS (RUNTIME_E_UNSUPPORTED). */
int runtime_preset_render(int preset,uint32_t caps,char *out,size_t capacity,size_t *length);
/* Write every preset the runtime supports; unsupported ones are skipped. 0 or -1 errno. */
int runtime_presets_install(uint32_t caps,unsigned *written);

/* ---- profiles.lst ----------------------------------------------------------- */
typedef struct {
    unsigned foreign,ours,dropped_ours,invalid_commented,duplicates_commented;
    int created;                     /* no index existed (built from a directory scan) */
} RuntimeListReport;
/* Merge: keep foreign lines and comments in place (invalid/duplicate foreign
 * entries are commented out, since one bad line makes the title refuse the
 * whole index), drop old steam-*.profile lines, append steam-<appid>.profile for
 * appids in priority order while the limit allows. existing==NULL: no index;
 * scanned[] (directory listing) then supplies the foreign entries.
 * 0, or -1 (EINVAL, ENOSPC: foreign entries already fill the limit, E2BIG out). */
int runtime_profiles_merge(const char *existing,size_t length,const char *const *scanned,size_t scanned_count,
                           const uint32_t *appids,size_t count,unsigned limit,char *out,size_t capacity,
                           size_t *out_length,RuntimeListReport *report);
/* Read/scan, merge and atomically rewrite profiles.lst. appids[0] = the game
 * being launched (it must fit, else ENOSPC). count 0 (appids may be NULL)
 * only drops our steam-*.profile lines (uninstall of the last such game). */
int runtime_profiles_sync(const uint32_t *appids,size_t count,uint32_t caps,RuntimeListReport *report);

/* ---- installed runtime ------------------------------------------------------ */
#ifndef PS5PCGL_PRIVATE_RUNTIME_VERSION
#define PS5PCGL_PRIVATE_RUNTIME_VERSION "0.2.0-ps5pcgl.47"
#endif
/* Runtime names follow the version (docs/REBRAND.md): ps5pcgl-runtime.json from 0.2.0-ps5pcgl.37, ps5steam-runtime.json up
 * to 0.2.0-ps5steam.36 and in PPSA99995. runtime_check reads both: a manifest counts only under the name of its own version's
 * family (and, private, only with the pinned version); with two such (PPSA99995 after a standalone .37 -> .33 rollback that
 * left the other one behind) the one whose files are all there with their sizes wins, the newer file first. */
#define RUNTIME_MANIFEST_NAME "ps5pcgl-runtime.json"
#define RUNTIME_MANIFEST_OLD_NAME "ps5steam-runtime.json"
#define RUNTIME_TEMPLATE_MANIFEST "template.json"
#define RUNTIME_MANIFEST_LIMIT (8u*1024u*1024u)
#define RUNTIME_MANIFEST_FILES 65536u
#define RUNTIME_PREFIX_SPARE (256ull*1024u*1024u)
#define RUNTIME_STAMP "drive_c/.ps5steam-template"
enum {RUNTIME_CHECK_QUICK=0,RUNTIME_CHECK_FULL=1,RUNTIME_CHECK_REPAIR_EXEC=2,RUNTIME_CHECK_PRIVATE=4};
enum {RUNTIME_STATUS_OK,RUNTIME_STATUS_MISSING,RUNTIME_STATUS_MANIFEST,RUNTIME_STATUS_FILE_MISSING,
      RUNTIME_STATUS_SIZE,RUNTIME_STATUS_HASH,RUNTIME_STATUS_EXEC,RUNTIME_STATUS_IO};
typedef struct {
    int status;                       /* RUNTIME_STATUS_* */
    char version[32];
    uint32_t capabilities;
    uint32_t files,bad_files,exec_fixed;
    uint64_t bytes;
    char gbe[48];                     /* "gbe": gbe_fork tag under APP_PATH_GBE, "" if absent */
    uint8_t steam_online,debug_registers; /* .45, independent manifest flags like pad_switch (32-bit mask full) */
    uint8_t pad_switch;               /* manifest capability "pad_switch" */
    uint8_t hud_xl;                   /* manifest capability "hud_xl" */
    uint8_t stall_hint;               /* manifest capability "stall_hint" */
} RuntimeInfo;
/* Check runtime_dir (selected package when NULL) against its
 * manifest {"version", "files":[{"path","sha256","exec","size"?}],
 * "capabilities"?:[...]}. Returns status (>=0), -1 only for bad arguments. */
int runtime_check(const char *runtime_dir,unsigned flags,RuntimeInfo *info);
/* The manifest name of a runtime version: RUNTIME_MANIFEST_NAME for <upstream>-ps5pcgl.<n>, else RUNTIME_MANIFEST_OLD_NAME
 * (docker/runtime/runtime_manifest.py manifest_name). */
const char *runtime_manifest_name(const char *version);
/* Parse a manifest document (exposed for tests); 0 or -1. */
int runtime_manifest_parse(const char *s,size_t n,RuntimeInfo *info);

/* ---- per-game prefix ---------------------------------------------------------- */
typedef struct {
    uint32_t files_total,files_done,reused;
    uint64_t bytes_total,bytes_done;
    int refreshed;                    /* existing prefix with another stamp: only drive_c/windows refreshed */
    int already;                      /* stamp matched, nothing copied */
    int thin;                         /* M1: the prefix is thin afterwards (runtime_prefix_prepare_layout) */
} RuntimePrefixProgress;
/* Return non-zero from the callback to cancel (ECANCELED); called every file. */
typedef int (*RuntimeProgress)(void *context,const RuntimePrefixProgress *progress);
/* Make prefix_dir a copy of template_dir (its template.json lists the files)
 * stamped with version. Missing prefix: staged beside it and renamed in;
 * existing prefix with another stamp: Wine's drive_c/windows files and any
 * missing file are replaced, user data (saves, registry) is kept.
 * Free space (template + RUNTIME_PREFIX_SPARE, console reserve on /data) is
 * checked first and every 64 files. 0, or -1 errno (ENOSPC, EIO hash, ...). */
int runtime_prefix_prepare(const char *template_dir,const char *prefix_dir,const char *version,
                           RuntimeProgress progress,void *context,RuntimePrefixProgress *out);
/* M1 thin prefixes (docs/RUNTIME_19.md section 0.6, layout ps5pcgl-thin/1 of template.json "thin"): flags
 * RUNTIME_PREFIX_THIN_OK = the runtime's base layer of this version is installed (runtime_base_ready) and the profile names
 * it: an existing thin prefix ("thin/1:<v>" stamp) stays thin (another version: its own files under drive_c/windows that the
 * layout keeps, missing folders and files, then the stamp); without it a thin prefix becomes thick (the refresh above).
 * RUNTIME_PREFIX_THIN_NEW (with THIN_OK) = a missing prefix is made thin: every template folder, every own file, stamp
 * "thin/1:<version>" last. A template without a "thin" entry of that format keeps every prefix thick. An existing thick
 * prefix is never made thin. out->thin = the prefix is thin afterwards. */
enum {RUNTIME_PREFIX_THIN_OK=1u,RUNTIME_PREFIX_THIN_NEW=2u};
#define RUNTIME_THIN_FORMAT "ps5pcgl-thin/1"
#define RUNTIME_THIN_STAMP "thin/1:"
int runtime_prefix_prepare_layout(const char *template_dir,const char *prefix_dir,const char *version,unsigned flags,
                                  RuntimeProgress progress,void *context,RuntimePrefixProgress *out);
/* 1 the template file belongs to the base layer (drive_c/windows/ except win.ini, system.ini and .ps5steam-keep files),
 * 0 it stays in a thin prefix. */
int runtime_thin_base_file(const char *relative);
/* 1 thin stamp "thin/1:<version>" of the prefix (version[32] gets the version), 0 thick or none, -1 errno. */
int runtime_prefix_thin(const char *prefix_dir,char version[32]);
/* Base layer of a runtime version: <base_root>/<version>/windows/ = the template's base files (runtime_thin_base_file,
 * path below drive_c/windows/), SHA-256 checked against template.json, files 0666, folders 0777, then the marker
 * <base_root>/<version>/.ps5pcgl-base = "ps5pcgl-base/1 <version> <files> <bytes> <template.json SHA-256>" written last, after
 * every folder of the layer was fsynced. Ready ("already") = a marker naming the digest of the template.json read now (1.4.5
 * review; an older marker without it installs again). A file already there with the right size and digest is kept (resume). Free space (missing bytes + RUNTIME_PREFIX_SPARE, console reserve) checked.
 * 0 ready (out->already when the marker matched), -1 errno (ENOTSUP: the template has no thin layout). */
#define RUNTIME_BASE_MARKER ".ps5pcgl-base"
#define RUNTIME_BASE_FORMAT "ps5pcgl-base/1"
int runtime_base_install(const char *template_dir,const char *base_root,const char *version,
                         RuntimeProgress progress,void *context,RuntimePrefixProgress *out);
/* 1 the marker of <base_root>/<version> names this version, 0 not ready, -1 errno (bad arguments). */
int runtime_base_ready(const char *base_root,const char *version);
/* O11 (docs/GAME_LAUNCH.md "Baza Wine przygotowana z wyprzedzeniem"): the base layer of the active runtime is prepared by a
 * background thread once the runtime and its checked template are in place (main.c right after the runtime selection - a new
 * runtime is selected only by a restart -, the start-up check and every runtime/template job that ended well), so the first game after a
 * runtime change does not wait for it. One base install at a time in this process (the only writer of <pw>/base): the
 * background job and a launch's stage 7 share one slot. runtime_base_shared = runtime_base_install inside that slot: while
 * another install holds it, the caller waits (polling every RUNTIME_BASE_WAIT_MS; its progress gets the other install's bytes,
 * and a non-zero return cancels the wait with ECANCELED, never the other install), then runs runtime_base_install itself - the
 * marker written meanwhile makes that "already" at once (no double copy); after a failed or cancelled background job it
 * resumes the files that are there (the fallback of today's path). *waited = 1 when it waited. */
#define RUNTIME_BASE_WAIT_MS 50u
int runtime_base_shared(const char *template_dir,const char *base_root,const char *version,
                        RuntimeProgress progress,void *context,RuntimePrefixProgress *out,int *waited);
/* Starts the background job for the runtime package runtime_dir (NULL: APP_PATH_RUNTIME_APP, the active one). 1.4.5 review:
 * only after runtime_fetch checked the pinned template (callers: main.c and system_update.c with template_state OK), with that
 * pin's version and template.json SHA-256 (64 lowercase hex): the thread checks the data root, runtime_check QUICK OK, the
 * capability base_layers, the active version == version, the template folder, and installs only from a template.json of that
 * digest (EBADMSG otherwise); the marker then names the digest, so a later repair or replacement of the same version's template
 * makes the layer install again. 0 started, 1 a job is still running (nothing started), -1 errno (EINVAL; ECANCELED after
 * runtime_base_background_stop: no job starts after the teardown; EAGAIN no thread). It only copies its arguments. */
int runtime_base_background_start(const char *runtime_dir,const char *version,const char *template_sha256);
/* The same with the paths given (tests); template_sha256 NULL = any template.json. */
int runtime_base_background_start_paths(const char *template_dir,const char *base_root,const char *version,const char *template_sha256);
/* Cancels and joins a running background job; later starts stay possible (a runtime/template job before it may replace the
 * template the job reads). */
void runtime_base_background_wait(void);
/* Asks the background job to stop (checked after every file) without waiting. */
void runtime_base_background_cancel(void);
/* Cancels and joins the background job and closes the starts for good (teardown, system_update_stop). */
void runtime_base_background_stop(void);
enum {RUNTIME_BASE_JOB_NONE=0,RUNTIME_BASE_JOB_RUNNING=1,RUNTIME_BASE_JOB_READY=2,RUNTIME_BASE_JOB_FAILED=3,RUNTIME_BASE_JOB_CANCELLED=4,
      RUNTIME_BASE_JOB_SKIPPED=5};
typedef struct {
    int state;                      /* RUNTIME_BASE_JOB_* of the last background job */
    int error;                      /* errno of a failed one */
    int busy;                       /* the slot is held (background job or a launch) */
    uint64_t done,total;            /* bytes of the install holding the slot (or the last one) */
    char version[32];
} RuntimeBaseJob;
void runtime_base_background_status(RuntimeBaseJob *out);
/* 0 stamp read, 1 absent, -1 errno. */
int runtime_prefix_stamp(const char *prefix_dir,char version[32]);
/* Steam client for Valve's steam_api in the prefix (gbe steamclient mode): the key
 * HKCU\Software\Valve\Steam\ActiveProcess of <prefix>/user.reg is replaced by
 * SteamClientDll/SteamClientDll64 (Windows paths, printable ASCII), pid, a placeholder
 * ActiveUser and Universe "Public" - what gbe's ColdClientLoader sets, without the loader
 * process (the title runs one Wine process). client32 == NULL removes the key. Wine must
 * not run (prepare stage). 0, 1 unchanged, -1 errno (ENOENT no user.reg, EINVAL path, EFBIG). */
#define RUNTIME_STEAMCLIENT_PID 0x20u      /* Wine's first process id: the game itself (main thread 0x24) */
#define RUNTIME_STEAMCLIENT_USER 0x771F810Du /* gbe ColdClientLoader placeholder, no account data */
int runtime_prefix_steamclient(const char *prefix_dir,const char *client32,const char *client64,uint32_t pid);
/* EOS overlay for Epic games (Legendary "eos-overlay"): HKCU\Software\Epic Games\EOS "OverlayPath" in <prefix>/user.reg
 * set to overlay (a Windows path, e.g. "Z:/data/.../epic-overlay"); other values of the key are kept. overlay == NULL
 * removes the value. Wine must not run. 0, 1 unchanged/absent, -1 errno. */
int runtime_prefix_eos_overlay(const char *prefix_dir,const char *overlay);
/* Registry fragments of the runtime package for prefixes made by an older template (wineboot does not run in the
 * title): <runtime>/prefix-media.reg (RUNTIME_CAP_MEDIA, Media Foundation classes of winegstreamer) and
 * <runtime>/prefix-dotnet.reg (RUNTIME_CAP_DOTNET). A fragment is Wine's own registry text relative to HKLM, as in
 * system.reg ("[Software\\Classes\\CLSID\\{...}] <time>" sections; an optional "WINE REGISTRY Version 2" header,
 * ";" comments and "#arch=" lines before the first section are dropped; regedit files are refused).
 * runtime_prefix_registry merges fragment_path into <prefix>/system.reg: every section of the hive whose key the
 * fragment names is replaced by the fragment's section, the rest is kept in place; HKLM\System sections of a fragment are
 * left out (a fragment of only such sections is EINVAL). <prefix>/.ps5steam-reg-<stamp>
 * holds the fragment's SHA-256 afterwards, so the same fragment is applied once (a new runtime's fragment again).
 * Wine must not run. 0 merged, 1 already applied, -1 errno (ENOENT fragment or system.reg missing, EINVAL format,
 * EFBIG over the limits). */
#define RUNTIME_MEDIA_REG "prefix-media.reg"
#define RUNTIME_DOTNET_REG "prefix-dotnet.reg"
#define RUNTIME_WGI_REG "prefix-wgi.reg"   /* runtime .23 (PEERS B32, Wine 1138): WGI ArcadeStick/FlightStick classes; no capability */
#define RUNTIME_CJK_REG "prefix-cjk.reg"
#define RUNTIME_CJK_FONT "NotoSansCJKsc-Regular.otf"
#define RUNTIME_REG_FRAGMENT_LIMIT (1024u*1024u)
#define RUNTIME_REG_HIVE_LIMIT (32u*1024u*1024u)
#define RUNTIME_REG_KEYS 8192u
int runtime_prefix_registry(const char *prefix_dir,const char *fragment_path,const char *stamp);
/* Add missing CJK font values and append to existing REG_MULTI_SZ links. Uses the same atomic hive
 * write and fragment stamp as runtime_prefix_registry. Run before Wine opens the prefix. */
int runtime_prefix_cjk_registry(const char *prefix_dir, const char *fragment_path);
/* Wine's GetComputerName reads HKLM\System\CurrentControlSet\Control\ComputerName\ActiveComputerName, a volatile key
 * only wineboot creates (from the ComputerName key) - and wineboot never runs in the title. A Unity IL2CPP game builds a
 * string from GetComputerNameW's buffer without checking the result (Minion Masters: null read in GameAssembly.dll).
 * runtime_prefix_computer_name adds that key to <prefix>/system.reg as a plain key with the ComputerName key's name
 * (else "PS5"); Wine must not run. 0 added, 1 already there, -1 errno (ENOENT no system.reg, EINVAL not a hive). */
int runtime_prefix_computer_name(const char *prefix_dir);
/* Values of keys in a prefix hive (night 2026-11-16 A21/A22/A24): hive "system.reg" (HKLM) or "user.reg" (HKCU), key as the
 * hive spells it (relative, doubled backslashes: "Hardware\\\\Description\\\\System"), name a value name, data Wine's text
 * after '=' ("\"text\"" from runtime_reg_sz, "dword:0000000a"), NULL removes the value; name and data NULL: the key alone
 * (made, without values, when missing). Every other value and key stays; a value
 * already there is replaced in place (Wine sorts a key's values when it writes the hive, so nothing moves on the next start),
 * a missing one goes right after its key's header, a missing key is appended with the values. Keys, names and data: printable
 * ASCII without line breaks (names also without '"', '\\' and '='). A missing user.reg is created (a prefix Wine never ran);
 * Wine must not run. 0 written, 1 unchanged, -1 errno (ENOENT no system.reg, EINVAL bad hive or input, EFBIG). */
/* name RUNTIME_REG_DEFAULT_VALUE: the key's default value (Wine writes it as @=...; msi_package.c, item C38). A value
 * literally named "@" cannot be written through this call. */
#define RUNTIME_REG_DEFAULT_VALUE "@"
#define RUNTIME_REG_VALUES 272u   /* 64 processors x 4 values + the System key's one, with room */
#define RUNTIME_REG_KEY_LIMIT 512u     /* bytes of a key incl. NUL */
#define RUNTIME_REG_NAME_LIMIT 256u
#define RUNTIME_REG_DATA_LIMIT 1024u
typedef struct {const char *key,*name,*data;} RuntimeRegValue;
int runtime_prefix_reg_set(const char *prefix_dir,const char *hive,const RuntimeRegValue *values,unsigned count);
/* REG_SZ data for runtime_prefix_reg_set: "\"text\"" with '\\' and '"' escaped; text printable ASCII. 0, -1 EINVAL/ENAMETOOLONG. */
int runtime_reg_sz(char *out,size_t capacity,const char *text);
/* The processor as Windows describes it (HKLM\Hardware\Description\System\CentralProcessor\<n>, a volatile key only
 * wineboot writes - and wineboot never runs in the title): name ("AMD Zen 2 8-Core Processor" unless the CPU's brand string
 * says otherwise), family/model/stepping (CPUID; the PS5's Zen 2: 23/71/0), MHz (3500). PEERS A21, PC5 pc5_prefix_hardware. */
typedef struct {char name[49];unsigned family,model,stepping,mhz;} RuntimeCpu;
void runtime_cpu_describe(RuntimeCpu *cpu);
/* CentralProcessor\0..count-1 (count 1..64) with ProcessorNameString, Identifier "AMD64 Family f Model m Stepping s", ~MHz and
 * VendorIdentifier "AuthenticAMD", and Hardware\Description\System's Identifier "AT compatible", in <prefix>/system.reg
 * (runtime_prefix_reg_set). 0 written, 1 unchanged, -1 errno. */
#define RUNTIME_CPU_KEYS_MAX 64u
int runtime_prefix_processors(const char *prefix_dir,const RuntimeCpu *cpu,unsigned count);
#ifdef RUNTIME_PROSPERO_TEST
void runtime_fail_at_for_test(unsigned checkpoint,int error);
void runtime_base_delay_for_test(unsigned ms);   /* O11: the background job sleeps this long after every file */
#endif
#endif
