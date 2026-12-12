# Runtime `0.2.0-ps5steam.4` — filmy w grach, wibracje i martwe strefy, dnsapi, D3D12, .NET

[English version](en/RUNTIME_04.md)

Stan: 2026-10-28, **zbudowany i sprawdzony na hoście, niewdrożony**. Na konsoli nadal `0.2.0-ps5steam.3`
(aplikacja `26b2e3cc0259`). Wdrożenie i próby — jutro, na polecenie użytkownika (lista prób w §6).
Źródła i plan: `docs/research/RUNTIME_PEERS_2026-10-27.md`; raporty przygotowawcze: `docs/research/VIDEO_CODECS.md`
(„Runtime .4: łatki PC5”), `docs/GAME_PAD.md` §6, `docs/research/D3D12.md`, `docs/research/WINE_MONO.md` §9.
Budowa: [RUNTIME_BUILD.md](RUNTIME_BUILD.md) („Runtime 0.2.0-ps5steam.4”), pinezki: `third_party/prospero-win/UPSTREAM.json`.

## 1. Co jest w `.4`

| Zmiana | Skąd | Gdzie | Możliwość |
| --- | --- | --- | --- |
| Filmy Media Foundation (H.264/AAC, VP8/Vorbis, …): strona uniksowa winegstreamer na FFmpeg 8.1.3 (LGPL), `winedmo.prx`, `winegstreamer.prx`, PE `winegstreamer.dll` | PC5 v1.8.7 `cca88973` 0009, 0011, 0037 → łatki forka **0006–0008** (Wine 0490, 0491) | moduły w pakiecie; `winegstreamer.dll` też w `system32`/`syswow64` szablonu; rejestracje `prefix-media.reg` w `system.reg` szablonu i w pakiecie (scalane raz w starszych prefiksach) | `media` |
| Wibracje DualSense: `scePadSetVibrationMode(handle, 2)` po `scePadOpen` | upstream prospero-win #695 `14f106e0` (Jonathan Litten) → **0010** | `eboot.bin` | — |
| Martwe strefy gałek i L2/R2, siła wibracji: `[input] stick_deadzone` 0–50, `trigger_deadzone` 0–50, `rumble` 0–100 (pad XInput i DualSense gry; kursor i klawisze kierunków bez zmian) | własne **0011–0012** (nazwy kluczy jak w Playden) | `eboot.bin` | `deadzone` |
| Log wyniku trybu wibracji `PW_WINE64 pad vibration_mode=2 rc=…` | własne **0013** | `eboot.bin` | — |
| dnsapi bez strony uniksowej zwraca `ERROR_NOT_SUPPORTED` zamiast access violation (`GetAdaptersAddresses`/`DnsQueryConfig`) | PC5 0021 → łatka Wine 0919 (MihawkOS 0965) w naszej **0014** | PE `dnsapi.dll` (i386, x86_64) | — |
| Direct3D 12: VKD3D-Proton 3.0.1 + łatka PC5 FL 12_0 z tiled resources tier 1 | wydanie `3b10bd7a`, łatka PC5 `patches/vkd3d-proton/0001` | `d3d12.dll`, `d3d12core.dll` w `system32`/`syswow64` szablonu (bez `DllOverrides`; aplikacja dopisuje `d3d12,d3d12core=n,b` tylko grom D3D12) | `vkd3d` |
| Wine Mono 11.3.0 w pakiecie (bez `lib/mono/*-api`, 519 plików) | archiwum winehq | `win/wine/share/wine/mono/wine-mono-11.3.0/` (na konsoli dotąd wgrane ręcznie) | — |
| Rejestr .NET (`InstallRoot`, `NDP v4 Full` …, 53 klucze) i `Microsoft.NET` (60 plików) | `winemono-support.msi` z Wine Mono 11.3.0 | `system.reg` + `drive_c/windows/Microsoft.NET` szablonu; `prefix-dotnet.reg` w pakiecie (scalane raz w starszych prefiksach) | `dotnet` |

Nie przeniesiono: DXVK 0003 PC5 (film D3D9→D3D11), PC5 0021 Wine 0917/0918/0920, upstream po v0.2.0 poza #688 i #695
(uzasadnienia w `UPSTREAM.json fork.not_carried`). Numer łatki 0009 nieużyty.
`DisableGstByteStreamHandler` **nie** jest ustawiane (ścieżka PC5: handler strumienia to parser FFmpeg z 0490).

