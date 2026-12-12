/* SPDX-License-Identifier: GPL-3.0-or-later
 * CEF switches proxy in a game folder (docs/research/PEERS_2026-11-16.md C39 P0, pe_helpers/cef/): the game's libcef.dll is
 * renamed to CEF_PROXY_REAL_NAME and our proxy (src/cef_proxy_data.h, x86 or x64 as the real one) takes its name, with an
 * export table written for that real library: every export forwarded to it, cef_initialize/cef_execute_process ours (they add
 * the in-process Chromium switches the game's own settings would not let through). Rollback: cef_proxy_sync(dir,0,...) puts
 * the real file back; a game update that brings a new libcef.dll is picked up at the next sync. Bounded: only the headers,
 * the export directory and the version resource of the real library are read (it is 100-250 MiB). */
#ifndef PS5PCGL_CEF_PROXY_H
#define PS5PCGL_CEF_PROXY_H
#include <stddef.h>
#include <stdint.h>
#include "pe_image.h"

#define CEF_PROXY_LIBRARY "libcef.dll"
#define CEF_PROXY_REAL_NAME "libcef_pcgl_real.dll"   /* = REAL_NAME of pe_helpers/cef/cef_proxy.c; a forwarder names it without ".dll" */
#define CEF_PROXY_REAL_STEM "libcef_pcgl_real"
#define CEF_PROXY_LIMIT (1024u*1024u)                /* a larger libcef.dll is never ours */
#define CEF_PROXY_MAX_FUNCTIONS 16384u               /* export address table entries of the real library */
#define CEF_PROXY_NAME_MAX 255u                      /* bytes of one export name */
#define CEF_PROXY_TABLE_MAX (4u*1024u*1024u)         /* the export section we write */
#define CEF_PROXY_ENV "PW_CEF_PROXY="                /* [debug] env PW_CEF_PROXY=0 in the game profile: no proxy (rollback) */
/* cef_proxy_sync results (>= 0); DIAG codes of the launch use the same numbers. */
enum {CEF_PROXY_UNCHANGED=0,CEF_PROXY_INSTALLED=1,CEF_PROXY_UPDATED=2,CEF_PROXY_RESTORED=3,CEF_PROXY_REMOVED_STALE=4,
      CEF_PROXY_ABSENT=5,CEF_PROXY_FOREIGN=6};

/* The proxy image for the real library read by real (a DLL of the proxy's machine, with an export directory): the embedded
 * proxy with one more section, the new export table. *out from memory_alloc (memory_free). 0, -1 errno: EINVAL not a CEF-like
 * DLL (no exports, no cef_initialize or cef_execute_process - CEF 1, an export name with '.', '#' or outside printable ASCII,
 * duplicates, over a limit), ENOTSUP another machine, ENOMEM, EIO. */
int cef_proxy_build(const PeReader *real,unsigned char **out,size_t *out_size);
/* The same with a given proxy image (tests). */
int cef_proxy_build_with(const PeReader *real,const unsigned char *proxy,size_t proxy_size,unsigned char **out,size_t *out_size);
/* Chromium major of a libcef.dll from its VS_FIXEDFILEINFO (cef_rule_file_major): 73.. or 0 (CEF 3, no resource, unreadable). */
unsigned cef_proxy_file_major(const char *path);
/* 1: --single-process suits a library of this Chromium major (cef_rule_switches: below 138, or 0 = unknown/old), 0: it
 * crashes there (one renderer instead). */
int cef_proxy_single_process(unsigned chrome);
/* 1: a regular file of at most CEF_PROXY_LIMIT bytes carrying CEF_PROXY_MARKER (ours), 0 not, -1 errno (ENOENT absent). */
int cef_proxy_is_ours(const char *path);
/* Brings the folder dir (the one with libcef.dll, any letter case) to the wanted state: enable 1 = proxy in place (renames
 * the real library, writes ours, rewrites ours when the real one or the proxy changed), 0 = the real library back under its
 * name (and a stale copy left by a game update removed). *chrome (may be NULL): Chromium major of the real library after the
 * sync (cef_proxy_file_major), 0 unknown. CEF_PROXY_* >= 0, or -1 errno (the folder keeps or gets back the real library
 * whenever it can; ENOENT: only our proxy was left - removed). */
int cef_proxy_sync(const char *dir,int enable,unsigned *chrome);
#endif
