# Rdzeń renderera UI 2.0 i ikony przycisków PS5 (zadania 60-CPU, 61)

[English version](en/UI_RENDERER.md)

Pakiet WP-H. Data: 2026-10-25. Stan: zaimplementowane i przetestowane na hoście;
nie jest jeszcze podłączone do pętli UI (`video_ps5.c`, `renderer.c`) — to robi
integrator/WP-J (sekcja „Integracja” niżej).

## 1. Co to jest

Wspólna, niezależna od backendu **lista rysowania** (`DrawList`) dla nowych ekranów
UI 2.0, **rasteryzer CPU** oparty na funkcjach odległości (SDF), **atlas glifów**
z istniejących fontów (`assets/font_data.h`), **ikony przycisków DualSense** rysowane
wektorowo oraz **tokeny motywu** (`ui_theme.h`). Ten sam format instancji obsłuży
backend Vulkan (WP-I, `draw_vk.c`), więc ekrany piszemy raz.

```
ekrany UI ──► DrawList (1920×1080 wirtualnie, instancje 96 B + przebiegi)
                 ├── draw_cpu.c  → bufor liniowy ABGR8888 (jak renderer.c) → video_swizzle
                 └── draw_vk.c   → batch.vert/frag (WP-I)
font_atlas.c ── jeden atlas R8 (CPU próbkuje, GPU wysyła jako R8_UNORM)
ui_icons.c ──── ikony pada + pasek podpowiedzi (prymitywy listy, bez glifów)
ui_theme.h ──── paleta, siatka odstępów, rozmiary okładek, czasy animacji
```

| Plik | Rola |
| --- | --- |
| `src/draw_list.{h,c}` | nagrywanie klatki: prymitywy, tekst, stosy clip/krycie/transformacja, `dl_damage` |
| `src/draw_cpu.{h,c}` | rasteryzacja SDF na CPU, mieszanie, próbkowanie tekstur, brudne prostokąty |
| `src/font_atlas.{h,c}` | atlas R8 2048×1008 (shelf packer), wyszukiwanie glifów, UTF-8, szerokość tekstu |
| `src/ui_icons.{h,c}` | 23 ikony DualSense, 3 style + wyłączone, pasek podpowiedzi |
| `src/ui_theme.h` | tokeny motywu (nagłówek, bez stanu) |
| `tests/draw_list_harness.c` | harness hosta (sceny, testy API, fuzzing, pomiar) |
| `tests/test_draw_list.py`, `tests/test_ui_icons.py` | testy unittest |
| `tests/fixtures/draw_golden/*.png` | złote obrazy (16 scen) |

## 2. Pochodzenie kodu

Układ instancji, numery kształtów, znaczenie parametrów oraz funkcje odległości
(`round_box`, `triangle`, `star5`, wycinek pierścienia, kapsuła, ścięte rogi, cień
`smoothstep`, mieszanie obramowania, antyaliasing `clamp(0.5 - d/px)`) są przeniesione
do C z **PS5_VKHomebrewUI** (`src/gfx/draw_list.{hpp,cpp}`, `src/gfx/vk/shaders/batch.frag`,
`batch.vert`; Copyright (C) 2026 BlackBearReloaded, Copyright (C) 2026 Mihawk;
**GPL-3.0-or-later**, zgodna z projektem), repozytorium
`https://github.com/mihawk-99/PS5_VKHomebrewUI`, rewizja
`2188642afbcc8d84d36149124f3d9e39dc1b1a05`. Nie vendorujemy plików — to port; pochodzenie
jest zapisane w nagłówkach `draw_list.{h,c}`, `draw_cpu.{h,c}`. Reszta (arena, walidacja,
spany, próbkowanie, atlas, ikony, czcionka kreskowa) jest własna.

## 3. Model współrzędnych i kontrakt backendów

Ten rozdział jest **kontraktem dla WP-I** (Vulkan) — oba backendy muszą go spełniać.

- **Płótno wirtualne** 1920×1080; powierzchnia = `wirtualne × scale + offset`
  (`draw_cpu_target` dopasowuje z letterboxem, jak `fit_viewport`). Płótno jest
  **niejawnym korzeniem przycinania**: nic poza nim nie jest widoczne (Vulkan: scissor = viewport).
