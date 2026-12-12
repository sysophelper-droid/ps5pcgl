# SteamStub — wykrywanie i zdejmowanie nakładki (zadanie 52a, krok 2)

Moduł: `src/steamstub.{h,c}` (korzysta z `src/pe_image.{h,c}` i AES z Mbed TLS). English: [en/STEAMSTUB.md](en/STEAMSTUB.md).
Testy: `tests/test_steamstub.py`, harness `tests/fixtures/steamstub/steamstub_harness.c`,
generator plików `tests/make_test_pe.py`. Dowody: STEAMSTUB_VERIFICATION.md.

## 1. Granice i pochodzenie

- Zgodnie z planem (§3 [PLAN_E_H.md](PLAN_E_H.md)) SteamStub jest obsługiwany **wyłącznie dla gier
  posiadanych przez zalogowane konto**. Kolejność: najpierw emulacja klienta Steam (WP-G, gbe_fork),
  dopiero potem — ten moduł — lokalne zdjęcie nakładki **z kopii** pliku wykonywalnego.
- **1.0 i 3.x — implementacja własna**: napisana na podstawie faktów o formacie zebranych w
  research/STEAM_CLOUD_STEAMSTUB_GBE.md §3 oraz publicznego
  formatu PE/COFF. Kodu Steamless (CC BY-NC-ND 4.0, niezgodna z GPL) nie czytano i nie przejęto.
- **2.1 i 2.0 (x86) — przeniesione z Playden** (GPL-3.0) decyzją użytkownika z 2026-11-01 (§2.2).
  Playden odtwarza zachowanie Steamless; przeniesienie korzysta wyłącznie z kodu Playden.
  Pochodzenie zapisane na górze `src/steamstub.c` i w `THIRD_PARTY.md`.
- Oryginalny plik nigdy nie jest modyfikowany (otwierany tylko do odczytu, `O_NOFOLLOW`).
  Wynik powstaje jako kopia, jest weryfikowany i dopiero wtedy publikowany pod docelową nazwą.
- Bez potwierdzonej licencji (`SteamStubLicence.confirmed == 1` i zgodny app id) API odmawia
  (`STEAMSTUB_LICENCE_REFUSED`) jeszcze przed utworzeniem jakiegokolwiek pliku.

## 2. Wykrywanie (`steamstub_detect`)

Kandydat: sekcja o nazwie `.bind`, a punkt wejścia (albo — tylko 3.x — pierwsze wywołanie zwrotne TLS)
leży w `.bind`. Sama obecność `.bind` bez startu w niej → `has_bind=1`, wariant `NONE`.

| Wariant | Architektura | Reguła rozpoznania | App id | Zdejmowanie |
| --- | --- | --- | --- | --- |
| 3.1 | x86, x64 | nagłówek 0xF0 B tuż przed startem nakładki, łańcuch XOR dwordów, sygnatura `0xC0DEC0DF` @+4 | @+0x38 | **tak** (start z punktu wejścia) |
| 3.0 | x86, x64 | nagłówek 0xD0 lub 0xB0 B, sygnatura `0xC0DEC0DE` @+4 | @+48 | **tak** (start z punktu wejścia) |
| 3.x z TLS | x86, x64 | jw., ale start z pierwszego wywołania TLS (slot 0 tablicy wywołań) | jw. | **tak** (fala 2, §2.1); odmowa `REASON_TLS`, gdy przekazanie sterowania jest niejednoznaczne |
| 2.1 | x86 | `0xC0DEC0DE` przed punktem wejścia + prolog `53 51 52 56 57 55 8B EC 81 EC 00 10 00 00` + `C7` | nagłówek @+44 | **tak** (§2.2; AES albo tylko punkt wejścia) |
| 2.0 | x86 | jw. + `BE <VA nagłówka>`, potem `mov reg, <liczba dwordów>` (856/884/952 B) | nagłówek @+56 (+4 dla 884/952) | **tak** (§2.2; łańcuch XOR albo tylko punkt wejścia) |
| 1.0 | x86 | w `.bind`: `60 81 EC 00 10 00 00 BE ?? ?? ?? ?? B9 6A/6B 00 00 00`; OEP z `61 B8 <VA> FF E0` | brak (0) | **tak** (tylko punkt wejścia, z weryfikacją entropii) |
| nieznany | — | start w `.bind` bez rozpoznanego wzorca | — | nie (`REASON_UNKNOWN`) |

Dekodowanie nagłówka 3.x: `out[0]=raw[0]`, `out[i]=raw[i]^raw[i-1]` (XOR z poprzednim **zapisanym** dwordem).

