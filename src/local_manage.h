/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LOCAL_MANAGE_H
#define PS5PCGL_LOCAL_MANAGE_H
/* File work of the local-game jobs (docs/LOCAL_GAMES.md section 11): copy with a per-file read-back check, removal that never
 * follows links, the staging and trash folders. Run only by the download manager's thread on the player's explicit action
 * ("Kopiuj na konsolę", "Przenieś…", "Usuń grę…"). Pure file IO, no threads; names and paths are never logged. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define LOCAL_MANAGE_DEPTH_MAX 32u         /* directory levels below a game folder (a copy must be complete) */
#define LOCAL_MANAGE_ENTRIES_MAX 200000u   /* files + folders of one game */
#define LOCAL_MANAGE_BUFFER (1024u*1024u)  /* copy/verify buffer (memory_alloc) */
/* Staging and trash live in a launcher-owned folder on the games root's file system (download manager: the private local
 * folder on /data, <mount>/<launcher folder> on a drive), never in a drive's shared <mount>/Games. */
#define LOCAL_MANAGE_STAGING ".ps5pcgl-copy-"   /* <temp>/.ps5pcgl-copy-<id>: a copy before its check (scan skips '.') */
#define LOCAL_MANAGE_TRASH ".ps5pcgl-trash-"    /* <temp>/.ps5pcgl-trash-<id>: a game being removed */
typedef struct {uint64_t bytes;uint32_t files,dirs;} LocalTreeStats;
typedef void (*LocalManageProgress)(void *ctx,uint64_t done,uint64_t total);
/* Size of a game folder. 0; -1 errno: ELOOP (a symbolic link inside: never copied), E2BIG (over the limits), ENOTDIR,
 * ECANCELED, IO errors. dir itself must be a real directory (lstat). */
int local_manage_measure(const char *dir,LocalTreeStats *out,atomic_int *cancel);
/* Copies src into dst (must not exist; created 0777 like APP_PATH_LOCAL so FTP can manage it). Every file: written, fsync'd,
 * read back and compared by size and SHA-256 with what was read from src. progress (may be NULL) gets the copied bytes of
 * total->bytes. On any failure or cancel dst is removed again. 0; -1 errno (EEXIST dst exists, ECANCELED, EIO mismatch
 * after the read-back, ENOSPC, ELOOP/E2BIG as measure). */
int local_manage_copy(const char *src,const char *dst,const LocalTreeStats *total,LocalManageProgress progress,void *ctx,atomic_int *cancel);
/* Removes dir and everything below it; links are unlinked, never followed; dir itself must be a real directory. cancel
 * may be NULL (removal of a folder already moved to the trash is not interrupted). 0 or -1 errno. */
int local_manage_remove(const char *dir,atomic_int *cancel);
/* <root>/<folder> when folder is one plain path component (not "", ".", "..", no '/', no NUL) and fits; 0 or -1 EINVAL/ENAMETOOLONG. */
int local_manage_join(const char *root,const char *folder,char *out,size_t capacity);
/* 1 when dir is exactly <root>/<one component> for one of roots[count] and lstat shows a real directory (no link). */
int local_manage_inside(const char *dir,const char *const *roots,unsigned count);
/* Staging/trash folder of a game id in root. 0 or -1. */
int local_manage_temp(const char *root,const char *prefix,uint32_t id,char *out,size_t capacity);
/* Removes leftovers of root named exactly as local_manage_temp names them (.ps5pcgl-copy-<8 hex>, .ps5pcgl-trash-<8 hex>);
 * root must be a launcher-owned folder. Number removed, -1 errno (no root). */
int local_manage_cleanup(const char *root);
#endif
