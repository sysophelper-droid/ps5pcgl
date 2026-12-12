# UI 2.0 renderer core and PS5 button icons (tasks 60-CPU, 61)

[Polska wersja](../UI_RENDERER.md)

Package WP-H. Date: 2026-10-25. Status: implemented and tested on the host;
not yet connected to the UI loop (`video_ps5.c`, `renderer.c`) — that is done by
the integrator/WP-J (section “Integration” below).

## 1. What it is

A shared, backend-independent **draw list** (`DrawList`) for the new UI 2.0
screens, a **CPU rasterizer** based on distance functions (SDF), a **glyph atlas**
built from the existing fonts (`assets/font_data.h`), vector-drawn **DualSense button icons**
and **theme tokens** (`ui_theme.h`). The same instance format will serve the
Vulkan backend (WP-I, `draw_vk.c`), so screens are written once.

```
ekrany UI ──► DrawList (1920×1080 wirtualnie, instancje 96 B + przebiegi)
                 ├── draw_cpu.c  → bufor liniowy ABGR8888 (jak renderer.c) → video_swizzle
                 └── draw_vk.c   → batch.vert/frag (WP-I)
font_atlas.c ── jeden atlas R8 (CPU próbkuje, GPU wysyła jako R8_UNORM)
ui_icons.c ──── ikony pada + pasek podpowiedzi (prymitywy listy, bez glifów)
ui_theme.h ──── paleta, siatka odstępów, rozmiary okładek, czasy animacji
```

(Diagram in English: UI screens ──► DrawList (1920×1080 virtual, 96 B instances + runs); `draw_cpu.c` → linear
ABGR8888 buffer (as `renderer.c`) → `video_swizzle`; `draw_vk.c` → `batch.vert/frag` (WP-I); `font_atlas.c` — one R8 atlas
(CPU samples it, GPU uploads it as R8_UNORM); `ui_icons.c` — pad icons + hint bar (list primitives, no glyphs);
`ui_theme.h` — palette, spacing grid, cover sizes, animation timings.)

| File | Role |
| --- | --- |
| `src/draw_list.{h,c}` | frame recording: primitives, text, clip/opacity/transform stacks, `dl_damage` |
| `src/draw_cpu.{h,c}` | SDF rasterization on the CPU, blending, texture sampling, dirty rectangles |
| `src/font_atlas.{h,c}` | R8 atlas 2048×1008 (shelf packer), glyph lookup, UTF-8, text width |
| `src/ui_icons.{h,c}` | 23 DualSense icons, 3 styles + disabled, hint bar |
| `src/ui_theme.h` | theme tokens (header, stateless) |
| `tests/draw_list_harness.c` | host harness (scenes, API tests, fuzzing, measurement) |
| `tests/test_draw_list.py`, `tests/test_ui_icons.py` | unittest tests |
| `tests/fixtures/draw_golden/*.png` | golden images (16 scenes) |

## 2. Code provenance

The instance layout, shape numbers, parameter meanings and distance functions
(`round_box`, `triangle`, `star5`, ring segment, capsule, chamfered corners, `smoothstep`
shadow, border blending, anti-aliasing `clamp(0.5 - d/px)`) are ported
to C from **PS5_VKHomebrewUI** (`src/gfx/draw_list.{hpp,cpp}`, `src/gfx/vk/shaders/batch.frag`,
`batch.vert`; Copyright (C) 2026 BlackBearReloaded, Copyright (C) 2026 Mihawk;
**GPL-3.0-or-later**, compatible with the project), repository
`https://github.com/mihawk-99/PS5_VKHomebrewUI`, revision
`2188642afbcc8d84d36149124f3d9e39dc1b1a05`. We do not vendor the files — it is a port; the provenance
is recorded in the headers of `draw_list.{h,c}`, `draw_cpu.{h,c}`. The rest (arena, validation,
spans, sampling, atlas, icons, stroke font) is our own.

## 3. Coordinate model and backend contract

This chapter is **the contract for WP-I** (Vulkan) — both backends must satisfy it.

- **Virtual canvas** 1920×1080; surface = `virtual × scale + offset`
  (`draw_cpu_target` fits it with letterboxing, like `fit_viewport`). The canvas is
  **the implicit clip root**: nothing outside it is visible (Vulkan: scissor = viewport).
- **Pixel-center rule**: a pixel is shaded when its center lies in the instance quad
  (rectangle enlarged by `softness + 1 px` for SDF shapes, no enlargement
  for glyphs and images; rotated — the bounding rectangle).
- **Clip** of a run in surface pixels: edges rounded to the nearest integer
  (`floor(v + 0.5)`) — set `vkCmdSetScissor` the same way.
