# SteamStub — detection and removal of the wrapper (task 52a, step 2)

[Polska wersja](../STEAMSTUB.md)

Module: `src/steamstub.{h,c}` (uses `src/pe_image.{h,c}` and AES from Mbed TLS).
Tests: `tests/test_steamstub.py`, harness `tests/fixtures/steamstub/steamstub_harness.c`,
file generator `tests/make_test_pe.py`. Evidence: STEAMSTUB_VERIFICATION.md (Polish).

## 1. Scope and origin

- As planned (§3 of [PLAN_E_H.md](PLAN_E_H.md)), SteamStub is handled **only for games owned by the
  logged-in account**. Order: Steam client emulation first (WP-G, gbe_fork), then — this module — local
  removal of the wrapper **from a copy** of the executable.
- **1.0 and 3.x — own implementation**: written from the format facts collected in
  research/STEAM_CLOUD_STEAMSTUB_GBE.md §3 and the public PE/COFF
  format. Steamless code (CC BY-NC-ND 4.0, incompatible with the GPL) was neither read nor used.
- **2.1 and 2.0 (x86) — ported from Playden** (GPL-3.0) by the owner's decision of 2026-11-01 (§2.2).
  Playden reproduces the behaviour of Steamless; the port uses Playden code only. The origin is recorded at the
  top of `src/steamstub.c` and in `THIRD_PARTY.md`.
- The original file is never modified (opened read-only, `O_NOFOLLOW`). The result is written as a copy,
  verified, and only then published under the destination name.
- Without a confirmed licence (`SteamStubLicence.confirmed == 1` and a matching app id) the API refuses
  (`STEAMSTUB_LICENCE_REFUSED`) before any file is created.

## 2. Detection (`steamstub_detect`)

Candidate: a section named `.bind`, and the entry point (or — 3.x only — the first TLS callback) lies in
`.bind`. A `.bind` section without a start inside it → `has_bind=1`, variant `NONE`.

| Variant | Architecture | Recognition rule | App id | Removal |
| --- | --- | --- | --- | --- |
| 3.1 | x86, x64 | 0xF0-byte header right before the stub start, dword XOR chain, signature `0xC0DEC0DF` @+4 | @+0x38 | **yes** (entry-point start) |
| 3.0 | x86, x64 | 0xD0- or 0xB0-byte header, signature `0xC0DEC0DE` @+4 | @+48 | **yes** (entry-point start) |
| 3.x via TLS | x86, x64 | as above, started from the first TLS callback (slot 0 of the callback array) | as above | **yes** (wave 2, §2.1); `REASON_TLS` when the hand-over is ambiguous |
| 2.1 | x86 | `0xC0DEC0DE` before the entry point + prologue `53 51 52 56 57 55 8B EC 81 EC 00 10 00 00` + `C7` | header @+44 | **yes** (§2.2; AES or entry point only) |
| 2.0 | x86 | as above + `BE <header VA>`, then `mov reg, <dword count>` (856/884/952 bytes) | header @+56 (+4 for 884/952) | **yes** (§2.2; XOR chain or entry point only) |
| 1.0 | x86 | in `.bind`: `60 81 EC 00 10 00 00 BE ?? ?? ?? ?? B9 6A/6B 00 00 00`; OEP from `61 B8 <VA> FF E0` | none (0) | **yes** (entry point only, entropy-checked) |
| unknown | — | start in `.bind` without a known pattern | — | no (`REASON_UNKNOWN`) |

3.x header decoding: `out[0]=raw[0]`, `out[i]=raw[i]^raw[i-1]` (XOR with the previous **stored** dword).

