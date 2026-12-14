"""Run on a local copy of one debug/GPU/<run> directory. No device access."""
import csv
from pathlib import Path
from statistics import median
import sys

CASES = ("preview", "native", "scale150", "scale200", "grain", "mixed", "no_lut", "tev", "overlay", "hybrid")


def quality(root, case, width, height):
    header = f"P6\n{width} {height}\n255\n".encode()
    def read(side):
        data = (root / f"{case}_{side}.ppm").read_bytes()
        if not data.startswith(header) or len(data) != len(header) + width * height * 3:
            raise ValueError("invalid sample")
        return data[len(header):]
    cpu, gpu = read("cpu"), read("gpu")
    hist = [0] * 256
    seam = 0
    delta = bytearray(len(cpu))
    for i, (a, b) in enumerate(zip(cpu, gpu)):
        error = abs(a - b)
        hist[error] += 1
        delta[i] = min(255, error * 8)
        if error > seam:
            y, x = divmod(i // 3, width)
            if any(0 < p < size - 1 and p % 254 in (0, 253)
                   for p, size in ((x, width), (y, height))):
                seam = error
    (root / f"{case}_diff8.ppm").write_bytes(header + delta)
    n = len(cpu)
    p99 = next(i for i in range(256) if sum(hist[:i+1])*100 >= n*99)
    return dict(mae=round(sum(i*c for i,c in enumerate(hist))/n, 3),
                p99=p99, peak=max(i for i,c in enumerate(hist) if c), seam_peak=seam)


def summarize(root, rows, case):
    lookup = {(r["pair"], r["backend"]):r for r in rows if r["case"] == case and r["status"] == "ok"}
    pairs = []
    for num in "123":
        c, g = (lookup.get((num, side)) for side in ("cpu","gpu"))
        if c and g and all(c[k] == g[k] for k in ("id","width","height","lut_strength","look_index","grain_kind","calibration")):
            if min(int(r[k]) for r in (c,g) for k in ("render_us","output_us")) > 0:
                pairs.append((c,g))
    result = dict(case=case, pairs=len(pairs))
    if len(pairs) != 3:
        return result
    for key in ("render_us","output_us"):
        result[key[:-3]+"_speedup"] = round(median(int(c[key])/int(g[key]) for c,g in pairs),3)
        result[key[:-3]+"_saved_ms"] = median(int(c[key])-int(g[key]) for c,g in pairs)/1000
    if all(g["partitioned"] == "0" for c,g in pairs):
        # Wall intervals include synchronization. They are not pure GPU kernel time.
        for name, fields in (("transfer_wait_layout_ms", ("upload_us","transfer_us","wait_us","layout_us")),
                             ("prep_submit_ms", ("prep_us","submit_us"))):
            result[name] = median(sum(int(g[k]) for k in fields) for c,g in pairs)/1000
    if case=="hybrid":
        result["hybrid_cpu_ms"]=median(int(g["hybrid_cpu_us"]) for c,g in pairs)/1000
    c,g = pairs[-1]
    if c["sample"] == g["sample"] == "1":
        try:
            result.update(quality(root,case,int(g["width"]),int(g["height"])))
        except (ValueError,OSError) as e:
            result["sample_error"] = str(e)
    return result


if __name__ == "__main__":
    root = Path(sys.argv[1])
    with (root/"timing.csv").open() as f:
        rows = list(csv.DictReader(f))
    results = [summarize(root,rows,k) for k in CASES]
    writer = csv.DictWriter(sys.stdout, dict.fromkeys(k for r in results for k in r))
    writer.writeheader()
    writer.writerows(results)
