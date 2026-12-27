/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-only integration fault injection. No special code paths in the app. */
#pragma once
#include <assert.h>
#include "../steam_online/tests/fs_shim.h"
#undef read /* libmspack has a read field. Hash cancellation is tested in the standalone suite. */
#undef fstatat
#undef renameat
#undef fsync
#include <sys/stat.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
int fixture_fstatat(int,const char *,struct stat *,int);
int fixture_renameat(int,const char *,int,const char *);
int fixture_fsync(int);
int fixture_finish_race(void);
extern int fixture_links,fixture_load,fixture_race,fixture_sync,fixture_expect_warning;
#define fstatat fixture_fstatat
#define renameat fixture_renameat
#define fsync fixture_fsync