Pola 3.1: OEP u64 @0x20, app id @0x38, flagi @0x3C, RVA sekcji kodu u64 @0x48, rozmiar kodu u64 @0x50,
klucz AES-256 @0x58, IV (zaszyfrowany AES-ECB) @0x78, „skradziony” blok @0x88.
Pola 3.0: OEP u32 @28, app id @48, flagi @52, RVA kodu @64, **rozmiar kodu @68 (wywnioskowany** — jedyne
wolne pole między RVA @64 a kluczem @72; w raporcie badawczym nie wymieniony), klucz @72, IV @104, blok @120.
OEP w nagłówku 3.x to **RVA** (Steamless wpisuje to pole wprost do `AddressOfEntryPoint`); moduł przyjmuje RVA < SizeOfImage
wskazujące kod poza `.bind`, w przeciwnym razie odczyt VA. Gdy obie interpretacje wskazują kod (duże obrazy x86, np. baza
0x400000 i kod > 4 MiB), **wygrywa RVA** i moduł ustawia `SteamStubInfo.oep_ambiguous=1`. Rozstrzygnęła to próba na prawdziwym
pliku (2026-11-02): Car Mechanic Simulator 2015 (SteamStub 3.1 x86, pole OEP `0x4A5E23`) — odczyt VA (`0xA5E23`) wskazywał
środek funkcji Unity i gra padała od razu (`page fault … at 004A5E28`), odczyt RVA (`0x8A5E23`) to `call __security_init_cookie;
jmp __tmainCRTStartup`. Kopia odpakowana starszą regułą jest robiona na nowo: `game_launch.c` używa istniejącej kopii tylko,
gdy jej punkt wejścia jest równy dzisiejszemu wynikowi (`copy_entry_is`).

**Gry Unity — odpakowanie w miejscu (1.0.5, 2026-11-02).** Odtwarzacz Unity szuka danych w folderze `<nazwa programu>_Data`,
więc kopia `<nazwa>.ps5steam.exe` kończyła się oknem „There should be '<nazwa>.ps5steam_Data' folder next to the executable”
(Car Mechanic Simulator 2015). Gdy obok programu jest folder `<nazwa>_Data` (dowolna wielkość liter), `game_launch.c`:
oryginał → `<exe>.ps5steam-orig` (`rename`), wersja bez SteamStub zapisywana pod oryginalną nazwą (błąd → oryginał wraca),
stara kopia `<nazwa>.ps5steam.exe` usuwana; kolejny start rozpoznaje podmieniony program po istniejącym `.ps5steam-orig`
(dane SteamStub z oryginału, status „SteamStub zdjęty”). Hak `release` (przed aktualizacją i sprawdzeniem plików) przywraca
oryginał — jak `steam_api.dll.orig` warstwy Steamworks. Test: `test_game_launch`
`test_steamstub_of_a_unity_game_is_removed_in_place_and_put_back_by_release`.

Flagi: znane bity `0x02 0x04 0x10 0x20 0x40` (`STEAMSTUB_KNOWN_FLAGS = 0x76`); `0x04` = kod niezaszyfrowany.
Nieznany bit → `REASON_FLAGS` (niewspierane). Niespójny nagłówek (OEP poza sekcją kodu lub w `.bind`,
RVA kodu nie jest początkiem sekcji, rozmiar nie jest wielokrotnością 16 albo nie mieści się w danych
sekcji) → `REASON_LAYOUT`. Także `REASON_LAYOUT`, gdy po zdjęciu nakładka nadal byłaby uruchamiana:
inne wywołanie TLS (przy starcie z punktu wejścia — dowolne, przy starcie z TLS — od slotu 1) wskazuje
`.bind`, albo tablica wywołań TLS ma więcej niż `STEAMSTUB_TLS_MAX_CALLBACKS` (64) wpisów bez terminatora.
Dotyczy też wariantu 1.0.

Tablica wywołań TLS jest czytana przez moduł samodzielnie (katalog 9, `AddressOfCallBacks` jako VA,
wpisy VA zakończone zerem, maks. 64). Fragmenty niezamapowane lub bez danych w pliku kończą tablicę
(jak w `pe_parse`); prawdziwy błąd odczytu daje `-1` + `errno`.

Tekst statusu (`steamstub_describe`, po polsku): `SteamStub 3.1 (x64)`, `SteamStub 3.1 (x64), start z TLS`,
`niewspierane: SteamStub 2.1 (x86)`, `niewspierane: SteamStub 3.1 (x64), start z TLS`,
`niewspierane: SteamStub (nieznany wariant, x86)`, `brak SteamStub`.

