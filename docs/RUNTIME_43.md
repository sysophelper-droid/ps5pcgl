# Runtime `0.2.0-ps5pcgl.43` — pamięć elastyczna i powiadomienia z USB

[English version](en/RUNTIME_43.md)

**Wersja lokalna, niewydana.** [BeamNG.drive #8](GAME_COMPATIBILITY.md) nadal grozi zawieszeniem konsoli.
W [poprzedniej próbie](RUNTIME_42.md) działało menu i sterowanie. Nie potwierdzono jazdy.

## Skąd znikała pamięć

Pula elastyczna wyczerpała się po około 126 s. Pomiędzy dwoma odczytami oddalonymi o 22,15 s jedna grupa
anonimowych mapowań zwiększyła się o 44 MiB. Podobny spadek wystąpił w starszej sesji bez rendererów.
Pomiar serwera Wine rozdzielił odczyt katalogu od porównania kolejnych spisów i zapisu powiadomień.

W jednym skanie 16 847 pozycji na USB serwer wykonał 82 022 alokacje i 52 764 zwolnienia. Pozostało
29 258 dodatkowych alokacji, około 2,45 MiB danych i 4 MiB kolejnych mapowań sterty. Skan powtarzał się
co około 2 s. W kolejnej próbie 14 630 niezmienionych pozycji otrzymało inne identyfikatory plików.
Poprzedni kod traktował każdą taką parę jako usunięcie i dodanie. Niewybrane powiadomienia pozostawały w kolejce.

## Poprawki

- **0134 / Wine 1293** wykrywa zmianę identyfikatorów w obrębie spisu USB, gdy dotyczy co najmniej 32 pozycji
  i ponad połowy pozycji o tej samej ścieżce, trybie, rozmiarze i czasie modyfikacji. W takim przebiegu porównuje
  nazwy, typ i metadane. Nie łączy różnych nazw na podstawie niestabilnych numerów. Podmiana pliku o identycznych
  metadanych może wtedy pozostać niezauważona. Limit danych powiadomień wynosi 256 KiB na obserwowany katalog.
  Po przepełnieniu serwer odrzuca całą partię i przez istniejącą obsługę krótkiego bufora prosi o ponowny odczyt katalogu.
- **0135 / Wine 1294** rozkłada kolejne odczyty spisów od 4096 pozycji na USB w profilu `PW_CEF_BUDGET=1`.
  Po maksymalnie 128 krokach lub około 2 ms kod oddaje sterowanie. Wznawia po 10 ms. W danej chwili
  jeden skan może zachować jeden otwarty katalog. Porównanie następuje dopiero po zebraniu całego spisu.
  Zamknięcie obserwacji, zmiana katalogu i błąd przerywają odczyt i zwalniają jego zasoby. Pierwszy spis,
  sortowanie, końcowe porównanie i pojedyncze operacje systemowe nie mają takiego limitu czasu.

## Pomiary na PS5

Próby wykonano na aplikacji 1.4.8 `344f287038f6` z hostem .42 i podmienionym lokalnie modułem
`wineserver.prx` oraz zgodnym manifestem. Pełnego pakietu .43 nie użyto w tych pomiarach.

| Wariant | Wynik |
| --- | --- |
| Pomiar przed poprawką | Po 49 s pozostało 218 MiB. Wyjście przez nakładkę zakończyło się powrotem do launchera. |
| Wine 1293 | W 56 próbkach od 65. do 343. sekundy pozostało 281–282 MiB. Pusta kolejka przy skanach 1, 16 i 60. Zero błędów mapowania. Gracz zgłosił zatrzymany obraz, brak reakcji na przycisk PS oraz przerwy w muzyce. Po restarcie odczytano log, w którym licznik prezentacji nadal rósł. |
| Wine 1293 i 1294 | Ostatni pomiar zdalny pokazał 289 MiB. Gracz zgłosił brak reakcji pada i obrazu, po zmianie wejścia monitora brak sygnału HDMI. Obie usługi sieciowe przestały odpowiadać. Przyczyna pozostaje otwarta. |

## Weryfikacja

Seria 134 łatek forka nałożyła się w obu kolejnościach budowania. W zestawie 272 testów pominięto trzy, bez błędów.
Testy odtworzyły 100 porównań 16 847 wpisów z 14 630 zmienionymi identyfikatorami, sprawdziły podmianę pliku,
zmianę nazwy, modyfikację i przepełnienie kolejki oraz odczyt partiami w tymczasowym drzewie z przerwaniem i wznowieniem.
Przerwy w muzyce co dwie sekundy odpowiadały odstępowi między skanami. Nie potwierdzono wspólnej przyczyny.

## Pakiet lokalny

Testowa aplikacja 1.4.8 `8b21156f43a2` przypina .43. Na PS5 używano wcześniejszej aplikacji i poszczególnych modułów serwera opisanych powyżej.

Kompilacja przyrostowa z kopii drzewa Wine .42. Ponownie skompilowano `server/change.o`, połączono serwer
i potwierdzono identyczny wynik po ponownym nałożeniu obu łatek. Pozostałe 157 modułów Wine sprawdzono
względem przypiętych sum .42. Oba warianty hosta, szablon i archiwa zbudowano po jednym razie.

| Plik | Rozmiar (B) | SHA-256 |
| --- | --- | --- |
| `eboot.bin (052acd96bec7)` | 367951 | `eea19ecf47eb1a0f90b11c2bf96ebb47afe577705fb471d2cee4fff9e3514749` |
| `pw.bin` | 369071 | `a9c8a1146026c7f22327ede247d0ab08be65dc660f72aa251d2fe18130bc4ea9` |
| `wineserver.prx` | 802971 | `7980040e42d5a7214c8e16d130b671ed6c351cab9d3bf896fc5797296201ceb9` |
| `ps5pcgl-runtime.json (in-title)` | 505550 | `df3592531d29a5a871bb60e22d6f58e1207e4921b0086cc5e125791233326990` |
| `package.json` | 21304 | `ac479e87be40fb515ffb0c7802ab4b3b8b3c3c5217d47be3d2b45e4bbfed1217` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.43.zip (in-title)` | 374559383 | `c2364934318b83fc5cdbe52a670199dc3d02e95e7a6ce7e6296fb32d4ad00043` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.43.zip (wydanie)` | 374367415 | `a7994b5aa0f956ebf4e7101934b2ca0fd30a569630ea765ccc5ff226a637edbd` |
| `ps5pcgl-template-0.2.0-ps5pcgl.43.zip` | 150526684 | `83dfe46a73524a27f148933ebafa88b6bb1d75697391d77997a876687261682d` |
| `UPSTREAM-0.2.0-ps5pcgl.43.json` | 322517 | `ab645ee47c8907b0516b4d54afe3bad1dac6862efdf1272bf652e1b46a352d9e` |

## Wycofanie

Po zamknięciu gry i aplikacji przywróć oryginalny runtime .42 z weryfikacją sum i odpowiadający mu build
aplikacji `344f287038f6`. Wersja .42 bez poprawek ponownie naraża grę na wyczerpanie pamięci.

```sh
lock=.toolchain/runtime/package/0.2.0-ps5pcgl.42-in-title/UPSTREAM-0.2.0-ps5pcgl.42.json
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --dry-run --recheck --lock "$lock"
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --recheck --lock "$lock"
```
