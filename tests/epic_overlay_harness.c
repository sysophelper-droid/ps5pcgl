/* SPDX-License-Identifier: GPL-3.0-or-later */
/* epic_overlay_ensure against the fake Epic API/CDN of tests/test_epic_install.py (tests/test_epic_overlay.py).
 * Commands: connect <port> | ensure <dir> <token> | age <dir> | installed <dir>. One JSON line each. */
#include "epic_overlay.h"
#include "memory_budget.h"
#include "steam_transport.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void diag_emit(int event, int result, int error) { (void)event; (void)result; (void)error; }
int main(int argc, char **argv)
{
    atomic_int cancel; atomic_init(&cancel, 0);
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "connect") && i + 1 < argc) { steam_test_connect_override("127.0.0.1", (unsigned)atoi(argv[++i])); printf("{\"cmd\":\"connect\"}\n"); }
        else if (!strcmp(argv[i], "ensure") && i + 2 < argc) { int rc = epic_overlay_ensure(argv[i + 1], argv[i + 2], &cancel); i += 2; printf("{\"cmd\":\"ensure\",\"rc\":%d}\n", rc); }
        else if (!strcmp(argv[i], "age") && i + 1 < argc) {
            char p[2048]; snprintf(p, sizeof(p), "%s/.ps5steam/overlay-check", argv[++i]); FILE *f = fopen(p, "w"); if (f) { fputs("1\n", f); fclose(f); }
            printf("{\"cmd\":\"age\"}\n"); }
        else if (!strcmp(argv[i], "installed") && i + 1 < argc) { char b[128]; int rc = epic_overlay_installed(argv[++i], b, sizeof(b)); printf("{\"cmd\":\"installed\",\"rc\":%d,\"build\":\"%s\"}\n", rc, b); }
        fflush(stdout);
    }
    MemoryStats m; memory_stats(&m); fprintf(stderr, "{\"managed_end\":%llu}\n", (unsigned long long)m.current);
    return 0;
}
