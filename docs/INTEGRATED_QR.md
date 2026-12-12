# Logowanie QR w połączonym interfejsie — zadanie 21

[English version](en/INTEGRATED_QR.md)

Status 2026-10-22: **ukończone i potwierdzone na PS5**, build b0d7554cdc1f. Warstwa Steam i generator QR z zadań 10–12 pozostają źródłem
rzeczywistego wyzwania. Zadanie 21 łączy ich wynik z nawigacją z zadania 20.

## Plan i granice

Start → Konto Steam → Rozpocznij logowanie → kod i stan próby →
zatwierdzenie SteamClient/CM → Biblioteka → dane właściciela sesji.

Automatyczne przejście dotyczy wyłącznie nowej próby rozpoczętej na tym ekranie.
Odczyt zapisanej sesji ani zwykły powrót z Biblioteki nie otwierają jej samoczynnie.
Anulowanie, wyjście kółkiem i potwierdzone wylogowanie wyłączają oczekujące
przejście. Domyślne Zostań w dialogu wylogowania zachowuje aktywną próbę.

Nowa próba czyści poprzedni katalog w kliencie sieciowym. Wynik musi mieć nowe
attempt_id; poprzednia aktywna sesja nie uruchamia nawigacji. Generacja zadań
sieciowych nadal odrzuca spóźnione odpowiedzi anulowanej/zastąpionej próby.
Odczyt katalogu weryfikuje właściciela względem uwierzytelnionego SteamID.
Do logów trafiają wyłącznie stany i liczniki, bez wyzwania, tożsamości i tokenów.

## Projekt ekranu

Zachowujemy telewizyjny układ i fonty: Barlow Semi Condensed Semibold dla tytułu,
Barlow Regular dla instrukcji i danych. Paleta pozostaje spójna z zadaniem 20:
tło #172638, powierzchnia #23374c, zaznaczenie #304c65, akcent #7eccef,
tekst #edf4f8, pomocniczy #9cb1c4.

    [ QR 600 × 600 ]   stan i trzy kroki Steam Guard
                      ważność kodu
                      Po zatwierdzeniu otworzymy bibliotekę.
                      rozpocznij / sprawdź / anuluj / wyloguj

Wyróżnikiem jest duży, lokalnie renderowany QR z czterema modułami marginesu,
sprawdzony już skanerem Steam Guard. Komunikat wyjaśnia kolejny ekran.
Przegląd planu: nie zmieniamy sprawdzonego rozmiaru kodu ani kontrastu;
jedna nowa linia mieści się przed istniejącymi akcjami. Pozostałe stany,
licznik ważności i nieblokujące sterowanie zachowują dotychczasową obsługę.

## Dowody wymagane do odbioru

- Testy automatycznego przejścia, powrotu bez pętli i anulowania/spóźnionych wyników.
- Test chronionego HTTPS: QR → CM → automatyczna Biblioteka, zgodne konto i katalog.
- Podgląd syntetyczny na Macu i regresje dotychczasowego cyklu życia QR.
- PS5: anulowanie i ponowienie; skan w oficjalnym Steam Guard; bez dodatkowego X
  przejście do biblioteki właściwego konta, działające powroty i zakończenie.
- Pełny log konsoli, zachowany pakiet, źródła i sumy SHA-256. Konto i parowanie
  pozostają gotowe do zadania 22.

Postęp. Raport odbioru.

