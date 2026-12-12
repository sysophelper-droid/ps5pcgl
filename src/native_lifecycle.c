/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Native app exit through the shell (sceSystemServiceLoadExec) | Natywne zamknięcie aplikacji przez powłokę systemu (sceSystemServiceLoadExec) */
#ifdef PS5PCGL_NATIVE_APP
#include <stddef.h>
#include <unistd.h>
int sceSystemServiceLoadExec(const char *, const char **);

/* Native folder apps must ask the shell to close them. Returning through the
 * platform CRT is reported as a crash in this launch context. */
void catchReturnFromMain(int status)
{
    (void)status;
    (void)sceSystemServiceLoadExec("exit", NULL);
    for (;;)
        sleep(1);
}
#endif
