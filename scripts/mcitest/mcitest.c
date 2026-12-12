/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * mcitest.exe - runtime 0.2.0-ps5steam.7 (docs/RUNTIME_07.md, Wine patch 0923): MCI AVI with an AVI whose main header
 * counts more frames (dwTotalFrames) than its video stream and index hold, as A.D. 2044's INTRO0.AVI. The game asks
 * MCI_STATUS_LENGTH and plays MCI_FROM 0 MCI_TO <length>; Wine 490f6d5 answers the length from dwTotalFrames and refused
 * the play with MCIERR_OUTOFRANGE (0x11a). Prints one line per check, "mcitest ok" or "mcitest FAILED", exit 0/1.
 *   mcitest.exe FILE.avi FRAMES TOTAL
 * Checks: open; status length = TOTAL; seek to TOTAL (MCI_TEST) and step to TOTAL (MCI_TEST) accepted; play from 0 to
 * TOTAL accepted (asynchronous, as the game, then stopped) and waited; seek/step/play to TOTAL + 1 still
 * MCIERR_OUTOFRANGE; play to FRAMES accepted. Needs a window: under a host Wine, Graphics = null.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <digitalv.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void note(const char *what, DWORD got)
{
    printf("%-40s %#lx (not checked)\n", what, (unsigned long)got);
}

static void check(const char *what, DWORD got, DWORD want)
{
    printf("%-40s %#lx (want %#lx)%s\n", what, (unsigned long)got, (unsigned long)want, got == want ? "" : "  <-- FAILED");
    if (got != want) failures++;
}

int main(int argc, char **argv)
{
    MCI_DGV_OPEN_PARMSA open = { 0 };
    MCI_STATUS_PARMS status = { 0 };
    MCI_SEEK_PARMS seek = { 0 };
    MCI_DGV_STEP_PARMS step = { 0 };
    MCI_PLAY_PARMS play = { 0 };
    MCI_GENERIC_PARMS generic = { 0 };
    MCI_SET_PARMS set = { 0 };
    DWORD rc, frames, total;
    UINT id;

    if (argc < 4) { fprintf(stderr, "usage: mcitest FILE.avi FRAMES TOTAL\n"); return 2; }
    frames = (DWORD)strtoul(argv[2], NULL, 10);
    total = (DWORD)strtoul(argv[3], NULL, 10);
    open.lpstrDeviceType = "avivideo";
    open.lpstrElementName = argv[1];
    rc = mciSendCommandA(0, MCI_OPEN, MCI_OPEN_TYPE | MCI_OPEN_ELEMENT | MCI_WAIT, (DWORD_PTR)&open);
    check("open", rc, 0);
    if (rc) { puts("mcitest FAILED"); return 1; }
    id = open.wDeviceID;
    set.dwTimeFormat = MCI_FORMAT_FRAMES;
    check("set time format frames", mciSendCommandA(id, MCI_SET, MCI_SET_TIME_FORMAT | MCI_WAIT, (DWORD_PTR)&set), 0);
    status.dwItem = MCI_STATUS_LENGTH;
    check("status length", mciSendCommandA(id, MCI_STATUS, MCI_STATUS_ITEM | MCI_WAIT, (DWORD_PTR)&status), 0);
    check("  length", (DWORD)status.dwReturn, total);
    seek.dwTo = total;
    check("seek to length (test)", mciSendCommandA(id, MCI_SEEK, MCI_TO | MCI_TEST | MCI_WAIT, (DWORD_PTR)&seek), 0);
    seek.dwTo = total + 1;
    check("seek to length + 1 (test)", mciSendCommandA(id, MCI_SEEK, MCI_TO | MCI_TEST | MCI_WAIT, (DWORD_PTR)&seek),
          MCIERR_OUTOFRANGE);
    seek.dwTo = frames - 1;
    check("seek to the last indexed frame", mciSendCommandA(id, MCI_SEEK, MCI_TO | MCI_WAIT, (DWORD_PTR)&seek), 0);
    step.dwFrames = total - (frames - 1);
    check("step to length (test)", mciSendCommandA(id, MCI_STEP, MCI_DGV_STEP_FRAMES | MCI_TEST | MCI_WAIT,
                                                    (DWORD_PTR)&step), 0);
    step.dwFrames = total - (frames - 1) + 1;
    check("step to length + 1 (test)", mciSendCommandA(id, MCI_STEP, MCI_DGV_STEP_FRAMES | MCI_TEST | MCI_WAIT,
                                                        (DWORD_PTR)&step), MCIERR_OUTOFRANGE);
    play.dwFrom = 0;
    play.dwTo = total + 1;
    check("play 0 to length + 1", mciSendCommandA(id, MCI_PLAY, MCI_FROM | MCI_TO, (DWORD_PTR)&play), MCIERR_OUTOFRANGE);
    play.dwTo = total;
    check("play 0 to length (the game's call)", mciSendCommandA(id, MCI_PLAY, MCI_FROM | MCI_TO, (DWORD_PTR)&play), 0);
    Sleep(300);
    note("stop", mciSendCommandA(id, MCI_STOP, MCI_WAIT, (DWORD_PTR)&generic));
    play.dwTo = frames;
    check("play 0 to the indexed frames, waiting", mciSendCommandA(id, MCI_PLAY, MCI_FROM | MCI_TO | MCI_WAIT,
                                                                    (DWORD_PTR)&play), 0);
    play.dwTo = total;
    check("play 0 to length, waiting", mciSendCommandA(id, MCI_PLAY, MCI_FROM | MCI_TO | MCI_WAIT, (DWORD_PTR)&play), 0);
    check("close", mciSendCommandA(id, MCI_CLOSE, MCI_WAIT, (DWORD_PTR)&generic), 0);
    puts(failures ? "mcitest FAILED" : "mcitest ok");
    return failures ? 1 : 0;
}
