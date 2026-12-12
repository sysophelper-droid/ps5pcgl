/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(payload): Host-side link stub for AppContent imports (never deployed) | Zaślepka linkera dla importów AppContent po stronie hosta (nie wdrażana)
 * LINK METADATA ONLY. Built as a host-side ELF import stub, never deployed.
 * The PS5 executable imports the real system implementations by NID.
 */
#include <stdint.h>
int sceAppContentDownloadDataGetAvailableSpaceKb(const void *mount,uint64_t *kb)
{ (void)mount;(void)kb;return -78; }
int sceAppContentInitialize(const void *input,void *output)
{ (void)input;(void)output;return -78; }
