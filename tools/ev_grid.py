"""Exercise legal recipe values and separate beyond-range linear input stresses."""
import argparse
import json
import subprocess
from pathlib import Path

import numpy as np
from native_audit import run, REPLAY
from ae_report import raw_stats
from offline_replay import CONTRACT_MATRIX, require, sha, HOST

SOURCE = 'film-ev-grid/v1'
HOST_GRID = HOST.with_name('ev-grid')
TICKS = CONTRACT_MATRIX[SOURCE]['ticks']


def render(path, cubes, wb, ccm, source=SOURCE):
    require(source==SOURCE and source in CONTRACT_MATRIX and cubes,'invalid EV entry')
    params = np.array([0,0,0,0,*wb,ccm],dtype='f4')
    data = subprocess.check_output([HOST_GRID,source,path,'range',*cubes],input=params.tobytes())
    scene = np.frombuffer(data,'f4',14400).reshape(4800,3)
    require(np.isfinite(scene).all(),'nonfinite scene')
    return np.frombuffer(data,'u2',offset=scene.nbytes).reshape(len(cubes)+1,len(TICKS),4800,3)


def sweep(folder,out,cubes,extra):
    report = run(folder)
    require(report['input']!=REPLAY and len(cubes)==len(set(map(sha,cubes)))>0,'duplicate or missing LUT')
    out.mkdir(exist_ok=True,parents=True)
    manifest = out/'grid.json'
    require(not manifest.exists(),'use a new directory')
    spec = dict(source=SOURCE,host=sha(HOST_GRID),ticks=TICKS,cubes={str(p):sha(p) for p in cubes},runs=[])
    jobs = [(folder/(f['stage']+'.dng'),f['pre'],f['stable']) for f in report['frames']]
    jobs += [(p,None,None) for p in extra]
    require(len(set(p.stem for p,_,_ in jobs))==len(jobs),'duplicate frame')
    for path,r,stable in jobs:
        raw_stats(path)
        for mode in (['off','ccm','awb','awb_ccm'] if r else ['off','ccm']):
            wb = [1,1,1] if not mode.startswith('awb') else [r['A34E']/r['A34F'],1,r['A350']/r['A34F']]
            rgb = render(path,cubes,wb,int('ccm' in mode))
            file = out/f'{path.stem}.{mode}.npy'
            np.save(file,rgb)
            spec['runs'].append(dict(frame=path.stem,raw=sha(path),stable=stable,trial=mode,
                                     wb=wb,file=file.name,digest=sha(file)))
        print(path.stem,flush=True)
    manifest.write_text(json.dumps(spec,indent=2))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('out',type=Path)
    parser.add_argument('--extra',nargs='*',type=Path,default=[])
    parser.add_argument('--cubes',nargs='+',type=Path,required=True)
    sweep(**vars(parser.parse_args()))
