# Runtime `0.2.0-ps5steam.17` — zrzut wątków o zadanym czasie (Horizon Zero Dawn)

[English version](en/RUNTIME_17.md)

Stan: 2026-11-03, **wdrożony** (HTTP: 1922 pliki wysłane) z aplikacją 1.0.16 / `e0bd5f6cf125`; czeka na próbę H3. Wcześniej: `0.2.0-ps5steam.16` ([RUNTIME_16.md](RUNTIME_16.md)). Kontrakt aplikacja ↔ runtime
bez zmian (bez nowej możliwości). Aplikacja: 1.0.16.

| Łatka | Co |
| --- | --- |
| fork **0052** | `[debug] env = PW_THREAD_DUMP_MS=<ms>` (1000–600000): tytuł raz zrzuca wątki o tym czasie od startu (dwie rundy, Wine 0995), niezależnie od klatek; log `PW_WINE64 thread dump at_ms=…`, `thread dump requested …`, `stall threads …` |

## 1. Powód

Na `.16` HZD wyświetla ~58 czarnych klatek/s (`vk_flips` rośnie, `vk_queued=0`), więc czujka zatrzymań nigdy nie zaczyna zatrzymania
i nie zrzuca wątków. Wcześniejsze próby: bez `VK_KHR_present_wait`, bez `VK_EXT_descriptor_buffer`, `graphicsconfig.ini` z PC
poprawiony pod konsolę (monitor 0, 1920×1080, bez DLSS) — nadal czarno. Inne gry D3D12 działają (zgłoszenie).

## 2. Aplikacja 1.0.16

Dla HZD (Steam 1151640) wiersz `PW_THREAD_DUMP_MS=30000`, gdy wolne są dwa wiersze `env` (jeden zostaje na
`VKD3D_DISABLE_EXTENSIONS` generatora); starszy tytuł ignoruje zmienną. Każdy inny profil może dopisać ten wiersz w edytorze.

## 3. Planet Coaster (Steam 493340) — Denuvo

Komunikat przy starcie pochodzi z zabezpieczenia **Denuvo** w `PlanetCoaster.exe` (sekcje `.xtext`, `.xcode`, `.xtls`, `.xpdata`,
`.srdata`, punkt wejścia w `.xtext`; w pliku tabela tekstów w wielu językach: „Steam is currently in Offline Mode, for the first
launch go in Online Mode … Go Online…”, po polsku „Steam jest aktualnie w trybie Offline …”). Denuvo przy pierwszym uruchomieniu
aktywuje grę online biletem z prawdziwego klienta Steam; emulator Steamworks (gbe) go nie wydaje. Jak GTA IV (launcher Rockstara):
nie do obejścia — w [GAME_COMPATIBILITY.md](GAME_COMPATIBILITY.md) jako niewspierana.

## 4. Próby na PS5

- H3. HZD: po ~30 s w logu `thread dump requested` i `stall threads n=…` — gdzie stoi główny wątek.

## 4a. Wynik H3 (2026-11-03)

Zrzut po 30 s (55 wątków, dwie rundy): główny wątek `0024` nie odpowiada (wykonuje kod gry, nie czeka w Wine), wątki robocze Decimy i `d3d12core` (VKD3D) śpią — bez zakleszczenia i bez czekania na GPU. Gra nie ładuje XInput (`xinput=0`), ładuje `hid.dll`, odpytuje klawiaturę; w trybie klawiatury klawisze dochodzą (`inputs=124`, `key_state=53`), ekran nadal czarny. Wniosek: HZD działa i rysuje czarne klatki — przyczyna w renderowaniu, nie w oczekiwaniu.

## 5. Wycofanie

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.16/UPSTREAM-0.2.0-ps5steam.16.json
```

## 6. Sumy

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| łatka `0052-ps5steam-PW_THREAD_DUMP_MS-dumps-the-threads-at-a-se.patch` | `8cd9fedd64fc2c0e3c44a213a3398ec8c461af1d104c39542f536f5df2eaa059` | tytuł |
| `eboot.bin` | `1b63d448217224b15c61a177213db2281ee4b587656aa710e934159c2d4e885f` | fork 0042–0052 |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.17.zip` | `f336dabbe001562b42817d25671685fa9856a6266c7bc53aebb37425e09ef174` | 2387 plików; manifest `3d1cbef3faf8e37eec8c158a975d6df311335b7ccf3e90e9a4ede39091545cec`; moduły Wine jak w `.16` |
| szablon `ps5steam-template-0.2.0-ps5steam.17.zip` | `7cf5302aa3382b58931658f164e12f272e4636da9b3f66e85b98321116e4ecf6` | zawartość `.16` |