- **Blending**: straight colors (not premultiplied), `rgb = src·a + dst·(1−a)`,
  `a = a + dst.a·(1−a)` (Vulkan: `SRC_ALPHA/ONE_MINUS_SRC_ALPHA`, `ONE/ONE_MINUS_SRC_ALPHA`),
  UNORM space (swapchain `B8G8R8A8_UNORM`, not SRGB). The CPU computes an 8-bit weight
  (`round(a·256)`) — difference to the GPU ≤ 1 level.
- **Gradient**: `t` as in `batch.vert` — linear over the enlarged quad:
  `t = (y_lokalne_od_góry + pad) / (h + 2·pad)` (local y from the top; horizontal: along x when `extra[1] > 0.5` for shape 0).
- **Textures**: bilinear sampling, **clamp-to-edge**, `uv` from `extra` interpolated over
  the rectangle (no enlargement). Texel centers at 1:1 scale give exact values.
- **Glyphs (change relative to `batch.frag`)**: our fonts are coverage, not SDF.
  `params[0] == 0` ⇒ `alpha = color.a × sample` (coverage mode); `params[0] > 0` ⇒ the SDF formula
  from `batch.frag` (for future SDF fonts). WP-I must add this branch in the shader.
  The atlas is in font slot 1 (`DL_FONT_TEXTURE = 0xf0000001`, `params[2] = 1`); glyphs do not
  split runs (run texture = 0).
- Angles: radians; arc — clockwise from 12 o'clock; rotation of a rectangle
  and a triangle — around the center, clockwise (π/2 = triangle pointing right).

### Instance (96 B, `DlInstance`, order of vertex attributes)

`rect[4]` (x, y, w, h), `color_top[4]`, `color_bottom[4]`, `border_color[4]`, `params[4]`, `extra[4]`.

| Shape (`params[3]`) | `params` | `extra` |
| --- | --- | --- |
| 0 rounded rectangle | radius, border, 0 | angle, horizontal gradient (0/1) |
| 1 glyph | SDF range (0 = coverage), 0, font slot | u0, v0, u1, v1 |
| 2 shadow / glow | radius, 0, softness (≥ 0.5) | angle |
| 3 image | radius, 0, 0 | u0, v0, u1, v1 (colors = tint) |
| 4 capsule | 0, thickness, 0 | x1, y1, x2, y2 (virtual) |
| 5 triangle | 0, outline (0 = filled), 0 | angle |
| 6 star | 0, outline, 0 | — |
| 7 arc | start, thickness, 0 | span (≤ 2π), cut ends (0/1) |
| 8 chamfered corners | chamfer, border, 0 | — |

`DlRun {first, count, texture, clipped, clip}` — consecutive instances with the same image
texture and the same clip (instances without a texture join a textured run).

## 4. API (summary)

### `draw_list.h`
- `dl_create(max_instances, max_runs)` (0 = 8192/1024, limits 65,536/16,384), `dl_destroy`,
  `dl_reset` (at the start of a frame), `dl_instances`, `dl_runs`, `dl_stats`, `dl_bytes`.
- Primitives: `dl_rect`, `dl_rounded_rect`, `dl_bordered_rect`, `dl_gradient`, `dl_gradient_h`,
  `dl_rotated_rect`, `dl_chamfer_rect`, `dl_shadow`, `dl_glow`, `dl_circle`, `dl_ring`, `dl_arc`,
  `dl_capsule`, `dl_triangle`, `dl_star`, `dl_image`, `dl_image_gradient`.
  They return 0 (recorded, or rejected as invisible: zero size, transparent,
  outside the canvas/clip) or −1 with `errno` `ENOSPC` (arena full — counted in `dropped`) /
  `EINVAL` (NaN/Inf, negative size, |coordinate| > 100,000, |angle| > 1000 — counted in `invalid`).
  After the transform the instance must also fit in range: edges within ±200,000, size
  ≤ 400,000 virtual pixels (the scale stack multiplies sizes) — otherwise `EINVAL`.
- Text: `dl_text(dl, atlas, rola, tekst, x, linia_bazowa, kolor, &szerokość)` (role, text, x, baseline, color, &width) → number of missing
  glyphs (drawn as `?`) or −1; `dl_text_fit(..., max_szerokość, ...)` (max width) for external
  texts (game names): unsupported characters → `?`, too long → truncated with “…”.
  The pen position and baseline are rounded to whole pixels. Texts ≥ 4096 B — `EINVAL`.
