"""Run the actual headless engine on the data branch's originals."""
import hashlib
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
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
