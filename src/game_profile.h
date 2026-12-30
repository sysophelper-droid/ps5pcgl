/* SPDX-License-Identifier: GPL-3.0-or-later
 * Persistent per-game profile (task 51/55): launch executable, arguments,
 * working directory, architecture, graphics API, controller mode and
 * pad -> keyboard/mouse mapping, favourite, last played, compatibility and
 * DRM status. Detected values are kept next to user overrides so a new
 * detection never replaces what the user chose. Versioned binary record
 * written atomically through PrivateStore as <dir>/steam-<appid>.bin. */
#ifndef PS5PCGL_GAME_PROFILE_H
#define PS5PCGL_GAME_PROFILE_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "pe_image.h"
#include "private_store.h"
#include "prospero_env.h"
#include "steamstub.h"

/* Newest record version read and written. Version 2 = version 1 + the DirectDraw
 * choice in the former padding byte; version 3 = version 2 + the runtime options
 * block (display, CPU, scheduling, [debug] env) after the detection. A record is
 * written with the lowest version that holds it (1 while DirectDraw and the
 * runtime options are default, 2 with only the DirectDraw choice), so older builds
 * keep reading (and saving) every profile that does not use the newer fields. */
/* Version 4 = version 3 + one byte after the runtime options block: Steam Cloud
 * synchronisation off (written only when the player turned it off). */
/* Version 5 = version 4 + one byte: the Steam emulation mode (written only when the player chose one). */
/* Version 6 = version 5 + one byte: the Wine diagnostic log level (written only when it is on). */
/* Version 7 = version 6 + two bytes (trigger dead zone, rumble strength); the stick dead zone byte of version 1 changes
 * meaning: 0 = the runtime's own behaviour (versions 1-6 stored the never-applied 20 as default, read back as 0). Written
 * only when one of the three differs from its default. */
/* Version 8 = version 7 + one byte: the game language override ("Język gry", settings index of steamworks_language_choice,
 * 0 = the default of Ustawienia → Język gier). Written only when the player chose a language for this game. */
/* Version 9 = version 8 + five bytes (runtime 0.2.0-ps5steam.5, docs/RUNTIME_05.md section 0): trigger_rumble, trigger_resistance
 * (0..100), light_bar (GAME_LIGHT_*), input_switch (0/1), switch_preset (GAME_SWITCH_PRESET_*); the show_fps byte of version 3
 * may hold GAME_FPS_EXTENDED (2). Written only when one of them differs from its default. */
/* Version 10 = version 9 + one string (u16 length, bytes): wine_channels, the player's own WINEDEBUG channel list ("Własne
 * kanały Wine", 2026-10-30; prospero_winedebug_check). Written only when the list is set; versions 1-9 read as "". The
 * input_switch byte of version 9 is kept but no longer read by a launch (the in-game switch is always on, game_launch). */
/* Version 11 = version 10 + the mouse bindings of runtime 0.2.0-ps5steam.6 (GAME_BIND_MOUSE_X1..GAME_BIND_MOUSE_WHEEL_RIGHT,
 * capability mouse_wheel, docs/RUNTIME_06.md section 0) in the binding words; the wine_channels string is always present
 * (may be ""). Written only when a binding uses one of them: an older build reads such a record as newer (ENOTSUP) and
 * keeps it instead of refusing it as corrupt; versions 1-10 with such a binding are corrupt. */
/* Compatibility notes (2026-11-02, docs/I18N.md): the record keeps a note CODE, never a sentence. The note strings of the
 * layout (compat_note, detected.note) hold the token "#n<code>.<variant>.<arch>" (GAME_NOTE_*); the version does not
 * change, so older builds keep reading every record (they would only show the token as the failure detail). A note
 * string without a token (written by older builds: a Polish sentence) is recognised on read and replaced by its code;
 * other text is kept as it is (GAME_NOTE_NONE). In memory the strings hold the built-in Polish text of the code
 * (deprecated: the UI resolves game_note_* in the active language). */
/* Version 12 = version 11 + six bytes (runtime 0.2.0-ps5steam.19, docs/RUNTIME_INTEGRATION_19.md): players (0/1 = one, 2..4),
 * audio (GAME_AUDIO_*), refresh (GAME_REFRESH_*), overlay (GAME_OVERLAY_*), guard (GAME_GUARD_*), no_frame (GAME_NO_FRAME_*);
 * input_mode may be GAME_INPUT_PLAYSTATION. Written only when one of them differs from its default; versions 1-11 read as the
 * defaults, and a version 1-11 record with input_mode 4 is corrupt. */
/* Version 13 = version 12 + one byte (runtime 0.2.0-ps5steam.23, night 2026-11-16/17): children ("Procesy pomocnicze", 0/1, C39);
 * graphics may be GAME_GRAPHICS_WINED3D or GAME_GRAPHICS_2D (B27). Written only when one of them is used; versions 1-12 read
 * children as 0, and a version 1-12 record with graphics 5 or 6 is corrupt. */
/* Version 14 = version 13 + one byte (runtime 0.2.0-ps5steam.23, C37): dxvk (GAME_DXVK_*, "DXVK" of the runtime options; runtime
 * capability dxvk3). Written only when set; versions 1-13 read it as GAME_DXVK_DEFAULT. */
/* Version 15 = version 14 + one byte (1.2.8, docs/D3DX_NATIVE.md): d3dx (GAME_D3DX_*, "Natywny D3DX" of the runtime options).
 * Written only when set; versions 1-14 read it as GAME_D3DX_AUTO. */