- State: `dl_push/pop_clip`, `dl_push/pop_opacity`, `dl_push/pop_transform(skala, ox, oy, dx, dy)` (scale, …);
  stack depth 16 (overflow → `EOVERFLOW`, an excess `pop` counted in `stack_errors`).
- `dl_damage(poprzednia, bieżąca, &rect)` (previous, current) → 0 no changes, 1 change rectangle (virtual pixels,
  aligned to whole pixels, with an AA margin), 2 redraw everything (different instance count
  or overflow). **A change of texture pixels with the same id is not detected** — assign
  a new id (e.g. a generation in the higher bits) or force a full redraw.
- `dl_instance_bounds`, `dl_sincos` (deterministic, without libm — the native libc shim does not export
  math functions, and `sqrt` goes through `__builtin_sqrtf` → an instruction).

### `draw_cpu.h`
- `draw_cpu_target(&t, piksele, szer, wys, stride)` (pixels, width, height, stride) — canvas fitting (letterbox).
- `draw_cpu_clear(&t, 0xRRGGBB, damage|NULL)`.
- `draw_cpu_render(dl, &t, &źródła, damage|NULL, &statystyki)` (sources, statistics) — draws in order onto
  existing pixels. `DrawCpuSources {atlas, lookup, context}`: `lookup(context, id, &DlTexture)`
  called once per run; formats `DL_TEXTURE_RGBA8` (bytes R,G,B,A), `DL_TEXTURE_XRGB32`
  (`0x00RRGGBB`, opaque — exactly `CoverView.pixels`), `DL_TEXTURE_R8`.
  A missing texture/atlas, malformed instances and runs are skipped and counted
  (`missing_textures`, `invalid`), never fatal.
- No allocations, no global state (re-entrant: a frame can be split into bands across threads),
  stack ≤ ~2 KiB. Deterministic result — the same bytes on arm64 (host) and x86-64 (console):
  `#pragma clang fp contract(off)`, our own `floor`/`sincos`; a test compares -O1+ASan with -O2.

### Dirty rectangles (recommended pattern)
Two lists alternating (`prev`, `cur`): after recording `cur` → `kind = dl_damage(prev, cur, &r)`;
`kind==0` draw nothing (VideoOut keeps the last frame — note: with two VideoOut
buffers the region has to be restored in both, i.e. the union of the last two rectangles);
`kind==1` `draw_cpu_clear(&t, tło, &r)` (background) + `draw_cpu_render(cur, &t, &src, &r, …)`;
`kind==2` full frame. A test proves that a partial update = a full redraw (0 differences).

### `font_atlas.h`
- `font_atlas_create()` — validation of the generated data (increasing codes, dimensions ≤ 256,
  offsets within array bounds, `?` present), shelf packing (tallest first,
  1-texel gap), pixels through `memory_budget`: **2,064,384 B** (2048×1008).
- `font_atlas_glyph(atlas, rola, kod)` (role, code) — direct table for U+0000–U+017F, binary
  search for the rest (instead of the linear 327 comparisons in `renderer.c`).
- `font_atlas_text_width`, `font_atlas_has_glyph`, `font_atlas_ascent`, `font_atlas_line_height`,
  `font_utf8_next` (the same rules as `ui_next_utf8`).
- Roles: 0 header 96 px, 1 text 42 px, 2 small 28 px, 3 “polish” 62 px.

### `ui_icons.h`
- `ui_icon_draw(dl, ikona, x, y, rozmiar, styl)` (icon, x, y, size, style), `ui_icon_width`, `ui_icon_id` (fixed
  identifier), `ui_icon_label` (Polish button name for the Help screen).
- Icons: ✕ ○ △ □, L1 R1 (capsule), L2 R2 (trigger — more rounded), L3 R3, Options (≡),
  Create (three rays), touch pad, PS, D-pad (all directions, up, down, left,
  right, up/down, left/right), left and right stick.
- Letters on buttons (L, R, 1, 2, 3, P, S) are a **built-in stroke font** made of capsules and arcs —
  it scales to any size (8–512 px), identical on CPU and GPU, without font glyphs.
- Styles: `MONO` (light symbol on a dark disc), `COLOR` (PlayStation colors for ✕ ○ △ □),
  `INVERSE` (dark symbol on a light disc — the focused element), the `DISABLED` flag
  (colors mixed with the theme background). All icon colors are opaque, so
  overlapping parts (D-pad arms, letter joints) do not cause double blending.
  When fading an icon out with `dl_push_opacity`, stroke joints may be slightly brighter.
