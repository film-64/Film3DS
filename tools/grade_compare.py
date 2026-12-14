"""Paired original/fixed production grades. Refuse mixed inputs, binaries or missing cells."""
import csv
import json
import subprocess
from pathlib import Path
from collections import defaultdict
import argparse
import numpy as np
from offline_replay import sha,require
from ev_grid import SOURCE,TICKS


def full(before,after,folder):
    old=json.loads((before/'grid.json').read_text())
    old_host=before/'ev-grid.before'
    host=before.parent/'ev-grid'
    require(sha(old_host)==old['host']!=sha(host),'stale comparison binaries')
    cubes=list(map(Path,old['cubes']))
    require(all(sha(c)==old['cubes'][str(c)] for c in cubes),'LUT changed')
    with (after/'full.csv').open('w') as f:
        w=csv.writer(f)
        w.writerow('frame look ev old_max new_max old_white new_white mean_abs_RGB16 max_abs_RGB16'.split())
        for r in old['runs']:
            if not r['stable'] or r['trial']!='off':
                continue
            raw=folder/(r['frame']+'.dng')
            require(sha(raw)==r['raw'],'raw changed')
            images=[]
            for binary in (old_host,host):
                data=subprocess.check_output([binary,'film-offline-looks/v1',raw,'looks',*cubes])
                images.append(np.frombuffer(data,'u2').reshape(len(cubes)+1,3,480,640,3))
            for i,name in enumerate(['neutral']+[c.stem for c in cubes]):
                for j,ev in enumerate((-2,0,2)):
                    a,b=[x[i,j] for x in images]
                    diff=np.abs(a.astype(np.int32)-b)
                    w.writerow([r['frame'],name,ev,*[(x==65535).any(-1).mean() for x in (a,b)],
                                *[(x==65535).all(-1).mean() for x in (a,b)],diff.mean(),diff.max()])
            print(r['frame'],flush=True)


def compare(before,after):
    a,b=[json.loads((p/'grid.json').read_text()) for p in (before,after)]
    require(a['source']==b['source']==SOURCE and a['host']!=b['host'] and
            a['ticks']==b['ticks']==list(TICKS) and a['cubes']==b['cubes'],'run metadata mismatch')
    def identity(m):
        return [{k:v for k,v in r.items() if k!='digest'} for r in m['runs']]
    require(identity(a)==identity(b),'capture mismatch')
    for file,keys,metrics,factor in [
        ('levels','look','any_zero any_max single_max white mean_L mean_chroma',len(a['cubes'])+1),
        ('pairs','left right','mean_de00 below2',len(a['cubes'])*(len(a['cubes'])+1)//2)]:
        names=metrics.split()
        by=defaultdict(list)
        with (before/(file+'.csv')).open() as first,(after/(file+'.csv')).open() as second:
            count=0
            for x,y in zip(csv.DictReader(first),csv.DictReader(second),strict=True):
                require(all(x[k]==y[k] for k in ('frame stable trial ev stress ui '+keys).split()),'mismatched row')
                count+=1
                if x['stable']!='True':continue
                values=[float(row[n]) for n in names for row in (x,y)]
                key=(x['trial'],float(x['ev']))
                by[key+tuple(x[n] for n in keys.split())].append(values)
                if 'neutral' not in (x[n] for n in keys.split()):
                    by[key+tuple('ALL' for n in keys.split())].append(values)
            require(count==len(a['runs'])*len(TICKS)*factor,'missing cells')
        with (after/(file+'-comparison.csv')).open('w') as out:
            w=csv.writer(out)
            w.writerow(['trial','ev',*keys.split(),'count',*[n+suffix for n in names for suffix in ('_before','_after')]])
            for k,values in sorted(by.items()):
                w.writerow([*k,len(values),*np.mean(values,axis=0)])


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('before',type=Path)
    p.add_argument('after',type=Path)
    p.add_argument('--full',type=Path)
    args=p.parse_args()
    if args.full:full(args.before,args.after,args.full)
    else:compare(args.before,args.after)
