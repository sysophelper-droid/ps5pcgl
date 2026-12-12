# Runtime `0.2.0-ps5steam.16` — Horizon Zero Dawn: czujka zatrzymań na flipach i VKD3D bez `present_wait`

[English version](en/RUNTIME_16.md)

Stan: 2026-11-03, **wdrożony na konsolę** (HTTP: 1922 pliki wysłane, 2394 bez zmian) z aplikacją 1.0.14 / `2db3edaee298`; czeka na próby H1–H2. Wcześniej: `0.2.0-ps5steam.15` ([RUNTIME_15.md](RUNTIME_15.md)). Nowa możliwość
w manifeście: **`vkd3d_env`**. Aplikacja: 1.0.14 (§3).

| Łatka | Co |
| --- | --- |
| fork **0051** | czujka zatrzymań tytułu liczy klatkę Vulkan tylko wtedy, gdy RADV wykonał flip (`pw_videoout_stats`); wiersz `alive` podaje `vk_flips`, `vk_queued`, `vk_wait_ms`; `[debug] env` przyjmuje zmienne VKD3D-Proton (`VKD3D_*`) |
| RADV **0009** (nasza) | `wsi_videoout_stats`: liczba flipów, obrazy w kolejce i czas, przez który wątek flipów czeka na fence najstarszego; `libvulkan.prx` eksportuje `pw_videoout_stats` |

## 1. Objaw (aplikacja 1.0.13, runtime `.15`)

Horizon Zero Dawn (Steam 1151640): okno ma pierwszy plan (`focus fg=1`), gra wczytuje dane i zapisy, VKD3D-Proton tworzy łańcuch
wymiany 1920×1080 (ekran dostaje obraz 1908×1042, skalowany), po ~9 s ekran pozostaje czarny. Pętla gry żyje (≈170 `GetKeyState`/s,
dźwięk generowany, ~20% jednego rdzenia), bez awarii. Tytuł zapisał `vk presenting=1` i więcej nic: łańcuch wymiany „zajęty”,
więc czujka zatrzymań uznawała to za klatki i **nie zrzuciła wątków**. `vk_shown` liczy tylko klatki GDI, nie klatki gry.

## 2. Zmiany

- **Diagnostyka (fork 0051 + RADV 0009).** Klatka Vulkan = flip, który się wykonał. Obraz zablokowany na fence GPU nie jest już
  klatką: po `PW_STALL_AFTER_MS` log dostaje `stall start kind=frozen`, a po `PW_STALL_DUMP_MS` zrzut wątków (Wine 0995). Wiersz
  `alive` rozstrzyga przyczynę: `vk_flips` rośnie → gra wyświetla (czarne) klatki; `vk_flips` stoi, `vk_queued>0`, `vk_wait_ms` rośnie
  → GPU nie kończy klatki.
- **Kandydat na poprawkę (aplikacja).** Dla HZD na ścieżce D3D12: `env = VKD3D_DISABLE_EXTENSIONS=VK_KHR_present_wait` (VKD3D-Proton
  bez czekania na wyświetlenie obrazu). Generator zapisuje ten wiersz tylko przy możliwości `vkd3d_env` (starszy parser odrzuciłby
  rodzinę `VKD3D_`) i gdy jest wolny jeden z 5 wierszy `env`.
- **Log plików Wine wyłączony** w profilu HZD na konsoli (`wine_debug` 2 → 0; plik
  `/data/ps5pcgamelauncher/profiles/steam-1151640.bin` przepisany kodem `game_profile`, suma sprawdzona po wgraniu).

## 2a. Próba na `.16` (aplikacja 1.0.14 / `2db3edaee298`): nadal czarno

`VK_KHR_present_wait` wyłączone (VKD3D: „supports neither present_wait1 or present_wait2”), ale ekran czarny: `vk_flips` rośnie
~58/s, `vk_queued=0`, `vk_wait_ms=0` — gra **wyświetla czarne klatki**, nic nie czeka na GPU; dźwięk generowany, ale cichy
(`audible=0`). VKD3D-Proton korzysta z `VK_EXT_descriptor_buffer` RADV portu PS5 (mało sprawdzona ścieżka). Aplikacja 1.0.15:
wiersz HZD to `VKD3D_DISABLE_EXTENSIONS=VK_KHR_present_wait,VK_EXT_descriptor_buffer`, a edytor profilu przyjmuje własne wiersze
`VKD3D_*` (np. `VKD3D_CONFIG=…`) — kolejne próby bez nowej wersji; na runtime bez `vkd3d_env` są pomijane.

## 3. Aplikacja 1.0.14

`RUNTIME_CAP_VKD3D_ENV` (1<<17), `RuntimeLaunchSpec.vkd3d_no_present_wait`, ustawienie dla Steam 1151640 przy grafice D3D12
(`src/game_launch.c`), wiersz w `runtime_profile_render`. Testy: `test_runtime_prospero` (nowy test: wiersz tylko z możliwością),
`test_game_launch` 69/69.

## 4. Próby na PS5

- H1. HZD: intro/menu widoczne?
- H2. Jeśli nadal czarno: wiersze `alive … vk_flips=… vk_queued=… vk_wait_ms=…`, `stall start` i `stall threads` (zrzut wątków).
- R1. Regresja: gry Vulkan/DXVK/VKD3D jak na `.15` (Detroit, Fahrenheit, Trine 2).

## 5. Artefakty i wycofanie

Sumy: §6. Wycofanie do `.15`:
```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.15/UPSTREAM-0.2.0-ps5steam.15.json
```

## 6. Sumy

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| łatka `0051-ps5steam-a-stall-watch-that-counts-flips-and-VKD3D_-.patch` | `57c2103367d97fe3c41ea2b44a44e6e044531525f72909836648b7b45a0fd52b` | tytuł, `pw_vulkan_radv.c`, `link_radv_prx.sh` |
| RADV `0009-wsi-videoout-Flips-queued-presents-and-the-fence-wai.patch` | `6604b3b64c144491a25f4ec6d80a3f73e423e31b51787493238af45e7e75f968` | PS5_Mesa `01d7057` + 9 → `d067533`, archiwum `3f15df36…` |
| `eboot.bin` | `4eb5f2b0fd37c5946b69ccce40fb54d384f9172aab2a6a3a243b57ea09cc7359` | fork 0042–0051 |
| `x86_64-unix/libvulkan.prx` | `7d0c56d0267dfa3d50b190c78c3145308d24052bf22322719e85823d2df44d26` | 24718028 B; jedyny zmieniony moduł Wine względem `.15` |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.16.zip` | `ce9ec390695092a581138256151e034e580ad5098c5c35032da2d2569747bf32` | 291 471 377 B, 2386; manifest `9bf8297230e8f8633a2c790d9d432d62dfa6aceed8ba8a7b8f48175cc56b5747` |
| szablon `ps5steam-template-0.2.0-ps5steam.16.zip` | `9ab71635af2cd9c5815364427abba5efd242a8f4e00a9e023133f7ca8139cd01` | zawartość `.15` |

Testy: `test_runtime16/15/14`, `test_runtime_build`, `test_runtime_deploy`, `test_runtime06`, `test_runtime_prospero` — 162 OK; `test_game_launch` 69/69; test parsera forka `test_pw_game_profile` OK (`VKD3D_`).

