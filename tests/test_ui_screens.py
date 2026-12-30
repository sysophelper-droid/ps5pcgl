"""UI 2.0 screens (WP-J1, docs/UI_2.md section 3): every view recorded from a
synthetic model and rasterised by the CPU backend without missing glyphs,
rejected primitives or list overflow; deterministic output; virtualised grid
(cost independent of 20 000 entries, window and cover priority); partial
redraw identical to a full redraw; grid geometry; controller flow over the
screens; Polish texts; host frame time measured next to the WP-H reference
scene (same machine load). ASan + UBSan for the functional runs, -O2 for the
timing run; the memory budget counter returns to zero."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from tests.qr_raster import decode_v25_l

ROOT = Path(__file__).resolve().parent.parent
SOURCES = ["tests/ui_screens_harness.c", "src/ui_screens.c", "src/ui_forest.c", "src/cover_image.c", "src/performance.c", "src/ui_screens_system.c", "src/ui_widgets.c", "src/ui_render.c", "src/app_shell.c",
           "src/navigation.c", "src/draw_list.c", "src/draw_cpu.c", "src/draw_vk.c", "src/font_atlas.c", "src/ui_icons.c",
           "src/memory_budget.c", "src/library_search.c", "src/library_sort.c", "src/game_details.c",
           "src/playtime_display.c", "src/i18n.c", "src/i18n_plural.c", "src/qr_code.c"]
REFERENCE = ["tests/draw_list_harness.c", "src/draw_list.c", "src/draw_cpu.c", "src/font_atlas.c", "src/ui_icons.c",
             "src/memory_budget.c", "src/i18n.c", "src/i18n_plural.c"]
ENV = {"ASAN_OPTIONS": "detect_leaks=0"}
VIEWS = ["start", "start-carousel", "library", "library-scrolled", "library-letter", "library-empty-favorites", "details",
         "details-installed", "install", "context", "main-menu", "confirm", "downloads", "start-signed-out",
         # WP-J2
         "help", "exit", "login-qr", "login-signed-in", "login-hidden", "logout", "connection", "network", "network-service",
         "settings-general", "settings", "search", "profile", "profile-loading", "keys", "cloud-conflict", "cloud-account",
         "launch-progress", "launch-failed", "launch-waiting", "launch-result",
         # integration (step 2): preparation stage + prefix bar, DRM refusal with the detail line
         "launch-prepare", "launch-drm",
         # wave 4: install size that never arrived, dead zone row with a runtime that has no such key
         "install-size-unknown", "profile-runtime",
         # console testing: graphics and DirectDraw rows of the profile editor
         "profile-graphics", "profile-d3d12",
         # console finding 2026-10-25: verification phase with progress, speed and ETA; a pausing entry
         "downloads-verify",
         # console finding 2026-10-25: session result after the return from a game (fresh start), Cloud dialog over it
         "launch-return", "launch-return-cloud",
         # runtime 0.2.0-ps5steam.3: DualSense chosen on a runtime without the capability (note under the mode row)
         "profile-dualsense",
         # "Profil gry": hub, executable and folder pickers, runtime options, text keyboard (arguments, env with an error),
         # controls on automatic; high-resolution covers on the details screen (with the hero) and the Start carousel
         "game-profile", "game-profile-pick", "game-profile-dirs", "game-profile-runtime", "game-profile-text-args",
         "game-profile-text-env", "profile-auto", "details-hd", "start-carousel-hd",
         # custom covers (Steam + SteamGridDB picker, no key, loading), the SteamGridDB key in Ustawienia and its keyboard,
         # "Synchronizacja Steam Cloud: Wyłączona" (hub row, launch step), an upload still pending (result, details)
         "cover-pick", "cover-pick-nokey", "cover-pick-loading", "settings-sgdb", "text-sgdb-key", "game-profile-cloud",
         "launch-cloud-off", "launch-result-pending", "details-cloud-pending",
         # "Emulacja Steam" on automatic for a game that verifies steam_api's signature (steamclient mode)
         "game-profile-steam",
         # "Log diagnostyczny Wine" (Opcje runtime): on a runtime with [debug] winedebug, and on one without it (note)
         "game-profile-wine-debug", "game-profile-wine-debug-unsupported",
         # item 66: aggregated library - platform tabs with logos, platform badges on grid and carousel covers, details of an Epic game
         "grid-providers", "carousel-providers", "details-epic",
         # Epic A: Konto Epic Games - Ustawienia row (signed in), QR login, authorization-code fallback, signed in, the code keyboard
         # with its error, the logout question, an Epic game of a publisher's launcher
         "settings-library", "epic-qr", "epic-code", "epic-signed-in", "text-epic-code", "confirm-epic-logout", "details-unsupported", "details-epic-eos",
         # item 15: "Konta" - the sign-in choice (nobody signed in, Epic alone) and Start with only an Epic account
         "accounts", "accounts-epic", "start-epic-only",
         # items 4 and 7: "Konto Steam" in Ustawienia (scrolling list), "Synchronizuj biblioteki przy starcie"
         "settings-games", "settings-sync",
         # item 2: tab counters while searching
         "library-query",
         # item 54 (K12): a binding row under the Xbox-pad mode (the pad alone: note)
         "profile-pad-keys",
         # 2026-10-28: "Pobierz wszystkie okładki" running, "Wyczyść cache" question; Home tile on the details and its removal
         # question; an installed game of a signed-out Steam account and its sign-in question; "Język gry" row and picker
         "settings-covers", "confirm-cache", "details-tile", "confirm-tile", "details-signed-out", "confirm-sign-in",
         "game-profile-language", "pick-language",
         # B2 (2026-10-29): account badges in the top bar - Steam online + Epic offline (library), Epic alone (Steam never used:
         # hidden), both signed out (no controller), Steam error + Epic signing in (help), Steam offline + Epic logging out (details)
         "topbar-steam-online-epic-offline", "topbar-epic-only", "topbar-signed-out", "topbar-error-connecting",
         "topbar-offline-logout",
         # items 54/56 (runtime .5): trigger/light bar/switch rows (Xbox pad, then DualSense), Pomoc with Create + Triangle,
         # "Nakładka wydajności: Rozszerzona" of an OpenGL game
         "profile-ds5", "profile-ds5-dualsense", "help-switch", "game-profile-overlay",
         # docs/LOCAL_GAMES.md: details of a local game (USB 2, Graj only, Chmura niedostępna), a library of local games only
         "details-local", "library-local-only", "library-last-row",
         # 2026-10-29: descriptions (docs/GAME_DESCRIPTIONS.md) and local games stage 2 (docs/LOCAL_GAMES.md section 11)
         "details-description", "details-description-open", "details-local-matched", "details-local-no-description", "local-manage",
         "local-meta-results", "local-delete-confirm",
         # GOG A (docs/GOG.md): Ustawienia row, LAN page login with two QR codes, typed-code fallback, signed in, the code keyboard
         # with its error, the logout question, "Konta" with GOG alone, a GOG game without a Windows version
         "settings-runtime", "gog-lan", "gog-code", "gog-signed-in", "text-gog-code", "confirm-gog-logout", "accounts-gog",
         "details-gog-no-windows",
         # docs/GAME_DATA_CLEANUP.md: "Usuń grę i dane", Ustawienia after a cleanup, the cleanup question (found / scanning)
         "confirm-uninstall-data", "settings-data", "confirm-data-clean", "confirm-data-scanning",
         # 2026-10-29, SteamGridDB for games outside Steam: an Epic game's picker (title match, "Szukaj inną nazwą…"), nothing
         # found, the keyboard of the typed name, "Okładki SteamGridDB dla GOG i Epic" in Ustawienia
         "cover-pick-epic", "cover-pick-nomatch", "text-sgdb-query", "settings-sgdb-auto",
         # 2026-10-30: the library by default ("DLC i inne" hidden), "Pokaż zakładkę DLC i inne", "Własne kanały Wine" and its keyboard
         "library-dlc-hidden", "settings-dlc-tab", "game-profile-wine-channels", "text-wine-channels",
         # 2026-10-30: the details tab "Opis" (L1/R1, docs/GAME_DESCRIPTIONS.md section 5): loading, none, failed, scrolled
         "details-description-loading", "details-description-empty", "details-description-error", "details-description-scrolled",
         # item 60: view transitions of the GPU backend (middle frame): Start -> Biblioteka, Biblioteka -> details (screens),
         # the library menu and the uninstall question (overlays)
         "transition-library", "transition-details", "transition-context", "transition-confirm",
         # runtime .6 (docs/GAME_PAD.md section 8): the key picker's mouse row, a wheel binding (help), the same on a runtime without it (note)
         "keys-mouse", "profile-mouse-wheel", "profile-mouse-unsupported",
         # 2026-10-30 (docs/STEAM_LIBRARY_SYNC.md): Konto Steam "Synchronizuj bibliotekę" - running (apps 128/560), an automatic
         # retry, failed (library from the disk), done; "Konta" while Steam and Epic sync
         "login-sync-running", "login-sync-retry", "login-sync-failed", "login-sync-done", "accounts-syncing",
         # docs/I18N.md (stage E0): "Język aplikacji / App language" - the last settings row on Systemowy, then the same on English
         "settings-app-language", "settings-app-language-en",
         # 2026-11-02: "Dźwięki interfejsu" (docs/UI_SOUNDS.md) and "Wersja aplikacji" (docs/VERSIONING.md) focused, with help
         "settings-sounds", "settings-version",
         # night 2026-11-15: "Ostatnia sesja: ..." on the details (P1) and the "Resetuj Windows…" question (P3)
         "details-last-session", "confirm-windows-reset",
         # night 2026-11-15 L3 (docs/GAME_PRESETS.md): "Moje presety" row of "Profil gry" and its menu
         "game-profile-presets", "presets-menu",
         # 2026-12-13 (docs/NIGHT_PLAN_2026-12-13.md row 2): "Aktualizacja aplikacji" / "Runtime" rows, menus and questions
         "settings-app", "settings-runtime-job", "settings-app-install", "confirm-update-install", "confirm-runtime", "confirm-update-restart",
         # 1.4.3 UX round (full console state: Steam + Epic + GOG signed in, every feature, runtime .37, test channel): Konta with
         # "Serwery pobierania" under each account, Start with the Pomoc tile, every help topic's page (help-trouble scrolled),
         # "Domyślne ustawienia gier" with changed values, the game profile's cloud row on Domyślnie (global off)
         "accounts-full", "start-help", "help-controls", "help-accounts", "help-install", "help-local", "help-offline", "help-profiles",
         "help-perf", "help-runtime", "help-move", "help-cloud", "help-reset", "help-trouble", "settings-games-changed",
         "game-profile-cloud-default",
         # 1.4.3 review: "Zapisy w chmurze" paused (ui-perf.bin unreadable)
         "settings-games-paused",
         # 1.4.3 (docs/RUNTIME_FETCH.md): the runtime job in the top bar of every screen with the full console state - library with a game
         # download (short form), Start downloading the Windows template, details verifying (Play row), a settings group installing,
         # Pobieranie finishing, the check; how it ended (ready, restart, failed); the launch screen of a game waiting for it (running,
         # ready, restart, failed); the exit question while downloading and while installing
         "topbar-runtime-library", "topbar-runtime-start", "topbar-runtime-details", "topbar-runtime-settings", "topbar-runtime-downloads",
         "topbar-runtime-check", "topbar-runtime-ready", "topbar-runtime-restart", "topbar-runtime-failed", "launch-runtime-running",
         "launch-runtime-ready", "launch-runtime-restart", "launch-runtime-failed", "exit-runtime", "exit-runtime-install",
         # 1.4.3 review: install failed after its commit (top bar, launch screen), exit with only the runtime downloading, the
         # header's width budget (three accounts, a game download, the runtime, a long search, no controller)
         "topbar-runtime-recover", "launch-runtime-recover", "exit-runtime-alone", "library-runtime-search",
         # 1.4.4: "Wyjście 120 Hz" in Domyślne ustawienia gier (on, help) and a game's runtime options on Domyślne (value, note)
         "settings-games-hz", "runtime-hz-default",
         # 1.4.5: Ogólne > "Podświetlenie pada" (docs/LIGHT_BAR.md)
         "settings-lightbar",
         # 1.4.5: "Dostęp przez sieć" on (address, pairing code, QR, help) in Biblioteka i pobieranie
         "settings-library-lanweb", "launch-relaunch", "launch-relaunch-memory", "launch-relaunch-declined",
         # 1.4.5: "Denuvo: bezpośrednie wywołania" on for a game detected as Denuvo (help and the detected note; "Rdzenie CPU" below)
         "runtime-denuvo", "runtime-auto-dialog", "runtime-auto-library", "runtime-auto-settings",
         "theme-steam", "theme-epic", "theme-gog", "theme-christmas", "launch-online", "launch-online-host", "launch-online-title"]

# docs/I18N.md: the same views with the app language English (ui_screens_harness.c en_steps, named "<view>-en")
EN_VIEWS = ["start", "start-carousel", "library", "library-query", "details", "details-installed", "details-description-open", "install",
            "context", "main-menu", "confirm", "downloads", "downloads-verify", "start-signed-out", "help", "exit", "login-qr",
            "login-signed-in", "settings", "search", "profile", "keys", "cloud-conflict", "launch-progress", "launch-failed", "launch-drm",
            "launch-result-pending", "game-profile", "game-profile-language", "pick-language", "accounts", "epic-qr", "epic-code", "gog-lan",
            "gog-code", "settings-data", "confirm-data-clean", "local-manage", "cover-pick", "accounts-full", "settings-general",
            "settings-games", "help-cloud", "topbar-runtime-library", "topbar-runtime-start", "launch-runtime-running", "exit-runtime",
            "launch-runtime-recover", "library-runtime-search", "runtime-hz-default", "settings-lightbar", "settings-library-lanweb",
            "launch-relaunch", "launch-relaunch-memory", "launch-relaunch-declined", "runtime-denuvo", "runtime-auto-dialog", "runtime-auto-library", "runtime-auto-settings", "theme-steam", "launch-online", "launch-online-host", "launch-online-title"]
VIEWS = VIEWS + [f"{name}-en" for name in EN_VIEWS]
# Golden pixels: SHA-256 of every view rendered by the CPU backend (Apple clang
# build of this test). Regenerate deliberately with UPDATE_UI_GOLDENS=1 after a
# reviewed visual change (docs/UI_2_VERIFICATION.md).
GOLDENS = ROOT / "tests/fixtures/ui_screens/goldens.json"


def build(directory, name, sources, sanitize, extra=()):
    program = Path(directory) / name
    flags = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"] if sanitize else ["-O2"]
    subprocess.run(["/usr/bin/clang", "-std=c11", *flags, "-Wall", "-Wextra", "-Werror", *extra, "-I", str(ROOT / "src"),
                    *[str(ROOT / s) for s in sources], "-o", str(program)], check=True)
    return program


class UiScreensTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.program = build(cls.tmp.name, "ui-screens", SOURCES, True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_harness(self, *args, program=None, timeout=600):
        result = subprocess.run([str(program or self.program), *map(str, args)], capture_output=True, text=True,
                                env=ENV, timeout=timeout)
        self.assertEqual(result.returncode, 0, result.stderr)
        managed = json.loads(result.stderr.strip().splitlines()[-1])
        self.assertEqual(managed["managed_end"], 0)
        return json.loads(result.stdout.strip().splitlines()[-1])

    def test_every_view_renders_cleanly_and_deterministically(self):
        first, second = Path(self.tmp.name) / "a", Path(self.tmp.name) / "b"
        first.mkdir(); second.mkdir()
        result = self.run_harness("views", first)
        self.assertEqual(result["failed"], 0)
        self.assertEqual([v["name"] for v in result["views"]], VIEWS)
        for view in result["views"]:
            self.assertEqual((view["missing"], view["errors"]), (0, 0), view["name"])
            self.assertLess(view["instances"], 2000, view["name"])  # far below the 8192 arena
        self.run_harness("views", second)
        for name in VIEWS:
            a, b = (first / f"{name}.ppm").read_bytes(), (second / f"{name}.ppm").read_bytes()
            self.assertEqual(hashlib.sha256(a).hexdigest(), hashlib.sha256(b).hexdigest(), name)
            self.assertEqual(len(a), len(b"P6\n1920 1080\n255\n") + 1920 * 1080 * 3)
        # Different views really differ.
        self.assertNotEqual((first / "library.ppm").read_bytes(), (first / "start.ppm").read_bytes())
        digests = {name: hashlib.sha256((first / f"{name}.ppm").read_bytes()).hexdigest() for name in VIEWS}
        self.assertEqual(len(set(digests.values())), len(VIEWS))      # every variant is a distinct picture
        if os.environ.get("UPDATE_UI_GOLDENS") == "1":
            GOLDENS.parent.mkdir(parents=True, exist_ok=True)
            GOLDENS.write_text(json.dumps(digests, indent=1, sort_keys=True) + "\n")
        expected = json.loads(GOLDENS.read_text())
        changed = [name for name in VIEWS if expected.get(name) != digests[name]]
        self.assertEqual(changed, [], "views differ from the golden pixels (UPDATE_UI_GOLDENS=1 after review)")

    def test_long_report_qr_decodes_from_first_full_hd_frame(self):
        prefix = "https://github.com/sysophelper-droid/ps5pcgl/issues/new?template=game_report.yml&profile="
        payload = prefix.ljust(1200, "A")
        pic = Path(self.tmp.name) / "report.ppm"
        result = self.run_harness("report", self.tmp.name, payload)
        self.assertEqual(result["size"], 117)
        # 780 px area centered at (1024,146), 125 modules including quiet zone at 6 px each.
        self.assertEqual(decode_v25_l(pic.read_bytes(), 1039, 161, 6), payload.encode())

    @staticmethod
    def bright(ppm, x0, y0, x1, y1, luma=120):
        """Light pixels (text, icons) in a box of a 1920x1080 P6 view."""
        data = ppm[len(b"P6\n1920 1080\n255\n"):]
        count = 0
        for y in range(y0, y1):
            row = data[(y * 1920 + x0) * 3:(y * 1920 + x1) * 3]
            count += sum(1 for i in range(0, len(row), 3) if (row[i] * 3 + row[i + 1] * 6 + row[i + 2]) // 10 > luma)
        return count

    def test_updates_and_cdn_screens_draw_unknowns_and_rates(self):
        self.assertEqual(self.run_harness("updates"), {"updates": 1, "cdn": 1})

    def test_b2_top_bar_badges_per_platform(self):
        """B2: Steam and Epic each have a badge (logo, dot, short text); a platform signed out with no games in the library is
        hidden while the other one is shown; texts have every glyph."""
        result = self.run_harness("badges")
        self.assertEqual(result["missing"], 0)
        self.assertGreaterEqual(result["badges"], 30)
        folder = Path(self.tmp.name) / "bars"
        folder.mkdir(exist_ok=True)
        self.run_harness("views", folder)
        # Epic alone: one badge at the right edge, nothing left of it (Steam hidden, no downloads); two badges otherwise.
        alone, both = (folder / "topbar-epic-only.ppm").read_bytes(), (folder / "topbar-signed-out.ppm").read_bytes()
        self.assertGreater(self.bright(alone, 1680, 98, 1800, 132), 100)
        self.assertEqual(self.bright(alone, 900, 98, 1660, 132), 0)
        self.assertGreater(self.bright(both, 1380, 98, 1580, 132), 100)

    def test_b4_way_back_from_a_game_in_help_and_launch(self):
        """B4: the help lists the in-game shortcut as its last row (icons inside the panel, nothing below it); the launch
        screen shows the hint (icons + text) while the game starts, not with the result."""
        folder = Path(self.tmp.name) / "b4"
        folder.mkdir(exist_ok=True)
        self.run_harness("views", folder)
        view = lambda name: (folder / f"{name}.ppm").read_bytes()
        help_ = view("help")
        self.assertGreater(self.bright(help_, 160, 872, 260, 916), 50)     # tenth row: Options + Create icons
        self.assertEqual(self.bright(help_, 120, 934, 1800, 956), 0)       # nothing below the panel (ends at y 930)
        for name in ("launch-waiting", "launch-progress"):
            self.assertGreater(self.bright(view(name), 600, 876, 690, 910), 50, name)    # icons
            self.assertGreater(self.bright(view(name), 700, 876, 1400, 910), 200, name)  # text
        self.assertEqual(self.bright(view("launch-result"), 600, 876, 1400, 910), 0)

    def test_item60_view_transitions(self):
        """Item 60: with UiFrameInput.transitions a view change animates (screens 180 ms, overlays 140 ms at 60 Hz),
        follows the injected clock (same pixels twice), ends in exactly the snapped picture; closing an overlay snaps;
        without the flag (the CPU build) nothing changes - the 135 earlier goldens are untouched."""
        lines = subprocess.run([str(self.program), "transitions"], capture_output=True, text=True, env=ENV, timeout=600)
        self.assertEqual(lines.returncode, 0, lines.stdout + lines.stderr)
        results = [json.loads(line) for line in lines.stdout.strip().splitlines()]
        self.assertEqual(results[-1], {"ok": 1})
        screen, overlay = results[0], results[1]
        self.assertEqual((screen["overlay"], screen["ok"], overlay["overlay"], overlay["ok"]), (0, 1, 1, 1))
        self.assertGreaterEqual(screen["frames_animating"], 10)   # ~180 ms of 60 Hz frames
        self.assertGreaterEqual(overlay["frames_animating"], 8)   # ~140 ms
        self.assertEqual(results[2], {"close_snaps": 1})

    def test_i18n_language_switch_without_restart(self):
        """docs/I18N.md: "Język aplikacji" right -> Polski -> English changes the texts from the next frame; a view switched
        at run time is pixel-identical to the same view started in that language (pl -> en -> pl). The intent
        UI_INTENT_PREF_APP_LANGUAGE changes the whole screen in the very next frame (no renderer invalidation: the damage covers
        every text; no Polish text left in English) and switching back gives the Polish pixels again."""
        result = self.run_harness("i18n-switch")
        self.assertEqual((result["switch"], result["next_frame"], result["polish_en"]), (1, 1, 0))
        self.assertGreater(result["polish_pl"], 0)

    def test_i18n_capture_finds_texts_outside_the_catalogue(self):
        """docs/I18N.md (tool of the next stages): every view drawn in the pseudo-language xx-long; texts of the catalogue
        start with '[' - the others are literals still to move (python3 scripts/i18n.py capture lists them)."""
        program = build(self.tmp.name, "ui-screens-pseudo", SOURCES, True, ["-DI18N_PSEUDO"])
        result = self.run_harness("capture", "xx-long", program=program, timeout=900)
        views = {v["name"]: v for v in result["capture"]}
        self.assertEqual(list(views), VIEWS)
        row = views["settings-app-language"]
        self.assertTrue(any(t.startswith("[Åpp ļáñĝûáĝé / Jęžýķ") for t in row["catalog"]), row["catalog"])
        self.assertFalse(any("App language" in t or "Język aplikacji" in t for t in row["literals"]))
        self.assertNotIn("Ustawienia", row["literals"])                   # title moved to the catalogue (ui_screens_system.c)
        self.assertTrue(all(t.startswith("[") for t in row["catalog"]))
        outside = {t for v in result["capture"] for t in v["literals"]}
        print(f"\ni18n capture (xx-long): {len(outside)} distinct texts outside the catalogue in {len(views)} views")

    def test_offline_install_picker_shows_the_installer_size(self):
        """Review L6: the target picker of an offline installer shows the {app} size of the scan's header pass (not the
        installer's version); without it the "size unknown" text."""
        result = self.run_harness("offline-size")
        self.assertEqual((result["version_shown"], min(result["sized"], 1), min(result["unknown"], 1)), (0, 1, 1), result)

    def test_access_diagnostics_in_all_themes(self):
        self.assertEqual(self.run_harness("data-access")["frames"], 2 * 4 * 4 * 8)

    def test_theme_change_animates_only_snow_and_restores_steam(self):
        self.assertTrue(self.run_harness("themes")["themes"])

    def test_attention_cards_and_windows_language_picker_pl_en(self):
        self.assertTrue(self.run_harness("attention")["attention"])

    def test_branch_date_description_and_confirmation_pl_en(self):
        self.assertTrue(self.run_harness("branches")["branches"])

    def test_family_badge_details_revocation_and_conditional_setting_pl_en(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertTrue(self.run_harness("family",d)["family"])
            self.assertEqual(len(list(Path(d).glob("*.ppm"))),10)

    def test_settings_full_list_draws_every_label(self):
        """1.4.3 console: with offline installers, Steam + Epic + GOG signed in, runtime .37 rows, updates and the service the
        left column of Ustawienia was empty (an items[0] test took the list for a menu). 1.4.3 UX round: in that full console
        state the list of groups, every row of every group (label and value), Konta with "Serwery pobierania" under each of the
        three accounts, every help topic (title and every paragraph, scrolled one at a time) and the Pomoc tile are drawn; a dialog
        over a group hides the group's rows."""
        result = self.run_harness("settings-labels")
        self.assertEqual(result["groups"], 5, result)
        # Ogólne 7 (including Motyw), Biblioteka i pobieranie 10 (offline installers, game updates, data cleanup), Domyślne
        # ustawienia gier 7 (1.4.4: + Wyjście 120 Hz), Runtime: state + repair, Aplikacja: version, state, check, rollback
        self.assertEqual((result["general"], result["library"], result["games"], result["runtime"], result["app"]), (7, 10, 7, 2, 4), result)
        self.assertEqual(result["accounts"], 6, result)
        self.assertGreaterEqual(result["account_values"], 3, result)
        self.assertEqual((result["missing"], result["help_missing"]), (0, 0), result)
        self.assertGreaterEqual(result["help_pages"], 50, result)
        self.assertEqual((result["help_tile"], result["menu_rows"]), (1, 0), result)
        # The other lists that grew in 1.4.3: every "Opcje runtime" row with all capabilities, Pobieranie's "Aktualizacje" row.
        self.assertGreaterEqual(result["runtime_rows"], 20, result)
        self.assertEqual(result["runtime_missing"], 0, result)
        self.assertEqual(result["updates_row"], 1, result)

    def test_configuration_files_lines_confirmation_and_keyboard_pl_en(self):
        self.assertTrue(self.run_harness("config")["config"])

    def test_game_profile_is_provider_neutral(self):
        """1.4.3 console: the game profile of Epic, GOG and local games named Steam in many places (Emulacja Steam, "Ze Steam"
        arguments, help texts, pickers, the keyboard). Full console state per provider: every visible row's label is drawn; a
        non-Steam game shows no Steam text beyond the loading screen's (top bar, title, name); Steam games keep theirs."""
        result = self.run_harness("profile-providers")
        self.assertEqual((result["steam_rows"], result["epic_rows"], result["gog_rows"], result["local_rows"]), (12, 11, 11, 10), result)
        self.assertEqual(result["missing"], 0, result)
        self.assertGreater(result["steam_texts"], 0, result)
        self.assertEqual((result["epic_leaks"], result["gog_leaks"], result["local_leaks"]), (0, 0, 0), result)

    def test_grid_is_virtualised_for_20000_entries(self):
        result = self.run_harness("virtual")
        self.assertEqual(result["ok"], 1)
        self.assertLessEqual(result["window_count"], 64)
        self.assertLessEqual(abs(result["instances_20000"] - result["instances_60"]), 200)

    def test_partial_redraw_equals_full_redraw(self):
        result = self.run_harness("damage")
        self.assertEqual(result["compared"], 40)
        self.assertGreater(result["partial"], 0)

    def test_grid_geometry(self):
        self.assertEqual(self.run_harness("geometry")["ok"], 1)

    def test_o7_visible_login_countdowns_wake_the_frame_loop(self):
        self.assertTrue(self.run_harness("login-clock")["login_clock"])

    def test_controller_flow_over_screens(self):
        self.assertTrue(self.run_harness("flow")["flow"])

    def test_j2_controller_flow_settings_profile_keys_cloud_launch(self):
        self.assertTrue(self.run_harness("flow2")["flow2"])

    def test_polish_texts_have_every_glyph(self):
        result = self.run_harness("texts")
        self.assertEqual(result["missing"], 0)
        self.assertGreater(result["texts"], 50)

    def test_wave4_language_labels_have_every_glyph(self):
        """Polish names of the game languages (settings row, steamworks_language_label)."""
        program = build(self.tmp.name, "ui-screens-lang", SOURCES + ["src/steamworks_layer.c"] + (["src/steam_input.c", "src/steam_vdf.c", "src/steam_wire.c"] if (ROOT / "src/steam_input.c").exists() else []), True, ["-DUI_SCREENS_LANGUAGE_TEXTS"])
        result = self.run_harness("texts", program=program)
        self.assertEqual(result["missing"], 0)
        self.assertGreater(result["texts"], 80)

    def test_review_hints_and_cancel_texts_match_the_buttons(self):
        """Failed queue row: square retries ("Ponów"); the cancel dialog names the queued operation (no "pobieranie"
        for an uninstall or a move); cross is not offered on speed/dead zone; a damaged profile offers a reset."""
        result = self.run_harness("hints")
        self.assertTrue(result["hints"])
        self.assertEqual(result["missing"], 0)

    def test_frame_time_20000_entries_cpu_backend(self):
        """Host timing (Apple clang -O2, one thread) of a scrolling library
        frame with 20 000 entries, recorded next to the WP-H reference scene so
        machine load can be factored out (docs/UI_2_VERIFICATION.md)."""
        fast = build(self.tmp.name, "ui-screens-o2", SOURCES, False)
        reference = build(self.tmp.name, "draw-perf", REFERENCE, False, ["-DDRAW_LIST_TEST"])
        ours = self.run_harness("perf", 20000, 120, program=fast)
        ref = json.loads(subprocess.run([str(reference), "perf", "30"], check=True, capture_output=True,
                                        text=True).stdout)
        ratio = ours["raster_mean_us"] / 1000.0 / max(ref["render_ms"], 0.001)
        print(f"\nUI 2.0 library, 20 000 entries: frame mean {ours['mean_us'] / 1000:.2f} ms, p95 "
              f"{ours['p95_us'] / 1000:.2f} ms, max {ours['max_us'] / 1000:.2f} ms, record {ours['record_mean_us']} us, "
              f"partial frames {ours['partial_frames']}/{ours['frames']}; WP-H reference frame {ref['render_ms']:.2f} ms "
              f"-> ratio {ratio:.2f}")
        self.assertEqual(ours["entries"], 20000)
        self.assertLess(ours["record_mean_us"], 3000)   # recording is never the bottleneck
        self.assertLess(ratio, 2.5)                     # same order as a full WP-H library frame


if __name__ == "__main__":
    unittest.main()
