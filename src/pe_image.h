/* SPDX-License-Identifier: GPL-3.0-or-later
 * Bounded reader for Windows PE32/PE32+ executables (task 51): headers,
 * sections, data directories, regular and delay-load imports, TLS callbacks,
 * the CLR (.NET) header, graphics API hints, executable roles and the choice
 * of the launch executable from Steam launch options. Pure C, no heap and no
 * network; every read is bounded by the file size and fixed limits. */
#ifndef PS5PCGL_PE_IMAGE_H
#define PS5PCGL_PE_IMAGE_H
#include <stddef.h>
#include <stdint.h>
#include "steam_appinfo.h"

#define PE_MAX_SECTIONS 96u          /* Windows loader limit */
#define PE_MAX_IMPORT_DLLS 512u      /* per directory (regular, delay) */
#define PE_MAX_HEADER_OFFSET 0x100000u /* e_lfanew limit */
#define PE_PATH_MAX STEAM_APPINFO_PATH

/* Source of PE bytes: a read-only file (pread) or a caller-owned buffer. */
typedef struct {int fd;const unsigned char *data;uint64_t size;} PeReader;
/* Opens a regular file read-only without following a final symlink. 0 or -1+errno. */
int pe_reader_file(PeReader *reader,const char *path);
void pe_reader_memory(PeReader *reader,const void *data,size_t size);
void pe_reader_close(PeReader *reader);
/* Exactly size bytes at offset; -1 with errno EINVAL past the end, EIO on IO error. */
int pe_reader_read(const PeReader *reader,uint64_t offset,void *out,size_t size);

