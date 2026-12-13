# Runtime `0.2.0-ps5steam.37` — nakładka wydajności dla każdego API i limit klatek

[English version](en/RUNTIME_37.md)

Data: 2026-12-13. Poprzednie wydanie: [RUNTIME_36.md](RUNTIME_36.md). Zmieniają się tytuł (`eboot.bin`, host `pw.bin`),
`libvulkan.prx` (RADV z nową łatką + rogi nakładki, ograniczona blokada kursora i zatrzymanie flipów przy wyjściu w
`wine/ps5/pw_vulkan_radv.c`) i `ntdll.prx` (nowy eksport `pw_wine_set_present_pace`: czekanie limitu GDI przed blokadą ujścia,
`wine/ps5/pw_wine_sink.c`); łatek Wine nie ma, `pw_child.elf`, DXVK, VKD3D-Proton i zawartość prefiksu bez zmian. Nowa możliwość **`hud`** (bit 7). Funkcja dla gracza:
[PERF_OVERLAY.md](PERF_OVERLAY.md). Wydanie **niezamknięte**: zadanie T5 dopisze tu swoje łatki (fork 0115–0119, Wine 1250–1259),
przypięcie (`runtime_build.py pin`) i pakiet robi integrator po T5.

| Łatka | Co |
| --- | --- |
| fork **0107** | nakładka wydajności na kursorze 1 VideoOut dla każdego API (`[hud]`), limit klatek (`[display] fps_limit`: `PW_FPS_LIMIT` dla RADV, klatki GDI w `pw_wine_present` ntdll przed blokadą ujścia), rogi `pw_videoout_overlay` (blokada kursora najwyżej ~50 ms), kursor na wyjściu tytułu, opróżnianie przy wyjściu z zatrzymaniem flipów RADV, moduł `native/pw_perf_hud.c` z testem hosta |
| RADV **0016** | wątek flipów trzyma łańcuch wymiany przy `PW_FPS_LIMIT` flipów na sekundę — co N-ty vblank, gdy liczba dzieli odświeżanie, inaczej zegarem (`wsi_common_videoout_limit.h`); `wsi_videoout_stop_flips` dla opróżniania przy wyjściu |

## 0. Kontrakt aplikacja ↔ runtime

Możliwość `hud` (bit 7, w `docker/runtime/runtime_manifest.py` od `.4`, dotąd nieogłaszana) obejmuje **oba** nowe klucze; bitów
32-bitowej maski już nie ma, więc limit klatek nie ma osobnego. Aplikacja zapisuje je tylko dla runtime'u z `hud` (parser `.36`
odrzuca nieznany klucz i nieznaną sekcję, profil by nie wystartował).

| Klucz | Wartości | Domyślnie | Znaczenie |
| --- | --- | --- | --- |
| `[display] fps_limit` | `1`–`240`, `off`, `0` | brak limitu | tytuł ustawia `PW_FPS_LIMIT=<n>`, chyba że ustawił go wiersz `[debug] env`; GDI: wątek gry czeka w `pw_wine_present` przed blokadą ujścia |
| `[hud] show` | `on`/`off` (`true`/`false`, `1`/`0`) | `off` | nakładka wydajności na kursorze 1 VideoOut |
| `[hud] corner` | `top_left`, `top_right`, `bottom_left`, `bottom_right` | `top_left` | róg obrazu gry (margines 1/24 wysokości) |
| `[hud] size` | `1`, `2` | `2` | `2` = powiększenie 2× wyświetlacza (128×128) |

Każdy klucz raz, sekcja `[hud]` raz (inaczej profil odrzucony). Aplikacja (`src/game_launch.c`): „Nakładka wydajności: Włączona” →
`[hud] show = on` z rogiem i rozmiarem z Ustawień oraz `show_fps = false`; „Rozszerzona” → HUD DXVK dla DXVK, `[hud]` dla innych
API; „Limit klatek” profilu albo Ustawień → `fps_limit` (40 tylko przy `refresh = 120`, inaczej brak wiersza i
`fps_limit_dropped`). Raport uruchomienia: `overlay` = 3 (nakładka z kursora), `fps_limit` (zapisana liczba).