#define GAME_PROFILE_VERSION 15u
/* Runtime 0.2.0-ps5pcgl.37 (docs/PERF_OVERLAY.md): fps_limit (GAME_FPS_LIMIT_*, "Limit klatek" of the runtime options; GLOBAL = the
 * default of Ustawienia) is not in the record - the previous app refuses a newer version - but in the sidecar "<stem>.x.bin"
 * beside it (game_profile_load/save/remove), read only with the record it was written with; GLOBAL without one. An encoded record
 * (game_profile_encode, presets) does not carry it. The sidecar also holds cloud_on (1.4.3: the game's "Włączona" over a global
 * "Zapisy w chmurze: Wyłączone"; the previous app reads such a game as cloud on, its old default). 1.4.4's refresh
 * GAME_REFRESH_OFF lives in its own file "<stem>.y.bin" (the sidecar stays version 4, byte for byte what 1.4.3 reads). 1.4.5's
 * sud and cpu_cores live in "<stem>.d.bin" the same way (game_profile.c), which 1.4.4 and older never open.
 * 1.4.6 keeps pad_switch in "<stem>.h.bin" so a rollback to 1.4.5 leaves live controller changes off. */
#define GAME_LANGUAGE_CHOICES 31u   /* == STEAMWORKS_LANGUAGE_CHOICES (asserted in game_launch.c) */
/* <stem>.l.bin stores the row, append only. Map to the stable game language indices for labels and LC_ALL.
 * Follow, English, Polish, German, French, Spanish, Italian, Russian, Japanese, Simplified/Traditional Chinese, Korean. */
#define GAME_WINDOWS_LANGUAGES 12u
static inline unsigned game_windows_language_index(unsigned row){
 static const uint8_t indices[GAME_WINDOWS_LANGUAGES]={0,2,1,3,4,5,7,10,23,25,26,24};
 return row<GAME_WINDOWS_LANGUAGES?indices[row]:0;
}
#define GAME_PROFILE_RECORD_MAX 4096u
#define GAME_PROFILE_PATH PE_PATH_MAX
#define GAME_PROFILE_ARGUMENTS 512
#define GAME_PROFILE_NOTE 96
#define GAME_PROFILE_BUTTONS 17
#define GAME_PROFILE_STICK_KEYS 8

/* Order and scePadRead masks match prospero-win [input] keys (research section 4.3). */
enum {GAME_BUTTON_CROSS,GAME_BUTTON_CIRCLE,GAME_BUTTON_SQUARE,GAME_BUTTON_TRIANGLE,GAME_BUTTON_L1,GAME_BUTTON_R1,
      GAME_BUTTON_L2,GAME_BUTTON_R2,GAME_BUTTON_L3,GAME_BUTTON_R3,GAME_BUTTON_UP,GAME_BUTTON_DOWN,GAME_BUTTON_LEFT,
      GAME_BUTTON_RIGHT,GAME_BUTTON_OPTIONS,GAME_BUTTON_CREATE,GAME_BUTTON_TOUCHPAD};
enum {GAME_STICK_LEFT_UP,GAME_STICK_LEFT_DOWN,GAME_STICK_LEFT_LEFT,GAME_STICK_LEFT_RIGHT,
      GAME_STICK_RIGHT_UP,GAME_STICK_RIGHT_DOWN,GAME_STICK_RIGHT_LEFT,GAME_STICK_RIGHT_RIGHT};
/* PLAYSTATION (record version 12, runtime capability pad_playstation): the DualSense mode with a wired DualShock 4. */
enum {GAME_INPUT_XINPUT=0,GAME_INPUT_DUALSENSE=1,GAME_INPUT_KEYBOARD_MOUSE=2,GAME_INPUT_MIXED=3,GAME_INPUT_PLAYSTATION=4};
/* Runtime .19 game settings (record version 12): "Wyjście dźwięku" (audio_surround), "Wyjście 120 Hz" (refresh_120),
 * "Nakładka w grze" (overlay: AUTO = on for Direct3D 8-11 through DXVK, where the title can draw it), "Ochrona pamięci" and
 * "Zamknij po braku klatek" (memory_guard), "Gracze" (players4: GAME_PLAYERS_MAX controllers). */
enum {GAME_AUDIO_STEREO=0,GAME_AUDIO_51=1,GAME_AUDIO_71=2};
/* "Wyjście 120 Hz" (1.4.4, docs/GAME_PROFILES.md): DEFAULT follows Ustawienia -> Domyślne ustawienia gier -> "Wyjście 120 Hz" (off by
 * default, so every profile written before 1.4.4 keeps its 60 Hz), 120 and OFF are the game's own choice. The record holds 0/1 only
 * (an older app refuses other values; 2 in a record is corrupt): OFF is written as 0 plus the file "<stem>.y.bin" beside it, which
 * 1.4.3 and older never open (game_profile.c). */
enum {GAME_REFRESH_DEFAULT=0,GAME_REFRESH_120=1,GAME_REFRESH_OFF=2};
/* 1 when a game with this GAME_REFRESH_* outputs 120 Hz, given Ustawienia's default (global_120 non-zero = on). */
static inline int game_refresh_effective_120(unsigned refresh,int global_120){return refresh==GAME_REFRESH_120||(refresh==GAME_REFRESH_DEFAULT&&global_120);}
enum {GAME_OVERLAY_AUTO=0,GAME_OVERLAY_ON=1,GAME_OVERLAY_OFF=2};
/* The editor and launch must agree whether the in-game menu can offer controller choices. */
static inline int game_overlay_enabled(unsigned setting,int dxvk,int hud,
                                       const char (*env)[PROSPERO_ENV_ENTRY],unsigned count)
{
    return (setting==GAME_OVERLAY_ON||(setting==GAME_OVERLAY_AUTO&&(dxvk||hud)))&&prospero_env_allows_menu(env,count);
}
enum {GAME_GUARD_ON=0,GAME_GUARD_OFF=1};
enum {GAME_NO_FRAME_DEFAULT=0,GAME_NO_FRAME_60=1,GAME_NO_FRAME_600=2,GAME_NO_FRAME_OFF=3};
#define GAME_PLAYERS_MAX 4u
#define GAME_NO_FRAME_SECONDS_DEFAULT 180u
/* Seconds of a GAME_NO_FRAME_* choice for [guard] no_frame_s (0 = off). */
static inline unsigned game_no_frame_seconds(unsigned c){return c==GAME_NO_FRAME_60?60u:c==GAME_NO_FRAME_600?600u:c==GAME_NO_FRAME_OFF?0u:GAME_NO_FRAME_SECONDS_DEFAULT;}
/* WINED3D, 2D (record version 13, PEERS B27; player's choice or a recipe, never detected): "WineD3D na Vulkanie" = Wine's own
 * Direct3D 8-11 drawing with Vulkan (WINE_D3D_CONFIG=renderer=vulkan), "Tylko 2D" = GDI with wined3d's DirectDraw in 2D only
 * (renderer=no3d); both need the runtime's wine_d3d_config (without it: wined3d on OpenGL, plain GDI). */
