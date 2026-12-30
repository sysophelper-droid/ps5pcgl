"""UI bridge (WP-J1, docs/UI_2.md section 5): model for the UI 2.0 screens
from fake services - favourites file codec and per-account set, library
window paging up to 20 000 entries, installed/favourite tabs, letter jump,
cover slots (LRU, limits, retry), intents and notices, game profiles for the
"Ostatnio grane" carousel, out-of-memory sweep. ASan + UBSan; the memory
budget counter must return to zero."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
SOURCES = ["tests/ui_bridge_harness.c", "src/ui_bridge.c", "src/storage_targets.c", "src/install_store.c",
           "src/library_search.c", "src/library_sort.c", "src/memory_budget.c", "src/steamworks_layer.c",
           "src/game_profile.c", "src/pe_image.c", "src/private_store.c", "src/settings_platform.c", "src/i18n.c",
           "src/i18n_plural.c"]
SOURCES += ["src/steam_input.c", "src/steam_vdf.c", "src/steam_wire.c"] if (ROOT / "src/steam_input.c").exists() else []   # PEERS 33: linked by steamworks_layer.c
# The console glue harness stubs the profile store and game_profile_* itself.
NET_SOURCES = [s for s in SOURCES[1:] if s not in ("src/game_profile.c", "src/private_store.c", "src/settings_platform.c")]
NET_SOURCES += ["src/issue_report.c", "src/game_config.c", "src/lan_fs.c"]
ENV = {"ASAN_OPTIONS": "detect_leaks=0"}


class UiBridgeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.program = Path(cls.tmp.name) / "ui-bridge"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-pthread",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-I", str(ROOT / "src"),
                        *[str(ROOT / s) for s in SOURCES], "-o", str(cls.program)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_scenario(self, name):
        result = subprocess.run([str(self.program), name], capture_output=True, text=True, env=ENV, timeout=120)
        self.assertEqual(result.returncode, 0, result.stderr)
        managed = json.loads(result.stderr.strip().splitlines()[-1])
        self.assertEqual(managed["managed_end"], 0)
        return json.loads(result.stdout.strip().splitlines()[-1])

    def test_steam_persona_name_and_playtime_after_a_session_refresh_window_and_open_details(self):
        """B1 + B3: steam_name while the account is known; catalog_revision reloads the window and the details' playtime."""
        self.assertTrue(self.run_scenario("playtime_refresh")["playtime_refresh"])

    def test_steam_account_sync_step_counts_result_failure_and_retry(self):
        """docs/STEAM_LIBRARY_SYNC.md: Konto Steam's sync status in the model."""
        self.assertTrue(self.run_scenario("steam_sync")["steam_sync"])

    def test_favorites_codec_rejects_corrupt_and_newer_files(self):
        self.assertTrue(self.run_scenario("codec")["codec"])

    def test_favorites_per_account_saved_reloaded_and_never_overwrite_unreadable(self):
        self.assertTrue(self.run_scenario("favorites")["favorites"])

    def test_window_paging_tabs_and_letter_jump_on_20000_entries(self):
        result = self.run_scenario("window")
        self.assertTrue(result["window"])
        # The window is fetched only when it moves (not every frame).
        self.assertLess(result["fetches"], 60)

    def test_o14_one_call_filter_and_providers_selection_matches_the_two_call_path(self):
        """O14: catalog_select (one recompute when the tab moves filter and mask together) gives the same model."""
        result = self.run_scenario("select_view")
        self.assertTrue(result["select_view"])
        self.assertGreaterEqual(result["select_calls"], result["steps"])

    def test_family_marker_filter_reload_and_installed_game_after_loss(self):
        self.assertTrue(self.run_scenario("family")["family"])

    def test_attention_tab_uses_confirmed_install_profile_and_queue_state(self):
        self.assertTrue(self.run_scenario("attention")["attention"])

    def test_installed_tab_recent_carousel_profiles_and_download_overlay(self):
        self.assertTrue(self.run_scenario("installed")["installed"])

    def test_intents_check_target_space_and_map_errors_to_notices(self):
        self.assertTrue(self.run_scenario("intents")["intents"])

    def test_cover_slots_priority_limit_retry_and_owner_change(self):
        self.assertTrue(self.run_scenario("covers")["covers"])

    def test_large_covers_priority_bounds_retry_timeout_and_owner_change(self):
        """High-resolution covers: thumbnails first, handed-over buffers checked, LRU within UI_LARGE_SLOTS/UI_LARGE_BYTES,
        retry after UI_COVER_RETRY_MS, give-up after UI_LARGE_TIMEOUT_MS, logout clears; managed memory back to 0."""
        self.assertTrue(self.run_scenario("large")["large"])

    def test_console_glue_download_manager_and_catalog_window_api(self):
        """ui_bridge_net.c linked against stubbed NetworkClient (network_catalog_* only, no page cursor)/DownloadManager/stores."""
        program = Path(self.tmp.name) / "ui-bridge-net"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-pthread",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-I", str(ROOT / "src"),
                        "-I", str(ROOT / ".toolchain/mbedtls-3.6.7/include"), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        "-DUI_BRIDGE_NET_TEST", str(ROOT / "tests/ui_bridge_net_harness.c"), str(ROOT / "src/ui_bridge_net.c"),
                        *[str(ROOT / s) for s in NET_SOURCES], "-o", str(program)], check=True)
        config_root = Path(self.tmp.name).resolve()
        game = config_root / "steam-501"
        game.mkdir()
        (game / "settings.ini").write_bytes(b"Width=800\r\n")
        result = subprocess.run([str(program)], capture_output=True, text=True, env={**ENV, "CONFIG_TEST_DIR": str(config_root)}, timeout=120)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(json.loads(result.stdout)["bridge_net"])
        self.assertEqual((game / "settings.ini").read_bytes(), b"Width=900\r\n")

    # ---- WP-J2 (docs/UI_2.md section 5a) ----
    def test_i18n_app_language_applies_at_once_and_saves_ui_lang_txt(self):
        """docs/I18N.md: "Język aplikacji" changes the active language in the intent, the model's i18n_generation changes,
        the worker writes ui-lang.txt ("en\\n", "auto\\n"); a failed write is a notice, an unknown choice is refused."""
        self.assertTrue(self.run_scenario("app_language")["app_language"])

    def test_j2_preferences_file_codec_save_reload_and_read_only(self):
        self.assertTrue(self.run_scenario("prefs")["prefs"])

    def test_j2_profile_editor_load_edit_validate_save_and_pending_writes(self):
        self.assertTrue(self.run_scenario("profile")["profile"])

    def test_default_pad_is_chosen_per_game_on_a_dualsense_runtime(self):
        self.assertTrue(self.run_scenario("profile_dualsense")["profile_dualsense"])

    def test_profil_gry_files_launch_choices_runtime_options_and_environment(self):
        self.assertTrue(self.run_scenario("profile_game")["profile_game"])

    def test_verifier_profile_loads_and_saves_overlapping_on_the_worker(self):
        """A late load result never fails/replaces the editor; a save queued during a load keeps the edits."""
        self.assertTrue(self.run_scenario("profile_race")["profile_race"])

    def test_verifier_worker_thread_is_race_free_under_thread_sanitizer(self):
        """Every scenario that drives the "ui-io" worker, built with -fsanitize=thread: no data race report."""
        program = Path(self.tmp.name) / "ui-bridge-tsan"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-pthread",
                        "-fsanitize=thread", "-I", str(ROOT / "src"), *[str(ROOT / s) for s in SOURCES], "-o", str(program)],
                       check=True)
        for name in ["favorites", "installed", "attention", "prefs", "profile", "profile_race", "launch", "result", "pipeline", "wave4", "review_launch", "review_result", "review_reset", "profile_launch", "profile_game", "disk_covers", "cloud_policy"]:
            result = subprocess.run([str(program), name], capture_output=True, text=True, timeout=300,
                                    env={"TSAN_OPTIONS": "halt_on_error=1 exitcode=66"})
            self.assertEqual(result.returncode, 0, name + ": " + result.stderr[-4000:])
            self.assertNotIn("ThreadSanitizer", result.stderr, name)

    def test_j2_cloud_status_manual_sync_decision_and_notices(self):
        self.assertTrue(self.run_scenario("cloud")["cloud"])

    def test_j2_launch_flow_checks_cloud_start_wait_retry_cancel(self):
        self.assertTrue(self.run_scenario("launch")["launch"])

    def test_integration_launch_progress_reason_cancel_auto_launch_and_tiles(self):
        """Step 2: preparation stage/bytes and failure detail on the launch screen, cancel reaches the
        pipeline, the tile's --launch starts once after sign-in (and after the previous session's
        Cloud upload), Home tiles run on the worker with the cover on screen (manual + after install)."""
        self.assertTrue(self.run_scenario("pipeline")["pipeline"])

    def test_j2_session_result_and_cloud_upload_after_return(self):
        self.assertTrue(self.run_scenario("result")["result"])

    def test_cloud_switch_off_skips_both_syncs_and_pending_uploads_are_retried_at_start(self):
        """'Synchronizacja Steam Cloud: Wyłączona' skips the download before the launch and the upload after the
        session (the screens say why); with Cloud on, a session's upload is recorded as pending on the worker and
        uploads left from earlier runs are retried after the next start, one game at a time, once per run."""
        self.assertTrue(self.run_scenario("cloud_off_pending")["cloud_off_pending"])

    def test_cloud_default_and_game_override_for_every_provider(self):
        """1.4.3 UX round: Ustawienia's "Zapisy w chmurze" (ui-perf.bin v2) under each game's "Synchronizacja z chmurą"
        (Domyślnie / Włączona / Wyłączona): a Steam, an Epic Games and a GOG game - the download before the launch, the upload
        after the session and an earlier session's pending upload all follow the effective value; turning the default on again
        uploads the pending saves of a game on Domyślnie and writes ui-perf.bin back as version 1."""
        self.assertTrue(self.run_scenario("cloud_default")["cloud_default"])

    def test_cloud_policy_unreadable_settings_and_fresh_game_mode(self):
        """1.4.3 review: an existing ui-perf.bin that is corrupt, unreadable or newer pauses automatic cloud sync of games on
        "Domyślnie" (notice, "Wstrzymane", read again, a choice writes it anew; a frame-limit change keeps the paused value) and the
        start-up session result of such a game never reaches the durable queue 1.4.2 would replay; a missing file is the plain
        default. Deferred uploads read the game's mode as stored now: an unsaved editor change and its save go first, a saved
        "Domyślnie" stops an upload that the earlier summary ("Włączona") would have allowed."""
        self.assertTrue(self.run_scenario("cloud_policy")["cloud_policy"])

    def test_files_of_the_1_4_3_settings_stay_readable_by_1_4_2(self):
        """1.4.3 UX round, rollback to 1.4.2 ("Przywróć"): the new settings ("Zapisy w chmurze", "Klawisze po Create + trójkąt")
        live in ui-perf.bin, which 1.4.2 never opens; ui-prefs.bin keeps versions 1-7 (the prefs scenario: version 1 with both
        set) and the game's "Włączona" lives in the profile's sidecar (record still cloud_off 0). The readers 1.4.2 uses for
        ui-prefs.bin and the profile record are byte for byte the ones of v1.4.2 (git tag), so it reads every file as before."""
        import subprocess
        tag = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "-q", "--verify", "v1.4.2^{commit}"], capture_output=True, text=True)
        if tag.returncode:
            self.skipTest("tag v1.4.2 not in this clone")
        for path, name in (("src/ui_bridge.c", "int ui_prefs_decode("), ("src/game_profile.c", "int game_profile_decode(")):
            old = subprocess.run(["git", "-C", str(ROOT), "show", "v1.4.2:" + path], capture_output=True, text=True, check=True).stdout
            new = (ROOT / path).read_text()
            body = lambda src: src[src.index(name):src.index("\n}\n", src.index(name))]
            # 1.4.4: the one stricter line (refresh 0/1 on the wire, GAME_REFRESH_OFF only in memory) is the only difference
            strict = "\n  if(q.refresh>GAME_REFRESH_120)r.bad=1;}   /* 1.4.4: the wire value stays 0/1 (OFF = 2 lives in memory and in \"<stem>.y.bin\" only) */"
            # 1.4.8: the test channel's bit is still accepted, its field is gone (one release channel)
            channel = " p->update_test = d[19] >> 4 & 1u;"
            self.assertNotIn(channel, body(new))
            self.assertEqual(body(old).replace(channel, ""), body(new).replace(strict, "}"), path)
        self.assertTrue(self.run_scenario("prefs")["prefs"])

    def test_wave4_install_table_language_size_timeout_and_startup_upkeep(self):
        """Installs come from the download manager's table (no drive scan), damaged records show as broken,
        the game language preference is applied/saved (ui-prefs.bin v2 only when not automatic), an
        unanswered size query becomes "Rozmiar nieznany", and the start-up upkeep runs once after retries."""
        self.assertTrue(self.run_scenario("wave4")["wave4"])

    # ---- wave 4 review fixes ----
    def test_review_launch_cancelled_while_queued_never_runs_and_exit_cancels_a_running_one(self):
        self.assertTrue(self.run_scenario("review_launch")["review_launch"])

    def test_review_closed_result_screen_still_uploads_the_saves(self):
        self.assertTrue(self.run_scenario("review_result")["review_result"])

    def test_launch_waits_for_the_editors_profile_save(self):
        """Regression: "Grafika" changed and the game started at once; the preparation must read the
        saved profile (unsaved edits are saved first, a queued/running save is waited for, a cancelled
        waiting launch never runs, a failed save does not block the launch)."""
        self.assertTrue(self.run_scenario("profile_launch")["profile_launch"])

    def test_review_damaged_profile_is_reset_from_the_editor(self):
        self.assertTrue(self.run_scenario("review_reset")["review_reset"])

    def test_review_focus_restore_never_matches_the_previous_tab(self):
        self.assertTrue(self.run_scenario("review_find")["review_find"])

    def test_review_letter_jump_survives_a_moved_grid_window(self):
        self.assertTrue(self.run_scenario("review_jump")["review_jump"])

    def test_epic_only_and_offline_steam_library_names_details_covers_favourites_and_cloud(self):
        """Item 15: the library of Epic alone (no Steam account) is usable - names, details, favourites, covers, its
        pending Cloud upload; items 6/1: an offline start (Steam 7 with the saved owner) shows the cached names and
        details, uploads wait for the network, and 7 without an owner is not a known account."""
        self.assertTrue(self.run_scenario("providers")["providers"])

    def test_disk_covers_cache_kept_titles_sign_in_gate_tiles_and_game_language(self):
        """2026-10-28: the parallel fetchers get the covers still missing (once per list), "Pobierz wszystkie okładki"
        starts with the account and reports its end once, "Wyczyść cache" drops the decoded covers when done, installed games
        of a signed-out platform keep their kept title and cover (also with nobody signed in) and Play asks to sign in to that
        platform, the Home tile state/removal/creation (the player's flag; an opted-out automatic tile is silent), and
        "Język gry" (the game's languages, the effective language, a saved change reaches the download manager)."""
        self.assertTrue(self.run_scenario("disk_covers")["disk_covers"])

    def test_remove_with_data_and_cleanup_of_uninstalled_games_intents_states_and_notices(self):
        """docs/GAME_DATA_CLEANUP.md: UNINSTALL / LOCAL_DELETE carry UI_REMOVE_PURGE to the action op (other values refused);
        "Wyczyść dane odinstalowanych gier": scan -> READY -> clean -> DONE with one notice, busy/empty refusals."""
        self.assertTrue(self.run_scenario("data_clean")["data_clean"])

    def test_runtime_download_and_app_update_start_check_retry_notices_and_test_channel(self):
        """2026-12-13 (system_update.c behind ops.system_*): no ops, no rows; the start-up check once after the preferences,
        retried while the network is not up, an update found shows one notice, the player's checks only say failures, the runtime
        download's end shows one notice, "Kanał testowy" is saved in ui-prefs.bin v7."""
        self.assertTrue(self.run_scenario("system")["system"])

    def test_local_stage2_picker_never_spins_metadata_texts_and_local_jobs(self):
        """2026-10-29 (docs/LOCAL_GAMES.md section 11): the cover picker of an offline provider ends as failed and a local
        game's picker lists without an account (regression: endless "Wczytywanie okładek…"); the search query / new name
        reach the metadata worker; finished changes give one notice; pick/unmatch/copy/move/delete intents of local games."""
        self.assertTrue(self.run_scenario("local_stage2")["local_stage2"])

    def test_last_session_reason_and_windows_reset(self):
        """Night 2026-11-15 P1/P3 (docs/SESSION_REASON.md, docs/WINDOWS_RESET.md): the profile summary's reason of the last
        session reaches the details (codes + name only); "Resetuj Windows…" needs its op, runs on the worker one job at a time,
        and each result gives one notice (prepared / nothing to reset / failed)."""
        self.assertTrue(self.run_scenario("windows_reset")["windows_reset"])

    def test_memory_fix_question_on_the_session_result(self):
        """1.4.5 (docs/GAME_PROFILES.md "Poprawka pamięci po awarii"): the result asks about the memory fix only when the session
        report offers it and the op exists; one answer per result runs on the worker (Yes / No / a failed write shown on the
        screen); another game's or a second answer is refused; closing the screen while it saves keeps the answer."""
        self.assertTrue(self.run_scenario("memory_fix")["memory_fix"])

    def test_relaunch_starts_the_affected_game_only_after_a_saved_automatic_change(self):
        self.assertTrue(self.run_scenario("relaunch")["relaunch"])

    def test_lan_web_row_state_and_switch(self):
        """1.4.5 (docs/LAN_ACCESS.md): no ops = no feature (the switch says unavailable); the server state, address and code are
        copied every frame and cleared when it stops; on/off reach the op; a failed start shows as FAILED; bad values refused."""
        self.assertTrue(self.run_scenario("lan_web")["lan_web"])

    def test_l2_dlc_list_choices_and_steam_path_intents(self):
        """Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): no ops = no feature; the DLC list is copied every frame; DLC on/off and
        "Ścieżka Steam" reach their ops with one notice each (queued / next start / busy / offline / not installed)."""
        self.assertTrue(self.run_scenario("dlc_l2")["dlc_l2"])

    def test_l3_presets_commands_editor_copy_reload_and_notices(self):
        """Night 2026-11-15 L3 (docs/GAME_PRESETS.md): no op = no feature; one command at a time on the worker; SAVE / UPDATE /
        EXPORT_GAME take the editor's copy; APPLY saves the editor first and reloads it; names through the text call; one
        notice per result (saved, renamed, partial update, applied, exported, imported, name taken, full, no drive)."""
        self.assertTrue(self.run_scenario("presets_l3")["presets_l3"])

    # ---- PEERS O7 (docs/GPU_RENDERER.md "Pętla UI przy bezczynności") ----
    def test_o7_idle_loop_syncs_on_demand_and_every_producer_still_reaches_the_model(self):
        """The frame loop calls ui_bridge_sync only when ui_bridge_sync_due says so: an idle second (250 iterations of 4 ms) has
        about 1000 / UI_BRIDGE_IDLE_SYNC_MS syncs and no new revision; an intent, notice, view change, NetworkStatus revision,
        another window or language is due at once; download progress, the runtime progress bar, Cloud sync and account state
        (no revision of their own) reach the model within UI_BRIDGE_IDLE_SYNC_MS + one iteration; a notice still expires."""
        result = self.run_scenario("sync_gate")
        self.assertTrue(result["sync_gate"])
        self.assertLessEqual(result["idle_syncs_per_s"], 63)
        self.assertGreaterEqual(result["idle_syncs_per_s"], 50)

    def test_o7_input_admission_and_busy_frame_timing(self):
        """A forced input sync sees Epic logout and Play rechecks it. A known busy job retains its frame timing."""
        result = self.run_scenario("sync_review")
        self.assertTrue(result["sync_review"])
        self.assertEqual(result["job_frames"], result["job_frames_same_as_old_loop"])
        self.assertLessEqual(result["idle_late_max_us"], 20000)
        self.assertLessEqual(result["job_syncs_o7"], result["job_syncs_old"])
        self.assertLess(result["idle_syncs_o7"], result["idle_syncs_old"] // 3)

    def test_o7_active_services_and_leaving_updates_and_cdn_views(self):
        """Visible jobs stay due at the poll cadence, and return to idle when finished or out of view."""
        self.assertTrue(self.run_scenario("sync_services")["sync_services"])

    def test_o7_storage_deadline_and_worker_completion_wake_idle_poll(self):
        self.assertTrue(self.run_scenario("sync_worker")["sync_worker"])

    def test_o7_worker_batch_ending_in_a_job_section_releases_the_idle_gate(self):
        """Race fix: a batch leaving through a job section's continue still clears worker_running (else the idle poll stays busy)."""
        self.assertTrue(self.run_scenario("sync_worker_continue")["sync_worker_continue"])

    def test_o7_cloud_retry_and_launch_preserve_each_unpresented_manual_result(self):
        self.assertTrue(self.run_scenario("sync_cloud")["sync_cloud"])

    def test_o7_cloud_gate_opens_after_the_notice_time_without_a_presented_frame(self):
        """Review fix: a renderer that never reports a shown frame cannot wedge the Cloud gate, later notices or Cloud starts."""
        self.assertTrue(self.run_scenario("sync_cloud_unpresented")["sync_cloud_unpresented"])

    def test_o7_idle_cost_benchmark_keeps_the_revision(self):
        """Host benchmark of an idle sync on a 20 000-entry catalog (numbers in NOTES; ASan build, so no timing asserted)."""
        result = self.run_scenario("idle_cost")
        self.assertTrue(result["idle_cost"])
        self.assertEqual(result["syncs_per_idle_s_before"], 250)
        self.assertLessEqual(result["syncs_per_idle_s_after"], 63)

    def test_missing_services_and_out_of_memory_sweep(self):
        result = self.run_scenario("robust")
        self.assertTrue(result["robust"])
        self.assertGreater(result["oom_failures"], 0)
        self.assertGreater(result["oom_successes"], 0)


if __name__ == "__main__":
    unittest.main()
