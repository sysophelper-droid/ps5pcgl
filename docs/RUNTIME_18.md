# Runtime `0.2.0-ps5steam.18` — wyrównane bufory XAudio2 (Metro: Last Light)

[English version](en/RUNTIME_18.md)

Stan: 2026-11-03, **wdrożony** (HTTP: 1931 plików wysłanych, 2377 bez zmian); próba M1 zaliczona 2026-11-03 (Metro: Last Light startuje i działa). Wcześniej: `0.2.0-ps5steam.17` ([RUNTIME_17.md](RUNTIME_17.md)). Kontrakt aplikacja ↔ runtime
bez zmian; aplikacja bez zmian (1.0.17).

| Łatka | Co |
| --- | --- |
| fork **0053** = Wine **1077** (nasza) | alokator `xaudio2` daje FAudio bloki wyrównane do 16 B (blok z `CoTaskMemAlloc` i rozmiar zapisane tuż przed nim — dla `free`/`realloc`) |

## 1. Objaw

Metro: Last Light (Steam 43160, 32-bit) kończył się przy pierwszym dźwięku: `Unhandled page fault on read access to FFFFFFFF at
address 004D96C0` w `MetroLL.ps5steam.exe+0xd96c0`, wywołanym z `xaudio2_7.dll` (przetwarzanie efektów). Kod w tym miejscu:
`0f 28 08` = `movaps xmm1,[eax]`, `eax=1ba37688` — adres wyrównany tylko do 8 B. Własny efekt dźwiękowy gry (XAPO) czyta bufor
instrukcją SSE wymagającą 16 B; Windows XAudio2 daje efektom takie bufory, a FAudio w Wine brało pamięć z `CoTaskMemAlloc`
(w procesie 32-bit wyrównanie 8 B) — błąd ochrony, który Wine zgłasza jako odczyt `FFFFFFFF`.

## 2. Próby na PS5

- M1. Metro: Last Light startuje, ma dźwięk.
- R1. Regresja: gry z XAudio2 (np. Samurai Warriors 4 DX, Trine 2) jak na `.17`.

## 3. Wycofanie

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.17/UPSTREAM-0.2.0-ps5steam.17.json
```

## 4. Sumy

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| łatka `0053-ps5steam-16-byte-aligned-memory-for-FAudio-s-effect-.patch` | `dc71ced0c9c6efed44ef2377c539ffc62304be110f886699bad07799a372168f` | Wine 1077 |
| `eboot.bin` | `c6076bf0290efad64a1d2496107c9b5f4bf74710e8d5089c8268090d930083e0` | fork 0042–0053 |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.18.zip` | `93a14ed1a1638e56449289c34d44a381a302015a1ce5e0879659bfe4091f4f2a` | 2388; manifest `58d4926b463f1952a092ad0a9063786ac094feea84882146c62f229b590113e1`; 20 modułów `xaudio2_0`–`_9` (x86, x64) zmienionych |
| szablon `ps5steam-template-0.2.0-ps5steam.18.zip` | `a5294bc6ce8ed1b20bf4c764318f1decd3de20d21f4b26db38a3837354c461b0` | zawartość `.17` |

Seria Wine: 187 łatek, `95d17103e9effef2d5662424f5cb6f84d51ba3d2815d7219ed9ba1ad4b43bde9`. Testy: `test_runtime18/17/16`, `test_runtime_build`, `test_runtime_deploy` — 108 OK.

