# PS5 PC Game Launcher

[English version](README.md)

Homebrew dla PlayStation 5 z jailbreakiem, które uruchamia **posiadane gry PC na Windows** natywnie na konsoli.
Logujesz się do **Steam**, **Epic Games Store** albo **GOG**, skanując telefonem kod QR, przeglądasz prywatną
bibliotekę, pobierasz i instalujesz gry na konsolę albo na dysk USB i uruchamiasz je przez runtime oparty na Wine.
Całość obsługuje się padem DualSense.

> Projekt niezwiązany z Sony Interactive Entertainment, Valve, Epic Games ani GOG i nieautoryzowany przez nie.
> Nie rozpowszechniamy plików gier: każda gra pochodzi z Twojego konta albo Twojej kopii.

⭐ **Jeśli projekt Ci się podoba, proszę o gwiazdkę na górze tej strony.**

## Funkcje

- **Konta:** Steam (Steam Guard QR), Epic Games Store (kod urządzenia jako QR), GOG i gry lokalne (USB albo `/data`).
  Aplikacja działa z dowolnym pojedynczym kontem, a dla gier lokalnych także bez konta.
- **Biblioteka:** prywatna biblioteka z okładkami, szczegółami, czasem gry, wyszukiwaniem i sortowaniem. Gry Steam,
  Epic, GOG i lokalne w jednym widoku.
