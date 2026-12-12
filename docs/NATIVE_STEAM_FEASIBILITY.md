# Wykonalność natywnego Steam — zadanie 32

[English version](en/NATIVE_STEAM_FEASIBILITY.md)

2026-10-24: pozytywny minimalny wynik sprzętowy. Natywna sonda C a2d88802ba06
uruchomiła się na PS5 13.60 / Relapse przez pldmgr 0.6.3. Serwis Steam na Macu pozostał
zatrzymany; Mac otrzymywał wyłącznie zagregowaną diagnostykę UDP.

Sonda rozwiązała publiczny katalog Steam, zweryfikowała publiczne łańcuchy certyfikatów
TLS, przełączyła połączenie na WebSocket Steam CM, wysłała ClientHello (65580), zakodowała
nagłówki protobuf i nieuwierzytelnione zadanie usługi, a następnie z powodzeniem wywołała
Authentication.BeginAuthSessionViaQR#1 dla platformy SteamClient. Wynik Steam 1;
odpowiedź została zweryfikowana, a jej wyzwanie przyjął nasz lokalny generator QR.
Request ID, wyzwanie ani żadne dane konta nigdy nie trafiły do logów ani eksportu.
Nikt nie zeskanował eksperymentalnego wyzwania. Nie dowodzi to uwierzytelnionej
sesji ani dostępu do biblioteki; pozostają one zadaniami 33–38.

Osiem kompletnych zdarzeń diagnostycznych, brak luk w sekwencji, exit 0; zarządzane bufory
zwolnione do zera. Pełny manifest źródeł zapisano obok przechwycenia w
logs/task32-native/. Odpowiadająca jej sonda C na hoście również zwróciła wynik Steam
1. Cztery testy jednostkowe obejmują granice protobuf, pola uint64, zdublowane/obcięte
pola, ograniczony zapis, sumy kontrolne gzip oraz limity obcięcia i rozprężania.

Istniejący TLS tylko dla sieci lokalnej wymagał SNI, podpisów RSA/obsługi publicznych łańcuchów
i obsługi extended master secret. Rozszerzono ten sam przypięty Mbed TLS 3.6.7;
weryfikacja certyfikatów pozostaje obowiązkowa. Publiczne certyfikaty główne Mozilli przypięto z
Node 22.23.2. Mbed TLS pomija jeden nieobsługiwany certyfikat główny; obsługiwane łańcuchy
są nadal weryfikowane względem wczytanych kotwic zaufania. Sprawdzane są maski klienta WebSocket,
skrót akceptacji upgrade i limity ramek protokołu. Dalsze kontrolowane
testy transportu towarzyszą implementacji uwierzytelnionej sesji.

Zależności: Mbed TLS (Apache-2.0 OR GPL-2.0-or-later), miniz tinfl 3.1.0 (MIT),
dane certyfikatów Mozilli (MPL-2.0). Zachowanie protokołu odwzorowano na podstawie
już przypiętych pakietów MIT steam-user 5.3.0 i steam-session 1.9.4, z
sumami schematów w steam-protocol.lock.json; natywny klient nie używa Node.
miniz służy wyłącznie do ograniczonej dekompresji wielowiadomości CM. Pliki upstream
i licencje są zachowane. Nie osadzono oficjalnego SDK Sony ani binariów Steam.

Decyzja: zaimplementować natywny backend za istniejącym frontendem i adapterem
katalogu. Wymagane prace: zatwierdzenie QR, uwierzytelnione CM i heartbeat/ponowne łączenie,
filtrowanie własnych licencji, metadane pakietów/aplikacji PICS, własny czas gry, okładki
z CDN, anulowanie, czyszczenie sesji i odbiór bez uruchomionego pośrednika.
Pierwsza sonda wybrała jawnie dopuszczoną politykę poświadczeń tylko w RAM;
refresh tokeny nigdy nie mogą być zapisane jawnym tekstem. 2026-10-24 użytkownik zastąpił
to rozwiązanie zapasowe, wybierając automatyczne zaszyfrowane wznawianie z lokalnym kluczem prywatnym,
akceptując dostęp uprzywilejowanego payloadu zarówno do klucza, jak i do szyfrogramu. Implementację
i oczekujący odbiór sprzętowy śledzi
[NATIVE_STEAM_IMPLEMENTATION.md](NATIVE_STEAM_IMPLEMENTATION.md).

Źródła: [steam-session](https://github.com/DoctorMcKay/node-steam-session),
[steam-user](https://github.com/DoctorMcKay/node-steam-user),
[miniz](https://github.com/richgel999/miniz/tree/3.1.0),
[dystrybucja certyfikatów Node](https://github.com/nodejs/node/blob/v22.23.2/src/node_root_certs.h).
