from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent

class AppShellTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.program=Path(cls.tmp.name)/'app-shell'
        subprocess.run(['/usr/bin/clang','-std=c11','-g','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I',str(ROOT/'src'),str(ROOT/'src/navigation.c'),str(ROOT/'src/app_shell.c'),str(ROOT/'src/library_search.c'),str(ROOT/'src/library_sort.c'),str(ROOT/'src/game_details.c'),str(ROOT/'src/playtime_display.c'),str(ROOT/'src/i18n.c'),str(ROOT/'src/i18n_plural.c'),str(ROOT/'tests/app_shell_harness.c'),'-o',str(cls.program)],check=True)
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def check(self,scenario):
        r=subprocess.run([str(self.program),str(scenario)],capture_output=True,text=True)
        self.assertEqual(r.returncode,0,r.stderr[-2000:])
    def test_startup_reads_saved_session_once_without_QR(self):self.check(0)
    def test_library_details_home_and_return_preserve_row_filter_and_page(self):self.check(1)
    def test_unpaired_connection_account_library_back_chain(self):self.check(2)
    def test_shorter_or_missing_page_never_opens_stale_row(self):self.check(3)
    def test_first_loaded_page_focuses_first_row(self):self.check(4)
    def test_background_completion_does_not_steal_changed_focus(self):self.check(5)
    def test_session_loss_clears_detail_and_returns_to_account(self):self.check(6)
    def test_logout_dialog_preserves_QR_and_only_confirmed_choice_logs_out(self):self.check(7)
    def test_reconnected_held_button_does_not_navigate(self):self.check(8)
    def test_invalidation_closes_detail_without_automatic_retry_loop(self):self.check(9)
    def test_pending_logout_never_requests_private_data_or_QR(self):self.check(10)
    def test_leaving_during_deferred_fetch_drops_request(self):self.check(11)
    def test_busy_client_defers_library_fetch_once(self):self.check(12)
    def test_restored_account_initial_focus_is_library(self):self.check(13)
    def test_session_response_does_not_steal_account_focus(self):self.check(14)
    def test_new_QR_authentication_opens_library_once_and_back_stays_on_account(self):self.check(15)
    def test_cancel_wins_over_authentication_in_same_frame(self):self.check(16)
    def test_back_wins_over_authentication_and_late_result_does_not_reopen(self):self.check(17)
    def test_denied_cancelled_expired_invalid_failed_never_open_library(self):self.check(18)
    def test_cancel_then_new_attempt_can_open_library(self):self.check(19)
    def test_confirmed_logout_wins_over_authentication(self):self.check(20)
    def test_stay_in_logout_dialog_preserves_QR_completion(self):self.check(21)
    def test_QR_success_defers_busy_catalog_request_only_once(self):self.check(22)
    def test_rejected_start_does_not_open_previously_authenticated_session(self):self.check(23)
    def test_pause_reconnect_during_QR_uses_pause_and_cancels_auto_navigation(self):self.check(24)
    def test_entering_loading_library_joins_instead_of_restarting_between_pages(self):self.check(25)
    def test_raw_license_ids_do_not_count_as_a_ready_game_catalog(self):self.check(26)
    def test_failed_load_has_no_retry_loop_and_only_explicit_retry_starts_request(self):self.check(27)
    def test_page_boundaries_and_ready_filter_actions(self):self.check(28)
    def test_loading_disables_duplicate_refresh_pages_and_filter(self):self.check(29)
    def test_refresh_focuses_first_loaded_game(self):self.check(30)
    def test_refresh_completion_keeps_manually_changed_focus(self):self.check(31)
    def test_empty_library_has_no_phantom_rows_or_page_actions(self):self.check(32)

    def test_keyboard_edits_and_applies_UTF8_query(self):self.check(33)
    def test_keyboard_cancel_button_preserves_query_and_page(self):self.check(34)
    def test_keyboard_circle_preserves_query_and_page(self):self.check(35)
    def test_keyboard_session_loss_discards_draft(self):self.check(36)
    def test_keyboard_controller_disconnect_preserves_draft_without_held_input(self):self.check(37)
    def test_library_clear_requests_empty_query(self):self.check(38)
    def test_loading_library_cannot_start_editor(self):self.check(39)
    def test_sort_preserves_last_row_identity_on_controls_and_reconnect(self):self.check(40)
    def test_loading_failed_and_expired_session_cannot_sort(self):self.check(41)
    def test_details_copy_verified_source_sync_and_owner_invalidation(self):self.check(42)
    def test_details_keep_cover_selection_in_flight_and_on_reconnect(self):self.check(43)
    def test_details_preserve_known_zero_missing_and_wipe_on_back(self):self.check(44)
    def test_native_logout_can_start_new_QR_without_service_pairing(self):self.check(45)
    def test_native_connection_and_diagnostics_route_direct_Steam_operations(self):self.check(46)
    # UI 2.0 controller (docs/UI_2.md section 4)
    def test_ui2_start_carousel_and_tiles(self):self.check(47)
    def test_ui2_details_rows_follow_install_state(self):self.check(48)
    def test_ui2_install_dialog_and_move(self):self.check(49)
    def test_ui2_uninstall_confirmation(self):self.check(50)
    def test_ui2_downloads_queue_buttons(self):self.check(51)
    def test_ui2_session_loss_closes_game_views(self):self.check(52)
    def test_ui2_library_buttons_tabs_jump_search_sort(self):self.check(53)
    def test_ui2_start_loads_library_once_per_sign_in(self):self.check(54)
    def test_ui2_legacy_controller_unchanged(self):self.check(55)
    # WP-J2 screens (docs/UI_2.md section 4a)
    def test_settings_groups_accounts_servers_and_help_topics(self):self.check(56)
    def test_j2_profile_editor_rows_and_key_picker(self):self.check(57)
    def test_j2_cloud_dialog_once_per_decision_choices_dismiss(self):self.check(58)
    def test_j2_launch_screen_states_items_and_result(self):self.check(59)
    def test_j2_session_loss_closes_editor_and_saves(self):self.check(60)
    def test_verifier_dialogs_open_with_full_history(self):self.check(61)
    # wave 4 review fixes
    def test_review_failed_update_keeps_play_and_manage(self):self.check(62)
    def test_review_failed_queue_row_retries_with_square(self):self.check(63)
    def test_review_launch_failure_after_leaving_the_screen_is_shown(self):self.check(64)
    def test_review_damaged_profile_reset_from_the_editor(self):self.check(65)
    def test_review_game_language_row_in_settings(self):self.check(66)
    def test_review_install_dialog_keeps_unusable_drives_open(self):self.check(67)
    def test_review_library_menu_keeps_library_actions(self):self.check(68)
    def test_saved_library_is_not_synchronized_automatically(self):self.check(69)
    # "Profil gry" (executable, arguments, working directory, graphics, controls, runtime options)
    def test_profil_gry_hub_rows_graphics_ddraw_and_automatic_values(self):self.check(70)
    def test_profil_gry_executable_and_folder_pickers(self):self.check(71)
    def test_profil_gry_text_editor_arguments_and_environment_rules(self):self.check(72)
    def test_profil_gry_runtime_options_rows(self):self.check(73)
    def test_cover_picker_strip_choice_restore_close_and_cloud_switch_row(self):self.check(74)
    # Epic A: Konto Epic Games (QR, authorization-code fallback, sync, logout) and unsupported publisher-launcher games
    def test_epic_account_settings_qr_code_fallback_sync_logout_and_unsupported_install(self):self.check(75)
    # Item 15: no provider is required (Epic only, nobody, both); items 6/1: offline Steam (7 with the saved owner)
    def test_epic_only_library_details_launch_search_refresh_without_steam(self):self.check(76)
    def test_nobody_signed_in_opens_account_choice_steam_or_epic(self):self.check(77)
    def test_both_accounts_steam_signout_keeps_epic_and_offline_steam_browses_and_launches(self):self.check(78)
    # Item 7: "Synchronizuj biblioteki przy starcie" (once per start, online providers only, off by default)
    def test_sync_libraries_at_start_once_per_provider_when_online(self):self.check(79)
    # 2026-10-28: Ustawienia covers/cache, Home tile row, sign-in gate of a signed-out platform's game, "Język gry"
    def test_settings_download_all_covers_and_clear_cache_with_question(self):self.check(80)
    def test_signed_out_platform_game_asks_to_sign_in_instead_of_starting(self):self.check(81)
    def test_game_language_row_picker_steps_and_automatic(self):self.check(82)
    def test_runtime_05_control_rows_follow_the_capabilities_and_overlay_cycles(self):self.check(83)
    # 2026-10-29: local games stage 2 (docs/LOCAL_GAMES.md section 11) and game descriptions
    def test_local_game_manage_menu_move_delete_search_rename_and_description(self):self.check(84)
    def test_gog_only_account_screen_lan_and_code_login_logout_and_install_switch(self):self.check(85)
    # docs/GAME_DATA_CLEANUP.md: "Usuń grę i dane" (three buttons) and "Wyczyść dane odinstalowanych gier…"
    def test_remove_with_data_three_buttons_and_cleanup_of_uninstalled_games(self):self.check(86)
    # Runtime .6 (docs/GAME_PAD.md section 8): mouse side buttons and wheel on the key picker only with mouse_wheel
    def test_runtime_06_mouse_row_of_the_key_picker_follows_the_capability(self):self.check(87)
    # 2026-10-30 (docs/STEAM_LIBRARY_SYNC.md): Konto Steam "Synchronizuj bibliotekę" with its status
    def test_steam_account_sync_row_navigation_status_and_retry(self):self.check(88)
    # Night 2026-11-15 P3 (docs/WINDOWS_RESET.md): "Resetuj Windows…" in "Zarządzaj…" with its question
    def test_windows_reset_row_question_and_intent(self):self.check(89)
    # Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): "DLC…" menu and "Ścieżka Steam" in "Zarządzaj…" of a Steam game
    def test_l2_dlc_menu_rows_and_steam_path_switch(self):self.check(90)
    # Night 2026-11-15 L3 (docs/GAME_PRESETS.md): "Moje presety" menus of "Profil gry", names, delete question, export, import
    def test_l3_presets_menus_inside_the_editor(self):self.check(91)
    # Runtime .19 (docs/RUNTIME_INTEGRATION_19.md): "Gracze", PlayStation mode and the "Opcje runtime" rows of the capabilities
    def test_runtime_19_rows_follow_the_capabilities(self):self.check(92)
    # 2026-12-13 (docs/NIGHT_PLAN_2026-12-13.md row 2): Ustawienia "Runtime" / "Aktualizacja aplikacji", questions, runtime before a game
    def test_runtime_download_and_app_update_rows_menus_questions_and_game_start(self):self.check(93)

    def test_updates_and_provider_server_actions(self):self.check(94)
    def test_offline_installer_target_and_cancel_without_an_account(self):self.check(95)
    # 1.4.3 (docs/RUNTIME_FETCH.md): the runtime job on every screen - its line per stage and part, the Play row, the launch screen
    def test_runtime_job_line_play_row_and_launch_screen_follow_the_job(self):self.check(96)
    def test_game_and_help_reports_are_local_and_name_consent_resets(self):self.check(97)
    def test_o7_refreshes_menu_focus_before_input_and_rows_before_drawing(self):self.check(98)
