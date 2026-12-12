# Runtime `0.2.0-ps5steam.22` — touchpad jako Back, Create tylko dla konsoli i kombinacji (pad Xbox)

[English version](en/RUNTIME_22.md)

Stan: 2026-11-16. Wcześniej: `0.2.0-ps5steam.21` ([RUNTIME_21.md](RUNTIME_21.md)). Zmienia się **tylko tytuł** — moduły Wine,
RADV, DXVK, VKD3D-Proton i szablon prefiksu (poza wersją w `template.json`) są bajt w bajt jak w `.21`.

| Łatka | Co |
| --- | --- |
| fork **0073** | tryb `xinput` (pad Xbox gry): kliknięcie touchpada → XInput **Back** (View), **Create nie jest żadnym przyciskiem XInput**; nic nie jest Guide |

## 1. Dlaczego

Do `.21` (jak upstream prospero-win v0.2.0, `native/pw_wine_display.c` `pad_buttons`) Create było XInput Back, a kliknięcie
touchpada — Guide. Create na PS5 otwiera menu zrzutów ekranu i służy kombinacjom tytułu (Options + Create — menu w grze i
zamykanie, Create + △ — przełączanie sterowania); gra widziała Back za każdym razem, gdy gracz zaczynał kombinację od Create (tytuł
wstrzymuje przyciski dopiero, gdy kombinacja się złoży — fork 0020/0056). Guide jest ukryty przez `XInputGetState`, więc touchpad w
większości gier nic nie robił.

## 2. Mapowanie

| Przycisk | Pad Xbox (`xinput`, część padowa `MIXED`) `.21` | `.22` | DualSense / PlayStation (DS4) |
| --- | --- | --- | --- |
| Create | Back | **—** (gra go nie widzi) | Create / Share (bez zmian) |
| Kliknięcie touchpada | Guide | **Back** | kliknięcie touchpada (bez zmian) |
| Options | Start | Start | Options |
| PS | konsola | konsola | konsola |

- Pozostałe przyciski, gałki i spusty bez zmian. Gracze 2–4 (`[input] players`) używają tej samej tabeli.
- DirectInput/winmm i Windows.Gaming.Input (fork 0050) czytają ten sam stan XInput — też widzą touchpad jako Back i nie widzą Create.
- Tryby `dualsense` i `playstation` bez zmian (pad PlayStation jak na PC). Przypisania klawiszy z profilu (klawiatura, `MIXED`) bez
  zmian — w presetach klawiatury Create to dalej `tab`.
- Bez nowej możliwości i bez zmian w aplikacji: aplikacja 1.1.8 działa z `.22` tak jak z `.21`.

## 3. Testy

- Fork: `tests/test_pw_wine_display.c` (w łatce) — tabela przycisku po przycisku (touchpad → Back), Create sam i w kombinacjach
  (Options + Create → tylko Start, Create + △ → tylko Y), żaden bit nie daje Guide; uruchamiany w kontenerze przy budowie tytułu.
- `tests/test_runtime22.py`: zamek (wersja, `.21` w previous, łatka 0073 z sumą, bez możliwości), mapowanie odczytane z łatki przed i
  po (Create → nic, touchpad → Back, pozostałe bez zmian), dokumentacja, pakiet.

## 4. Pakiet

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.22.zip` | `bbde2bc5a42ab7686702c4879b3eb36401cc90b76e51e9c97ca8b0c42e36c008` | 352 567 848 B, 2413 plików (`.21` + źródło łatki 0073); dwa przebiegi identyczne |
| manifest `ps5steam-runtime.json` | `358693d397e2c14d449887e23d2add623bc8e5ff8d0328f8f039a6a6d0533d1f` | 26 możliwości (jak `.21`) |
| `package.json` | `f5cb757fd33b3e51cb0dd14c414845cb75c5c37471dbb00a82a06b1de4a4635c` | |
| `eboot.bin` tytułu | `1ef231826749855823c04e62ed75f20ce0d7c37ea0977a5f62c09edfc8861839` | fork 0001–0073, build id `e6e31c38…`; dwie budowy identyczne, testy hosta forka OK |
| szablon `ps5steam-template-0.2.0-ps5steam.22.zip` | `d55bd8f6f11be7e2acc444c4eabe210949e740a964a08ff7a6f6e4c0b4d49701` | 1932 pliki, jak `.21` poza wersją; dwa przebiegi identyczne |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.22.json` | `72193f0539aa62960e60aa3c28920ff908dbf3cbacf22e21910feb85aa7d023e` | w `.toolchain/runtime/package/0.2.0-ps5steam.22/` |

`wine-ps5` z forkiem 0001–0073: seria Wine bez zmian (229 łatek, `e44cdcfb…`), wszystkie moduły równe przypięciom `.21`.

## 5. Próba na konsoli

1. Gra w trybie pada Xbox (np. Batman: Arkham Origins, ETS2): kliknięcie touchpada działa jak View/Back (mapa, menu wyboru), Create
   nie robi w grze nic (otwiera tylko menu zrzutów konsoli).
2. Options + Create i Create + △ działają jak dotąd, gra nie reaguje na Create przy ich rozpoczęciu.
3. Gra w trybie DualSense lub PlayStation: Create/Share i touchpad jak wcześniej.

Wycofanie do `.21` przez zamek:

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.21/UPSTREAM-0.2.0-ps5steam.21.json
```
