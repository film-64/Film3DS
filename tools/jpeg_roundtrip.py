"""Measure the actual darkroom encoder against its exact RGB24 input."""
import argparse
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

import numpy as np
from PIL import Image, JpegImagePlugin
from camera_runtime_contract import CONTRACT_MATRIX
from isp_fixture import fixture
from native_audit import audit
from offline_replay import require, sha

SOURCE = "film-jpeg-roundtrip/v1"


def errors(reference, decoded):
    require(reference.shape == decoded.shape and reference.ndim == 3 and
            reference.shape[-1] == 3 and reference.dtype == decoded.dtype == np.uint8,
            "RGB8 geometry or type mismatch")
    delta = decoded.astype(np.float64) - reference
    stats = {}
    for channel, values in zip("RGB", delta.transpose(2, 0, 1)):
        mag = np.abs(values)
        stats[channel] = dict(bias=float(values.mean()), mae=float(mag.mean()),
                              rmse=float(np.sqrt(np.mean(values**2))),
                              p99=int(np.percentile(mag, 99, method="higher")),
                              peak=int(mag.max()))
    return stats


def measure(folder, exe):
    require(SOURCE in CONTRACT_MATRIX, "unknown measurement source")
    evidence = audit(folder)
    require(evidence["input"] == "film-native-pair/v2", "expected I group")
    results = []
    excluded = []
    for f in evidence["frames"]:
        if not f["stable"] or not f["isp_stable"]:
            excluded.append(dict(stage=f["stage"], changed=f["changed"], isp_stable=f["isp_stable"]))
            continue
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            fixture(folder, f["stage"], root/"shot.dng", evidence=evidence)
            subprocess.run([exe, root, root/"result"], check=True, stdout=subprocess.DEVNULL)
            raw = root/"RGB24"
            jpg = root/"result/output.jpg"
            before = np.fromfile(raw, np.uint8).reshape(480, 640, 3)
            with Image.open(jpg) as im:
                require(im.format == "JPEG" and im.mode == "RGB" and im.size == (640,480)
                        and JpegImagePlugin.get_sampling(im) == 0, "unexpected darkroom output")
                decoded = np.asarray(im)
            results.append(dict(stage=f["stage"], original=f["raw_sha"], rgb=sha(raw),
                                jpeg=sha(jpg), errors=errors(before, decoded)))
    require(bool(results), "no matched stable pairs")
    return dict(source=SOURCE, binary=sha(exe), units="8-bit RGB, decoded minus input",
                pixels_per_frame=640*480, frames=results, excluded=excluded)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder",type=Path)
    parser.add_argument("report",type=Path)
    args = parser.parse_args()
    report = measure(args.folder, Path(__file__).resolve().parents[1]/"build/isp-replay")
    with args.report.open("x") as out:
        json.dump(report, out, indent=2, allow_nan=False)
