/* SPDX-License-Identifier: GPL-3.0-or-later
 * Rules of the CEF proxy (pe_helpers/cef/cef_proxy.c, docs/research/PEERS_2026-11-16.md C39 P0), shared by the proxy DLL,
 * the app (src/cef_proxy.c) and the host tests. Pure, freestanding, header-only: no libc beyond <stddef.h>.
 *
 * Versions: cef_version_info(0) is CEF_VERSION_MAJOR. CEF 3 (Chromium up to 72) answers 3 and keeps CHROME_VERSION_MAJOR in
 * entry 2; from CEF 73 on CEF's major is Chromium's major (entry 2 is then CEF_VERSION_PATCH). libcef.dll's file version
 * (VS_FIXEDFILEINFO) starts with the same CEF major.
 * --single-process: "not supported" by CEF and it crashes from Chromium 138 on (cef issue 4067, MihawkOS docs) - there the
 * proxy keeps the helper processes and only asks for one renderer (--renderer-process-limit=1); below 138, or with an
 * unknown (old) version, everything runs in the game's process.
 * Struct layouts: every CEF object starts with cef_base_ref_counted_t = size_t size + 4 functions (add_ref, release,
 * has_one_ref, has_at_least_one_ref); old CEF 3 had 3 (cef_base_t without has_at_least_one_ref). The proxy reads which one
 * from the object's own size (cef_app_t: 1+B+5 words, cef_command_line_t: 1+B+20 words, later CEF adds remove_switch). */
#ifndef PS5PCGL_CEF_RULE_H
#define PS5PCGL_CEF_RULE_H
#include <stddef.h>

#define CEF_RULE_SINGLE_PROCESS_BELOW 138u  /* first Chromium major where --single-process crashes */
#define CEF_RULE_MODERN 73u                 /* first CEF whose major is Chromium's */
#define CEF_RULE_MAJOR_MAX 9999u            /* larger answers are not a version */
enum {CEF_RULE_SINGLE_PROCESS=1u,CEF_RULE_RENDERER_LIMIT=2u};
#define CEF_RULE_APP_CALLBACKS 5u           /* cef_app_t after its base: on_before_command_line_processing .. render handler */
#define CEF_RULE_CMD_METHODS 20u            /* cef_command_line_t after its base: is_valid .. prepend_wrapper (CEF 3 .. 137) */
#define CEF_RULE_CMD_WORDS_MAX 64u          /* a larger command line object is not one */
/* cef_command_line_t method index after the base (all __stdcall on x86, self first). */
enum {CEF_RULE_CMD_GET_PROGRAM=8u,CEF_RULE_CMD_HAS_SWITCH=11u,CEF_RULE_CMD_GET_SWITCH_VALUE=12u,CEF_RULE_CMD_APPEND_SWITCH=14u,CEF_RULE_CMD_APPEND_SWITCH_WITH_VALUE=15u};

/* Chromium major from cef_version_info(0) and (2); 0 = unknown (a CEF 3 without a sane entry 2, or nonsense). */
static inline unsigned cef_rule_chrome_major(int entry0,int entry2)
{
    if(entry0==3) return entry2>0&&(unsigned)entry2<CEF_RULE_MODERN?(unsigned)entry2:0u;
    return entry0>=(int)CEF_RULE_MODERN&&(unsigned)entry0<=CEF_RULE_MAJOR_MAX?(unsigned)entry0:0u;
}
/* Chromium major from libcef.dll's VS_FIXEDFILEINFO dwFileVersionMS: CEF 3 -> 0 (below 73, exact major not in the file),
 * a modern CEF major -> that major, anything else 0. */
static inline unsigned cef_rule_file_major(unsigned long file_version_ms)
{
    unsigned major=(unsigned)(file_version_ms>>16)&0xffffu;
    return major>=CEF_RULE_MODERN&&major<=CEF_RULE_MAJOR_MAX?major:0u;
}
/* CEF_RULE_* switches for a Chromium major (0 = unknown: an old CEF, where --single-process works). */
static inline unsigned cef_rule_switches(unsigned chrome_major)
{
    return chrome_major>=CEF_RULE_SINGLE_PROCESS_BELOW?CEF_RULE_RENDERER_LIMIT:CEF_RULE_SINGLE_PROCESS;
}
/* Functions in the base of a cef_app_t of size bytes (word = sizeof(void *)): 3, 4, or 0 = unknown layout (leave it alone).
 * A modern CEF (chrome_major >= 73) never has 3. */
static inline unsigned cef_rule_app_base(size_t size,size_t word,unsigned chrome_major)
{
    size_t words;
    if(!word||size%word) return 0u;
    words=size/word;
    if(words==1u+3u+CEF_RULE_APP_CALLBACKS) return chrome_major>=CEF_RULE_MODERN?0u:3u;
    if(words>=1u+4u+CEF_RULE_APP_CALLBACKS&&words<=32u) return 4u;
    return 0u;
}
/* Functions in the base of a cef_command_line_t of size bytes: 3, 4, or 0 = unknown. */
static inline unsigned cef_rule_cmd_base(size_t size,size_t word,unsigned chrome_major)
{
    size_t words;
    if(!word||size%word) return 0u;
    words=size/word;
    if(words==1u+3u+CEF_RULE_CMD_METHODS) return chrome_major>=CEF_RULE_MODERN?0u:3u;
    if(words>=1u+4u+CEF_RULE_CMD_METHODS&&words<=CEF_RULE_CMD_WORDS_MAX) return 4u;
    return 0u;
}
/* Word index of a cef_command_line_t method (CEF_RULE_CMD_*) with base functions base. */
static inline unsigned cef_rule_cmd_slot(unsigned base,unsigned method){return 1u+base+method;}
/* Word index of cef_app_t.on_before_command_line_processing. */
static inline unsigned cef_rule_app_slot(unsigned base){return 1u+base;}
/* Base functions of the proxy's own cef_app_t (the game passed none): only a modern CEF (4); 0 = do not substitute. */
static inline unsigned cef_rule_own_app_base(unsigned chrome_major){return chrome_major>=CEF_RULE_MODERN?4u:0u;}
#endif
