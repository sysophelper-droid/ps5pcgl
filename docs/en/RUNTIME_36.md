# Runtime 0.2.0-ps5steam.36

[Polska wersja](../RUNTIME_36.md)

A title-only release (no Wine changes), in the private layout inside title PPSA99587 ([RUNTIME_FETCH.md](RUNTIME_FETCH.md)).
Previous release: `0.2.0-ps5steam.35`. Published as the GitHub release `runtime-0.2.0-ps5steam.36` and downloaded by the
app since 1.3.0. Pinned in the lock on 2026-12-13 after a rebuild from scratch, two byte-identical runs.

| Fork patch | Change |
| --- | --- |
| 0105 | a game started from a tile ends the in-title host by its app id before `LoadExec("exit")` |
| 0106 | a game started from a tile returns to `/app0/eboot.bin` with the return words and `home=1` instead of ending the host |

## 1. Pin

| Item | Value |
| --- | --- |
| title `eboot.bin` (`fork.eboot_sha256`) | `feea025702ec7f5e26d851fa09b0c1d96935dbb556b771778ba6aaa4080b1b0e` |
| build id (`fork.eboot_build_id`) | `71cc025dde607e55e967db9ff39085f15a814a1d` |
| helper process loader `pw_child.elf` | `d9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5` |
| in-title host `pw.bin` (in the app zip) | `9a62f403c701cf61b17e5470a85fd105ed1590546767f6c0ff159d7e8550d639` |
| prefix template (1932 files, `.35` overlay) | `39dd25883f0dea23ba67aa53ae5a2f147e58fbff0cb25f63a6aefe39afe0161f` |
| in-title package `ps5pcgl-runtime-0.2.0-ps5steam.36.zip` (2476 files) | `b7b31120f119d8002cbe4bc4d908f98d984a14a0aeda25fa05670edfb605a689` |
| manifest `ps5steam-runtime.json` | `d7bd8b26cd9252453d60d5f1da25869872d9a90fe8f711205100110ab2ec22d7` |
| GitHub release zip (without `pw.bin`, `runtime_build.py publish`) | `d1939ef846086269206494a8bf5397340b79af2856f48db2d9ba0dd681977d37` |

Wine modules unchanged since `.33` (series of 277 patches, `fac27237…`).

## 2. Rebuild and reproducibility

In order, each step twice: `runtime_build.py title --in-title` (host `pw.bin` identical to the deployed and published one),
`title` (the title to pin), `template-overlay`, `package --in-title` — both runs byte-identical and identical to the package
published earlier without a pin; then `pin` and `verify --locks-only`. The published release and the pin in the app
(`src/runtime_pin_data.h`) stay valid. Lock copy for rollback: `.toolchain/runtime/package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json`.

## 3. Tests

`test_runtime*` 662 tests OK (8 skipped); before, 11 runtime tests failed because the release was not pinned.
