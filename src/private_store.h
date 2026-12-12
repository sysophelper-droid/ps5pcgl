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
#endif