3.1 fields: OEP u64 @0x20, app id @0x38, flags @0x3C, code section RVA u64 @0x48, code size u64 @0x50,
AES-256 key @0x58, IV (AES-ECB encrypted) @0x78, "stolen" block @0x88.
3.0 fields: OEP u32 @28, app id @48, flags @52, code RVA @64, **code size @68 (inferred** — the only free field
between the RVA @64 and the key @72; not listed in the research report), key @72, IV @104, block @120.
The OEP in a 3.x header is an **RVA** (Steamless writes the field to `AddressOfEntryPoint` unchanged); the module takes an RVA
< SizeOfImage pointing to code outside `.bind`, otherwise the VA reading. When both readings point to code (large x86 images, e.g.
base 0x400000 and > 4 MiB of code), **the RVA wins** and the module sets `SteamStubInfo.oep_ambiguous=1`. A real file settled it
(2026-11-02): Car Mechanic Simulator 2015 (SteamStub 3.1 x86, OEP field `0x4A5E23`) — the VA reading (`0xA5E23`) pointed into the
middle of a Unity function and the game crashed at once (`page fault … at 004A5E28`), the RVA reading (`0x8A5E23`) is
`call __security_init_cookie; jmp __tmainCRTStartup`. A copy unwrapped by the older rule is made again: `game_launch.c` reuses an
existing copy only when its entry point equals today's result (`copy_entry_is`).

**Unity games — unwrapping in place (1.0.5, 2026-11-02).** The Unity player looks for its data in the `<program name>_Data` folder,
so the `<name>.ps5steam.exe` copy ended with the window “There should be '<name>.ps5steam_Data' folder next to the executable”
(Car Mechanic Simulator 2015). When a `<name>_Data` folder (any letter case) is next to the program, `game_launch.c`: the original →
`<exe>.ps5steam-orig` (`rename`), the SteamStub-free version written under the original name (on an error the original comes back),
the old `<name>.ps5steam.exe` copy removed; the next launch recognizes the swapped program by the existing `.ps5steam-orig` (the
SteamStub details from the original, status “SteamStub removed”). The `release` hook (before an update and file verification) puts
the original back — like the Steamworks layer's `steam_api.dll.orig`. Test: `test_game_launch`
`test_steamstub_of_a_unity_game_is_removed_in_place_and_put_back_by_release`.

3.x flags: known bits `0x02 0x04 0x10 0x20 0x40` (`STEAMSTUB_KNOWN_FLAGS = 0x76`); `0x04` = code not encrypted.
Unknown bit → `REASON_FLAGS`. Inconsistent header (OEP outside a code section or in `.bind`, code RVA not a section
start, size not a multiple of 16 or not fitting the section data) → `REASON_LAYOUT`. Also `REASON_LAYOUT` when the
stub would still run after removal: another TLS callback (any for an entry-point start, from slot 1 for a TLS start)
points into `.bind`, or the TLS callback array has more than `STEAMSTUB_TLS_MAX_CALLBACKS` (64) entries without a
terminator. This applies to 1.0 and 2.x as well.

The TLS callback array is read by the module itself (directory 9, `AddressOfCallBacks` as a VA, zero-terminated
VA entries, at most 64). Unmapped parts or parts without file data end the table (as in `pe_parse`); a real read
error gives `-1` + `errno`.

Status text (`steamstub_describe`, Polish, shown in the UI): `SteamStub 3.1 (x64)`, `SteamStub 3.1 (x64), start z TLS`,
`SteamStub 2.1 (x86)`, `niewspierane: SteamStub 2.1 (x86)` ("unsupported: …"),
`niewspierane: SteamStub (nieznany wariant, x86)`, `brak SteamStub` ("no SteamStub").

Short reason for the UI (`steamstub_reason_text`, Polish):

| `reason` | Text (English meaning) |
| --- | --- |
| 0 `NONE` | `""` |
| 1 `VARIANT` | “unrecognized header layout of this variant” (2.1: the SteamDRMP.dll code matches no known pattern) |
| 2 `TLS` | “TLS start without an unambiguous original call” |
| 3 `FLAGS` | “unknown header flags” |
| 4 `UNKNOWN` | “unrecognized wrapper variant” |
| 5 `LAYOUT` | “header does not match the file” |

### 2.1 TLS start (3.x) — model and conditions (wave 2, decision D1)

