/* SPDX-License-Identifier: GPL-3.0-or-later
 * SteamStub (Steam DRM wrapper) detection and licence-bound removal on a copy
 * of the executable (task 52a, step 2). 1.0 and 3.x: own implementation from
 * the public format facts in docs/research/STEAM_CLOUD_STEAMSTUB_GBE.md
 * section 3. 2.1 and 2.0 (x86): port of Playden (leolobato/playden-ps5,
 * GPL-3.0, commit 41a52fca, src/runtime/steam_stub.cpp), which reproduces
 * Steamless (decision 2026-11-01, docs/STEAMSTUB.md section 2.2).
 * Detection covers 1.0 (x86), 2.0/2.1 (x86) and 3.0/3.1 (x86/x64, entry point
 * or TLS callback start); removal covers all of them (3.x from the entry point
 * or the first TLS callback). The original file is never modified; the
 * result is verified before it is published under the destination name. */
#ifndef PS5PCGL_STEAMSTUB_H
#define PS5PCGL_STEAMSTUB_H
#include <stddef.h>
#include <stdint.h>
#include "pe_image.h"

enum {STEAMSTUB_NONE=0,STEAMSTUB_V10=1,STEAMSTUB_V20=2,STEAMSTUB_V21=3,STEAMSTUB_V30=4,STEAMSTUB_V31=5,STEAMSTUB_UNKNOWN=6};
/* Why a detected stub cannot be removed (SteamStubInfo.reason). */
enum {
    STEAMSTUB_REASON_NONE=0,
    STEAMSTUB_REASON_VARIANT=1,  /* 2.1: SteamDRMP.dll code does not match a known layout */
    STEAMSTUB_REASON_TLS=2,      /* TLS start whose original callback cannot be determined unambiguously */
    STEAMSTUB_REASON_FLAGS=3,    /* unknown header flag bits */
    STEAMSTUB_REASON_UNKNOWN=4,  /* .bind entry without a known variant */
    STEAMSTUB_REASON_LAYOUT=5    /* header fields do not match the PE (code section, OEP, sizes, TLS table) */
};
/* Known benign 3.x flag bits; 0x4 = code section not encrypted. */
#define STEAMSTUB_FLAG_NO_ENCRYPTION 0x4u
#define STEAMSTUB_KNOWN_FLAGS 0x76u
/* Decrypted code with more entropy than this (bits/byte x1000) is rejected. */
#define STEAMSTUB_MAX_CODE_ENTROPY 7200u
/* TLS callback tables longer than this are not walked (stub treated as unsupported). */
#define STEAMSTUB_TLS_MAX_CALLBACKS 64u

typedef struct {
    uint8_t variant;             /* STEAMSTUB_* */
    uint8_t arch;                /* 32 / 64 */
    uint8_t has_bind;            /* a .bind section exists (even if unused) */
    uint8_t via_tls;             /* stub starts from the first TLS callback */
    uint8_t encrypted;           /* code section is encrypted: AES (3.x, 2.1 without flag 0x4) or a
                                    dword XOR chain (2.0 with flag 0x4) */
    uint8_t unwrap_supported;
    uint8_t reason;              /* STEAMSTUB_REASON_* when !unwrap_supported */
    uint32_t app_id;             /* app id from the stub header; 0 = not available (1.0) */
    uint32_t flags;              /* 3.x/2.x header flags */
    uint32_t stub_rva,header_rva,header_size;
    uint32_t oep_rva;            /* where the stub hands over control (RVA), 0 = unknown: the program
                                    entry point, or for a TLS start the original first TLS callback */
    uint32_t code_rva;           /* encrypted code section (3.x, 2.x) */
    uint64_t code_size;          /* AES: encrypted bytes following the 16 stolen bytes; 2.0: XOR-chained bytes */
    uint32_t tls_array_rva;      /* TLS start: RVA of the callback array (slot 0 is restored), else 0 */
    uint8_t oep_ambiguous;       /* the stored OEP reads as a valid code address both as VA and as RVA
                                    (large x86 images); the RVA reading is used (2026-11-02, docs/STEAMSTUB.md D5) */
} SteamStubInfo;

