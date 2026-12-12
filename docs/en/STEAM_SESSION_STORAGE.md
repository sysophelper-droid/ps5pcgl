# Steam session on the Mac — task 16

[Polska wersja](../STEAM_SESSION_STORAGE.md)

The SteamClient token allows signing in to Steam; we treat it like a password.
The service stores it only as the value of a Generic Password item in the local
macOS Keychain. There is no file with the token, no environment variables with the token,
no command arguments with the token and no default steam-user cache.

## Running and access

`node service/src/main.ts serve --fixtures` compiles the Swift/Security helper
on first run or when its source changes. It requires Apple
Command Line Tools. The binary and the non-secret manifest are in
`.toolchain/session-vault/` (0700), outside the sources and the user data archive.
We do not install additional Node dependencies.

The helper does not show Keychain windows. A locked store, denied access
or a compilation error gives the state `unavailable`; an existing in-memory session may
work, but we do not claim it is stored persistently. There is no fallback
plain-text storage. `node service/src/main.ts status` shows `session_store`:
`empty`, `saving`, `saved`, `clearing` or `unavailable`.
A change of the signed helper's identity may require granting access again
in the system Keychain. The service itself does not change protection settings or ACLs.

The item has the fixed service name `org.ps5steam.session.v1`; the account name is the SHA-256
of the real project path and the local CA. The account name does not contain the SteamID.
The value contains version 1, the key hash of the paired console, the SteamID and the token.
The token and SteamID inside the value are protected by the system Keychain. The item is not
synced through iCloud. Keychain permissions and ACLs apply;
processes running with user/root privileges remain outside the guarantee of
isolation against a full takeover of the Mac.

## Lifecycle

1. QR passes the token only within the process. We check the format,
   the audience `client`/`derive`, the expiry date and the match of the token subject.
   This is a preliminary check; only a real Steam `loggedOn` confirms the account.
2. After a matching `loggedOn` we store the token in the Keychain and read it
   back to confirm the write. The public DTO never contains the token.
3. `renewRefreshTokens: true` lets steam-user 5.3.0 renew the token at
   sign-in. We handle `refreshToken` before and after `loggedOn`; before it the
   candidate stays only in memory. The newest token replaces the old one.
4. Writes/deletions are serialised, and pending rotations merged. An epoch number
   rejects late calls from an old session. Revoking pairing and starting
   a new QR invalidates the previous record. Shutting down the service keeps the record;
   SIGTERM waits for an ongoing Keychain operation to finish.
5. After a restart we read the record only for a console that is still paired. We reject
   a damaged record, an unknown version, an expired token and a mismatched account.
   The session goes through `connecting`; the CM connection has a 30-second limit.
   The `authenticated` state returns only after Steam confirms the same account.
   Other paired devices do not get this session.
6. An authentication error, a mismatched SteamID or an invalid rotated token
   deletes the record. A network error keeps a valid record; [task 17](STEAM_RECONNECT.md)
   adds a limited automatic reconnect/backoff and manual resume. Full
   sign-out from the interface, a check read after deletion and completion after a restart were added in [task 18](STEAM_LOGOUT.md).

Catalog and playtime data are still kept only in memory; after a restart
we download them through our own Steam session. We do not restore them from a file.

## Logs and API boundaries

A central list of allowed events/fields lets through only counters and selected
service parameters. It rejects arbitrary error texts, URLs, account identifiers,
pairing keys, tokens and unknown fields. We remove the debug listeners of SteamUser
and both LoginSessions before handling tokens. The helper uses only
captured stdin/stdout, not a shell. Its raw stderr and results are not
passed to logs or exceptions. The API 1 format remains unchanged.

Tests use clearly synthetic tokens without a valid signature. CM tests
use mocks; real authentication and restoring without QR must be
confirmed separately on PS5. The real Keychain trial uses
a random separate item and deletes it after the test. Locked-store errors
are simulated; we do not lock the user's system Keychain.

Sources: [Apple Keychain Services](https://developer.apple.com/documentation/security/keychain-services),
[SteamUser: renewRefreshTokens](https://github.com/DoctorMcKay/node-steam-user#renewrefreshtokens),
[SteamUser: refreshToken](https://github.com/DoctorMcKay/node-steam-user#refreshtoken).
