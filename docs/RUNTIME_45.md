# Runtime 0.2.0-ps5pcgl.45 — Steam Online

[English version](en/RUNTIME_45.md)

Zmiany względem [wersji .44](RUNTIME_44.md) dla aplikacji 1.5.0. Zbudowany 25 grudnia 2026 r., jeden przebieg bez porównania powtarzalności. Próby na konsoli pozostają do wykonania.

## 1. Umowa z aplikacją

| Łatka | Możliwość manifestu | Zachowanie |
|---|---|---|
| 0164 | `debug_registers` | Wine 1307 włącza emulację Dr0–Dr7 przy `PW_DEBUG_REGS=1` wyłącznie w drzewie procesów CEG. |
| 0165 | `steam_online` | Tytuł czeka na obowiązkowy proces Steam i obsługuje powiadomienia oraz odpowiedzi L3 + R3. |
| 0166 | `steam_online` | Podczas gry online do dziennika trafiają tylko komunikaty stanu tytułu. |

Wymagana jest też możliwość `child_processes`. Aplikacja odczytuje nowe flagi z zainstalowanego manifestu poza zajętą maską 32-bitową. Wersja .44 nie udostępnia opcji online.

## 2. Gotowość

Tylko ścieżka `ps5pcgl/steam-host.ready` w `PW_HELPER_READY` wymaga potwierdzenia. Przed startem pomocnika wątek Wine otwiera kanał aktualnego prefiksu. Wymagane są działający mechanizm procesów potomnych, sukces pomocnika i wynik `pw_online_ready` równy 1. Limit to 90 s lub 120 s z CEG. Koniec procesu, spóźniona lub błędna odpowiedź przerywają start. Diagnostyka używa kodów stanu i etapu. Pozostali pomocnicy są opcjonalni.

[Zależności](DEPENDENCIES.md) opisują pochodzenie kanału i łatek Wine 1034 i 1059 z Playden. Po zmianie Wine przebuduj cały ntdll według [procedury runtime’u](RUNTIME_BUILD.md).

## 3. Weryfikacja i wycofanie

Uruchom `tests.test_runtime45`, `tests.test_runtime_prospero`, `tests.test_runtime_launch` i `tests.test_steam_online`. Sprawdź serię w obu kolejnościach i pakiet po przypięciu sum. Na konsoli sprawdź start offline, odmowę po przerwaniu logowania, zaproszenie, CEG, powrót z kafelka i usunięcie sesji. Przed próbą Steam Cloud wykonaj kopię zapisów.

Przed powrotem do .44 wyłącz zapamiętywanie i wybierz offline. Poniższe polecenia wymagają zachowanego pakietu .44 oraz zgody na wdrożenie.

```sh
python3 scripts/runtime_deploy.py --host "$PS5_HOST" --dry-run --lock ".toolchain/runtime/package/0.2.0-ps5pcgl.44-in-title/UPSTREAM-0.2.0-ps5pcgl.44.json"
python3 scripts/runtime_deploy.py --host "$PS5_HOST" --lock ".toolchain/runtime/package/0.2.0-ps5pcgl.44-in-title/UPSTREAM-0.2.0-ps5pcgl.44.json"
```

## 4. Pakiet

Względem .44 zmieniły się `ntdll.prx` i program tytułu. Szablon Windows ma te same pliki.

| Plik | SHA-256 |
|---|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.45.zip` | `c42946a0f262793b6527598fb8a352a6f77c100e39fbc8a2f66eb416816bbfad` |
| `ps5pcgl-template-0.2.0-ps5pcgl.45.zip` | `91a3632de36e40c5b84a82d129800b04d479b2a65d4f1c9a287fe7bc3978f41a` |
| `ps5pcgl-runtime.json` | `3d2ab584b17915d8871adc46d58f40ca3156ea58101418340d1606b4369d9835` |
| `pw.bin` | `513d294010120111563d225f85a26e71775ac56d4480ade37576fe58c4064692` |

Archiwum wydania w `dist/release/runtime-0.2.0-ps5pcgl.45/` ma 385 414 663 bajty. Nie zawiera
`lapy.elf` ani `pw.bin`. Pośredni ZIP w `.toolchain/runtime/package/0.2.0-ps5pcgl.45-in-title/`
zawiera jeszcze `pw.bin` i inny manifest. Oba archiwa zawierają `pw_child.elf`.
Zmiana tego pliku zmieniłaby sumę archiwum wydania. `tests.test_runtime45` sprawdza przypięcie
oraz bajty i zawartość lokalnego ZIP-a wydania, jeśli jest dostępny.

## 5. Pliki wykonywalne a zgłoszenia #22, #23, #24 i #26

Ocena dotyczy zależności od kodu startowego SDK w wersji 1.5.0 i runtime .45. Nie testowaliśmy
na konsoli firmware 14.00–14.42. Awaria pomocnika może ograniczyć funkcje działającego tytułu.

| Plik | Sposób startu | Zależny od kodu startowego SDK payloadów |
|---|---|---|
| `lapy.elf` | elfldr, osobny plik aplikacji | Tak |
| `presence.elf`, `tile_remover.elf` | elfldr, osadzone w aplikacji | Tak |
| `psfwd/launcher.elf` | elfldr, osobny plik oraz kopia osadzona w kafelku | Tak |
| `ps5pcgl-install-screen.elf`, `ps5pcgl-update-screen.elf`, `ps5pcgl-repair-screen.elf`, `ps5pcgl-reregister-screen.elf` | pldmgr, narzędzia utrzymania instalacji | Tak |
| `ps5pcgl-hello.elf` | TCP lub pldmgr, warianty diagnostyczne | Tak |
| `ps5pcgl-performance.elf`, `ps5pcgl-native-probe.elf` | pldmgr, sondy deweloperskie | Tak |
| `pw_child.elf` | elfldr, procesy potomne runtime'u | Tak |
| `ntdll.prx.elf` | moduł Wine ładowany w procesie potomnym | Nie |
| `eboot.bin`, `psfwd/eboot.bin`, `pw.bin` | natywne programy tytułów, host runtime'u przez LoadExec | Nie |

Osobny, starszy wariant dla PPSA99995 ma własny `lapy.elf`. Nie należy on do wydania w tytule.
Pliki pośrednie linkera oraz biblioteki PRX nie startują jako samodzielne payloady.
