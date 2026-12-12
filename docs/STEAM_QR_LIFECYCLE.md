# Cykl życia logowania — zadanie 11

[English version](en/STEAM_QR_LIFECYCLE.md)

Zadanie 11 odebrano 2026-10-21 na buildzie `2cbe92ed3b5a`.
Od zadania 12 stan authenticated wymaga także zgodnego SteamUser loggedOn;
[bieżąca sesja klienta](STEAM_CLIENT.md).

## Zachowanie

„Rozpocznij logowanie” tworzy nową próbę. Ponowne wybranie tej opcji usuwa stary
QR od razu, anuluje poprzednią próbę i dopiero potem przygotowuje następną.
„Anuluj próbę” oraz powrót kółkiem ukrywają QR natychmiast. Podczas potwierdzania
anulowania ekran mówi „Anulowanie próby...”; dopiero odpowiedź serwisu potwierdza
wynik. Powtórne anulowanie w tym czasie jest idempotentne.

| Stan | Wynik i dalsze działanie |
| --- | --- |
| connecting | Przygotowywanie kodu; można anulować lub zastąpić próbę |
| waiting_for_confirmation | QR i licznik; odczyt stanu co około sekundę |
| authenticated | Potwierdzenie Steam, bez QR; automatyczne odpytywanie zatrzymane |
| denied | Odmowa w Steam Guard, bez QR; można rozpocząć nową próbę |
| cancelled | Potwierdzone anulowanie, bez QR; można rozpocząć nową próbę |
| expired | Koniec maksymalnie 120 s, bez QR; odpytywanie zatrzymane |
| failed | Błąd protokołu lub wyczerpane próby sieci; bez QR; ponowienie ręczne |

Przejściowy błąd transportu podczas odczytu stanu powoduje najwyżej trzy
ponowienia z odstępami 2, 4 i 8 sekund. Limit czasu całej próby nadal obowiązuje.
Kod jest ukryty podczas błędów; po poprawnym odczycie może wrócić wyłącznie dla
tej samej aktywnej próby. POST rozpoczynający logowanie nie jest automatycznie
ponawiany. Błędy kontraktu kończą odpytywanie; RATE_LIMITED blokuje nowy start
przez rzeczywisty retry_after_ms zwrócony przez serwis. Nowe próby: maks. 3/min;
żądania HTTP: maks. 240/min na instancję listenera.

Sterowanie i renderer nie czekają na sieć. Harmonogram network_login_tick jest
wywoływany także poza ekranem logowania, aby wysłać oczekujące anulowanie.
Natychmiastowe zakończenie procesu może przerwać takie żądanie; serwis zachowuje
własny limit 120 s i nigdy nie przenosi wyniku do kolejnej próby.

## Izolacja prób

Serwis wiąże próbę z właścicielem parowania i losowym attempt_id. Wszystkie
callbacki sprawdzają obiekt bieżącej próby, stan aktywny i monotoniczny termin.
Pierwszy końcowy wynik jest niezmienny. Anulowanie po uwierzytelnieniu nie zmienia
już zatwierdzonego wyniku; callback po anulowaniu lub terminie nie uwierzytelni
próby. SteamID zatwierdzonego wyniku jest pobierany i sprawdzany jednokrotnie.

Identyfikatory zakończonych prób nie są ponownie używane w procesie serwisu.
Pamięć historii ma limit 4096 wpisów; po zapełnieniu nowe identyfikatory dostają
LIMIT_EXCEEDED. Stary identyfikator daje STALE_ATTEMPT, a nie nowe logowanie.
Anulowanie dostarczone przed opóźnionym startem zapisuje identyfikator jako
zakończony. Po restarcie procesu odczyt starej próby jest nieaktualny; klient
nie wznawia samoczynnie POST.

Klient C ma licznik generacji, niezależne ID zadań pracownika i kolejkę anulowania.
Zmiana generacji unieważnia odpowiedź rozpoczętą przed anulowaniem/zastąpieniem,
jeszcze przed opublikowaniem macierzy lub stanu. Lokalny zegar monotoniczny
ogranicza całą próbę niezależnie od dostępności Maca. Zegar kalendarzowy służy
tylko licznikowi ważności i dodatkowo ukrywa kod po expires_at.

cancelLoginAttempt w steam-session zatrzymuje lokalne odpytywanie/transport.
Nie zakładamy, że unieważnia sam kod po stronie Valve. Gwarancją klienta jest
odrzucenie zakończonego wyniku oraz brak wpływu starej próby na nową.

## Testy i granice

Testy Node sprawdzają spóźnione rozpoczęcie, callback uwierzytelnienia po terminie,
anulowanie przed startem, ponowne użycie ID, kolejność wyników końcowych,
wyjątek fabryki sesji, limit historii i rzeczywisty czas blokady. Produkcyjny
handler HTTPS jest testowany z klientem C pod ASan/UBSan: zastąpienie w trakcie
żądania, spóźniony callback, powtórne anulowanie, odmowa, wygaśnięcie i limity.
Osobny test skraca wyłącznie hostowe limity czasu, aby sprawdzić lokalne wygaśnięcie
i zatrzymanie po trzech ponowieniach przy niedostępnym serwisie.

Odbiornik diagnostyki dopuszcza maks. 16384 zdarzenia na uruchomienie. Powtarzane
odczyty stanu nie logują ponownie tej samej macierzy i stanu. Adres QR, SteamID,
identyfikatory prób i tokeny nie trafiają do logów.

Połączenie SteamUser odebrano w zadaniu 12, prywatne dane w 13–15,
a zapis Keychain i odtworzenie bez QR w [zadaniu 16](STEAM_SESSION_STORAGE.md).
Automatyczne odzyskiwanie połączenia odebrano w [zadaniu 17](STEAM_RECONNECT.md).

[Obsługa QR](STEAM_QR.md), raport odbioru zadania 11.

[Wylogowanie i rozłączenie PS5](STEAM_LOGOUT.md) kończy także aktywną próbę QR; samo anulowanie QR nie jest pełnym wylogowaniem.
