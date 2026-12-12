# PS5 pairing and the protected service — task 09

[Polska wersja](../PAIRING.md)

Status 2026-10-21: **completed and confirmed on the PS5**, final build 2957317a9c5d.
The service runs in TypeScript on the pinned Node.js 22.23.2. Dependencies, including
the Ajv 8.20.0 validator, are pinned in service/package-lock.json. Node runs
the code with type stripping; a separate `tsc --noEmit` checks the types.

## Running and configuration

```sh
make service-setup
make service-check
make service
```

service-setup prepares the existing local certificates and installs the dependencies
through npm ci. config/network.json defines a single LAN address and the HTTPS ports.
By default the Mac is $LOG_HOST and the console $PS5_HOST; PS5_HOST changes the allowed console
address in the service. The addresses in config/network.json and the public CAs are built
into the client at compile time. After changing the Mac's address run
`python3 scripts/service.py setup --host <adres>` and rebuild the client.
We do not listen on 0.0.0.0; in addition, addresses outside the host/PS5/loopback list are rejected.
The address list alone does not grant access to the private API.

The existing Python remains the tool for generating certificates and for transport
regression (`make service-legacy`). Do not run two services on the same
ports. The default make service already runs the Node backend.

## Flow from the pad

1. “Connection to Mac” („Połączenie z Maciem”) → “Test without permissions” („Test bez uprawnień”) sends a request without a key;
   expected result: “Access denied. Approved pairing required.” („Dostęp odrzucony. Wymagane zatwierdzone parowanie.”)
2. “Pair with Mac” („Paruj z Maciem”) creates 32 random key bytes on the console and saves them
   before sending the request. A six-digit code appears on the TV,
   valid for 120 seconds. A retry within that time returns the same code.
3. The owner compares the code on the TV and approves it **locally on the Mac**:

   ```sh
   node service/src/main.ts approve <kod-z-telewizora>
   ```

4. “Check access” („Sprawdź dostęp”) reads the protected /v1/session. Only after approval
   does it show “Console paired. API access granted.” („Konsola sparowana. Dostęp do API przyznany.”). Before approval
   it returns a refusal. This does not yet mean being signed in to Steam.
5. “Revoke pairing” („Cofnij parowanie”) invalidates the key on the server and, after confirmation, deletes it
   from the console. A network error leaves the local key so that the revocation can be retried.

“Test without permissions” always omits the key, also after pairing. It does not remove an existing
pairing. Exiting the app cancels network operations; the saved key survives
an app restart, and the approval on the Mac survives a service restart.

Local administration:

```sh
node service/src/main.ts status
node service/src/main.ts revoke-all
```

revoke-all immediately removes the permissions of all devices. The console keeps
its local key, but “Check access” shows a refusal. No local key after revocation is the normal unpaired state: “Check access”
sends a request without a key and shows a refusal. Revoking again in this state also
shows a refusal; it is not a storage error. Another “Pair with Mac” requires
a new code and approval; merely retrying the request does not restore access.

## Protocol and trust boundaries

Pairing is a separate bootstrap protocol PS5PAIR/1; it does not change the envelope
of the API 1 data contract. All connections use verified TLS with verification of
CA, name/address and date. We do not apply automatic trust to a foreign server.

| Route | Requirement | Response |
| --- | --- | --- |
| POST /v1/pairings?request_id=32hex | Authorization: Bearer 64hex; no body | PS5PAIR/1 request_id PENDING 6 digits or PAIRED, terminated by LF |
| POST /v1/pairings/revoke?request_id=32hex | the same key, also when retrying a revocation | PS5PAIR/1 request_id REVOKED + LF |
| GET /v1/session?request_id=32hex | approved key | auth per API 1; currently signed_out |
| GET /v1/library?request_id=32hex[&limit=1..32][&cursor=32hex] | approved key, checked before calling the adapter | library_page or AUTH_REQUIRED until there is a Steam session |

Errors are JSON per API 1. A missing, invalid, pending or revoked key
on a private route gives HTTP 403 / PAIRING_REQUIRED. The default policy of all
other routes is refusal before reaching the adapter, also for an unknown API
version. After authentication an unsupported version gives 426. A missing/invalid request_id
uses 32 zeros in the error; the client binds a valid response to its random request.

Only the existing health, starting/revoking a pairing
(operating on the key held) and the explicitly enabled --fixtures remain public. Fixture data is
always synthetic and does not call the Steam adapter. `make service` enables it for
regression; `node service/src/main.ts serve` does not expose it.

Keys are not accepted in the URL, cookies or body. The Authorization header must
be single and have the exact format. Requests with Origin, a non-empty body,
Transfer-Encoding or repeated parameters are rejected. There is no network
approval endpoint. Administration uses a local Unix socket admin.sock
with permissions 0600, in a 0700 directory. Access to the macOS account is the trust boundary.

Limits: headers 4096 B, request target 1024 B, response 65536 B, header timeouts
5 s and connection 6 s, 120 requests/min per listener, 6 new attempts/min globally,
8 pending attempts and 8 approved devices. The code is unique among active
attempts and expires after 120 s; a restart removes unapproved attempts. The limits protect resources;
they do not provide resistance against an attack from an arbitrary device on the LAN.

## Data storage and diagnostics

PS5: /download0/ps5steam/pairing.bin, mode 0600, directory 0700. The PS5PAIR1 record
contains the key and the SHA-256 of the host/port/TLS name/public CA binding. A binding
mismatch, corruption, wrong mode, a link or a foreign owner block reading and
regeneration. Writing has an independent lock, a working file, fsync and an atomic rename.
We use the same verified interpretation of the owner and st_nlink=0 on PFS as
in task 07. The key is a local secret in a file; it is not encrypted and does not
protect against the system owner with root/jailbreak access.

Mac: .local/service/devices.json contains only SHA-256 hashes of approved
keys, never their values. Mode 0600, directory 0700, link/owner checks,
atomic write and fsync before granting permissions. Hash comparisons are constant-time.
Starting a second service is blocked by service.lock; approvals and revocations have
a single writer. Missing or corrupted state grants no permissions.

Logs contain fixed events, statuses and numbers. They do not record headers,
keys, pairing codes, request_id, SteamID, DTOs or exception contents. On the PS5
pairing.state reports an enum: 1 pending, 2 access granted, 3 refusal,
4 revocation; a storage error has a separate event. The archive of the running version
omits .local and the data from the PS5 disk.

## Evidence and sources

Acceptance report, [data contract](CONTRACT.md).
Documentation of the mechanisms used:
[Node HTTPS](https://nodejs.org/docs/latest-v22.x/api/https.html),
[Node Crypto](https://nodejs.org/docs/latest-v22.x/api/crypto.html),
[Node TypeScript](https://nodejs.org/docs/latest-v22.x/api/typescript.html).
