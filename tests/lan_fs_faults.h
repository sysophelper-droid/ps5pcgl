/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Interpose only in the checked-path host suite. Keep real multiple links. */
#include <dirent.h>
#include <sys/stat.h>
int test_lstat(const char *,struct stat *);
int test_fstat(int,struct stat *);
DIR *test_fdopendir(int);
struct dirent *test_readdir(DIR *);
#define lstat test_lstat
#define fstat test_fstat
#define fdopendir test_fdopendir
#define readdir test_readdir
