# PS5 PC Game Launcher

[English version](README.md)

Homebrew dla PlayStation 5 z jailbreakiem, które uruchamia **posiadane gry PC na Windows** natywnie na konsoli.
Logujesz się do **Steam**, **Epic Games Store** albo **GOG**, skanując telefonem kod QR, przeglądasz prywatną
bibliotekę, pobierasz i instalujesz gry na konsolę albo na dysk USB i uruchamiasz je przez runtime oparty na Wine.
Całość obsługuje się padem DualSense.

> Projekt niezwiązany z Sony Interactive Entertainment, Valve, Epic Games ani CD PROJEKT i nieautoryzowany przez nie.
> Nie rozpowszechniamy plików gier: każda gra pochodzi z Twojego konta albo Twojej kopii.

## Funkcje

- **Konta:** Steam (Steam Guard QR), Epic Games Store (kod urządzenia jako QR), GOG i gry lokalne (USB albo `/data`).
  Aplikacja działa z dowolnym pojedynczym kontem, a dla gier lokalnych także bez konta.
- **Biblioteka:** prywatna biblioteka z okładkami, szczegółami, czasem gry, wyszukiwaniem i sortowaniem. Gry Steam,
  Epic, GOG i lokalne w jednym widoku.
- **Pobieranie:** instalacja, weryfikacja, przenoszenie i odinstalowanie gier w pamięci konsoli albo na dysku USB exFAT.
- **Uruchamianie:** gry Windows działają przez fork [prospero-win](https://github.com/mpereiraesaa/prospero-win)
  (Wine, DXVK, VKD3D-Proton, Mesa RADV), z profilami gier: grafika, parametry, sterowanie i funkcje DualSense.
- **Zapisy w chmurze:** Steam Cloud, Epic i GOG.
- **Interfejs:** polski i angielski, gotowy na tłumaczenia społeczności ([docs/I18N.md](docs/I18N.md)).

## Tylko posiadane gry

Launcher pokazuje i uruchamia wyłącznie gry, które posiada Twoje konto. DRM SteamStub jest zdejmowany tylko z lokalnej
kopii gry i dopiero po potwierdzeniu licencji na Twoim koncie. Na wywołania Steamworks gier, które posiadasz, odpowiada
offline [gbe_fork](https://github.com/Detanup01/gbe_fork). Launcher nie odblokowuje niekupionych gier i nie zawiera do
tego narzędzi.

## Wymagania

- PS5 z jailbreakiem pozwalającym na homebrew i programem rejestrującym kafelki z folderów `/data/homebrew/`
  (np. ShadowMount+). Testowane na firmware 13.60 z Relapse.
- Połączenie z internetem do logowania, biblioteki i pobierania.
- Wolne miejsce na gry (pamięć konsoli albo dysk USB exFAT) i około 0,5 GB na runtime.

## Instalacja

1. Pobierz `PPSA99587-<wersja>.zip` z [Releases](../../releases).
2. Rozpakuj i skopiuj folder `PPSA99587/` do `/data/homebrew/` na konsoli (FTP albo menedżer plików).
3. Uruchom **PS5 PC Game Launcher** z ekranu głównego i zaloguj się wybranym kontem.

Runtime gier to osobny składnik (około 450 MB). Pobieranie go z poziomu aplikacji jest w przygotowaniu. Do czasu
wydania tej funkcji zobacz [docs/RUNTIME_BUILD.md](docs/RUNTIME_BUILD.md).

## Zgodność gier

Sprawdzone gry, znane problemy i obejścia: [docs/GAME_COMPATIBILITY.md](docs/GAME_COMPATIBILITY.md).
Pierwsze uruchomienie gry Direct3D 12 może przycinać, dopóki kompilują się shadery; kolejne korzystają z pamięci podręcznej.

## Budowanie ze źródeł

macOS z Homebrew, Python 3 i `make` (Docker dla runtime'u). Skrypty instalują lokalnie LLVM 18.1.8 i otwarty
[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) v0.44, przypięte w [toolchain.lock.json](toolchain.lock.json).

```sh
make setup                                     # LLVM 18.1.8 + ps5-payload-sdk v0.44 into .toolchain/
python3 scripts/service.py setup --host 127.0.0.1 --ps5 127.0.0.1   # local network config (config/, not tracked)
make doctor
python3 scripts/native_app.py build            # the app folder in dist/PPSA99587/
make test                                      # host tests (no console needed)
```

Adresy konsoli i komputera dla skryptów wdrożeniowych zapisz w `.local/console.env` (`PS5_HOST=…`, `LOG_HOST=…`);
ten plik nigdy nie trafia do repozytorium. Mapa modułów: [docs/MODULES.md](docs/MODULES.md); budowa runtime'u:
[docs/RUNTIME_BUILD.md](docs/RUNTIME_BUILD.md); pakowanie: [docs/PACKAGING.md](docs/PACKAGING.md).

## Współpraca

Zgłoszenie problemu z grą powinno zawierać grę, sklep, wersję aplikacji (Ustawienia → Wersja aplikacji) i log sesji
z `/data/prospero-win/logs/`. Logi nie zawierają tokenów, kodów ani identyfikatorów kont. Przed commitem włącz
kontrolę przecieków: `git config core.hooksPath .githooks`.

## Licencja

GPL-3.0-or-later ([LICENSE](LICENSE)). Komponenty zewnętrzne i ich licencje: [THIRD_PARTY.md](THIRD_PARTY.md).