Facts from the report (§3.2 items 1 and 4): the candidate is a file whose **first TLS callback** points into
`.bind`; the header lies **right before the stub start address**, and the OEP field is where the stub hands over
control. Our conclusion (not from other code): for a TLS start the stub is called like a TLS callback and ends by
handing over to the **original first TLS callback** — that is what the OEP field stores, while the program entry
point was not changed. Removal = code decryption as for an entry-point start + **restoring slot 0** of the callback
array (`ImageBase + OEP`, as a VA, so an existing base relocation of that slot stays valid). The entry point stays.

The model is **self-checking** — removal only when every condition holds, otherwise refusal:

| Condition | When not met |
| --- | --- |
| the program entry point lies in a code section outside `.bind`, backed by file data | `REASON_LAYOUT` |
| the header OEP lies in a code section outside `.bind` | `REASON_LAYOUT` |
| OEP ≠ program entry point (the header would not say where the original callback is) | `REASON_TLS` |
| OEP ≠ any later callback in the array (the stub may have prepended itself — restoring would call it twice) | `REASON_TLS` |
| no later callback (slot ≥ 1) points into `.bind`, array ≤ 64 entries | `REASON_LAYOUT` |
| slot 0 is backed by file data | `REASON_LAYOUT` |

After writing, the copy is read back: slot 0 = OEP (in a code section outside `.bind`), `pe_parse` sees the same
first callback, the entry point is unchanged, and **no** TLS callback nor the entry point points into `.bind`
(otherwise `verify_failure=5`).

Risk: the meaning of the OEP field for a TLS start is not confirmed on a real game. A valid code address that is not
the original callback would pass verification and show up only when the game starts (the original is always kept).

### 2.2 Decision 2026-11-01: port from Playden (2.1 and 2.0, x86)

**The owner's decision (2026-11-01)** revokes the former decision D2 ("2.x detected only, Playden code forbidden").
Reason: Batman: Arkham Origins (Steam 209000) has SteamStub 2.1 x86 and was refused as
`niewspierane: SteamStub 2.1 (x86)` (`variant` 3, `reason` 1).

**Origin:** Playden — [leolobato/playden-ps5](https://github.com/leolobato/playden-ps5), GPL-3.0 licence,
commit `41a52fcab0c5436c3777b189ad5d381a639b1b1c`, file `src/runtime/steam_stub.cpp` (functions `FindHeader21`,
`SteamXor`, `DecryptDrmp`, `TailFields21`, `Inspect21`, `Inspect20`, `Apply`); the test generators follow
`tests/steam_stub_fixture.h` (`Build21`, `BuildOld`) and `runtime_steam_stub_test.cpp`. Playden reproduces the
behaviour of Steamless (atom0s); Steamless code was not read. The port is C11 in the module's style (our names and
comments), not pasted C++. Our project is GPL-3.0-or-later — the licences are compatible.

**Scope:** 2.1 and 2.0 (x86) only, entry-point start. 1.0 and 3.x stay our own implementation (Playden's 3.x model
differs from ours — §5).

#### 2.1 — model

1. The start function in `.bind` (up to 4 KiB from the entry point) is walked over the few instructions the stub uses
   (push/pop, `mov reg, imm32`, `mov dword [m], imm32`, `rep movs`, `lea`, `mov`, `add/sub/xor/cmp` with ModRM). The
   first `mov dword [m], imm32` = header VA, the second = the header's XOR key, `mov reg, imm32` = size in dwords. Any
   other instruction ends the walk → `REASON_LAYOUT`.
2. The header (72 bytes … 64 KiB) is a dword XOR chain from the key of step 1; the **payload** (≤ 256 KiB) continues
   the same chain. Header fields (shifted by −4 for a 0xD0-dword header, which lacks `LoadLibraryW`): payload VA @36,
   size @40, **app id @44**, offsets inside the payload: SteamDRMP.dll VA @60, size @64, XTEA keys @68.
