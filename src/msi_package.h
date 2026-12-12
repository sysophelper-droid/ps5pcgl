/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_MSI_PACKAGE_H
#define PS5PCGL_MSI_PACKAGE_H
/* Windows Installer packages (.msi) installed into a game's prefix WITHOUT running the installer (docs/MSI_PACKAGE.md, PEERS
 * 2026-11-16 item C38; the idea from Playden's msi_package.cpp, reimplemented): the console cannot start msiexec, so the
 * package is read the way "msiexec /i <package> ALLUSERS=1 /quiet" would install it on 64-bit Windows 7 and its files and
 * registry values are written by the app. Layers:
 *   OLE compound file (CFB v3/v4) over a file descriptor at an offset (a package a setup program carries as is);
 *   the installer database: string pool, _Columns, column-major tables;
 *   the install plan: Property, Directory, Feature/Condition/FeatureComponents, Component (+ condition), File, Media,
 *     MsiAssembly, Registry, Environment (PATH only), counted CustomAction/SelfReg;
 *   the install: files from embedded ("#name" Media cabinets: a stream of the package) or external cabinets (beside the
 *     package) and uncompressed source files, through libmspack (cab_view.c); registry values through runtime_prefix_reg_set.
 * Rules: nothing is overwritten (an existing file is kept, case-insensitive names like Windows); a DLL the target
 * system folder (windows/system32 = x64, windows/syswow64 = x86) would get while Wine has it as a builtin of that
 * architecture is left out (Wine keeps serving its own); per-user folders, GAC assemblies (MsiAssembly without
 * File_Application), custom actions, self-registration, multi-string values and HKEY_USERS are not done (counted); every
 * file is written atomically (temporary name in the target folder, fsync, rename), folders 0777, files 0666 (the runtime
 * title reads them). All buffers through memory_budget; every input has an explicit limit; nothing is logged. */
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define MSI_PACKAGE_MAX (1ull<<30)           /* bytes of one package (with its embedded cabinets) */
#define MSI_SECTORS_MAX (4u<<20)             /* FAT entries (sectors) of one compound file */
#define MSI_DIR_ENTRIES 16384u               /* directory entries (streams and storages) */
#define MSI_MINI_MAX (16u<<20)               /* the mini stream (all streams < cutoff) */
#define MSI_STREAM_MAX (16u<<20)             /* one table or string stream read into memory */
#define MSI_STRINGS_MAX (1u<<20)             /* string pool entries */
#define MSI_COLUMNS_MAX 4096u                /* _Columns rows */
#define MSI_TABLE_COLUMNS 32u                /* columns of one table */
#define MSI_ROWS_MAX 65536u                  /* rows of one table used */
#define MSI_FILES_MAX 20000u                 /* files of one plan */
#define MSI_REGISTRY_MAX 4096u               /* registry values of one plan */
#define MSI_CABINETS_MAX 64u                 /* cabinets of one plan */
#define MSI_PATH_MAX 512u                    /* a target path below drive_c */
#define MSI_TEXT_MAX 1024u                   /* a formatted value */
#define MSI_DEPTH_MAX 64u                    /* Directory and Feature parent chains */
#define MSI_CONDITION_DEPTH 32u              /* nesting of a condition (worker stacks are small) */
#define MSI_UNPACKED_MAX (2ull<<30)          /* bytes written by one install */
#define MSI_STREAM_NAME 72u

/* ---- compound file ---- */
typedef struct MsiCfb MsiCfb;
/* Opens the compound file at [base, base+size) of fd (fd stays the caller's). 0, -1 errno (EINVAL not a compound file or
 * damaged, EFBIG over the limits, ENOMEM). */
int msi_cfb_open(MsiCfb **out,int fd,off_t base,uint64_t size);
void msi_cfb_close(MsiCfb *cfb);
/* Streams: count, decoded name (MSI's packed names: "!File", "media1.cab"; other names as ASCII, '?' for the rest), size. */
unsigned msi_cfb_count(const MsiCfb *cfb);
const char *msi_cfb_name(const MsiCfb *cfb,unsigned index);
uint64_t msi_cfb_size(const MsiCfb *cfb,unsigned index);
/* Index of the stream named exactly name, or -1. */
int msi_cfb_find(const MsiCfb *cfb,const char *name);
/* The whole stream into a memory_budget buffer (*data, *size; free with memory_free), at most limit bytes. 0, -1 errno. */
int msi_cfb_read(const MsiCfb *cfb,unsigned index,size_t limit,unsigned char **data,size_t *size);
/* Absolute offset in fd of a stream whose sectors follow one another (a large cabinet's usually do): 0 and *offset, or -1
 * (not contiguous or a mini stream). */
