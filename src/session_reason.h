/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_SESSION_REASON_H
#define PS5PCGL_SESSION_REASON_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* "What probably went wrong" after a game session (night plan 2026-11-15 P1, docs/SESSION_REASON.md).
 * session_reason_classify reads one prospero-win session log (session-N.log: "PW_WINE64 ..." lines of the title and
 * "WINE ..." lines of Wine's stderr, WINEDEBUG err+all,+loaddll,+process) and picks ONE reason, most specific first:
 *   a missing DLL ("import_dll Library X ... not found"; MFC mfc<NN>[u].dll names the Visual C++ version), a DLL of the
 *   wrong architecture ("Loading library X ... failed (error c000007b)", "Bad EXE format"), an installer the game tried to
 *   start (CreateProcessInternalW of vcredist / DXSETUP / setup ...; the console runs no second process), OpenGL that did
 *   not start (Zink/WGL errors with no frame shown), the crash site (first "wine: Unhandled ..." address, or the runtime's
 *   "fault signal ... rip=", mapped to the module loaded at the nearest base below it: module + offset), else the plain
 *   outcome (crash, no frame, start failed, close timeout, no log, unknown). A clean session has no reason (NONE).
 * M2 (memory guard of the runtime title, docs/RUNTIME_19.md section 0) closes a game on its own: its codes are reserved
 * here (GUARD_MEMORY, GUARD_NO_FRAME) and set through session_reason_guard by the integration that reads the title's
 * session state file; a guard close wins over everything the log says.
 * Pure parsing: no allocation, every line bounded (SESSION_REASON_LINE_MAX), the log itself bounded by the caller
 * (SESSION_REASON_LOG_MAX for session_reason_read_log). Module/DLL/program names are kept only in the private store
 * (<private>/launch/<stem>.last) and shown in the library; diagnostics get the code (and the Visual C++ year) only. */

#define SESSION_REASON_NAME 48u              /* sanitized base name of a DLL / module / program + NUL */
#define SESSION_REASON_LINE_MAX 4096u        /* longer lines are skipped (as runtime_session_classify does) */
#define SESSION_REASON_LOG_MAX (4u*1024u*1024u)
#define SESSION_REASON_MODULE_SPAN 0x10000000ull   /* a crash address at most 256 MiB above a module base belongs to it */
#define SESSION_REASON_FILE_MAX 1024u
/* Stable codes (store, diagnostics runtime.stage 880, i18n keys details.last_session.*). Never renumber. */
enum {SESSION_REASON_NONE=0,SESSION_REASON_MISSING_DLL=1,SESSION_REASON_MISSING_MFC=2,SESSION_REASON_WRONG_ARCH=3,
      SESSION_REASON_INSTALLER=4,SESSION_REASON_OPENGL=5,SESSION_REASON_CRASH_AT=6,SESSION_REASON_CRASH=7,
      SESSION_REASON_NO_FRAME=8,SESSION_REASON_START_FAILED=9,SESSION_REASON_CLOSE_TIMEOUT=10,SESSION_REASON_NO_LOG=11,
      SESSION_REASON_UNKNOWN=12,
      SESSION_REASON_GUARD_MEMORY=13,        /* reserved for M2: the title closed the game at the critical memory threshold */
      SESSION_REASON_GUARD_NO_FRAME=14,      /* reserved for M2: no new frame for `seconds` s, the title closed the game */
      SESSION_REASON_COUNT};
/* Guard kinds of session_reason_guard (the M2 state file's reason, mapped by the integration). */
enum {SESSION_GUARD_NONE=0,SESSION_GUARD_MEMORY=1,SESSION_GUARD_NO_FRAME=2};

typedef struct {
    uint8_t code;                 /* SESSION_REASON_* */
    uint8_t outcome;              /* RUNTIME_OUTCOME_* the reason was derived from */
    uint16_t vc_year;             /* MISSING_MFC: first year of the Visual C++ release (1998 = 6.0 ... 2015 = 2015-2022), 0 unknown */
    uint32_t seconds;             /* GUARD_NO_FRAME: the no-frame limit, 0 unknown */
    uint64_t offset;              /* CRASH_AT: crash address - module base */
    uint64_t at;                  /* session start, UTC seconds (journal), 0 unknown */
    char name[SESSION_REASON_NAME]; /* MISSING_*, WRONG_ARCH: DLL; INSTALLER: program; CRASH_AT: module; "" otherwise */
} SessionReason;

/* Reason of one session log (text, size bytes; need not be NUL-terminated). outcome = RUNTIME_OUTCOME_* of the session
 * (runtime_session_classify), content = the game showed a frame. 0, -1 EINVAL. */
int session_reason_classify(const char *text,size_t size,int outcome,int content,SessionReason *out);
/* No log to read: the reason of the outcome alone (CLEAN -> NONE). */
void session_reason_from_outcome(int outcome,SessionReason *out);
/* M2: a guard close replaces whatever was classified (kind SESSION_GUARD_*, seconds for NO_FRAME). Unknown kinds: no-op. */
void session_reason_guard(SessionReason *r,int kind,uint32_t seconds);
/* <logs_dir>/session-<index>.log (logs_dir NULL = APP_PATH_PW_LOGS), at most SESSION_REASON_LOG_MAX bytes (a larger log
 * is classified by its first SESSION_REASON_LOG_MAX bytes). 0 classified; -1 errno (the log is unreadable:
 * out holds session_reason_from_outcome). */
int session_reason_read_log(const char *logs_dir,unsigned index,int outcome,int content,SessionReason *out);
/* <private>/launch/<stem>.last ("ps5pcgl-last/1" key=value lines). store: atomic, 0600; a NONE reason is stored too (it
 * replaces the previous session's). load: 0 read, 1 none, -1 errno (damaged: EINVAL). */
int session_reason_store(uint32_t appid,const SessionReason *r);
int session_reason_load(uint32_t appid,SessionReason *out);
/* Text form of the record (exposed for tests): bytes written (< capacity), -1 E2BIG/EINVAL. */
int session_reason_format(const SessionReason *r,char *out,size_t capacity);
int session_reason_parse(const char *text,size_t size,SessionReason *out);
/* Stable token of a code ("missing-dll", ...), "" invalid. */
const char *session_reason_token(int code);
/* Visual C++ release of an MFC DLL name ("mfc80u.dll", "MFC140.DLL", "mfcm90u.dll", "mfc140enu.dll"): first year, 0 not MFC. */
uint16_t session_reason_mfc_year(const char *name);
/* Language-neutral Visual C++ release label of a first year: "6.0", ".NET 2002", "2005", "2015-2022" (en dash in UTF-8). */
static inline void session_reason_vc_label(uint16_t year,char out[24])
{
    if(year==1998) snprintf(out,24,"6.0");
    else if(year==2002||year==2003) snprintf(out,24,".NET %u",(unsigned)year);
    else if(year==2015) snprintf(out,24,"2015\xE2\x80\x93" "2022");
    else if(year) snprintf(out,24,"%u",(unsigned)year);
    else out[0]=0;
}
#endif
