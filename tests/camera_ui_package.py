"""Production contract/header synchronization and frozen UI package rejection."""
from pathlib import Path
import json
import hashlib
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from camera_runtime_contract import CONTRACT_MATRIX, RUNTIME_INTERNAL_FIELDS, header
from camera_ui15_package import checked_manifest, deploy, stage, prepare_deployment

class UiPackageTests(unittest.TestCase):
    def test_shot_ccm_contract(self):
        for source, field in (("film-camera-raw-capture/v1","shot_ccm_registers"),
                              ("film-camera-raw-capture/v1","shot_ccm"),
                              ("film-dng-read/v1","shot_ccm"),("film-dng-write/v1","shot_ccm"),
                              ("film-raw-scene-grade/v1","shot_ccm")):
            changed = {**CONTRACT_MATRIX,source:{**CONTRACT_MATRIX[source],field:"unchecked"}}
            with self.assertRaises(ValueError):
                header(changed)

    def test_shot_wb_contract(self):
        for source, field in (("film-camera-raw-capture/v1","shot_wb_registers"),
                              ("film-camera-raw-capture/v1","shot_wb_failure"),
                              ("film-dng-write/v1","shot_wb"),("film-dng-read/v1","shot_wb")):
            changed = dict(CONTRACT_MATRIX)
            changed[source] = dict(changed[source])
            del changed[source][field]
            with self.assertRaises(ValueError):
                header(changed)

    def test_scene_policy_cannot_drop_bindings(self):
        for key,field in (("film-jpeg-roundtrip/v1","entry"),
                          ("film-device-isp-replay/v1","input"),
                          ("film-darkroom-preset/v1","raw_isp"),
                          ("film-darkroom-scene-preview/v1","sensor_cache"),
                          ("film-raw-scene-grade/v1","bound_wb"),
                          ("film-raw-scene-grade/v1","creative_matrix"),
                          ("film-raw-isp/v1","sensor_matrix"),
                          ("film-raw-isp/v1","noise_slopes"),
                          ("film-raw-isp/v1","noise_gain"),
                          ("film-raw-isp/v1","stages"),
                          ("film-raw-isp/v1","noise_work"),
                          ("film-app-raw-canvas/v1","raw_noise"),
                          ("film-camera-raw-capture/v1","exposure_words"),
                          ("film-grain-gpu-compose/v1","response")):
            with self.assertRaises(ValueError):
                header({**CONTRACT_MATRIX,key:{**CONTRACT_MATRIX[key],field:"unchecked"}})

    def test_ccm_trial_contract(self):
        key = "film-raw-ccm-trial/v1"
        rule = CONTRACT_MATRIX[key]
        self.assertEqual((rule["compute"],rule["proof"],rule["lane_admission"],rule["override"]),
                         (False,"none",False,None))
        self.assertEqual(rule["preset_value"],3)
        with self.assertRaises(ValueError):
            header({**CONTRACT_MATRIX,key:dict(rule,words=(0,)*9)})
        main = (ROOT/"source/platform/main_3ds.c").read_text()
        self.assertIn("app.decoded.calibration != film_darkroom_scene_key(&app.settings)",main)
        darkroom=(ROOT/"source/ui/darkroom.c").read_text()
        self.assertIn('film_raw_ccm_trial("film-raw-ccm-trial/v1", &raw_isp)',darkroom)
        self.assertNotIn("isp_key == 1",darkroom)
        self.assertIn('?"CCM trial"',main)

    def test_raw_only_shutter_and_existing_recovery(self):
        shutter=CONTRACT_MATRIX["film-camera-shutter-raw/v1"]
        self.assertTrue(shutter["compute"])
        self.assertFalse(shutter["raw_decode"])
        self.assertFalse(shutter["lane_admission"] or shutter["native_retention"])
        self.assertIsNone(shutter["override"])
        self.assertNotIn("film-roll-native-raw-pair/v1",CONTRACT_MATRIX)
        self.assertNotIn("film-camera-shutter-pair/v1",CONTRACT_MATRIX)
        evidence=CONTRACT_MATRIX["film-app-frozen-evidence/v1"]
        self.assertFalse(evidence["compute"] or evidence["camera_work"] or evidence["queues"])
        self.assertEqual(evidence["host"],"unchanged_retrieve_probe_ram.py")
        folder=ROOT/"include/diagnostics/existing_ram"
        for name,origin in json.loads((folder/"provenance.json").read_text()).items():
            self.assertEqual(hashlib.sha256((folder/name).read_bytes()).hexdigest(),origin["sha256"])

    def test_native_camera_boundary(self):
        preview = CONTRACT_MATRIX["film-camera-native-preview/v1"]
        exposure = CONTRACT_MATRIX["film-camera-native-exposure/v1"]
        capture = CONTRACT_MATRIX["film-camera-native-capture/v1"]
        self.assertTrue(all(p["compute"] and not p["lane_admission"] and p["override"] is None
                            for p in (preview, exposure, capture)))
        self.assertFalse(preview["register_gate"] or preview["startup_seed_capture"])
        self.assertEqual(preview["register_reads_per_frame"], 0)
        self.assertEqual(exposure["backend"], "existing_CAMU_SetExposure")
        self.assertEqual((exposure["minimum"], exposure["maximum"]), (-5, 5))
        self.assertFalse(exposure["independent_register_gain"] or exposure["calibrated_ev"])
        self.assertFalse(capture["development_effects"])
        manual = CONTRACT_MATRIX["film-camera-manual-setup/v1"]
        self.assertEqual(manual["owner"], "manual_UI_exclusive_keep_last_settled_step_on_failure")
        self.assertEqual(manual["setup_failure"], "surface_error_close_block_capture")

    def test_explicit_readiness_after_connect_failure(self):
        with tempfile.TemporaryDirectory(dir=ROOT / "build") as tmp:
            receipt = Path(tmp) / "deployment.json"
            record = dict(sha256="same-binary", source_manifest_sha256="same-manifest")
            previous = dict(record, status="failed", failure_phase="connect", transfer_started=False)
            receipt.write_text(json.dumps(previous))
            with self.assertRaises(FileExistsError):
                prepare_deployment(receipt, record.copy(), None)
            for changed in (dict(status="started"), dict(status="NetLoader_payload_accepted_launch_requested"),
                            dict(failure_phase="payload"), dict(transfer_started=True), dict(sha256="changed")):
                receipt.write_text(json.dumps(dict(previous, **changed)))
                with self.assertRaises(FileExistsError):
                    prepare_deployment(receipt, record.copy(), "user reports NetLoader ready")
            receipt.write_text(json.dumps(previous))
            updated = record.copy()
            prepare_deployment(receipt, updated, "user reports NetLoader ready")
            self.assertEqual(updated["readiness_note"], "user reports NetLoader ready")
            self.assertEqual(json.loads((Path(tmp) / "deployment-failed-01.json").read_text()), previous)

    def test_receiver_restart_is_distinct_and_requires_payload_failure_and_same_binary(self):
        with tempfile.TemporaryDirectory(dir=ROOT / "build") as tmp:
            receipt=Path(tmp)/"deployment.json"
            record=dict(sha256="same",source_manifest_sha256="same-manifest")
            previous=dict(record,status="failed",failure_phase="payload",transfer_started=True)
            receipt.write_text(json.dumps(previous))
            with self.assertRaises(FileExistsError):prepare_deployment(receipt,record.copy(),"merely ready")
            for change in (dict(status="started"),dict(failure_phase="launch"),dict(transfer_started=False),dict(sha256="different"),dict(source_manifest_sha256="different")):
                receipt.write_text(json.dumps(dict(previous,**change)))
                with self.assertRaises(FileExistsError):prepare_deployment(receipt,record.copy(),None,"user confirms receiver restarted")
            receipt.write_text(json.dumps(previous));updated=record.copy()
            prepare_deployment(receipt,updated,None,"user confirms receiver restarted")
            self.assertEqual(updated['source'],'film-camera-ui-receiver-reset-deploy/v1')
            self.assertEqual(updated['receiver_reset_note'],'user confirms receiver restarted')
            self.assertEqual(json.loads((Path(tmp)/'deployment-failed-01.json').read_text()),previous)
            self.assertEqual(len(updated['prior_failure_sha256']),64)

    def test_contract_and_portable_recipe(self):
        self.assertEqual((ROOT / "include/film_runtime_contract.h").read_text(), header())
        self.assertTrue(all(not p["lane_admission"] and p["override"] is None for p in CONTRACT_MATRIX.values()))
        self.assertEqual(CONTRACT_MATRIX["film-camera-exposure/v1"]["minimum"], -3)
        self.assertEqual(CONTRACT_MATRIX["film-camera-exposure/v1"]["maximum"], 3)
        self.assertEqual(CONTRACT_MATRIX["film-darkroom/v1"]["curve_levels"], tuple(range(-5, 6)))
        preview = CONTRACT_MATRIX["film-camera-preview/v1"]
        self.assertEqual(preview["register_service"], "cam:c")
        self.assertEqual(preview["chip_address"], 0x0000)
        self.assertEqual(preview["native_seed_frames"], 20)
        self.assertTrue(preview["native_seed_ae"] and preview["native_seed_awb"])
        # Consume the central registry, never a second denylist. Runtime state
        # must not become a field of the portable recipe/file structure.
        film = (ROOT / "include/film.h").read_text()
        for name in ("FilmRecipe", "FilmFrame"):
            body = re.search(r"typedef struct(?: \w+)? \{([^{}]*)\} " + name + ";", film).group(1)
            self.assertTrue(set(re.findall(r"\b\w+\b", body)).isdisjoint(RUNTIME_INTERNAL_FIELDS))

    def test_darkroom_preview_and_save_boundaries(self):
        develop = CONTRACT_MATRIX["film-darkroom/v1"]
        save = CONTRACT_MATRIX["film-darkroom-save/v1"]
        self.assertTrue(develop["compute"])
        self.assertTrue(save["compute"])
        self.assertFalse(develop["camera_calls"] or save["camera_calls"])
        self.assertFalse(develop["preview_writes"] or save["cancel_writes"] or save["recompute"])
        self.assertEqual(develop["look_switch"], "asset_only_preserve_current_adjustments")
        self.assertEqual(develop["exposure"], "linear_light_before_LUT")
        self.assertEqual(develop["user_tone"], "after_LUT_and_legacy_tone_before_HSL_and_saturation")
        self.assertEqual(develop["curve_model"], "monotone_cubic_offset_blend_in_sRGB_luma")
        self.assertEqual(develop["curve_zero"], "exact_bypass")
        self.assertEqual(develop["recipe_version"], 6)
        self.assertEqual(save["prerequisite"], "explicit_Darkroom_SELECT_with_ready_photo_or_registered_Roll_preset_full_quality_render")
        self.assertEqual(save["cancel"], "any_other_key_continues_normal_action")
        self.assertEqual(save["input"], "ready_RGB24_output_for_RAW_and_native")
        self.assertEqual(save["writes"], "new_jpeg_atomic_no_replace")
        self.assertEqual((save["jpeg_quality"], save["jpeg_sampling"], save["jpeg_sample_bits"]), (100, "4:4:4", 8))
        self.assertEqual(save["retries"], 0)
        wb = CONTRACT_MATRIX["film-darkroom-wb-preview/v1"]
        self.assertTrue(wb["compute"])
        self.assertFalse(wb["writes"] or wb["camera_calls"])
        self.assertEqual(wb["input"], "original_or_cached_linear_scene_on_explicit_A_not_previous_preview")
        output = CONTRACT_MATRIX["film-darkroom-output-render/v1"]
        self.assertTrue(output["compute"])
        self.assertFalse(output["lane_admission"] or output["queues"] or output["retries"])
        self.assertIsNone(output["override"])
        self.assertEqual(output["proof"], "none")
        self.assertFalse(output["composition_view"] or output["display_upload"] or output["writes"])
        self.assertEqual(develop["percent_step"], 1)
        self.assertEqual((develop["dpad_step"], develop["circle_step"]), (1, 10))
        self.assertFalse(develop["acceleration"])
        self.assertEqual(develop["aspect_change"], "reset_centered_maximum")
        self.assertEqual(save["compute_scope"], "JPEG_encoding_only_no_original_read_no_ISP_LUT_resize_sharpen_or_grain")


    def test_on_device_darkroom_and_save_dispatch(self):
        text=(ROOT/"source/platform/main_3ds.c").read_text()
        wb=text.split("static void white_balance_input",1)[1].split("static FilmStatus save_versioned_jpeg",1)[0]
        edit, accept = wb.split("else if (keys&KEY_A)",1)
        self.assertIn("if (keys&KEY_X)", edit)
        self.assertNotIn("preview_darkroom(", edit)
        self.assertEqual(wb.count("preview_darkroom("), 1)
        self.assertIn("if (app.darkroom_ready)", accept)
        self.assertLess(accept.index("app.settings.recipe.white_balance=app.room.pending_wb"),
                        accept.index("preview_darkroom(false)"))
        dispatch=text.split("/* DARKROOM_PREVIEW_INPUT_BEGIN */",1)[1]
        dispatch=dispatch.split("if (app.ui.page==FILM_DARKROOM && app.room.wb_editor) {",1)[1]
        dispatch=dispatch.split("if (app.ui.page==FILM_DARKROOM && keys==KEY_SELECT",1)[0]
        self.assertLess(dispatch.index("if (keys || repeated)"), dispatch.index("white_balance_input(keys,repeated)"))
        self.assertIn("else gspWaitForVBlank();", dispatch)
        save=text.split("static void save_darkroom_preview",1)[1].split("static void camera_probe",1)[0]
        self.assertNotIn("open_selected_original",save)
        self.assertNotIn("film_raw_export_pair",save)
        self.assertIn("if (!app.room.preview.pixels)",save)
        self.assertIn("bool use_half = raw && !output_only && bench_timing && !interactive;",text)
        self.assertNotIn("darkroom_preview_fast",text)
        self.assertIn("preview_darkroom(true)",save)
        dispatch = text.split("/* DARKROOM_PREVIEW_INPUT_BEGIN */", 1)[1].split("/* DARKROOM_PREVIEW_INPUT_END */", 1)[0]
        self.assertIn("if (app.ui.page==FILM_DARKROOM && keys==KEY_SELECT && !app.probe_title)", dispatch)
        self.assertNotIn("app.room.preview.pixels && keys==KEY_SELECT", dispatch)
        catalog = text.split("static FilmStatus load_export_catalog", 1)[1].split("static void show_jpeg_selection", 1)[0]
        self.assertIn("strcmp(app.exports[i].name, app.pending_export_name)", catalog)
        self.assertIn("app.export_selection = i", catalog)
        self.assertIn("app.pending_export_name[0] = 0", catalog)
        publish = text.split("static FilmStatus save_versioned_jpeg", 1)[1].split("static FilmStatus develop_roll_preset", 1)[0]
        self.assertIn("memcpy(app.pending_export_name, filename, sizeof filename)", publish)
        self.assertIn("film_darkroom_finish_versioned(room, EXPORTS, id, filename, sizeof filename)", publish)
        versioned=(ROOT/"source/ui/darkroom.c").read_text().split("FilmStatus film_darkroom_finish_versioned",1)[1]
        self.assertLess(versioned.index("stat(path, &existing)"),versioned.index("film_darkroom_finish(room, true, path)"))
        render=text.split("static FilmStatus render_darkroom",1)[1].split("static void preview_darkroom",1)[0]
        self.assertIn('film_darkroom_render_output("film-darkroom-output-render/v1"',render)
        self.assertNotIn("show_image(",render)
        display=text.split("static void preview_darkroom(bool output_only)\n{",1)[1].split("static void white_balance_input",1)[0]
        self.assertLess(display.index("if (output_only) return;"),display.index("show_image(&app.room.composition_view"))
        finish=text.split("static bool finish_capture",1)[1].split("static bool capture_photo",1)[0]
        self.assertIn("bool saved = save->result.written;",finish)
        storage=CONTRACT_MATRIX["film-roll-capture-save/v1"]
        self.assertTrue(storage["compute"])
        self.assertFalse(storage["lane_admission"] or storage["retries"])
        self.assertIsNone(storage["override"])

    def test_composition_frame_survives_A_and_geometry_edits(self):
        text=(ROOT/"source/platform/main_3ds.c").read_text()
        draw=text.split("static void draw_composition",1)[1].split("/* ROLL_DRAW_BEGIN */",1)[0]
        self.assertNotIn("darkroom_preview_displayed",draw)
        self.assertNotIn("room.preview",draw)
        self.assertIn("film_composition_rect(app.source_width,app.source_height",draw)
        preview=text.split("static FilmStatus render_darkroom",1)[1].split("static void white_balance_input",1)[0]
        self.assertIn("show_image(&app.room.composition_view",preview)
        pan=text.split("/* DARKROOM_CONTROLS_BEGIN */",1)[1].split("/* DARKROOM_CONTROLS_END */",1)[0]
        self.assertNotIn("film_darkroom_discard(&app.room);",pan.split("} else {",1)[0])
        self.assertEqual(CONTRACT_MATRIX["film-darkroom-save/v1"]["display"],
            "full_original_composition_view_with_always_visible_original_coordinate_frame")

    def test_roll_boundaries(self):
        preview = CONTRACT_MATRIX["film-roll-preview/v1"]
        delete = CONTRACT_MATRIX["film-roll-delete/v1"]
        self.assertTrue(preview["compute"])
        self.assertFalse(preview["writes"] or preview["camera_calls"] or preview["original_reads"] or preview["ISP"])
        self.assertTrue(preview["thumbnails"])
        self.assertTrue(preview["selected_thumbnail"])
        raw=CONTRACT_MATRIX[preview["raw_preview"]]
        self.assertTrue(raw["compute"])
        self.assertFalse(raw["lane_admission"] or raw["original_reads"] or raw["ISP"] or raw["writes"] or raw["retries"])
        self.assertIsNone(raw["override"])
        self.assertEqual(raw["max_visible"],30)
        self.assertEqual(preview["grid_columns"], 10)
        self.assertEqual(preview["empty"], "zero_original_files_no_virtual_entries")
        self.assertFalse(delete["compute"])
        self.assertEqual(delete["entry"], "Y_then_A_only")
        self.assertEqual(delete["target"], "snapshotted_selected_DNG_or_legacy_F3S_ID_verified_before_unlink")
        self.assertEqual(delete["writes"], "selected_preview_JPG_F3I_and_F3C_then_DNG_and_legacy_duplicate_preserve_exports_missing_sidecars_OK")
        self.assertEqual(delete["retries"], 0)
        self.assertEqual(delete["path"],"exact_one_separator_after_directory_including_sdmc_trailing_slash")

    def test_roll_jpg_grid_and_single_horizontal_press(self):
        raw = CONTRACT_MATRIX["film-roll-preview/v1"]
        jpg = CONTRACT_MATRIX["film-roll-export-preview/v1"]
        self.assertTrue(jpg["compute"])
        self.assertFalse(jpg["lane_admission"] or jpg["writes"] or jpg["queues"] or jpg["retries"])
        self.assertIsNone(jpg["override"])
        for field in ("grid_columns", "grid_visible_rows", "grid_decode_budget"):
            self.assertEqual(jpg[field], raw[field])
        self.assertEqual(raw["grid_selection"], "all_listed_originals_selectable_including_undecoded_placeholders")

        source = (ROOT / "source/platform/main_3ds.c").read_text()
        controls = source.split("/* ROLL_CONTROLS_BEGIN */", 1)[1].split("/* ROLL_CONTROLS_END */", 1)[0]
        self.assertIn("(keys&KEY_RIGHT)!=0", controls)
        self.assertIn("(keys&KEY_LEFT)!=0", controls)
        self.assertNotIn("repeated&KEY_RIGHT", controls)
        self.assertNotIn("repeated&KEY_LEFT", controls)
        self.assertNotIn("film_roll_decode", controls)
        self.assertIn("film_roll_grid_move(app.export_selection", controls)
        self.assertIn("film_roll_move(&app.roll,&app.ui,dx,dy)", controls)
        touch = source.split("/* ROLL_TOUCH_BEGIN */", 1)[1].split("/* ROLL_TOUCH_END */", 1)[0]
        self.assertIn("film_roll_grid_touch(app.export_first", touch)
        self.assertIn("film_roll_touch(&app.roll", touch)
        prepare = source.split("static bool roll_prepare_grid", 1)[1].split("static void roll_show_selection", 1)[0]
        self.assertIn("roll_load_jpeg(index, true, &image)", prepare)
        self.assertIn("break;", prepare)

    def test_native_manual_and_darkroom_only_denoise_contracts(self):
        mode=CONTRACT_MATRIX['film-camera-exposure-mode/v1']
        self.assertEqual(mode['modes'],('native_AE','manual'))
        self.assertFalse(mode['software_AE'])
        raw=CONTRACT_MATRIX['film-camera-raw-capture/v1']
        self.assertFalse(raw['denoise'])
        self.assertEqual(raw['native_seed_frames'],0)
        self.assertEqual(raw['exposure'],'selected_native_AE_snapshot_or_verified_live_manual_values_never_fixed128')
        self.assertNotIn('optional_chroma_median',CONTRACT_MATRIX['film-raw-isp/v1']['stages'])
        for name in ('film-camera-exposure-mode/v1','film-darkroom-denoise/v1','film-roll-pair-publish/v1','film-roll-original-open/v1','film-preview-catalog-prepare/v1'):
            rule=CONTRACT_MATRIX[name];self.assertTrue(rule['compute']);self.assertFalse(rule['lane_admission']);self.assertIsNone(rule['override'])

    def test_deferred_decode_and_linear_cache_dispatch(self):
        text=(ROOT/"source/platform/main_3ds.c").read_text()
        startup=text.split("    load_roll();",1)[1].split("    while (aptMainLoop())",1)[0]
        self.assertNotIn("film_roll_prepare_catalog",startup)
        save=(ROOT/"source/storage/roll_preview.c").read_text().split("FilmStatus film_roll_capture_save_timed",1)[1]
        self.assertIn("film_dng_write_new",save)
        self.assertIn("film_dng_verify_original",save)
        self.assertNotIn("film_roll_pair_publish",save)
        self.assertNotIn("film_develop",save)
        preview=text.split("static FilmStatus render_darkroom",1)[1].split("static void white_balance_input",1)[0]
        self.assertIn("film_darkroom_scene_preview",preview)
        prepare=(ROOT/"source/ui/darkroom.c").read_text().split("FilmStatus film_darkroom_prepare_original",1)[1]
        self.assertIn("*calibration != isp_key",prepare)
        self.assertIn("unsigned isp_key = film_darkroom_scene_key(settings);",prepare)
        self.assertLess(preview.index("film_darkroom_prepare_original("),preview.index("film_lut_catalog_resolve("))
        self.assertIn("film_raw_scene_preview_half",preview)
        self.assertIn("film_lut_catalog_resolve(&app.look_catalog, &app.preview_lut, app.preview_lut_key,",preview)
        self.assertNotIn("film_lut_free(",preview)
        grid=text.split("static bool roll_prepare_grid",1)[1].split("static void roll_show_selection",1)[0]
        self.assertIn("break;",grid)
        for name in ("film-roll-decode/v1","film-roll-decode-load/v1","film-darkroom-scene-preview/v1"):
            rule=CONTRACT_MATRIX[name]
            self.assertTrue(rule["compute"])
            self.assertFalse(rule["lane_admission"] or rule["retries"])
            self.assertIsNone(rule["override"])
        cache=(ROOT/"source/storage/roll_decode.c").read_text().split("FilmStatus film_roll_decode_load",1)[1].split("void film_roll_scene_discard",1)[0]
        self.assertNotIn("film_frame_read",cache)
        self.assertNotIn("film_raw_frame_scene",cache)

    def test_shutter_worker_debug_and_standard_original_contracts(self):
        worker=CONTRACT_MATRIX["film-camera-shutter-worker/v1"]
        self.assertTrue(worker["compute"])
        self.assertEqual(worker["workers"],1)
        self.assertFalse(worker["lane_admission"] or worker["queues"] or worker["retries"])
        self.assertIsNone(worker["override"])
        text=(ROOT/"source/platform/main_3ds.c").read_text()
        shutter=text.split("static bool capture_photo",1)[1].split("static void draw",1)[0]
        self.assertNotIn("film_camera_capture_pair",shutter)
        self.assertIn("film_camera_raw_shutter_readiness",shutter)
        self.assertNotIn("film_mock_capture",shutter)
        self.assertNotIn("preview_snapshot",shutter)
        self.assertNotIn("film_camera_capture_diagnostic",shutter)
        worker=text.split("static void save_capture",1)[1].split("static bool finish_capture",1)[0]
        self.assertIn("film_camera_capture_raw",worker)
        self.assertNotIn("app.",worker)
        self.assertLess(shutter.index("save->camera = &app.camera;"),shutter.index("threadCreate("))
        self.assertLess(shutter.index("save->log = app.log;"),shutter.index("threadCreate("))
        self.assertNotIn("native_capture",worker)
        self.assertNotIn("F3S",worker)
        self.assertIn('ROLL%04u.DNG',worker)
        self.assertNotIn("save_capture(save)",shutter)
        self.assertIn("FILM_SHUTTER_ACQUIRING",text)
        end=text.rsplit("    film_darkroom_discard(&app.room);",1)[1]
        self.assertLess(end.index("finish_capture(true)"),end.index("film_camera_close"))
        self.assertIn('LOGS ROOT "log/"',text)
        self.assertIn('text_at(350,222,.45f,gold,"debug")',text)
        self.assertNotIn("load_look_profile",text)
        raw=(ROOT/"source/platform/raw_camera_3ds.c").read_text()
        self.assertIn("film_camera_read_bool",raw)
        self.assertIn("standard_RawImageDigest",CONTRACT_MATRIX["film-dng-read/v1"]["integrity"])

    def test_home_close_cleanup_does_not_wait_for_another_vblank(self):
        rule=CONTRACT_MATRIX["film-app-shutdown/v1"]
        self.assertFalse(rule["compute"] or rule["lane_admission"] or rule["vblank_wait"] or rule["new_frames"])
        self.assertIsNone(rule["override"])
        text=(ROOT/"source/platform/main_3ds.c").read_text()
        cleanup=text.rsplit("\ncleanup:",1)[1]
        for wait in ("C3D_FrameSync(","gspWaitForVBlank(","C3D_FrameBegin("):
            self.assertNotIn(wait,cleanup)
        drain=cleanup.index("C3D_Fini();")
        for release in ("C3D_TexDelete(","C2D_TextBufDelete(","C2D_Fini();","gfxExit();"):
            self.assertLess(drain,cleanup.index(release))
        self.assertEqual(cleanup.count("C3D_Fini();"),1)
        self.assertLess(cleanup.index("C2D_Fini();"),cleanup.index("gfxExit();"))
        shutdown=text.rsplit("    film_darkroom_discard(&app.room);",1)[1]
        self.assertLess(shutdown.index("finish_capture(true)"),shutdown.index("film_camera_close"))
        self.assertLess(shutdown.index("film_camera_close"),shutdown.index("\ncleanup:"))

    def test_retired_profiles_excluded_and_both_grain_backend_display_fixes(self):
        main=(ROOT/"source/platform/main_3ds.c").read_text()
        gpu=(ROOT/"source/platform/grain_gpu_3ds.c").read_text()
        geometry=(ROOT/"include/preview_texture.h").read_text()
        layout=(ROOT/"include/gpu_layout.h").read_text()
        self.assertNotIn("film-raw-scene-deploy/v1",CONTRACT_MATRIX)
        self.assertIn("!film_darkroom_isp_valid(settings.raw_calibration)",main)
        self.assertIn("profiles[]={0,FILM_CCM_TRIAL,FILM_REGISTER_WB,FILM_AUTO_BALANCE}",main)
        darkroom=(ROOT/"source/ui/darkroom.c").read_text()
        self.assertIn("film_shot_isp(&frame,&raw_isp)",darkroom)
        self.assertNotIn(".f3wb",main)
        self.assertIn("Shot CCM unavailable",darkroom)
        self.assertIn("use_half = raw && !output_only && bench_timing",main)
        for token in ("Gray original","Gray v2","display-gray","display-color",
                      "film_gray_curve_read","film_raw_profile_load","film_raw_scene_probe"):
            self.assertNotIn(token,main)
        self.assertEqual(set(CONTRACT_MATRIX["film-camera-ui-package/v1"]["romfs_exclude"]),
                         {"calibration","rawqa"})
        for name in ("calibration","rawqa"):
            self.assertFalse((ROOT/"romfs"/name).exists())
        self.assertIn('film_preview_texture_dims(image->width,image->height,&tex_w,&tex_h)',main)
        self.assertIn('film_preview_texture_dims(app.image_width,app.image_height,&tw,&th)',main)
        self.assertIn('sub.right=tw/(float)PREVIEW_TEX_SIDE',main)
        self.assertIn('sub.bottom=1-th/(float)PREVIEW_TEX_SIDE',main)
        self.assertIn("film_gpu_readback_axes(gpu_workspace.readback,SIDE,&axes)",gpu)
        self.assertIn("film_gpu_readback_pixel(gpu_workspace.readback,SIDE,x,y,axes)",gpu)
        self.assertIn("FilmGpuReadbackAxes",layout)
        self.assertIn("film_preview_texture_dims",geometry)
        self.assertNotIn("bool flip=top[2]",gpu)

    def test_gpu_cost_is_explicit_and_local(self):
        rule=CONTRACT_MATRIX["film-darkroom-gpu-cost/v1"]
        self.assertEqual((rule["compute"],rule["lane_admission"],rule["override"],rule["proof"],rule["retries"]),
                         (True,False,None,"local_trace",0))
        probe=(ROOT/"source/platform/gpu_cost_3ds.inc").read_text()
        self.assertLess(probe.index('strcmp(source,"film-darkroom-gpu-cost/v1")'),probe.index('mkdir('))
        self.assertLess(probe.index('!film_runtime_source_valid(source)'),probe.index('render_darkroom('))
        self.assertLess(probe.index('elapsed=cost_us'),probe.index('sample=cost_sample'))
        self.assertIn("app.decoded.id!=app.darkroom_id",probe)
        self.assertNotIn("film_roll_open_original(",probe)
        self.assertIn("bench_timing",RUNTIME_INTERNAL_FIELDS)

    def test_render_lab_boundaries(self):
        for name in ("film-render-lab-report/v1","film-darkroom-comparison/v1","film-gpu-combiner-lab/v1"):
            rule=CONTRACT_MATRIX[name]
            self.assertEqual((rule["compute"],rule["lane_admission"],rule["override"],rule["proof"],rule["retries"]),
                             (True,False,None,"local_trace",0))
        probe=(ROOT/"source/platform/gpu_cost_3ds.inc").read_text()
        self.assertLess(probe.index("lab_colors(&lab,&neutral)"),probe.index("for(unsigned pass="))
        self.assertNotIn("lab_colors(",probe.split("for(unsigned pass=",1)[1])
        lab=(ROOT/"source/platform/color_lab_3ds.inc").read_text()
        self.assertIn("film_roll_open_original(ROLLS, PREVIEWS, app.darkroom_id",lab)
        self.assertIn('film_render_lab("film-darkroom-comparison/v1"',lab)
        self.assertIn("lab_method",RUNTIME_INTERNAL_FIELDS)
        compute=(ROOT/"source/debug/render_lab.c").read_text()
        for token in ("film_raw_profile_load","film_gray_curve_read","display-gray","display-color"):
            self.assertNotIn(token,compute)
        self.assertIn("app.decoded.calibration?&neutral:&app.decoded.scene",probe)
        self.assertIn("FilmDarkroomPreset settings=film_darkroom_preset_default()",probe)
        self.assertIn("film_raw_frame_scene(&frame,NULL,uncalibrated)",lab)
        self.assertIn("unsigned calibration=0;",probe)
        self.assertIn("C2D_SetTintMode(C2D_TintSolid)",(ROOT/"source/platform/grain_gpu_3ds.c").read_text())

    def test_gpu_final_composition_reuses_resources_and_cache(self):
        gpu=(ROOT/"source/platform/grain_gpu_3ds.c").read_text()
        self.assertNotIn("gpu_mix(",gpu)
        self.assertNotIn("float *noise",gpu)
        self.assertNotIn("memcpy(im->pixels",gpu)
        self.assertEqual(gpu.count("C3D_SyncDisplayTransfer("),1)
        self.assertIn("C3D_RenderTargetCreateFromTex",gpu)
        self.assertIn("GPU_L8",gpu)
        tile=gpu.split("static FilmStatus render_tile",1)[1].split("FilmStatus film_3ds_grain_layered",1)[0]
        self.assertNotIn("C3D_TexInit",tile)
        self.assertNotIn("malloc(",tile)
        self.assertIn("no CPU blend",tile)
        room=(ROOT/"source/ui/darkroom.c").read_text().split("static FilmStatus render_preview",1)[1].split("FilmStatus film_darkroom_preview",1)[0]
        self.assertEqual(room.count("film_develop_canvas_render_pair("),1)
        self.assertNotIn("film_develop_canvas_render(",room)
        main=(ROOT/"source/platform/main_3ds.c").read_text()
        self.assertIn("if (settings.grain_gpu) {\n        options.output_renderer = film_3ds_canvas_output;",main)
        cleanup=main.rsplit("\ncleanup:",1)[1]
        self.assertLess(cleanup.index("film_3ds_develop_release()"),cleanup.index("C3D_Fini()"))
        for name in ("film-grain-gpu-compose/v1","film-darkroom-gpu-output/v1","film-darkroom-render-pair/v1","film-raw-bad-pixel/v1"):
            rule=CONTRACT_MATRIX[name];self.assertTrue(rule["compute"])
            self.assertFalse(rule["lane_admission"] or rule["retries"]);self.assertIsNone(rule["override"])

    def test_prepared_shutter_and_decode_only_roll(self):
        rule=CONTRACT_MATRIX["film-camera-raw-capture/v1"]
        self.assertEqual((rule["manual_gate_frames"],rule["raw_settle_frames"],rule["raw_retained_frames"],rule["restored_frames"]),(1,0,1,1))
        raw=(ROOT/"source/platform/raw_camera_3ds.c").read_text()
        capture=raw.split("FilmRawCaptureResult film_camera_capture_raw",1)[1]
        self.assertNotIn("film_camera_prepare_raw(",capture)
        self.assertLess(capture.index("film_camera_preview_stop("), capture.index("film_camera_verify_manual_capture("))
        self.assertIn("film_raw_capture_transaction_result",capture)
        preview=(ROOT/"source/platform/camera_3ds.c").read_text().split("FilmStatus film_camera_preview_poll",1)[1]
        self.assertIn("cam->raw_preparation.state==FILM_RAW_UNPREPARED",preview)
        self.assertIn("film_camera_prepare_raw",preview)
        main=(ROOT/"source/platform/main_3ds.c").read_text()
        self.assertIn("app.ui.page == FILM_VIEW && !capture_started",main)
        self.assertLess(main.index("bool capture_started = capture_requested"), main.index("FilmStatus status = update_preview();", main.index("bool capture_started = capture_requested")))
        self.assertIn("save->completion=threadGetHandle(save->thread);return true;",main)
        publisher=(ROOT/"source/storage/roll_preview.c").read_text()
        for name in ("film_develop", "film_raw_scene_grade", "film_resize"):
            self.assertNotIn(name,publisher)
        self.assertNotIn("film_roll_scene_publish",publisher)
        prepare=CONTRACT_MATRIX["film-camera-raw-prepare/v1"]
        self.assertTrue(prepare["compute"]);self.assertEqual(prepare["camera_frames"],0)
        self.assertFalse(prepare["lane_admission"] or prepare["retries"])
        self.assertIsNone(prepare["override"])

    def test_roll_to_darkroom_uses_the_resident_scene(self):
        text=(ROOT/"source/platform/main_3ds.c").read_text()
        sync=text.split("static void sync_darkroom",1)[1].split("static void change_darkroom_look",1)[0]
        self.assertIn("film_roll_scene_load(ROLLS, PREVIEWS, id, &app.decoded, &app.roll_preview_format, &frame)", sync)
        load = (ROOT/"source/storage/roll_decode.c").read_text().split("FilmStatus film_roll_scene_load(", 1)[1]
        hot = "".join(load.split()).split("returnFILM_OK;", 1)[0]
        self.assertIn("if(cache->id==id&&cache->scene.pixels){", hot)
        self.assertIn("frame->recipe=cache->recipe;", hot)
        for field in ("width", "height"):
            self.assertIn(f"frame->source.{field}=cache->scene.{field};", hot)
        for call in ("film_roll_decode_load", "film_raw_scene_free", "film_roll_scene_discard",
                     "film_roll_pair_index", "film_roll_original_path", "film_roll_read_paired_frame", "film_frame_read"):
            self.assertNotIn(call, hot)
        step=text.split("static void decode_roll_step",1)[1].split("static void sync_darkroom",1)[0]
        self.assertIn("selected ? &app.decoded.scene : &temporary",step)
        refresh=text.split("/* ROLL_REFRESH_BEGIN */",1)[1].split("/* ROLL_REFRESH_END */",1)[0]
        self.assertNotIn("app.roll_preview_id=0",refresh)
        preset=text.split("static void select_darkroom_preset",1)[1].split("static void confirm_darkroom_preset",1)[0]
        self.assertNotIn("app.roll_preview_id = 0",preset)
        loop = text.split("FilmPage page_before_action = app.ui.page;",1)[1]
        self.assertIn("if (app.ui.page != page_before_action) sync_darkroom();",loop)
        self.assertEqual(loop.count("sync_darkroom();"),1)
        preview=text.split("static FilmStatus render_darkroom",1)[1].split("static void white_balance_input",1)[0]
        prepare=(ROOT/"source/ui/darkroom.c").read_text().split("FilmStatus film_darkroom_prepare_original",1)[1]
        self.assertIn("*calibration != isp_key",prepare)
        self.assertIn("unsigned isp_key = film_darkroom_scene_key(settings);",prepare)
        self.assertLess(preview.index("film_darkroom_prepare_original("),preview.index("film_lut_catalog_resolve("))
        self.assertIn("film_raw_scene_preview_half",preview)
        lookup=(ROOT/"source/storage/lut_catalog.c").read_text().split("FilmStatus film_lut_catalog_resolve(",1)[1]
        self.assertLess(lookup.index("strcmp(cache_key, key)"),lookup.index("film_lut_catalog_find(catalog, key)"))
        self.assertIn("if (lut->has_transfer)",lookup)
        self.assertNotIn("film_lut_free(",preview)
        self.assertIn("if (!scene || !scene->pixels || !calibration) return FILM_STATE",preview)

    def test_debug_logging_never_clobbers_camera_ipc_buffer(self):
        text=(ROOT/"source/platform/camera_bool_3ds.c").read_text()
        prepare=text.index("u32 *b=getThreadCommandBuffer()")
        send=text.index("svcSendSyncRequest(camHandle)")
        copy=text.index("memcpy(reply,b,sizeof reply)")
        self.assertLess(text.index("fflush(log)"),prepare)
        self.assertNotIn("fprintf",text[prepare:send])
        self.assertNotIn("fflush",text[prepare:send])
        self.assertLess(send,copy)
        self.assertLess(copy,text.index('if(log){fprintf(log,"CAM bool cmd=%02x header='))

    def test_native_exposure_registration(self):
        for name in ("film-camera-exposure-mode/v1", "film-camera-native-exposure/v1",
                     "film-camera-ae-window/v1", "film-camera-manual-setup/v1",
                     "film-camera-diagnostic-exposure/v1", "film-camera-exposure/v1"):
            rule = CONTRACT_MATRIX[name]
            self.assertTrue(rule["compute"])
            self.assertFalse(rule["lane_admission"])
            self.assertIsNone(rule["override"])
            self.assertEqual(rule["proof"], "local_trace")
            self.assertEqual(rule["retries"], 0)
        native = CONTRACT_MATRIX["film-camera-native-exposure/v1"]
        manual = CONTRACT_MATRIX["film-camera-exposure/v1"]
        self.assertEqual((native["minimum"], native["maximum"]), (-5, 5))
        self.assertEqual((manual["minimum"], manual["maximum"]), (-3, 3))
        self.assertFalse(CONTRACT_MATRIX["film-camera-ae-window/v1"]["queues"])

    def test_gray_pair_capture_and_source_contract(self):
        main=(ROOT/"source/platform/main_3ds.c").read_text()
        storage=(ROOT/"source/storage/gray_capture.c").read_text()
        decode=(ROOT/"source/storage/roll_decode.c").read_text()
        dng=(ROOT/"source/storage/dng.c").read_text()
        self.assertIn('capture_photo(film_camera_shutter_intent(',main)
        self.assertIn('app.camera.preview_dma[app.camera.preview_pending ^ 1]',main)
        self.assertIn('film_gray_pair_write("film-gray-pair-write/v1"',main)
        self.assertIn('film_gray_pair_verify("film-gray-pair-verify/v1"',main)
        self.assertNotIn('film_gray_pair_verify',decode)
        self.assertIn('ROLL%04u.F3Y',storage)
        self.assertNotIn('film_gray_pair_',dng)
        self.assertFalse(CONTRACT_MATRIX["film-gray-pair-write/v1"]["compute"])
        self.assertFalse(CONTRACT_MATRIX["film-gray-pair-write/v1"]["queues"])
        self.assertEqual(CONTRACT_MATRIX["film-gray-pair-write/v1"]["retries"],0)

    def test_exposure_matrix_has_separate_neutral_and_shot_presets(self):
        root = ROOT
        main = (root/"source/platform/main_3ds.c").read_text()
        decode = (root/"source/storage/roll_decode.c").read_text()
        raw = (root/"source/image/raw_darkroom.c").read_text()
        dng = (root/"source/storage/dng.c").read_text()
        roll = (root/"source/ui/roll.c").read_text()
        self.assertIn('film_exposure_matrix_write("film-exposure-matrix-write/v1"',main)
        self.assertNotIn("film_exposure_matrix_fit",decode)
        self.assertNotIn("film_exposure_matrix_write",decode)
        darkroom=(root/"source/ui/darkroom.c").read_text()
        start = darkroom.index("static FilmStatus read_shot_reference")
        end = darkroom.index("static FilmStatus rebuild_raw_scene", start)
        self.assertIn('film_exposure_matrix_fit("film-exposure-matrix-fit/v1"',darkroom[start:end])
        self.assertNotIn("film_exposure_matrix_read",main.split("static void sync_darkroom",1)[1].split("static void change_darkroom_look",1)[0])
        edit = main.split("static void adjust_darkroom",1)[1].split("static FilmStatus update_preview",1)[0]
        self.assertIn("app.settings.shot_curve_mode = target;", edit)
        self.assertNotIn("shot_reference(",edit)
        guard = edit.split("if (curve_edit && app.darkroom_ready && app.settings.shot_curve_mode == 1)",1)[1].split("bool geometry",1)[0]
        for check in ("!app.shot_matrix.fitted", "app.decoded.id != app.darkroom_id",
                      "app.decoded.calibration !=", "return;"):
            self.assertLess(guard.index(check), guard.index("film_darkroom_apply_raw_curve_preset(&app.settings, &app.shot_matrix, 1)"))
        self.assertLess(edit.index("film_darkroom_apply_raw_curve_preset(&app.settings, &app.shot_matrix, 1)"),edit.index("film_darkroom_adjust_preset("))
        self.assertLess(edit.index("film_darkroom_adjust_preset("),edit.index("if (curve_edit && app.settings.shot_curve_mode != 3)"))
        self.assertIn("app.roll_preview_format == FILM_RAW10_RGGB && app.settings.shot_curve_mode == 1)\n        film_darkroom_apply_raw_curve_preset(&app.settings, &app.shot_matrix, 1);", main)
        render=main.split("static FilmStatus render_darkroom",1)[1].split("static void preview_darkroom",1)[0]
        prepare=darkroom.split("FilmStatus film_darkroom_prepare_original",1)[1]
        self.assertIn("if (shot && !reference.fitted) status = read_shot_reference(previews, &pair, scene, &reference);",prepare)
        self.assertEqual(prepare.count("film_roll_pair_index("),1)
        self.assertIn('film_exposure_matrix_read("film-exposure-matrix-read/v1"',darkroom)
        self.assertIn("film_darkroom_prepare_original(",render)
        self.assertIn('Shot (approx)',main)
        self.assertIn('Neutral',main)
        self.assertIn('app.settings.shot_curve_mode = 2',main)
        self.assertIn('app.settings.recipe = frame.recipe;',main)
        self.assertIn('exp2f(recipe->input_tone.value[FILM_TONE_EV])',raw)
        self.assertIn('scene_gain(y,o)',raw)
        self.assertIn('FILM_RAW10_RGGB',dng)
        self.assertNotIn('film_exposure_matrix_',dng)
        self.assertIn('"F3E"',roll)
        for name in ("film-exposure-matrix-fit/v1",
                     "film-exposure-matrix-read/v1",
                     "film-exposure-matrix-write/v1"):
            self.assertIn(name, CONTRACT_MATRIX)

    def test_frozen_package(self):
        with tempfile.TemporaryDirectory(dir=ROOT / "build") as tmp:
            directory = Path(tmp)
            luts = directory / "luts"
            luts.mkdir()
            cube = luts / "Test.cube"
            cube.write_text("LUT_3D_SIZE 17\n" + "0 0 0\n" * 17**3)
            self.assertFalse(cube.with_suffix(".f3p").exists())
            out = directory / "ui"
            stage(out, luts)
            manifest = checked_manifest(out)
            self.assertTrue(manifest["ui"])
            self.assertEqual(manifest["lut_count"], 1)
            self.assertFalse((out/"romfs/luts/Test.f3p").exists())
            self.assertEqual((out / "romfs/luts/Test.cube").read_bytes(), cube.read_bytes())
            with self.assertRaises(FileExistsError):
                stage(out, luts)
            # Missing build proof rejects before any network connection; no
            # permissive mock stands in for the deployment gate.
            with self.assertRaises(FileNotFoundError):
                deploy(out, "192.0.2.1", 17491)
            self.assertFalse((out / "deployment.json").exists())
            (out / "source/platform/main_3ds.c").write_text("changed")
            with self.assertRaises(ValueError):
                checked_manifest(out)

if __name__ == "__main__":
    unittest.main()