int msi_cfb_extent(const MsiCfb *cfb,unsigned index,off_t *offset);
/* Copies the stream to path (created 0600, O_NOFOLLOW; removed on failure). 0, -1 errno. */
int msi_cfb_copy(const MsiCfb *cfb,unsigned index,const char *path);
/* fd holds a compound file header at base (signature, sector shift 9/12, mini shift 6). 1 yes, 0 no. */
int msi_cfb_header_at(int fd,off_t base);

/* ---- installer database ---- */
typedef struct MsiDb MsiDb;
int msi_db_open(MsiDb **out,int fd,off_t base,uint64_t size);
void msi_db_close(MsiDb *db);
const MsiCfb *msi_db_cfb(const MsiDb *db);
typedef struct { const char *name; unsigned count; unsigned rows; unsigned char width[MSI_TABLE_COLUMNS],string[MSI_TABLE_COLUMNS];
                 char column[MSI_TABLE_COLUMNS][64]; unsigned char *data; size_t size; const MsiDb *db; } MsiTable;
/* A table by name; a table the package lists without a stream (empty) or does not have at all: 0 with rows 0. -1 errno. */
int msi_table_read(const MsiDb *db,const char *name,MsiTable *table);
void msi_table_free(MsiTable *table);
int msi_table_column(const MsiTable *table,const char *name);   /* index or -1 */
/* A string cell: pointer into the pool (not terminated) and length; NULL for a null cell or a bad column. */
const char *msi_cell_text(const MsiTable *table,unsigned row,int column,size_t *length);
/* An integer cell: 1 and *value, 0 null (or a bad column). */
int msi_cell_int(const MsiTable *table,unsigned row,int column,long long *value);

/* ---- conditions ---- */
/* Property lookup for conditions and formatted text: the value (not terminated) and its length, NULL when unset. */
typedef const char *(*MsiPropertyFn)(void *context,const char *name,size_t name_length,size_t *length);
/* A Windows Installer condition ("VersionNT64", "NOT Installed AND (A = 1)", ~= case-insensitive, >< << >> substring
 * operators; Burn's version literals "v6.1" as 601, the form of VersionNT here); an empty condition is true. 1 true,
 * 0 false, -1 unparseable. */
int msi_condition(const char *text,size_t length,MsiPropertyFn property,void *context);

/* ---- the install ---- */
typedef struct {
    const char *prefix_dir;      /* the Wine prefix (system.reg, user.reg, drive_c) */
    const char *work_dir;        /* private folder for temporary copies (created) */
    const char *builtin32,*builtin64;   /* Wine's PE builtins (i386-windows, x86_64-windows) or NULL: not checked */
    const char *beside_dir;      /* folder of the package: external cabinets and uncompressed files (NULL: none) */
    unsigned flags;              /* MSI_INSTALL_* */
} MsiInstallOptions;
enum { MSI_INSTALL_DRY_RUN=1u };  /* plan only: nothing written */
typedef struct {
    unsigned files,kept,builtin,size_mismatch,registry,keys,cabinets;           /* written / already there / left out */
    unsigned skipped_files,per_user_files,assembly_files,unsupported_files;    /* not installable by the plan */
    unsigned skipped_registry,custom_actions,self_reg,path_entries;
    unsigned planned_files; uint64_t planned_bytes,written_bytes; int error;
} MsiInstallReport;
/* The written target paths of an install (relative to drive_c, '\n' separated), for the caller's stamp; NULL to ignore. */
typedef struct { char *text; size_t size,capacity; } MsiTargetList;
/* Installs the package at [offset, offset+size) of path (size 0: to the end of the file). 0 installed (all files there or
 * written, registry merged), -1 errno (EINVAL not a package / damaged, ENOENT a cabinet missing, EFBIG over a limit,
 * ENOSPC, EIO a file the cabinets do not hold whole). Files already written stay (a later run keeps them). */
int msi_package_install(const char *path,off_t offset,uint64_t size,const MsiInstallOptions *options,MsiInstallReport *report,
                        MsiTargetList *targets);
/* The package's ProductCode, ProductName and ProductVersion (Property table), for diagnostics-free identity. 0, -1 errno. */
int msi_package_product(const char *path,off_t offset,uint64_t size,char code[40],char version[32]);
/* drive_c/<rel> of the prefix is a regular file (names matched without case): 1 yes, 0 no. For a caller's stamp check. */
int msi_target_exists(const char *prefix_dir,const char *rel);
/* The package plan has at least one installable file (used to tell a package a setup program carries from other
 * compound files in it). 1 yes, 0 no. */
int msi_package_has_files(int fd,off_t offset,uint64_t size);
#endif
