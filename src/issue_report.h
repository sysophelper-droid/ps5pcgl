/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Allowlisted data for a prefilled report | Dozwolone dane do wstępnie wypełnionego zgłoszenia */
#ifndef PS5PCGL_ISSUE_REPORT_H
#define PS5PCGL_ISSUE_REPORT_H
#include <stddef.h>
#include <stdint.h>
#include "qr_code.h"
#include "steam_online_stage.h"

#define ISSUE_REPORT_NAME_MAX 256u
/* No free-form strings or identifiers in the profile projection. */
typedef struct {
    uint16_t width,height;
    uint8_t known,graphics,fps_limit,overlay,input,input_auto,refresh,scaling,view,show_fps,cpu;
    uint8_t scheduling,shared_input,fast_clock,env_count,env_flags,custom_wine,wine_debug;
    uint8_t ddraw,dxvk,d3dx,children,steam_mode,players,audio,guard,no_frame;
    uint8_t sud,cpu_cores;   /* 1.4.5: GAME_SUD_*, GAME_CPU_CORES_* (lines only when set) */
} IssueReportProfile;
enum {ISSUE_REPORT_NONE,ISSUE_REPORT_PROBLEM,ISSUE_REPORT_WORKS,ISSUE_REPORT_BUG};
typedef struct {uint8_t stage,error,outcome,session_reason,online_stage;} IssueReportCodes;
typedef struct {
    unsigned mode,include_name,provider,private_runtime,console_model;
    uint32_t target;
    uint32_t firmware;            /* 1.4.5: system software as the SDK reads it (0xMMmm.... BCD, 13.60 = 0x1360xxxx), 0 unknown */
    /* A public catalog title, or NULL. Never a user-entered name or a filesystem fallback. */
    const char *name;
    const char *runtime_version;  /* optional manifest version, restricted to published PS5 runtime version syntax */
    IssueReportProfile profile;
    IssueReportCodes codes;
    unsigned lapy_stage;         /* startup access failure, independent of the last game launch */
    int lapy_errno;
} IssueReport;

typedef struct {
    IssueQRCode qr;
    uint8_t name_available,name_included,profile_omitted;
    uint16_t failure;
} IssueReportView;

enum {ISSUE_REPORT_PROFILE_OMITTED=1,ISSUE_REPORT_NAME_INCLUDED=2};
enum {ISSUE_REPORT_STAGE_MEMORY=1152,ISSUE_REPORT_STAGE_URL,ISSUE_REPORT_STAGE_QR};  /* displayed locally only */
struct GameProfileTag;
IssueReportProfile issue_report_profile(const struct GameProfileTag *profile);
/* Returns the flags above, or -1 with an empty output. A caller may pass a smaller capacity than QR_ISSUE_MAX + 1. */
int issue_report_url(const IssueReport *report,char *url,size_t capacity);
/* 1.4.5: "13.60" of a firmware word (two BCD bytes: major, minor; the rest ignored) into out; 0 written, -1 unknown/invalid
 * (out ""): never a guessed version. */
int issue_report_firmware_text(uint32_t firmware,char out[8]);
/* The console's system software (libkernel "kern.sdk_version", the word of the payload SDK's kernel_get_fw_version: no secrets, cached), 0 off the console or unknown. */
uint32_t issue_report_system_firmware(void);
/* Checks the shape/length of a public catalog title without including it in a report. */
int issue_report_name_valid(const char *name);

#endif
