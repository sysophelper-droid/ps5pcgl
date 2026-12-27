# Zgłoszenia przez kod QR

[English version](en/ISSUE_REPORTING.md)

## Otwieranie zgłoszenia

- W szczegółach gry wybierz **Zgłoś problem** lub **Działa**. Druga opcja otwiera ten sam formularz zgodności z wynikiem **Works**.
- Aby zgłosić problem z samą aplikacją, wybierz **Pomoc → Zgłoś problem**.
- Zeskanuj kod telefonem i otwórz link do GitHuba. Przy zgłoszeniu problemu z grą wybierz **Does not work**, jeśli gra w ogóle się nie uruchamia. Uzupełnij opis, sprawdź dane i wyślij formularz na telefonie.

## Dane w formularzu

Aplikacja tworzy kod lokalnie i niczego nie wysyła. Telefon przekazuje wstępnie wypełnione pola GitHubowi po otwarciu linku. Zgłoszenie staje się publiczne po wysłaniu formularza.
Wstępne wypełnianie formularza na telefonie wymaga obecności szablonów zgłoszeń na domyślnej gałęzi repozytorium GitHub.

| Pole | Co uzupełnia aplikacja |
|---|---|
| Aplikacja i runtime | Wersję i identyfikator kompilacji aplikacji oraz wersję używanego runtime'u, jeśli jest znana. |
| Konsola | Model, jeśli zwróciła go ostatnia odzyskana sesja, i wersję oprogramowania systemowego odczytaną przez aplikację (od 1.4.5, np. „PS5 Pro, 13.60”). Część, której nie da się odczytać, jest pomijana — nigdy zgadywana. Pozostałe informacje możesz dopisać. |
| Gra | Sklep, typ pamięci (USB, wewnętrzna lub M.2) i wynik. Kod z Pomocy otwiera formularz aplikacji bez pól gry. |
| Profil | Ustawienia grafiki, obrazu, wejścia i opcje runtime'u. Kod zawiera liczbę zmiennych, wybrane rozpoznane flagi (np. wyłączenie poprawek gry) i informację o użyciu własnych kanałów Wine. |
| Kody | Dostępne stałe kody etapu, błędu i wyniku ostatniej próby. Przy braku dostępu do `/data` również etap Lapy i errno, np. `lapy=201 errno=54`, nawet bez próby uruchomienia gry. Bez treści logu. |

Przełącznik **Dołącz nazwę gry** jest domyślnie wyłączony przy każdym otwarciu. Publiczną nazwę z katalogu możesz dołączyć, a kod od razu się zmieni. Nazwę gry lokalnej bez publicznego dopasowania oraz własny alias wpisz ręcznie. Przy wyłączonym przełączniku tytuł zgłoszenia jest ogólny, a pole gry puste.

Gdy adres przekracza limit kodu QR, aplikacja najpierw używa ogólnego tytułu zgłoszenia. Jeśli adres nadal jest za długi, zastępuje profil informacją z prośbą o ręczne dopisanie ustawień. Na końcu pomija model konsoli i wersję systemu. Przy błędzie dostępu do `/data` zachowuje odczytaną wersję systemu. Dostępny typ pamięci i stałe kody pozostają w formularzu, a dołączona za zgodą nazwa gry pozostaje w osobnym polu.

Przed wysłaniem usuń z opisu, logów i zrzutów ekranu dane kont, tokeny, kody logowania, adresy IP oraz prywatne ścieżki.

## Zgłoszenie bez kodu

Otwórz [formularze zgłoszeń](https://github.com/sysophelper-droid/ps5pcgl/issues/new/choose) i uzupełnij pola samodzielnie.