- **Reguła środka piksela**: piksel jest cieniowany, gdy jego środek leży w czworokącie
  instancji (prostokąt powiększony o `softness + 1 px` dla kształtów SDF, bez powiększenia
  dla glifów i obrazów; obrócone — prostokąt obejmujący).
- **Clip** przebiegu w pikselach powierzchni: krawędzie zaokrąglane do najbliższej liczby
  całkowitej (`floor(v + 0.5)`) — tak samo ustawić `vkCmdSetScissor`.
- **Mieszanie**: kolory proste (nie premultiplikowane), `rgb = src·a + dst·(1−a)`,
  `a = a + dst.a·(1−a)` (Vulkan: `SRC_ALPHA/ONE_MINUS_SRC_ALPHA`, `ONE/ONE_MINUS_SRC_ALPHA`),
  przestrzeń UNORM (swapchain `B8G8R8A8_UNORM`, nie SRGB). CPU liczy wagę 8-bitową
  (`round(a·256)`) — różnica do GPU ≤ 1 poziom.
- **Gradient**: `t` jak w `batch.vert` — liniowo po powiększonym czworokącie:
  `t = (y_lokalne_od_góry + pad) / (h + 2·pad)` (poziomy: po x, gdy `extra[1] > 0.5` dla kształtu 0).
- **Tekstury**: próbkowanie dwuliniowe, **clamp-to-edge**, `uv` z `extra` interpolowane po
  prostokącie (bez powiększenia). Środki tekseli przy skali 1:1 dają wartości dokładne.
- **Glify (zmiana względem `batch.frag`)**: nasze fonty to pokrycie, nie SDF.
  `params[0] == 0` ⇒ `alpha = kolor.a × próbka` (tryb pokrycia); `params[0] > 0` ⇒ wzór SDF
  z `batch.frag` (na przyszłe fonty SDF). WP-I musi dodać tę gałąź w shaderze.
  Atlas jest w slocie fontów 1 (`DL_FONT_TEXTURE = 0xf0000001`, `params[2] = 1`); glify nie
  dzielą przebiegów (tekstura przebiegu = 0).
- Kąty: radiany; łuk — zgodnie z ruchem wskazówek zegara od godziny 12; obrót prostokąta
  i trójkąta — wokół środka zgodnie z ruchem wskazówek (π/2 = trójkąt w prawo).

### Instancja (96 B, `DlInstance`, kolejność atrybutów wierzchołka)

`rect[4]` (x, y, w, h), `color_top[4]`, `color_bottom[4]`, `border_color[4]`, `params[4]`, `extra[4]`.

| Kształt (`params[3]`) | `params` | `extra` |
| --- | --- | --- |
| 0 prostokąt zaokrąglony | promień, obramowanie, 0 | kąt, poziomy gradient (0/1) |
| 1 glif | zakres SDF (0 = pokrycie), 0, slot fontu | u0, v0, u1, v1 |
| 2 cień / poświata | promień, 0, miękkość (≥ 0,5) | kąt |
| 3 obraz | promień, 0, 0 | u0, v0, u1, v1 (kolory = tint) |
| 4 kapsuła | 0, grubość, 0 | x1, y1, x2, y2 (wirtualne) |
| 5 trójkąt | 0, kontur (0 = wypełniony), 0 | kąt |
| 6 gwiazda | 0, kontur, 0 | — |
| 7 łuk | początek, grubość, 0 | rozpiętość (≤ 2π), ścięte końce (0/1) |
| 8 ścięte rogi | ścięcie, obramowanie, 0 | — |

`DlRun {first, count, texture, clipped, clip}` — kolejne instancje z tą samą teksturą
obrazu i tym samym clipem (instancje bez tekstury dołączają do przebiegu teksturowanego).

## 4. API (skrót)

### `draw_list.h`
- `dl_create(max_instances, max_runs)` (0 = 8192/1024, limity 65 536/16 384), `dl_destroy`,
  `dl_reset` (na początku klatki), `dl_instances`, `dl_runs`, `dl_stats`, `dl_bytes`.
