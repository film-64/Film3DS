"""Report exact RGB16 endpoints and paired colour changes for every exposure."""
import csv
import itertools
import json
from pathlib import Path
import sys
import colour
import numpy as np
from ev_grid import TICKS, SOURCE, require, sha


def endpoints(rgb):
    low = (rgb==0).sum(-1)
    high = (rgb==65535).sum(-1)
    return np.stack([(low>0).mean(-1),(high>0).mean(-1),(low==1).mean(-1),
                     (high==1).mean(-1),(low==3).mean(-1),(high==3).mean(-1),
                     (rgb.max(-1)<=257).mean(-1),(rgb.min(-1)>=65278).mean(-1)],-1)


def report(folder):
    meta = json.loads((folder/'grid.json').read_text())
    require(meta['source']==SOURCE and tuple(meta['ticks'])==TICKS,'wrong EV contract')
    names = ['neutral']+[Path(p).stem for p in meta['cubes']]
    combos = list(itertools.combinations(range(len(names)),2))
    left,right = np.asarray(combos).T
    require(meta['runs'] and len({(r['frame'],r['trial']) for r in meta['runs']})==len(meta['runs']),
            'empty or duplicate runs')
    with (folder/'levels.csv').open('w') as lf,(folder/'pairs.csv').open('w') as pf:
        levels,pairs = csv.writer(lf),csv.writer(pf)
        keys = ['frame','stable','trial','ev','stress','ui']
        levels.writerow(keys+'look any_zero any_max single_zero single_max black white near_black near_white mean_L mean_chroma delta_E00_vs_EV0'.split())
        pairs.writerow(keys+'left right mean_de00 below2'.split())
        for row in meta['runs']:
            path = folder/row['file']
            require(sha(path)==row['digest'],'grid hash mismatch')
            rgb = np.load(path,allow_pickle=False)
            require(rgb.shape==(len(names),len(TICKS),4800,3) and rgb.dtype==np.uint16,'incomplete grid')
            limits = endpoints(rgb)
            # One fixed sample per 4x4 block on the shared 80x60 grid, identical for every trial.
            grid = rgb.reshape(len(names),len(TICKS),60,80,3)[:,:,1::4,2::4].reshape(len(names),len(TICKS),300,3)
            lab = colour.XYZ_to_Lab(colour.sRGB_to_XYZ(grid.astype(float)/65535))
            shift = colour.delta_E(lab,lab[:,TICKS.index(0):TICKS.index(0)+1],method='CIE 2000').mean(-1)
            light = lab[...,0].mean(-1)
            chroma = np.linalg.norm(lab[...,1:],axis=-1).mean(-1)
            for k,tick in enumerate(TICKS):
                prefix = [row['frame'],row['stable'],row['trial'],tick/12,abs(tick)>48,tick%4==0 and abs(tick)<=48]
                for i,name in enumerate(names):
                    levels.writerow(prefix+[name,*limits[i,k],light[i,k],chroma[i,k],shift[i,k]])
                de = colour.delta_E(lab[left,k],lab[right,k],method='CIE 2000')
                for (i,j),avg,below in zip(combos,de.mean(-1),(de<2).mean(-1)):
                    pairs.writerow(prefix+[names[i],names[j],avg,below])
    print(len(meta['runs'])*len(TICKS),len(names),len(combos))


if __name__=='__main__':
    report(Path(sys.argv[1]))