## 2. Łatki i pochodzenie (SHA-256 plików w `third_party/prospero-win/patches/`)

| Łatka | Autor (zachowany) | Źródło (SHA-256 pliku źródłowego) | SHA-256 |
| --- | --- | --- | --- |
| `0006-PC5-games-videos-and-sound-on-FFmpeg-patch-0490.patch` | bornaradusin | PC5 `cca88973` 0009 (`8fc0cdbf…8be2c5`), przebazowana: tylko kontekst 2 plików dokumentacji | `6e711275dc9cbe0c00865eb682cb8246c43e0b5a6b9e3975e45ae0adf5a1ab01` |
| `0007-PC5-the-app-carries-winegstreamer.dll-with-the-FFmpe.patch` | bornaradusin | PC5 0011 (`86dbed46…678039`) | `ec531f315893a69165e959770f80f4213f8ac781c8b687734549d2b66de9ae08` |
| `0008-PC5-the-media-parser-s-read-requests-are-answered-on.patch` | SuperLeiyan | PC5 0037 (`b3a975bf…90cd13`) | `e9c3dd3a662f960c2a3a76056a1778bcb678fae66fe424f17649e963e82a4921` |
| `0010-upstream-14f106e-set-dualsense-to-compatible-vibration-m.patch` | Jonathan Litten | upstream `14f106e043098c542e0b14707c8483c7fc1c4869` (#695), cherry-pick, tylko kontekst | `4e230751bab61b11cc38cd76cf452eb3741b72245ce816fad540db2f1d1c4f48` |
| `0011-ps5steam-input-stick_deadzone-trigger_deadzone-and-r.patch` | sysophelper | własna | `023026935e0b9f6de25ac506222e4b0be25e4017a428798a839b5f3711ca4cbb` |
| `0012-ps5steam-the-dead-zones-and-rumble-strength-on-the-g.patch` | sysophelper | własna | `5c97a173497205200bbd3bfd0ccd143b95670cd78410eab84f497f8358957132` |
| `0013-ps5steam-log-scePadSetVibrationMode-s-result.patch` | sysophelper | własna | `ffeeec89af90e8b9a40e69e45fc7846e73b5e85855fb39ad28563e17894d294b` |
| `0014-ps5steam-dnsapi-without-its-resolver-reports-it-no-c.patch` | sysophelper | wnosi bajt w bajt Wine 0919 z PC5 0021 (`02a524f9…013fed`; 0919 `87cad6d8…054124b`) | `e298b8b5afe3d548c4b8305510cb8ec9265e28bc34af7a96c6013b90fe28c133` |
| `vkd3d-proton/0001-vkd3d-Feature-level-12_0-with-tiled-resources-tier-1.patch` | (PC5) | PC5 `patches/vkd3d-proton/0001`, bajt w bajt | `e7c50f485b42506098c371af7a3c283ceafeb7f5a0450d4cc935e85c3ee6772a` |

Seria Wine: **95** łatek (92 w `.3` + 0490, 0491, 0919), SHA-256 `a56c88b70776a7ec11e0b44820dc46b244586cc39b195330552508557e1582f3`.
Cała seria (upstream 0001 + 0001–0014) nakłada się przez `git am` na v0.2.0 `644e32e` (sprawdzone też w osobnym klonie).

## 3. Artefakty i sumy (2026-10-28)

| Artefakt | SHA-256 | Uwagi |
| --- | --- | --- |
| `eboot.bin` (tytuł PPSA99995) | `9ad8a6b629cd110173b3cf9bf6cfa795751588ee8096ac3e622aa1d539deef71` | build id `ed7350b9bea03cc1813d2f0a108d9613a0ea0225`; dwie budowy identyczne |
| `x86_64-unix/winedmo.prx` (nowy) | `15cfe4e84b03c4b43c7c65cfde26b82e103d623ab41592774cbf03c05269bec8` | 17 180 211 B |
| `x86_64-unix/winegstreamer.prx` (nowy) | `c7c9f5278346446ca327ed4079d245ad9ecf64a6b70d6c83af0c20235c08c431` | 19 075 681 B |
| `x86_64-windows/winegstreamer.dll` (nowy) | `0fee2125d0ec5ae0540ce0c0ec5ac98d57927ff8e94647e25c78ce22d154d257` | 397 312 B |
| `i386-windows/winegstreamer.dll` (nowy) | `cce4df88f9a718f97b80f41a25f42af487afed884991336a49d836e5fc388ed1` | 454 670 B |
| `x86_64-windows/dnsapi.dll` | `3aa3924a36f9617c34ece42aa4bc3af999d706a11683e7f1cf3ce6e818d12cb5` | 409 406 B (niestripowany, jak ntdll) |
| `i386-windows/dnsapi.dll` | `ff49a311cc73a64ac15f0ad2c0b4e2e8ddfd84e01b203aa49cc833e599bbe747` | 343 906 B |
| `ntdll.prx`, `xinput1_3.prx`, PE `ntdll`/`xinput1_3`/`wow64win` | jak w `.3` (bajt w bajt) | `UPSTREAM.json wine_ps5.modules_sha256` |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.4.zip` | `88ac7fac1b0120dee60f0bc112d168806b103940a6c619378f8b53efea6943b7` | 2 333 pliki, 601 603 728 B (zip 235 MB); manifest `65dc4516f05305cac257948383dff5a8dd815051b44366a7b4b2d48c23db3ce8` |
| szablon `ps5steam-template-0.2.0-ps5steam.4.zip` | `c68a6b505d733017bbe8fd7abcd7fd5ec0d7531851b74618e97fd6ce996b9991` | 1 918 plików (1 856 z `.1` + 66, 4 zastąpione: `d3d12`/`d3d12core`), 369 MB; powtarzalny |

Możliwości w manifeście: `return, exit, stick_keys, dualsense, library128, vkd3d, deadzone, media, dotnet`
(`wine_debug` aplikacja wywodzi z wersji `0.2.0-*`). Artefakty: `.toolchain/runtime/package/0.2.0-ps5steam.4/`,
`.toolchain/runtime/template-build/`. Pakiet `.3`, szablon `.3` i lock `.3`
(`.toolchain/runtime/package/0.2.0-ps5steam.3/UPSTREAM-0.2.0-ps5steam.3.json`) zostają do wycofania.

Kolejność budowy: `runtime_build.py verify` → `title` → `wine-ps5` → `components` → `template-overlay` → `package`
(logi: `logs/runtime04/`).

## 4. Próby na hoście

- **Tytuł**: testy hosta forka w `build-title.sh` przechodzą, w tym nowe: `game profile … dead zones and rumble strength`,
  `wine display … dead zones and rumble strength`; `eboot.bin` importuje `scePadSetVibrationMode`, ma teksty
  `PW_WINE64 pad vibration_mode=%d rc=%d` i `PW_WINE64 input tuning …`. Druga budowa: ta sama suma.
- **Wine PS5** (`wine-ps5`): 95 łatek; `wine ps5 patch series passed: 95 patch(es)`, testy dmem, DualSense, sink,
  display, pad przechodzą. Raport PRX: `winedmo` i `winegstreamer` — `unresolved=none errors=none title_unbound=none
  webkit_unbound=none raw_syscalls=none`, `needed=ntdll.prx,libSceLibcInternal.sprx,libkernel.sprx`, import danych tylko
  `__stderrp`. FFmpeg `config.h`: `CONFIG_GPL 0`, `CONFIG_NONFREE 0`, `CONFIG_VERSION3 0`, `FFMPEG_LICENSE "LGPL version
  2.1 or later"`. Moduły media i `winegstreamer.dll` **bajt w bajt** jak w niezależnej budowie agenta wideo;
  pozostałe wysyłane moduły bajt w bajt jak w `.3`.
- **mftest** (`scripts/codecs_build.py media-host-test`, hostowy Wine szablonu, te same bajty `winegstreamer.dll`
  i `prefix-media.reg`): `media` OK **60 klatek, 96 256 próbek**; `nv12`, `webm` (VP8/Vorbis), `x86` (32-bit przez
  WoW64) — tak samo; `dmo` (z `DisableGstByteStreamHandler`) OK 60 / 97 280; kontrole `nofile` i `noreg` — błąd
  `0xC00D36C4` (oba elementy potrzebne).
- **Kod konsoli na prawdziwych artefaktach** (`tests.test_runtime_build.Runtime04Artifacts`, harness
  `src/runtime_prospero.c`): manifest pakietu przyjęty (możliwości 3951), pełna kontrola rozpakowanego pakietu 0 błędów;
  prefiks z szablonu `.4`; prefiks z szablonu `.3` odświeżony do `.4` dostaje `winegstreamer.dll`, VKD3D,
  `Microsoft.NET`, zachowuje swój `system.reg`, a scalenie `prefix-media.reg`/`prefix-dotnet.reg` daje rc 0, za drugim
  razem 1 (raz), 30 rejestracji `winegstreamer.dll`, klucz `NDP\v4\Full`, bez `WINEBUS`; klucze takie jak w świeżym `.4`.
- **Wycofanie**: `runtime_deploy.py --dry-run` przyjmuje źródła `.4` i (z `--lock` `.3`) źródła `.3`.
- **Testy jednostkowe** (bez pełnego `make test`): `test_runtime_build` 68 (w tym `Runtime04` i `Runtime04Artifacts`),
  `test_runtime_prospero` 37, `test_runtime04_pad` 4, `test_codecs_build` 31 (1 pominięty: brak MinGW na Macu),
  `test_runtime_deploy` 27, `test_runtime_launch` 9 — wszystkie OK.
- **Bramka końcowa** (2026-10-28): pełny `make test` **1405/1405** (1 pominięty: brak MinGW; 2049 s, log
  `logs/runtime04/make-test-gate.txt`), `make service-check` 83/83, build aplikacji `71001395d54d`.
- **Powtarzalność**: drugi `title`, drugi `template-overlay` i drugi `package` dały te same sumy.

## 5. Wdrożenie (jutro, tylko na polecenie) i wycofanie

Kolejność ostateczna (2026-10-28, po bramce końcowej):

0. Przed wdrożeniem: aplikacja na konsoli **zamknięta** (żadna gra ani sesja prospero-win w toku); zgoda użytkownika
   na wysyłkę. Polecenia łączące się z PS5 — systemowym Pythonem (`/usr/bin/python3`).
1. **Runtime `.4`**: `make deploy-runtime DEPLOY_ARGS=--dry-run`, potem `PS5_HOST=$PS5_HOST make deploy-runtime`.
   Runtime ~670 MB (2 345 plików), szablon ~369 MB (1 919 plików, nowy katalog `template/0.2.0-ps5steam.4/`).
   Ręcznie dołożony 2026-10-27 `winedmo.prx` (`830b7a0e…`, FFmpeg 8.1.1) zostaje nadpisany wersją z pakietu.
2. **Aplikacja**: `/usr/bin/python3 scripts/native_app.py update --host $PS5_HOST` z buildem z bramki końcowej
   `71001395d54d` (dziennik `PROGRESS.md` 2026-10-28) — tryb pada, rekord profilu v7, scalanie `prefix-*.reg`, D3D12;
   do dwóch wersji payloadów według `docs/DEPLOYMENT.md`. Bez nowej aplikacji stare prefiksy nie dostaną rejestrów
   filmów i .NET.
3. **Próby na konsoli** — §6, po kolei (wideo → .NET → pad → D3D12 → dnsapi → regresja).
4. Wycofanie runtime: `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.3/UPSTREAM-0.2.0-ps5steam.3.json` (szczegóły:
   `docs/DEPLOYMENT.md`, „Aktualizacja runtime 0.2.0-ps5steam.3 → 0.2.0-ps5steam.4”); aplikacja — poprzedni build
   z `dist/known-good/`.

Diagnostyka na konsoli (`/data/prospero-win/logs/session-N.log`, FTP 2121): `PW_WINE64 pad vibration_mode=2 rc=0`,
`PW_WINE64 input tuning stick_deadzone=… trigger_deadzone=… rumble=…`, brak `pw_wine_dl: cannot open … winegstreamer`
/ `… winedmo`, brak `class {…} not registered`; w logu aplikacji `runtime.stage 403` (odświeżenie prefiksu) i `855`
(media 0/1, dotnet 4/5).

## 6. Próby na konsoli (jedno pytanie = jedna kontrola)

Wideo
1. Czy Car Mechanic Simulator 2018 (Epic) odtwarza film samouczka bez komunikatu „check your system video codecs”?
2. Czy w tym filmie słychać dźwięk?
3. Czy film jest płynny (bez wyraźnego zacinania i rozjazdu obrazu z dźwiękiem)?
4. Czy log sesji CMS 2018 nie zawiera `pw_wine_dl: cannot open` dla `winegstreamer` ani `winedmo`?
5. Czy log aplikacji przy pierwszym starcie CMS 2018 ma `runtime.stage 855` z wartością 0 (media scalone), a przy
   drugim starcie 1?
6. Czy po wyjściu z CMS 2018 aplikacja wraca do launchera bez zawieszenia?

.NET / Mono
7. Czy Brothers: A Tale of Two Sons uruchamia się z Wine Mono z pakietu (bez `*-api`) tak jak na `.3`?
8. Czy log sesji Brothers nie zawiera `LoadLibraryShim error reading registry key for installroot`?

Pad
9. Czy w grze XInput z wibracjami (tryb Xbox, profil bez strojenia) pad wibruje?
10. Czy log sesji tej gry zawiera `PW_WINE64 pad vibration_mode=2 rc=0`?
11. Czy przy „Siła wibracji” 30 % (edytor „Sterowanie”) wibracja jest wyraźnie słabsza niż przy „Jak w grze”?
12. Czy przy martwej strefie gałek 30 % lekkie wychylenie gałki nic nie robi?
13. Czy przy martwej strefie gałek 30 % pełne wychylenie nadal daje maksymalny ruch?
14. Czy log sesji zawiera `PW_WINE64 input tuning stick_deadzone=30 …`?
15. Czy Trine 2 bez ręcznego wyboru pokazuje w profilu „Automatycznie: pad Xbox”?
16. Czy w Trine 2 prawa gałka steruje zgodnie z wychyleniem (nie jest stale „w lewo”)?

D3D12
17. Czy gra wymagająca DX12 (jeśli jest w bibliotece) dochodzi do menu z obrazem?
18. Czy po wyjściu z tej gry aplikacja wraca poprawnie, a log nie ma błędów `vkd3d`/`dxgi` przy tworzeniu urządzenia?

dnsapi
19. Czy gra lub launcher, który wcześniej padał w `dnsapi`/`GetAdaptersAddresses`, teraz startuje bez access violation?

Regresja (gry działające na `.3`)
20. Czy Euro Truck Simulator 2 startuje i jeździ jak na `.3`?
21. Czy art of rally startuje i działa jak na `.3`?
22. Czy Mini Thief startuje i działa jak na `.3`?
23. Czy gra zainstalowana od nowa na `.4` (nowy prefiks z szablonu `.4`) startuje?

## 7. Otwarte sprawy

- Łatka edytora (`.local/runtime04/app/ui-tuning-rows.patch`: wiersze „Martwa strefa L2/R2” i „Siła wibracji”)
  **nałożona** w bramce końcowej 2026-10-28 (build `71001395d54d`).
- Wine Mono w pakiecie nie ma 156 dowiązań z archiwum (fasady `lib/mono/4.0`/`4.5` do GAC, narzędzia msbuild/xbuild)
  — tak jak kopia na konsoli; gdyby gra .NET nie znalazła zestawu z `lib/mono/4.5`, materializować dowiązania jako
  kopie (+~55 MB).
- VKD3D-Proton linkowany z `msvcrt` (wydanie: UCRT, jak PC5) — obserwować gry D3D12 padające w CRT.
- Dwa prefiksy na konsoli (`epic-71`, `steam-1190000`) mają `DisableGstByteStreamHandler=1` z próby 2026-10-27; na hoście
  działa z nim i bez niego — decyzja po próbie 1–3.
- Wydajność dekodowania H.264 i pamięć na konsoli nieznane (moduły media ~36 MiB, ładowane przy pierwszym filmie).
- `scripts/codecs/Dockerfile.media` buduje na obrazie `ps5steam-runtime-wineps5:1` (obraz zostaje; `.4` używa `:2`).

## 8. Kolejność na rano (ostateczna, bramka końcowa 2026-10-28)

Na hoście: aplikacja `71001395d54d` (`dist/PPSA99587`, wiersze strojenia pada w edytorze, notatka .NET), runtime `.4`
— pakiet `88ac7fac…43b7`, szablon `c68a6b50…9991`, `eboot.bin` `9ad8a6b6…ef71`. Konsola nietknięta
(nadal `26b2e3cc0259` + runtime `.3`).

a) **Za zgodą użytkownika i przy zamkniętej aplikacji**: `make deploy-runtime DEPLOY_ARGS=--dry-run`, potem
   `PS5_HOST=$PS5_HOST make deploy-runtime` (runtime `.4` + szablon `.4`; systemowy `/usr/bin/python3`).
