#!/usr/bin/env python3
"""Item 62: gate offline darkroom quality against a frozen, independent reference."""
import argparse
import csv
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import TemporaryDirectory

import numpy as np
from PIL import Image, JpegImagePlugin

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "datasets/darkroom-engine/dev-fixtures"
BASELINE = ROOT / "tests/fixtures/darkroom-roll0008.json"
SHAPE = (480, 640, 3)
STAGES = {"scene": ("=f4", 2e-6), "RGB16": ("=u2", 1.0), "RGB24": ("u1", 1.0)}
JPEG_LIMITS = {
    "archive": {"mae": 0.25, "p99": 2, "peak": 8},
    "encoder_roundtrip": {"mae": 1.0, "p99": 4, "peak": 8},
}
ROLLS = [f"ROLL{i:04d}" for i in range(1, 9)]


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_fixtures(directory):
    seen = set()
    for line in (directory / "SHA256SUMS").read_text(encoding="utf-8").splitlines():
        match = re.fullmatch(r"([0-9a-f]{64})  \./(.+)", line)
        require(match, f"malformed SHA256SUMS line: {line!r}")
        digest, name = match.groups()
        part = Path(name)
        path = directory / part
        require(not part.is_absolute() and ".." not in part.parts
                and path.resolve().is_relative_to(directory.resolve()) and name not in seen,
                f"invalid or duplicate SHA256SUMS path: {name}")
        require(sha(path) == digest, f"fixture SHA-256 mismatch: {name}")
        seen.add(name)
    needed = {f"data/rolls/{roll}.DNG" for roll in ROLLS}
    needed.add("data/native-replay/ROLL0008/output.jpg")
    require(needed <= seen, "fixture checksum inventory is incomplete")
    return len(seen)


def run(exe, *args, env=None):
    return subprocess.run([ROOT / "build" / exe, *args], cwd=ROOT, env=env,
                          capture_output=True, text=True, timeout=90)


def replay(root, source, *, positive):
    src, dst = root / "in", root / "out"
    src.mkdir(parents=True)
    shutil.copyfile(source, src / "shot.dng")
    result = run("isp-replay", src, dst)
    detail = f"{root.name}: exit={result.returncode}: {result.stdout}{result.stderr}".strip()
    if positive:
        require(result.returncode == 0, detail)
        with (dst / "stages.csv").open(newline="") as file:
            rows = list(csv.reader(file))
        # Host replay writes then re-reads its own values; these zeroes are not a baseline.
        require(rows == [["stage", "values", "changed", "max_abs"]]
                + [[name, str(np.prod(SHAPE)), "0", "0"] for name in STAGES]
                + [["JPEG", "0", "0", "0"]], f"{root.name}: incomplete replay")
    else:
        require(result.returncode == 1 and result.stdout.strip() == "WB+CCM: bad_state", detail)
        with (dst / "stages.csv").open(newline="") as file:
            require(list(csv.reader(file)) == [["WB+CCM", "0", "0", "6"]],
                    f"{root.name}: rejected at unexpected stage")
        require(not (dst / "output.jpg").exists()
                and not any((src / name).exists() for name in STAGES),
                f"{root.name}: rejected input produced an image or stage data")
    require(sha(source) == sha(src / "shot.dng"), f"{root.name}: input was modified")
    return src, dst


def read_stage(path, dtype):
    result = np.fromfile(path, dtype=dtype)
    require(result.size == np.prod(SHAPE) and path.stat().st_size == result.nbytes,
            f"{path.name}: invalid stage size")
    require(np.isfinite(result).all(), f"{path.name}: non-finite stage")
    return result.reshape(SHAPE)


