/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_RUNTIME_FETCH_H
#define PS5PCGL_RUNTIME_FETCH_H
/* The private Wine runtime from a GitHub release (docs/NIGHT_PLAN_2026-12-13.md 1a, docs/research/RUNTIME_PRIVATE.md 2.5):
 * the zip pinned in this build (src/runtime_pin_data.h, written by scripts/runtime_build.py publish) is downloaded
 * from github.com/<owner>/<repo>/releases/download/runtime-<version>/<zip>, checked against the pinned SHA-256,
 * extracted to <runtime root>/.staging-<version>, every file checked against the pinned manifest, then renamed to
 * <runtime root>/pw-<version> (and runtime/gbe/<tag>). Pruning keeps the previous release and fallback; a pw-<version> of another
 * build (STATE_OTHER, e.g. a Mac deploy) is kept as <runtime root>/.kept-pw-<version>, a corrupt one is dropped. A job
 * cut during the commit (journal <root>/.commit-<version>) is rolled back as a pair at the next status or job. Known
 * limit: folders are 0777 and files 0644/0755, as the tested deploy from a Mac made them; the runtime runs inside this
 * same title, and other homebrew on the PS5 has the same privileges anyway. The host itself
 * (/app0/pw.bin) ships in the app, not here. Codes only in diagnostics (runtime.stage / runtime.failed 1000+).
 * 1.4.2 (GitHub issue #1): the Wine prefix template of the version (APP_PATH_TEMPLATE, <shared>/runtime/template/<version>,
 * the folder every game launch copies its prefix from) is a second pinned asset of the same release
 * (ps5pcgl-template-<version>.zip, entries runtime/template/<version>/..., template.json inside). The runtime counts as
 * incomplete without it; a job fetches only the parts that are missing (an installed, good pw-<version> is kept), stages the
 * template beside the runtime, checks every file against the pinned template.json and renames it in (the replaced one goes
 * to <runtime root>/.old-template-<version> during the swap, .kept-template-<version> when it was another build). */
#include "release_fetch.h"
#include <stdatomic.h>
#include <stdint.h>

typedef struct {
    const char *version,*zip,*zip_sha256,*manifest_sha256,*gbe,*gbe_sha256;
    uint64_t zip_size,unpacked;      /* bytes of the zip; bytes of all its entries */
    unsigned entries,files;          /* zip entries (all files); files of the runtime manifest */
    /* The prefix template asset; template_zip NULL or "" = this pin has no template part (host tests of older pins). */
    const char *template_zip,*template_sha256,*template_manifest_sha256;
    uint64_t template_size,template_unpacked;
    unsigned template_entries,template_files;   /* zip entries (template.json included); files listed by template.json */
    /* The runtime manifest's file name in pw-<version>/ (RUNTIME_PIN_MANIFEST): ps5pcgl-runtime.json from 0.2.0-ps5pcgl.37,
     * ps5steam-runtime.json for an older pin (docs/REBRAND.md); NULL or "" = runtime_manifest_name(version). */
    const char *manifest;
} RuntimeFetchPin;
const RuntimeFetchPin *runtime_fetch_pin(void);

/* ---- status of the pinned runtime -------------------------------------------------------- */
/* QUICK: manifest digests + every file's presence and size; FULL: + SHA-256 of every file and no file outside the manifests. */
/* STARTUP: QUICK plus bounded cleanup of committed installs on the delayed worker only. */
enum {RUNTIME_FETCH_QUICK=0,RUNTIME_FETCH_FULL=1,RUNTIME_FETCH_STARTUP=2};
enum {
    RUNTIME_FETCH_STATE_OK=0,
    RUNTIME_FETCH_STATE_MISSING=1,  /* no pw-<version> folder */
    RUNTIME_FETCH_STATE_CORRUPT=2,  /* folder present, a file missing / of another size / hash, or gbe broken */
    RUNTIME_FETCH_STATE_OTHER=3     /* a pw-<version> whose manifest is not the pinned one (another build, e.g. a Mac deploy) */
};
typedef struct {
    int state;                      /* RUNTIME_FETCH_STATE_* of the whole: the runtime's, else CORRUPT when only the template is not OK */
    int problem;                    /* RUNTIME_STATUS_* (runtime_prospero.h) of the first bad file, 0 none */
    uint32_t files,bad_files,exec_fixed;
    uint64_t bytes;
    int gbe_ok;
    int runtime_state;              /* RUNTIME_FETCH_STATE_* of pw-<version> + gbe alone */
    int template_state;             /* RUNTIME_FETCH_STATE_* of the template alone (OK when the pin has no template part) */
    uint32_t template_files,template_bad;
} RuntimeFetchStatus;
/* Checks the pinned version under the runtime root; exec bits of manifest "exec" files are repaired (chmod 0755)
 * like runtime_check. Returns the state (>= 0) or -1 (bad argument, no runtime root). Blocking: worker threads. */
