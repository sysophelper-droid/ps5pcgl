# Runtime 0.2.0-ps5pcgl.45 — Steam Online

[English version](en/RUNTIME_45.md)

Zmiany względem [wersji .44](RUNTIME_44.md) dla aplikacji 1.5.0. Stan na 25 grudnia 2026 r. obejmuje źródła i testy hosta. Przypięcia wydania, budowa pakietu i próby na konsoli pozostają do wykonania.

## 1. Umowa z aplikacją

| Łatka | Możliwość manifestu | Zachowanie |
|---|---|---|
| 0164 | `debug_registers` | Wine 1307 włącza emulację Dr0–Dr7 przy `PW_DEBUG_REGS=1` wyłącznie w drzewie procesów CEG. |
| 0165 | `steam_online` | Tytuł czeka na obowiązkowy proces Steam i obsługuje powiadomienia oraz odpowiedzi L3 + R3. |
| 0166 | `steam_online` | Podczas gry online do dziennika trafiają tylko komunikaty stanu tytułu. |

Wymagana jest też możliwość `child_processes`. Aplikacja odczytuje nowe flagi z zainstalowanego manifestu poza zajętą maską 32-bitową. Wersja .44 nie udostępnia opcji online.

## 2. Gotowość

Tylko ścieżka `ps5pcgl/steam-host.ready` w `PW_HELPER_READY` wymaga potwierdzenia. Przed startem pomocnika wątek Wine otwiera kanał aktualnego prefiksu. Wymagane są działający mechanizm procesów potomnych, sukces pomocnika i wynik `pw_online_ready` równy 1. Limit to 90 s lub 120 s z CEG. Koniec procesu, spóźniona lub błędna odpowiedź przerywają start. Diagnostyka używa kodów stanu i etapu. Pozostali pomocnicy są opcjonalni.

[Zależności](DEPENDENCIES.md) opisują pochodzenie kanału i łatek Wine 1034 i 1059 z Playden. Po zmianie Wine przebuduj cały ntdll według [procedury runtime’u](RUNTIME_BUILD.md).

## 3. Weryfikacja i wycofanie

Uruchom `tests.test_runtime45`, `tests.test_runtime_prospero`, `tests.test_runtime_launch` i `tests.test_steam_online`. Sprawdź serię w obu kolejnościach i pakiet po przypięciu sum. Na konsoli sprawdź start offline, odmowę po przerwaniu logowania, zaproszenie, CEG, powrót z kafelka i usunięcie sesji. Przed próbą Steam Cloud wykonaj kopię zapisów.

Przed powrotem do .44 wyłącz zapamiętywanie i wybierz offline. Poniższe polecenia wymagają zachowanego pakietu .44 oraz zgody na wdrożenie.

```sh
python3 scripts/runtime_deploy.py --host "$PS5_HOST" --dry-run --lock ".toolchain/runtime/package/0.2.0-ps5pcgl.44-in-title/UPSTREAM-0.2.0-ps5pcgl.44.json"
python3 scripts/runtime_deploy.py --host "$PS5_HOST" --lock ".toolchain/runtime/package/0.2.0-ps5pcgl.44-in-title/UPSTREAM-0.2.0-ps5pcgl.44.json"
```
