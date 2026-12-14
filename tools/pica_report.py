"""Read-only comparison of one PICA lab run. Times in microseconds."""
import csv
import json
import sys
from pathlib import Path
from statistics import median
import numpy as np
from camera_runtime_contract import CONTRACT_MATRIX

SOURCE = 'film-pica-report/v1'
MODES = ('copy ev_plus ev_minus wb ccm fused vram bounce batch_full batch_dirty '
         'grain3 grain_split raw_curve post_curve atlas17 atlas33 atlas_hdr '
         'stack17 stack33 stack_sqrt').split()
INPUTS = ('stress', 'preview', 'full')


def quality(a, b):
    delta = np.abs(a.astype(np.int16) - b)
    border = np.zeros(a.shape[:2], dtype=bool)
    for axis, step in enumerate((120, 160)):
        for i in range(step, a.shape[axis], step):
            np.swapaxes(border, 0, axis)[i-1:i+1] = True
    seam = float(delta[border].mean()) if border.any() else 0.
    mae, peak, p99 = float(delta.mean()), int(delta.max()), float(np.percentile(delta, 99))
    clip = ((a == 255) != (b == 255)).sum(axis=(0, 1)).tolist()
    return dict(mae=mae, peak=peak, p99=p99, seam=seam, changed_white=clip,
                passed=mae <= 1 and peak <= 12 and p99 <= 4 and seam <= 1)


def checksum(buf):
    h = 1
    for x in buf:
        h = (33*h+x) & 0xffffffff
    return h


def compare(root, rows, mode, kind):
    pairs = [r for r in rows if r['mode']==mode and r['input']==kind]
    n = 4 if kind=='full' else 1
    if sorted(int(r['rep']) for r in pairs) != [0,1,2]:
        raise ValueError('missing or duplicate repetitions')
    if any(int(r['status']) or int(r['tiles']) != n*n for r in pairs):
        raise ValueError('failed or incomplete tiles')
    raw = (root/f'{mode}_{kind}.rgb').read_bytes()
    tiles = np.frombuffer(raw, np.uint8).reshape(n,n,3,120,160,3)
    images = tiles.transpose(2,0,3,1,4,5).reshape(3,n*120,n*160,3)
    for i in range(3):
        if {int(r[f'hash{i}']) for r in pairs} != {checksum(tiles[:,:,i].tobytes())}:
            raise ValueError('unstable output or damaged sample')
    fast, gpu = [quality(images[0], im) for im in images[1:]]
    timing = {k:median(int(r[k]) for r in pairs) for k in
              'init bake upload exact fast wall pack flush submit transfer wait layout draws updates reads linear vram work'.split()}
    if any(int(r[k])<=0 for r in pairs for k in ('wall','exact','fast','reads','draws')):
        raise ValueError('invalid measurement')
    cpu = min(timing['exact'],timing['fast']) if fast['passed'] else timing['exact']
    cold = min(timing['exact'],timing['fast']+timing['bake']) if fast['passed'] else timing['exact']
    return dict(gpu=gpu, table=fast, timing=timing, warm_ratio=cpu/timing['wall'],
                cold_ratio=cold/sum(timing[k] for k in ('wall','init','bake','upload')))


def report(root, source=SOURCE):
    if source != SOURCE or source not in CONTRACT_MATRIX:
        raise ValueError('unregistered source')
    with (root/'pica.csv').open() as f:
        rows = list(csv.DictReader(f))
    if any(r.get('mode') not in MODES or r.get('input') not in INPUTS for r in rows):
        raise ValueError('unknown case')
    result = {}
    for mode in MODES:
        tests = {}
        for kind in INPUTS:
            try:
                tests[kind] = compare(root,rows,mode,kind)
            except (KeyError,ValueError,TypeError,OSError) as exc:
                tests[kind] = {'excluded':str(exc)}
        result[mode] = tests
    valid = (root/'input.dng').is_file() and (root/'input.dng').stat().st_size>0
    eligible = [m for m in MODES if valid and all(r.get('gpu',{}).get('passed') for r in result[m].values())]
    wins = {k:[m for m in eligible if m!='copy' and all(result[m][i][k+'_ratio']>1 for i in INPUTS[1:])]
            for k in ('warm','cold')}
    return dict(source=source, original_present=valid, cases=result, faster= wins)


if __name__=='__main__':
    print(json.dumps(report(Path(sys.argv[1])),indent=2))
