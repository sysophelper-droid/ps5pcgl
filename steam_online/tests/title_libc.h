/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Compile the channel against the title's file API. Host headers may
 * declare these functions but the title has no provider for any of them. */
#pragma once
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#pragma GCC poison openat unlinkat renameat mkdirat fstatat fchmodat readlinkat symlinkat linkat
