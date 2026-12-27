/* SPDX-License-Identifier: GPL-3.0-or-later
 * Game storage targets: internal /data, USB exFAT drives /mnt/usb0..7 and the
 * console's extended storage /mnt/ext0 (USB drive formatted by the PS5) and
 * /mnt/ext1 (M.2 SSD), docs/EXTENDED_STORAGE.md.
 * Detection (statfs, atomic write probe), hot-plug refresh, default target
 * choice and the exFAT/Windows-compatible naming rules used by every path
 * written below a game directory. No network, no secrets. Labels never
 * contain volume names (they can carry personal data). */
#ifndef PS5PCGL_STORAGE_TARGETS_H
#define PS5PCGL_STORAGE_TARGETS_H
#include <stddef.h>
#include <stdint.h>
#define STORAGE_USB_SLOTS 8u
#define STORAGE_EXT_SLOTS 2u          /* /mnt/ext0 extended storage (USB, PS5-formatted), /mnt/ext1 M.2 SSD */
#define STORAGE_EXT_INDEX (1u+STORAGE_USB_SLOTS) /* list index of /mnt/ext0; /mnt/extN = STORAGE_EXT_INDEX+N */
#define STORAGE_TARGET_MAX (1u+STORAGE_USB_SLOTS+STORAGE_EXT_SLOTS)
#define STORAGE_PATH_MAX 1024u            /* absolute path bytes including NUL */
#define STORAGE_COMPONENT_UTF16_MAX 255u   /* exFAT file name limit (UTF-16 units) */
#define STORAGE_ROOT_MAX 256u              /* mount path bytes including NUL */
/* Stable target ids for settings: 0 = none. USB ids follow the mount slot. */
#define STORAGE_ID_INTERNAL 1u
#define STORAGE_ID_USB(slot) (16u+(uint32_t)(slot))
#define STORAGE_ID_EXT(slot) (32u+(uint32_t)(slot)) /* 32 = /mnt/ext0 extended storage, 33 = /mnt/ext1 M.2 */
#define STORAGE_EXT_SLOT_EXTENDED 0u
#define STORAGE_EXT_SLOT_M2 1u
/* Space an install leaves free on /mnt/ext*: the console keeps its own data (PS5 games, database) there and how
 * full it lets the drive get is unknown (docs/EXTENDED_STORAGE.md section 3) - a conservative guess, native app only. */
#define STORAGE_EXT_RESERVE (16ull*1024u*1024u*1024u)
enum {STORAGE_KIND_INTERNAL=1,STORAGE_KIND_USB=2,STORAGE_KIND_EXT=3};
/* A drive other than /data (USB or extended storage): its <mount>/Games holds local games (docs/LOCAL_GAMES.md). */
static inline int storage_kind_drive(unsigned kind){return kind==STORAGE_KIND_USB||kind==STORAGE_KIND_EXT;}
enum {STORAGE_FS_UNKNOWN=0,STORAGE_FS_EXFAT=1,STORAGE_FS_FAT=2,STORAGE_FS_POSIX=3};
enum {
    STORAGE_STATUS_READY=0,        /* mounted, supported, write probe passed */
    STORAGE_STATUS_ABSENT=1,       /* not mounted / not present */
    STORAGE_STATUS_NOT_WRITABLE=2, /* write probe failed (e.g. /data not granted) */
    STORAGE_STATUS_READ_ONLY=3,    /* mounted read-only */
    STORAGE_STATUS_UNSUPPORTED=4,  /* FAT32 (4 GiB file limit) */
    STORAGE_STATUS_IO_ERROR=5,     /* statfs/stat failed for another reason */
    STORAGE_STATUS_FULL=6          /* write probe failed with ENOSPC/EDQUOT: games stay listed and playable, removal frees space */
};
typedef struct {
    uint32_t id;                   /* STORAGE_ID_* */
    uint8_t kind,slot,fs,status;   /* slot: 0 internal, 0..7 for USB, N of /mnt/extN */
    uint8_t readable;              /* mounted, supported and its launcher folders are real directories (checked without
                                    * writing): installed games stay listed even when the write probe failed */
    int error;                     /* errno of the failed step, 0 when ready */
    uint64_t free_bytes,total_bytes;
    uint32_t block_size;           /* allocation unit estimate (statfs f_bsize) */
    uint64_t dev;                  /* st_dev of the mount (0 unknown): another drive in the same slot */
    char mount[STORAGE_ROOT_MAX];  /* "/data", "/mnt/usbN" or "/mnt/extN" */
    char games[STORAGE_ROOT_MAX+32]; /* "<mount>/ps5pcgamelauncher/games" ("<mount>/ps5steam/games" while only that exists) */
    char fs_name[16];              /* statfs type name, e.g. "exfat" */
    char label[32];                /* deprecated: fixed Polish name (mod.storage.target.*); the UI uses storage_target_label */
} StorageTarget;
/* Installed games of a target are listed (scans, launch paths, local games): READY, READ_ONLY, FULL, or NOT_WRITABLE whose
 * folders passed the read-only checks - listing never depends on the write probe (1.4.3: a failed probe hid every game). */
