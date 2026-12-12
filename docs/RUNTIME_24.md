# Runtime `0.2.0-ps5steam.24` — wineboot przy starcie gry z `PW_CHILDREN=1` znów odrzucany

[English version](en/RUNTIME_24.md)

Stan: 2026-11-17 (**zbudowane, niewgrane**). Wcześniej: `0.2.0-ps5steam.23` ([RUNTIME_23.md](RUNTIME_23.md)). Zmienia się
**tylko `ntdll.prx`** (Wine) i tytuł przez liczbę łatek forka — pozostałe moduły Wine, RADV, DXVK, VKD3D-Proton, `pw_child.elf`
i szablon prefiksu (poza wersją w `template.json`) są bajt w bajt jak w `.23`.

| Łatka | Co |
| --- | --- |
| fork **0094** — Wine **1163** | `ps5_spawn_class()` (Wine 1160) zwraca „niedozwolony”, gdy `peb->ProcessParameters` jest NULL — start `wineboot.exe --init` w trakcie zakładania procesu jest odrzucany jak w `.22` i w `.23` bez przełącznika |

## 1. Dlaczego

Próba na konsoli 2026-11-17 (aplikacja 1.2.2, runtime `.23`, Antstream Arcade z „Procesy pomocnicze” = `PW_CHILDREN=1`): tytuł
padał przy starcie z `PW_WINE64 fault signal=0xb addr=0x68 … ntdll_segment=0 offset=0x26027`. W `ntdll.shared.elf` `.23`
przesunięcie 0x26027 to `NtCreateUserProcess+0x1317`: `mov rax,[peb]; mov rax,[rax+0x20]; mov rdi,[rax+0x68]` =
`peb->ProcessParameters->ImagePathName.Buffer` przy `ProcessParameters` równym NULL.

Pierwsze `NtCreateUserProcess` procesu wywołuje sam ntdll: `run_wineboot()` (`wineboot.exe --init`) z `build_initial_params()`,
zanim PEB ma parametry procesu. Łatka 1160 (fork 0089) w `ps5_spawn_class()` czytała z nich ścieżkę bieżącego programu (do
rozpoznania podprocesu Chromium tego samego pliku). Bez `PW_CHILDREN` funkcja kończy się wcześniej, więc padały tylko gry z
przełącznikiem. Przed 1160 ten start był po prostu odrzucany (log `err:environ:run_wineboot failed to start wineboot c00000bb`),
a gra działała dalej.

## 2. Zachowanie

- Wine 1163: w `ps5_spawn_class()` po wczesnym wyjściu bez przełącznika, **przed** alokacją i odczytem czegokolwiek:
  `if (!peb->ProcessParameters) return PW_CHILDREN_CLASS_NONE;`. Start wineboot w trakcie zakładania procesu dostaje
  `STATUS_NOT_SUPPORTED` jak dotąd bez przełącznika (`c00000bb` w logu), gra startuje dalej.
- Programy uruchamiane przez grę później (PEB ma już parametry) są klasyfikowane jak w `.23` — lista dozwolonych bez zmian.
- Pozostałe odczyty `peb->ProcessParameters` na tej ścieżce sprawdzone: `ps5_spawn_process()` (1160) i łatki 1161–1162 go nie
  czytają; przekazanie gry launchera (1069/1072) czyta go tylko dla programu GUI, a wineboot jest programem konsolowym
  (`-mconsole`). Upstream Wine sprawdza `peb->ProcessParameters` tak samo w `spawn_process` i `fork_and_exec`.
- Przełącznik: `PW_CHILDREN=1` (domyślnie wyłączony); bez niego nic się nie zmienia. Nowych linii logu brak.
- Bez nowej możliwości (29 jak `.23`) i bez zmian w aplikacji: aplikacja 1.2.2 działa z `.24` jak z `.23`.

## 3. Testy

- Kompilacja `dlls/ntdll/unix/process.o` w prywatnej kopii woluminu Wine (`ps5steam-runtime-wineps5-patched` → kopia, PS5 clang):
  OK, jedno ostrzeżenie `-Wswitch` (`PW_TITLE_MENU_PROCESS_INFO`) — to samo bez łatki, nowych ostrzeżeń brak.