enum {PE_MACHINE_I386=0x14c,PE_MACHINE_AMD64=0x8664,PE_MACHINE_ARM64=0xaa64};
enum {PE_SUBSYSTEM_GUI=2,PE_SUBSYSTEM_CONSOLE=3};
#define PE_SCN_CODE 0x20u
#define PE_SCN_EXECUTE 0x20000000u
#define PE_SCN_READ 0x40000000u
#define PE_SCN_WRITE 0x80000000u
enum {PE_DIR_EXPORT=0,PE_DIR_IMPORT=1,PE_DIR_RESOURCE=2,PE_DIR_BASERELOC=5,PE_DIR_TLS=9,PE_DIR_DELAY_IMPORT=13,PE_DIR_CLR=14};
/* Import flags (regular or delay-load imports, matched case-insensitively). */
enum {
    PE_IMPORT_D3D8=1u<<0,PE_IMPORT_D3D9=1u<<1,PE_IMPORT_D3D10=1u<<2,PE_IMPORT_D3D11=1u<<3,PE_IMPORT_D3D12=1u<<4,
    PE_IMPORT_DXGI=1u<<5,PE_IMPORT_OPENGL=1u<<6,PE_IMPORT_VULKAN=1u<<7,PE_IMPORT_DDRAW=1u<<8,
    PE_IMPORT_STEAM_API=1u<<9,PE_IMPORT_STEAM_API64=1u<<10,PE_IMPORT_MSCOREE=1u<<11,PE_IMPORT_XINPUT=1u<<12,
    PE_IMPORT_DINPUT=1u<<13,PE_IMPORT_UBISOFT=1u<<14,PE_IMPORT_EOS=1u<<15,PE_IMPORT_GOG_GALAXY=1u<<16,
    PE_IMPORT_ANTICHEAT=1u<<17,
    /* Native DualSense support signals (docs/GAME_PROFILES.md "Domyślny pad"): SDL2/SDL3 (sdl2.dll, sdl3.dll)
     * and Sony's PC pad library (libscepad*.dll), from the imports or shipped with the game. */
    PE_IMPORT_SDL=1u<<18,PE_IMPORT_SCE_PAD=1u<<19,
    /* Install hints (manifest file names, not imports): Unity's Input System (Unity.InputSystem.dll) and
     * Rewired (Rewired_Core.dll) managed assemblies, both with their own DualSense support. */
    PE_HINT_UNITY_INPUT=1u<<20,PE_HINT_REWIRED=1u<<21,
    /* Authenticode check of a module (wintrust!WinVerifyTrust[Ex], imagehlp!ImageEnumerateCertificates /
     * ImageGetCertificateData by name): with a steam_api import the game verifies Valve's signature of
     * steam_api.dll (DiRT Rally) - the Steamworks layer then keeps it and emulates steamclient instead. */
    PE_IMPORT_SIGNATURE_CHECK=1u<<22,
    /* Content markers (pe_scan_markers over shipped files, docs/GAME_PAD.md "Domyślny pad"): only these name a game
     * that really reads a DualSense itself - SDL2 >= 2.0.14 / SDL3 with the HIDAPI PS5 driver (hint name
     * "SDL_JOYSTICK_HIDAPI_PS5" in SDL2.dll/SDL3.dll or a statically linked executable; an older SDL2 reads the pad
     * as a generic DirectInput device, Trine 2), Unity's Input System with its DualSense layout
     * ("DualSenseGamepadHID") and Rewired naming the DualSense. PE_IMPORT_SDL / PE_HINT_UNITY_INPUT / PE_HINT_REWIRED
     * alone only say the library is there. */
    PE_HINT_SDL_PS5=1u<<23,PE_HINT_UNITY_DUALSENSE=1u<<24,PE_HINT_REWIRED_DUALSENSE=1u<<25,
    /* Direct3D 12 loaded without an import: the D3D12 Agility SDK shipped (D3D12Core.dll) or "d3d12.dll" named in the
     * executable (LoadLibrary). A soft signal: with VKD3D the game gets the Direct3D 12 path, without it DXVK. */
    PE_HINT_D3D12=1u<<26,
    /* Quantic Dream's engine (Beyond: Two Souls; Heavy Rain, Detroit: Become Human share it): the executable has
     * the RTTI name of its Steam Input class (".?AVINPUT_API_STEAM@KINPUT@QDT@@"), and its Steam Input action set
     * "GamepadSetting" (docs/RUNTIME_13.md). The Steamworks layer then maps that set for gbe_fork. */
    PE_HINT_QD_INPUT=1u<<27,PE_HINT_QD_GAMEPAD=1u<<28,
    /* Denuvo Anti-Tamper: the sections .xtext, .xcode and .srdata together (Planet Coaster, Marvel's Midnight Suns). It
     * activates the game online with a ticket of the real Steam client: "Steam is currently in Offline Mode" or a crash
     * of the runtime at the start (CE-108255-1). The game is marked unsupported (game_profile_apply_detection).
     * Second pattern (Deathloop, Epic): at least PE_DENUVO_UNNAMED_MIN sections with empty names, one of them
     * read+write+execute and at least PE_DENUVO_RWX_MIN bytes (there ~440 MB, 0xE0000020). Ordinary packers (UPX,
     * Themida, VMProtect) name their sections, and a linker never emits empty names, so false positives stay rare. */
    PE_HINT_DENUVO=1u<<29,
    /* AMD GPU Services imported (static or delay): the exe does not load without amd_ags_x64.dll, so the launcher never
     * turns Wine's builtin off for it (game_launch, RuntimeLaunchSpec.ags_builtin 2). */
    PE_IMPORT_AMD_AGS=1u<<30
};
#define PE_DENUVO_UNNAMED_MIN 3u               /* unnamed sections for the second Denuvo pattern */
#define PE_DENUVO_RWX_MIN (64u*1024u*1024u)      /* size of the unnamed RWX section (virtual or raw, the larger) */
#define PE_DENUVO_RWX 0xE0000000u                /* IMAGE_SCN_MEM_EXECUTE|READ|WRITE */
#define PE_MAX_IMPORT_FUNCTIONS 8192u /* names read per signature DLL (wintrust, imagehlp) */
/* Graphics API values; equal to GAME_GRAPHICS_* in game_profile.h. */
enum {PE_GRAPHICS_AUTO=0,PE_GRAPHICS_DXVK=1,PE_GRAPHICS_OPENGL=2,PE_GRAPHICS_GDI=3,PE_GRAPHICS_D3D12=4};
/* Executable roles by file name/path (and third-party imports). */
enum {PE_ROLE_GAME=0,PE_ROLE_LAUNCHER=1,PE_ROLE_THIRD_PARTY=2,PE_ROLE_ANTICHEAT=3,PE_ROLE_TOOL=4};

