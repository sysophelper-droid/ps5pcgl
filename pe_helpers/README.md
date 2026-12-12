# Własne pomocnicze pliki PE (Windows)

[English version](README.en.md)

Małe biblioteki Windows pisane w tym projekcie (GPL-3.0-or-later), które aplikacja kładzie w prefiksie Wine gry albo w folderze
gry. Każda jest budowana powtarzalnie przez `scripts/pe_helpers_build.py` (przypięty LLVM 18.1.8: `clang` + `lld-link`, dla
importów `llvm-dlltool`, `/Brepro`) do wygenerowanego nagłówka w `src/`, który jest w repozytorium — build aplikacji nie
potrzebuje kompilatora Windows. Po zmianie źródła: `python3 scripts/pe_helpers_build.py`, potem `tests.test_pe_helpers`
i `tests.test_cef_proxy`.

| Folder | Plik | Nagłówek | Opis |
| --- | --- | --- | --- |
| `steam2/` | `steam.dll` (x86) | `src/steam2_stub_data.h` | zastępnik starego API Steam2 dla gier sprzed 2008 r. — [docs/STEAM2.md](../docs/STEAM2.md) |
| `cef/` | `libcef.dll` (x86 i x64) | `src/cef_proxy_data.h` | pośrednik CEF: wszystkie eksporty przekazane do prawdziwej `libcef_pcgl_real.dll` (tablicę eksportów dopisuje aplikacja przy uruchomieniu, `src/cef_proxy.c`), `cef_initialize`/`cef_execute_process` dokładają przełączniki Chromium „w jednym procesie” (od Chromium 138 bez `--single-process`); reguły w `cef/cef_rule.h` — PEERS C39 P0 |