int runtime_fetch_status(unsigned mode,RuntimeFetchStatus *out);
/* Bytes a download job would fetch / unpack after the last status or job of this process: only the parts that are not OK;
 * both parts (the most a repair fetches) when everything is OK or nothing was checked yet. Any thread. */
void runtime_fetch_needed(uint64_t *download,uint64_t *unpacked);
/* Cached preflight of the last status (worker): 0 eligible, E_SPACE or another error blocks unattended downloads. */
int runtime_fetch_auto_error(void);

/* ---- download / repair job ------------------------------------------------------------------ */
enum {
    RUNTIME_FETCH_STAGE_IDLE=0,RUNTIME_FETCH_STAGE_CHECK=1,RUNTIME_FETCH_STAGE_SPACE=2,RUNTIME_FETCH_STAGE_DOWNLOAD=3,
    RUNTIME_FETCH_STAGE_EXTRACT=4,RUNTIME_FETCH_STAGE_VERIFY=5,RUNTIME_FETCH_STAGE_COMMIT=6,RUNTIME_FETCH_STAGE_CLEANUP=7,
    RUNTIME_FETCH_STAGE_DONE=8
};
/* Errors besides RELEASE_FETCH_E_* (release_fetch.h). */
enum {
    RUNTIME_FETCH_E_MANIFEST=-20,   /* the extracted manifest (or gbe.json) is not the pinned one */
    RUNTIME_FETCH_E_VERIFY=-21,     /* an extracted file differs from the manifest, or the zip holds other entries */
    RUNTIME_FETCH_E_PIN=-22,        /* the pin is not the runtime version this app launches */
    RUNTIME_FETCH_E_ROOT=-23,       /* no runtime root (private root not on /data) or it is not a folder */
    RUNTIME_FETCH_E_BUSY=-24        /* another install job runs (one at a time: in-process flag + <root>/.install-lock) */
};
enum {
    RUNTIME_FETCH_REPAIR=1,         /* FULL check first; download only when it fails (default: QUICK check) */
    RUNTIME_FETCH_FORCE=2,          /* download and replace even when the check passes */
    RUNTIME_FETCH_AUTO=4            /* never replace another build, even if it appeared after the status check */
};
enum {RUNTIME_FETCH_PART_RUNTIME=1u,RUNTIME_FETCH_PART_TEMPLATE=2u};   /* the template alone needs no app restart */
typedef void (*RuntimeFetchStageFn)(void *ctx,int stage);
typedef struct {
    unsigned flags;                 /* RUNTIME_FETCH_REPAIR | RUNTIME_FETCH_FORCE or RUNTIME_FETCH_AUTO */
    atomic_int *cancel;             /* may be NULL */
    ReleaseFetchProgress progress;  /* bytes of the current stage (download, extract, verify); may be NULL */
    RuntimeFetchStageFn stage;      /* each stage as it starts; may be NULL */
    void *ctx;
    /* 1.4.3: the part (RUNTIME_FETCH_PART_*) the download / extract stage starts on (after its stage callback), so the UI can say
     * "runtime" or "Windows template" while the bytes of both run as one span; may be NULL. */
    RuntimeFetchStageFn part;
} RuntimeFetchJob;
typedef struct {
    int stage;                      /* the stage reached (DONE on success; the failing one otherwise) */
    int error;                      /* 0 or RELEASE_FETCH_E_* / RUNTIME_FETCH_E_* */
    int http_status;                /* last HTTP status of the download, 0 none */
    int downloaded;                 /* 1 when the network was used */
    unsigned parts;                 /* RUNTIME_FETCH_PART_* installed by this job (0: nothing to do) */
    uint32_t files;                 /* files extracted */
    RuntimeFetchStatus before;      /* the check that decided */
} RuntimeFetchReport;
/* Runs the whole job on the calling (worker) thread. 0 (installed, or already fine), or the negative error. A cancelled
 * or failed download keeps <root>/.download-<version>.zip.part for a resume; staging is always removed. */
int runtime_fetch_run(const RuntimeFetchJob *job,RuntimeFetchReport *report);
/* https://github.com<path> of the pinned zip. 0 or -1 (too small). */
int runtime_fetch_url_path(char *out,size_t capacity);
/* The same for the pinned template asset. 0, or -1 (too small, or the pin has no template part). */
int runtime_fetch_template_url_path(char *out,size_t capacity);

#ifdef RUNTIME_FETCH_TEST
void runtime_fetch_pin_for_test(const RuntimeFetchPin *pin);   /* NULL restores the built-in pin */
void runtime_fetch_legacy_for_test(int allowed);               /* 0: the legacy root is unavailable, as in the app */
#endif
#endif