3. **SteamDRMP.dll** (1 KiB … 16 MiB, multiple of 8) is XTEA-encrypted (32 rounds, keys = 4 payload dwords from @68)
   with an XOR chain of the previous stored 8-byte block (starting at `0x55555555`). After decryption (in managed
   memory) one of three patterns of five `mov reg,[payload+x]; mov [y],reg` pairs is searched (the `A3` form stores
   with shorter instructions). Their operands give the payload offsets of the flags, OEP (VA), code VA and size, AES key
   (`lea reg,[payload+disp32]`) and IV (`add eax, imm32`); `push`/absolute `mov` in between (builds such as
   Final Fantasy XIII) are stepped over. No pattern → `REASON_VARIANT`.
4. Flags: known `0x02 0x04 0x10 0x20`; others → `REASON_FLAGS`. `0x04` = code not encrypted (entry point only; the
   code fields may not exist).
5. Encrypted code: AES-256-CBC over the first `size` bytes of the code section; the IV is stored ECB-encrypted with
   the same key, **the first ciphertext block sits in the payload right after the IV**, the rest (`size − 16`) at the
   start of the section. The result (`size` bytes) goes to the start of the section. In `SteamStubInfo`:
   `code_size = size − 16` (the same CBC path as 3.x).

#### 2.0 — model

`mov esi, <header VA>` right after the prologue; the next `mov reg, imm32` (B8–BF) within 64 bytes = dword count;
header of 856, 884 or 952 bytes, XOR chain (`out[i]=raw[i]^raw[i-1]`). Fields (+4 for 884/952 — one more import):
flags @20, OEP (VA) @40, code size @48, code key @52, app id @56. Flag `0x04` = the code section (the one holding
`BaseOfCode`) is a dword XOR chain from the key @52 over `size` bytes (whole dwords) from the section start. Without
flag `0x04` only the entry point changes. Playden does not distinguish other 2.0 flags — we do not refuse them
(the entropy check guards against a wrong model).

#### 2.x removal and differences from Playden

- Entry point := OEP; **PE checksum := 0** (as Playden/Steamless do; 3.x and 1.0 still recompute it).
- Our safeguards stay: licence (app id from the 2.x header), a **copy** next to the original (Playden changes the
  file in place and keeps `.orig`), verification of the copy (PE, OEP in a code section outside `.bind`,
  entropy ≤ 7.2, TLS table), publication by `rename`.
- **`.bind` stays** in the file (Playden drops it when nothing uses it) — as for 3.x.
- Stricter than Playden: the OEP must lie in a code section (`CODE`/`EXECUTE`) outside `.bind`; for 2.1 the code VA
  must be the **start** of its section (Playden accepts any address inside the section but decrypts from its start),
  size ≥ 16; any TLS callback into `.bind` → `REASON_LAYOUT`.

| Refusal | Code |
| --- | --- |
| start function without a recognised header site; header < 72 bytes or > 64 KiB or not backed by file data | `REASON_LAYOUT` |
| payload > 256 KiB / outside the file; offsets outside the payload | `REASON_LAYOUT` |
| SteamDRMP.dll < 1 KiB, > 16 MiB, not a multiple of 8, outside the file | `REASON_LAYOUT` |
| no pattern in SteamDRMP.dll or an unrecognised tail (lea/add) | `REASON_VARIANT` |
| unknown 2.1 flags | `REASON_FLAGS` |
| OEP outside a code section or in `.bind`; 2.1 code not at a section start, size 0, not a multiple of 16, larger than the section | `REASON_LAYOUT` |
| 2.0: header ≠ 856/884/952 bytes; flag 0x04 with size 0 or larger than the `BaseOfCode` section | `REASON_LAYOUT` |
| a TLS callback points into `.bind` | `REASON_LAYOUT` |

Memory limits: the 4 KiB start buffer and the 2.0 header (≤ 952 bytes) on the stack; the 2.1 header, payload and
SteamDRMP.dll in managed memory (`memory_alloc`, together ≤ about 16.3 MiB, wiped and freed after detection). Out of
memory → `steamstub_detect` returns `-1`/`ENOMEM`.

