/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test-only interposition. Include system declarations before the macros. */
#pragma once
#include <dirent.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
extern unsigned cut_after;
extern atomic_int *cancel_hash;
extern int fail_exe_open;
ssize_t test_read(int,void *,size_t);
extern int shim_tracked,shim_symlink_errno;
int test_symlink(const char *,const char *);
int test_link(const char *,const char *);
ssize_t test_readlink(const char *,char *,size_t);
int test_access(const char *,int);
int test_statvfs(const char *,struct statvfs *);
int test_fstatvfs(int,struct statvfs *);
int test_futimens(int,const struct timespec *);
int test_utimensat(int,const char *,const struct timespec *,int);
int test_posix_fallocate(int,off_t,off_t);
int test_fchmodat(int,const char *,mode_t,int);
int test_fchmod(int,mode_t);
int test_chmod(const char *,mode_t);
int test_stat(const char *,struct stat *);
int test_lstat(const char *,struct stat *);
int test_unlink(const char *);
int test_rename(const char *,const char *);
DIR *test_fdopendir(int);
int test_dup(int);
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
#define symlink test_symlink
#define link(a,b) test_link(a,b)
#define readlink test_readlink
#define access(a,b) test_access(a,b)
#define statvfs(a,b) test_statvfs(a,b)
#define fstatvfs test_fstatvfs
#define futimens test_futimens
#define utimensat test_utimensat
#define posix_fallocate test_posix_fallocate
#define fchmodat test_fchmodat
#define fchmod test_fchmod
#define chmod test_chmod
#define stat(a,b) test_stat(a,b)
#define lstat test_lstat
#define unlink test_unlink
#define rename test_rename
#define fdopendir test_fdopendir
#define dup test_dup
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
