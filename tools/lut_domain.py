"""Compare equal CUBE coordinates, rendered display stimuli and natural RAW."""
import csv
from pathlib import Path
from itertools import combinations
import subprocess
import sys
import colour
import numpy as np


def compare(binary, media, pairs):
    files = sorted((media / 'luts').glob('*.cube'))
    if len(files) != 11:
        raise ValueError('Expected all 11 looks')
    raw = subprocess.check_output([binary, *files])
    dtype = np.dtype([('sample', 'f4', (4096, 3)), ('rgb', 'u2', (4096, 3))])
    data = np.frombuffer(raw, dtype)
    if len(data) != len(files) or not np.isfinite(data['sample']).all():
        raise ValueError('invalid grid')
    lab = colour.XYZ_to_Lab(colour.sRGB_to_XYZ(data['rgb'].astype(float)/65535))
    with pairs.open() as stream:
        natural = {(r['left'], r['right']): float(r['mean_de00_after'])
                   for r in csv.DictReader(stream) if r['trial'] == 'off' and float(r['ev']) == 0}
    out = csv.writer(sys.stdout)
    out.writerow(['left','right','table_mae','grid_de00','grid_p95','natural_ev0_de00'])
    for a, b in combinations(range(len(files)), 2):
        key = files[a].stem, files[b].stem
        distance = colour.delta_E(lab[a], lab[b], method='CIE 2000')
        out.writerow([*key, np.abs(data['sample'][a]-data['sample'][b]).mean(),
                      distance.mean(), np.percentile(distance,95), natural[key]])


if __name__ == '__main__':
    compare(*map(Path, sys.argv[1:]))
