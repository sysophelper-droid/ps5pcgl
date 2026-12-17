# Runtime `0.2.0-ps5pcgl.40` — większy licznik FPS, podpowiedź w języku aplikacji, zmiana pada w grze

[English version](en/RUNTIME_40.md)

2026-12-17. Lokalna wersja testowa dla aplikacji 1.4.6. Poprzednie wydanie opisuje [RUNTIME_39.md](RUNTIME_39.md).
Próby na PS5 czekają na zgodę właściciela.

## 0. Kontrakt aplikacja ↔ runtime

| Łatka | Możliwość manifestu | Wiersz w profilu gry |
| --- | --- | --- |
| 0123 | `hud_xl` | `[hud]` → `size = 3` |
| 0124 | `stall_hint` | `[stall]` → `text_hint` |
| 0125–0129, Wine 1280–1282 | `pad_switch` | `[overlay]` → `pad_switch = on` |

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

**Łatki 0128–0129 i Wine 1282.** Tytuł włącza zmianę pada po przyjęciu pierwszego żądania przez moduł wejścia. Gdy wywołanie Wine zawodzi lub nie zwraca numeru żądania, proces gry nadal może utworzyć stałe urządzenie HID z profilu. Przy aktywnej zmianie pada pomocnik nie przejmuje urządzenia, także gdy tylko środowisko natywne wskazuje proces potomny. Pięć sekund na pierwszą odpowiedź liczy się od obrazu gry (GDI lub Vulkan). Wcześniejsze potwierdzenie działa od razu. Przy kolejnych żądaniach pięć sekund liczy się od wyboru w menu.

Moduł wejścia łączy raporty z nowego pada Sony do czasu zgodnego potwierdzenia. Nowsze żądanie usuwa oczekujące zapisy. Tytuł odbiera dane wyłącznie dla właściwego typu pada. Przytrzymanie Create + △ na chwilę pokazuje kolor trybu i wywołuje impulsy wibracji. Po zakończeniu każdego efektu wracają ostatni kolor i siła wibracji ustawione przez grę, także gdy gra zmieniła je w trakcie sygnału. Efekty spustów działają niezależnie. Moduł wejścia zachowuje pole diod gracza. Tytuł nie steruje poszczególnymi diodami gracza.

## 3. Sprawdzenie na hoście

`scripts/fork.py check --wine` sprawdził 128 łatek. Testy C z ASan/UBSan objęły obraz HUD, podpowiedź i timer, profil gry, trasę wejścia, zmianę żądania, przywracanie urządzenia, kolejkę i okna. `tests/test_runtime40.py` sprawdza przypięcia i lokalne archiwa.

## 4. Budowy

Identyfikator tytułu `aa924869e60839c522a166a3ab5c602ef62c85fa`. Seria Wine (291 łatek) `ff07be2c442d12c7755e36cf70cf8b212cb98c5850ab0f8387da5e0ede8645b3`. Po przeglądzie jeden przebieg w dzień (bez porównania powtarzalności).

| Krok | Polecenie | Wynik |
| --- | --- | --- |
| Moduły Wine | `python3 scripts/runtime_build.py wine-ps5` | Zmieniło się 13 modułów względem `.39`. Poniżej sumy nowych plików. |
| Tytuł i host | `python3 scripts/runtime_build.py title`, potem `title --in-title` | `eboot.bin` i `pw.bin`, testy w `host_tests.log`. |
| Szablon | `python3 scripts/runtime_build.py template-overlay` | Pliki z `.39` z numerem `.40`. |
| Przypięcie i pakiet | `python3 scripts/runtime_build.py pin --derivation … --changed …`, potem `package --in-title` | Kopia locka w `.toolchain/runtime/package/0.2.0-ps5pcgl.40-in-title/`. |
| Lokalne pliki wydania | `python3 scripts/runtime_build.py publish` | Generuje `dist/release/runtime-0.2.0-ps5pcgl.40/` i `src/runtime_pin_data.h` na dysku. Pliki pozostały lokalne. |

