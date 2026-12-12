# Errors and retrying — task 28

[Polska wersja](../ERROR_RECOVERY.md)

Status: complete and accepted on the PS5, build 0641008e2042. Report.

## Interface behavior

The Library distinguishes an unavailable Mac, a timeout, an untrusted certificate,
an invalid response, an incomplete or expired set of pages, Steam unavailable,
the rate limit, a service error and an incompatible API version. It shows a fixed Polish
message and a retry button; it does not display the content of server exceptions.
An error is neither an empty library nor a counter of zero games.

An AUTH_REQUIRED/AUTH_EXPIRED/AUTH_DENIED response hides the account data and leads
to “Steam account”; PAIRING_REQUIRED leads to “Connection”. It does not remove the local
key or the saved session based on an HTTP error alone. An actual Steam rejection
still removes the invalid session according to the rules of task 17.

A known owner, while the CM transport is reconnecting, gets 503
STEAM_UNAVAILABLE with a wait time, not false information about expiry.
Another owner still gets AUTH_REQUIRED, with no information about someone else's session.

After the CM transport attempts are exhausted, a GET alone does not start a new cycle.
A manual library refresh (POST) resumes a bounded cycle with the session kept,
respecting the Steam cooldown. Actual token invalidity remains
a separate state and requires a new QR.

## Retry policy

503 STEAM_UNAVAILABLE and 429 RATE_LIMITED: at most three automatic retries
after the first response, honoring retry_after_ms (1–300 seconds).
After the attempts are exhausted the error remains together with manual retry; there is no endless loop.
The countdown refreshes even without pressing the pad. The button does not start
a new attempt before the indicated time has passed. Transport, certificate,
contract and integrity errors require an explicit retry. Waiting does not block
navigation or circle. Circle stops the queue and invalidates a late response.
The limit for the whole synchronization remains 10 minutes; individual requests have
the existing trusted-HTTPS limits.

A manual retry fetches the whole catalog from the beginning, without restarting the application.
It keeps the selected sort order and query; the default filter is “Games”. Rows
are made available only after all pages and counters are verified. Task 29
added a separate working set: the previous correct list stays available
during a refresh and after an error. The rules of persistent storage and its acceptance are described in
[metadata cache](METADATA_CACHE.md).

A failed read of the optional playtime keeps names and types, marks playtimes
as “No data” and shows a refresh hint. A single missing name,
an unknown type and a missing cover still have the markings from tasks 14 and 23.

## Diagnostics and tests

library.failed records only the error class and code; library.retry the class and the retry
number. No names, account identifiers, response content, keys or tokens.
The receiver rejects unknown classes and disallowed attempt numbers.

| Class in the log | Meaning |
| --- | --- |
| 1 | Connection to the Mac |
| 2 | Timeout |
| 3 | Untrusted certificate |
| 4 | Invalid response |
| 5 | Steam unavailable |
| 6 | Steam rate limit |
| 7 | Incomplete or expired data set |
| 8 | Login required |
| 9 | Pairing required |
| 10 | Console key store |
| 11 | Incompatible API version |
| 12 | Internal service error |

Mac: the real C client and the protected HTTPS server, ASan/UBSan; invalid JSON,
a truncated body, a wrong request_id/API, a changed snapshot, a timeout,
an expired snapshot, the API version, an internal error, 503/429, no session/permissions.
Every trial includes a return to correct data in the same process. Separately
we check the 1+3 limit, the cooldown and circle while waiting for the next attempt.
Renderer: buffer bounds, Polish glyphs, message width and no hidden
rows on the error/waiting screens.

Progress, [contract](CONTRACT.md), acceptance.