Krótkie wyjaśnienie powodu dla UI (`steamstub_reason_text`):

| `reason` | Tekst |
| --- | --- |
| 0 `NONE` | `""` |
| 1 `VARIANT` | „nierozpoznany układ nagłówka tego wariantu” (2.1: kod SteamDRMP.dll nie pasuje do żadnego znanego wzorca) |
| 2 `TLS` | „start z TLS bez jednoznacznego oryginalnego wywołania” |
| 3 `FLAGS` | „nieznane flagi nagłówka” |
| 4 `UNKNOWN` | „nierozpoznany wariant nakładki” |
| 5 `LAYOUT` | „nagłówek niezgodny z plikiem” |

### 2.1 Start z TLS (3.x) — model i warunki (fala 2, decyzja D1)

Fakty z raportu (§3.2 pkt 1 i 4): kandydatem jest plik, którego **pierwsze wywołanie TLS** wskazuje `.bind`;
nagłówek leży **tuż przed adresem startu nakładki**, a pole OEP to miejsce, do którego nakładka oddaje
sterowanie. Wniosek (nasz, nie z cudzego kodu): przy starcie z TLS nakładka jest wywoływana jak funkcja
TLS i kończy się przekazaniem sterowania do **oryginalnego pierwszego wywołania TLS** — to ono jest
zapisane w polu OEP, a punkt wejścia programu nie był zmieniany. Zdjęcie = odszyfrowanie kodu jak przy
starcie z punktu wejścia + **przywrócenie slotu 0** tablicy wywołań (`ImageBase + OEP`, jako VA, więc
ewentualna relokacja bazowa tego slotu pozostaje poprawna). Punkt wejścia zostaje bez zmian.

Model jest **samosprawdzający się** — zdejmujemy tylko, gdy wszystkie warunki są spełnione, inaczej
odmowa:

| Warunek | Gdy niespełniony |
| --- | --- |
| punkt wejścia programu leży w sekcji kodu poza `.bind`, z danymi w pliku | `REASON_LAYOUT` |
| OEP z nagłówka leży w sekcji kodu poza `.bind` | `REASON_LAYOUT` |
| OEP ≠ punkt wejścia programu (nagłówek nie mówi wtedy, gdzie jest oryginalne wywołanie TLS) | `REASON_TLS` |
| OEP ≠ żadne z dalszych wywołań w tablicy (nakładka mogła się dopisać na początek zamiast zastąpić slot 0 — przywrócenie wywołałoby funkcję dwa razy) | `REASON_TLS` |
| żadne dalsze wywołanie (slot ≥ 1) nie wskazuje `.bind`, tablica ≤ 64 wpisy | `REASON_LAYOUT` |
| slot 0 ma dane w pliku | `REASON_LAYOUT` |

Po zapisie kopia jest ponownie czytana: slot 0 = OEP (w sekcji kodu poza `.bind`), `pe_parse` widzi to samo
pierwsze wywołanie, punkt wejścia bez zmian, **żadne** wywołanie TLS ani punkt wejścia nie wskazuje `.bind`
(inaczej `verify_failure=5`).

Ryzyko: wniosek o znaczeniu pola OEP przy starcie z TLS nie jest potwierdzony na prawdziwej grze. Jeśli okaże
się błędny, kontrole (entropia, układ, tablica TLS) wychwycą tylko część skutków — np. poprawny adres kodu,
który nie jest oryginalnym wywołaniem TLS, przejdzie weryfikację i ujawni się dopiero przy starcie gry
(oryginał jest zawsze zachowany). Dlatego próba na prawdziwym pliku (VERIFICATION §3, pkt 1b) jest warunkiem
pokazywania tej ścieżki w UI jako zalecanej.

### 2.2 Decyzja 2026-11-01: przeniesienie z Playden (2.1 i 2.0, x86)

**Decyzja użytkownika (2026-11-01)** uchyla dawną decyzję D2 („2.x tylko wykrywane, zakaz kodu Playden”).
Powód: Batman: Arkham Origins (Steam 209000) ma SteamStub 2.1 x86 i był odrzucany jako
`niewspierane: SteamStub 2.1 (x86)` (`variant` 3, `reason` 1).

