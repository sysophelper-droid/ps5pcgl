# QR login in the integrated interface — task 21

[Polska wersja](../INTEGRATED_QR.md)

Status 2026-10-22: **completed and confirmed on PS5**, build b0d7554cdc1f. The Steam layer and the QR generator from tasks 10–12 remain the source
of the real challenge. Task 21 connects their result with the navigation from task 20.

## Plan and boundaries

Start → Steam account → Start login → code and attempt state →
SteamClient/CM approval → Library → session owner data.

The automatic transition applies only to a new attempt started on this screen.
Reading a saved session or a plain return from the Library does not open it on its own.
Cancelling, exiting with circle and a confirmed logout disable the pending
transition. The default Stay in the logout dialog keeps the active attempt.

A new attempt clears the previous catalog in the network client. The result must have a new
attempt_id; a previous active session does not trigger navigation. The network job generation
still rejects late responses of a cancelled/replaced attempt.
Reading the catalog verifies the owner against the authenticated SteamID.
Only states and counters go to the logs, without the challenge, identity or tokens.

## Screen design

We keep the TV layout and fonts: Barlow Semi Condensed Semibold for the title,
Barlow Regular for instructions and data. The palette stays consistent with task 20:
background #172638, surface #23374c, selection #304c65, accent #7eccef,
text #edf4f8, secondary #9cb1c4.

    [ QR 600 × 600 ]   state and three Steam Guard steps
                      code validity
                      The library opens after approval.
                      start / check / cancel / sign out

(Mockup in the English UI texts; the Polish original is in the [Polish version](../INTEGRATED_QR.md).)

The distinguishing element is a large, locally rendered QR with a four-module quiet zone,
already verified with the Steam Guard scanner. The message explains the next screen.
Plan review: we do not change the proven code size or contrast;
one new line fits before the existing actions. The remaining states,
validity countdown and non-blocking controls keep their existing handling.

## Evidence required for acceptance

- Tests of the automatic transition, return without a loop, and cancellation/late results.
- Protected HTTPS test: QR → CM → automatic Library, matching account and catalog.
- Synthetic preview on the Mac and regressions of the existing QR lifecycle.
- PS5: cancel and retry; scan in the official Steam Guard; without an extra X,
  transition to the correct account's library, working returns and exit.
- Full console log, preserved package, sources and SHA-256 sums. Account and pairing
  remain ready for task 22.

Progress. Acceptance report.