static inline int storage_target_listable(const StorageTarget *t){
    return t&&(t->status==STORAGE_STATUS_READY||t->status==STORAGE_STATUS_READ_ONLY||t->status==STORAGE_STATUS_FULL||
               (t->status==STORAGE_STATUS_NOT_WRITABLE&&t->readable));
}
typedef struct {
    StorageTarget targets[STORAGE_TARGET_MAX]; /* index 0 internal, 1+N usbN, STORAGE_EXT_INDEX+N extN */
    uint32_t count;                /* always STORAGE_TARGET_MAX after refresh */
    uint32_t ready;                /* number of READY targets */
    uint32_t generation;           /* incremented when any id/status/fs changed */
} StorageTargetList;

/* Test roots: internal mount path and the parent of usb0..usb7 and ext0..ext1 (NULLs restore
 * "/data" and "/mnt"). require_usb_mount=0 accepts plain directories as USB and extended
 * storage slots (no separate mount needed). Not thread-safe; call before refresh. */
void storage_targets_set_roots_for_test(const char *internal_mount,const char *usb_parent,int require_usb_mount);
/* Test only: every openat (a name below a directory descriptor) and/or every O_DIRECTORY open by path (the mount, the
 * path fallback) fails with the given errno (0: off) - EINVAL is what the console's libkernel returns for _openat; resets the path fallback. */
void storage_targets_set_open_fault_for_test(int openat_errno,int opendir_errno);
/* Test only: hook called with the folder path between the folder checks of the write probe and the creation of its file
 * (a folder replaced in that window: the probe must write nothing outside and leave the target not writable). NULL off. */
void storage_targets_set_probe_hook_for_test(void (*hook)(const char *dir));
/* Probes every slot and updates list in place (list may start zeroed).
 * Emits storage.target for each changed slot. Returns number of READY
 * targets, -1 on invalid argument. Blocking (file IO): call off the UI thread. */
int storage_targets_refresh(StorageTargetList *list);
/* Light refresh for readers of the drives (docs/LOCAL_GAMES.md section 4): mount, statfs and read-only flag only - no
 * write probe, no rebrand, no diagnostics. A mounted writable-looking drive is READY (never FULL/NOT_WRITABLE); generation
 * also changes when a slot's device or size changes (a drive swapped between two calls). Ready count or -1. */
int storage_targets_presence(StorageTargetList *list);
/* Startup only. Verify the app can open /data and query its filesystem without creating anything.
 * The normal install-target refresh separately tests actual writes. 0 or -1 with errno. */
int storage_data_access(void);
/* Locations only (no I/O), and read-only detection on an already verified mount and its parent. */
void storage_targets_locations(StorageTargetList *list);
int storage_target_presence_fd(StorageTarget *target,int mount_fd,int parent_fd);
/* Item 67: called (under the probe lock) for a USB drive that just became READY, before its
 * games folder is chosen: app_paths_rebrand_mount renames <mount>/ps5steam. NULL: off (default). */