enum {GAME_GRAPHICS_AUTO=PE_GRAPHICS_AUTO,GAME_GRAPHICS_DXVK=PE_GRAPHICS_DXVK,GAME_GRAPHICS_OPENGL=PE_GRAPHICS_OPENGL,
      GAME_GRAPHICS_GDI=PE_GRAPHICS_GDI,GAME_GRAPHICS_D3D12=PE_GRAPHICS_D3D12,GAME_GRAPHICS_WINED3D=5,GAME_GRAPHICS_2D=6};
#define GAME_GRAPHICS_CHOICES 7u   /* GAME_GRAPHICS_AUTO..GAME_GRAPHICS_2D */
/* "Procesy pomocnicze" (record version 13, C39, runtime capability child_processes): ON = [debug] env PW_CHILDREN=1. */
enum {GAME_CHILDREN_OFF=0,GAME_CHILDREN_ON=1};
/* "DXVK" (record version 14, C37, runtime capability dxvk3): DEFAULT = the runtime's DXVK 2.6.2 of the prefix template,
 * 3 = DXVK 3.1.1 (test) copied into the game's prefix by dxvk_select.c; the value equals DXVK_SELECT_3. */
enum {GAME_DXVK_DEFAULT=0,GAME_DXVK_3=3};
/* "Natywny D3DX" (record version 15, docs/D3DX_NATIVE.md): AUTO = for the games of the fixes table's D3DX rows, ON = also for
 * this game (its D3DX imports), OFF = never (also against the table). */
enum {GAME_D3DX_AUTO=0,GAME_D3DX_ON=1,GAME_D3DX_OFF=2};
/* "Limit klatek" (sidecar <stem>.x.bin, runtime capability hud: [display] fps_limit): GLOBAL = Ustawienia's default, OFF, 30, 40
 * (offered only with 120 Hz output: every third vblank at 119.88 Hz), 60. game_fps_limit_value: frames a second, 0 none. */
enum {GAME_FPS_LIMIT_GLOBAL=0,GAME_FPS_LIMIT_OFF=1,GAME_FPS_LIMIT_30=2,GAME_FPS_LIMIT_40=3,GAME_FPS_LIMIT_60=4,GAME_FPS_LIMIT_COUNT};
static inline unsigned game_fps_limit_value(unsigned limit){return limit==GAME_FPS_LIMIT_30?30u:limit==GAME_FPS_LIMIT_40?40u:limit==GAME_FPS_LIMIT_60?60u:0u;}
/* "Denuvo: bezpośrednie wywołania" (1.4.5, file <stem>.d.bin, docs/DENUVO.md): ON = [debug] env PW_SUD=1 - runtime .39's Wine 1290 turns
 * kstuff-ng's Syscall User Dispatch on for the game when the kernel has it (else the game runs as before; Wine logs why), and a
 * game detected as Denuvo (PE_HINT_DENUVO) is no longer refused at launch. Steam Online has its own check before launch (docs/RUNTIME_46.md). */
enum {GAME_SUD_OFF=0,GAME_SUD_ON=1};
/* "Rdzenie CPU" (1.4.5, same file): AUTO = every processor of the title, 4/6/8 = [debug] env PW_CPU_CORES=N (Wine 1292: the processor
 * count and affinity masks the game sees, never above what the title has). game_cpu_cores_value: N, 0 for AUTO. */
enum {GAME_CPU_CORES_AUTO=0,GAME_CPU_CORES_4=1,GAME_CPU_CORES_6=2,GAME_CPU_CORES_8=3,GAME_CPU_CORES_COUNT};
static inline unsigned game_cpu_cores_value(unsigned c){return c==GAME_CPU_CORES_4?4u:c==GAME_CPU_CORES_6?6u:c==GAME_CPU_CORES_8?8u:0u;}
/* 1 for a runtime whose Wine handles PW_SUD (Wine 1290): "0.2.0-ps5pcgl.N" with N >= 39 (1-6 digits, nothing after). The capability
 * word is full, so the version decides; any other name (ps5steam.N, unknown, NULL) is 0 - a Denuvo game stays refused there. */
#define GAME_SUD_RUNTIME_MIN 39u
static inline int game_runtime_at_least(const char *version,unsigned minimum){
 static const char prefix[]="0.2.0-ps5pcgl.";unsigned long n=0;size_t i=0,k=sizeof(prefix)-1;
 if(!version||strncmp(version,prefix,k))return 0;
 for(;version[k+i]>='0'&&version[k+i]<='9';++i){if(i>=6)return 0;n=n*10u+(unsigned)(version[k+i]-'0');}
 return i>0&&!version[k+i]&&n>=minimum;
}
static inline int game_runtime_has_sud(const char *version){return game_runtime_at_least(version,GAME_SUD_RUNTIME_MIN);}
/* DirectDraw (ddraw.dll): GAME = whatever the game ships or Wine's default load order,
 * WINE = Wine's builtin forced (prospero-win dll_overrides "ddraw=b"). Player's choice only. */
enum {GAME_DDRAW_GAME=0,GAME_DDRAW_WINE=1};
/* "Emulacja Steam" (gbe_fork): AUTO = steamclient when the game verifies steam_api.dll's signature
 * (PE_IMPORT_SIGNATURE_CHECK), else the steam_api library; API / CLIENT = the player's choice. */
