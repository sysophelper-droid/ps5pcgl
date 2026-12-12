# Own PE helper files (Windows)

[Polska wersja](README.md)

Small Windows libraries written in this project (GPL-3.0-or-later) that the app puts into a game's Wine prefix or game folder.
Each is built reproducibly by `scripts/pe_helpers_build.py` (the pinned LLVM 18.1.8: `clang` + `lld-link`, `llvm-dlltool` for
imports, `/Brepro`) into a generated header in `src/`, which is checked in — the app build needs no Windows compiler.
After a source change: `python3 scripts/pe_helpers_build.py`, then `tests.test_pe_helpers` and `tests.test_cef_proxy`.

| Folder | File | Header | Description |
| --- | --- | --- | --- |
| `steam2/` | `steam.dll` (x86) | `src/steam2_stub_data.h` | stand-in for the old Steam2 API of pre-2008 games — [docs/en/STEAM2.md](../docs/en/STEAM2.md) |
| `cef/` | `libcef.dll` (x86 and x64) | `src/cef_proxy_data.h` | CEF proxy: every export forwarded to the real `libcef_pcgl_real.dll` (the app writes the export table at launch, `src/cef_proxy.c`), `cef_initialize`/`cef_execute_process` add Chromium's one-process switches (no `--single-process` from Chromium 138 on); rules in `cef/cef_rule.h` — PEERS C39 P0 |