- `ui_hint_bar(dl, podpowiedzi, n ≤ 8, atlas, x, y, wyrównanie, styl, &szerokość)` (hints, …, alignment, style, &width) — a row of
  `[icon][icon] label` (argument order as in DESIGN_E_G: list, hints, n, …);
  `dl == NULL` only measures. Returns the number of missing glyphs or −1: `ENOSPC` (list full),
  `EINVAL` (bad arguments or a row out of range after the current transform). The same for `ui_icon_draw`.
  Every label of the planned bars (Select, Back, Search, Options, Tabs, Favorites,
  Pause, Resume, Cancel, Confirm, Play, Install, Manage…; in Polish: Wybierz, Wstecz, Szukaj, Opcje, Zakładki, Ulubione,
  Wstrzymaj, Wznów, Anuluj, Potwierdź, Graj, Zainstaluj, Zarządzaj…) has all its glyphs.

### `ui_theme.h`
Palette identical to `renderer.c` (`UI_COLOR_BACKGROUND 0x172638`, `TEXT 0xedf4f8`, `ACCENT 0x7eccef`,
`MUTED 0x9cb1c4`, `PANEL 0x23374c`, `SELECTED 0x304c65`, `OVERLAY 0x0f1b29`, `DIVIDER 0x34485d`) plus
new ones (background gradient, success/warning/error, shadow, pad colors), 8 px grid, margins
(120 px, hint bar y = 978), radii, cover sizes (grid 228×342, carousel
300×450, details 420×630, source 180×270), focus scale 1.06, animation timings
(focus 120 ms, scrolling 180, transition 220, fade 160, cover 140, target 60 fps)
and `ui_ease_out`, `ui_anim_progress`.

## 5. Memory budget

| Item | Bytes |
| --- | --- |
| Default `DrawList` (8192 instances, 1024 runs) | 819,784 (≈ 0.8 MiB), two lists for `dl_damage` ≈ 1.6 MiB |
| Glyph atlas | 2,064,384 + structure ≈ 44 KiB (+16 KiB temporarily during creation) |
| `draw_cpu_render` | 0 (stack ≤ ~2 KiB) |

The `memory_budget` counter returns to 0 after `dl_destroy`/`font_atlas_destroy` (checked in tests).
A sample full library scene has 288 instances (3.5% of the default arena).

## 6. Performance (host)

A full 1920×1080 library frame (background gradient, 18 covers 228×342 bilinearly scaled
from 180×270 with rounded corners and shadows, focus with a glow, ~200 glyphs, hint bar):
**8.0 ms on average, 6.9 ms at best** on Apple M1 Pro (`-O2`, one thread); recording the list 0.03 ms.
The < 12 ms target is met. Optimizations: spans (interiors of rectangles and shadows filled without SDF),
square root only in corners, fixed-point blending 2 channels/operation, texel columns
computed once per instance, an “opaque cover” path without blending.
Console (Zen 2, 3.5 GHz) — to be measured (trial below); expected similar or ~1.5× slower.

## 7. Diagnostics (`ui.renderer`)

The modules do not send events themselves (they are pure and testable); they are emitted by the UI loop (integrator/WP-J)
with the existing `ui.renderer` event (`result` 0..1,000,000 = code, `error` = value):

| `result` | Meaning | `error` |
| --- | --- | --- |
| 1 | selected backend | 0 CPU, 1 Vulkan, 2 CPU raster + Vulkan presentation |
| 2 | list overflowed in a frame | `DlStats.dropped` |
| 3 | atlas not created | `errno` |
| 4 | rejected instances (recording + raster) | `DlStats.invalid + DrawCpuStats.invalid` |
| 5 | missing textures/atlas | `DrawCpuStats.missing_textures` |
| 6 | CPU raster time (once per ≥ 5 s) | microseconds (average) |
| 7 | missing glyphs in a frame | count |

Codes 2–5 and 7 — only when the value changes (no log flooding). No game names or texts.

## 8. Known gaps

- No GPU backend (WP-I) and no connection to screens (WP-J); the old screens are still drawn by `renderer.c`.
- `font_atlas.c` includes `assets/font_data.h` just like `renderer.c` — until `renderer.c` is
  migrated, the alpha data (~1.8 MB) is in the ELF twice.
- Glyphs are coverage bitmaps of fixed sizes (4 roles); scaling by transform
  (zoom animation) samples bilinearly — text in an enlarged card is slightly soft.
  SDF fonts — later (the instance format already provides for it).
- `dl_polygon` (arbitrary polygons from VKHomebrewUI) and `glass` (background blur) are not ported.
- The pad icon colors are an approximation of the PlayStation colors; the shape of the Create and PS icons is our own
  simplified drawing (no logos).
- Performance on the console not measured.