enum {GAME_STEAM_AUTO=0,GAME_STEAM_API=1,GAME_STEAM_CLIENT=2};
/* "Log diagnostyczny Wine" (Opcje runtime): OFF = the title's WINEDEBUG (err+all,+loaddll,+process); BASIC / VERBOSE =
 * [debug] winedebug = game_wine_debug_channels() for runtimes with RUNTIME_CAP_WINE_DEBUG. */
enum {GAME_WINE_DEBUG_OFF=0,GAME_WINE_DEBUG_BASIC=1,GAME_WINE_DEBUG_VERBOSE=2};
/* "Własne kanały Wine" (record version 10): a WINEDEBUG channel list in place of the level's ([a-z0-9_+-,]{1,95}, e.g.
 * "+reg,+seh"); "" = none. Set, it wins over wine_debug. */
#define GAME_WINE_CHANNELS (PROSPERO_WINEDEBUG_MAX+1)
/* Runtime options (record version 3, prospero-win [display]/[runtime]/[debug] of the pinned runtime). */
enum {GAME_SCALING_FIT=0,GAME_SCALING_INTEGER=1,GAME_SCALING_STRETCH=2};
enum {GAME_VIEW_WINDOW=0,GAME_VIEW_DESKTOP=1};
enum {GAME_CPU_AUTO=0,GAME_CPU_NATIVE=1,GAME_CPU_TRANSLATOR=2};   /* [runtime] cpu: 32-bit games only */
#define GAME_PROFILE_ENV PROSPERO_ENV_MAX
#define GAME_PROFILE_ENV_ENTRY PROSPERO_ENV_ENTRY
enum {GAME_PRESET_CUSTOM=0,GAME_PRESET_XINPUT=1,GAME_PRESET_WASD_MOUSE=2,GAME_PRESET_ARROWS=3};
enum {GAME_MOUSE_NONE=0,GAME_MOUSE_LEFT_STICK=1,GAME_MOUSE_RIGHT_STICK=2};
enum {GAME_COMPAT_UNKNOWN=0,GAME_COMPAT_WORKS=1,GAME_COMPAT_ISSUES=2,GAME_COMPAT_UNSUPPORTED=3};
enum {GAME_REASON_NONE=0,GAME_REASON_NO_EXECUTABLE=1,GAME_REASON_ARCHITECTURE=2,GAME_REASON_LAUNCHER=3,
      GAME_REASON_ANTICHEAT=4,GAME_REASON_STEAMSTUB=5,GAME_REASON_USER=6};
/* Compatibility note codes (texts mod.game.note.*): variant = STEAMSTUB_* and arch = 32/64 (0 unknown) for the SteamStub notes. */
enum {GAME_NOTE_NONE=0,GAME_NOTE_NO_EXECUTABLE=1,GAME_NOTE_DLL=2,GAME_NOTE_ARCHITECTURE=3,GAME_NOTE_ANTICHEAT=4,GAME_NOTE_LAUNCHER=5,
      GAME_NOTE_STEAMSTUB_UNKNOWN=6,GAME_NOTE_STEAMSTUB=7,GAME_NOTE_STEAMSTUB_TLS=8,GAME_NOTE_DOTNET=9,GAME_NOTE_SESSION_CRASH=10,
      GAME_NOTE_SESSION_NO_FRAME=11,GAME_NOTE_SESSION_START_FAILED=12,GAME_NOTE_SESSION_CLOSE_TIMEOUT=13,GAME_NOTE_DENUVO=14,GAME_NOTE_COUNT};
typedef struct {uint8_t code,variant,arch;} GameNote;
enum {GAME_DRM_UNKNOWN=0,GAME_DRM_NONE=1,GAME_DRM_STEAMWORKS=2,GAME_DRM_STEAMSTUB=3,GAME_DRM_STEAMSTUB_UNWRAPPED=4,GAME_DRM_UNSUPPORTED=5};
/* User overrides: these fields keep the user's value across detections. */
enum {GAME_OVERRIDE_EXECUTABLE=1u,GAME_OVERRIDE_ARGUMENTS=2u,GAME_OVERRIDE_WORKING_DIR=4u,GAME_OVERRIDE_GRAPHICS=8u,
      GAME_OVERRIDE_INPUT=16u,GAME_OVERRIDE_COMPAT=32u,GAME_OVERRIDE_ALL=63u};
/* Bindings: 0 none, 1..254 Windows virtual-key code, mouse buttons above. */
#define GAME_BIND_NONE 0u
#define GAME_BIND_MOUSE_LEFT 0x100u
#define GAME_BIND_MOUSE_RIGHT 0x101u
#define GAME_BIND_MOUSE_MIDDLE 0x102u
/* Runtime 0.2.0-ps5steam.6 (capability mouse_wheel, record version 11): the side buttons (X1 back, X2 forward) and one wheel
 * notch per press (prospero-win 0021: mouse_x1, mouse_x2, mouse_wheel_up/_down/_left/_right; a .5 parser refuses them). */
#define GAME_BIND_MOUSE_X1 0x103u
#define GAME_BIND_MOUSE_X2 0x104u
#define GAME_BIND_MOUSE_WHEEL_UP 0x105u
#define GAME_BIND_MOUSE_WHEEL_DOWN 0x106u
#define GAME_BIND_MOUSE_WHEEL_LEFT 0x107u
#define GAME_BIND_MOUSE_WHEEL_RIGHT 0x108u
#define GAME_BINDING_TOKEN 24u          /* longest token "mouse_wheel_right" + NUL, rounded */
/* 1 for a binding that needs the runtime's mouse_wheel capability. Inline: the UI bridge needs no profile store. */
static inline int game_binding_mouse_wheel(uint32_t b){return b>=GAME_BIND_MOUSE_X1&&b<=GAME_BIND_MOUSE_WHEEL_RIGHT;}
#define GAME_MOUSE_SPEED_DEFAULT 1200u  /* px/s, prospero-win range 1..20000 */
#define GAME_DEADZONE_DEFAULT 0u        /* percent of stick travel: 0 = the runtime's own (no [input] stick_deadzone) */
#define GAME_DEADZONE_MAX 50u           /* stick_deadzone / trigger_deadzone range of the runtime (Playden contract) */
#define GAME_RUMBLE_DEFAULT 100u        /* rumble strength percent 0..100: 100 = the game's own (no [input] rumble) */
/* "Nakładka wydajności" (show_fps byte): OFF, FPS = the runtime's counter (show_fps = true), EXTENDED = DXVK's HUD
 * (show_fps = false + [debug] env DXVK_HUD=GAME_FPS_EXTENDED_HUD; Direct3D 8-11 through DXVK only, other APIs get the counter). */
