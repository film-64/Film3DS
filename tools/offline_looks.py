"""Compare production RGB16 renders for the same DNG with different CUBE files."""
import argparse
import csv
import hashlib
import itertools
import json
from pathlib import Path
import subprocess

import colour
import numpy as np
from camera_runtime_contract import CONTRACT_MATRIX

SOURCE = 'film-offline-looks/v1'
HOST = Path(__file__).resolve().parents[1]/'build/offline-scene'
EV = (-2, 0, 2)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def render(path, cubes, source=SOURCE, *, ccm=False):
    if source != SOURCE or source not in CONTRACT_MATRIX or not cubes:
        raise ValueError('unregistered look comparison or missing LUTs')
    mode = 'looks-ccm' if ccm else 'looks'
    data = subprocess.check_output([HOST,source,path,mode,*cubes])
    return np.frombuffer(data,np.uint16).reshape(len(cubes)+1,3,480,640,3)


def compare(images, names, sample):
    if images.shape != (len(names),3,480,640,3) or images.dtype != np.uint16:
        raise ValueError('incomplete RGB16 batch')
    pairs, levels = [], []
    for slot,ev in enumerate(EV):
        im = images[:,slot]
        # Fixed spatial grid shared by every look. Keep endpoint counts full resolution.
        rgb = im[:,3::8,3::8].reshape(len(names),-1,3).astype(float)/65535
        lab = colour.XYZ_to_Lab(colour.sRGB_to_XYZ(rgb))
        for name,pixels,values in zip(names,im,lab):
            levels.append(dict(sample=sample,ev=ev,look=name,
                black=int((pixels==0).all(-1).sum()),white=int((pixels==65535).all(-1).sum()),
                any_max=int((pixels==65535).any(-1).sum()),any_zero=int((pixels==0).any(-1).sum()),
                mean_L=values[:,0].mean(),mean_C=np.linalg.norm(values[:,1:],axis=1).mean()))
        for i,j in itertools.combinations(range(len(names)),2):
            a,b = lab[i],lab[j]
            de = colour.delta_E(a,b,method='CIE 2000')
            # Same lightness on both sides to isolate chroma and hue in CIEDE2000.
            adjusted = a.copy()
            adjusted[:,0] = b[:,0]
            color = colour.delta_E(adjusted,b,method='CIE 2000')
            pairs.append(dict(sample=sample,ev=ev,left=names[i],right=names[j],
                mean=de.mean(),median=np.median(de),p90=np.percentile(de,90),
                below2=(de<2).mean(),color_only=color.mean(),abs_L=np.abs(a[:,0]-b[:,0]).mean()))
    return pairs,levels


def write_report(dest, paths, cubes, batches, *, ccm=False):
    names = ['Neutral']+[p.stem for p in cubes]
    if len(set(names))!=len(names) or len({p.name for p in paths})!=len(paths):
        raise ValueError('ambiguous input names')
    inputs = {str(p):digest(p) for p in paths+cubes}
    for p in cubes:
        adapter = Path(str(p)+'.f3a')
        if adapter.exists():
            inputs[str(adapter)] = digest(adapter)
    pairs,levels = [],[]
    for path,batch in zip(paths,batches,strict=True):
        a,b = compare(batch,names,path.name)
        pairs.extend(a)
        levels.extend(b)
    dest.mkdir(parents=True,exist_ok=False)
    for file,records in [('pairs',pairs),('levels',levels)]:
        with (dest/(file+'.csv')).open('w',newline='',encoding='utf-8-sig') as stream:
            writer=csv.DictWriter(stream,fieldnames=records[0])
            writer.writeheader()
            writer.writerows(records)
    (dest/'inputs.json').write_text(json.dumps(dict(source=SOURCE,local_trace=inputs,raw_isp="CCM trial" if ccm else "Off"),indent=2))


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dest',type=Path)
    parser.add_argument('--cubes',nargs='+',type=Path,required=True)
    parser.add_argument('--raw',nargs='+',type=Path,required=True)
    parser.add_argument('--ccm',action='store_true',help='use the Batch20 CCM trial before grading')
    args=parser.parse_args()
    write_report(args.dest,args.raw,args.cubes,(render(p,args.cubes,ccm=args.ccm) for p in args.raw),ccm=args.ccm)