**Pochodzenie:** Playden — [leolobato/playden-ps5](https://github.com/leolobato/playden-ps5), licencja GPL-3.0,
commit `41a52fcab0c5436c3777b189ad5d381a639b1b1c`, plik `src/runtime/steam_stub.cpp` (funkcje `FindHeader21`,
`SteamXor`, `DecryptDrmp`, `TailFields21`, `Inspect21`, `Inspect20`, `Apply`); generatory testowe wzorowane na
`tests/steam_stub_fixture.h` (`Build21`, `BuildOld`) i `runtime_steam_stub_test.cpp`. Playden odtwarza zachowanie
Steamless (atom0s); kodu Steamless nie czytano. Przeniesienie do C11 w stylu modułu (nasze nazwy i komentarze),
nie wklejka C++. Nasz projekt jest GPL-3.0-or-later — licencje są zgodne.

**Zakres:** tylko 2.1 i 2.0 (x86), start z punktu wejścia. 1.0 i 3.x pozostają implementacją własną
(model 3.x Playden różni się od naszego — §5).

#### 2.1 — model

1. Funkcja startowa w `.bind` (do 4 KiB od punktu wejścia) jest przechodzona po kilku instrukcjach, których
   używa nakładka (push/pop, `mov reg, imm32`, `mov dword [m], imm32`, `rep movs`, `lea`, `mov`, `add/sub/xor/cmp`
   z ModRM). Pierwsze `mov dword [m], imm32` = VA nagłówka, drugie = klucz XOR nagłówka, `mov reg, imm32`
   = rozmiar w dwordach. Inna instrukcja kończy przeszukiwanie → `REASON_LAYOUT`.
2. Nagłówek (72 B … 64 KiB) jest łańcuchem XOR dwordów od klucza z kroku 1; dalej tym samym łańcuchem
   (kontynuacja klucza) zakodowany jest **ładunek** (≤ 256 KiB). Pola nagłówka (przesunięcie −4 dla nagłówka
   0xD0 dwordów, bez `LoadLibraryW`): VA ładunku @36, rozmiar @40, **app id @44**, przesunięcia w ładunku:
   VA SteamDRMP.dll @60, rozmiar @64, klucze XTEA @68.
3. **SteamDRMP.dll** (1 KiB … 16 MiB, wielokrotność 8) jest zaszyfrowany XTEA (32 rundy, klucze = 4 dwordy
   ładunku od @68) z łańcuchem XOR poprzedniego zapisanego bloku 8 B (start `0x55555555`). Po odszyfrowaniu
   (w pamięci zarządzanej) szukamy jednego z trzech wzorców pięciu par `mov reg,[ładunek+x]; mov [y],reg`
   (wariant z `A3` — krótszy zapis). Z operandów odczytujemy przesunięcia w ładunku: flagi, OEP (VA), VA i rozmiar
   kodu, klucz AES (`lea reg,[ładunek+disp32]`) i IV (`add eax, imm32`); między nimi mogą być `push`/`mov` z adresem
   bezwzględnym (wersje jak Final Fantasy XIII) — przechodzone. Brak wzorca → `REASON_VARIANT`.
4. Flagi: znane `0x02 0x04 0x10 0x20`; inne → `REASON_FLAGS`. `0x04` = kod niezaszyfrowany (tylko punkt wejścia,
   pola kodu mogą nie istnieć).
5. Zaszyfrowany kod: AES-256-CBC pierwszych `rozmiar` bajtów sekcji kodu; IV w ładunku zaszyfrowany ECB tym samym
   kluczem, **pierwszy blok szyfrogramu leży w ładunku tuż po IV**, reszta (`rozmiar − 16`) od początku sekcji.
   Wynik (`rozmiar` bajtów) trafia od początku sekcji. W `SteamStubInfo`: `code_size = rozmiar − 16`
   (ta sama ścieżka CBC co w 3.x).

#### 2.0 — model

`mov esi, <VA nagłówka>` tuż po prologu, następne `mov reg, imm32` (B8–BF) w 64 B = liczba dwordów; nagłówek
856, 884 lub 952 B, łańcuch XOR (`out[i]=raw[i]^raw[i-1]`). Pola (przesunięcie +4 dla 884/952 — jeden import więcej):
flagi @20, OEP (VA) @40, rozmiar kodu @48, klucz kodu @52, app id @56. Flaga `0x04` = sekcja kodu (ta, która zawiera
`BaseOfCode`) zakodowana łańcuchem XOR dwordów od klucza @52 na `rozmiar` bajtach (pełne dwordy) od początku sekcji.
Bez flagi `0x04` zmienia się tylko punkt wejścia. Innych flag 2.0 Playden nie rozróżnia — nie odrzucamy ich
(entropia chroni przed złym modelem).

#### Zdjęcie 2.x i różnice wobec Playden

- Punkt wejścia := OEP; **suma kontrolna PE := 0** (jak Playden/Steamless; 3.x i 1.0 nadal przeliczają sumę).
- Zostają nasze zabezpieczenia: licencja (app id z nagłówka 2.x), **kopia** obok oryginału (Playden zmienia plik
  na miejscu i trzyma `.orig`), weryfikacja kopii (PE, OEP w sekcji kodu poza `.bind`, entropia ≤ 7,2, tablica TLS),
  publikacja przez `rename`.
- **`.bind` zostaje** w pliku (Playden usuwa ją, gdy nic jej nie używa) — jak w 3.x.
- Ostrzej niż Playden: OEP musi leżeć w sekcji kodu (`CODE`/`EXECUTE`) poza `.bind`; dla 2.1 VA kodu musi być
  **początkiem** sekcji (Playden przyjmuje dowolny adres w sekcji, a odszyfrowuje od jej początku), rozmiar ≥ 16;
  każde wywołanie TLS w `.bind` → `REASON_LAYOUT`.

| Odmowa | Kod |
| --- | --- |
| funkcja startowa bez rozpoznanego miejsca nagłówka; nagłówek < 72 B lub > 64 KiB albo bez danych w pliku | `REASON_LAYOUT` |
| ładunek > 256 KiB / poza plikiem; przesunięcia poza ładunkiem | `REASON_LAYOUT` |
| SteamDRMP.dll < 1 KiB, > 16 MiB, nie /8, poza plikiem | `REASON_LAYOUT` |
| brak wzorca w SteamDRMP.dll albo nierozpoznany „ogon” (lea/add) | `REASON_VARIANT` |
| nieznane flagi 2.1 | `REASON_FLAGS` |
| OEP poza sekcją kodu albo w `.bind`; kod 2.1 nie od początku sekcji, rozmiar 0, nie /16, większy niż sekcja | `REASON_LAYOUT` |
| 2.0: nagłówek ≠ 856/884/952 B; flaga 0x04, a rozmiar 0 lub większy niż sekcja `BaseOfCode` | `REASON_LAYOUT` |
| wywołanie TLS wskazuje `.bind` | `REASON_LAYOUT` |

Limity pamięci: bufor startu 4 KiB i nagłówek 2.0 (≤ 952 B) na stosie; nagłówek 2.1, ładunek i SteamDRMP.dll
w pamięci zarządzanej (`memory_alloc`, razem ≤ ok. 16,3 MiB, zwalniane i czyszczone po wykryciu). Brak pamięci →
`steamstub_detect` zwraca `-1`/`ENOMEM`.

**Wynik na prawdziwym pliku (2026-11-01, host):** Batman: Arkham Origins (209000) — 2.1, flagi `0x26` (kod
niezaszyfrowany), nagłówek 768 B, app id 209000, OEP RVA `0xE13463` w `.text` (bajty `E8 … E9 …` — typowy start
CRT MSVC), entropia `.text` 6,618 → 6,618 bit/B (bez szyfrowania), kopia 24 327 496 B, różnią się tylko punkt
wejścia i suma kontrolna; kopia wykrywana jako `brak SteamStub`.

## 3. Zdejmowanie (`steamstub_unwrap_file`)

Model formatu 3.x (z faktów §3.2 raportu): sekcja kodu była zaszyfrowana AES-256-CBC (bez dopełnienia);
pierwszy blok szyfrogramu (16 B, „skradziony”) leży w nagłówku, reszta na początku danych sekcji; IV jest
zapisany zaszyfrowany AES-256-ECB tym samym kluczem. Odszyfrowujemy `blok skradziony || dane sekcji` i wynik
zapisujemy od początku sekcji.

**Dwie konwencje pola „rozmiar kodu” (rozstrzygnięte 2026-11-01)** — wybór wyłącznie po wartości pola, przedziały
się nie pokrywają:

| Pole rozmiaru (R) wobec `SizeOfRawData` (S) | Znaczenie | Odszyfrowane / zapisane | Potwierdzenie |
| --- | --- | --- | --- |
| R + 16 ≤ S | bajty **po** bloku skradzionym (model własny) | blok + R bajtów sekcji → R + 16 B | PS5 2026-10-25/26: dwie gry 3.1 zdjęte (`steamstub.stage 8 5`, entropia 5,977 i 6,508), Kao the Kangaroo działa |
| R = S | **cała sekcja** (Playden `41a52fca`, `Inspect3`/`Apply`) | blok + pierwsze S − 16 B sekcji → S B | host 2026-11-01: Beyond: Two Souls 3.1 x64 (niżej) |
| S − 16 < R < S, R nie /16, R > S | — | — | odmowa `REASON_LAYOUT` |

Dla R = S `SteamStubInfo.code_size` = S − 16 (jak w 2.1), więc obie konwencje idą tą samą ścieżką CBC.
Dotyczy 3.1 i 3.0 (pole @68). Playden dla 3.0 ignoruje pole i bierze cały `SizeOfRawData` — tego nie przenosimy
(nasze pole @68 bez potwierdzenia na prawdziwej grze 3.0).

**Beyond: Two Souls (960990), host 2026-11-01:** 3.1 x64, flagi 0, R = S = 20 687 360 (`.text`, `vsize` 20 687 007),
app id 960990, OEP RVA `0x45DE84` w `.text`, pod OEP `48 83 EC 28 E8 D7 08 00 00 48 83 C4 28 E9 46 FE` (`sub rsp,28h;
call; add rsp,28h; jmp` — start CRT MSVC x64), entropia `.text` 8,000 → 6,432 bit/B, zdarzenia
`[1,5] [5,0] [6,6431] [7,0] [8,5]`, kopia 33 796 304 B; poza `.text` zmieniony tylko nagłówek PE (punkt wejścia, suma).

Kroki:
1. `pe_parse` + wykrycie; brak nakładki → `STEAMSTUB_NOT_PRESENT` (nic nie jest zapisywane).
2. Kontrola licencji (`steamstub_licence_allows`): `confirmed==1`, `appid≠0`, app id z nagłówka równy
   `appid` lub obecny w `owned[]` (np. gdy plik wykonywalny należy do innej aplikacji posiadanej przez konto).
   Dla wariantu bez app id (1.0) wystarcza potwierdzona licencja gry.
3. Wariant nieobsługiwany → `STEAMSTUB_UNSUPPORTED`.
4. Kopia strumieniowa do `<cel>.tmp` (`O_CREAT|O_EXCL|O_NOFOLLOW`, 0644; pozostałość po przerwaniu jest
   najpierw usuwana), bufor 1 MiB z `memory_budget`.
5. 3.x i 2.1 zaszyfrowane: odszyfrowanie IV (ECB), potem CBC strumieniowo: `blok skradziony || dane sekcji`
   → zapis od początku danych sekcji (`code_size+16` bajtów). 2.0 z flagą 0x04: łańcuch XOR dwordów
   (`code_size` bajtów) od klucza z nagłówka, strumieniowo.
6. Weryfikacja treści: entropia Shannona odszyfrowanego kodu (lub — bez szyfrowania — sekcji z OEP)
   ≤ **7,2 bit/B** (`STEAMSTUB_MAX_CODE_ENTROPY`) dla ≥ 4 KiB; kod x86 ma ok. 5–6,5, dane AES ≈ 8.
   Zły klucz, zły model formatu albo zaszyfrowany kod 1.0 → `STEAMSTUB_VERIFY_FAILED` (nic nie publikujemy).
7. Start z punktu wejścia: punkt wejścia := OEP. Start z TLS: slot 0 tablicy wywołań TLS := `ImageBase+OEP`
   (4 lub 8 B), punkt wejścia bez zmian. Potem przeliczenie sumy kontrolnej PE (`pe_compute_checksum`; 2.x: suma := 0), `fsync`.
8. Ponowne `pe_parse` kopii: poprawny PE, ta sama architektura, liczba sekcji i `ImageBase`; punkt wejścia
   = OEP (albo niezmieniony przy starcie z TLS), w sekcji kodu (`CODE`/`EXECUTE`), zamapowany, różny od
   `.bind`; tablica TLS kopii: żadne wywołanie nie wskazuje `.bind`, a przy starcie z TLS slot 0 = OEP
   (`SteamStubResult.tls_callback_rva`). Niespełnione → `STEAMSTUB_VERIFY_FAILED` z `verify_failure`
   1 (PE), 2 (punkt wejścia) albo 5 (TLS).
9. Kontrola tożsamości: `<cel>.tmp` musi nadal być plikiem zapisanym i sprawdzonym przez ten przebieg
   (`fstat` deskryptora = `lstat` ścieżki). Jeśli inny proces go podmienił → `-1` + `EBUSY`; nic nie jest
   publikowane, a cudzy plik `.tmp` nie jest usuwany.
10. `rename(<cel>.tmp, <cel>)` + `fsync` katalogu. Sekcja `.bind` zostaje w pliku (nie jest wykonywana;
   usuwanie zmieniałoby `SizeOfImage` i układ pliku bez korzyści).

Klucz, IV i blok skradziony są czyszczone (`volatile`) po użyciu; bufor kopii również.

Błąd odczytu pliku w trakcie wykrywania nie jest nigdy raportowany jako „brak nakładki”:
`steamstub_detect` zwraca wtedy `-1` + `errno`.

Kody powrotu: `0` zdjęto, `1` brak nakładki, `2` brak licencji, `3` niewspierane, `4` weryfikacja
nieudana, `-1` + `errno` błąd IO (`EINVAL` gdy cel = źródło, twarde dowiązanie albo `<cel>.tmp` = źródło;
`ELOOP` gdy źródło jest dowiązaniem; `EBUSY` gdy inny proces podmienił `<cel>.tmp`). Gdy błąd wystąpi po `rename` (tylko `fsync` katalogu), funkcja
zwraca `-1`, choć kopia jest już opublikowana — wywołujący traktuje to jak błąd i może ponowić.

Nazwa kopii: `steamstub_unwrapped_path("dir/Gra.exe") = "dir/Gra.ps5steam.exe"` — obok oryginału,
żeby gra znalazła swoje DLL i dane. Profil gry zapisuje ją w `GameProfile.unwrapped`.
Kopię usuwa się razem z grą i przy wylogowaniu (WP-D/WP-F — integracja).

Wątek: funkcja wykonuje IO i zajmuje poniżej 40 KiB stosu (pomiar `-fstack-usage`: ok. 28 KiB) → tylko wątek
roboczy (stos 2 MiB), nigdy UI. Wywołania są **serializowane blokadą w procesie** (`pthread_mutex`): drugie
wywołanie czeka na koniec trwającego. Powód: każdy przebieg dla danego celu używa tej samej nazwy
`<cel>.tmp` (dzięki temu pozostałość po awarii jest sprzątana przy następnym przebiegu); bez blokady drugi
przebieg usuwał plik tymczasowy pierwszego, a `rename` pierwszego publikował częściowo zapisaną,
niesprawdzoną kopię drugiego (decyzja D7). `steamstub_detect` nie bierze blokady (tylko odczyt).

## 4. Diagnostyka `steamstub.stage`

| `result` | Etap | `error` |
| --- | --- | --- |
| 1 | wykrycie zakończone | wariant (0–6) |
| 2 | brak nakładki | 0 |
| 3 | odmowa — brak licencji | 0 |
| 4 | wariant niewspierany | powód (`REASON_*`) |
| 5 | kopiowanie rozpoczęte | 0 |
| 6 | kod odszyfrowany/zmierzony | entropia × 1000 |
| 7 | weryfikacja kopii poprawna | 0 |
| 8 | kopia opublikowana | wariant |
| 9 | weryfikacja nieudana | 1 PE, 2 punkt wejścia, 3 entropia, 4 układ, 5 tablica TLS kopii |
| 10 | błąd IO | `errno` |

Żadne zdarzenie nie zawiera app id, ścieżek ani kluczy.

## 5. Znane ograniczenia

- Model 3.x ze startem z punktu wejścia sprawdzony na prawdziwych grach 3.1 w obu konwencjach rozmiaru (§3);
  start z TLS i 3.0 — nadal tylko na plikach syntetycznych. Weryfikacja entropii, OEP i tablicy TLS chroni przed
  opublikowaniem uszkodzonej kopii.
- Start z TLS: znaczenie pola OEP (oryginalne pierwsze wywołanie TLS) jest wnioskiem (§2.1); przypadki
  niejednoznaczne są odrzucane (`REASON_TLS`).
- 3.0 x64: raport podaje jeden zestaw przesunięć 3.0; zakładamy go dla obu architektur.
- OEP zapisany jako VA albo RVA: przy niejednoznaczności wybieramy RVA (od 2026-11-02; wcześniej VA) i zgłaszamy `oep_ambiguous`.
- Nakładka może też sprawdzać inne rzeczy niż szyfrowanie (np. relokacje w sekcji kodu) — nieznane.
- 2.x (§2.2): model z Playden sprawdzony na prawdziwym pliku tylko dla 2.1 **bez szyfrowania** (Origins); ścieżki
  AES 2.1 i XOR 2.0 sprawdzone wyłącznie na plikach syntetycznych zgodnych z fixture Playden.
- ~~Różnica modelu 3.x wobec Playden~~ — **rozstrzygnięte 2026-11-01** (Beyond: Two Souls, R = S): obsługiwane
  obie konwencje rozmiaru (§3, decyzja D9).
- Gdy po `rename` zawiedzie wyłącznie `fsync` katalogu, funkcja zwraca `-1`, choć kopia jest już
  opublikowana (opisane w §3).

## 6. Dziennik decyzji (fala 2, WP-E2)

| Id | Decyzja | Uzasadnienie |
| --- | --- | --- |
| D1 | Start z TLS (3.x) zdejmowany przez przywrócenie slotu 0 = pole OEP; punkt wejścia bez zmian | jedyny model zgodny z faktami „nagłówek przed startem nakładki” + „OEP = cel przekazania”; samosprawdzający się, przypadki niejednoznaczne odrzucane |
| D2 | ~~2.0/2.1 tylko wykrywane~~ — **uchylona 2026-11-01** (D8) | wtedy: brak publicznych faktów o OEP/kodzie/kluczach; zakaz Steamless/Playden |
| D3 | Wpis TLS przywracany jako VA (nie RVA) | tablica wywołań TLS zawiera VA; ta sama relokacja bazowa slotu pozostaje ważna |
| D4 | Każda pozostała ścieżka startu w `.bind` (dowolne wywołanie TLS) blokuje zdjęcie (`REASON_LAYOUT`), także w 1.0 | kopia, która nadal uruchamia nakładkę, odszyfrowałaby kod drugi raz i padła |
| D5 | Niejednoznaczny OEP (VA i RVA wskazują kod) — wybór **RVA** + flaga `oep_ambiguous`, bez odmowy (zmiana 2026-11-02; wcześniej VA) | odmowa wykluczyłaby większość dużych gier x86; rozstrzygnęła próba na prawdziwym pliku: Car Mechanic Simulator 2015 (3.1 x86) — RVA |
| D6 | `make_test_pe.py` (WP-E) bez zmian; model TLS zbudowany w `tests/test_steamstub.py` przez ponowne użycie `wrap_v3` | zasada własności plików; `wrap_v3(via_tls=True)` pozostaje testem przypadku niejednoznacznego |
| D7 | (weryfikacja fali 2) `steamstub_unwrap_file` serializowane blokadą procesu + kontrola tożsamości `<cel>.tmp` przed `rename` (`EBUSY`) | wspólna nazwa `.tmp` jest potrzebna do sprzątania po awarii; współbieżne wywołania (np. wątek pobierania po instalacji i „Graj”) publikowały cudzą, częściowo zapisaną kopię jako sukces |
| D8 | (2026-11-01, decyzja użytkownika) 2.1 i 2.0 x86 zdejmowane — logika przeniesiona z Playden (GPL-3.0, `41a52fca`), §2.2 | Batman: Arkham Origins (2.1) nie startował; zabezpieczenia modułu (licencja, kopia, weryfikacja, limity, `REASON_*`) bez zmian; suma PE zerowana jak w Playden |
| D9 | (2026-11-01) 3.x: rozmiar kodu = `SizeOfRawData` → konwencja Playden „cała sekcja”; R + 16 ≤ S → dotychczasowy model (zostaje) | Beyond: Two Souls odrzucany (`REASON_LAYOUT`); dotychczasowy model potwierdzony na PS5 (dwie gry 3.1, Kao działa); przedziały rozłączne, więc bez zgadywania; zły klucz/model wychwyci entropia |

## 7. Próby PS5 (2.x)

Aplikacja z tą zmianą jeszcze **niewgrana**. Kolejność:

1. **Batman: Arkham Origins (209000), pierwszy start:** „Graj” → etap DRM tworzy `BatmanOrigins.ps5steam.exe` obok
   oryginału (w logach `steamstub.stage`: `[1,3] [5,0] [6,6617] [7,0] [8,3]`), profil: DRM „SteamStub zdjęty”;
   gra dochodzi do menu i **pierwszej sceny** (gbe_fork jako klient Steam). Oryginalny `.exe` bez zmian (rozmiar i data).
2. **Ponowny start:** drugi „Graj” używa **opublikowanej kopii** (brak zdarzeń `steamstub.stage` 5–8, data kopii
   bez zmian — kopia jest aktualna, gdy nie jest starsza od oryginału).
3. Po „Sprawdź pliki”/aktualizacji gry kopia jest odtwarzana (hook zwalniania ją usuwa).
4. Jeżeli start padnie po zdjęciu: zapisać kod wyjścia i logi runtime; wycofanie — usunąć `BatmanOrigins.ps5steam.exe`
   (oryginał nietknięty), status gry ustawić ręcznie.