def signature(values):
    # 12 x 16 spatial tiles, with a separate mean per channel and full-frame extrema.
    # Use float64 for sums and a native-endian loader for the C replay's stage files.
    h, w, _ = values.shape
    tiles = values.reshape(h // 40, 40, w // 40, 40, 3)
    summary = np.concatenate((tiles.mean(axis=(1, 3), dtype=np.float64).ravel(),
                              values.min(axis=(0, 1)), values.max(axis=(0, 1))))
    return summary


def stage_error(name, current, baseline, limit):
    expected = np.asarray(baseline, dtype=np.float64)
    require(current.shape == expected.shape and np.isfinite(expected).all(),
            f"{name}: invalid frozen signature")
    error = float(np.abs(current - expected).max())
    require(error <= limit, f"{name}: stage regression (max signature delta {error:.9g} > {limit})")
    return error


def read_jpeg(path):
    with Image.open(path) as image:
        require((image.format, image.mode, image.size, JpegImagePlugin.get_sampling(image))
                == ("JPEG", "RGB", (640, 480), 0), f"{path.name}: expected 640x480 RGB JPEG 4:4:4")
        return np.array(image)


def jpeg_error(label, expected, current):
    difference = np.abs(current.astype(np.int16) - expected.astype(np.int16))
    metrics = {}
    for channel, values in zip("RGB", difference.transpose(2, 0, 1)):
        stats = {"mae": float(values.mean()),
                 "p99": int(np.percentile(values, 99, method="higher")),
                 "peak": int(values.max())}
        for key, bound in JPEG_LIMITS[label].items():
            require(stats[key] <= bound,
                    f"JPEG {label}/{channel} {key}: {stats[key]:.6g} > {bound}")
        metrics[channel] = stats
    return metrics


def check_looks(photo, work):
    # Small identity and nonlinear RGB CUBEs; blue outermost, red innermost.
    looks = []
    for name, levels, transform in (
        ("identity", 2, lambda r, g, b: (r, g, b)),
        ("nonlinear", 3, lambda r, g, b: (r * g, g * b, b * r)),
    ):
        path = work / f"{name}.cube"
        grid = [i / (levels - 1) for i in range(levels)]
        rows = [f"{a} {d} {c}\n" for b in grid for g in grid for r in grid
                for a, d, c in [transform(r, g, b)]]
        path.write_text(f"LUT_3D_SIZE {levels}\n" + "".join(rows), encoding="ascii")
        looks.append(path)
    env = os.environ.copy()
    env.pop("FILM_TEST_NR", None)
    env["FILM_TEST_FULL"] = "1"
    results = {}
    for case in ("default", "denoise_75"):
        if case != "default":
            env["FILM_TEST_NR"] = "1"
        replay_result = run("scene-replay", photo, *looks, env=env)
        require(replay_result.returncode == 0,
                f"{case} LUT replay: {replay_result.stdout}{replay_result.stderr}")
        rows = list(csv.reader(io.StringIO(replay_result.stdout)))
        require(len(rows) == len(looks), f"{case}: incomplete LUT replay")
        results[case] = {}
        for i, row in enumerate(rows):
            require(len(row) == 6 and row[1] == str(i), f"{case}: unexpected LUT output")
            _, _, ev, unmetered, metered, peak = row
            require(np.isfinite([float(ev), float(unmetered), float(metered)]).all(),
                    f"{case}/{looks[i].stem}: non-finite LUT output")
            require(0 <= int(peak) <= 2, f"{case}/{looks[i].stem}: baked curve differs by {peak} codes")
            results[case][looks[i].stem] = {"curve_cache_peak_rgb16": int(peak),
                                            "full_resolution_parity": True}
    return results


def verify(report, fixtures, work, *, strict):
    report["checked_files"] = verify_fixtures(fixtures)
    baseline = json.loads(BASELINE.read_text(encoding="utf-8"))
    require(baseline["schema"] == "film-darkroom-reference/v1", "unknown reference schema")
    report["reference_revision"] = baseline["source_revision"]
    rolls = fixtures / "data/rolls"
    originals = {roll: sha(rolls / (roll + ".DNG")) for roll in ROLLS}
    positive = rolls / "ROLL0008.DNG"
    archived = fixtures / "data/native-replay/ROLL0008/output.jpg"
    require(originals["ROLL0008"] == baseline["dng_sha256"]
            and sha(archived) == baseline["archived_jpeg_sha256"],
            "frozen DNG/JPEG identity does not match independent stage reference")
    src, dst = replay(work / "ROLL0008", positive, positive=True)
    again, again_out = replay(work / "repeat", positive, positive=True)
    report["stage_limits"] = {name: limit for name, (_, limit) in STAGES.items()}
    report["stages"] = {}
    for name, (dtype, limit) in STAGES.items():
        digest = sha(src / name)
        require(digest == sha(again / name), f"{name}: same-host replay is not deterministic")
        stage = read_stage(src / name, dtype)
        ref = baseline["stages"][name]
        # Canonical hashes are diagnostic across architectures, optionally exact.
        matching_hash = digest == ref["sha256_little_endian"]
        if strict:
            require(matching_hash, f"{name}: frozen stage hash differs")
        report["stages"][name] = {
            "sha256": digest, "canonical_hash_match": matching_hash,
            "max_signature_delta": stage_error(name, signature(stage), ref["signature"], limit),
        }
    jpeg = dst / "output.jpg"
    require(sha(jpeg) == sha(again_out / jpeg.name), "same-host JPEG is not deterministic")
    require(not strict or sha(jpeg) == baseline["archived_jpeg_sha256"], "frozen JPEG hash differs")
    pixels = read_jpeg(jpeg)
    report["jpeg"] = {"sha256": sha(jpeg), "limits": JPEG_LIMITS,
                      "archive": jpeg_error("archive", read_jpeg(archived), pixels),
                      "encoder_roundtrip": jpeg_error("encoder_roundtrip",
                                                      read_stage(src / "RGB24", "u1"), pixels)}
    report["missing_ccm_rejected"] = []
    for roll in ROLLS[:-1]:
        replay(work / roll, rolls / (roll + ".DNG"), positive=False)
        report["missing_ccm_rejected"].append(roll)
    report["lut_parity"] = check_looks(positive, work)
    require(all(sha(rolls / (roll + ".DNG")) == digest for roll, digest in originals.items()),
            "a source DNG was modified")
    synthetic = run("raw-darkroom-test")
    require(synthetic.returncode == 0, f"synthetic RAW checks: {synthetic.stdout}{synthetic.stderr}")
    report["synthetic_raw"] = synthetic.stdout.splitlines()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fixtures", type=Path, default=FIXTURES)
    parser.add_argument("--report", type=Path, default=ROOT / "build/darkroom-regression.json")
    parser.add_argument("--strict-hashes", action="store_true",
                        help="require exact canonical stage and archived JPEG bytes")
    args = parser.parse_args()
    report = {"schema": "film-darkroom-regression/v1", "passed": False}
    try:
        with TemporaryDirectory(prefix="f3reg-") as tmp:
            verify(report, args.fixtures.resolve(), Path(tmp), strict=args.strict_hashes)
        report["passed"] = True
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        report["error"] = str(error)
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    if report["passed"]:
        print(f"PASS darkroom: 1 native positive, 7 missing-CCM negatives, 4 LUT replays, synthetic RAW; {args.report}")
    else:
        print(f"FAIL darkroom: {report['error']}; {args.report}")
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