enum {GAME_FPS_OFF=0,GAME_FPS_ON=1,GAME_FPS_EXTENDED=2};
#define GAME_FPS_EXTENDED_HUD "DXVK_HUD=fps,frametimes,memory,gpuload"
/* Light bar in the Xbox pad / keyboard modes ([input] light_bar = RRGGBB, capability ds_extras): CONSOLE = no line. */
enum {GAME_LIGHT_CONSOLE=0,GAME_LIGHT_BLUE,GAME_LIGHT_RED,GAME_LIGHT_GREEN,GAME_LIGHT_ORANGE,GAME_LIGHT_PINK,GAME_LIGHT_CYAN,GAME_LIGHT_OFF,
      GAME_LIGHT_COUNT};
/* 1.4.5: no colour of the game's cover (GameLaunchOps.cover_light, ui_bridge_cover_light; == LIGHTBAR_NONE of pad_lightbar.h).
 * CONSOLE with Ustawienia's "Podświetlenie pada" on gives the game the cover's colour (docs/GAME_PAD.md). */
#define GAME_COVER_LIGHT_NONE 0xffffffffu
/* Keyboard preset of the in-game switch ([input] switch_preset, capability input_switch): PROFILE = no line (the profile's
 * own preset; a keyboard preset the pad mode leaves out is written here instead), ARROWS / WASD = that runtime preset. */
enum {GAME_SWITCH_PRESET_PROFILE=0,GAME_SWITCH_PRESET_ARROWS=1,GAME_SWITCH_PRESET_WASD=2};
#define GAME_TRIGGER_EFFECT_MAX 100u    /* trigger_rumble / trigger_resistance percent */

typedef struct {
    char executable[GAME_PROFILE_PATH],arguments[GAME_PROFILE_ARGUMENTS],working_dir[GAME_PROFILE_PATH];
    uint8_t arch,graphics,drm,compat,reason,steamstub_variant,confidence,role;
    uint32_t import_flags,steamstub_app_id;
    char note[GAME_PROFILE_NOTE];        /* deprecated: built-in Polish text of note_code ("" = none; free text from old records) */
    GameNote note_code;                  /* GAME_NOTE_* of the note (stored as a token in the note string) */
} GameProfileDetected;
/* All zero = defaults (desktop 1920x1080 by the generator, fit, game window, no FPS counter,
 * runtime's CPU choice, no scheduling/shared input/fast clock, no extra variables). */
typedef struct {
    uint16_t desktop_width,desktop_height; /* 0x0 = default; else 320..3840 x 200..2160 */
    uint8_t scaling,view,show_fps,cpu;     /* GAME_SCALING_*, GAME_VIEW_*, GAME_FPS_* (2 only in record version 9), GAME_CPU_* */
    uint8_t thread_scheduling,shared_input,fast_clock; /* 0/1 */
    uint8_t env_count;                     /* used entries of env (packed from 0) */
    char env[GAME_PROFILE_ENV][GAME_PROFILE_ENV_ENTRY]; /* "NAME=VALUE" ([debug] env), "" unused */
} GameRuntimeOptions;
typedef struct GameProfileTag {
    uint32_t appid,overrides;
    char executable[GAME_PROFILE_PATH];  /* install-relative, '/' separators */
    char arguments[GAME_PROFILE_ARGUMENTS];
    char working_dir[GAME_PROFILE_PATH]; /* install-relative, "" = install root */
    char unwrapped[GAME_PROFILE_PATH];   /* install-relative SteamStub-free copy, "" = none */
    uint8_t arch,graphics,input_mode,preset,mouse_stick,deadzone,favorite,compat,reason,drm,detected_valid;
    uint8_t ddraw;                       /* GAME_DDRAW_* (record version 2) */
    uint16_t mouse_speed;
    uint16_t buttons[GAME_PROFILE_BUTTONS],stick_keys[GAME_PROFILE_STICK_KEYS];
    uint64_t last_played;                /* UTC seconds, 0 = never played */
    char compat_note[GAME_PROFILE_NOTE];
    GameProfileDetected detected;
    GameRuntimeOptions runtime;          /* record version 3 */
    uint8_t cloud_off;                   /* record version 4: 1 = "Synchronizacja Steam Cloud: Wyłączona" (no
                                            download before the launch, no upload after the session) */
    uint8_t steam_mode;                  /* record version 5: GAME_STEAM_* ("Emulacja Steam") */
    uint8_t wine_debug;                  /* record version 6: GAME_WINE_DEBUG_* ("Log diagnostyczny Wine") */
    uint8_t trigger_deadzone;            /* record version 7: L2/R2 dead zone percent 0..GAME_DEADZONE_MAX (0 = runtime's) */
    uint8_t rumble;                      /* record version 7: rumble strength percent 0..100 (GAME_RUMBLE_DEFAULT) */
    uint8_t language;                    /* record version 8: "Język gry" settings index (steamworks_language_choice),
                                            0 = "Domyślny" (Ustawienia → Język gier); the game's languages decide the
                                            effective one (steamworks_language_effective) */
    uint8_t trigger_rumble;              /* record version 9: L2/R2 vibrate with the rumble, percent 0..100 (0 = off) */
    uint8_t trigger_resistance;          /* record version 9: steady L2/R2 resistance, percent 0..100 (0 = off) */
    uint8_t light_bar;                   /* record version 9: GAME_LIGHT_* */
    uint8_t input_switch;                /* record version 9: the former "Przełączanie w grze" (kept, ignored since 2026-10-30:
                                            Create + Triangle switches the control mode in every game) */
    uint8_t switch_preset;               /* record version 9: GAME_SWITCH_PRESET_* */
    char wine_channels[GAME_WINE_CHANNELS]; /* record version 10: "Własne kanały Wine", "" = none (GAME_WINE_CHANNELS) */
    GameNote compat_code;                /* GAME_NOTE_* of compat_note (compat_note: deprecated built-in Polish text) */
    /* record version 12 (runtime .19) */
    uint8_t players;                     /* "Gracze": 0/1 = one controller, 2..GAME_PLAYERS_MAX */
    uint8_t audio;                       /* "Wyjście dźwięku": GAME_AUDIO_* */
    uint8_t refresh;                     /* "Wyjście 120 Hz": GAME_REFRESH_* (OFF: record 0 + "<stem>.y.bin", 1.4.4) */
    uint8_t overlay;                     /* "Nakładka w grze": GAME_OVERLAY_* */
    uint8_t guard;                       /* "Ochrona pamięci": GAME_GUARD_* */
    uint8_t no_frame;                    /* "Zamknij po braku klatek": GAME_NO_FRAME_* */
    uint8_t children;                    /* record version 13: "Procesy pomocnicze", GAME_CHILDREN_* */
    uint8_t dxvk;                        /* record version 14: "DXVK", GAME_DXVK_* */
    uint8_t d3dx;                        /* record version 15: "Natywny D3DX", GAME_D3DX_* */
    uint8_t fps_limit;                   /* sidecar <stem>.x.bin (not in the record): "Limit klatek", GAME_FPS_LIMIT_* */
    uint8_t cloud_on;                    /* sidecar (1.4.3 UX): 1 = "Synchronizacja z chmurą: Włączona" chosen for this game (never with
                                            cloud_off); 0 with cloud_off 0 = "Domyślnie" (Ustawienia's "Zapisy w chmurze") */
    uint8_t executable_picked;           /* editor choice, kept for helper executables in <stem>.exe.bin */
    uint8_t sud;                         /* file <stem>.d.bin (1.4.5, not in the record): "Denuvo: bezpośrednie wywołania", GAME_SUD_* */
    uint8_t cpu_cores;                   /* file <stem>.d.bin (1.4.5): "Rdzenie CPU", GAME_CPU_CORES_* */
    uint8_t pad_switch;                  /* file <stem>.h.bin (1.4.6): live controller changes, 0 off (default), 1 on */
    uint8_t windows_language;            /* <stem>.l.bin: 0 follows the game, only affects Wine LC_ALL */
} GameProfile;
/* Cloud saves of a game (1.4.3 UX, docs/GAME_PROFILES.md): GAME_CLOUD_DEFAULT follows Ustawienia -> Domyślne ustawienia gier ->
 * "Zapisy w chmurze", OFF / ON are the game's own choice (record cloud_off / sidecar cloud_on). */
