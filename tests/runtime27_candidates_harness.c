/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for runtime 0.2.0-ps5steam.27 (tests/test_runtime27.py, ASan/UBSan): the fork's
 * pw_prx_elf_kernel_candidates (src/pw_prx_elf.c, fork 0097) - which handles pw_child.elf tries for ntdll's libkernel
 * imports - on module lists shaped like an elfldr process's. Prints key=value lines, numbers only. */
#include "src/pw_prx_elf.h"
#include <stdio.h>

static void show(const char *label, const char *const *names, const int32_t *handles, uint32_t count)
{
    static const int32_t fixed[] = { 0x1, 0x2001 };   /* the payload SDK's, the title's (native/pw_prx_elf_ps5.c) */
    PwPrxElfCandidate out[PW_PRX_ELF_KERNEL_CANDIDATES];
    uint32_t n = pw_prx_elf_kernel_candidates(names, handles, count, fixed, 2, out, PW_PRX_ELF_KERNEL_CANDIDATES);
    printf("%s=%u", label, n);
    for (uint32_t i = 0; i < n; i++) printf(" %#x/%d", (unsigned)out[i].handle, out[i].from);
    printf("\n");
}

int main(void)
{
    /* .26 kept the first "libkernel*" only (here libkernel_sys 0x30); .27 tries all, then 0x1 and 0x2001 */
    static const char *const elfldr[] = { "libkernel_sys", "libSceLibcInternal", "libkernel", "libkernel_web",
                                          "libSceSysmodule" };
    static const int32_t elfldr_handles[] = { 0x30, 0x2, 0x1, 0x31, 0x40 };
    static const char *const none[] = { "libSceLibcInternal", "libSceSysmodule" };
    static const int32_t none_handles[] = { 0x2, 0x40 };
    static const char *const many[] = { "libkernel", "libkernel_a", "libkernel_b", "libkernel_c", "libkernel_d",
                                        "libkernel_e", "libkernel_f", "libkernel_g", "libkernel_h" };
    static const int32_t many_handles[] = { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18 };
    static const char *const unnamed[] = { NULL, "libkernel", "libkernel" };
    static const int32_t unnamed_handles[] = { 0x50, -1, 0x2001 };

    printf("capacity=%d\n", PW_PRX_ELF_KERNEL_CANDIDATES);
    show("elfldr", elfldr, elfldr_handles, 5);
    show("none", none, none_handles, 2);
    show("empty", NULL, NULL, 0);
    show("many", many, many_handles, 9);
    show("unnamed", unnamed, unnamed_handles, 3);
    return 0;
}