- Prymitywy: `dl_rect`, `dl_rounded_rect`, `dl_bordered_rect`, `dl_gradient`, `dl_gradient_h`,
  `dl_rotated_rect`, `dl_chamfer_rect`, `dl_shadow`, `dl_glow`, `dl_circle`, `dl_ring`, `dl_arc`,
  `dl_capsule`, `dl_triangle`, `dl_star`, `dl_image`, `dl_image_gradient`.
  Zwracają 0 (zapisane albo odrzucone jako niewidoczne: zerowy rozmiar, przezroczyste,
  poza płótnem/clipem) lub −1 z `errno` `ENOSPC` (arena pełna — liczone w `dropped`) /
  `EINVAL` (NaN/Inf, ujemny rozmiar, |współrzędna| > 100 000, |kąt| > 1000 — liczone w `invalid`).
  Po transformacji instancja też musi mieścić się w zakresie: krawędzie w ±200 000, rozmiar
  ≤ 400 000 pikseli wirtualnych (stos powiększeń mnoży rozmiary) — inaczej `EINVAL`.
- Tekst: `dl_text(dl, atlas, rola, tekst, x, linia_bazowa, kolor, &szerokość)` → liczba brakujących
  glifów (rysowanych jako `?`) lub −1; `dl_text_fit(..., max_szerokość, ...)` dla tekstów
  zewnętrznych (nazwy gier): nieobsługiwane znaki → `?`, za długie → ucięcie z „…”.
  Pozycja pióra i linia bazowa zaokrąglane do pełnych pikseli. Teksty ≥ 4096 B — `EINVAL`.
- Stan: `dl_push/pop_clip`, `dl_push/pop_opacity`, `dl_push/pop_transform(skala, ox, oy, dx, dy)`;
  głębokość stosów 16 (przepełnienie → `EOVERFLOW`, nadmiarowy `pop` liczony w `stack_errors`).
- `dl_damage(poprzednia, bieżąca, &rect)` → 0 bez zmian, 1 prostokąt zmian (piksele wirtualne,
  wyrównany do pełnych pikseli, z marginesem AA), 2 przerysuj całość (inna liczba instancji
  lub przepełnienie). **Zmiana pikseli tekstury przy tym samym id nie jest wykrywana** — nadaj
  nowe id (np. generacja w wyższych bitach) albo wymuś pełne przerysowanie.
- `dl_instance_bounds`, `dl_sincos` (deterministyczne, bez libm — natywny shim libc nie eksportuje
  funkcji matematycznych, a `sqrt` idzie przez `__builtin_sqrtf` → instrukcja).

### `draw_cpu.h`
- `draw_cpu_target(&t, piksele, szer, wys, stride)` — dopasowanie płótna (letterbox).
- `draw_cpu_clear(&t, 0xRRGGBB, damage|NULL)`.
- `draw_cpu_render(dl, &t, &źródła, damage|NULL, &statystyki)` — rysuje w kolejności na
  istniejących pikselach. `DrawCpuSources {atlas, lookup, context}`: `lookup(context, id, &DlTexture)`
  wołane raz na przebieg; formaty `DL_TEXTURE_RGBA8` (bajty R,G,B,A), `DL_TEXTURE_XRGB32`
  (`0x00RRGGBB`, nieprzezroczyste — dokładnie `CoverView.pixels`), `DL_TEXTURE_R8`.
  Brak tekstury/atlasu, zniekształcone instancje i przebiegi są pomijane i liczone
  (`missing_textures`, `invalid`), nigdy nie są fatalne.
- Bez alokacji, bez stanu globalnego (re-entrant: można dzielić klatkę na pasy w wątkach),
  stos ≤ ~2 KiB. Wynik deterministyczny — te same bajty na arm64 (host) i x86-64 (konsola):
  `#pragma clang fp contract(off)`, własne `floor`/`sincos`; test porównuje -O1+ASan z -O2.