- `python3 scripts/fork.py check --wine`: 93 łatki, każda się nakłada (także po `upstream-patches/`).
- Testu hosta forka brak: osłona siedzi wewnątrz ścieżki `NtCreateUserProcess` Wine, nie w czystym nagłówku `wine/ps5/`.
- `tests/test_runtime24.py`: zamek (wersja, przypięcia `.23` do wycofania, łatka 0094 z sumą, bez możliwości, kolejność serii,
  seria Wine 272, zmienia się tylko `ntdll.prx`), treść łatki (autor, jedyny plik, **1163 dodaje osłonę NULL** po wyjściu bez
  przełącznika i przed alokacją, tylko dodane linie; 1160 czyta `peb->ProcessParameters` — z drzewa forka), opis (dowód z konsoli),
  dokumentacja, pakiet.

## 4. Pakiet

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.24.zip` | `59f8c50d75aea6e9c6bee90f873a90fc619554ff905b1eb64f1dce26b13ede03` | 373 670 046 B, 2467 plików; dwa przebiegi identyczne |
| manifest `ps5steam-runtime.json` | `a76a1af6360d58cb8c8c35c3623157fc57d115c4258b184e5f44dfaf1b591d3c` | 29 możliwości (jak `.23`) |
| `package.json` | `0d861f405ff5d97bd62cc679d08bfc361b2e92b188a913a480c57063264e7e4f` | |
| `eboot.bin` tytułu | `8f4d5c23cc830afce594d88f4b6230cce36f675875a1da0a46c319f061bac13b` | fork 0001–0094, build id `a8d3624ee6d89393554f72e81babce9a4add10c6`; dwie budowy identyczne |
| `pw_child.elf` | `63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b` | jak `.23` |
| `ntdll.prx` (`x86_64-unix`) | `42d5b2ddf30801affbae15ee5ab16f11269baeecf125d36099e54d9d0513ced8` | 873 042 B; `.23`: `b2860244d7c9ff67222405c724d4e9fa239134fb2da35adc57ffc05adf10459b` |
| szablon `ps5steam-template-0.2.0-ps5steam.24.zip` | `2601d4f6bd1b9bfeb3d7fbf3c5383eef2946ca5f51c4b6e6de14d332e8a156f3` | 1932 pliki, jak `.23` poza wersją; dwa przebiegi identyczne |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.24.json` | `b5088ebead5875b3d7288a4c3762d2453c2804e936a1f9169b9fc800ea9e35e2` | w `.toolchain/runtime/package/0.2.0-ps5steam.24/` |

`wine-ps5`: seria Wine **272** łatki, SHA-256 `75af2dae516ed71491bf2fe3d8006966d7bb25a68b6fb3d02155665b9af7cd80`; dwie budowy
z identycznym `SHA256SUMS` (`1afe90ea9d125c1f634ace31ce506959a80a5fd24e2b1e3a3586305d0a67d8b3`); względem `.23` różni się
**tylko** `prx/ntdll.prx`. `runtime_build.py verify` OK. Folder do ręcznego wgrania:
`dist/console-upload-runtime24` (5 plików: manifest, `eboot.bin`, źródło łatki 0094, `ntdll.prx`, `template.json`).

## 5. Próba na konsoli

1. Antstream Arcade z „Procesy pomocnicze” włączonym (`PW_CHILDREN=1`): tytuł startuje (bez `PW_WINE64 fault … offset=0x26027`),
   w logu sesji `run_wineboot failed to start wineboot c00000bb` jak w `.22`, potem linie `wine-ps5: program … runs as process N`
   dla podprocesów Chromium.
2. Dowolna gra bez „Procesy pomocnicze” (np. ostatnio grana): start i gra jak w `.23`.

Wycofanie do `.23` przez zamek (aplikacja 1.2.2 działa z `.23` — te same bity możliwości):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.23/UPSTREAM-0.2.0-ps5steam.23.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.23/UPSTREAM-0.2.0-ps5steam.23.json
```