typedef struct {char name[9];uint32_t virtual_address,virtual_size,raw_offset,raw_size,characteristics;} PeSection;
typedef struct {uint32_t rva,size;} PeDirectory;
typedef struct {
    uint16_t machine,optional_magic,subsystem,characteristics,dll_characteristics;
    uint8_t arch;                 /* 32 (i386 PE32), 64 (AMD64 PE32+), 0 = other machine */
    uint8_t is_dll,is_dotnet,has_tls,entry_mapped;
    uint8_t imports_valid;        /* 1: import directories fully walked within bounds */
    uint8_t imports_truncated;    /* more than PE_MAX_IMPORT_DLLS descriptors */
    uint32_t pe_offset,optional_offset,optional_size,checksum_offset;
    uint32_t entry_rva,size_of_image,size_of_headers,file_alignment,section_alignment,checksum;
    uint32_t timestamp;           /* COFF TimeDateStamp (seconds since 1970; some linkers write a hash) */
    uint64_t image_base,file_size,overlay_offset; /* overlay_offset: end of the last section's raw data */
    uint32_t directory_count;PeDirectory directories[16];
    uint32_t section_count;PeSection sections[PE_MAX_SECTIONS];
    uint32_t import_flags,import_dll_count,delay_dll_count;
    uint32_t tls_callback_rva;    /* first TLS callback as RVA, 0 = none/unmapped */
} PeImage;

/* Parses headers, sections and directories. 0 ok; -1 errno EINVAL not a PE
 * or malformed, EIO read error. Imports/TLS that cannot be read do not fail
 * the parse (imports_valid=0, tls_callback_rva=0). */
int pe_parse(const PeReader *reader,PeImage *out);
/* Section containing rva (virtual extent), NULL if none. */
const PeSection *pe_section_by_rva(const PeImage *image,uint32_t rva);
const PeSection *pe_section_by_name(const PeImage *image,const char *name);
int pe_section_is_code(const PeSection *section);
/* File offset of [rva, rva+size) when wholly backed by file data. 0 or -1 (EINVAL). */
int pe_rva_to_offset(const PeImage *image,uint32_t rva,uint32_t size,uint64_t *offset);
int pe_read_rva(const PeReader *reader,const PeImage *image,uint32_t rva,void *out,size_t size);
/* VA to RVA inside SizeOfImage; -1 (EINVAL) below the image base or outside the image.
 * Callers that accept stored RVAs as well (steamstub) try the RVA reading themselves. */
int pe_va_to_rva(const PeImage *image,uint64_t value,uint32_t *rva);
/* Classic PE checksum (16-bit one's-complement sum + file length) treating the
 * 4 bytes at checksum_offset as zero. Streams the reader in 16 KiB blocks. */
int pe_compute_checksum(const PeReader *reader,uint64_t checksum_offset,uint32_t *checksum);

int pe_import_flags_for_name(const char *dll_name);
/* Names of the imported DLLs (regular, then delay-load; delay = 1), at most PE_MAX_IMPORT_DLLS per directory. fn returns
 * non-zero to stop. 0 ok (walked or nothing to walk), -1 errno (EINVAL/EIO: a descriptor or name outside the file). */