- **Pobieranie:** instalacja, weryfikacja, przenoszenie i odinstalowanie gier w pamięci konsoli albo na dysku USB exFAT.
- **Uruchamianie:** gry Windows działają przez fork [prospero-win](https://github.com/mpereiraesaa/prospero-win)
  (Wine, DXVK, VKD3D-Proton, Mesa RADV), z profilami gier: grafika, parametry, sterowanie i funkcje DualSense.
- **Kafelki gier:** dodawaj zainstalowane gry do ekranu głównego PS5 i uruchamiaj je bezpośrednio z kafelków.
- [**Steam Online (eksperymentalne)**](docs/STEAM_ONLINE.md) pozwala włączyć grę online, zapraszać znajomych i synchronizować Warsztat. Domyślnie gry działają offline.
- **Zapisy w chmurze:** Steam Cloud, Epic i GOG.
- **Interfejs:** polski i angielski, gotowy na tłumaczenia społeczności ([docs/I18N.md](docs/I18N.md)).

## Tylko posiadane gry

Launcher pokazuje i uruchamia wyłącznie gry, które posiada Twoje konto. DRM SteamStub jest zdejmowany tylko z lokalnej
kopii gry i dopiero po potwierdzeniu licencji na Twoim koncie. Na wywołania Steamworks gier, które posiadasz, domyślnie odpowiada
offline [gbe_fork](https://github.com/Detanup01/gbe_fork). Launcher nie odblokowuje niekupionych gier i nie zawiera do
tego narzędzi.

## Wymagania

- PS5 z jailbreakiem pozwalającym na homebrew i programem rejestrującym kafelki z folderów `/data/homebrew/`
  (np. ShadowMount+). Testowaliśmy firmware 13.60 z Relapse. Od 1.5.0 pomocnicy znają też 14.00, 14.10, 14.20,
  14.22, 14.23, 14.40 i 14.42. Nie mamy konsoli z 14.x i nie testowaliśmy ich. Jeśli wszystkie dyski są niedostępne,
  przed zmianami na dyskach sprawdź wersję firmware, etap Lapy i errno w **Ustawienia → Runtime**.
- Połączenie z internetem do pierwszego pobrania runtime'u, korzystania ze sklepów i aktualizacji.
- Wolne miejsce na gry (pamięć konsoli albo dysk USB exFAT) i miejsce na runtime w pamięci konsoli. Do pobrania jest
  około 525 MB z szablonem Wine, a po rozpakowaniu oba zajmują około 1,5 GB. Na czas instalacji zostaw dodatkowe miejsce na archiwum.

## Instalacja

1. Pobierz `PPSA99587-<wersja>.zip` z [Releases](../../releases).
2. Rozpakuj i skopiuj folder `PPSA99587/` do `/data/homebrew/` na konsoli (FTP albo menedżer plików).
3. Uruchom **PS5 PC Game Launcher** z ekranu głównego, zaloguj się do sklepu albo wybierz grę lokalną.
4. Pobierz runtime (ok. 540 MB razem z szablonem Wine) w **Ustawienia → Runtime → Pobierz runtime** albo potwierdź pytanie przy pierwszym
   naciśnięciu **Graj**. Po pobraniu aplikacja poprosi o jednorazowe ponowne uruchomienie.

Archiwum ZIP aplikacji zawiera hosta Wine (`pw.bin`). Aplikacja pobiera pozostałe pliki z
wydania runtime'u zgodnego z wersją aplikacji (1.6.0: [runtime-0.2.0-ps5pcgl.47](../../releases/tag/runtime-0.2.0-ps5pcgl.47); 1.5.1: [runtime-0.2.0-ps5pcgl.46](../../releases/tag/runtime-0.2.0-ps5pcgl.46); 1.5.0: [runtime-0.2.0-ps5pcgl.45](../../releases/tag/runtime-0.2.0-ps5pcgl.45); 1.4.9: [runtime-0.2.0-ps5pcgl.44](../../releases/tag/runtime-0.2.0-ps5pcgl.44); 1.4.8: [runtime-0.2.0-ps5pcgl.43](../../releases/tag/runtime-0.2.0-ps5pcgl.43); 1.4.7: [runtime-0.2.0-ps5pcgl.41](../../releases/tag/runtime-0.2.0-ps5pcgl.41); 1.4.6: [runtime-0.2.0-ps5pcgl.40](../../releases/tag/runtime-0.2.0-ps5pcgl.40); 1.4.5: [runtime-0.2.0-ps5pcgl.39](../../releases/tag/runtime-0.2.0-ps5pcgl.39); 1.4.4: [runtime-0.2.0-ps5pcgl.38](../../releases/tag/runtime-0.2.0-ps5pcgl.38); 1.4.3: [runtime-0.2.0-ps5pcgl.37](../../releases/tag/runtime-0.2.0-ps5pcgl.37); 1.4.2: [runtime-0.2.0-ps5steam.36](../../releases/tag/runtime-0.2.0-ps5steam.36)) i sprawdza pobrane archiwum względem sumy SHA-256
przypiętej w kompilacji aplikacji. Runtime działa w obrębie tytułu launchera i korzysta z jego kafelka na ekranie głównym.

## Aktualizacje aplikacji

Aplikacja sprawdza wydania na GitHubie przy starcie oraz w grupie **Ustawienia → Aplikacja**. Możesz tam
zainstalować dostępną aktualizację lub po aktualizacji przywrócić poprzednią wersję aplikacji. Każde wydanie
jest zwykłym wydaniem. Od 1.4.8 nie ma osobnego kanału testowego.

## Zgodność gier

Sprawdzone gry, znane problemy i obejścia: [docs/GAME_COMPATIBILITY.md](docs/GAME_COMPATIBILITY.md).
Pierwsze uruchomienie gry Direct3D 12 może przycinać, dopóki kompilują się shadery; kolejne korzystają z pamięci podręcznej.

## Budowanie ze źródeł

Do samodzielnego budowania aplikacji użyj macOS z Homebrew, Pythona 3 i `make` (Docker dla runtime'u).
Skrypty instalują lokalnie LLVM 18.1.8 i otwarty
[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) v0.44, przypięte w [toolchain.lock.json](toolchain.lock.json).

```sh
make setup                                     # LLVM 18.1.8 + ps5-payload-sdk v0.44 into .toolchain/
python3 scripts/service.py setup --host 127.0.0.1 --ps5 127.0.0.1   # opcjonalne dla aplikacji, potrzebne w testach HTTPS
make doctor
python3 scripts/native_app.py build            # the app folder in dist/PPSA99587/
make test                                      # host tests (no console needed)
```

Adresy konsoli i komputera dla skryptów wdrożeniowych zapisz w `.local/console.env` (`PS5_HOST=…`, `LOG_HOST=…`);
ten plik nigdy nie trafia do repozytorium. Mapa modułów: [docs/MODULES.md](docs/MODULES.md); budowa runtime'u:
[docs/RUNTIME_BUILD.md](docs/RUNTIME_BUILD.md); pakowanie: [docs/PACKAGING.md](docs/PACKAGING.md).

## Współpraca

### Zgłaszanie problemów

W szczegółach gry wybierz **Zgłoś problem** lub **Działa**. Błąd aplikacji zgłosisz przez **Pomoc → Zgłoś problem**.
Kod QR otwiera wstępnie wypełniony formularz GitHuba na telefonie. Aplikacja nie wysyła telemetrii.
Możesz też otworzyć [formularze GitHuba](../../issues/new/choose) bezpośrednio. Przed wysłaniem zgłoszenia usuń prywatne
dane z opisu i załączników. [Instrukcja zgłaszania](docs/ISSUE_REPORTING.md)

- Przewodnik współpracy ([Polski](CONTRIBUTING.pl.md), [English](CONTRIBUTING.md))
- Historia zmian ([Polski](CHANGELOG.pl.md), [English](CHANGELOG.md))

## Licencja

GPL-3.0-or-later ([LICENSE](LICENSE)). Komponenty zewnętrzne i ich licencje: [THIRD_PARTY.md](THIRD_PARTY.md).
Źródła odpowiadające wydaniu, łatki i instrukcje budowania znajdziesz w
wydaniach runtime'u ([0.2.0-ps5pcgl.37](../../releases/tag/runtime-0.2.0-ps5pcgl.37), [0.2.0-ps5steam.36](../../releases/tag/runtime-0.2.0-ps5steam.36)). Logowanie do Epic i GOG używa publicznych
identyfikatorów launcherów, podobnie jak inne launchery społecznościowe. Dostawcy sklepów mogą zmienić lub zablokować dostęp.