enum {GAME_CLOUD_DEFAULT=0,GAME_CLOUD_OFF=1,GAME_CLOUD_ON=2};
static inline unsigned game_profile_cloud_mode(const GameProfile *p){return p->cloud_off?GAME_CLOUD_OFF:p->cloud_on?GAME_CLOUD_ON:GAME_CLOUD_DEFAULT;}

/* Bindings (buttons and stick keys) that need the runtime's mouse_wheel capability (record version 11). */
static inline unsigned game_profile_mouse_wheel_bindings(const GameProfile *p){
 unsigned n=0;if(!p)return 0;
 for(int i=0;i<GAME_PROFILE_BUTTONS;++i)n+=(unsigned)game_binding_mouse_wheel(p->buttons[i]);
 for(int i=0;i<GAME_PROFILE_STICK_KEYS;++i)n+=(unsigned)game_binding_mouse_wheel(p->stick_keys[i]);
 return n;
}
/* Defaults: XInput preset, graphics auto, runtime's dead zones, full rumble, mouse 1200 px/s, compatibility unknown. */
void game_profile_init(GameProfile *profile,uint32_t appid);
/* Applies a preset's mode and mapping (does not change overrides). 0 or -1 (EINVAL). */
int game_profile_apply_preset(GameProfile *profile,int preset);
/* Range, enum, binding, path and string checks. 0 valid, -1 errno EINVAL. */
int game_profile_validate(const GameProfile *profile);

typedef struct {
    const PeImage *image;         /* chosen executable analysed, NULL if not available */
    const PeLaunchChoice *launch; /* NULL = no executable found */
    const SteamStubInfo *stub;    /* NULL = not inspected */
    const char *unwrapped;        /* install-relative unwrapped copy, NULL/"" = none */
    uint8_t steam_api_present;    /* steam_api(64).dll present in the install */
} GameDetection;
/* Stores the detection and refreshes every field the user did not override
 * (controls without GAME_OVERRIDE_INPUT: game_profile_default_preset).
 * Never reports "works": detected compatibility is unknown or unsupported. 0 or -1. */
int game_profile_apply_detection(GameProfile *profile,const GameDetection *detection);
/* Default control preset for detected imports (docs/GAME_PROFILES.md): GAME_PRESET_ARROWS
 * (keyboard) for an old game without XInput (DirectDraw/Direct3D 8, or DirectInput and no
 * graphics import at all), otherwise GAME_PRESET_XINPUT. */
int game_profile_preset_for_imports(uint32_t import_flags);
/* The preset above for the stored detection; XInput without one. */
int game_profile_default_preset(const GameProfile *profile);
/* 1 when the controls are the default pad (no player choice, XInput preset): such a profile follows
 * the game and the runtime. The keyboard default of old games (GAME_PRESET_ARROWS) is not affected. */
