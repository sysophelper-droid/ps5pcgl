# Zależności Steam Online

[English version](en/DEPENDENCIES.md)

Launcher korzysta z istniejących modułów Steam CM, HTTPS, ZIP i PE. LLVM 18 buduje lokalnie `steam.exe` i `steam-ceg.exe`. Instalator sprawdza najnowszy pakiet Windows według sumy SHA-256 z manifestu Valve pobranego przez HTTPS oraz weryfikuje obu pomocników. Pomocniki korzystają z prywatnych interfejsów klienta. Suma potwierdza zawartość pliku, a aktualizacja klienta wymaga również sprawdzenia zgodności. Zobacz [pełny wykaz licencji](../THIRD_PARTY.md).

[Źródła pomocników i testy rdzenia](../steam_online/host) to adaptacja `tools/steam-host` oraz `tests/steam_host_core_test.cpp` z projektu [Playden](https://github.com/leolobato/playden-ps5/tree/885008491202515f8c22ab4e5b3f8e2f7a8fa2ae) autorstwa Leonardo Lobato, GPL-3.0-or-later. Zmiany obejmują dwujęzyczne komunikaty, kontrolę czasu przekazania i potwierdzanie gotowości. Usunięto trwały dziennik pomocnika i testowe pomijanie logowania.

Kanał powiadomień i Wine 1307 pochodzą z [prospero-win](https://github.com/leolobato/prospero-win/tree/e15fc3af1137f73b37e7a31295a000df5733fd24) projektu Playden, w tym z łatek Wine 1034 i 1059, [LGPL-2.1-or-later](../steam_online/runtime/COPYING.LGPL). Zobacz łatki forka 0164 i 0165. Do plików wykonywalnych dołącz odpowiadające im źródła i noty licencyjne. Pakiet aplikacji nie zawiera klienta Valve.