Logi tytułu (same kody i liczby): `PW_WINE64 fps_limit=<n> from=profile|env`, `PW_WINE64 hud show=1 corner=<0-3> size=<1|2>
cpus=<n> cpu_temp=<0|1> soc_temp=<0|1>`, `PW_WINE64 hud draw on=vulkan|title rc=<n>` i `PW_WINE64 hud hide for=url rc=<n>`
(razem najwyżej 6), na końcu `PW_WINE64 hud summary show= draws= failed= cpus= cpu_temp= soc_temp= hide= gdi_limit= gdi_paced=
gdi_waited= gdi_late=` (`-1`: liczniki nieodczytane w ~50 ms). RADV: `wsi/videoout: frames limited to <n> a second: a flip every
<N> vblanks` albo `… by the clock`; przy wyjściu `wsi/videoout: the title is leaving: flips are no longer submitted` (raz).

**Wycofanie** na `.36`: aplikacja 1.4.2 działa (bez `hud` nie pisze nowych kluczy — „Limit klatek” znika z Opcji runtime, nakładka
wraca do licznika DXVK). Wycofanie aplikacji na 1.4.1 („Przywróć”): rekord profilu i `ui-prefs.bin` zostają w wersjach, które
1.4.1 czyta; limit i nakładka są w plikach obok (`<stem>.x.bin`, `ui-perf.bin`), których 1.4.1 nie otwiera
([PERF_OVERLAY.md](PERF_OVERLAY.md) §6).

## 1. Dlaczego

Licznik klatek aplikacji był HUD-em DXVK — tylko Direct3D 8–11. Gry na VKD3D-Proton (Direct3D 12), Zink (OpenGL) i GDI nie
miały nic, a limit klatek był możliwy tylko przez `dxgi.maxFrameRate` DXVK w wierszu `[debug] env`. Kursor 1 VideoOut
(rozpoznanie `docs/research/INGAME_OVERLAY.md` §1.3 wariant A, jak HUD PC5) składa wyświetlacz nad każdym obrazem, a wątek flipów
RADV jest jednym miejscem, przez które przechodzi każda klatka Vulkana.

## 2. Zachowanie

- Nakładka: siedem wierszy (FPS, MS, CPU, GPU, MEM, TCPU, TSOC), raz na sekundę; źródła i przypadki „—” w
  [PERF_OVERLAY.md](PERF_OVERLAY.md) §2. Kod QR adresu WWW (`[url]`) ma kursor pierwszy.
- Limit w RADV (`wsi_common_videoout_limit.h`): 30 przy 59,94 Hz co 2. vblank; 30/40/60 przy 119,88 Hz co 4./3./2.; 40 przy
  59,94 Hz zegarem co 25 ms; liczba ≥ odświeżania nic nie ogranicza. Wątek śpi do pół okresu przed właściwym vblankiem, czeka na
  niego i dopiero wtedy wysyła flip (bez trzymania blokady). Pierwszy flip też czeka na vblank (faza znana od startu); klatka
  spóźniona (po swoim vblanku) idzie od razu, a następna liczy się od vblanku, na którym ta się pokaże (faza ostatniego vblanku,
  na który czekano) — odstęp N vblanków od pierwszych klatek i po zacięciu. Sen w kawałkach po 2 ms. Klatki CPU
  (`wsi_videoout_show_tiled`) bez limitu.
- Wyjście: `pw_videoout_quiesce` w każdym odpytaniu woła `wsi_videoout_stop_flips` — od pierwszego wywołania wątek flipów nie
  wysyła żadnego flipu (porzuca prezentację), a dopóki trzyma prezentację między płotem a wysłaniem, odpowiedź to „oczekuje”.
  Zawieszenie „Zamykanie” z flipem wysłanym po opróżnieniu nie ma już okna, także przy limicie 1 kl./s.