static inline int game_profile_input_default(const GameProfile *p){
 return p&&!(p->overrides&GAME_OVERRIDE_INPUT)&&p->input_mode==GAME_INPUT_XINPUT&&p->preset==GAME_PRESET_XINPUT;
}
/* Signals of a game that really reads a DualSense itself (docs/GAME_PAD.md "Domyślny pad"): SDL with the HIDAPI PS5
 * driver, Sony's libScePad, Unity Input System / Rewired with their DualSense support (content markers, pe_image.h).
 * The bare presence of SDL2.dll, Unity.InputSystem.dll or Rewired_Core.dll is not enough: an old SDL2 reads the
 * DualSense as a generic joystick (Trine 2, console 2026-10-27: right stick = L2 axis). In mode = dualsense XInput sees
 * no controller, so only such games get the DualSense by default; every other game keeps the Xbox pad. */
#define GAME_DUALSENSE_SIGNALS (PE_HINT_SDL_PS5|PE_IMPORT_SCE_PAD|PE_HINT_UNITY_DUALSENSE|PE_HINT_REWIRED_DUALSENSE)
/* Known games by the executable's file name (any provider: God of War from Epic is epic-N, not Steam's 1593500), compared
 * without case: 1 a Sony PC port reading the DualSense natively, -1 must keep the Xbox pad (Dying Light, #15: played with it on
 * the console, its files signal the DualSense), 0 unknown. Only names seen in these games' installs. */
static inline int game_pad_known_executable(const char *path){
 static const char *const dualsense[]={"GoW.exe","Spider-Man.exe","tlou-i.exe","RiftApart.exe","GhostOfTsushima.exe","HorizonForbiddenWest.exe"};
 static const char *const xbox[]={"DyingLightGame.exe"};const unsigned ds=sizeof(dualsense)/sizeof(dualsense[0]);
 if(!path||!path[0])return 0;
 const char *leaf=path;for(const char *c=path;*c;++c)if(*c=='/'||*c=='\\')leaf=c+1;
 for(unsigned i=0;i<ds+sizeof(xbox)/sizeof(xbox[0]);++i){
  const char *a=leaf,*b=i<ds?dualsense[i]:xbox[i-ds];
  while(*a&&*b&&(*a>='A'&&*a<='Z'?*a|0x20:*a)==(*b>='A'&&*b<='Z'?*b|0x20:*b)){++a;++b;}
  if(!*a&&!*b)return i<ds?1:-1;
 }
 return 0;
}
/* Known games (game id): 1 reads the DualSense natively, -1 must keep the Xbox pad whatever the files say, 0 unknown. */
static inline int game_pad_known(uint32_t id){
 /* Sony's PC ports (DualSense over USB on Windows): God of War, Marvel's Spider-Man Remastered, The Last of Us Part I,
  * Returnal, Ratchet & Clank: Rift Apart, Ghost of Tsushima, Horizon Forbidden West. */
 static const uint32_t dualsense[]={1593500u,1817070u,1888930u,1649240u,1895880u,2215430u,2420110u};
 /* XInput games where the DualSense mode was wrong on the console: Trine 2 (2026-10-27, right stick stuck left). */
 static const uint32_t xbox[]={35720u};
 for(unsigned i=0;i<sizeof(xbox)/sizeof(xbox[0]);++i)if(id==xbox[i])return -1;
 for(unsigned i=0;i<sizeof(dualsense)/sizeof(dualsense[0]);++i)if(id==dualsense[i])return 1;
 return 0;
}
/* Known game: the id lists first (the Xbox list wins), then the launched executable (the player's or the detected one). */
static inline int game_profile_pad_known(const GameProfile *p){
 if(!p)return 0;int known=game_pad_known(p->appid);if(known)return known;
 known=game_pad_known_executable(p->executable);
 return known||!p->detected_valid?known:game_pad_known_executable(p->detected.executable);
}
static inline int game_profile_dualsense_native(const GameProfile *p){
 if(!p)return 0;int known=game_profile_pad_known(p);
 return known?known>0:p->detected_valid&&p->detected.executable[0]&&(p->detected.import_flags&GAME_DUALSENSE_SIGNALS)!=0;
}
/* Pad signals of the profile for diagnostics (profile.stage 7, docs/GAME_PAD.md): 1 SDL with the PS5 driver, 2 libScePad,
 * 4 Unity Input System DualSense, 8 Rewired DualSense (last detection), 16 known DualSense game, 32 known Xbox-pad game. */
enum {GAME_PAD_SIGNAL_SDL=1u,GAME_PAD_SIGNAL_SCE_PAD=2u,GAME_PAD_SIGNAL_UNITY=4u,GAME_PAD_SIGNAL_REWIRED=8u,GAME_PAD_SIGNAL_KNOWN=16u,
      GAME_PAD_SIGNAL_XBOX=32u};
static inline unsigned game_profile_pad_signals(const GameProfile *p){
 if(!p)return 0;unsigned m=0;uint32_t f=p->detected_valid?p->detected.import_flags:0;int known=game_profile_pad_known(p);
 if(f&PE_HINT_SDL_PS5)m|=GAME_PAD_SIGNAL_SDL;if(f&PE_IMPORT_SCE_PAD)m|=GAME_PAD_SIGNAL_SCE_PAD;
 if(f&PE_HINT_UNITY_DUALSENSE)m|=GAME_PAD_SIGNAL_UNITY;if(f&PE_HINT_REWIRED_DUALSENSE)m|=GAME_PAD_SIGNAL_REWIRED;
 if(known>0)m|=GAME_PAD_SIGNAL_KNOWN;if(known<0)m|=GAME_PAD_SIGNAL_XBOX;
 return m;
}
/* Control mode used for this profile: a default pad becomes GAME_INPUT_DUALSENSE when the runtime declares
 * it (dualsense != 0) and the last launch check found native DualSense support in the game; otherwise the
 * stored mode (a player's choice always wins). Inline: the UI bridge needs no profile store. */
