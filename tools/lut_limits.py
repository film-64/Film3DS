"""Audit the production LUT sampler with the host-only observer."""
from pathlib import Path
import csv
import json
import subprocess
import sys
import numpy as np
from ev_grid import TICKS, require, sha, CONTRACT_MATRIX, HOST_GRID
from native_audit import audit

SOURCE='film-lut-limits/v1'
KEYS='index tick raw_mid post_mid saturation pixels low high clamp extend mapped_max zero max white clamp_and_max'.split()


def collect(folder,grid,out):
    require(SOURCE in CONTRACT_MATRIX,'missing observer contract')
    spec=json.loads((grid/'grid.json').read_text())
    cubes=list(map(Path,spec['cubes']))
    require(cubes and all(sha(p)==spec['cubes'][str(p)] for p in cubes),'LUT mismatch')
    out.mkdir(exist_ok=True,parents=True)
    stable=[f['stage'] for f in audit(folder)['frames'] if f['stable']]
    require(stable,'no stable captures')
    with (out/'limits.csv.part').open('w') as file:
        writer=csv.writer(file)
        writer.writerow(['frame','look',*KEYS])
        for name in stable:
            path=folder/(name+'.dng')
            entry,=[r for r in spec['runs'] if r['trial']=='off' and r['frame']==name]
            require(sha(path)==entry['raw'] and sha(grid/entry['file'])==entry['digest'],'changed evidence')
            ref=np.load(grid/entry['file'],mmap_mode='r')
            data=subprocess.check_output([HOST_GRID.with_name('lut-limits'),SOURCE,path,*cubes],text=True)
            rows=list(csv.reader(data.splitlines()))
            require(len(rows)==len(TICKS)*len(cubes)*15,'incomplete response')
            seen=set()
            for row in rows:
                i,t=map(int,row[:2])
                key=tuple(row[:5])
                require(key not in seen and len(row)==len(KEYS) and row[5]=='1200' and t in TICKS and 0<=i<len(cubes),'invalid case')
                seen.add(key)
                if row[2:5]==['0']*3:
                    rgb=ref[i+1,TICKS.index(t)].reshape(60,80,3)[::2,::2]
                    require(int(row[12])==(rgb==65535).any(-1).sum() and int(row[11])==(rgb==0).any(-1).sum(),'observer mismatch')
                writer.writerow([name,cubes[i].stem,*row])
            print(name,flush=True)
    (out/'limits.csv.part').replace(out/'limits.csv')


def summarize(out):
    groups={}
    frames=set()
    looks=set()
    cases=set()
    with (out/'limits.csv').open() as f:
        for row in csv.DictReader(f):
            frame,look=row['frame'],row['look']
            frames.add(frame)
            looks.add(look)
            tick=int(row['tick'])
            control=tuple(float(row[k]) for k in KEYS[2:5])
            case=(frame,look,tick,*control)
            require(case not in cases and tick in TICKS,'duplicate or invalid exposure')
            cases.add(case)
            counts=np.array([int(row[k]) for k in KEYS[5:]],dtype=np.int64)
            n,lo,hi,clamp,extend,mapped,zero,peak,white,both=counts
            require(n==1200 and all(0<=v<=n for v in counts) and
                    max(lo,hi)<=clamp+extend<=min(n,lo+hi) and
                    white<=peak and both<=min(peak,clamp),'invalid pixel accounting')
            for group in (look,'ALL'):
                key=(group,tick,*control)
                if key not in groups:
                    groups[key]=np.zeros_like(counts)
                groups[key]+=counts
    controls={(0.,0.,0.)}
    import itertools
    controls.update(itertools.product((-2.5,2.5),(-1,1),(-1,1)))
    for i in range(3):
        for sign in (-1,1):
            point=[0.]*3
            point[i]=sign*(2.5 if i==0 else 1)
            controls.add(tuple(point))
    require(frames and len(cases)==len(frames)*len(looks)*len(TICKS)*len(controls) and
            {c[3:] for c in cases}==controls,'incomplete matrix')
    with (out/'summary.csv').open('w') as f:
        w=csv.writer(f)
        w.writerow(['look','ev','raw_mid','post_mid','saturation','pixels']+
                   [k+'_pct' for k in KEYS[6:]]+['max_without_clamp_pct'])
        for key,counts in sorted(groups.items()):
            look,tick,*control=key
            n=counts[0]
            w.writerow([look,tick/12,*control,n,*np.round(counts[1:]*100/n,6),
                        round((counts[7]-counts[9])*100/n,6)])


if __name__=='__main__':
    folder,grid,out=map(Path,sys.argv[1:])
    collect(folder,grid,out)
    summarize(out)
