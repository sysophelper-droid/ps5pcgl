# Sign-in lifecycle — task 11

[Polska wersja](../STEAM_QR_LIFECYCLE.md)

Task 11 was accepted on 2026-10-21 on build `2cbe92ed3b5a`.
Since task 12 the authenticated state also requires a matching SteamUser loggedOn;
[current client session](STEAM_CLIENT.md).

## Behaviour

“Start sign-in” („Rozpocznij logowanie”) creates a new attempt. Selecting this option again removes the old
QR immediately, cancels the previous attempt and only then prepares the next one.
“Cancel attempt” („Anuluj próbę”) and going back with Circle hide the QR immediately. While the cancellation
is being confirmed the screen says “Cancelling attempt...” („Anulowanie próby...”); only the service's response confirms the
result. Cancelling again during this time is idempotent.

| State | Result and next action |
| --- | --- |
| connecting | Preparing the code; the attempt can be cancelled or replaced |
| waiting_for_confirmation | QR and countdown; state read about every second |
| authenticated | Steam confirmation, no QR; automatic polling stopped |
| denied | Rejected in Steam Guard, no QR; a new attempt can be started |
| cancelled | Confirmed cancellation, no QR; a new attempt can be started |
| expired | End after at most 120 s, no QR; polling stopped |
| failed | Protocol error or network retries exhausted; no QR; manual retry |

A transient transport error while reading the state causes at most three
retries with intervals of 2, 4 and 8 seconds. The time limit of the whole attempt still applies.
The code is hidden during errors; after a successful read it may come back only for
the same active attempt. The POST that starts the sign-in is not retried
automatically. Contract errors end polling; RATE_LIMITED blocks a new start
for the actual retry_after_ms returned by the service. New attempts: max. 3/min;
HTTP requests: max. 240/min per listener instance.

Input and the renderer do not wait for the network. The network_login_tick scheduler is
also called outside the sign-in screen so that a pending cancellation is sent.
Terminating the process immediately may interrupt such a request; the service keeps
its own 120 s limit and never carries a result over to the next attempt.

## Attempt isolation

The service binds an attempt to the pairing owner and a random attempt_id. All
callbacks check the current attempt object, the active state and a monotonic deadline.
The first final result is immutable. Cancelling after authentication no longer changes
the committed result; a callback after cancellation or the deadline will not authenticate
the attempt. The SteamID of the committed result is fetched and checked once.

Identifiers of finished attempts are not reused in the service process.
The history memory is limited to 4096 entries; once it is full, new identifiers get
LIMIT_EXCEEDED. An old identifier gives STALE_ATTEMPT, not a new sign-in.
A cancellation delivered before a delayed start records the identifier as
finished. After a process restart, reading an old attempt is stale; the client
does not resume the POST on its own.

The C client has a generation counter, independent worker task IDs and a cancellation queue.
A generation change invalidates a response started before the cancellation/replacement,
even before the matrix or state is published. A local monotonic clock
bounds the whole attempt regardless of whether the Mac is reachable. The calendar clock is used
only for the validity countdown and additionally hides the code after expires_at.

cancelLoginAttempt in steam-session stops local polling/transport.
We do not assume that it invalidates the code itself on Valve's side. The client's guarantee is
rejecting a finished result and the old attempt having no effect on a new one.

## Tests and limits

Node tests check a late start, an authentication callback after the deadline,
cancellation before the start, ID reuse, the order of final results,
a session factory exception, the history limit and the actual lockout time. The production
HTTPS handler is tested with the C client under ASan/UBSan: replacement during a
request, a late callback, repeated cancellation, denial, expiry and limits.
A separate test shortens only the host time limits to check local expiry
and stopping after three retries when the service is unreachable.

The diagnostics receiver accepts max. 16384 events per run. Repeated
state reads do not log the same matrix and state again. The QR address, SteamID,
attempt identifiers and tokens do not end up in logs.

The SteamUser connection was accepted in task 12, private data in 13–15,
and Keychain storage and restore without QR in [task 16](STEAM_SESSION_STORAGE.md).
Automatic connection recovery was accepted in [task 17](STEAM_RECONNECT.md).

[QR handling](STEAM_QR.md), task 11 acceptance report.

[Logging out and disconnecting the PS5](STEAM_LOGOUT.md) also ends an active QR attempt; cancelling the QR alone is not a full logout.
