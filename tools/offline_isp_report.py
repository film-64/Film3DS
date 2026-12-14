"""Summarize offline_isp renders. No assumption of pixel alignment between captures."""
import csv
import itertools
import json
from pathlib import Path
import colour
import numpy as np
from offline_isp import OUT, SOURCE, require


def gain_errors(frames, black):
    rows = []
    for group in range(4):
        shots = [frames[f'F_scene_{group}_level_{j}'] for j in (0,-1,-2)]
        meta = [s['registers'] for s in shots]
        stable = all(m['pre']['A21C']==m['last_preview_gain'] and
                     not set(m['changed']).intersection(m['pre']) for m in meta)
        require(len({tuple(m['pre'][k] for k in ('3012','3014','221F')) for m in meta})==1,
                'integration or digital gain changed')
        gain = np.array([m['pre']['A21C'] for m in meta])
        require(all(m['pre']['3056']==m['pre']['305C']==512+m['pre']['A21C'] for m in meta),
                'F green relationship changed')
        for name in ('off','black','awb','ifp','double','inverse'):
            mu = np.array([s['mean'] for s in shots]) - (0 if name=='off' else black)
            rgb = np.column_stack((mu[:,0],mu[:,1:3].mean(1),mu[:,3]))
            wb = np.array([s['variants'][name]['wb'] for s in shots])
            require(np.all(rgb>0), 'nonpositive phase mean')
            signal = np.log2(rgb*wb/gain[:,None])
            drift = signal[1:]-signal[0]
            for level,(r,g,b) in enumerate(drift,1):
                rows.append([group,stable,-level,name,r,g,b,r-g,b-g])
    return rows


def report():
    m = json.loads((OUT/'manifest.json').read_text())
    require(m['source']==SOURCE,'wrong source')
    names = ['neutral']+[Path(p).stem for p in m['cubes']]
    pairs = list(itertools.combinations(range(len(names)),2))
    left,right = np.array(pairs).T
    errors = gain_errors(m['frames'],np.array(m['black']))
    stable = {row[0]:row[1] for row in errors}
    reference = {}
    drift = []
    with (OUT/'gain.csv').open('w') as file:
        w = csv.writer(file)
        w.writerow('group stable level trial r_ev g_ev b_ev rg_ev bg_ev'.split())
        w.writerows(errors)
    with (OUT/'looks.csv').open('w') as file, (OUT/'pairs.csv').open('w') as pf:
        w,pw = csv.writer(file),csv.writer(pf)
        w.writerow('frame trial ev look any_zero any_max mean_L mean_C shift_de00'.split())
        pw.writerow('frame trial ev left right mean_de00 below2'.split())
        for frame,entry in m['frames'].items():
            for trial in ['off']+[n for n in entry['variants'] if n!='off']:
                rgb = np.load(OUT/f'{frame}.{trial}.npy',allow_pickle=False)
                lab = colour.XYZ_to_Lab(colour.sRGB_to_XYZ(rgb/65535.))
                if trial=='off':
                    base = lab
                shift = colour.delta_E(lab,base,method='CIE 2000').mean(-1)
                for k,ev in enumerate((-2,0,2)):
                    if frame.startswith('F_scene_'):
                        group,level = map(int,frame[8:].split('_level_'))
                        key = group,trial,ev
                        avg = lab[:,k].mean(axis=1)
                        if level==0:
                            reference[key] = avg
                        else:
                            delta = avg-reference[key]
                            for name,(light,a,b) in zip(names,delta):
                                drift.append([group,stable[group],level,trial,ev,name,light,np.hypot(a,b)])
                    for i,name in enumerate(names):
                        img = rgb[i,k]
                        values = lab[i,k]
                        w.writerow([frame,trial,ev,name,(img==0).any(1).mean(),(img==65535).any(1).mean(),
                                    values[:,0].mean(),np.linalg.norm(values[:,1:],axis=1).mean(),shift[i,k]])
                    # One sample per 4x4 grid block, staggered to avoid a single column.
                    grid = lab[:,k].reshape(len(names),60,80,3)[:,1::4,2::4].reshape(len(names),300,3)
                    de = colour.delta_E(grid[left],grid[right],method='CIE 2000')
                    for (i,j),mean,below in zip(pairs,de.mean(1),(de<2).mean(1)):
                        pw.writerow([frame,trial,ev,names[i],names[j],mean,below])

    with (OUT/'drift.csv').open('w') as file:
        w = csv.writer(file)
        w.writerow('group stable level trial ev look delta_mean_L distance_mean_ab'.split())
        w.writerows(drift)


if __name__=='__main__':
    report()