**Result on a real file (2026-11-01, host):** Batman: Arkham Origins (209000) — 2.1, flags `0x26` (code not
encrypted), 768-byte header, app id 209000, OEP RVA `0xE13463` in `.text` (bytes `E8 … E9 …` — the usual MSVC CRT
start), `.text` entropy 6.618 → 6.618 bits/byte (no encryption), copy of 24,327,496 bytes, only the entry point and
the checksum differ; the copy is detected as `brak SteamStub` (no SteamStub).

## 3. Removal (`steamstub_unwrap_file`)

3.x format model (from the report facts §3.2): the code section was AES-256-CBC encrypted (no padding); the first
ciphertext block (16 bytes, "stolen") lies in the header, the rest at the start of the section data; the IV is stored
AES-256-ECB encrypted with the same key. `stolen block || section data` is decrypted and written from the section start.

**Two conventions of the "code size" field (settled 2026-11-01)** — chosen by the field value alone; the ranges do not
overlap:

| Size field (R) vs `SizeOfRawData` (S) | Meaning | Decrypted / written | Confirmed by |
| --- | --- | --- | --- |
| R + 16 ≤ S | bytes **after** the stolen block (own model) | block + R section bytes → R + 16 bytes | PS5 2026-10-25/26: two 3.1 games unwrapped (`steamstub.stage 8 5`, entropy 5.977 and 6.508), Kao the Kangaroo runs |
| R = S | **the whole section** (Playden `41a52fca`, `Inspect3`/`Apply`) | block + the first S − 16 section bytes → S bytes | host 2026-11-01: Beyond: Two Souls 3.1 x64 (below) |
| S − 16 < R < S, R not a multiple of 16, R > S | — | — | refused, `REASON_LAYOUT` |

For R = S, `SteamStubInfo.code_size` = S − 16 (as for 2.1), so both conventions use the same CBC path. This applies to
3.1 and 3.0 (field @68). For 3.0 Playden ignores the field and takes the whole `SizeOfRawData` — not ported (our @68
field is not confirmed on a real 3.0 game).

**Beyond: Two Souls (960990), host 2026-11-01:** 3.1 x64, flags 0, R = S = 20,687,360 (`.text`, `vsize` 20,687,007),
app id 960990, OEP RVA `0x45DE84` in `.text`, bytes at the OEP `48 83 EC 28 E8 D7 08 00 00 48 83 C4 28 E9 46 FE`
(`sub rsp,28h; call; add rsp,28h; jmp` — the MSVC x64 CRT start), `.text` entropy 8.000 → 6.432 bits/byte, events
`[1,5] [5,0] [6,6431] [7,0] [8,5]`, copy of 33,796,304 bytes; outside `.text` only the PE header changed (entry point,
checksum).

Steps:
1. `pe_parse` + detection; no wrapper → `STEAMSTUB_NOT_PRESENT` (nothing is written).
2. Licence check (`steamstub_licence_allows`): `confirmed==1`, `appid≠0`, the header app id equals `appid` or is in
   `owned[]` (e.g. when the executable belongs to another app owned by the account). A variant without an app id (1.0)
   needs only the confirmed game licence.
3. Unsupported variant → `STEAMSTUB_UNSUPPORTED`.
4. Streaming copy to `<destination>.tmp` (`O_CREAT|O_EXCL|O_NOFOLLOW`, 0644; a leftover of an interrupted run is
   removed first), 1 MiB buffer from `memory_budget`.
5. 3.x and 2.1 encrypted: decrypt the IV (ECB), then CBC in streaming mode: `stolen block || section data` → written
   from the start of the section data (`code_size+16` bytes). 2.0 with flag 0x04: dword XOR chain (`code_size` bytes)
   from the header key, streamed.
