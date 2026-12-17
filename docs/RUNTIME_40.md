# Runtime `0.2.0-ps5pcgl.40` — większy licznik FPS, podpowiedź w języku aplikacji, zmiana pada w grze

[English version](en/RUNTIME_40.md)

2026-12-17. Lokalna wersja testowa dla aplikacji 1.4.6. Poprzednie wydanie opisuje [RUNTIME_39.md](RUNTIME_39.md).
Próby na PS5 czekają na zgodę właściciela.

## 0. Kontrakt aplikacja ↔ runtime

| Łatka | Możliwość manifestu | Wiersz w profilu gry |
| --- | --- | --- |
| 0123 | `hud_xl` | `[hud]` → `size = 3` |
| 0124 | `stall_hint` | `[stall]` → `text_hint` |
| 0125–0127, Wine 1280–1281 | `pad_switch` | `[overlay]` → `pad_switch = on` |

Aplikacja czyta te trzy flagi osobno, poza 32-bitową maską. Dla starszego parsera z obsługą HUD wybiera rozmiar 2 zamiast 3. Podpowiedź i przełączanie kontrolera zapisuje tylko przy odpowiedniej fladze.

## 1. Nakładki

W rozmiarze XL na kursorze 64×64 z powiększeniem 2× liczba FPS zajmuje 21 wierszy pikseli, czyli 42 po powiększeniu. Pod nią są czas klatki w ms i użycie CPU oraz GPU w procentach. Liczby zaokrąglamy do całych, brak odczytu pokazuje kreska. Pozostałe rozmiary pokazują siedem statystyk. Zobacz [PERF_OVERLAY.md](PERF_OVERLAY.md).

Przy zatrzymanym obrazie kursor mieści do trzech wierszy podpowiedzi o zamknięciu gry. Jeśli tłumaczenie jest puste lub dłuższe, tytuł pokazuje całą wbudowaną podpowiedź PL/EN. Pozostałe wiersze pokazują komunikat i czas. Przygotowanie gry ma do dyspozycji wszystkie sześć wierszy.

## 2. Kontroler gracza 1

Opcja domyślnie wyłączona. Wymaga menu gry i trybu Xbox, DualSense lub PlayStation (DualShock 4). Łatka 0127 rozdziela oba wybory. W menu Options + Create wybierasz typ pada. Przytrzymaj Create + trójkąt przez około sekundę, aby przełączać sterowanie w kolejności pad → mieszane → klawiatura → pad. W trybie klawiatury wybrany pad pozostaje podłączony i przekazuje neutralny stan. Przy wyłączonej zmianie pada tryby Sony działają jak dotychczas. Użyj razem poprawionej aplikacji 1.4.6 i pasującego `pw.bin`.

Tytuł usuwa odziedziczone `PW_PAD_SWITCH`, odrzuca tę zmienną w `[debug]` i ustawia ją dopiero po odczytaniu wyboru z profilu.

Wine 1281 ładuje xinput1_3 dla przełączania. Wine 1280 obsługuje zmianę urządzenia HID. Numer żądania wiąże potwierdzenie z ostatnim wyborem. Po odłączeniu następuje ok. 0,5 s przerwy. Po trzech nieudanych próbach utworzenia urządzenia Wine próbuje przywrócić poprzednie. Zmiana dotyczy tylko gracza 1. Przy włączonej opcji urządzenie tworzy tylko proces tytułu z aktywnym żądaniem. Procesy pomocnicze pomijają ten krok.

Menu pozwala zmieniać pad po pierwszym potwierdzeniu. Uwzględnia także potwierdzenie późniejsze niż 5 s i powrót do Xbox po utracie urządzenia. Zmiana trybu zatrzymuje wibracje, zachowuje opór spustów z profilu i odrzuca spóźnione wibracje XInput dla gracza 1 w trybie Sony.

Kolejka Raw Input zachowuje kolejność pojawienia się i znikania urządzeń. Bez okna na pierwszym planie powiadomienia czekają w kolejce. Wine nadal odświeża listę urządzeń i potwierdza zmiany. Przed zapełnieniem 64 miejsc wątek wstrzymuje zmiany pada. Raporty i komunikaty okien czekają na odświeżenie przez maksymalnie 2 s. Wykrywanie okien powtarza się co 5 s po zmianie. Okna mogą otrzymać komunikat także bez rejestracji. Niektóre gry odczytują kontrolery tylko przy starcie.

## 3. Sprawdzenie na hoście

`scripts/fork.py check --wine` sprawdził 126 łatek. Testy C z ASan/UBSan objęły obraz HUD, podpowiedź i timer, profil gry, trasę wejścia, zmianę żądania, przywracanie urządzenia, kolejkę i okna. `tests/test_runtime40.py` sprawdza przypięcia i lokalne archiwa.

## 4. Budowy

Identyfikator tytułu `8904f9dd91ff361b120dd0d1a85e62d580cfb587`. Seria Wine (290 łatek) `6751f46a59eb35dc8eeac9b6876d0968c6377b5ca49d2682c0f683b170ad2fc9`. Moduły Wine pochodzą z dwóch zgodnych nocnych kompilacji. Po łatce 0127 oba warianty tytułu i archiwa zbudowano raz, bez ponownego porównania powtarzalności.