void storage_targets_set_rebrand(int (*hook)(const char *mount));
/* Re-probes one target (free space, writability). 0 when READY, else -1 with errno.
 * Safe to call from several threads at once (the write probe is serialized);
 * one StorageTargetList must still be refreshed by one thread at a time. */
int storage_target_probe(StorageTarget *target);
const StorageTarget *storage_targets_find(const StorageTargetList *list,uint32_t id);
/* Picks the target for a new install: preferred id when READY and large
 * enough, else internal, else the READY USB or extended storage target with most free space.
 * required_bytes 0 skips the space test. Index or -1 (ENOENT none ready,
 * ENOSPC none large enough). */
int storage_targets_default(const StorageTargetList *list,uint32_t preferred_id,uint64_t required_bytes);
/* Free bytes an install may use: free_bytes minus storage_target_reserve. storage_targets_default
 * compares required_bytes with this. */
uint64_t storage_target_usable(const StorageTarget *target);
/* Space kept free on a target: the console reserve on the internal drive (APP_PATHS_CONSOLE_RESERVE in
 * the native app, 0 elsewhere), STORAGE_EXT_RESERVE on /mnt/ext* (native app, 0 elsewhere), 0 on USB.
 * The setters override them (tests). */
uint64_t storage_target_reserve(const StorageTarget *target);
void storage_targets_set_internal_reserve(uint64_t bytes);
void storage_targets_set_ext_reserve(uint64_t bytes);
/* statfs on a path: free/total bytes and block size (any pointer may be NULL). 0 or -1+errno. */
int storage_space(const char *path,uint64_t *free_bytes,uint64_t *total_bytes,uint32_t *block_size);
int storage_space_fd(int fd,uint64_t *free_bytes,uint64_t *total_bytes,uint32_t *block_size);
/* UI text for STORAGE_STATUS_* (active language, UI thread only; never NULL). */
unsigned storage_status_key(int status);          /* catalogue key, any thread */
const char *storage_status_text(int status);

/* Naming rules (exFAT + Windows/Wine): forbidden <>:"/\|?*, control chars
 * (0x00-0x1F, 0x7F), trailing space/dot, ".", "..", reserved names CON PRN
 * AUX NUL COM1-9 LPT1-9 (also with an extension), invalid UTF-8, more than
 * 255 UTF-16 units per component. */
enum {
    STORAGE_NAME_OK=0,STORAGE_NAME_EMPTY,STORAGE_NAME_DOT,STORAGE_NAME_CHAR,STORAGE_NAME_CONTROL,
    STORAGE_NAME_TRAILING,STORAGE_NAME_RESERVED,STORAGE_NAME_TOO_LONG,STORAGE_NAME_UTF8,
    STORAGE_NAME_PATH_TOO_LONG,STORAGE_NAME_ABSOLUTE,STORAGE_NAME_COUNT
};
int storage_name_component_check(const char *name,size_t length);
/* Relative '/'-separated path: no leading/trailing/double '/', every component valid,
 * total length < STORAGE_PATH_MAX. Returns STORAGE_NAME_*. */
int storage_relative_path_check(const char *path);
unsigned storage_name_error_key(int code);        /* catalogue key, any thread; the text: UI thread only */
const char *storage_name_error_text(int code);
/* Name of a target in the active language ("Pamięć wewnętrzna" / "USB 1", mod.storage.target.*; "Dysk SSD M.2" /
 * "Pamięć rozszerzona", storage.ext.*; UI thread only): 0 or -1. */
int storage_target_label(const StorageTarget *target,char *out,size_t capacity);
/* Case-insensitive UTF-8 comparison with exFAT-like simple case folding
 * (ASCII, Latin-1, Latin Extended-A incl. Polish letters, basic Greek and
 * Cyrillic). Invalid bytes compare by value. <0, 0, >0. */
int storage_name_compare_fold(const char *a,const char *b);
/* FNV-1a hash of the folded name (consistent with compare_fold). */
uint32_t storage_name_hash_fold(const char *name);
#endif
