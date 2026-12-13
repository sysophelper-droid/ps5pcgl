/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PRIVATE_STORE_H
#define PS5PCGL_PRIVATE_STORE_H
#include <stddef.h>
#include <stdint.h>
typedef struct {char directory[1024];int directory_fd,lock_fd;unsigned owner;} PrivateStore;
int private_store_open(PrivateStore *,const char *directory,const char *lock_name);
void private_store_close(PrivateStore *);
/* 0 read, 1 absent, -1 unsafe/invalid/IO. Never follow links. */
int private_store_read(PrivateStore *,const char *name,void *,size_t capacity,size_t *size);
/* Atomic, read-back verified replacement, with fsync before publication. */
int private_store_write(PrivateStore *,const char *name,const void *,size_t size);
int private_store_remove(PrivateStore *,const char *name);
/* Identity of a stored file (the same checks as a read): inode, modification time, size. Every write replaces the file
 * (a new inode, a new time), so a binding to it breaks on any rewrite - also by an older app. 0 found, 1 absent, -1 else. */
typedef struct {uint64_t inode;int64_t mtime_s;uint32_t mtime_ns;uint64_t size;} PrivateStoreIdentity;
int private_store_identity(PrivateStore *,const char *name,PrivateStoreIdentity *out);
#endif
