# Aktualizacje gier i serwery pobierania

[English version](en/GAME_UPDATES.md)

## Aktualizacje gier

Na ekranie **Pobieranie** wybierz **Aktualizacje**. Lista obejmuje zainstalowane gry Steam, Epic Games i GOG, dla których wykryto aktualizację. Każdy wiersz podaje dostawcę, szacowaną ilość danych do pobrania oraz zmianę rozmiaru plików po aktualizacji. **—** oznacza brak oszacowania. Zmiana na dysku dotyczy rozmiaru plików gry. Wolne miejsce potrzebne w trakcie instalacji może być większe.

Naciśnij ✕ przy wybranych grach i wybierz **Zaktualizuj zaznaczone** albo wybierz **Zaktualizuj wszystkie**. Aktualizacje trafiają do kolejki na ekranie **Pobieranie**. Gdy zabraknie wolnych miejsc, oczekujące aktualizacje będą dodawane w miarę postępu kolejki.

Sprawdzanie w tle jest planowane po połączeniu konta. Aplikacja zapisuje czas sprawdzenia dla każdego dostawcy i ogranicza sprawdzanie automatyczne do jednego na sześć godzin. Zapisany czas z przyszłości (zły zegar konsoli) traktuje jak przeterminowany. **Sprawdź teraz** działa także przed upływem tego czasu i sprawdza grę ponownie nawet wtedy, gdy jej sprawdzanie właśnie trwa. **Anuluj sprawdzanie** przerywa bieżące sprawdzanie i usuwa gry oczekujące na sprawdzenie. Wyniki już uzyskane są dostępne dalej. Każde konto działa samodzielnie.

## Szacowanie rozmiaru

| Dostawca | Dane do pobrania |
| --- | --- |
| Steam | Fragmenty wskazane przez plan instalacji po porównaniu manifestów depotów, z uwzględnieniem fragmentów do ponownego użycia. |
| Epic Games | Skompresowane fragmenty potrzebne do zapisania zmienionych lub nowych plików według planu pakietu. |
| GOG | Skompresowane fragmenty z manifestów gry i zależności potrzebne według tego samego planu pakietu. |

Sprawdzanie wykonuje jedno zadanie sieciowe na raz w wątku pobierania. Sprawdzanie automatyczne czeka, aż w kolejce nie będzie zadania gotowego do uruchomienia. **Sprawdź teraz** i **Testuj serwery** dostają jedną turę między dwoma zadaniami kolejki; w czasie trwającego pobierania ekran pokazuje, że czekają na jego zakończenie. Dla Steam szacowanie prosi o klucze depotów tak jak zadanie aktualizacji: depot dodatkowy, którego klucza Steam odmówił, jest pomijany i zapamiętywany dla tego buildu, więc zadanie nie pyta o niego ponownie. Wynik może się zmienić, kiedy podczas pobierania pojawi się nowszy manifest lub okaże się, że plik wymaga naprawy. Zmiana rozmiaru na dysku jest podawana dla pojedynczej warstwy instalacji, jeżeli oba rozmiary są znane.

## Serwery pobierania

Otwórz ekran **Konta** i wiersz **Serwery pobierania** pod kontem dostawcy (od 1.4.3; wcześniej Ustawienia → Serwery pobierania); ekran pokazuje tego dostawcę, ← → zmienia dostawcę, a następnie **Automatycznie (najszybszy)** lub konkretną nazwę hosta. Ustawienie zapisywane jest osobno dla każdego dostawcy. Domyślny wybór to tryb automatyczny.

**Testuj serwery** pobiera fragment z aktualnie dostępnych serwerów i pokazuje wyniki w MB/s. Test może wykorzystać zainstalowaną grę albo grę z biblioteki dostawcy. Aktualna zainstalowana gra Steam lub Epic Games nie wymaga pobierania manifestu. Bez niej test pobiera manifest najmniejszego depotu lub pakietu, najwyżej 8 MiB. Steam udostępnia hosty w katalogu serwerów treści. Epic Games podaje je w danych pobierania gry, a GOG w bezpiecznych odnośnikach do plików. **—** oznacza, że serwer nie dostarczył próbki w ustalonym limicie lub nie było próbki dla tego hosta.

Tryb automatyczny mierzy do czterech kandydatów przy wyborze serwera. Jedna próbka obejmuje maksymalnie 2 MiB i ma wspólny limit czasu 1,2 s dla połączenia i pobierania. Prędkość liczona jest z bajtów otrzymanych do końca limitu: próbka przerwana po co najmniej 64 KiB też daje wynik, więc wolne łącze nie oznacza wszystkich serwerów jako niedostępnych. Ręczny test ma 12 s na próbki po pobraniu informacji potrzebnych do pierwszego pomiaru. Zapisany wynik jest używany do sześciu godzin. Awaria zapamiętanego serwera unieważnia wybór. W razie awarii ręcznego wyboru pobieranie przechodzi na pozostałe serwery w kolejności uwzględniającej wynik automatyczny. Test Steam pobiera największy fragment manifestu (przy zainstalowanej grze — z depotu z największym fragmentem; bez niej pierwszy manifest z fragmentem co najmniej 64 KiB, inaczej ten z największym; szukanie bez zainstalowanej gry ma jeden budżet 20 s na kolejne manifesty z ponowieniami, po nim mierzony jest najlepszy znaleziony fragment, a między manifestami zostają tylko dane tego fragmentu), a nie fragment 0: pierwszy fragment pierwszego pliku ma często kilkaset bajtów i mierzył opóźnienie zamiast łącza (1.4.3: „0,00 MB/s” dla każdego serwera Steam). Próbka z małą odpowiedzią ponawia to samo żądanie na tym samym połączeniu (keep-alive), najwyżej 8 razy albo do 256 KiB; ponowienie, które do końca limitu nie dostarczy własnych 64 KiB, nie zmienia wyniku pełnych odpowiedzi przed nim. Na liście są tylko hosty z HTTPS. Aplikacja pamięta do 60 hostów na dostawcę; nowy host zastępuje ten, którego dostawca nie podawał najdłużej (poza wyborem ręcznym i zwycięzcą pomiaru). Stan sprawdzeń i pomiarów jest zapisywany w wersjonowanych plikach z sumą kontrolną; uszkodzony lub nowszy plik jest pomijany, a nieudany zapis jest ponawiany.

[Weryfikacja](GAME_UPDATES_VERIFICATION.md)
