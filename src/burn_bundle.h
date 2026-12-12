/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_BURN_BUNDLE_H
#define PS5PCGL_BURN_BUNDLE_H
/* WiX Burn bundles (a setup .exe such as a redistributable's "Setup.exe") read without running them (docs/MSI_PACKAGE.md,
 * PEERS 2026-11-16 item C38; the idea from Playden's burn_bundle.cpp, reimplemented): the PE section ".wixburn" locates
 * the UX container (an MS Cabinet whose file "0" is the bundle manifest, BurnManifest XML) and the attached containers
 * (cabinets holding the packages' payloads by their SourcePath). Without a usable section the cabinets in the file are
 * scanned and the first whose "0" is a manifest is the UX container. The bundle's MsiPackage entries whose InstallCondition
 * is not false (msi_condition with the properties of 64-bit Windows 7; an unparseable condition does not keep a package
 * out) are unpacked, each .msi with its other payloads (external cabinets) beside it, into a private folder and handed to
 * a callback (redist_install.c installs them with msi_package.c). Payloads are found by the manifest's ids, never by
 * position, and each must be the size the manifest lists; an "external" payload is taken from beside the bundle.
 * ExePackage/MspPackage/MsuPackage entries are counted, never run. All buffers through memory_budget; nothing is logged. */
#include <stddef.h>
#include <stdint.h>

#define BURN_MANIFEST_MAX (4u<<20)     /* bytes of the manifest */
#define BURN_CONTAINERS_MAX 64u
#define BURN_PAYLOADS_MAX 4096u
#define BURN_PACKAGES_MAX 128u
#define BURN_PACKAGE_PAYLOADS 64u      /* payloads of one package */
#define BURN_BUNDLE_MAX (1ull<<30)     /* bytes of a bundle looked at */
#define BURN_PAYLOAD_MAX (512ull<<20)  /* one payload unpacked */

typedef struct { unsigned containers,packages,msi_packages,other_packages,skipped,delivered; int error; } BurnReport;
/* The bundle: 1 a WiX Burn bundle with cabinet containers (".wixburn" section), 0 not, -1 errno. */
int burn_bundle_detect(const char *path);
/* One unpacked package: msi = the .msi, dir = its folder (other payloads beside it), id = the package's Id (manifest text,
 * printable ASCII). Return non-zero to stop. */
typedef int (*BurnPackageFn)(void *context,const char *msi,const char *dir,const char *id);
/* Unpacks the bundle's MSI packages one at a time into work_dir/burnN/ (removed after fn returns) and calls fn for each.
 * Returns packages handed to fn, or -1 errno (EINVAL not a readable bundle, EFBIG over a limit). */
int burn_bundle_packages(const char *bundle,const char *work_dir,BurnPackageFn fn,void *context,BurnReport *report);
#endif
