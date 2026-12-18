/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_TEST_TRACKED_AT_H
#define PS5PCGL_TEST_TRACKED_AT_H
#include <fcntl.h>
#include <sys/stat.h>
int tracked_fstatat(int dir,const char *name,struct stat *st,int flags);
#define fstatat tracked_fstatat
int tracked_openat(int dir,const char *name,int flags,...);
#define openat tracked_openat
#endif
