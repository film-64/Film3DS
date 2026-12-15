"""Production camera contract, separate from the historical diagnostic matrix."""
from pathlib import Path
import argparse

CONTRACT_MATRIX = {
    "film-lut-limits/v1": dict(
        entry="host_only_instrumented_grade_DNG_grid_and_LUT_catalog",
        input="verified_natural_frames_57_exposure_points_RAW_and_output_curve_saturation",
        output="local_counts_before_sampling_after_mapping_and_RGB16_no_device_hooks",
        failure="reject_incomplete_or_wrong_source",camera_calls=False,queues=False,retries=0),
    "film-ev-grid/v1": dict(
        entry="host_only_verified_RAW_fixed_grid_plus_neutral_and_distinct_LUTs",
        ticks=tuple(i for i in range(-60,61) if i%3==0 or (abs(i)<=48 and i%4==0)),
        scale="twelfths_of_EV_beyond_4_scale_fresh_linear_input_only",
        failure="reject_wrong_source_or_incomplete_batch",camera_calls=False,queues=False,retries=0),
    "film-native-pair/v2": dict(
        entry="probe_only_explicit_I_single_scene_REAR1_camera_closed_no_save",
        levels=(0,0,0,0,-1,-2,-3,-4,-5,1,2,3,4,5,0),frames=40,
        capture="native_AE_single_stopped_YUYV_then_RAW_existing_recovery_no_Roll",
        audit="CAMU_and_cam_c_factory_read_32_Y2R_pre_extra_snapshot_optional_CCM_byte_alias_checked_2332_gamma_shading_read_only",
        failure="unavailable_audit_excluded_required_frame_or_snapshot_failure_stop_restore",
        downstream=("film-ae-probe/v2","film-camera-raw-capture/v1"),queues=False,retries=0),
    "film-full-replay/v1": dict(
        entry="probe_only_Darkroom_grain_backend_hold_SELECT_press_Y_no_save",
        timing="DNG_read_decode_render_JPEG_SD_close_three_alternating_pairs_fixed_seed",
        control="selected_LUT_cold_per_pass_off_and_grain_no_camera_no_roll_write",
        failure="stop_on_IO_or_failed_render_no_backend_retry",camera_calls=False,queues=False,retries=0),
    "film-camera-ael/v1": dict(
        entry="explicit_VIEW_lock_or_final_acceptance_REAR1_native_idle_only",
        acquire="stop_preview_verify_native_then_CAMU_AE_off_confirm_1A_A102_A11D_A24F_coarse_fine_core_digital",
        hold="AWB_unchanged_zoom_preserves_meter_deferred_EV_and_DR_frozen",
        release="CAMU_AE_on_restore_window_level_verify_or_close",queues=False,retries=0),
    "film-camera-dr/v1": dict(
        entry="VIEW_explicit_DR_selection_native_unlocked",bias=(0,-2,-4),
        auto="sample_current_preview_highlights_on_selection_freeze_until_next_selection",
        output="native_level_bias_not_calibrated_EV_preserve_DNG",queues=False,retries=0),
    "film-camera-shutter-dr/v1": dict(
        entry="A_R_explicit_DR_active_fresh_preview",downstream="film-camera-raw-capture/v1",
        output="verified_DNG_then_bound_F3E_precomputed_shadow_curve_explicit_Shot_development",queues=False,retries=0),
    "film-ae-final/v1": dict(
        entry="probe_VIEW_explicit_A_final_only",cases=("DR100","DR200","DR400","lock","cycles","native_dark"),
        prompts="single_stopped_receive_live_until_A_or_B_START_save_confirmed_image_and_per_frame_transition_log",
        images="DR_pairs_lock_burst_covered_pairs_low_and_high_gain",
        meter="defer_while_locked_apply_at_release",
        output="new_debug_AE_P_snapshots_DNG_pairs_no_Roll",cycles=30,
        downstream="film-camera-ael/v1_film-camera-dr/v1_existing_RAW_single_receive",
        policy="no_retry_continue_after_verified_release_or_clean_preflight_close",queues=False,retries=0),
    "film-ae-probe/v2": dict(
        entry="probe_build_VIEW_RAW15_touch_then_explicit_A_camera_closed_no_save",
        sensor=1, chip=0x2280, fps=15, groups="ABCDF", cases=(20,6,8,7,12), hold_frames=128,
        light_cases=("B0","B5","B1","C4"), light_phases=(24,64,40), light_delta=35,
        light_policy="L_only_3_consecutive_dark_and_return_samples_require_responsive_B0_for_host_verdict",
        keep_stream=False, receive="single_DMA_stop_clear_idle_before_stats_or_next_arm",
        policy="each_case_once_record_failure_continue_after_verified_recovery_or_clean_preflight_close",
        stop="operator_cancel_or_unsafe_DMA_or_unverified_mutation_recovery_or_evidence_IO_failure",
        writes="native_CAMU_or_existing_manual_RAW_transactions_or_idle_verified_BC_only",
        masks=(0,1,3,11,15,0), limits=(0xa20b,0xa20c,0xa20d,0xa20e,0x2212,0xa207),
        bounds="observed_native_envelope_dgain_128_to_512_gate_plus_one_u8",
        recovery="reverse_dirty_readback_then_native_flags_base_mode_limits_or_abort",
        export="new_local_debug_AE_run_only", queues=False, retries=0),
    "film-lut-adapter/v1": dict(
        entry="path_loader_after_successful_CUBE_parse",
        input="optional_exact_cube_path_plus_dot_f3a_F3LUT1_or_F3LUT2_fixed_fields",
        binding="exact_parsed_file_byte_count_and_CRC32_not_cryptographic_authentication",
        precedence="matching_explicit_FILM3DS_CUBE_tags_and_bound_F3A_or_reject_conflict_then_supported_Fujifilm_header_then_legacy_profile",
        vendor_header="FUJIFILM_Corporation_FLog2C_film_simulation_gamma_and_FGamutC_to_BT709_together_before_LUT_samples_select_FLOG2C_REC709",
        missing="ENOENT_uses_CUBE_metadata_or_legacy_profile_other_errors_fail",
        encoding="same_validated_input_output_adapter_for_host_and_device",
        shoulder="explicit_preserve_or_bypass_late_RAW_pre_LUT_knee_only_when_LUT_active",
        output="v1_legacy_v2_explicit_display_none_or_scene_peak_shoulder_requires_bypass",
        mapping="linear_RGB_peak_knee_0_75_after_decode_and_strength_blend_before_post_curves_zero_strength_off",
        originals_immutable=True,writes=False,camera_calls=False,queues=False,retries=0),
    "film-color-encoding/v1": dict(
        entry="validated_LUT_profile_input_and_output_conversion",
        working="linear_BT709_D65_not_sensor_calibration",
        encodings=("SRGB","LINEAR_SRGB","REC709","FLOG2C_FGAMUT_C"),
        conversion="gamut_matrix_then_encode_inverse_decode_then_inverse_gamut",
        numeric="float_no_clamp_preserve_negative_and_superwhite_formula_extension",
        validation="unknown_and_generic_VENDOR_LOG_rejected_before_render",
        legacy="stable_FilmTransfer_values_no_recipe_layout_change_SRGB_identity_bypass",
        writes=False,camera_calls=False,queues=False,retries=0),
    "film-camera-shutter-worker/v1": dict(
        entry="one_explicit_VIEW_shutter",downstream="film-camera-shutter-raw/v1",workers=1,queues=False,retries=0,
        state="IDLE_ACQUIRING_SAVING_DONE_atomic_release_only_after_join",
        camera_owner="worker_until_join_UI_only_draws_progress_and_debug_toggle_preview_verifier_rejects_while_owned",
        register_session="one_cam_c_session_native_transaction_owns_manual_borrows_existing_no_nested_open_before_join",
        restoration="worker_proves_native_AE_and_metering_before_recovery_receive_before_save",
        failure="join_worker_report_RAW_camera_and_DNG_independently_backend_owns_cleanup_worker_keeps_valid_RAW",shutdown="join_worker_before_camera_close_or_resources_release",thread_failure="report_no_synchronous_RAW_fallback",
        diagnostics="post_join_optional_local_monotonic_shutter_to_RAW_arm_RAW_valid_camera_done_DNG_write_DNG_verify_with_machine_configuration"),
    "film-app-frozen-evidence/v1": dict(
        entry="explicit_SELECT_START_after_capture_save_on_VIEW_or_ROLL",camera_work=False,
        prerequisite="join_existing_save_close_camera_flush_log",input="selected_existing_original_JPEG_index_log_only",
        implementation="unchanged_preexisting_ram_log_ram_http_ram_transport_contract_headers",
        snapshot_bytes=4*1024*1024,max_files=4,protocol="FILMRAM1_HTTP5000_readonly_ranges",
        missing="mark_snapshot_failed_preserve_available_files",frozen=True,
        host="unchanged_retrieve_probe_ram.py",queues=False,retries="existing_registered_frozen_range_transport_only_never_recapture"),
    "film-camera-shutter-raw/v1": dict(
        entry="A_R_or_capture_touch_VIEW_initialized_REAR1_only",downstream="film-camera-raw-capture/v1",
        derivatives="none_plain_A_R_touch_never_F3E_F3Y_BIN_JPG_F3C",
        verifier="typed_UI_readiness_shared_with_fail_closed_film_camera_raw_shutter_check_then_hardware_RAW_verification",
        dispatch="attempt_shutter_before_preview_poll_only_successful_worker_handoff_blocks_same_iteration_preview",
        transient="manual_settle_or_waiting_for_first_current_epoch_frame_no_task_no_replay",original="RAW10_RGGB_only_DNG",
        unsupported="reject_closed_camera_other_sensor_unverified_native_target_or_unready_manual_no_SIM_snapshot_or_native_fallback",
        native_retention=False,preview="placeholder_until_explicit_Roll_decode",raw_decode=False,retries=0),
    "film-online-evidence-send/v1": dict(
        entry="existing_hardware_QA_stream_callback",max_send_bytes=4096,deadline_ms=8000,
        reference="run05_RAM_SEND_CHUNK",failure="return_error_preserve_host_partial_no_reconnect_or_replay"),
    "film-camera-bool-reply/v1": dict(
        entry="all_production_camera_busy_finished_AE_AWB_reads",
        commands=(3,8,0x1a,0x1c),decoder="run05_validate_command_and_two_normal_words_then_mask8_then_require_0_or_1",
        snapshot="copy_three_reply_words_before_other_IPC",request_logging="flush_before_command_buffer_construction_never_between_prepare_and_send",failure="reject_no_value_or_retry"),
    "film-raw-capture-trace-recover/v1": dict(
        entry="explicit_f3rawrecover_32_hex_prior_token_with_authenticated_new_rawqa_token",
        input="one_prior_SD_diagnostic_trace_only",max_bytes=262144,max_line=512,max_lines=2048,
        camera_calls=False,writes=False,mode="explicit_recover_only_skips_all_camera_calls",missing="report_missing_no_fallback"),
    "film-raw-capture-automation/v1": dict(
        entry="explicit_f3rawqa_32_hex_launch_token_only",cases=("native_AE",),max_cases=1,
        pipeline="production_open_15fps_mode_preview_poll_then_production_RAW_capture_no_alternate_driver",
        preview_frames=3,preview_deadline_ms=5000,capture_attempts=1,retries=0,
        failure="stop_case_close_camera_report_failure_never_publish_or_substitute_YUYV",
        evidence="unique_SD_trace_and_live_stage_milestones_then_return_full_trace_and_RAW_after_camera_close",
        recovery="optional_explicit_prior_token_trace_read_before_current_capture_no_prior_RAW_access",
        downstream="film-camera-raw-capture/v1",writes="unique_token_diagnostic_directory_only_no_ROLL_catalog_mutation"),
    "film-raw-capture-automation-deploy/v1": dict(
        entry="explicit_user_requests_on_device_capture_automation",input="frozen_verified_ARM11_UI_package",
        launch="f3rawqa_unique_token_official_3dslink_direct_IP",deployments=1,retries=0,
        output="token_and_peer_verified_bounded_trace_and_optional_exact_614400_byte_RAW",
        raw_transfer_chunk=16384,partial="host_part_file_and_progress_each_received_chunk_never_success_until_complete",
        repeat="reject_existing_package_deployment_receipt_requires_explicit_receiver_readiness"),
    "film-camera-exposure-mode/v1": dict(
        entry="camera_open_or_explicit_Native_AE_Manual_selection",modes=("native_AE","manual"),
        native="registered_idle_CAMU_compensation_and_metering",manual="existing_REAR1_sensor_handoff_and_manual_step_readback",
        transition="stop_preview_restore_previous_owner_then_select_and_verify_manual_initialization_uses_VGA_transport_then_restores_selected_zoom",
        unsupported_manual="reject_before_mutation_keep_camera_UI_selects_visible_native_AE_on_lens_open",
        logging="best_effort_not_camera_initialization_prerequisite",
        locked="Manual_reads_service_AE_false_with_mask8_decoder_before_hardware_verify_no_native_compensation",failure="close_camera_no_hidden_owner_fallback",software_AE=False,retries=0),
    "film-roll-decode/v1": dict(
        raw_binding="source_CRC_extended_with_four_black_and_white_LE32_only_for_nondefault_RAW_levels",
        entry="explicit_Roll_SELECT_single_or_marked_selection",input="verified_immutable_original",
        pipeline="RAW_unpack_same_CFA_cluster_and_zero_dropout_repair_preserve_cross_phase_detail_then_edge_aware_demosaic_linear_RGB_cache_then_direct_sample_sRGB_quantized_thumbnail",cache_version=6,
        writes="direct_write_same_named_local_F3C_float32_linear_scene_then_JPG_and_F3I_index_last",
        replacement="open_final_derived_path_for_binary_write_truncate_existing_or_create_missing",
        replacement_failure="return_first_write_error_index_last_existing_readers_reject_incomplete_or_mismatched_outputs",
        storage_diagnostics="first_failed_write_step_and_errno_in_local_log_and_status",
        camera_calls=False,workers=0,queues=False,retries=0,max_in_memory=1,
        batch="explicit_selection_snapshot_current_photo_last_one_photo_per_UI_iteration_B_cancels_remaining_stop_on_error",
        reuse="current_decoded_scene_and_recipe_transfer_ownership_to_darkroom_no_cache_reload_no_RAW_decode_on_entry",
        failure="keep_original_placeholder_until_complete_pair",
        preset="freeze_explicit_Roll_preset_at_batch_start_default_slots_only_decode_custom_slots_develop_one_image_per_step"),
    "film-roll-export-preview/v1": dict(
        entry="explicit_Roll_JPG_tab_selection_and_visible_grid",input="versioned_JPG_in_exports_only",
        decode="selected_JPEG_scaled_for_display_visible_JPEG_scaled_for_thumbnail",
        grid_columns=10,grid_visible_rows=3,grid_decode_budget=1,thumbnail_long_side=64,
        navigation="shared_Roll_grid_D_pad_touch_scroll_and_selection",
        after_darkroom_save="next_successful_JPG_catalog_load_selects_exact_saved_filename_once",
        thumbnail_reuse="shared_Roll_textures_invalidated_on_tab_or_export_catalog_change",
        writes=False,queues=False,retries=0),
    "film-roll-export-delete/v1": dict(
        entry="Roll_JPG_B_toggles_marks_Y_opens_confirmation_A_deletes_X_cancels",
        target="marked_export_filenames_or_current_if_none_verified_R_or_V_id_revision_JPG_under_exports",
        confirm_keys="same_as_RAW_delete", writes="only_confirmed_export_files_no_RAW_or_sidecars",
        failure="retain_failed_items_and_marks_report_partial_failure", retries=0, queues=False),
    "film-camera-ui-receiver-reset-deploy/v1": dict(
        entry="explicit_user_confirms_restarted_NetLoader_after_payload_failure",
        prerequisite="prior_failed_payload_transfer_and_identical_binary_and_manifest",
        writes="archive_failed_receipt_then_one_new_deployment_receipt",transport="NetLoader",
        receiver_reset_proof="actual_user_reply_in_receiver_reset_note",prior_failure="SHA256_and_archive_preserved",
        deployments=1,retries=0,unknown_outcome_launch_failure="reject",automatic_capture=False),
    "film-camera-raw-prepare/v1": dict(
        entry="first_completed_preview_after_open_or_settings_change_when_manual_ready_or_explicit_command_init",
        checks="chip_origin_native_geometry_mode_frame_lines_bypass_and_manual_configuration",
        register_session="native_read_owns_one_session_manual_borrows_retained_session",
        cache="epoch_readiness_unprepared_preparing_ready_retryable_unsupported_lost_snapshot_ready_only_after_success",
        attempts="one_per_configuration_epoch_transient_transport_can_be_explicitly_reprepared_at_next_completed_preview",
        invalidation="before_camera_open_close_frame_rate_exposure_mode_or_sensor_controls_change",
        zoom="transport_window_change_validated_by_set_window_no_sensor_control_mutation_preserves_fixed_sensor_proof",
        camera_frames=0,writes=False,queues=False,retries=0),
    "film-camera-raw-reprepare/v1": dict(
        entry="VIEW_SELECT_L_after_retryable_read_or_service_failure_on_current_epoch",
        dispatch="discard_failed_proof_then_one_read_only_prepare_on_next_completed_preview",
        camera_frames=0,writes=False,queues=False,retries=0,automatic_capture=False),
    "film-camera-raw-capture/v1": dict(
        entry="R_capture_REAR1_in_existing_app",sensor=1,context="preserve_live_preview_context",width=640,height=480,bytes=614400,
        transfer_unit=5120,dma_guard_bytes=256,
        ael="native_only_verified_CAMU_off_held_snapshot_before_and_after_RAW_AWB_restored_AE_remains_off",
        exposure_words="publish_locked_3012_3014_3056_3058_305A_305C_only_after_valid_RAW_hold",
        shot_ccm_registers=(0xa332,0xa343,0x2332),
        shot_ccm="stable_WB_only_pre_lock_and_stopped_post_RAW_equal_9_signed_BE_words_checked_first_word_no_retry_missing_preserves_RAW_and_WB",
        shot_wb_registers=(0xa34e,0xa34f,0xa350),
        shot_wb="native_AWB_only_stopped_pre_lock_and_post_RAW_idle_match_u8_nonzero_green_relative_quarter_to_four",
        shot_wb_failure="unavailable_no_stale_values_no_extra_frames_or_retry_preserve_valid_RAW",
        native_seed_frames=0,manual_gate_frames=1,raw_settle_frames=0,raw_retained_frames=1,restored_frames=1,
        native_gate_retention="none_hardware_transition_and_restore_only_never_photo_output",
        retention="first_RAW_receive_only_no_discarded_RAW_no_later_frame_substitution",
        raw_invalid="return_error_restore_camera_no_recapture_or_retry",
        preconditions="owned_ready_preparation_matches_camera_epoch_then_idle_native_A24F_A11D_or_full_manual_hold_readback_before_lock",
        register_session="one_cam_c_session_for_precheck_snapshot_RAW_writes_and_native_recovery_close_only_if_owned",
        snapshot="cached_native_controls_then_seq_fine_coarse_and_four_gains_after_lock_manual_drift_invalidates_gain_and_RAW_proof_preserves_recovered_preview",
        protection="verify_changed_RAW_controls_and_per_receive_dynamic_exposure_DMA_completion_stop_cache_guard_low2_post_hold",

        capture_timestamp="retained_receive_start_not_restore_end",
        timing="optional_local_hardware_ticks_at_first_RAW_arm_post_hold_valid_and_camera_disposition_no_added_waits",
        controls=(0x3006,0x3008,0x321c,0x3330,0x3400,0x3012,0x3056,0x3058,0x305a,0x305c),
        targets="end479_639_format131_bypass0x40_datatype30_seq_clear13_preserve_shutter_locked_coarse_and_four_sensor_gains",
        exposure="selected_native_AE_snapshot_or_verified_live_manual_values_never_fixed128",denoise=False,
        restoration="backend_single_disposition_core_journals_attempted_geometry_plus_seq_and_potential_exposure_drift_restore_auto_and_VGA_confirmation_then_zoom",
        auto_flags="idempotent_service_writes_only_for_changed_flags_preserve_manual_sequencer",
        failure="retain_only_independent_copy_after_idle_cache_guard_low2_and_post_hold_valid_even_if_restore_fails;unsafe_DMA_quarantined",
        result="explicit_raw_received_raw_valid_camera_unchanged_restored_or_lost_capture_status_restore_status_DMA_quarantine",
        API="typed_result_only_no_inference_from_owned_frame_nonempty_for_valid_RAW_worker_saves_even_if_camera_lost",
        logging="optional_null_or_failed_stream_never_blocks_acquisition_debug_details_local_only",
        fixed_sources="no_repeated_string_checks_inside_registered_core_external_sources_still_fail_closed",
        diagnostics="atomic_phase_progress_early_shutter_failure_stage_result_and_failed_register_expected_observed_separate_capture_restore_status_debug_receive_details_local_only",
        idle_polls=20,receive_timeout_ms=1500,retries=0),
    "film-grain-gpu-compose/v1": dict(
        response="sRGB_derivative_times_luma_from_encoded_value_per_code_norm",entry="explicit_GPU_darkroom_backend",input="owned_film_image_alloc_RGB_plus_CPU_density_response_and_three_multiscale_fields",
        publication="success_swaps_completed_image_ownership_no_full_RGB_copy_failure_preserves_input",
        pipeline="CPU_density_gain_bias_masks_GPU_fixed_function_multiply_add_subtract_photo_composition",
        output="final_RGB24_only_one_readback_per_completed_256_tile_no_noise_readback_or_CPU_postblend",
        arithmetic="bounded_RGBA8_affine_sRGB_density_cumulative_scalar_quantization_and_gray_toe_compensated_CPU_exact_density_backend_preserved",
        coordinates="global_output_pixel_centers_and_seed_independent_of_tile_boundaries",
        upload="C2D_top_UV_1_maps_to_memory_row_zero_for_photo_and_mask_tiles",
        mask_rows="same_registered_source_checked_once_per_valid_row_1_to_core_validate_each_pixel_neutral_padding",
        resources="main_thread_owned_reusable_texture_target_readback_workspace_release_before_C3D_Fini",
        side=256,core=254,gain_limit=1.95,orientation="asymmetric_markers_outside_output_core",
        failure="propagate_no_CPU_retry_no_partial_output",queues=False,retries=0),
    "film-pica-suite/v1": dict(
        entry="explicit_probe_Grain_backend_Y_or_host_conformance",input="selected_verified_original_RAW_no_manual_calibration_and_synthetic_stress",
        pipeline="identity_linear_scene_reference_and_optimized_CPU_vs_compiled_PICA_variants_same_tiles",
        limits="six_TEV_three_samplers_one_constant_per_stage_oversize_or_unknown_fail_closed",
        output="new_local_debug_PICA_directory_source_DNG_CSV_and_lossless_samples_only",
        compare="exposure_WB_signed_CCM_six_stage_fusion_split_VRAM_and_readback_cache_multi_texture_grain_raw_post_FLog2C_atlas_and_stacked_EV_curves_shaped_HDR",
        timing="CPU_reference_CPU_table_packing_flush_submit_transfer_sync_layout_end_to_end_memory_local_only",
        failure="record_each_failed_case_continue_independent_cases_no_backend_substitution_B_stops_at_tile",
        camera_calls=False,queues=False,retries=0),
    "film-offline-isp/v1": dict(
        entry="host_only_isp_grid",input="DNG_RGGB_offsets_RGB_gains_CCM_flag_and_cubes",
        downstream=("film-dng-read/v1","film-raw-ccm-trial/v1","film-app-raw-canvas/v1","film-lut-adapter/v1","film-raw-scene-grade/v1"),
        output="local_sampled_scene_and_RGB16",failure="reject_invalid_parameters_or_failed_render",
        camera_calls=False,queues=False,retries=0),
    "film-offline-looks/v1": dict(
        entry="explicit_host_DNG_and_cube_catalog_identity_or_CCM_trial",input="original_RAW_and_default_recipe_optional_film-raw-ccm-trial/v1",
        downstream=("film-dng-read/v1","film-app-raw-canvas/v1","film-lut-adapter/v1","film-raw-scene-grade/v1"),
        output="local_RGB16_and_pairwise_summary",failure="reject_unknown_source_or_failed_look",
        camera_calls=False,queues=False,retries=0),
    "film-offline-replay/v1": dict(
        entry="explicit_host_only_archive5_roll0138_and_pica",input="original_DNG_registers_and_vendor_cube_no_manual_profiles",
        downstream=("film-dng-read/v1","film-app-raw-canvas/v1","film-raw-scene-grade/v1","film-pica-suite/v1","film-pica-report/v1"),
        sweep="immutable_scene_EV_mid_output_color_and_return_to_baseline",
        output="local_diagnostics_only",failure="reject_unknown_unpaired_or_invalid_evidence",
        camera_calls=False,queues=False,retries=0),
    "film-grain-texture-build/v1": dict(
        input="explicit_1536_square_nine_patch_reference_and_matching_F3G1",
        output="private_F3GT_v1_atlas_and_hash_report",side=128,bands=9,retries=0,camera_calls=False),
    "film-raw-darkroom-comparison/v1": dict(
        entry="explicit_offline_comparison_plan",downstream="film-raw-darkroom-export/v1",
        max_runs=12,writes="fresh_local_artifact_directory_only",camera_calls=False,retries=0),
    "film-raw-bad-pixel/v1": dict(
        entry="RAW_decode_after_unpack_before_demosaic",input="owned_10bit_samples_original_wire_immutable",
        algorithm="frozen_same_CFA_radius2_median_trim_up_to_two_same_direction_outliers_with_strong_separation",
        neighbor_max_range=64,minimum_center_difference=128,minimum_neighbor_support=6,
        dark_background_max=192,dark_neighbor_max_range=16,dark_minimum_center_difference=64,
        zero_dropout="exact_zero_only_all_in_bounds_cardinal_neighbors_and_nonzero_same_CFA_neighbors_meet_raw_floor_bounded_small_cluster",
        zero_dropout_raw_floor=32,zero_dropout_min_support=4,zero_dropout_max_zero_neighbors=2,
        zero_dropout_replacement="smoothest_opposing_same_CFA_pair_within_neighbor_max_range_else_median_of_positive_support",
        structure="keep_opposite_same_CFA_support_or_one_immediate_neighbor_per_perpendicular_axis_each_separated_from_at_least_one_of_its_same_phase_references_in_the_candidate_direction_at_half_threshold",
        borders="exact_zero_dropout_only_where_in_bounds_support_suffices",clusters="bounded_single_frame_no_persistent_sensor_map",
        output="decoded_working_samples_only",camera_calls=False,retries=0),
    "film-raw-ccm-trial/v1": dict(
        entry="explicit_RAW_ISP_selector_or_host_looks_trial",preset_value=3,
        words=(412,-78,-78,-79,363,-29,-7,-104,367),
        profile="Batch20_arm1_before_stream_signed_row_normalized_not_calibrated",
        input="original_RAW10_default_black_white_and_unit_sensor_WB_no_chart_no_gamma",
        output="FilmRawIsp_only_applied_once_after_demosaic_before_recipe_WB_and_LUT",
        failure="unknown_source_or_invalid_mode_rejected_no_fallback",camera_calls=False,queues=False,retries=0),
    "film-raw-isp/v1": dict(
        input="immutable_uint16_10bit_Bayer",output="owned_float_RGB_sRGB_transfer_after_explicit_CCM",
        stages=("phase_black_white_normalize","explicit_bad_pixel_median","gain_aware_bayer_denoise","edge_aware_demosaic","WB","explicit_bounded_polynomial_lens_shading",
                "linear_exposure_CCM_offset","optional_edge_aware_log_luma_local_exposure","optional_shared_RGB_shoulder","sRGB_transfer"),
        noise="opt_in_RGGB_before_demosaic_shared_luma_and_color_residual_shrink_preserve_clipped_cells_zero_identity",
        noise_work="one_weight_per_unordered_cell_pair_row_major_RGB_scratch_only",
        noise_gain="equal_green_core_codes_minus_512_only_in_measured_32_to_54_otherwise_reject_requested_NR_before_scene_eviction",
        noise_slopes=(0.17456251,0.16576760,0.16301187,0.27793828),
        sensor_matrix="precombine_CCM_columns_with_sensor_WB_and_linear_exposure_spatial_shading_on_input_offset_after_dot_skip_identity_scene",
        demosaic="axis_gradient_green_with_curvature_and_neighbor_bounds_then_green_weighted_color_differences",
        demosaic_green_weight_offset=1/64,
        demosaic_preserves="measured_CFA_channel_all_four_patterns_phase_preserving_reflection_no_unit_white_clamp",
        max_pixels=1024*768,max_bad_pixels=4096,exposure_ev=(-8,8),wb_gain=(0.125,8),
        local_exposure="explicit_strength_0_to_1_bounded_0_to_4_EV_32px_edge_aware_grid_shared_RGB_gain_default_off",
        ccm_offset="explicit_linear_RGB_minus1_to1_default_zero",
        lens_shading="explicit_3x6_log2_polynomial_normalized_xy_gain_clamped_quarter_to4_default_identity",
        bad_pixels="explicit_unique_coordinates_only_no_auto_map",calibration="caller_supplied_not_certified",
        source_destination_overlap="reject",
        camera_calls=False,retries=0),
    "film-raw-darkroom-export/v1": dict(
        entry="explicit_host_CLI",input="raw_file_and_versioned_parameter_file",
        grain_inputs="explicit_F3G1_and_optional_CRC_checked_F3GT_v1",
        pipeline=("film-raw10-unpack/v1","film-raw-bad-pixel/v1","film-raw-isp/v1","film-darkroom-denoise/v1","film-raw-grade/v1","film-grain-layered/v1"),
        writes="fresh_local_directory_plain_and_optional_LUT_with_and_without_grain_PPM_JPEG_and_local_native_float_prepared_RGB",isp_runs=1,
        parameter_fields=("width","height","cfa","black","white","wb","ccm","exposure_ev","shoulder","denoise",
            "highlights","midtones","shadows","saturation","sharpness","grain_amount","grain_size","grain_coarse",
            "grain_shadow","grain_mid","grain_highlight","seed","lut_strength","bad_pixel","ccm_offset","local_strength","local_limit_ev","shading_r","shading_g","shading_b"),
        partial_failure="nonzero_status_retain_partial_outputs_no_resume",camera_calls=False,retries=0),
    "film-native-jpeg-decode/v1": dict(
        backend="synchronous_inline_libjpeg_RGB_decode_no_scheduler",
        inspect_source="film-native-media-inspect/v1", member_selection="explicit_0_or_1",
        max_pixels=1024*768, decoder_virtual_array_budget_bytes=4*1024*1024,
        allocation_bound="pixel_limit_plus_libjpeg_allocations_not_a_hard_total_heap_limit",
        jpeg_backend_requirement="verified_no_backing_store_build_jmemnobs",
        allocation_failure="FILM_NOMEM_including_JERR_NO_BACKING_STORE_no_disk_fallback",
        input="borrowed_complete_JPEG_or_MPO", output="caller_owned_RGB24_rows",
        color_spaces="grayscale_or_YCbCr_or_RGB_only", orientation="encoded_raster_no_Exif_rotation",
        writes=False, camera_calls=False, retries=0, warnings="reject",
        failure_output="dimensions_zero_destination_unspecified_never_display_except_invalid_output_alias_no_writes",
        source_destination_overlap="reject", unknown_source="reject"),
    "film-native-media-inspect/v1": dict(
        input="borrowed_complete_JPEG_or_two_image_MPF_MPO",
        output="borrowed_JPEG_member_spans_excluding_index_padding_and_dimensions", max_bytes=16*1024*1024,
        max_dimension=4096, image_count=(1,2), writes=False, camera_calls=False,
        unknown_source="reject", malformed_mpf="reject_never_fallback_to_single_JPEG",
        secondary_mpf="bounded_attribute_IFDs_only_no_second_MP_Index", max_mpf_ifds=8,
        member_layout="contiguous_MP_entry_spans_no_unindexed_gaps",
        member_padding="first_indexed_span_only_zero_bytes_after_EOI", max_member_padding=63,
        pixel_decode=False, ownership="caller_retains_input_lifetime"),
    "film-camera-native-preview/v1": dict(
        backend="existing_film_camera_open_and_preview", fps=15,
        pending_dma=1, buffers=2, register_gate=False, register_reads_per_frame=0,
        restart="r5_continuous_preview_idle_clear_start_then_arm_including_after_manual_ISP_gain_transfer_single_receives_unchanged",
        timeout="bounded_on_current_event_log_mode_manual_settle_phase_and_pending_slot_then_safe_stop_no_retry",
        input="VIEW_D_pad_exposure_or_metering_C_pad_up_down_zoom_once_per_scan",
        fallback="none_surface_preview_failure", startup_seed_capture=False),
    "film-camera-ae-window/v1": dict(
        backend="CAMU_SetAutoExposureWindow",
        input="bounded_VGA_ROI_4_to_3_even_origin",
        registration="DMA_idle_native_AE_window_then_one_absolute_exposure_command_before_preview_arm",
        controls="fixed_Global_640x480_and_centered_Center_160x120_Y_menu_or_SELECT_Y_toggle_D_pad_up_Center_down_Global_clamp",
        output="hardware_confirmed_region_overlay_and_F3YG_v2_pair",
        full_screen_available=True,move_resize_explicit=False,
        fallback="one_verified_restore_of_previous_idle_configuration_on_rejected_UI_edit_close_if_unproven",
        retries=0,queues=False,automatic_capture=False),
    "film-camera-native-exposure/v1": dict(
        backend="existing_CAMU_SetExposure", minimum=-5, maximum=5,
        software_ae=False, independent_register_gain=False,
        calibrated_ev=False, entry="Native_AE_mode_or_VIEW_exposure_compensation_or_RAW_restore",
        writes="stop_active_preview_prove_idle_enable_AE_apply_window_if_needed_then_SetExposure_requested_absolute_once_before_arm",
        firmware_base_targets=(42,48,54,61,65,95,83,98,112,137,158),
        firmware_base_register=0xa24f, firmware_sequence_register=0xa11d,
        firmware_neutral_mode=1, firmware_compensated_mode=2,
        evidence="REAR1_native_driver_10f708_writes_base_and_sequence_and_complete_dataset_all_11_levels_confirmed",
        readback="REAR1_require_exact_firmware_base_and_sequence_after_command_and_before_RAW_lock_no_effective_A206_or_integration_threshold",
        trace="local_attempt_phase_ROI_requested_previous_level_expected_actual_firmware_base_and_sequence_timing_optional_debug_idle_effective_target_integration_gain_limits",
        restore="RAW_reapply_saved_level_once_verify_firmware_base_and_sequence_via_borrowed_active_cam_c_session_no_nested_open_or_request_retry_UI_rollback_owns_separate_idle_session",
        unsupported="Native_controls_and_RAW_require_REAR1",queues=False,retries=0),
    "film-camera-diagnostic-exposure/v1": dict(
        entry="explicit_hardware_QA_software_meter_experiment",
        writes="CAMU_SetExposure_only_on_idle_diagnostic_camera",retries=0),
    "film-camera-manual-setup/v1": dict(
        sensor=1, backend="existing_cam_c_manual_handoff",
        camera_open="independent_existing_native_path", seed_frames=20,
        firmware_ae="off_before_register_handoff",setup_failure="surface_error_close_block_capture",
        seed_receive="20_verified_single_receives_arm_before_start_each_with_idle_proof_no_replacement",
        settle="complete_preview_then_read_before_rearm_idle_before_ISP_gain_write",
        owner="manual_UI_exclusive_keep_last_settled_step_on_failure",
        zoom="idle_VGA_transport_for_seed_only_restore_requested_preview_zoom_before_arm", retries=0),
    "film-camera-native-capture/v1": dict(
        backend="explicit_source_checked_diagnostic_measure_only_not_photograph", retries=0,
        development_effects=False),
    "film-camera-preview/v1": dict(
        sensor=1, chip=0x2280, fps=15, frame_lines=704,
        chip_address=0x0000, register_service="cam:c", sensor_select=1,
        native_seed_frames=20, native_seed_ae=True, native_seed_awb=True,
        native_seed_buffers=1, native_seed_pending=1, native_seed_storage="temporary_not_saved",
        native_seed_failure="stop_close_no_retry", native_context="A",
        awb_mode_mask=96, awb_mode_target=32,
        manual_handoff="force_unity_clear_normalization_before_refresh",
        ae_digital_gain="pin_observed_1_to_512_after_manual_setup_then_require_exact_hold",
        native_coarse_snapshot="uint16_restore_only_not_manual_admission",
        pending_dma=1, buffers=2, retries=0, fallback=False,
        normalization_frames=8, gain_settle_frames=8, coarse_settle_frames=2,
        profile_polls=100, refresh_polls=64, refresh_stable=2,
        refresh_writes=1, isp_handoff_writes=1, drift="stop_restore_close"),
    "film-camera-exposure/v1": dict(
        minimum=-3, maximum=3, calibrated_ev=False,
        coarse=(8, 16, 32, 64, 128, 256, 256),
        core=(528, 528, 528, 528, 528, 528, 544), isp=128,
        writes="one_idle_transition_no_retry", admission="settled_readback_only_full_verify_again_at_idle_shutter", retries=0),
    "film-camera-capture/v1": dict(
        snapshot="verified_settled_preview", retries=0,
        development_effects=False),
    "film-darkroom/v1": dict(
        controls=("RAW_calibration","RAW_shadows","RAW_midtones","RAW_highlights","RAW_shoulder","RAW_local", "aspect", "composition_percent", "size", "WB_kelvin", "WB_shift", "LUT", "exposure", "H", "M", "S",
            "grain", "saturation", "sharpness", "resampling", "halation", "chroma_denoise", "grain_size", "grain_shadow", "grain_mid", "grain_highlight", "grain_backend"),
        curve_levels=tuple(range(-5, 6)), effects="develop_only", legacy_recipes=True,
        raw_format="DNG_lossless_RAW_with_standard_digest_legacy_F3S_read_compatibility",grain_backend="explicit_CPU_or_GPU_no_silent_fallback",
        camera_calls=False, look_switch="asset_only_preserve_current_adjustments",
        input_tone="legacy_v4_before_LUT", exposure="linear_light_before_LUT",
        user_tone="after_LUT_and_legacy_tone_before_HSL_and_saturation",
        curve_model="monotone_cubic_offset_blend_in_sRGB_luma",
        curve_knots=(0, .25, .5, .75, 1),
        curve_shadow_range=.10, curve_mid_range=.06, curve_high_range=.10,
        curve_mid_spread=.5,
        curve_black_lift=.06, curve_white_pull=.10,
        curve_black_push=.025, curve_white_push=.025,
        curve_zero="exact_bypass", curve_parameter_storage="output_tone_v5",
        sharpness="after_resize_before_grain",
        white_balance="Planck_CIE1931_Bradford_to_D65_before_LUT",
        wb_kelvin=(1000, 10000), wb_shift=(-9,9), wb_shift_ev_step=1/12,
        preview="one_A_grade_canvas_one_processed_output_reused_inside_full_frame_composition_view", preview_writes=False,
        composition="original_F3S_coordinates_never_nested", percent=(1,100), percent_step=1,
        pan_modifier="B_no_back", dpad_step=1, circle_step=10, acceleration=False,
        bounds="clamp_to_original_edge", aspect_change="reset_centered_maximum",
        wb_editor="R_B_grid_edits_pending_only_X_keeps_preview_A_commits_and_builds_once_idle_next_VBlank_without_redraw", navigation="one_scrollable_list_X_pages",
        recipe_version=6),
    "film-darkroom-wb-preview/v1": dict(
        input="original_or_cached_linear_scene_on_explicit_A_not_previous_preview",
        output="explicit_A_commits_pending_WB_and_builds_cached_preview_adjustments_never_render_X_cancels_without_compute", writes=False, camera_calls=False,queues=False,retries=0),
    "film-darkroom-save/v1": dict(
        prerequisite="explicit_Darkroom_SELECT_with_ready_photo_or_registered_Roll_preset_full_quality_render",
        input="ready_RGB24_output_for_RAW_and_native", writes="new_jpeg_atomic_no_replace", recompute=False,
        jpeg_quality=100,jpeg_sampling="4:4:4",jpeg_sample_bits=8,
        upstream="SELECT_reuses_valid_full_preview_or_renders_current_recipe_once_through_film-darkroom-output-render/v1",
        compute_scope="JPEG_encoding_only_no_original_read_no_ISP_LUT_resize_sharpen_or_grain",
        geometry="current_recipe_on_explicit_SELECT_or_valid_cached_preview_of_same_geometry",
        display="full_original_composition_view_with_always_visible_original_coordinate_frame",
        geometry_edit="frame_only_no_render_invalidate_final_output_keep_full_view_and_canvas_until_A_or_SELECT",
        cancel_writes=False, cancel="any_other_key_continues_normal_action",
        camera_calls=False, retries=0),
    "film-roll-preview/v1": dict(
        input="pair_index_and_preview_JPEG_only", writes=False, camera_calls=False,
        trigger="selection_change_or_delete_or_page_entry",
        resident_view="same_photo_texture_ID_reused_across_Roll_darkroom_page_change_no_forced_JPEG_reload", grid_decode_budget=1, grid_columns=10, grid_visible_rows=3,
        grid_input="left_right_one_cell_per_key_down_up_down_row_repeat_touch_cell",
        grid_selection="all_listed_originals_selectable_including_undecoded_placeholders",
        thumbnails=True,selected_thumbnail=True,raw_preview="film-roll-jpeg-preview/v1",
        original_reads=False,ISP=False,
        after_RAW_capture="original_listed_with_placeholder_no_automatic_decode",empty="zero_original_files_no_virtual_entries"),
    "film-roll-delete/v1": dict(
        entry="Y_then_A_only", cancel="X_no_write", retries=0,
        confirm_keys="A_down_ignores_direction_and_touch_bits_rejects_other_action_button_chords",
        path="exact_one_separator_after_directory_including_sdmc_trailing_slash",
        target="snapshotted_selected_DNG_or_legacy_F3S_ID_verified_before_unlink",
        writes="selected_preview_JPG_F3I_and_F3C_then_DNG_and_legacy_duplicate_preserve_exports_missing_sidecars_OK", inflight_capture="reject",
        failure="surface_error_preserve_list", success="remove_entry_select_next_or_previous_clear_darkroom_cache"),
    "film-camera-ui-package/v1": dict(
        romfs_exclude=("calibration","rawqa"),resources="standalone_cube_and_grain", destination="new_local_directory",
        optional_grain_texture="explicit_F3GT_copied_before_manifest_hash_and_embedded_ROMFS_check",
        source_selection="current_or_verified_base_plus_explicit_darkroom_patch",
        roll_patch="verified_base_plus_explicit_roll_patch_preserve_camera_and_darkroom",
        patch_camera_policy="preserve_base_camera_sources_and_headers"),
    "film-camera-ui-deploy/v1": dict(
        transport="NetLoader", deployments=1, retries=0,
        prerequisite="verified_3dsx_from_frozen_sources_and_resources", automatic_capture=False,
        new_invocation="explicit_user_readiness_after_connect_failure_without_transfer_only",
        preserve_failed_receipt=True),
}
def header(matrix=None):
    matrix = CONTRACT_MATRIX if matrix is None else matrix
    preview = matrix["film-camera-preview/v1"]
    exposure = matrix["film-camera-exposure/v1"]
    darkroom = matrix["film-darkroom/v1"]
    native_exposure = matrix["film-camera-native-exposure/v1"]
    native_proof = CONTRACT_MATRIX["film-camera-native-exposure/v1"]
    base_targets = native_exposure.get('firmware_base_targets', native_proof['firmware_base_targets'])
    if (len(set(base_targets)) != len(base_targets)
            or len(base_targets) != native_exposure['maximum'] - native_exposure['minimum'] + 1
            or any(not 0 < value <= 255 for value in base_targets)):
        raise ValueError("Native AE firmware table must uniquely cover every signed level")
    # Old frozen packages contain neither native module. Shared constants can
    # still be generated without admitting new sources into their source list.
    native_media = matrix.get("film-native-media-inspect/v1", CONTRACT_MATRIX["film-native-media-inspect/v1"])
    native_decode = matrix.get("film-native-jpeg-decode/v1", CONTRACT_MATRIX["film-native-jpeg-decode/v1"])
    export_defaults = CONTRACT_MATRIX["film-roll-export-preview/v1"]
    export_preview = matrix.get("film-roll-export-preview/v1", export_defaults)
    raw = matrix.get("film-raw-isp/v1", CONTRACT_MATRIX["film-raw-isp/v1"])
    if raw.get("noise_slopes") != CONTRACT_MATRIX["film-raw-isp/v1"]["noise_slopes"]:
        raise ValueError("Unexpected RAW noise slopes")
    trial = matrix.get("film-raw-ccm-trial/v1", CONTRACT_MATRIX["film-raw-ccm-trial/v1"])
    words = trial["words"]
    if (trial["preset_value"] != 3 or len(words) != 9
            or any(type(n) is not int or not -32768 <= n <= 32767 for n in words)
            or any(sum(words[i:i+3]) <= 0 for i in (0,3,6))):
        raise ValueError("Invalid RAW trial matrix or preset ID")
    bad_pixel_defaults = CONTRACT_MATRIX["film-raw-bad-pixel/v1"]
    bad_pixel = matrix.get("film-raw-bad-pixel/v1", bad_pixel_defaults)
    capture_defaults = CONTRACT_MATRIX["film-camera-raw-capture/v1"]
    capture = matrix.get("film-camera-raw-capture/v1", capture_defaults)
    if capture.get("shot_ccm_registers") != (0xa332,0xa343,0x2332):
        raise ValueError("Unexpected shot CCM registers")
    if capture.get("shot_wb_registers") != (0xa34e,0xa34f,0xa350):
        raise ValueError("Unexpected shot WB registers")
    probe = matrix.get("film-ae-probe/v2")
    dr = matrix.get("film-camera-dr/v1", CONTRACT_MATRIX["film-camera-dr/v1"])
    final = matrix.get("film-ae-final/v1", CONTRACT_MATRIX["film-ae-final/v1"])
    probe_rules = ""
    compose = "film-grain-gpu-compose/v1"
    for key in ("side", "core", "gain_limit"):
        if matrix.get(compose, CONTRACT_MATRIX[compose]).get(key) != CONTRACT_MATRIX[compose][key]:
            raise ValueError("Unexpected GPU composition geometry or gain limit")
    if probe:
        pair = matrix.get("film-native-pair/v2", CONTRACT_MATRIX["film-native-pair/v2"])
        if pair["levels"]!=(0,0,0,0,-1,-2,-3,-4,-5,1,2,3,4,5,0) or pair["frames"]!=40:
            raise ValueError("Unexpected native pair sequence")
        if probe["keep_stream"] is not False:
            raise ValueError("AE probe requires stopped single receives")
        if sum(probe["light_phases"])!=probe["hold_frames"] or probe["light_cases"]!=("B0","B5","B1","C4"):
            raise ValueError("Invalid AE light comparison")
        first,cover,_=probe["light_phases"]
        ticks = matrix.get("film-ev-grid/v1", CONTRACT_MATRIX["film-ev-grid/v1"])["ticks"]
        if tuple(ticks) != tuple(CONTRACT_MATRIX["film-ev-grid/v1"]["ticks"]):
            raise ValueError("Unexpected EV grid ticks")
        probe_rules = ("static const int film_ev_ticks[] = {%s};\n" % ",".join(map(str,ticks)) +
            "static const int film_pair_levels[] = {%s};\n" % ",".join(map(str,pair["levels"])) +
            "enum { FILM_PAIR_FRAMES=%d };\n" % pair["frames"] +
            "#define FILM_AE_KEEP_STREAM false\n" +
            "enum { FILM_LOCK_CYCLES=%d, FILM_FINAL_CASES=%d };\n" % (final["cycles"],len(final["cases"])) +
            "static const int film_dr_bias[] = {%s};\n" % ",".join(map(str,dr["bias"])) +
            'static const char film_ae_light[][3] = {%s};\n' % ",".join('"'+x+'"' for x in probe["light_cases"]) +
            "enum { AE_OPEN_END=%d, AE_COVER_END=%d, AE_DELTA=%d };\n" % (first,first+cover,probe["light_delta"]) +
            "enum { FILM_AE_HOLD = %d };\n" % probe["hold_frames"] +
            'static const char film_ae_groups[] = "%s";\n' % probe["groups"] +
            "static const unsigned char film_ae_counts[] = {%s};\n" % ",".join(map(str,probe["cases"])) +
            "static const unsigned char film_ae_masks[] = {%s};\n" % ",".join(map(str,probe["masks"])) +
            "static const unsigned short film_ae_limits[] = {%s};\n" % ",".join(map(hex,probe["limits"])))
    ordered = sorted(matrix)
    names = "\n".join("        " + ", ".join(f'"{key}"' for key in ordered[i:i+3]) + ","
                      for i in range(0, len(ordered), 3))
    return f'''/* Generated by tools/camera_runtime_contract.py. Do not edit. */
#ifndef FILM_RUNTIME_CONTRACT_H
#define FILM_RUNTIME_CONTRACT_H
#include <stdbool.h>
#include <string.h>
#define FILM_RAW_SCENE_CACHE_VERSION {matrix.get('film-roll-decode/v1', CONTRACT_MATRIX['film-roll-decode/v1'])['cache_version']}u
#define FILM_RAW_BAD_PIXEL_RANGE {bad_pixel['neighbor_max_range']}u
#define FILM_RAW_BAD_PIXEL_DIFFERENCE {bad_pixel['minimum_center_difference']}u
#define FILM_RAW_BAD_PIXEL_MIN_SUPPORT {bad_pixel.get('minimum_neighbor_support', bad_pixel_defaults['minimum_neighbor_support'])}u
#define FILM_RAW_BAD_PIXEL_DARK_MAX {bad_pixel.get('dark_background_max', bad_pixel_defaults['dark_background_max'])}u
#define FILM_RAW_BAD_PIXEL_DARK_RANGE {bad_pixel.get('dark_neighbor_max_range', bad_pixel_defaults['dark_neighbor_max_range'])}u
#define FILM_RAW_BAD_PIXEL_DARK_DIFFERENCE {bad_pixel.get('dark_minimum_center_difference', bad_pixel_defaults['dark_minimum_center_difference'])}u
#define FILM_RAW_ZERO_DROPOUT_FLOOR {bad_pixel.get('zero_dropout_raw_floor', bad_pixel_defaults['zero_dropout_raw_floor'])}u
#define FILM_RAW_ZERO_DROPOUT_MIN_SUPPORT {bad_pixel.get('zero_dropout_min_support', bad_pixel_defaults['zero_dropout_min_support'])}u
#define FILM_RAW_ZERO_DROPOUT_MAX_ZERO_NEIGHBORS {bad_pixel.get('zero_dropout_max_zero_neighbors', bad_pixel_defaults['zero_dropout_max_zero_neighbors'])}u
#define FILM_GPU_COMPOSE_SIDE {matrix.get('film-grain-gpu-compose/v1', CONTRACT_MATRIX['film-grain-gpu-compose/v1'])['side']}u
#define FILM_GPU_COMPOSE_CORE {matrix.get('film-grain-gpu-compose/v1', CONTRACT_MATRIX['film-grain-gpu-compose/v1'])['core']}u
#define FILM_GPU_GAIN_LIMIT {matrix.get('film-grain-gpu-compose/v1', CONTRACT_MATRIX['film-grain-gpu-compose/v1'])['gain_limit']}f
#define FILM_CAPTURE_CCM_BASE {hex(capture['shot_ccm_registers'][0])}u
#define FILM_CAPTURE_CCM_REFERENCE {hex(capture['shot_ccm_registers'][2])}u
#define FILM_CAPTURE_WB_REGISTERS {{{','.join(hex(a) for a in capture['shot_wb_registers'])}}}
#define FILM_CAPTURE_RAW_WIDTH {capture['width']}u
#define FILM_CAPTURE_RAW_HEIGHT {capture['height']}u
#define FILM_CAPTURE_RAW_BYTES {capture['bytes']}u
#define FILM_CAPTURE_TRANSFER_UNIT {capture.get('transfer_unit', capture_defaults['transfer_unit'])}u
#define FILM_CAPTURE_DMA_GUARD {capture.get('dma_guard_bytes', capture_defaults['dma_guard_bytes'])}u
#define FILM_BATCH20_ARM1 {{{','.join(map(str,words))}}}
#define FILM_RAW_MAX_PIXELS {raw['max_pixels']}u
#define FILM_RAW_MAX_BAD_PIXELS {raw['max_bad_pixels']}u
#define FILM_RAW_NOISE_SLOPES {{{','.join(str(x)+'f' for x in raw['noise_slopes'])}}}
#define FILM_RAW_DEMOSAIC_GREEN_WEIGHT_OFFSET {raw.get('demosaic_green_weight_offset', CONTRACT_MATRIX['film-raw-isp/v1']['demosaic_green_weight_offset'])}f
#define FILM_NATIVE_MEDIA_MAX_BYTES {native_media['max_bytes']}u
#define FILM_NATIVE_MEDIA_MAX_DIMENSION {native_media['max_dimension']}u
#define FILM_NATIVE_MEDIA_MAX_MPF_IFDS {native_media['max_mpf_ifds']}u
#define FILM_NATIVE_MEDIA_MAX_PADDING {native_media['max_member_padding']}u
#define FILM_NATIVE_DECODE_MAX_PIXELS {native_decode['max_pixels']}u
#define FILM_ROLL_EXPORT_THUMB_LONG_SIDE {export_preview.get('thumbnail_long_side', export_defaults['thumbnail_long_side'])}u
#define FILM_DARKROOM_JPEG_QUALITY {matrix.get('film-darkroom-save/v1', {}).get('jpeg_quality', CONTRACT_MATRIX['film-darkroom-save/v1']['jpeg_quality'])}u
#define FILM_NATIVE_DECODE_VIRTUAL_BUDGET_BYTES {native_decode['decoder_virtual_array_budget_bytes']}L
#define FILM_CURVE_SHADOW_RANGE {darkroom['curve_shadow_range']}f
#define FILM_CURVE_MID_RANGE {darkroom['curve_mid_range']}f
#define FILM_CURVE_MID_SPREAD {darkroom['curve_mid_spread']}f
#define FILM_CURVE_HIGH_RANGE {darkroom['curve_high_range']}f
#define FILM_CURVE_BLACK_LIFT {darkroom['curve_black_lift']}f
#define FILM_CURVE_WHITE_PULL {darkroom['curve_white_pull']}f
#define FILM_CURVE_BLACK_PUSH {darkroom['curve_black_push']}f
#define FILM_CURVE_WHITE_PUSH {darkroom['curve_white_push']}f
enum {{ FILM_HW_MIN = {exposure['minimum']}, FILM_HW_MAX = {exposure['maximum']},
       FILM_NATIVE_EXPOSURE_MIN = {native_exposure['minimum']}, FILM_NATIVE_EXPOSURE_MAX = {native_exposure['maximum']},
       FILM_NATIVE_AE_BASE_REGISTER = {native_proof['firmware_base_register']:#x},
       FILM_NATIVE_AE_SEQUENCE_REGISTER = {native_proof['firmware_sequence_register']:#x},
       FILM_NATIVE_AE_NEUTRAL_MODE = {native_proof['firmware_neutral_mode']},
       FILM_NATIVE_AE_COMPENSATED_MODE = {native_proof['firmware_compensated_mode']},
       FILM_HW_CHIP = {preview['chip']}, FILM_HW_LINES = {preview['frame_lines']},
       FILM_HW_CHIP_ADDRESS = {preview['chip_address']},
       FILM_HW_SENSOR_SELECT = {preview['sensor_select']},
       FILM_HW_SEED_FRAMES = {preview['native_seed_frames']},
       FILM_HW_AWB_MASK = {preview['awb_mode_mask']}, FILM_HW_AWB_TARGET = {preview['awb_mode_target']},
       FILM_HW_ISP = {exposure['isp']},
       FILM_HW_NORMALIZE = {preview['normalization_frames']},
       FILM_HW_GAIN_SETTLE = {preview['gain_settle_frames']},
       FILM_HW_COARSE_SETTLE = {preview['coarse_settle_frames']},
       FILM_HW_PROFILE_POLLS = {preview['profile_polls']},
       FILM_HW_REFRESH_POLLS = {preview['refresh_polls']},
       FILM_HW_REFRESH_STABLE = {preview['refresh_stable']} }};
static const unsigned short film_hw_coarse[] = {{{','.join(map(str, exposure['coarse']))}}};
static const unsigned short film_hw_core[] = {{{','.join(map(str, exposure['core']))}}};
static const unsigned short film_native_ae_base_targets[] = {{{','.join(map(str, base_targets))}}};
#define FILM_HW_REGISTER_SERVICE "{preview['register_service']}"
{probe_rules}static inline bool film_runtime_source_valid(const char *source)
{{
    if (!source) return false;
    static const char *const names[] = {{
{names}
    }};
    size_t first = 0, end = sizeof names / sizeof names[0];
    while (first < end) {{
        size_t mid = first + (end - first) / 2;
        int order = strcmp(source, names[mid]);
        if (!order) return true;
        if (order < 0) end = mid;
        else first = mid + 1;
    }}
    return false;
}}

static inline bool film_runtime_source_is(const char *source, const char *expected)
{{
    return source && expected && !strcmp(source, expected) && film_runtime_source_valid(expected);
}}
#endif
'''

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    path = Path(__file__).resolve().parents[1] / "include/film_runtime_contract.h"
    if args.check:
        if path.read_text() != header():
            raise SystemExit("camera runtime contract header is stale")
    else:
        path.write_text(header())
