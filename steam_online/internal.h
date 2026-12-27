/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_ONLINE_INTERNAL_H
#define PS5PCGL_ONLINE_INTERNAL_H
#include "online.h"
#include "host/core/client_build.h"
int so_pe_read(const unsigned char *,size_t,unsigned,ShcSlots *);
int so_resolve(int,int,ShcSlots *,atomic_int *);
#include "game_id.h"
#include "memory_budget.h"
#include "steam_native_internal.h"
#include "steam_vdf.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#define SO_APPS "drive_c/Program Files (x86)/Steam/steamapps"
#define SO_SESSION "drive_c/ps5pcgl"
#define SO_PATH 1024
int so_part(const char *);
int so_dir(int base,const char *path,int create);
int so_root(const char *trusted);
int so_file(int dir,const char *name);
int so_write(int fd,const void *data,size_t n);
int so_game_atomic(int dir,const char *name,const void *data,size_t n);
int so_atomic(int dir,const char *name,const void *data,size_t n);
int so_remove(int dir,const char *name);
int so_tree(int dir,const char *name,unsigned depth);
int so_hash(int dir,const char *name,char hex[65]);
int so_hash_cancel(int dir,const char *name,char hex[65],atomic_int *cancel);
/* SO_OFF checks every binary during preflight. A launch mode rechecks its host and loaded DLLs. */
int so_client_verify(const char *parent,SoClient *,unsigned mode,atomic_int *cancel);
int so_prune_parts(int dir,const char *prefix,const char (*keep)[41],unsigned count,atomic_int *cancel);
int so_number(const char *,uint64_t *);
int so_partial(int dir,const char *name,uint64_t bytes,uint64_t *have);
int so_range(const char *host,const char *path,uint64_t bytes,int fd,atomic_int *,SoProgress,void *);
int so_plan(RuntimeLaunchSpec *,const SoLaunch *);
int so_social(const SoFriends *,uint64_t,uint32_t,const SoSocial *,char *,size_t);
static inline int so_person(uint64_t id){return (id>>52)==0x11 && (uint32_t)id!=0;}
static inline int so_stop(atomic_int *flag){return flag && atomic_load(flag);}
#endif
