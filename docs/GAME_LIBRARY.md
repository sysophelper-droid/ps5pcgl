# Lista gier z konta — zadanie 22

[English version](en/GAME_LIBRARY.md)

Status 2026-10-22: **ukończone i potwierdzone**, build 8cb9d182008c. Wynik: lista rzeczywistej prywatnej biblioteki z nazwami,
liczbą gier i sterowaniem DualSense; synchronizacja, brak danych i błąd muszą
być odrębnymi stanami. Zadania okładek, wyszukiwania i sortowania pozostają osobne.

## Plan interfejsu i przegląd

Zachowujemy telewizyjny układ 1920×1080, margines 120 px, Barlow Semi Condensed
Semibold dla tytułu i Barlow Regular dla danych. Paleta: #172638 tło, #23374c
powierzchnia, #304c65 zaznaczenie, #7eccef akcent, #edf4f8 tekst, #9cb1c4 opisy.
Wyróżnik: jasny pionowy pasek wybranego wiersza i znacznie szersza kolumna nazw.

    Biblioteka
    Gry: N / Aplikacje konta: M
    Filtr i zakres wierszy / strona
    Nazwa                           Typ          Czas
    [osiem wierszy LUB komunikat stanu]
    Odśwież / Następna / Poprzednia / Filtr

Domyślny filtr to Gry; pozostałe grupy nadal można przeglądać. Licznik Gry oznacza
typ Game z własnych aktywnych uprawnień, zgodnie z uzgodnieniem w zadaniu 19.
Całkowita liczba aplikacji nie jest przedstawiana jako liczba gier.
Po odświeżeniu wracamy do Gier i pierwszej strony.

Przegląd planu: AppID i surowy typ Steam nie pomagają wybrać tytułu w zwykłej
liście. AppID pozostaje w podglądzie; lista pokazuje polski typ. Przeznaczamy
odzyskane miejsce na nazwę. Nie dodajemy nowych ozdobników ani pustych okładek.

## Stany i sterowanie

- Przygotowanie / synchronizacja: brak końcowych liczników i wierszy z częściowej
  odpowiedzi. Można zmieniać fokus i wrócić kółkiem; przyciski stron nie działają.
- Odczyt ukończony, zero aplikacji: Biblioteka jest pusta.
- Odczyt ukończony, aplikacje są, zero gier: Brak gier; można zmienić filtr.
- Odczyt ukończony, wybrany filtr bez pozycji: Brak aplikacji w tym filtrze.
- Błąd: bez pustej biblioteki i pozornych zer, z akcją Ponów pobieranie.
- Dane: nazwy, licznik gier, typ i czas; góra/dół wybiera wiersz, X otwiera
  podgląd, kółko zachowuje miejsce. Strony nie wychodzą poza zakres.
- Odświeżanie nie jest uruchamiane wielokrotnie podczas bieżącej synchronizacji.
  Spóźniona odpowiedź nie przejmuje fokusu zmienionego przez użytkownika.

Odczyt pozostaje chroniony parowaniem i zgodnością konta. Pusty wynik jest
publikowany dopiero po ukończonej synchronizacji uprawnień. Nie zmieniamy profilu,
licencji ani prywatności użytkownika na potrzeby testu pustego konta.

## Odbiór

Testy kontrolera, renderera i chronionego HTTPS obejmą listę, pusty wynik,
oczekiwanie na ownershipCached oraz błąd/ponowienie bez częściowych wierszy.
Na Macu obejrzymy syntetyczne stany. Na PS5 sprawdzimy prawdziwe nazwy i licznik,
stronicowanie, fokus, niedostępny serwis i odzyskanie danych.
Zakres ogólnej obsługi błędów i trwałego cache pozostaje w zadaniach 28–29.

Postęp. Raport i zakres dowodu.


## Przegląd wizualny na Macu

Obejrzano sześć syntetycznych widoków: gotową listę, synchronizację, pustą
bibliotekę, brak gier przy innych aplikacjach, pusty filtr i błąd. Teksty mieszczą
się w obszarze bezpiecznym; długie nazwy są przycinane przed kolumną typu.
Nie pokazujemy końcowych liczników ani częściowych wierszy podczas synchronizacji
lub błędu. Zmienione nazwy w ukrytym cache nie zmieniają pikseli tych ekranów
w teście renderera. Obrazy zawierają wyłącznie dane syntetyczne.