b) **Aktualizacja aplikacji** nowym buildem: `/usr/bin/python3 scripts/native_app.py update --host $PS5_HOST`
   (`71001395d54d`; do dwóch wersji payloadów, `docs/DEPLOYMENT.md`). Najpierw (a), potem (b): nowa aplikacja scala
   `prefix-media.reg`/`prefix-dotnet.reg` tylko, gdy runtime ma możliwości `media`/`dotnet`.
c) **Próby na konsoli** — jedno pytanie = jedna kontrola, kolejność jak w §6:
   1. CMS 2018 — film samouczka (p. 1–6). **Decyzja w sprawie `user.reg.pre-winedmo`:** nie przywracać całego
      pliku przed próbą (cofnąłby zmiany `HKCU` od 2026-10-27, w tym ustawienia gry Unity zapisane w rejestrze).
      Najpierw próba z obecną wartością `DisableGstByteStreamHandler=1` w `epic-71` (host: ścieżka `dmo` też dekoduje,
      60 klatek). Potem, opcjonalnie, usunąć **tylko** tę wartość z `user.reg` w `epic-71` i `steam-1190000` i powtórzyć
      p. 1 — to ścieżka świeżych prefiksów `.4`; jeśli bez wartości film nie działa, wartość wraca, a wynik trafia
      do `PROGRESS.md`. Przywrócenie `user.reg.pre-winedmo` tylko na wyraźne polecenie.
   2. Brothers: A Tale of Two Sons z Wine Mono z pakietu (p. 7–8).
   3. Wibracje w trybie pada Xbox (p. 9–10).
   4. Z edytora „Sterowanie”: martwa strefa gałek, martwa strefa L2/R2 i siła wibracji (p. 11–14).
   5. Trine 2 — tryb automatyczny = „Automatycznie: pad Xbox”, prawa gałka poprawna (p. 15–16).
   6. Gra D3D12, jeśli jest w bibliotece (p. 17–18).
   7. dnsapi — gra/launcher bez access violation (p. 19).
   8. Regresja: ETS2, art of rally, Mini Thief, gra z nowym prefiksem `.4` (p. 20–23).
   Wyniki: dziennik `PROGRESS.md`; pozycja 68 do odznaczenia dopiero po p. 1–3 na konsoli.

