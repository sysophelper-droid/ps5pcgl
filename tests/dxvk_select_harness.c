/* SPDX-License-Identifier: GPL-3.0-or-later
 * Harness for src/dxvk_select.c (C37): apply <runtime> <template> <prefix> <thin 0|1> <want 0|3> -> one JSON line. */
#include "dxvk_select.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc,char **argv){
    if(argc==7&&!strcmp(argv[1],"apply")){
        DxvkSelectReport r;int rc=dxvk_select_apply(argv[2],argv[3],argv[4],atoi(argv[5]),atoi(argv[6]),&r);
        printf("{\"rc\":%d,\"errno\":%d,\"copied\":%u,\"removed\":%u,\"kept\":%u,\"foreign\":%u}\n",rc,rc<0?errno:0,r.copied,r.removed,r.kept,r.foreign);return 0;}
    return 2;}
