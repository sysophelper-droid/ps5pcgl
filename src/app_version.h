/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_APP_VERSION_H
#define PS5PCGL_APP_VERSION_H
/* App version (docs/VERSIONING.md): the semantic version from the VERSION file and the build ID (hash of the sources),
 * both written by scripts/ps5.py into build/build_info.h. Host tests without a build see "0.0.0-dev" / "host". */
#if defined(__has_include)
#if __has_include("build_info.h")
#include "build_info.h"
#endif
#endif
#ifndef PS5PCGL_VERSION
#define PS5PCGL_VERSION "0.0.0-dev"
#endif
#ifndef PS5PCGL_BUILD_ID
#define PS5PCGL_BUILD_ID "host"
#endif
#endif
