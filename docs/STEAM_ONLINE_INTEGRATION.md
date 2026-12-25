# Steam Online dla programistów

[English version](en/STEAM_ONLINE_INTEGRATION.md)

[Instrukcja gracza](STEAM_ONLINE.md) · [Runtime .45](RUNTIME_45.md) · [Pochodzenie kodu](DEPENDENCIES.md)

- `scripts/native_app.py` kompiluje moduł [steam_online](../steam_online) i wspólny rdzeń pomocników. LLVM 18 buduje oba pliki PE ze źródeł. Przed pakowaniem porównujemy ich SHA-256 z `host_sha` w `client.c`. Klient Valve 1792618285 jest pobierany przy uruchomieniu gry, poza pakietem aplikacji.
- `provider_steam.c` rejestruje opcjonalne funkcje w `SteamNative`. Wątek sesji odbiera pole 6 odpowiedzi QR i zdarzenia 766/767. Wysyłka 716/815 następuje poza odbiornikiem po zgodzie. UI dostaje wiersze z kluczami i18n i tekstem do wyświetlenia.
- Pod blokadą gry przywracamy oryginały, skanujemy CEG i rezerwujemy w `build_spec` cztery albo pięć wierszy. Pliki `pending-*` powstają przed przekazaniem. Po udanym `so_cleanup` wpis przechodzi do `kept-*` przy zgodzie właściciela lub znika. Wpisy `ids-*` pozwalają wycofać własne pliki ID przy powrocie offline. Katalog `steam-online` i dane przekazania pozostają prywatne.
- Warsztat działa w jednej operacji między sesjami. Po zmianie odnawiamy ACF, a po instalacji emulacji także `mods.json`. Nie przenosimy zgody w presetach.

Testy na hoście uruchamiają `python3 -m unittest tests.test_steam_online tests.test_runtime45` oraz `python3 steam_online/tests/run.py --toolchain .toolchain`. Opcja `--fork` przyjmuje także drzewo po 0165 i sprawdza wtedy gotowy kod tytułu.