| Krok | Polecenie | Wynik |
| --- | --- | --- |
| Moduły Wine | `python3 scripts/runtime_build.py wine-ps5` | Zmieniło się 13 modułów względem `.39`. Poniżej sumy nowych plików. |
| Tytuł i host | `python3 scripts/runtime_build.py title`, potem `title --in-title` | `eboot.bin` i `pw.bin`, testy w `host_tests.log`. |
| Szablon | `python3 scripts/runtime_build.py template-overlay` | Pliki z `.39` z numerem `.40`. |
| Przypięcie i pakiet | `python3 scripts/runtime_build.py pin --derivation … --changed …`, potem `package --in-title` | Kopia locka w `.toolchain/runtime/package/0.2.0-ps5pcgl.40-in-title/`. |
| Lokalne pliki wydania | `python3 scripts/runtime_build.py publish` | Generuje `dist/release/runtime-0.2.0-ps5pcgl.40/` i `src/runtime_pin_data.h` na dysku. Pliki pozostały lokalne. |

| Plik | Bajty | SHA-256 |
| --- | ---: | --- |
| `title/eboot.bin` | 359391 | `90d8e866e407b946e7c33042aec0d9c298ba5619923b2c551398365aef42b4af` |
| `pw_child.elf` | 205816 | `d9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5` |
| `pw.bin` | 360207 | `d8d2e1783251a5f4286dd14a1499dafb54aa27053154ddc58c5363376874ac10` |
| `in-title ZIP` | 374498610 | `ee1fc7ba0a87a8960b700a8cf5451ce9980becd2f966eb5e98582cbd31b3833a` |
| `package.json` | 21304 | `27860dd318698d22566f278961758f022e577f5e2b2b4cab26960311680914fa` |
| `runtime ZIP` | 374311845 | `6e025968051843424d183154fd4e2d253176ef51f39c055191c61ed8673a6cbe` |
| `ps5pcgl-runtime.json` | 502538 | `5c4f38f28e8567bcbe9d9ce819a87b05e0c115f01e3c522d51b26586190442b1` |
| `template-build ZIP` | 150557642 | `72dbb1426ba1d9e7795e97772b2c2db7ca124f5b5e3759daca5435ee6e74af19` |
| `template ZIP` | 150526682 | `f2a94b71837563d60b06888caef1495965e1cf9035f4a369a60bc54721131eab` |
| `release.json` | 1532 | `49c57f686ab1c2d98ea8bd5f333e963145ffe5cc9ac2e05616b4b30a70cabce9` |
| `UPSTREAM-0.2.0-ps5pcgl.40.json` | 315394 | `0df0c4fe1e23be6c91c98246551964562ec8b990abcca37ce001c84eddb2250f` |
| `x86_64-unix/ntdll.prx` | 898066 | `f967db59ef629bb10415751fdfdf98174f88fda3abe22118a116e0df2cef9864` |
| `x86_64-unix/xinput1_3.prx` | 11334 | `3337ecd7c851030b9a7b4ab1459d88e1e005b819c5d93871a4ee97096a3b1fcf` |
| `x86_64-windows/ntdll.dll` | 4804552 | `3494d78e0f55989924e7a8c13d26a2695f7cde3562615f7dc2445845c8112d16` |
| `x86_64-windows/xinput1_3.dll` | 651474 | `c6d8983a9333965f51ea6a7c9ff6a728aa6dbc50648c185701357d2ef1f3f967` |
| `i386-windows/ntdll.dll` | 3793502 | `800687fb81de614cbc83a91b3c2b6ddf7233972664d7a857c9ce3093d613e838` |
| `i386-windows/xinput1_3.dll` | 574635 | `a6f37d23c01afb836e9416804bde993220687a971d3e672dcfc0529c7f48616f` |
| `x86_64-windows/dinput.dll` | 1792176 | `471273df0bc6f872c93e6db17f6778a8bc1bbaed6a104f3a23da04682d2930fd` |
| `i386-windows/dinput.dll` | 1506822 | `3d24d96c721fa565bbfb965ed88315a80ab667a1ed4b52721df818654acfb879` |
| `x86_64-windows/dinput8.dll` | 1787532 | `1f546d0bd8eebfea206d7235809512d98abfaed0411e871dc89f3b2d75b6b12e` |
| `i386-windows/dinput8.dll` | 1502420 | `29e009cd69dac062a86646f1061a4ab1884f77b6352b5dffb3e609995c98d2b1` |
| `x86_64-windows/windows.gaming.input.dll` | 1815488 | `89230be46ba507103b30ff7891c248f7a799a5065c66f467fc503becffcb7f80` |
| `i386-windows/windows.gaming.input.dll` | 1470935 | `b4922759af4e020de23455863915c773ee97c51aa216fb990161dc31e1c6f955` |
| `x86_64-unix/ntdll.prx.elf` | 1020884 | `78d1b35d77ac6ea5d7d2ca8e2efc7c07139cafed4091ce48a4cf19f92ea61d30` |

## 5. Próba na konsoli i wycofanie

Sprawdzić najpierw sterowanie przy wyłączonej opcji. Następnie włączyć zmianę w jednej grze, sprawdzić każdą parę kontrolerów i powrót z menu PS. Porównać XL z rozmiarem 2 przy 1440p oraz 4K. Przy zawieszeniu sprawdzić licznik czasu i przytrzymanie Options w PL i EN.

Do wycofania przywrócić aplikację 1.4.5 razem z jej hostem `pw.bin` i runtime’em `.39`. Poniższe polecenia dotyczą runtime’u po zgodzie na próbę.

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.39-in-title/UPSTREAM-0.2.0-ps5pcgl.39.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.39-in-title/UPSTREAM-0.2.0-ps5pcgl.39.json
```
