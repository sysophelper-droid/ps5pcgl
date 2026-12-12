/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_SESSION_STATE_H
#define PS5PCGL_SESSION_STATE_H
#include <stddef.h>
#include <stdint.h>

/* M2 (night plan 2026-11-15, docs/RUNTIME_19.md section 0.1, docs/RUNTIME_INTEGRATION_19.md): the runtime title's session
 * state file ("ps5pcgl-session-state/1", fork 0054 native/pw_session_state.c). The launcher names it in [guard] state
 * (<prospero>/state/<stem>.state, removed before every launch) and reads it after the session: a close by the memory or
 * frame guard becomes the P1 reason (session_reason_guard). ASCII key=value lines in a fixed order, at most
 * SESSION_STATE_MAX bytes; a file that breaks the order, repeats a key, carries an unknown value or does not start with the
 * format line is refused whole (EINVAL). Pure parsing: no allocation, no names (the file has none). */
#define SESSION_STATE_FORMAT "ps5pcgl-session-state/1"
#define SESSION_STATE_MAX 640u
#define SESSION_STATE_UNKNOWN UINT32_MAX     /* a "-" number: the title could not read that counter */
enum {SESSION_STATE_RUNNING=1,SESSION_STATE_CLOSING=2,SESSION_STATE_ENDED=3};
enum {SESSION_STATE_REASON_NONE=0,SESSION_STATE_REASON_RESIDENT=1,SESSION_STATE_REASON_DIRECT=2,SESSION_STATE_REASON_FLEXIBLE=3,
      SESSION_STATE_REASON_NO_FRAME=4};
enum {SESSION_STATE_END_NONE=0,SESSION_STATE_END_WINE_EXIT=1,SESSION_STATE_END_CLOSE_TIMEOUT=2,SESSION_STATE_END_START_FAILED=3,
      SESSION_STATE_END_REFUSED=4};
enum {SESSION_STATE_MODEL_PS5=1,SESSION_STATE_MODEL_PRO=2};
typedef struct {
    uint8_t state;                 /* SESSION_STATE_RUNNING..ENDED */
    uint8_t reason;                /* SESSION_STATE_REASON_*: why the guard closed the game (NONE: it did not) */
    uint8_t warning;               /* SESSION_STATE_REASON_* (no NO_FRAME): the last warning */
    uint8_t end;                   /* SESSION_STATE_END_* */
    uint8_t model;                 /* SESSION_STATE_MODEL_* */
    uint32_t resident_peak_mib,direct_free_min_mib,flexible_free_min_mib; /* SESSION_STATE_UNKNOWN = "-" */
    uint32_t warnings,suspensions,longest_frame_gap_s,frames,uptime_s;
} SessionState;
/* 0 parsed, -1 EINVAL (not this format, damaged, over SESSION_STATE_MAX). */
int session_state_parse(const char *text,size_t size,SessionState *out);
/* Read and parse path (a regular file, no link). 0, 1 absent, -1 errno (EINVAL damaged, EFBIG too large). */
int session_state_read(const char *path,SessionState *out);
/* SESSION_GUARD_* of session_reason.h for a parsed state (0 = no guard close) and the seconds it carries (no frame: the
 * longest frame gap). A state still "running" after the return is a title that ended without a word: no guard close. */
int session_state_guard(const SessionState *s,uint32_t *seconds);
/* Diagnostics value (codes and counts only): reason + 10 * min(warnings, 9) + 100 * (state still running). */
int session_state_diag(const SessionState *s);
#endif