- GDI: `pw_frame_limit_wait` — kadencja 1/fps s, spóźnienie krótsze niż odstęp jej nie psuje, dłuższa przerwa zaczyna od nowa;
  czeka w `pw_wine_present` ntdll przed blokadą ujścia (wywołanie zwrotne `pw_wine_set_present_pace`), więc wejście i pad tytułu
  nie stają. Starszy `ntdll.prx` bez eksportu: GDI bez limitu (`gdi_paced=0`).

## 3. Testy

Jeden przebieg (bez porównania powtarzalności), 2026-12-13:

| Test | Wynik |
| --- | --- |
| `tests.test_runtime37` (lock, łatki, nagłówek limitu i `pw_perf_hud.c` skompilowane z łatek z ASan/UBSan, dokumentacja) | zob. [PERF_OVERLAY_VERIFICATION.md](PERF_OVERLAY_VERIFICATION.md) |
| testy hosta forka `test_pw_perf_hud`, `test_pw_game_profile`, `test_pw_overlay`, `test_pw_url`, `test_pw_wine_sink` (z `test_present_pace`), `test_pw_videoout_quiesce` (clang-18 w obrazie Wine; w budowie tytułu i Wine) | OK |
| `tests.test_runtime_prospero` (render `[hud]`/`fps_limit`, parser forka je przyjmuje, przypięty odrzuca) | zob. weryfikacja |

## 4. Budowy

Każdy krok raz — jeden przebieg (bez porównania powtarzalności); `package` i `pin` po T5.

| Krok | Polecenie | Wynik |
| --- | --- | --- |
| tytuł | `python3 scripts/runtime_build.py title` | `eboot.bin` `d293d35431b4eb02657749ac1b86f71bc933d75b060a006b91e9f13c65cbfb3e`, build id `7ce1b915e8708e380f8cde3a5939610420418fdf` (106 łatek); `pw_child.elf` bez zmian (`d9f18517…`) |
| host w tytule | `python3 scripts/runtime_build.py title --in-title` | `pw.bin` `ac2f89a14fc6dfcb8ad8c556bd5c341c88ff116a5f20bdff7dafc444750bb2ce` |
| RADV | `python3 scripts/runtime_build.py radv --jobs 4` | rewizja `6de06ab30df6fe9a973f1943daf5026877baac7c` (16 łatek), archiwum `3650956fa6eafbed63ad64793b54970859ed7d33334a2d82d2f1b391b3320802` — wpisane do locka (`wine_ps5.radv`) |
| moduły Wine + `libvulkan.prx` | `python3 scripts/runtime_build.py wine-ps5 --jobs 6` | zmieniają się trzy moduły: `libvulkan.prx` `405f955cb9c326457926caae400eb9fbdf32802fafcc6274096bdbfaad9a440b` (24 724 556 B; było `7df928f1…`), `ntdll.prx` `aeb19007a24b337537bf17e3670ffcbf2ee127c4b12e558324d1bc038cc2bf6f` (879 106 B; było `024444ef…`), `ntdll.prx.elf` `7a5da9d06fdbb094c6ef13342592deb3cf55fe72f92f62408b87350b437cd668` (1 003 180 B; było `5398321…`) — stare w locku pod `previous_modules_sha256["0.2.0-ps5steam.36"]`; pozostałe 155 modułów jak w `.36` |

Przypięcia `.36` do wycofania (w locku pod `previous`): `eboot.bin` `feea025702ec7f5e26d851fa09b0c1d96935dbb556b771778ba6aaa4080b1b0e`,
RADV `previous["0.2.0-ps5steam.36"]`: rewizja `4c20a72f082a48d82351f227ae9f3a0c2a094ca1`, archiwum
`546a024309ca241e2dab727b6a8f38dc688c346099fda5696c5ba75a39edac54` (15 łatek).

## 5. Próba na konsoli i wycofanie

Próby: [PERF_OVERLAY_VERIFICATION.md](PERF_OVERLAY_VERIFICATION.md) §2. Wycofanie (pakiet `.36` musi być lokalnie):

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json
```
