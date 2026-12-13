# Historia zmian

[English version](CHANGELOG.md)

## 1.4.1 (2026-12-13, wydanie wstępne)

- Pierwsze codzienne wydanie wstępne na kanale testowym, opublikowane jako `PPSA99587-1.4.1-test.zip`; te same funkcje co 1.4.0.

## 1.4.0 (2026-12-13)

- Repozytorium zawiera prawdziwy `contentVersion` w `packaging/sce_sys/param.json` i ikonę aplikacji `packaging/sce_sys/icon0.png` — katalogi homebrew (ProsperoStore) czytają je z tagu wydania.
- Wydania wstępne mają zasób `PPSA99587-X.Y.Z-test.zip`, aby bot katalogu nigdy nie proponował wersji testowej; wydania stabilne zostają przy `PPSA99587-X.Y.Z.zip`. Aplikacja na kanale testowym przyjmuje obie nazwy, a wydanie stabilne tylko bez `-test`.

## 1.3.1 (2026-12-13, wydanie wstępne)

- Wydanie testowe samoaktualizacji: te same funkcje co 1.3.0, proponowane tylko z włączonym Ustawienia → Aktualizacja aplikacji → Kanał testowy.

## 1.3.0 (2026-12-13)

- Pierwsze wydanie publiczne. Aplikacja pobiera runtime Wine 0.2.0-ps5steam.36 z GitHub Releases (Ustawienia → Runtime albo przy pierwszym „Graj”), sprawdza jego sumę SHA-256 przypiętą w kompilacji aplikacji i prosi o jednorazowe ponowne uruchomienie.
- Host Wine (`pw.bin`) jest w archiwum ZIP aplikacji. Runtime działa w obrębie tytułu launchera, z własnym katalogiem danych i bez osobnego kafelka na ekranie głównym.
- Aplikacja sprawdza aktualizacje w GitHub Releases przy starcie i w Ustawieniach. Może przywrócić poprzednią wersję aplikacji. Włącz kanał testowy w Ustawieniach, aby otrzymywać wydania wstępne.
- Na ekranie głównym PS5 można tworzyć kafelki zainstalowanych gier z każdego obsługiwanego sklepu i gier lokalnych. Gry uruchamiają się z kafelka, a po zamknięciu gry wraca launcher.

## 1.2.x

- Dodano wybór DXVK dla poszczególnych gier oraz ustawienia zgodności procesów pomocniczych Wine i obsługi wejścia Windows.
- Dodano obsługę akcji instalatorów GOG i wyodrębnianie natywnych bibliotek D3DX z instalatorów DirectX dołączonych do posiadanych gier.
- Przyspieszono pobieranie i pracę biblioteki oraz dodano budowanie archiwum ZIP wydania.

## 1.1.x

- Wprowadzono lekkie prefiksy Wine, nakładkę w grze i status ostatniej sesji.
- Dodano opcje 120 Hz i dźwięku przestrzennego, profile uruchamiania gier oraz przekazywanie logowania w przeglądarce przez kod QR na żądanie gry.
- Poprawiono zgodność z launcherami gier Epic i starszymi grami Steam.

## 1.0.x

- Dodano dźwięki interfejsu, grafikę na ekranie głównym i wyświetlanie wersji aplikacji.
- Dodano opisy gier w języku aplikacji oraz poprawiono wybór pliku wykonywalnego, wznawianie pobierania i sprawdzanie wolnego miejsca.
- Dodano wyodrębnianie wymaganych bibliotek Visual C++ i PhysX z instalatorów dołączonych do posiadanych gier.
