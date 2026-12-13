# Runtime 0.2.0-ps5steam.36

[English version](en/RUNTIME_36.md)

Wydanie samego tytułu (bez zmian Wine), w układzie prywatnym w tytule PPSA99587 ([RUNTIME_FETCH.md](RUNTIME_FETCH.md)).
Poprzednie wydanie: `0.2.0-ps5steam.35`. Opublikowane jako wydanie GitHub `runtime-0.2.0-ps5steam.36` i pobierane przez
aplikację od 1.3.0. Przypięte w locku 2026-12-13 po przebudowie od zera, dwa przebiegi bajt w bajt.

| Łatka forka | Zmiana |
| --- | --- |
| 0105 | gra uruchomiona z kafelka kończy hosta w tytule po identyfikatorze aplikacji przed `LoadExec("exit")` |
| 0106 | gra uruchomiona z kafelka wraca do `/app0/eboot.bin` ze słowami powrotu i `home=1`, zamiast kończyć hosta |

## 1. Przypięcie

| Element | Wartość |
| --- | --- |
| `eboot.bin` tytułu (`fork.eboot_sha256`) | `feea025702ec7f5e26d851fa09b0c1d96935dbb556b771778ba6aaa4080b1b0e` |
| build id (`fork.eboot_build_id`) | `71cc025dde607e55e967db9ff39085f15a814a1d` |
| ładowacz procesów pomocniczych `pw_child.elf` | `d9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5` |
| host w tytule `pw.bin` (w zipie aplikacji) | `9a62f403c701cf61b17e5470a85fd105ed1590546767f6c0ff159d7e8550d639` |
| szablon prefiksu (1932 pliki, nakładka `.35`) | `39dd25883f0dea23ba67aa53ae5a2f147e58fbff0cb25f63a6aefe39afe0161f` |
| pakiet in-title `ps5pcgl-runtime-0.2.0-ps5steam.36.zip` (2476 plików) | `b7b31120f119d8002cbe4bc4d908f98d984a14a0aeda25fa05670edfb605a689` |
| manifest `ps5steam-runtime.json` | `d7bd8b26cd9252453d60d5f1da25869872d9a90fe8f711205100110ab2ec22d7` |
| zip wydania GitHub (bez `pw.bin`, `runtime_build.py publish`) | `d1939ef846086269206494a8bf5397340b79af2856f48db2d9ba0dd681977d37` |

Moduły Wine bez zmian od `.33` (seria 277 łatek, `fac27237…`).

## 2. Przebudowa i powtarzalność

Kolejno, każdy krok dwa razy: `runtime_build.py title --in-title` (host `pw.bin` identyczny z wgranym i opublikowanym),
`title` (tytuł do przypięcia), `template-overlay`, `package --in-title` — oba przebiegi bajt w bajt i identyczne z pakietem
opublikowanym wcześniej bez przypięcia; potem `pin` i `verify --locks-only`. Opublikowane wydanie i przypięcie w aplikacji
(`src/runtime_pin_data.h`) pozostają ważne. Kopia locka do wycofania: `.toolchain/runtime/package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json`.

## 3. Testy

`test_runtime*` 662 testy OK (8 pominiętych); wcześniej 11 testów runtime'u nie przechodziło z powodu braku przypięcia.
