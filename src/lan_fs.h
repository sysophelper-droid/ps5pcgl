/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LAN_FS_H
#define PS5PCGL_LAN_FS_H
#include "storage_targets.h"
#include <dirent.h>
#include <stdatomic.h>
#include <sys/stat.h>

#define LAN_FS_NAME_MAX 120u
#define LAN_FS_REL_MAX 512u
#define LAN_FS_DEPTH_MAX 16u
#define LAN_FS_TREE_MAX (LAN_FS_NAME_MAX+LAN_FS_REL_MAX+1u)
#define LAN_FS_IMPORT_DIR "ps5pcgl-import"
#define LAN_FS_PART ".pcgl-part"
#define LAN_FS_TEMP_PREFIX ".pcgl-upload-"
#define LAN_FS_RECOVER_PREFIX ".pcgl-upload-v2-"
#define LAN_FS_SLACK (64ull*1024u*1024u)
#define LAN_FS_WALK_MAX 32768u

typedef struct {uint64_t dev,ino;} LanFsNode;
typedef struct {LanFsNode node;uint64_t size;struct timespec mtime;} LanFsStamp;
typedef enum {LAN_FS_METADATA_EXACT,LAN_FS_METADATA_SECONDS,LAN_FS_METADATA_FAT} LanFsMetadata;
int lan_fs_name_check(const char *,size_t);
int lan_fs_path_check(const char *);
int lan_fs_visible_name(int games,const char *,size_t);
int lan_fs_tree_path(int games,const char *);
int lan_fs_game_destination(const char *);
int lan_fs_links_ok(uint64_t);
int lan_fs_entry(int dir,uint64_t dev,const char *,struct stat *);
int lan_fs_library(const atomic_int *,const StorageTarget *,int mount,const char *local_dir);
int lan_fs_folder_ok(const char *);
int lan_fs_stopped(const atomic_int *);
void lan_fs_close(int);
LanFsNode lan_fs_node(const struct stat *);
int lan_fs_same(LanFsNode,LanFsNode);
LanFsMetadata lan_fs_metadata(const StorageTarget *);
LanFsMetadata lan_fs_coarse_metadata(const StorageTarget *);
LanFsStamp lan_fs_stamp(const struct stat *);
int lan_fs_same_stamp(LanFsStamp,LanFsStamp,LanFsMetadata);
int lan_fs_same_file(int,const char *,LanFsNode);
int lan_fs_same_staged(const StorageTarget *,int,const char *,const struct stat *);
int lan_fs_identify(int,LanFsNode *);
int lan_fs_openat(int,const char *,int,mode_t);
int lan_fs_mkdirat(int,const char *,mode_t);
int lan_fs_statat(int,const char *,struct stat *);
int lan_fs_unlinkat(int,const char *,int);
int lan_fs_dir_at(int,const char *,uint64_t);
int lan_fs_absolute_dir(const atomic_int *,const char *,int *);
DIR *lan_fs_read_dir(int,uint64_t);
struct dirent *lan_fs_next_entry(const atomic_int *,DIR *,unsigned *);
/* Read-only check of the path used by both import servers, without starting either. */
void lan_fs_diagnose(const atomic_int *stop,const StorageTargetList *targets,const char *internal_parent);
int lan_fs_mount(const atomic_int *,StorageTarget *);
int lan_fs_current_mount(const atomic_int *,const StorageTarget *,int);
int lan_fs_import_base(const atomic_int *,const StorageTarget *,int,const char *);
int lan_fs_games_root(const atomic_int *,int,uint64_t,char [256]);
int lan_fs_absent(int,const char *);
int lan_fs_space(const atomic_int *,const StorageTarget *,int,unsigned,uint64_t,uint64_t *);
int lan_fs_require_space(const atomic_int *,const StorageTarget *,int,uint64_t,unsigned,uint64_t);
/* On publication, transfers cleanup ownership away from the caller. Startup retries a staging unlink that fails. */
int lan_fs_publish_file(const atomic_int *,const StorageTarget *,int,const char *,int,const char *,
                        const struct stat *,struct stat *,int *owns_temp);
int lan_fs_rename(const atomic_int *,int,const char *,int,const char *);
/* Local editor only, under the writer lock. Both regular files must still match. */
int lan_fs_replace(int,const char *,LanFsStamp,const char *,LanFsStamp);
/* Serialize LAN writers, including HTTP import validation and publication. */
int lan_fs_try_write(void);
void lan_fs_begin_write(void);
void lan_fs_end_write(void);
#ifdef LAN_WEB_TEST
void lan_fs_test_publish(LanFsMetadata,int fail_unlink);
#endif
#endif
