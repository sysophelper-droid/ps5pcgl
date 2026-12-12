# SteamUser session — task 12

[Polska wersja](../STEAM_CLIENT.md)

Status 2026-10-21: **completed and confirmed on PS5**, build `a3a3a0abcfe0`.

## Usage

Run `make service` on the Mac. On the paired PS5 choose “Steam login” („Logowanie Steam”) →
“Start login” („Rozpocznij logowanie”), scan the QR in the official Steam Guard and approve your own
account for PS5Steam. After approval the QR disappears and the screen shows “Connecting to Steam...” („Łączenie ze Steam...”).
Only after connecting to the Steam network do “Steam session active.” („Sesja Steam aktywna.”),
“Connected to the Steam network.” („Połączono z siecią Steam.”) and the account's textual SteamID appear.

“Check status” („Sprawdź stan”) reads the protected GET /v1/session. After exiting and restarting
the PS5 application you can see the same session this way without a new QR,
also after a service restart thanks to the Keychain store from [task 16](STEAM_SESSION_STORAGE.md).
Without a valid saved record a QR is required; the limited reconnect/backoff is described in [task 17](STEAM_RECONNECT.md).

## Authentication condition

1. A LoginSession with the SteamClient purpose receives a refresh token after the QR is approved.
2. The adapter checks the format, issuer=steam, aud containing client and derive,
   a future exp and a sub matching the QR SteamID. An individual account
   in the public universe is allowed; anonymous login is excluded.
3. SteamUser.logOn gets the refreshToken and the expected SteamID, the name PS5Steam
   and a random, non-zero logonID to distinguish the connection from other clients.
4. Only loggedOn with a valid individual SteamID, identical to the expected one,
   changes the public state to authenticated. The API response contains only
   the contract fields, including the textual SteamID. The JWT checks before sending are
   a format/purpose check; the token is actually authenticated only by the Steam CM server.

After approval we close the QR transport. Its late events do not affect
the CM stage. Cancellation, a new attempt, unpairing and the deadline from task 11
also close the associated SteamUser transport. A late loggedOn cannot
authenticate a newer or finished attempt. Since task 17 the 120-second QR limit
applies until approval; after it each CM transport has a 30-second limit,
and the whole limited retry cycle at most 240 seconds.

A transient CM error gives reconnecting and limited retries; exhausting the
limit gives failed. Token rejection or Steam Guard requested again by
SteamUser gives session_invalid, without a SteamID, with the saved record removed. We do not open
a password/TOTP form. Details are described in [task 17](STEAM_RECONNECT.md).

## Memory, privacy and scope

Pinned steam-user 5.3.0: dataDirectory=null, autoRelogin=false,
renewRefreshTokens=true (since task 16), saveAppTickets=false, enablePicsCache=true (since task 13),
changelistUpdateInterval=0. Neither the default node-steamuser directory nor an
authentication file is created. Automatic webLogOn is disabled — this stage needs
a CM session. We do not report a running game and do not change the user's status.

Tokens stay only inside session objects in the Mac's memory. They do not reach the
PS5, logs or the source archive. For the pinned version the adapter removes the debug
and debug-handler listeners also from the LoginSession created inside SteamUser;
it does not modify node_modules files. Service events contain only fixed
names and numbers, among others steam.client_connecting, steam.client_ready
(identity_match=1, individual=1), steam.client_identity_rejected and steam.client_state.
The SteamID is visible on screen and in the protected DTO, but it is not logged.

The session is owned by the paired device that started the QR. Another paired
device sees signed_out; missing pairing gives a refusal before the session is read.
Unpairing also closes that owner's CM connection.

Own licenses and AppIDs were accepted in task 13; the PICS cache is in memory only.
[Read scope](STEAM_LICENSES.md). Metadata and types were accepted in [task 14](STEAM_CATALOG.md). Playtime was accepted in [task 15](STEAM_PLAYTIME.md). Persistent remembering and rotation handling were added in [task 16](STEAM_SESSION_STORAGE.md).
Connection recovery was accepted in [task 17](STEAM_RECONNECT.md); full logout and removal of the link were accepted in [task 18](STEAM_LOGOUT.md).

Acceptance report, [QR lifecycle](STEAM_QR_LIFECYCLE.md).
Sources: [steam-user — logOn and loggedOn](https://github.com/DoctorMcKay/node-steam-user#logondetails),
[steam-session — SteamClient](https://github.com/DoctorMcKay/node-steam-session#eauthtokenplatformtype).
