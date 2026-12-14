"""Host-only trials. Run from repository root with ordered cube paths."""
import sys
import json
import subprocess
from pathlib import Path
import numpy as np
from offline_replay import HOST, CONTRACT_MATRIX, captures, raw_plane, require, sha

SOURCE = 'film-offline-isp/v1'
OUT = Path('build/isp')


def inputs():
    archive = Path('build/archive5')
    d, = archive.glob('*_D')
    f, = [p for p in archive.glob('*_F') if list(p.glob('F_scene*.dng'))]
    yield from captures(d, ['D_step_%+d'%j for j in range(-3,4)], 20)
    yield from captures(f, [f'F_scene_{i}_level_{j}' for i in range(4) for j in (0,-1,-2)], 40)
    yield Path('build/offline-input/ROLL0138.DNG'), None


def fit(means):
    # Hold out +3, which changes core gain at fixed integration.
    slope, black = np.polyfit(np.exp2(np.arange(-3,3)), means[:6], 1)
    require(np.all(slope>0) and np.all((black>=0)&(black<=128)), 'invalid D fit')
    return black, np.log2((means[6]-black)/(8*slope))


def variants(black, meta):
    unit = np.ones(3)
    gains = {'black':unit}
    yield 'off', [0]*4, unit, 0
    yield 'ccm', [0]*4, unit, 1
    if meta:
        r = meta['pre']
        a = np.array([r['A34E'],r['A34F'],r['A350']])/r['A34F']
        g = (r['32D6']+r['32D8'])/2
        b = np.array([r['32D4']/g,1,r['32DA']/g])
        if np.any(a!=1) or np.any(b!=1):
            gains.update(awb=a, ifp=b, double=a*b, inverse=1/a)
    for name, wb in gains.items():
        for flag in (0,1):
            yield name+('_ccm' if flag else ''), black, wb, flag


def render(path, cubes, black, wb, flag):
    params = np.array([*black,*wb,flag],dtype='f4')
    data = subprocess.check_output([HOST,SOURCE,path,'grid',*cubes],input=params.tobytes())
    scene = np.frombuffer(data,'f4',14400).reshape(4800,3)
    require(np.isfinite(scene).all(), 'nonfinite RGB')
    rgb = np.frombuffer(data,'u2',offset=scene.nbytes).reshape(len(cubes)+1,3,4800,3)
    return scene, rgb


def main(cubes):
    require(SOURCE in CONTRACT_MATRIX and cubes and len(set(cubes))==len(cubes),'invalid run')
    OUT.mkdir(parents=True,exist_ok=True)
    files = list(inputs())
    planes = [raw_plane(p).reshape(240,2,320,2) for p,_ in files]
    means = np.array([a.mean(axis=(0,2)).flatten() for a in planes])
    black, residual = fit(means)
    manifest = dict(source=SOURCE,host=sha(HOST),cubes={str(p):sha(p) for p in cubes},
                    black=black.tolist(),holdout_ev=residual.tolist(),frames={})
    for (path,meta),mu,plane in zip(files,means,planes):
        entry = dict(registers=meta,mean=mu.tolist(),sha=sha(path),variants={},
                     below_black=float((plane.reshape(240,2,320,2)<=black.reshape(1,2,1,2)).mean()))
        manifest['frames'][path.stem] = entry
        for name,offset,wb,flag in variants(black,meta):
            scene,rgb = render(path,cubes,offset,wb,flag)
            entry['variants'][name] = dict(wb=wb.tolist(),negative=float((scene<0).any(1).mean()),
                                           over=float((scene>1).any(1).mean()))
            np.save(OUT/f'{path.stem}.{name}.npy',rgb)
        print(path.stem,flush=True)
    (OUT/'manifest.json').write_text(json.dumps(manifest,indent=2))


if __name__ == '__main__':
    main(list(map(Path,sys.argv[1:])))