| Plik | Bajty | SHA-256 |
| --- | ---: | --- |
| `title/eboot.bin` | 359759 | `37c170ec026219831d5e614ff71ea5bd8bc85313a1ada3fd9fa00b414ad0bf47` |
| `pw_child.elf` | 205816 | `d9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5` |
| `pw.bin` | 360527 | `8539b08cf93ef88361961a04ca1e5e36f0ae36721ee07840043fcb685bc47c43` |
| `in-title ZIP` | 374509741 | `a5bcaf3b0977205fc9d65cdcbde557ec8aa8cc6f2934bc38f8a9761c9e06965a` |
| `package.json` | 21304 | `bf1d2fb25cc9f3cc932ebfc33a1cb921315966b0a7031d62d686db10508182fd` |
| `runtime ZIP` | 374322765 | `c2c8b4c9e733bdf4d45e49edbd28c7bee210ea4f2107c25db24c95e683b35440` |
| `ps5pcgl-runtime.json` | 503258 | `a3786e0f236b8004c296ea67773ec69c8ded12e3a9f653879c9f64fe6923c553` |
| `template-build ZIP` | 150557642 | `72dbb1426ba1d9e7795e97772b2c2db7ca124f5b5e3759daca5435ee6e74af19` |
| `template ZIP` | 150526682 | `f2a94b71837563d60b06888caef1495965e1cf9035f4a369a60bc54721131eab` |
| `release.json` | 1532 | `10c5220a429be7d4ece9c205e026c8d53ce1f2f160b4dee0871dc9a8fc774dc3` |
| `UPSTREAM-0.2.0-ps5pcgl.40.json` | 316331 | `cb9969bbd62b61f5a8ce6bd8e9043e18eb880f91ebec1d983e44ae4db524ce65` |
| `x86_64-unix/ntdll.prx` | 898642 | `a3d9930e100cb0a0fe5633e8bbf4785e5bc59e9112ff2a4f22eeced84b250aba` |
| `x86_64-unix/xinput1_3.prx` | 11430 | `35010027815139bb48ad39e88a0e3e02219e3a86aea69dc858eac8d05eade62f` |
| `x86_64-windows/ntdll.dll` | 4804552 | `3494d78e0f55989924e7a8c13d26a2695f7cde3562615f7dc2445845c8112d16` |
| `x86_64-windows/xinput1_3.dll` | 655570 | `0ade7e67a2fe5905bcf5de8b89fbd1e2547188ab3234b0614fbc589abed624ef` |
| `i386-windows/ntdll.dll` | 3793502 | `800687fb81de614cbc83a91b3c2b6ddf7233972664d7a857c9ce3093d613e838` |
| `i386-windows/xinput1_3.dll` | 574635 | `aae5db11b334616788069047393b5705989aaa88493585f6de9b58747be14320` |
| `x86_64-windows/dinput.dll` | 1792176 | `471273df0bc6f872c93e6db17f6778a8bc1bbaed6a104f3a23da04682d2930fd` |
| `i386-windows/dinput.dll` | 1506822 | `3d24d96c721fa565bbfb965ed88315a80ab667a1ed4b52721df818654acfb879` |
| `x86_64-windows/dinput8.dll` | 1787532 | `1f546d0bd8eebfea206d7235809512d98abfaed0411e871dc89f3b2d75b6b12e` |
| `i386-windows/dinput8.dll` | 1502420 | `29e009cd69dac062a86646f1061a4ab1884f77b6352b5dffb3e609995c98d2b1` |
| `x86_64-windows/windows.gaming.input.dll` | 1815488 | `89230be46ba507103b30ff7891c248f7a799a5065c66f467fc503becffcb7f80` |
| `i386-windows/windows.gaming.input.dll` | 1470935 | `b4922759af4e020de23455863915c773ee97c51aa216fb990161dc31e1c6f955` |
| `x86_64-unix/ntdll.prx.elf` | 1021028 | `badde61285013ca9da7d4c065377ffb4893687834fcda61dc0d1262736760f72` |

## 5. Próba na konsoli i wycofanie

Sprawdzić najpierw sterowanie przy wyłączonej opcji. Następnie włączyć zmianę w jednej grze, sprawdzić każdą parę kontrolerów i powrót z menu PS. Porównać XL z rozmiarem 2 przy 1440p oraz 4K. Przy zawieszeniu sprawdzić licznik czasu i przytrzymanie Options w PL i EN.

Do wycofania przywrócić aplikację 1.4.5 razem z jej hostem `pw.bin` i runtime’em `.39`. Poniższe polecenia dotyczą runtime’u po zgodzie na próbę.

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.39-in-title/UPSTREAM-0.2.0-ps5pcgl.39.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.39-in-title/UPSTREAM-0.2.0-ps5pcgl.39.json
```