### Brudne prostokąty (zalecany wzorzec)
Dwie listy na zmianę (`prev`, `cur`): po nagraniu `cur` → `kind = dl_damage(prev, cur, &r)`;
`kind==0` nic nie rysuj (VideoOut trzyma ostatnią klatkę — uwaga: przy dwóch buforach
VideoOut trzeba odtworzyć region w obu, czyli sumę dwóch ostatnich prostokątów);
`kind==1` `draw_cpu_clear(&t, tło, &r)` + `draw_cpu_render(cur, &t, &src, &r, …)`;
`kind==2` pełna klatka. Test dowodzi, że aktualizacja częściowa = pełne przerysowanie (0 różnic).

### `font_atlas.h`
- `font_atlas_create()` — walidacja wygenerowanych danych (kody rosnące, wymiary ≤ 256,
  przesunięcia w granicach tablic, obecny `?`), pakowanie półkowe (najwyższe najpierw,
  odstęp 1 teksel), piksele przez `memory_budget`: **2 064 384 B** (2048×1008).
- `font_atlas_glyph(atlas, rola, kod)` — tablica bezpośrednia dla U+0000–U+017F, wyszukiwanie
  binarne dla reszty (zamiast liniowego 327 porównań w `renderer.c`).
- `font_atlas_text_width`, `font_atlas_has_glyph`, `font_atlas_ascent`, `font_atlas_line_height`,
  `font_utf8_next` (te same reguły co `ui_next_utf8`).
- Role: 0 nagłówek 96 px, 1 tekst 42 px, 2 mały 28 px, 3 „polish” 62 px.

### `ui_icons.h`
- `ui_icon_draw(dl, ikona, x, y, rozmiar, styl)`, `ui_icon_width`, `ui_icon_id` (stały
  identyfikator), `ui_icon_label` (polska nazwa przycisku do ekranu Pomocy).
- Ikony: ✕ ○ △ □, L1 R1 (kapsuła), L2 R2 (spust — mocniej zaokrąglony), L3 R3, Options (≡),
  Create (trzy promienie), panel dotykowy, PS, krzyżak (wszystkie kierunki, góra, dół, lewo,
  prawo, góra/dół, lewo/prawo), lewa i prawa gałka.
- Litery na przyciskach (L, R, 1, 2, 3, P, S) to **wbudowana czcionka kreskowa** z kapsuł i łuków —
  skaluje się do dowolnego rozmiaru (8–512 px), identyczna na CPU i GPU, bez glifów fontu.
- Style: `MONO` (jasny symbol na ciemnym dysku), `COLOR` (kolory PlayStation dla ✕ ○ △ □),
  `INVERSE` (ciemny symbol na jasnym dysku — element z fokusem), flaga `DISABLED`
  (kolory zmieszane z tłem motywu). Wszystkie kolory ikon są nieprzezroczyste, więc
  nachodzące części (ramiona krzyżaka, złącza liter) nie dają podwójnego mieszania.
  Przy wygaszaniu ikony przez `dl_push_opacity` złącza kresek mogą być minimalnie jaśniejsze.
- `ui_hint_bar(dl, podpowiedzi, n ≤ 8, atlas, x, y, wyrównanie, styl, &szerokość)` — rząd
  `[ikona][ikona] etykieta` (kolejność argumentów jak w DESIGN_E_G: lista, podpowiedzi, n, …);
  `dl == NULL` tylko mierzy. Zwraca liczbę brakujących glifów albo −1: `ENOSPC` (lista pełna),
  `EINVAL` (złe argumenty lub rząd poza zakresem po bieżącej transformacji). Tak samo `ui_icon_draw`.
  Każda etykieta planowanych pasków (Wybierz, Wstecz, Szukaj, Opcje, Zakładki, Ulubione,
  Wstrzymaj, Wznów, Anuluj, Potwierdź, Graj, Zainstaluj, Zarządzaj…) ma wszystkie glify.

### `ui_theme.h`
Paleta identyczna z `renderer.c` (`UI_COLOR_BACKGROUND 0x172638`, `TEXT 0xedf4f8`, `ACCENT 0x7eccef`,
`MUTED 0x9cb1c4`, `PANEL 0x23374c`, `SELECTED 0x304c65`, `OVERLAY 0x0f1b29`, `DIVIDER 0x34485d`) plus
nowe (gradient tła, sukces/ostrzeżenie/błąd, cień, kolory pada), siatka 8 px, marginesy
(120 px, pasek podpowiedzi y = 978), promienie, rozmiary okładek (siatka 228×342, karuzela
300×450, szczegóły 420×630, źródło 180×270), powiększenie fokusu 1,06, czasy animacji
(fokus 120 ms, przewijanie 180, przejście 220, zanikanie 160, okładka 140, cel 60 kl./s)
i `ui_ease_out`, `ui_anim_progress`.

