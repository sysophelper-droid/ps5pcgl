/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(platform): Pinned cJSON compiled with the contract nesting limit | Przypięty cJSON skompilowany z limitem zagnieżdżenia kontraktu
 * cJSON itself retains its MIT license and copyright in third_party/cjson/. */
#include "contract_limits.h"
#define CJSON_NESTING_LIMIT CONTRACT_MAX_DEPTH
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#if __has_warning("-Wunreachable-code-generic-assoc")
/* The pinned FreeBSD math.h lists qualified _Generic associations. */
#pragma clang diagnostic ignored "-Wunreachable-code-generic-assoc"
#endif
#endif
#include "../third_party/cjson/cJSON.c"
#ifdef __clang__
#pragma clang diagnostic pop
#endif