static inline int game_profile_input_mode(const GameProfile *p,int dualsense){
 return !p?GAME_INPUT_XINPUT:dualsense&&game_profile_input_default(p)&&game_profile_dualsense_native(p)?GAME_INPUT_DUALSENSE:p->input_mode;
}
/* Clears override bits and restores detected values (input: default preset). */
void game_profile_reset_overrides(GameProfile *profile,uint32_t bits);
void game_profile_mark_played(GameProfile *profile,uint64_t utc_seconds);
/* 1 when every runtime option is the default (the record needs no version 3). */
int game_profile_runtime_default(const GameRuntimeOptions *runtime);
/* Player's launch choices (profile editor). NULL = automatic: the override bit is cleared and
 * the detected value of the last launch check comes back (none yet: ""). The working directory
 * without its own override follows the executable: the Steam launch option's folder for the
 * detected executable, the executable's own folder ("") for another one. 0 or -1 (EINVAL: path
 * not normalised / not an .exe, arguments not printable UTF-8 or too long, arch not 0/32/64). */
int game_profile_set_executable(GameProfile *profile,const char *path,uint8_t arch);
int game_profile_set_arguments(GameProfile *profile,const char *arguments);
int game_profile_set_working_dir(GameProfile *profile,const char *dir);
/* [debug] env entry at slot (0..GAME_PROFILE_ENV-1): "NAME=VALUE" replaces the slot (a slot past
 * the used ones appends), NULL/"" removes it (the rest moves up). 0, or -1 with errno EINVAL and
 * *code = PROSPERO_ENV_* when the runtime would refuse it (show_fps of the profile, duplicates). */
int game_profile_set_env(GameProfile *profile,unsigned slot,const char *entry,int *code);
/* "Język gry": settings index 1..GAME_LANGUAGE_CHOICES-1, 0 = the default of the settings. 0 or -1 (EINVAL). */
int game_profile_set_language(GameProfile *profile,unsigned choice);

int game_profile_encode(const GameProfile *profile,unsigned char *out,size_t capacity,size_t *size);
/* 0 ok; -1 errno EINVAL (corrupt) or ENOTSUP (newer format version). */
int game_profile_decode(const unsigned char *data,size_t size,GameProfile *profile);

/* Creates profiles_dir (0700) when missing and opens it with profiles.lock. */
int game_profile_store_open(PrivateStore *store,const char *profiles_dir);
/* 0 loaded, 1 absent (defaults written to *profile), -1 errno (EINVAL corrupt, ENOTSUP newer). */
int game_profile_load(PrivateStore *store,uint32_t appid,GameProfile *profile);
/* Atomic replace; refuses (ENOTSUP) to overwrite a record of a newer version. */
int game_profile_save(PrivateStore *store,const GameProfile *profile);
int game_profile_remove(PrivateStore *store,uint32_t appid);
/* No directory enumeration on purpose: opendir/readdir are not exported by the
 * native libc shim. Callers iterate app ids known from the install scan. */

/* Compatibility notes (any thread unless noted). game_note_set fills a note: code + the built-in Polish text into
 * text[capacity] (the deprecated string field); code NONE clears both. game_note_key: catalogue key (I18N_KEY_COUNT for
 * none); game_note_code: key + parameters for the UI (src/i18n_code.h); game_note_builtin: the text in a built-in language
 * (I18N_LANG_PL/EN); game_note_text: the active language (UI thread only). 0, or -1 (no note: out = ""). */
struct I18nCode;
void game_note_set(GameNote *note,char *text,size_t capacity,int code,int variant,int arch);
unsigned game_note_key(int code);
int game_note_code(const GameNote *note,struct I18nCode *out);
int game_note_builtin(int lang,const GameNote *note,char *out,size_t capacity);
int game_note_text(const GameNote *note,char *out,size_t capacity);
/* prospero-win tokens and UI labels: *_key = catalogue key (any thread), the labels = active language (UI thread only). */
const char *game_button_token(int button);       /* "cross" ... "touchpad", NULL if invalid */
uint32_t game_button_mask(int button);           /* scePadRead mask, 0 if invalid */
const char *game_stick_key_token(int index);     /* "left_stick_up" ... (runtime patch keys) */
int game_binding_token(uint16_t binding,char *out,size_t capacity); /* "a", "f5", "vk:0x5b", "mouse_left", "mouse_wheel_up", "none" */
int game_binding_parse(const char *token,uint16_t *binding);       /* inverse; 0 or -1 */
unsigned game_input_mode_key(int mode);
unsigned game_compat_key(int compat);
unsigned game_drm_key(int drm);
unsigned game_light_bar_key(int choice);
const char *game_input_mode_label(int mode);     /* "Pad Xbox", "DualSense", "Klawiatura i mysz", "Mieszany" */
const char *game_graphics_token(int graphics);   /* "auto","dxvk","opengl","gdi","d3d12","wined3d","2d" */
const char *game_preset_token(int preset);       /* "custom","xinput","wasd-mouse","arrows" */
const char *game_compat_label(int compat);       /* "Nieznany","Działa","Problemy","Niewspierane" */
const char *game_drm_label(int drm);
/* Light bar colour 0xRRGGBB of a GAME_LIGHT_* choice (-1 for CONSOLE/invalid: no line) and its Polish label. */
int32_t game_light_bar_rgb(int choice);
const char *game_light_bar_label(int choice);    /* "Jak konsola", "Niebieski", ... "Wyłączony", "?" */
/* WINEDEBUG channel list of a "Log diagnostyczny Wine" level (prospero_winedebug_check holds), NULL for OFF/invalid. */
const char *game_wine_debug_channels(int level);
/* WINEDEBUG of a launch: the profile's own channels ("Własne kanały Wine") when set, else the level's; NULL = the title's. */
const char *game_profile_wine_channels(const GameProfile *profile);
/* Steam emulation used for a launch: the player's choice, else steamclient when the detected
 * executable imports steam_api and verifies a signature (import_flags of the analysed image). */
static inline int game_profile_steam_client(const GameProfile *p,uint32_t import_flags){
 if(!p||p->steam_mode==GAME_STEAM_API)return 0;if(p->steam_mode==GAME_STEAM_CLIENT)return 1;
 return (import_flags&PE_IMPORT_SIGNATURE_CHECK)&&(import_flags&(PE_IMPORT_STEAM_API|PE_IMPORT_STEAM_API64));
}
#endif
