/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test-only interposition. Include system declarations before the macros. */
#pragma once
#include <dirent.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
extern unsigned cut_after;
extern atomic_int *cancel_hash;
extern int fail_exe_open;
ssize_t test_read(int,void *,size_t);
extern int tracked;
int test_openat(int,const char *,int,...);
int test_unlinkat(int,const char *,int);
int test_fstatat(int,const char *,struct stat *,int);
int test_fstat(int,struct stat *);
int test_mkdirat(int,const char *,mode_t);
int test_renameat(int,const char *,int,const char *);
int test_close(int);
int test_closedir(DIR *);
DIR *test_opendir(const char *);
int test_mkdir(const char *,mode_t);
int test_open(const char *,int,...);
ssize_t test_write(int,const void *,size_t);
ssize_t test_pwrite(int,const void *,size_t,off_t);
int test_fsync(int);
#ifdef SO_INTERPOSE
#define openat test_openat
#define unlinkat test_unlinkat
#define fstatat test_fstatat
#define fstat test_fstat
#define mkdirat test_mkdirat
#define renameat test_renameat
#define close test_close
#define closedir test_closedir
#define opendir test_opendir
#define mkdir test_mkdir
#define open test_open
#define read test_read
#define write test_write
#define pwrite test_pwrite
#define fsync test_fsync
#endif