**Wycofanie do `.3`** (gdy regresja w p. 20–23 albo awaria startu gier):
1. Aplikacja zamknięta; `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.3/UPSTREAM-0.2.0-ps5steam.3.json` (najpierw z `--dry-run`).
2. Aplikacja `71001395d54d` działa też z `.3` (strojenie pada, scalanie rejestrów i D3D12 zależą od możliwości
   z manifestu), więc zwykle zostaje. Wycofanie aplikacji (do `26b2e3cc0259` — kopia pakietu z konsoli jest już w `dist/known-good/26b2e3cc0259/` (8 plików, `SHA256SUMS`);
   starsza kopia: `dist/known-good/aa8e246c67e2/`; `native_app.py update`)
   tylko przy jej własnym błędzie; starsza aplikacja odrzuca profile gier zapisane jako v7 (ze strojeniem pada,
   `profile.stage 4`) — wtedy profil tej gry trzeba ustawić od nowa.
3. Prefiksy scalone w `.4` zachowują wpisy rejestru (nieszkodliwe na `.3`); pierwsza gra po wycofaniu odświeża
   `drive_c/windows` z szablonu `.3` (`docs/DEPLOYMENT.md`, „… i wycofanie”).
4. Zapis w `PROGRESS.md` (co, dlaczego, build/runtime po wycofaniu).
