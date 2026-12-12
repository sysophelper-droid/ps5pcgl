# PS5Steam MVP — startup and usage

[Polska wersja](../MVP.md)

Accepted version: **51166245cb5d**, native application **PPSA99587**.
Scope: Steam Guard sign-in, your own private library, covers,
search and sorting with the DualSense, details and playtime.
The Mac remains a helper service. A standalone Steam module on the PS5
is the next stage; downloading and launching games are not part of this MVP.
Acceptance and coverage.

## Verified environment

PS5 13.60, Relapse, ShadowMount+ and pldmgr 0.6.3. Current LAN addresses:
PS5 $PS5_HOST, Mac $LOG_HOST. The interface starts from the tile
**PS5Steam — test ekranu**. The direct ELF payload is used for installation,
updates and diagnostics; it does not replace launching the application from the tile.

On the Mac: Node.js **22.23.2**, dependencies from service/package-lock.json,
LLVM **18.1.8**, open ps5-payload-sdk **v0.44** and pinned dependencies
from toolchain.lock.json and network-deps.lock.json. Building requires
Homebrew, Python 3 and macOS Command Line Tools with a C++20 compiler.

## Starting an existing installation

In the project directory, check the status:

```sh
cd ps5-pc-game-launcher
node --version
node service/src/main.ts status
```

If the service is stopped, start it in a terminal:

```sh
node service/src/main.ts serve --fixtures
```

Leave this terminal running while using the MVP. Do not start a second
copy. The fixtures flag exposes separate diagnostic routes; the Library uses
the protected API of the real account, not sample data.

With the homebrew environment running, open the PS5Steam tile. Start checks
the saved session. Choose **Library** („Biblioteka”). A valid session and kept pairing
let you enter without QR. After startup, the previous catalog may come back with a
UTC date and the note “saved” („zapis”). **Refresh library** („Odśwież bibliotekę”) fetches the current full set.
On error, the last valid set is kept.

When you finish a working session, stop the service with **Ctrl+C** in its terminal.
This closes the Steam transport and the HTTPS servers, keeping the pairing and the
protected session record in the Keychain. A new start can restore the session.
Full account removal is done by the separate sign-out function in PS5Steam.

## First setup or address change

For a new environment, with Node 22.23.2 available:

```sh
make setup
make doctor
make service-setup
```

The LAN configuration and certificates are prepared by scripts/service.py. If the
Mac's address changes, run with the service stopped:

```sh
python3 scripts/service.py setup --host $LOG_HOST
```

Addresses are in config/network.json; the CA in config/server-ca.pem. Private keys
stay in .local/service/. Changing the address/CA requires rebuilding the client.
PS5_HOST sets the allowed console address on the service side. The scripts reject
tool versions other than the pinned ones; make setup does not install Node.

For an existing, closed application on this console:

```sh
PS5_HOST=$PS5_HOST make update-screen
```

The command picks the Mac's address, builds the application and updates it via pldmgr.
It requires an active local ELF loader. It verifies all four previous
files against the local record .toolchain/deployed/PPSA99587. On mismatch
it refuses to overwrite. For a new application directory use make install-screen;
do not use the first installation for an already existing PPSA99587. The kept
archive dist/known-good/51166245cb5d contains the accepted package and sources.

## Pairing and sign-in

On the PS5: Start → **Connection** („Połączenie”) → **Pair console** („Paruj konsolę”). Approve the six-digit code from the TV
locally on the Mac:

```sh
node service/src/main.ts approve KOD_Z_TELEWIZORA
```

Then on the PS5 choose **Check access** („Sprawdź dostęp”). The approval code is single-use;
do not store it together with session data. Subsequent launches keep the pairing.

Start → **Steam account** („Konto Steam”) → **Start sign-in** („Rozpocznij logowanie”). With an active session the button
is called **Sign in again** („Zaloguj ponownie”). Scan the QR with the Steam Guard scanner in the official
Steam app, check the name PS5Steam and approve the right account. The Library
opens automatically after the session is confirmed; no extra X is needed.
Private “Game details” („Szczegóły gier”) can stay private. No Web API key is needed.
An expired or cancelled QR disappears; start a new attempt on the same screen.

## Library controls

The D-pad and the left stick change the selection; **X** opens, **circle** goes back.
The list has eight rows. The **Games** („Gry”) filter is the default; the other application types
have separate filters. The game counter differs from the counter of all applications.

From the first row, **up** leads to **Search** („Szukaj”). The on-screen keyboard
supports Polish letters, delete, clear, Search and Cancel.
The search covers the whole catalog. Circle discards the draft change of the query.
**Clear above the list** („Wyczyść nad listą”) restores the full current filter.

From a selected game, **right → X** toggles Sort: name A–Z, name Z–A,
playtime ascending, playtime descending. The same game stays selected, even if
it moves to another page. Missing playtimes are always at the end, and 0 min means a known zero.

X on a row opens the details: full name, cover or “No cover” („Brak okładki”),
AppID, type, source of owned entitlements, total playtime and the UTC synchronization date.
X or circle returns to the same game, page, query and order.
The playtime on the list and in the details comes from the same Steam field.
“No data” („Brak danych”) does not mean zero. Disconnecting the pad keeps the state;
after returning, choose the same profile, release the buttons and center the stick.

Start → **Exit** („Zakończ”), choose Exit in the confirmation. The default Stay
cancels the exit. A normal application exit keeps the account and the pairing.

## Sign-out and problems

**Steam account → Sign out and disconnect PS5** („Wyloguj i rozłącz PS5”) requires confirmation. It removes the
PS5Steam session, the binding and the application's private cache. It does not sign out the official
Steam client on other devices. Using it again requires pairing and QR.
When the Mac is unavailable, the sign-out intent is recorded; the data is hidden,
and the operation can be completed once the service comes back.

Mac error: start the service and choose Retry fetch. A Steam error may have a
countdown and at most three automatic retries. An expired session requires QR.
A damaged response or incomplete pages do not replace a valid catalog.
A missing cover does not block names or controls. Do not disable TLS verification.

Diagnostics: `PS5_HOST=$PS5_HOST make capture-screen` starts a limited
UDP receiver; you open the application from the tile while it is running.
The manifest is dist/native-build-info.json. Logs contain states and aggregates,
without QR, tokens, SteamID, names or the typed query. Photos of the
private library are not needed. Details: [errors](ERROR_RECOVERY.md),
[cache](METADATA_CACHE.md), [sign-out](STEAM_LOGOUT.md).
