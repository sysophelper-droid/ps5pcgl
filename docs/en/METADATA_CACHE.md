# Metadata refresh and cache — task 29

[Polska wersja](../METADATA_CACHE.md)

Status: completed and accepted on the PS5, build 807e6fabfa89. Trial results.

## Usage

The library shows the date of the last completed synchronization in UTC. The date is assigned by the
PS5 after receiving and checking the whole catalog; it does not mean the date the data was
changed by Steam. The details show the same date. Without a valid clock
the date is explicitly missing.

After a restart the application confirms the session with the Mac, and then
loads the stored data for the same account, service and pairing key. The note
“stored” („zapis”) and the refresh hint distinguish historical data from a new
read. The details mark the source of the entitlement as a stored record of the user's own packages.
The cache is not a current confirmation of the right to install a game.

“Refresh library” („Odśwież bibliotekę”) downloads the full catalog into a separate working memory.
The retry countdown remains visible also with the old list.
The previous list, search, sorting, pages and details remain
available during the download. The new set replaces the list only after checking
all pages, the account, the snapshot, counters, types and time. A successful refresh
keeps the sorting and the query, returns to the Games filter and the first page.

A download error keeps the previous list and its date. The message explains
the cause and offers a retry; partial rows do not get into the list.
Without a previous set, the waiting/error states from task 28 apply.
Circle interrupts the queue, returns to the previous screen and keeps the valid data.
A refusal of the session or of permissions hides the data and requires re-authentication.

## File and update

The private directory `/download0/ps5steam` has mode 0700. The files `metadata.bin`,
`metadata.tmp` and `metadata.lock` have 0600. The PS5META1/version1 format consists
of a 192-byte header and 322-byte records, without C struct padding.
The limit of 20,000 applications gives at most 6,440,192 bytes. The record includes names,
types, time, counters, account identifier, dates and the binding hash;
it does not contain a password, a Steam token or the pairing key.

The binding is the SHA-256 of the service identity and the pairing key. Data of another account
or binding is not published and is deleted. An unknown future version
of the format is not overwritten. The header and the records have CRC32 checksums for detecting
corruption, not for cryptographic protection against a person with access to the file.

The operations are performed by the network thread, outside the interface lock. A non-blocking flock
protects against concurrent writes. Write: temporary file, fsync of the file,
atomic rename, fsync of the directory. An error before the rename leaves the old file;
an error after the rename may mean a complete new version without confirmed durability.
The read checks the size, CRC, version, account, binding, the order of unique
AppIDs, UTF-8, ranges and counters. Symlinks, hardlinks and unsafe modes are
rejected. Only the existing PFS ABI exceptions described in task 07 were kept.

On a write error, valid data may remain in RAM with a warning; the previous
file is not deliberately deleted. After a restart an older valid set may come back.
An abandoned temporary file is not published. A late reply after leaving
the screen does not change the interface; a complete version may be written if
the cancellation happened already during the final disk operation.

## Logout and limits

A confirmed logout first durably records the intent, clears RAM and deletes
both metadata files, also when the Mac is unavailable. A failed deletion gives
an error and requires a retry. The recorded intent blocks restoring the account after a restart;
after the Mac comes back the client completes the logout and removes the pairing according to task 18.
The empty lock file contains no account data. A new QR and pairing revocation
also delete the metadata. Images remain only in the limited RAM cache.

We do not add full offline login: on the first start without the Mac
the private cache is not shown. The account must be confirmed before
the application reads the stored data. We check account isolation separately and synthetically;
this does not require a second real Steam account of the user.

Diagnostics metadata.loaded/saved records only the number of items,
metadata.miss code 1/2, metadata.cleared zeros, metadata.failed stage 1–3 and errno.
We do not log names, AppIDs, SteamIDs, binding hashes or file contents.

Progress, [errors and retrying](ERROR_RECOVERY.md),
settings storage, [logout](STEAM_LOGOUT.md).
