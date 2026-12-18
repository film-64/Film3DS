"""Run the actual headless engine on the data branch's originals."""
import hashlib
import json
from pathlib import Path
import shutil
import signal
import subprocess
from tempfile import TemporaryDirectory
import time
import unittest

import numpy as np
from PIL import Image, JpegImagePlugin

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "datasets/darkroom-engine/dev-fixtures/data"
ENGINE = ROOT / "build/film-darkroom"


class DarkroomEngine(unittest.TestCase):
    def run_engine(self, source, output, *options, error=None, dimensions=(640, 480)):
        result = subprocess.run([ENGINE, source, output, *options], text=True,
                                capture_output=True, timeout=90)
        if error:
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(error, result.stderr)
            return
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        with Image.open(output) as image:
            image.load()
            self.assertEqual((image.format, image.mode, image.size), ("JPEG", "RGB", dimensions))
            self.assertEqual(JpegImagePlugin.get_sampling(image), 0)
        return result.stdout

    def test_combined_parameter_edges_and_unsupported_gain(self):
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            raw = DATA / "rolls/ROLL0008.DNG"
            preview = DATA / "previews/ROLL0008.F3Y"
            original = hashlib.sha256(raw.read_bytes()).digest()
            lut = out / "boundary.cube"
            lut.write_text("LUT_3D_SIZE 2\nDOMAIN_MIN -.1 0 .03\nDOMAIN_MAX 1.2 1.1 .94\n" +
                           "".join(f"{1.05*r+.06*g-.04} {.88*g+.12*r} {1.15*b-.05}\n"
                                   for b in (0, 1) for g in (0, 1) for r in (0, 1)))
            shared = ("--isp", "shot-wb-ccm", "--denoise", "1", "--recover-highlights",
                      "--grain", "1", "--grain-profile", ROOT / "romfs/grain/coarse.f3g",
                      "--grain-noise-budget", "--halation", "--lut", lut, "--lut-strength", ".67",
                      "--bake-lut", "--aspect", "16:9", "--scale", "2", "--raw-local", "1",
                      "--raw-shoulder", ".95")
            def run(name, src, *args):
                dest = out / f"{name}.jpg"
                r = subprocess.run([ENGINE, src, dest, "--stage-report", *args],
                                   capture_output=True, text=True, timeout=90)
                return r, json.loads(r.stdout), dest
            rendered = []
            for i, (ev, reverse) in enumerate((("4", "-4"), ("-4", "4"))):
                sign = "" if i == 0 else "-"
                opposite = "-" if i == 0 else ""
                bounds = ("--ev", ev, "--post-ev", reverse, "--color", sign+"1",
                          "--curve-shadows", opposite+"1", "--curve-mid", sign+"1",
                          "--curve-high", opposite+"1", "--raw-shadows", opposite+"2.5",
                          "--raw-mid", sign+"2.5", "--raw-high", opposite+"2.5", "--sharpness", sign+"5")
                result, report, path = run(f"edge{i}", raw, *shared, *bounds)
                self.assertEqual(result.returncode, 0, result.stderr)
                with Image.open(path) as image:
                    self.assertEqual(image.size, (1280, 720))
                again, repeated, twin = run(f"repeat{i}", raw, *shared, *bounds)
                self.assertEqual(again.returncode, 0, again.stderr)
                self.assertEqual(report, repeated)
                self.assertEqual(path.read_bytes(), twin.read_bytes())
                rendered.append(report["canvas_rgb16"])
            self.assertNotEqual(*rendered)
            matched, record, _ = run("paired", raw, *shared, "--match-preview", preview, "--ev", "4")
            self.assertEqual(matched.returncode, 0, matched.stderr)
            self.assertIsNotNone(record["jpeg"])
            bad_gain = DATA / "rolls/ROLL0003.DNG"
            refused, failure, absent = run("nr-refused", bad_gain, "--isp", "shot-wb", "--denoise", "1")
            self.assertNotEqual(refused.returncode, 0)
            self.assertEqual(failure["green_core"], [574, 574])
            self.assertEqual(failure["status"], "unsupported")
            self.assertIsNone(failure["scene_f32"])
            self.assertFalse(absent.exists())
            bad = out / "invalid.jpg"
            self.run_engine(raw, bad, *shared, "--raw-local", "nan", error="Usage:")
            self.assertFalse(bad.exists())
            self.assertEqual(hashlib.sha256(raw.read_bytes()).digest(), original)

    def test_stage_report_full_size_repeat_and_calibration(self):
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            a = DATA / "rolls/ROLL0001.DNG"
            b = DATA / "rolls/ROLL0008.DNG"
            def audit(src, name, *options, ok=True):
                jpg = out / f"{name}.jpg"
                result = subprocess.run([ENGINE, src, jpg, "--stage-report", *options],
                                        capture_output=True, text=True, timeout=90)
                self.assertEqual(result.returncode == 0, ok, result.stderr)
                record = json.loads(result.stdout)
                self.assertEqual((record["version"], record["index"]), (1, 1))
                if ok:
                    self.assertEqual(record["status"], "ok")
                    for stage in ("scene_f32", "canvas_rgb16", "output_rgb24", "jpeg"):
                        self.assertRegex(record[stage], "^[0-9a-f]{16}$")
                    hash_value = 14695981039346656037
                    for value in jpg.read_bytes():
                        hash_value = ((hash_value ^ value) * 1099511628211) & ((1 << 64) - 1)
                    self.assertEqual(record["jpeg"], f"{hash_value:016x}")
                else:
                    self.assertFalse(jpg.exists())
                return record
            seed_opts = ("--isp", "shot-wb", "--grain", ".4", "--raw-local", ".3",
                         "--grain-profile", ROOT / "romfs/grain/medium.f3g")
            baseline = audit(a, "a", *seed_opts)
            changed = audit(b, "b", *seed_opts, "--ev", ".65")
            self.assertNotEqual(changed["scene_f32"], baseline["scene_f32"])
            self.assertEqual(baseline, audit(a, "return-a", *seed_opts))
            digital = audit(b, "changed-ev", *seed_opts, "--ev", "-.65")
            self.assertEqual(digital["scene_f32"], changed["scene_f32"])
            self.assertNotEqual(digital["canvas_rgb16"], changed["canvas_rgb16"])
            calibrated = audit(b, "ccm", "--isp", "shot-wb-ccm")
            self.assertTrue(calibrated["shot_ccm"])
            self.assertNotEqual(calibrated["scene_f32"], digital["scene_f32"])
            missing = audit(a, "missing", "--isp", "shot-wb-ccm", ok=False)
            self.assertEqual(missing["raw_crc32"], baseline["raw_crc32"])
            self.assertFalse(missing["shot_ccm"])
            self.assertIsNone(missing["scene_f32"])
            self.assertIsNone(missing["jpeg"])

            once = out / "batch"
            once.mkdir()
            sources = sorted((DATA / "rolls").glob("*.DNG"))
            twin = out / "return.DNG"
            shutil.copyfile(sources[0], twin)
            absent = out / "absent.DNG"
            result = subprocess.run([ENGINE, "--batch", once, "--stage-report", *seed_opts,
                                     "--", *sources[:4], absent, *sources[4:], twin],
                                    capture_output=True, text=True, timeout=90)
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn("Batch: 9/10 JPEGs saved", result.stderr)
            records = [json.loads(line) for line in result.stdout.splitlines()]
            self.assertEqual([x.pop("index") for x in records], list(range(1, 11)))
            self.assertEqual(records[0], records[-1])
            self.assertNotEqual(records[4]["status"], "ok")
            self.assertIsNone(records[4]["raw_crc32"])
            self.assertEqual((once / "ROLL0001.JPG").read_bytes(), (once / "return.JPG").read_bytes())
            plain = out / "no-report.jpg"
            self.run_engine(a, plain, *seed_opts)
            self.assertEqual(plain.read_bytes(), (once / "return.JPG").read_bytes())

    def test_batch_interrupt_keeps_completed_jpegs(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            out = root / "developed"
            out.mkdir()
            sources = []
            a = DATA / "rolls/ROLL0001.DNG"
            for i in range(40):
                path = root / f"copy{i:03d}.DNG"
                shutil.copyfile(a, path)
                sources.append(path)
            controls = ("--raw-local", ".7", "--halation")
            self.run_engine(a, root / "reference.jpg", *controls)
            with subprocess.Popen([ENGINE, "--batch", out, *controls, "--", *sources],
                                  text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as job:
                try:
                    until = time.monotonic() + 20
                    while not (out / "copy000.JPG").exists() and job.poll() is None and time.monotonic() < until:
                        time.sleep(.01)
                    self.assertTrue((out / "copy000.JPG").exists())
                    job.send_signal(signal.SIGINT)
                    stdout, stderr = job.communicate(timeout=20)
                finally:
                    if job.poll() is None:
                        job.kill()
                        job.communicate()
            self.assertEqual(job.returncode, 130, stdout + stderr)
            done = sorted(out.iterdir())
            self.assertLess(len(done), len(sources))
            self.assertGreaterEqual(len(done), 1)
            self.assertIn(f"Batch stopped: {len(done)}/40 JPEGs saved", stdout)
            expected = (root / "reference.jpg").read_bytes()
            for i, jpg in enumerate(done):
                self.assertEqual(jpg.name, f"copy{i:03d}.JPG")
                self.assertEqual(jpg.read_bytes(), expected)
            self.assertEqual(sources[-1].read_bytes(), a.read_bytes())

    def test_local_exposure_cli_and_preset(self):
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            raw = DATA / "rolls/ROLL0008.DNG"
            self.run_engine(raw, out / "off.jpg", "--raw-local", "0")
            self.run_engine(raw, out / "on.jpg", "--raw-local", ".87")
            self.assertNotEqual((out / "off.jpg").read_bytes(), (out / "on.jpg").read_bytes())
            saved = subprocess.run([ENGINE, "--save-preset", out / "local.F3DP", "--raw-local", ".87"],
                                   capture_output=True, text=True, timeout=20)
            self.assertEqual(saved.returncode, 0, saved.stderr)
            self.run_engine(raw, out / "preset.jpg", "--preset", out / "local.F3DP")
            self.assertEqual((out / "on.jpg").read_bytes(), (out / "preset.jpg").read_bytes())
            self.run_engine(raw, out / "invalid.jpg", "--raw-local", "1.01", error="Usage:")
            self.assertFalse((out / "invalid.jpg").exists())

    def test_preview_respects_explicit_raw_controls(self):
        raw = DATA / "rolls/ROLL0008.DNG"
        preview = DATA / "previews/ROLL0008.F3Y"
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            for control in ("local", "shadows", "mid", "high", "shoulder"):
                with self.subTest(control=control):
                    images = []
                    for value in ("0", ".9"):
                        dest = out / f"{control}-{value}.jpg"
                        self.run_engine(raw, dest, "--isp", "shot-wb", "--match-preview",
                                        preview, f"--raw-{control}", value)
                        images.append(dest.read_bytes())
                    self.assertTrue(images[0] != images[1], control)

    def test_opt_in_lut_bake_cache(self):
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            cache = out / "cache"
            cache.mkdir()
            source = DATA / "rolls/ROLL0008.DNG"
            cube = out / "look.cube"
            cube.write_text("LUT_3D_SIZE 2\n" + "".join(
                f"{.03 + .84 * r + .04 * g} {.05 + .82 * g} {.06 + .77 * b + .08 * r}\n"
                for b in range(2) for g in range(2) for r in range(2)))
            args = ("--lut", cube, "--lut-strength", ".43", "--post-ev", ".3", "--color", ".2")
            self.run_engine(source, out / "live.jpg", *args)
            first = self.run_engine(source, out / "first.jpg", *args, "--lut-bake-dir", cache)
            hit = self.run_engine(source, out / "hit.jpg", *args, "--lut-bake-dir", cache)
            self.assertIn("built", first)
            self.assertIn("cache hit", hit)
            expected = (out / "first.jpg").read_bytes()
            self.assertEqual(expected, (out / "hit.jpg").read_bytes())
            with Image.open(out / "live.jpg") as live, Image.open(out / "first.jpg") as baked:
                delta = np.abs(np.asarray(live, dtype=np.int16) - np.asarray(baked, dtype=np.int16))
                self.assertLessEqual(float(delta.mean()), .005)
                self.assertLessEqual(int(delta.max()), 3)
            stored, = cache.glob("*.F3LB")
            intact = stored.read_bytes()
            # Version and payload/CRC failures must use the rebuilt lattice, not the file.
            for seq, offset in enumerate((4, 8, 64, -1)):
                corrupt = bytearray(intact)
                corrupt[offset] ^= 0xff
                stored.write_bytes(corrupt)
                log = self.run_engine(source, out / f"rebuild{seq}.jpg", *args, "--lut-bake-dir", cache)
                self.assertIn("built", log)
                self.assertEqual(expected, (out / f"rebuild{seq}.jpg").read_bytes())
                self.assertEqual(stored.read_bytes(), corrupt)
            # Same parsed rows but different original file bytes must generate a new entry.
            cube.write_text("# metadata changed\n" + cube.read_text())
            log = self.run_engine(source, out / "new.jpg", *args, "--lut-bake-dir", cache)
            self.assertIn("built", log)
            self.assertEqual(expected, (out / "new.jpg").read_bytes())
            self.assertEqual(len(list(cache.glob("*.F3LB"))), 2)
            self.run_engine(source, out / "strength.jpg", *args, "--lut-strength", ".61",
                            "--lut-bake-dir", cache)
            self.assertEqual(len(list(cache.glob("*.F3LB"))), 3)
            self.assertNotEqual(expected, (out / "strength.jpg").read_bytes())

    def test_real_rolls_all_render_in_explicit_supported_modes(self):
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            for n in range(1, 9):
                with self.subTest(roll=n):
                    source = DATA / f"rolls/ROLL{n:04d}.DNG"
                    original = hashlib.sha256(source.read_bytes()).hexdigest()
                    image = out / f"wb{n}.jpg"
                    self.run_engine(source, image, "--isp", "shot-wb")
                    self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), original)
                    strict = out / f"strict{n}.jpg"
                    if n < 8:
                        self.run_engine(source, strict, "--isp", "shot-wb-ccm",
                                        error="Shot CCM unavailable: bad_state")
                        self.assertFalse(strict.exists())
                    else:
                        self.run_engine(source, strict, "--isp", "shot-wb-ccm")
                        self.assertNotEqual(image.read_bytes(), strict.read_bytes())
                        previous = strict.read_bytes()
                        self.run_engine(source, strict, "--ev", "+1", error="publish new JPEG: bad_state")
                        self.assertEqual(strict.read_bytes(), previous)

    def test_creative_chain_and_independent_grain(self):
        source = DATA / "rolls/ROLL0008.DNG"
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            lut = out / "mix.cube"
            lut.write_text("LUT_3D_SIZE 2\n" + "".join(
                f"{r * .6 + .1} {g * .7 + .1} {b * .8 + .1}\n"
                for b in (0, 1) for g in (0, 1) for r in (0, 1)))
            creative = ("--isp", "shot-wb-ccm", "--meter", "--ev", "+0.667", "--denoise", ".75",
                        "--lut", str(lut), "--aspect", "16:9", "--scale", "2")
            geometry = {"dimensions": (1280, 720)}
            text = self.run_engine(source, out / "creative.jpg", *creative, **geometry)
            self.assertIn("creative=+0.6670 EV", text)
            self.assertNotIn("meter=+0.0000 EV", text)
            grain = ("--grain", ".5", "--grain-profile", str(ROOT / "romfs/grain/medium.f3g"))
            for i in (1, 2):
                self.run_engine(source, out / f"grain{i}.jpg", *creative, *grain, **geometry)
            self.assertEqual((out / "grain1.jpg").read_bytes(), (out / "grain2.jpg").read_bytes())
            self.assertNotEqual((out / "grain1.jpg").read_bytes(), (out / "creative.jpg").read_bytes())
            profile = DATA / "profiles/ROLL0008-shot-wb-ccm.f3isp"
            self.assertIn("ISP=explicit-profile", self.run_engine(
                source, out / "profile.jpg", "--raw-profile", str(profile)))

    def test_capture_metadata_is_independent_of_creative_exposure(self):
        source = DATA / "rolls/ROLL0008.DNG"
        original = hashlib.sha256(source.read_bytes()).digest()
        meter, output = set(), set()
        with TemporaryDirectory() as tmp:
            for i, ev in enumerate(("-2", "0", "+2")):
                path = Path(tmp) / f"creative-{i}.jpg"
                result = self.run_engine(source, path, "--isp", "shot-wb-ccm", "--meter", "--ev", ev)
                meter.add(result.split("meter=", 1)[1].split(" EV", 1)[0])
                output.add(hashlib.sha256(path.read_bytes()).digest())
                self.assertIn(f"creative={float(ev):+.4f} EV", result)
                self.assertEqual(hashlib.sha256(source.read_bytes()).digest(), original)
        self.assertEqual(len(meter), 1)
        self.assertEqual(len(output), 3)

    def test_paired_preview_reduces_midtone_error_and_requires_crc_binding(self):
        # Independent JPEG/F3Y readback at the 16x16 production sampling grid.
        grid_y, grid_x = np.arange(15, 480, 30), np.arange(20, 640, 40)
        def bands(rgb):
            rgb = np.clip(rgb, 0, 1)
            linear = np.where(rgb <= .04045, rgb / 12.92, ((rgb + .055) / 1.055) ** 2.4)
            return np.sort((linear @ [.2126, .7152, .0722]).ravel())[[25, 127, 229]]

        errors = []
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            for n in range(1, 9):
                roll = f"ROLL{n:04d}"
                source, preview = DATA / f"rolls/{roll}.DNG", DATA / f"previews/{roll}.F3Y"
                f3y = preview.read_bytes()
                self.assertEqual(f3y[4:8], b"\x02\x00\x00\x00")
                self.assertEqual(f3y[24:28], b"\x02\x00\x00\x00")  # BT.709 full-range
                pairs = np.frombuffer(f3y[80:], np.uint8).reshape(480, 320, 4)
                yuv = pairs[np.ix_(grid_y, grid_x // 2)].astype(float)
                y, u, v = yuv[:, :, 0] / 255, (yuv[:, :, 1] - 128) / 255, (yuv[:, :, 3] - 128) / 255
                target = bands(np.stack((y + 1.5748*v, y - .187324*u - .468124*v, y + 1.8556*u), axis=-1))
                row = []
                for mode in ("plain", "paired"):
                    path = out / f"{roll}-{mode}.jpg"
                    options = ("--match-preview", str(preview)) if mode == "paired" else ()
                    self.run_engine(source, path, "--isp", "shot-wb", *options)
                    with Image.open(path) as image:
                        observed = bands(np.array(image)[np.ix_(grid_y, grid_x)] / 255)
                    row.append(np.abs(observed - target))
                errors.append(row)
            mean = np.mean(errors, axis=0)
            self.assertLess(mean[1, 1], .008)  # median lightness of the chart scenes
            self.assertLess(mean[1, 1], .25 * mean[0, 1])
            self.assertLess(mean[1, 2], mean[0, 2])
            print("Paired F3Y p10/p50/p90 MAE: plain", mean[0].round(6), "matched", mean[1].round(6))
            wrong = out / "wrong.jpg"
            self.run_engine(DATA / "rolls/ROLL0001.DNG", wrong, "--match-preview",
                            str(DATA / "previews/ROLL0002.F3Y"), error="bind pre-shutter preview to RAW CRC: corrupt")
            self.assertFalse(wrong.exists())

    def test_joint_exposure_output_curve_color(self):
        source = DATA / "rolls/ROLL0008.DNG"
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            common = ("--isp", "shot-wb-ccm", "--ev", "2", "--post-ev", "1",
                      "--curve-shadows", "-.5", "--curve-mid", ".6", "--curve-high", "1")
            for index, value in enumerate(("0", "1", "1")):
                self.run_engine(source, out / f"grade{index}.jpg", *common, "--color", value)
            with Image.open(out / "grade0.jpg") as image:
                clipped = np.all(np.asarray(image) == 255, axis=-1).sum()
            with Image.open(out / "grade1.jpg") as image:
                protected = np.all(np.asarray(image) == 255, axis=-1).sum()
            self.assertGreater(clipped, 100)
            self.assertLess(protected, clipped / 8)
            self.assertEqual((out / "grade1.jpg").read_bytes(), (out / "grade2.jpg").read_bytes())
            print(f"Joint grade on ROLL0008: all-white JPEG pixels {clipped} -> {protected}")

    def test_highlight_option_preserves_unclipped_real_capture(self):
        source = DATA / "rolls/ROLL0008.DNG"
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            self.run_engine(source, out / "off.jpg", "--isp", "shot-wb-ccm")
            self.run_engine(source, out / "on.jpg", "--isp", "shot-wb-ccm", "--recover-highlights")
            self.assertEqual((out / "off.jpg").read_bytes(), (out / "on.jpg").read_bytes())

    def test_noise_budget_zero_grain_and_persistent_photo_seed(self):
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            first, second = out / "first.DNG", out / "second.DNG"
            for path, index in ((first, 8), (second, 7)):
                path.write_bytes((DATA / f"rolls/ROLL{index:04d}.DNG").read_bytes())
            original_hash = hashlib.sha256(first.read_bytes()).digest()
            self.run_engine(first, out / "normal.jpg")
            self.run_engine(first, out / "budget-zero.jpg", "--grain-noise-budget")
            self.assertEqual((out / "normal.jpg").read_bytes(), (out / "budget-zero.jpg").read_bytes())
            grain = ("--grain", ".6", "--grain-profile", str(ROOT / "romfs/grain/medium.f3g"))
            self.run_engine(first, out / "legacy.jpg", *grain, "--grain-noise-budget")
            cmd = [ENGINE, "--set-grain-seed", first, "123456789"]
            created = subprocess.run(cmd, capture_output=True, text=True, timeout=90)
            self.assertEqual(created.returncode, 0, created.stderr)
            sidecar = first.with_suffix(".F3GS")
            record = sidecar.read_bytes()
            self.assertEqual(record[:8], b"F3GS\x01\x00\x00\x00")
            repeated = subprocess.run([*cmd[:-1], "9876"], capture_output=True, text=True, timeout=90)
            self.assertNotEqual(repeated.returncode, 0)
            self.assertEqual(sidecar.read_bytes(), record)
            for i in (1, 2):
                self.run_engine(first, out / f"saved-{i}.jpg", *grain, "--grain-noise-budget")
            self.assertEqual((out / "saved-1.jpg").read_bytes(), (out / "saved-2.jpg").read_bytes())
            self.assertNotEqual((out / "legacy.jpg").read_bytes(), (out / "saved-1.jpg").read_bytes())
            self.assertEqual(hashlib.sha256(first.read_bytes()).digest(), original_hash)
            second.with_suffix(".F3GS").write_bytes(record)
            rejected = out / "wrong-source.jpg"
            self.run_engine(second, rejected, *grain, error="read grain seed record: corrupt")
            self.assertFalse(rejected.exists())
            sidecar.write_bytes(record[:-1])
            self.run_engine(first, rejected, *grain, error="read grain seed record: corrupt")
            self.assertFalse(rejected.exists())

    def test_raw_halation_and_noise_aware_output_order(self):
        source = DATA / "rolls/ROLL0008.DNG"
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            base = ("--isp", "shot-wb-ccm", "--ev", "2", "--denoise", ".6", "--sharpness", "5",
                    "--grain", ".55", "--grain-profile", str(ROOT / "romfs/grain/medium.f3g"))
            for name, options in (
                ("plain", ()), ("glow", ("--halation",)),
                ("guarded", ("--halation", "--grain-noise-budget")),
                ("again", ("--halation", "--grain-noise-budget")),
            ):
                self.run_engine(source, out / f"{name}.jpg", *base, *options)
            images = {p.stem:hashlib.sha256(p.read_bytes()).digest() for p in out.glob("*.jpg")}
            self.assertNotEqual(images["plain"], images["glow"])
            # A quiet chart can legitimately have no residual-noise compensation.
            self.assertEqual(images["guarded"], images["again"])

    def test_saved_preset_batch_matches_single_and_keeps_other_results(self):
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            preset = out / "look.F3DP"
            lut = out / ("profile-" + "grain-" * 12 + "x.cube")
            lut.write_text("LUT_3D_SIZE 2\n" + "".join(
                f"{r*.8} {g*.9} {b}\n" for b in (0,1) for g in (0,1) for r in (0,1)))
            settings = ("--isp", "shot-wb", "--ev", ".333333", "--raw-shadows", "-.5",
                        "--raw-mid", ".2", "--raw-high", ".8", "--curve-high", ".6",
                        "--halation", "--sharpness", "2", "--grain", ".45", "--grain-noise-budget",
                        "--lut", lut)
            grain = ROOT / "romfs/grain/medium.f3g"
            def cli(*args):
                return subprocess.run([ENGINE, *args], capture_output=True, text=True, timeout=90)
            saved = cli("--save-preset", preset, *settings)
            self.assertEqual(saved.returncode, 0, saved.stderr)
            self.assertEqual(preset.read_bytes()[:8], b"F3DP\x03\x00\x00\x00")
            self.assertNotIn(str(lut).encode(), preset.read_bytes())
            original_preset = preset.read_bytes()
            update = cli("--save-preset", preset, "--preset", preset, "--color", ".2")
            self.assertEqual(update.returncode, 0, update.stderr)
            self.assertEqual(preset.read_bytes(), original_preset)
            self.assertTrue(preset.with_name(preset.name + ".bak").is_file())
            one, two = (DATA / f"rolls/ROLL{i:04d}.DNG" for i in (1, 8))
            inputs = {p:hashlib.sha256(p.read_bytes()).digest() for p in (one,two)}
            overrides = ("--preset", preset, "--lut", lut, "--grain-profile", grain)
            self.run_engine(one, out / "single.jpg", *overrides)
            self.run_engine(one, out / "arguments.jpg", *settings, "--color", ".2", "--grain-profile", str(grain))
            self.assertEqual(hashlib.sha256((out / "single.jpg").read_bytes()).digest(),
                             hashlib.sha256((out / "arguments.jpg").read_bytes()).digest())
            missing = out / "missing.DNG"
            result = cli("--batch", out, *overrides, "--", one, missing, two)
            self.assertEqual(result.returncode, 1)
            self.assertIn("Batch: 2/3 JPEGs saved", result.stdout)
            self.assertIn("read 3DS RAW DNG: io", result.stderr)
            for source, digest in inputs.items():
                self.assertEqual(hashlib.sha256(source.read_bytes()).digest(), digest)
                actual = out / (source.stem + ".JPG")
                self.run_engine(source, out / f"{source.stem}-single.jpg", *overrides)
                self.assertEqual(actual.read_bytes(), (out / f"{source.stem}-single.jpg").read_bytes())
            baseline = (out / "ROLL0001.JPG").read_bytes()
            duplicate = cli("--batch", out, *overrides, "--", one, one)
            self.assertIn("duplicate batch output", duplicate.stderr)
            existing = cli("--batch", out, *overrides, "--", one)
            self.assertIn("publish new JPEG: bad_state", existing.stderr)
            self.assertEqual((out / "ROLL0001.JPG").read_bytes(), baseline)
            nonpreset = out / "unrelated.F3DP"
            nonpreset.write_bytes(b"unrelated data")
            self.assertIn("save F3DP preset (destination): bad_state",
                          cli("--save-preset", nonpreset).stderr)
            self.assertEqual(nonpreset.read_bytes(), b"unrelated data")
            self.run_engine(one, out / "nope.jpg", "--preset", str(out / "absent.F3DP"),
                            error="read F3DP preset")
            self.run_engine(one, out / "nope.jpg", "--preset", str(nonpreset), error="corrupt")
            self.run_engine(one, out / "nope.jpg", "--preset", str(preset),
                            "--grain-profile", str(grain), error="preset requires --lut")
            self.run_engine(one, out / "nope.jpg", "--preset", str(preset),
                            "--grain-profile", str(grain), "--lut", "wrong.cube", error="does not match")
            self.assertFalse((out / "nope.jpg").exists())

    def test_batch_preview_is_matched_per_original(self):
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            one = DATA / "rolls/ROLL0001.DNG"
            two = DATA / "rolls/ROLL0002.DNG"
            previews = DATA / "previews"
            result = subprocess.run([ENGINE, "--batch", out, "--isp", "shot-wb", "--preview-dir",
                                     previews, "--", one, two], capture_output=True, text=True, timeout=90)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.count("paired preview (approx)"), 2)
            self.run_engine(two, out / "single.jpg", "--isp", "shot-wb",
                            "--match-preview", str(previews / "ROLL0002.F3Y"))
            self.assertEqual((out / "ROLL0002.JPG").read_bytes(), (out / "single.jpg").read_bytes())

    def test_invalid_inputs_cannot_publish_images(self):
        source = DATA / "rolls/ROLL0008.DNG"
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            jpeg = out / "invalid.jpg"
            bad = out / "bad.DNG"
            bad.write_bytes(source.read_bytes()[:80])
            self.run_engine(bad, jpeg, error="read 3DS RAW DNG")
            self.run_engine(source, jpeg, "--ev", "nan", error="Usage:")
            self.run_engine(source, jpeg, "--sharpness", "1.5", error="Usage:")
            self.run_engine(source, jpeg, "--color", "1.01", error="Usage:")
            self.run_engine(source, jpeg, "--curve-mid", "-2", error="Usage:")
            self.run_engine(source, jpeg, "--post-ev", "inf", error="Usage:")
            self.run_engine(source, jpeg, "--grain", ".5", error="Usage:")
            self.run_engine(source, jpeg, "--isp", "shot-wb", "--raw-profile", "sample",
                            error="Usage:")
            self.run_engine(source, jpeg, "--lut", str(out / "absent.cube"), error="load CUBE")
            self.assertFalse(jpeg.exists())


if __name__ == "__main__":
    unittest.main()
