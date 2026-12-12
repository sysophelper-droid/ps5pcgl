/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LIBRARY_SORT_H
#define PS5PCGL_LIBRARY_SORT_H
#include "contract.h"
/* APPID is retained for low-level diagnostics; the product uses four modes. */
enum { SORT_APPID, SORT_NAME_ASC, SORT_NAME_DESC, SORT_TIME_ASC, SORT_TIME_DESC, SORT_COUNT };
const char *library_sort_label(int mode);
int library_sort_order(const ContractApp *apps,uint32_t count,int mode,uint32_t *order,uint32_t *scratch);
#endif
