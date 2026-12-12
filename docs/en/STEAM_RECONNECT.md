# Renewal and loss of connection — task 17

[Polska wersja](../STEAM_RECONNECT.md)

## Behaviour

After a transient Steam connection error the service closes the old transport, drops
its catalog/playtime memory and enters `reconnecting`. It keeps a valid
refresh token in the Keychain. Only a new `loggedOn` confirming the same
individual account makes the private API available again.

On the PS5 sign-in screen the state refreshes automatically. While connecting
there is no QR. After the connection is restored the active session returns; the catalog and playtime
are fetched again. “Pause connecting” („Wstrzymaj łączenie”) stops the pending attempt;
“Retry connection” („Ponów połączenie”) deliberately starts a new bounded cycle. Exiting to the
menu stops PS5 polling, and the service may finish the recovery.

Rejection/expiry of the token (including InvalidSignature 121 and CachedCredentialInvalid 126), a mismatched SteamID or a Steam Guard code request
ends with `session_invalid`, removal of the token from memory and the Keychain, and
the message “Session expired. Sign in again.” („Sesja wygasła. Zaloguj się ponownie.”). We do not retry such a
token and do not ask for a password. The user starts a new QR in Steam Guard.

## Limits

- One first transport and at most **three retries** per cycle.
- Intervals of **5, 10 and 20 seconds**, randomly varied by ±20%.
- Each CM setup: at most 30 seconds. The whole cycle: at most 240 seconds.
- Steam `LimitExceeded`, `RateLimitExceeded`, `AccountLoginDeniedThrottle`:
  at least 60 seconds of spacing; a manual retry and a new QR do not shorten this
  time. The attempt count limit and the whole-cycle limit apply then too.
- Only 60 seconds of a stable session reset the used limit; rapid toggling between
  connected/disconnected does not start an endless series of new cycles.
- After attempts are exhausted the service stops in `failed` and waits for a deliberate
  user action. Status reads do not restart anything.
- PS5 polling: 2 s for an active session, a 1–30 s hint during recovery.
  Transient LAN error: at most three retries with 2/4/8 s intervals;
  then automatic polling stops. HTTP 429 respects `retry_after_ms`.

The SteamUser 5.3.0 driver retries also with `autoRelogin=false`.
The adapter preserves the order of LogOnResponse before closing the transport
(including the Multi packet queue). It takes over initial CM errors, transport closure and the subsequent
`_doConnection` call, passing them to a single bounded mechanism.
A rejected client is closed immediately; its late events, timer
or token cannot change a newer session. This is an adapter for a specific pinned
version; when the dependency changes it requires review and a new acceptance.

## API 1 and confidentiality

GET `/v1/session` is a read. POST `/v1/session/retry` explicitly starts
a new cycle after a stop. POST `/v1/session/cancel` pauses retrying.
All of them require the paired console key and `request_id`; they do not accept
Steam secrets or an account identifier in the request. The state of a second console
remains `signed_out`. A POST on behalf of another owner does not change the session.

The existing `reconnecting` contract contains the last known SteamID, without
an attempt identifier and QR. This is information about a resuming session, not a grant of
access to the library. `authenticated` itself requires a new CM confirmation.
Old snapshots and caches are not carried over to the new transport. Logs contain
only fixed names, error numbers, counters and intervals, without tokens/IDs/URLs.
Saving and rotation still use the [Keychain](STEAM_SESSION_STORAGE.md).

Pausing the connection keeps the valid record and allows the session to resume. Full
sign-out with confirmation and removal of the pairing was accepted in [task 18](STEAM_LOGOUT.md).

## Repeatable trials

The service started with `--diagnostics` exposes extra commands only
through a local 0600 admin socket, without an HTTP endpoint:

```
node service/src/main.ts serve --fixtures --diagnostics
node service/src/main.ts cm-drop
node service/src/main.ts cm-reject
```

`cm-drop` closes the real CM transport to check the automatic recovery.
`cm-reject` changes the token signature only in memory before a new connection,
to get a genuine Steam refusal. It does not save this candidate and does not
invalidate other Steam devices. After the refusal the app requires a new QR.
The default run does not allow these commands. We do not change the firewall or
the network settings of the Mac/PS5. This is a test of interrupting a specific transport, not an
operator outage. Limits, long outages and Steam errors are checked separately by mocks.

Source: [SteamUser — autoRelogin, error and disconnected](https://github.com/DoctorMcKay/node-steam-user#autorelogin).
We record the hardware result in a separate report after the user's confirmation.
