"""Analyse an explicit local copy. Original device samples stay untouched."""
import argparse
import csv
import json
from pathlib import Path
import numpy as np
from PIL import Image
from camera_runtime_contract import CONTRACT_MATRIX
from gpu_cost_report import summarize, CASES

SOURCE = "film-render-lab-report/v1"
PROFILES = ("identity","arm0","arm1","arm2","norm0","norm1","norm2")
LOOKS = "base minus plus raw post both look fuji tri untagged stack knee wb b17 b33 shape17 bright clamped extended".split()


def analyse(root):
    if SOURCE not in CONTRACT_MATRIX:
        raise ValueError("unknown diagnostic")
    result = {"source": SOURCE, "profiles": {}, "missing": []}
    if (root/"timing.csv").exists():
        with (root/"timing.csv").open() as f:
            times = list(csv.DictReader(f))
        result["gpu"] = [summarize(root,times,k) for k in CASES]
    if (root/"ramp.csv").exists():
        x = np.loadtxt(root/"ramp.csv", delimiter=",", skiprows=1)
        if x.shape == (258,5) and np.isfinite(x).all():
            v = x[:,0]
            log = np.where(v<.000889,8.799461*v+.092864,.245281*np.log10(5.555556*v+.064829)+.384316)
            result["ramp"] = dict(monotone=bool((np.diff(x[:,:4],axis=0)>=0).all()),
                                  flog2_max=float(abs(log-x[:,3]).max()),
                                  roundtrip_max=float(abs(v-x[:,4]).max()))
    if not (root/"color.csv").exists():
        result["missing"].append("color.csv")
        return result
    with (root/"color.csv").open() as f:
        rows=list(csv.DictReader(f))
    if len({r["raw_crc"] for r in rows})!=1:
        raise ValueError("mixed or absent RAW inputs")
    result["raw_crc"]=rows[0]["raw_crc"]
    result["dng_verified"]=all(r["dng"]=="ok" for r in rows) and (root/"input.dng").is_file()
    for profile in PROFILES:
        images={}
        stats=result["profiles"][profile]={}
        for case in LOOKS:
            matches=[r for r in rows if r["case"]==case and r["profile"]==profile]
            if len(matches)!=1 or matches[0]["status"]!="ok":
                result["missing"].append([profile,case])
                continue
            r=matches[0]
            try:
                with Image.open(root/f"{profile}_{case}.ppm") as im:
                    if im.size!=(int(r["width"]),int(r["height"])) or im.mode!="RGB":
                        raise ValueError("dimensions")
                    a=np.asarray(im,dtype=float)
            except (ValueError,OSError):
                result["missing"].append([profile,case])
                continue
            images[case]=a
            stats[case]=dict(mean=float(a.mean()),low=float((a==0).mean()),high=float((a==255).mean()),
                             grade_us=int(r["grade_us"]),bake_us=int(r["bake_us"]),lut_crc=r["lut_crc"])
        for case,ref in [("tri","fuji"),("untagged","fuji"),("b17","fuji"),("b33","fuji"),
                         ("shape17","fuji"),("clamped","bright"),("extended","bright"),("stack","fuji"),("knee","stack"),("both","base"),
                         ("raw","base"),("post","base"),("wb","base")]:
            if case not in images or ref not in images or stats[case]["lut_crc"]!=stats[ref]["lut_crc"]:
                continue
            delta=abs(images[case]-images[ref])
            stats[case].update(reference=ref,mae=float(delta.mean()),p99=float(np.percentile(delta,99)),
                               max_delta=int(delta.max()))
        if all(k in images for k in ("minus","base","plus")):
            stats["base"]["ev_order"]=stats["minus"]["mean"]<stats["base"]["mean"]<stats["plus"]["mean"]
    return result


if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("root",type=Path)
    args=p.parse_args()
    print(json.dumps(analyse(args.root),indent=2))