6. Content check: Shannon entropy of the decrypted code (or — without encryption — of the section holding the OEP)
   ≤ **7.2 bits/byte** (`STEAMSTUB_MAX_CODE_ENTROPY`) for ≥ 4 KiB; x86 code is about 5–6.5, AES data ≈ 8.
   A wrong key, a wrong format model or encrypted 1.0 code → `STEAMSTUB_VERIFY_FAILED` (nothing is published).
7. Entry-point start: entry point := OEP. TLS start: slot 0 of the TLS callback array := `ImageBase+OEP` (4 or 8
   bytes), entry point unchanged. Then the PE checksum is recomputed (`pe_compute_checksum`; 2.x: checksum := 0), `fsync`.
8. `pe_parse` of the copy again: valid PE, same architecture, section count and `ImageBase`; entry point = OEP
   (or unchanged for a TLS start), in a code section (`CODE`/`EXECUTE`), mapped, not `.bind`; TLS table of the copy:
   no callback points into `.bind`, and for a TLS start slot 0 = OEP (`SteamStubResult.tls_callback_rva`). Otherwise
   `STEAMSTUB_VERIFY_FAILED` with `verify_failure` 1 (PE), 2 (entry point) or 5 (TLS).
9. Identity check: `<destination>.tmp` must still be the file written and checked by this run (`fstat` of the
   descriptor = `lstat` of the path). If another process replaced it → `-1` + `EBUSY`; nothing is published and the
   foreign `.tmp` is not removed.
10. `rename(<destination>.tmp, <destination>)` + `fsync` of the directory. The `.bind` section stays in the file
   (it is not executed; removing it would change `SizeOfImage` and the file layout for no benefit).

Key, IV and stolen block are wiped (`volatile`) after use; so is the copy buffer.

A read error during detection is never reported as "no wrapper": `steamstub_detect` returns `-1` + `errno`.

Return codes: `0` removed, `1` no wrapper, `2` no licence, `3` unsupported, `4` verification failed, `-1` + `errno`
IO error (`EINVAL` when destination = source, a hard link, or `<destination>.tmp` = source; `ELOOP` when the source is
a symlink; `EBUSY` when another process replaced `<destination>.tmp`). When the error happens after `rename` (only the
directory `fsync`), the function returns `-1` although the copy is already published — the caller treats it as an
error and may retry.

Copy name: `steamstub_unwrapped_path("dir/Game.exe") = "dir/Game.ps5steam.exe"` — next to the original so the game
finds its DLLs and data. The game profile stores it in `GameProfile.unwrapped`; `game_launch.c` reuses the published
copy while it is not older than the original. The copy is removed with the game and on logout.

Threading: the function does IO and uses under 40 KiB of stack → worker thread only (2 MiB stack), never the UI.
Calls are **serialised by a process-wide lock** (`pthread_mutex`): every run for a destination uses the same
`<destination>.tmp` name (so a crash leftover is cleaned up by the next run); without the lock a second run deleted
the first run's temporary file and the first run's `rename` published the second run's partial, unchecked copy
(decision D7). `steamstub_detect` does not take the lock (read only).

## 4. Diagnostics `steamstub.stage`

| `result` | Stage | `error` |
| --- | --- | --- |
| 1 | detection finished | variant (0–6) |
| 2 | no wrapper | 0 |
| 3 | refused — no licence | 0 |
| 4 | variant unsupported | reason (`REASON_*`) |
| 5 | copy started | 0 |
| 6 | code decrypted/measured | entropy × 1000 |
| 7 | copy verified | 0 |
| 8 | copy published | variant |
| 9 | verification failed | 1 PE, 2 entry point, 3 entropy, 4 layout, 5 TLS table of the copy |
| 10 | IO error | `errno` |

No event contains app ids, paths or keys.

## 5. Known limitations

- The 3.x entry-point model is checked on real 3.1 games in both size conventions (§3); the TLS start and 3.0 only on
  synthetic files. The entropy, OEP and TLS checks prevent publishing a broken copy.
- ~~3.x model differs from Playden~~ — **settled 2026-11-01** (Beyond: Two Souls, R = S): both size conventions are
  handled (§3, decision D9).