int pe_import_names(const PeReader *reader,const PeImage *image,int (*fn)(void *ctx,const char *dll,int delay),void *ctx);
/* The export directory's own module name ("MFC80.DLL"). 0 ok, 1 no export directory, -1 errno. */
int pe_export_name(const PeReader *reader,const PeImage *image,char *out,size_t capacity);
/* 1.4.5: a text of the version resource (RT_VERSION, its first name and language; StringFileInfo, every string table), e.g.
 * "ProductName", "CompanyName", "FileDescription" (key: ASCII, exact case as Windows writes it). The value as ASCII ('?' for
 * any other character), at most capacity-1 characters. The resource read is bounded (PE_VERSION_MAX bytes, three directory
 * levels, PE_VERSION_DEPTH block levels). 0 found, 1 none (no resource, no such key), -1 errno (EINVAL damaged, EIO). */
#define PE_VERSION_MAX (8u*1024u)        /* a version resource is ~1-2 KiB; a longer one is read in part */
#define PE_VERSION_DEPTH 4u
int pe_version_string(const PeReader *reader,const PeImage *image,const char *key,char *out,size_t capacity);
/* Bounded content scan: bit i of the result is set when needles[i] (printable ASCII, 1..PE_MARKER_MAX bytes) occurs
 * in the first limit bytes, as ASCII (case-insensitive) or UTF-16LE. count <= 32. 0.. mask, -1 errno (EINVAL, EIO). */
#define PE_MARKER_MAX 64u
#define PE_MARKER_SCAN_LIMIT (64ull*1024u*1024u) /* bytes of one file read by the launch checks */
int64_t pe_scan_markers(const PeReader *reader,uint64_t limit,const char *const *needles,unsigned count);
int pe_recommend_graphics(const PeImage *image);
/* Role from an install-relative path ('/' or '\' separators), case-insensitive. */
int pe_classify_path(const char *path);
/* Known crash-reporter executable names (basename only), for legacy hand-off repair. */
int pe_crash_reporter_name(const char *path);
const char *pe_arch_name(int arch);      /* "x86", "x64", "?" */

/* Install-relative normalisation: '\' -> '/', drops "./" and duplicate
 * separators; rejects absolute paths, drive letters, "..", control bytes,
 * ':' and over-long results. 0 ok, -1 errno EINVAL/ENAMETOOLONG. "" stays "". */
int pe_normalize_path(const char *in,char *out,size_t capacity);

typedef struct {const char *path;uint64_t size;} PeInstallFile; /* '/'-separated, as in the manifest */
typedef struct {
    int launch_index;            /* index into info->launch, -1 = heuristic over installed files */
    uint32_t file_index;         /* index into files[] */
    uint8_t confidence;          /* 2 = Steam launch option, 1 = heuristic */
    uint8_t arch_hint;           /* STEAM_ARCH_* of the chosen launch option */
    uint8_t role;                /* PE_ROLE_* of the executable */
    uint8_t working_dir_fallback;/* launch option directory missing -> executable directory used */
    char executable[PE_PATH_MAX];/* exact case from files[] */
    char working_dir[PE_PATH_MAX];/* "" = install root */
    char arguments[512];         /* control bytes replaced by spaces, trimmed */
} PeLaunchChoice;
/* Chooses the Windows executable: public-branch launch options for Windows
 * whose .exe exists in files (case-insensitive), ranked by usable role,
 * default type, architecture preference (prefer_arch 64/32/0) and order;
 * without a usable option falls back to installed .exe files (game role,
 * shallowest, largest). 0 chosen, 1 nothing usable, -1 invalid arguments. */
int pe_select_launch(const SteamAppInstallInfo *info,const PeInstallFile *files,size_t count,int prefer_arch,PeLaunchChoice *out);
/* Automatic picks only: the release program beside a debug build or an Age of Wonders III helper. Index, -1 none. */
long pe_release_sibling(const PeInstallFile *files,size_t count,const char *chosen);
/* The program to start instead of chosen (install-relative), from the installed files: a known starter's game (GTA IV's
 * PlayGTAIV.exe -> GTAIV.exe) or the Unity player behind a bootstrap (docs/GAME_PROFILES.md 1.2e). Its index, -1 none.
 * pe_select_launch applies it; Epic and GOG apply it to their manifest's program. */
long pe_launch_instead(const PeInstallFile *files,size_t count,const char *chosen);
#endif
