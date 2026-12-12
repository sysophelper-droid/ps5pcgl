/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_EPIC_OVERLAY_H
#define PS5PCGL_EPIC_OVERLAY_H
/* Epic Online Services overlay (docs/EPIC_LAUNCH.md "Nakładka EOS"), as Legendary's "eos-overlay install"
 * (legendary/lfs/eos.py, core.py prepare_overlay_install): the overlay is an Epic app downloaded with the account's
 * launcher token into one shared folder; every Epic prefix points at it with HKCU\Software\Epic Games\EOS "OverlayPath"
 * (runtime_prefix_eos_overlay). Without it, EOS games (art of rally, console 2026-10-26) stop with "Missing overlay DLL"
 * until the box is dismissed. Blocking (prepare thread); nothing is logged here (results are codes). */
#include <stdatomic.h>
#include <stddef.h>
#define EPIC_OVERLAY_APP "98bc04bc842e4906993fd6d6644ffb8d"
#define EPIC_OVERLAY_NAMESPACE "302e5ede476149b1bc3e4fe6ae45e50e"
#define EPIC_OVERLAY_CATALOG "cc15684f44d849e89e9bf4cec0508b68"
#define EPIC_OVERLAY_DLL "EOSOVH-Win64-Shipping.dll"     /* Legendary is_overlay_install() */
#define EPIC_OVERLAY_DIR "epic-overlay"                   /* under the private root */
#define EPIC_OVERLAY_CHECK_S (24u*3600u)                  /* update check at most daily (as Legendary) */
/* 1 when dir holds an installed overlay (its DLL and the stored manifest). build (may be NULL): installed build version. */
int epic_overlay_installed(const char *dir,char *build,size_t capacity);
/* Installs or updates the overlay in dir (created 0777: the runtime title reads it) when it is missing, or when the daily
 * check finds a new build. 0 ready (installed and current or checked recently), 1 installed but the check/update failed
 * (the old build stays usable), <0 -EPIC_INSTALL_* when there is no usable overlay. */
int epic_overlay_ensure(const char *dir,const char *token,atomic_int *cancel);
#endif
