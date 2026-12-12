# Sign-out and removal of the PS5 pairing

[Polska wersja](../STEAM_LOGOUT.md)

On the “Steam account” screen choose **“Sign out and unlink PS5”** („Wyloguj i rozłącz PS5”). The confirmation
starts on “Stay”; X on “Stay” or Circle cancels without changing the account.
Only choosing “Sign out and unlink” starts the removal.

The operation ends the Steam session used by PS5Steam, interrupts QR and
reconnecting, clears the identity, names, entitlements and play time from the memory of the client
and the service. The service revokes this console's key and removes its session entry from the macOS
Keychain, checking with an independent read that the entry is gone. The PS5 deletes its key only
after a verified response from the service. Ordinary application settings and anonymous
diagnostic logs remain. Other official Steam devices keep their sessions.

## No connection or removal error

After confirmation the PS5 writes a private marker `logout.pending` (0600), immediately
hides the account data and blocks library downloads and new pairing. An unavailable
Mac or a storage error produces the message **“Sign-out not finished. Connect to the
Mac and retry.”** The key is then kept solely to finish the operation.

Restore the service and use “Finish sign-out” or restart the application.
At startup the application automatically makes one attempt to finish. It does
not start an unbounded loop and does not restore the old account while removal is in progress.
After success **“Signed out. PS5 link removed.”** appears. The next
connection requires a new pairing approval and a new Steam Guard sign-in.

## Contract and resilience to interruption

`POST /v1/session/logout?request_id=<32 hex>` uses the existing HTTPS and the
Bearer header. The API 1 response is `auth / signed_out`, without account data. HTTP 200 is
sent only after the pairing has been durably revoked and the token deletion confirmed.
The operation is idempotent also for an already revoked key: losing the response after
the deletion does not prevent finishing it. An unknown, syntactically valid key
can only sign out its own identifier; it does not expose another account's data.

PS5 order: persist the marker → block access → obtain the service confirmation
→ delete the key and sync the directory → delete the marker and sync again.
Late HTTP responses and events of the old Steam client cannot restore the
account. A permission error, an unsafe file or an incomplete write stops the operation
without announcing success. A safe but damaged marker can be repaired by
deliberately confirming the operation again. Symbolic links and wrong file modes are rejected.

Previously saved tokens are not exported, archived or sent to the PS5.
Removal concerns the application's credentials and data; it does not claim physical
overwriting of flash memory, swap or macOS system copies.