/* Inspects a parsed PE. 0 with *out filled (variant may be NONE); -1+errno on a
 * read error (never reported as "no stub"; *out is zeroed then). */
int steamstub_detect(const PeReader *reader,const PeImage *image,SteamStubInfo *out);
const char *steamstub_variant_name(int variant);  /* "3.1", "2.0", ... "" for NONE */
/* Status line as key + parameters (mod.steamstub.describe.*, mod.game.note.steamstub*; resolve on the UI thread with
 * i18n_code_text), e.g. "SteamStub 3.1 (x64)", "SteamStub 3.1 (x64), start z TLS" or "niewspierane: SteamStub 2.1 (x86)".
 * steamstub_describe: the same line in built-in Polish (any thread; logs, tests). 0 or -1. */
struct I18nCode;
int steamstub_describe_code(const SteamStubInfo *info,struct I18nCode *out);
int steamstub_describe(const SteamStubInfo *info,char *out,size_t capacity);
/* Short explanation of STEAMSTUB_REASON_* (mod.steamstub.reason.*): catalogue key (any thread; I18N_KEY_COUNT for NONE/unknown)
 * and its text in the active language (UI thread only; "" for NONE/unknown values). */
unsigned steamstub_reason_key(int reason);
const char *steamstub_reason_text(int reason);

/* Result of the licence check made by the logged-in session (never inferred
 * here). Unwrapping is refused without confirmed==1 and a matching app id. */
#define STEAMSTUB_LICENCE_IDS 16
typedef struct {
    uint32_t appid;              /* app whose ownership the session confirmed */
    uint8_t confirmed;           /* 1 only after a positive licence check */
    uint8_t owned_count;         /* further owned app ids (e.g. stub app id of a shared executable) */
    uint32_t owned[STEAMSTUB_LICENCE_IDS];
} SteamStubLicence;
/* 1 when the licence covers the stub's app id (or the app when the stub has none). */
int steamstub_licence_allows(const SteamStubLicence *licence,uint32_t stub_app_id);

enum {STEAMSTUB_UNWRAPPED=0,STEAMSTUB_NOT_PRESENT=1,STEAMSTUB_LICENCE_REFUSED=2,STEAMSTUB_UNSUPPORTED=3,STEAMSTUB_VERIFY_FAILED=4};
typedef struct {
    SteamStubInfo info;
    uint32_t entry_rva;          /* entry point of the copy (unchanged for a TLS start) */
    uint32_t entropy_milli;      /* code entropy checked (bits/byte x1000), 0 = not measured */
    uint8_t verify_failure;      /* 1 PE invalid, 2 entry not in code, 3 entropy, 4 size/layout,
                                    5 TLS callbacks of the copy still reach .bind / slot 0 not restored */
    uint32_t tls_callback_rva;   /* TLS start: first TLS callback of the copy (= info.oep_rva), else 0 */
} SteamStubResult;
/* Writes an unwrapped copy of source to destination (atomic: destination.tmp
 * -> rename). Returns STEAMSTUB_UNWRAPPED, STEAMSTUB_NOT_PRESENT (nothing
 * written), STEAMSTUB_LICENCE_REFUSED, STEAMSTUB_UNSUPPORTED,
 * STEAMSTUB_VERIFY_FAILED (nothing published) or -1+errno (IO; EINVAL when
 * destination is the source; EBUSY when another process replaced
 * destination.tmp meanwhile - nothing published, that file is left alone).
 * Calls are serialised by a process-wide lock (a second caller waits for the
 * running unwrap). Memory: one 1 MiB managed buffer. Worker thread only
 * (under 40 KiB of stack, long IO). */
int steamstub_unwrap_file(const char *source,const char *destination,const SteamStubLicence *licence,SteamStubResult *out);
/* "<dir>/<stem>.ps5steam.exe" next to the original. 0 or -1 (ENAMETOOLONG/EINVAL). */
int steamstub_unwrapped_path(const char *source,char *out,size_t capacity);

#ifdef STEAMSTUB_TEST
/* Called before each output write with a running counter (fault injection). Return -1 to fail. */
void steamstub_test_set_write_hook(int (*hook)(unsigned write_index));
#endif
#endif