- TLS start: the meaning of the OEP field (original first TLS callback) is an inference (§2.1); ambiguous cases are
  refused (`REASON_TLS`).
- 3.0 x64: the report gives one set of 3.0 offsets; we assume it for both architectures.
- OEP stored as VA or RVA: when ambiguous we take the RVA (since 2026-11-02; before: the VA) and report `oep_ambiguous`.
- The stub may also check other things than encryption (e.g. relocations in the code section) — unknown.
- 2.x (§2.2): the Playden model is confirmed on a real file only for 2.1 **without encryption** (Origins); the 2.1 AES
  and 2.0 XOR paths are checked only on synthetic files that follow Playden's fixture.
- When only the directory `fsync` fails after `rename`, the function returns `-1` although the copy is published.

## 6. Decision log

| Id | Decision | Rationale |
| --- | --- | --- |
| D1 | TLS start (3.x) removed by restoring slot 0 = OEP field; entry point unchanged | the only model consistent with "header before the stub start" + "OEP = hand-over target"; self-checking, ambiguous cases refused |
| D2 | ~~2.0/2.1 detected only~~ — **revoked 2026-11-01** (D8) | then: no public facts about OEP/code/keys; Steamless/Playden code forbidden |
| D3 | TLS slot restored as a VA (not an RVA) | the TLS callback array holds VAs; the slot's base relocation stays valid |
| D4 | Any remaining start path into `.bind` (any TLS callback) blocks removal (`REASON_LAYOUT`), also for 1.0 and 2.x | a copy that still starts the stub would decrypt the code a second time and crash |
| D5 | Ambiguous OEP (VA and RVA both point to code) — **RVA** + `oep_ambiguous`, no refusal (changed 2026-11-02; before: VA) | refusing would exclude most large x86 games; a real file settled it: Car Mechanic Simulator 2015 (3.1 x86) — RVA |
| D6 | `make_test_pe.py` (WP-E) unchanged; the 3.x TLS model built in `tests/test_steamstub.py` by reusing `wrap_v3` | file ownership rule; `wrap_v3(via_tls=True)` stays the test of the ambiguous case |
| D7 | `steamstub_unwrap_file` serialised by a process lock + identity check of `<destination>.tmp` before `rename` (`EBUSY`) | the shared `.tmp` name is needed for crash cleanup; concurrent calls published a foreign partial copy |
| D8 | (2026-11-01, owner's decision) 2.1 and 2.0 x86 removed — logic ported from Playden (GPL-3.0, `41a52fca`), §2.2 | Batman: Arkham Origins (2.1) did not start; module safeguards (licence, copy, verification, limits, `REASON_*`) unchanged; PE checksum cleared as in Playden |
| D9 | (2026-11-01) 3.x: code size = `SizeOfRawData` → Playden's "whole section" convention; R + 16 ≤ S → the existing model (kept) | Beyond: Two Souls was refused (`REASON_LAYOUT`); the existing model is confirmed on PS5 (two 3.1 games, Kao runs); disjoint ranges, so no guessing; a wrong key/model is caught by the entropy check |

## 7. PS5 trials (2.x)

The application with this change is **not deployed yet**. Order:

1. **Batman: Arkham Origins (209000), first start:** “Play” → the DRM stage creates `BatmanOrigins.ps5steam.exe`
   next to the original (`steamstub.stage` in the logs: `[1,3] [5,0] [6,6617] [7,0] [8,3]`), profile DRM "SteamStub
   removed"; the game reaches the menu and **the first scene** (gbe_fork as the Steam client). The original `.exe` is
   unchanged (size and date).
2. **Second start:** the next “Play” uses
 the **published copy** (no `steamstub.stage` events 5–8, copy date unchanged —
   the copy is current while it is not older than the original).
3. After “Verify files” or
 a game update the copy is recreated (the release hook removes it).
4. If the game fails after removal: record the exit code and runtime logs; rollback — delete
   `BatmanOrigins.ps5steam.exe` (the original is untouched) and set the game status manually.
