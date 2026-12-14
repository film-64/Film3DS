"""Compare registered RGB16 samples before and after a pipeline change."""
import csv
import json
import sys
from pathlib import Path
import numpy as np
import colour
from ev_grid import require,sha,TICKS


def compare(before,after):
    a,b=[json.loads((p/'grid.json').read_text()) for p in (before,after)]
    require(a['host']!=b['host'] and a['cubes']==b['cubes'] and
            a['ticks']==b['ticks']==list(TICKS),'unmatched builds')
    looks=['neutral']+[Path(x).stem for x in a['cubes']]
    with (after/'changes.csv').open('w') as file:
        w=csv.writer(file)
        w.writerow('frame stable trial look ev mean_de00 p95_de00 delta_L abs_delta_L mean_ab_distance changed_fraction'.split())
        for u,v in zip(a['runs'],b['runs'],strict=True):
            require(all(u[k]==v[k] for k in ('frame','raw','trial','wb','stable','file')),'unmatched inputs')
            pair=[]
            for folder,r in [(before,u),(after,v)]:
                path = folder/r['file']
                require(sha(path)==r['digest'],'stale array')
                rgb=np.load(path,mmap_mode='r')
                grid=rgb.reshape(len(looks),len(TICKS),60,80,3)[:,:,1::4,2::4].reshape(len(looks),len(TICKS),300,3)
                pair.append(colour.XYZ_to_Lab(colour.sRGB_to_XYZ(grid/65535.)))
            d=pair[1]-pair[0]
            de=colour.delta_E(*pair,method='CIE 2000')
            metrics=np.stack([de.mean(-1),np.percentile(de,95,axis=-1),d[...,0].mean(-1),
                              abs(d[...,0]).mean(-1),np.linalg.norm(d[...,1:],axis=-1).mean(-1),
                              (d!=0).any(-1).mean(-1)],axis=-1)
            for i,look in enumerate(looks):
                for k,tick in enumerate(TICKS):
                    w.writerow([u['frame'],u['stable'],u['trial'],look,tick/12,*metrics[i,k]])


if __name__=='__main__':
    compare(*map(Path,sys.argv[1:]))