## 5. Budżet pamięci

| Pozycja | Bajty |
| --- | --- |
| `DrawList` domyślna (8192 instancji, 1024 przebiegi) | 819 784 (≈ 0,8 MiB), dwie listy dla `dl_damage` ≈ 1,6 MiB |
| Atlas glifów | 2 064 384 + struktura ≈ 44 KiB (+16 KiB tymczasowo przy tworzeniu) |
| `draw_cpu_render` | 0 (stos ≤ ~2 KiB) |

Licznik `memory_budget` wraca do 0 po `dl_destroy`/`font_atlas_destroy` (sprawdzane w testach).
Przykładowa pełna scena biblioteki ma 288 instancji (3,5 % domyślnej areny).

## 6. Wydajność (host)

Pełna klatka biblioteki 1920×1080 (gradient tła, 18 okładek 228×342 skalowanych dwuliniowo
z 180×270 z zaokrąglonymi rogami i cieniami, fokus z poświatą, ~200 glifów, pasek podpowiedzi):
**średnio 8,0 ms, najlepiej 6,9 ms** na Apple M1 Pro (`-O2`, jeden wątek); nagranie listy 0,03 ms.
Cel < 12 ms spełniony. Optymalizacje: spany (wnętrze prostokątów i cieni wypełniane bez SDF),
pierwiastek tylko w narożnikach, mieszanie stałoprzecinkowe 2 kanały/operację, kolumny tekseli
liczone raz na instancję, ścieżka „okładka nieprzezroczysta” bez mieszania.
Konsola (Zen 2, 3,5 GHz) — do zmierzenia (próba niżej); oczekiwane podobne lub ~1,5× wolniej.

## 7. Diagnostyka (`ui.renderer`)

Moduły nie wysyłają zdarzeń same (są czyste i testowalne); emituje je pętla UI (integrator/WP-J)
istniejącym zdarzeniem `ui.renderer` (`result` 0..1 000 000 = kod, `error` = wartość):

| `result` | Znaczenie | `error` |
| --- | --- | --- |
| 1 | wybrany backend | 0 CPU, 1 Vulkan, 2 raster CPU + prezentacja Vulkan |
| 2 | lista przepełniona w klatce | `DlStats.dropped` |
| 3 | nie utworzono atlasu | `errno` |
| 4 | odrzucone instancje (nagranie + raster) | `DlStats.invalid + DrawCpuStats.invalid` |
| 5 | brakujące tekstury/atlas | `DrawCpuStats.missing_textures` |
| 6 | czas rastra CPU (raz na ≥ 5 s) | mikrosekundy (średnia) |
| 7 | brakujące glify w klatce | liczba |

Kody 2–5 i 7 — tylko przy zmianie wartości (bez zalewania logów). Żadnych nazw gier ani tekstów.

## 8. Znane braki

- Brak backendu GPU (WP-I) i podłączenia do ekranów (WP-J); stare ekrany nadal rysuje `renderer.c`.
- `font_atlas.c` dołącza `assets/font_data.h` tak jak `renderer.c` — do czasu migracji
  `renderer.c` dane alfa (~1,8 MB) są w ELF dwa razy.
- Glify są bitmapami pokrycia o stałych rozmiarach (4 role); skalowanie transformacją
  (animacja powiększenia) próbkuje dwuliniowo — tekst w powiększonej karcie jest lekko miękki.
  Fonty SDF — później (format instancji już to przewiduje).
- `dl_polygon` (dowolne wielokąty z VKHomebrewUI) i `glass` (rozmycie tła) nie są przeniesione.
- Kolory ikon pada są przybliżeniem kolorów PlayStation; kształt ikony Create i PS jest własnym,
  uproszczonym rysunkiem (bez logotypów).
- Wydajność na konsoli niezmierzona.
