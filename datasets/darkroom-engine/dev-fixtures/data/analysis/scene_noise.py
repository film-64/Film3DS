"""Conditional spatial noise estimates from stable natural RAW frames only."""
import csv
import sys
from pathlib import Path
import numpy as np
from native_audit import audit
from offline_replay import raw_plane, require


def measure(folder):
    rows = []
    for f in audit(folder)['frames']:
        if not f['stable']:
            continue
        r = f['pre']
        gain = r['A21C']
        require(r['3056'] == r['305C'] == 512 + gain, 'inconsistent green gain')
        raw = raw_plane(folder / (f['stage'] + '.dng')).astype(float)
        for i, phase in enumerate(('R','Gr','Gb','B')):
            plane = raw[i//2::2, i%2::2]
            patches = plane.reshape(30,8,40,8).transpose(0,2,1,3).reshape(-1,8,8)
            # Same-colour 2x2 diagonal Haar residual has unit noise variance.
            a,b,c,d = [patches[:,y::2,x::2] for y,x in ((0,0),(0,1),(1,0),(1,1))]
            dc = (a+b+c+d)/4
            mean = dc.mean((1,2))
            flat = ((dc.std((1,2)) < 2+.025*mean) &
                    (patches.min((1,2)) > 0) & (patches.max((1,2)) < 1023))
            for lo in range(0,1024,64):
                mask = flat & (mean>=lo) & (mean<lo+64)
                if mask.sum()<6:
                    continue
                h = ((a-b-c+d)/2)[mask]
                sigma = np.median(abs(h-np.median(h)))/.67448975
                if sigma>0:
                    rows.append((f['stage'],phase,gain,mean[mask].mean(),sigma,int(mask.sum())))
    return rows


def evaluate(rows):
    # Hold out a complete scene, including all its AE levels, at a time.
    from scipy.optimize import nnls
    for phase in ('R','Gr','Gb','B'):
        sub = [r for r in rows if r[1]==phase]
        signal = np.array([r[3] for r in sub])
        gain = np.array([r[2] for r in sub])/40
        sigma = np.array([r[4] for r in sub])
        group = np.array([int(r[0].split('_')[2]) for r in sub])
        require(len(set(group))==4, 'missing holdout scene')
        results = []
        for x in (np.column_stack((np.ones_like(signal),signal)),
                  np.column_stack((gain**2,gain*signal))):
            errors = []
            for scene in range(4):
                test = group==scene
                coeff,_ = nnls(x[~test],sigma[~test]**2)
                errors.append(abs(np.sqrt(x[test]@coeff)-sigma[test]).mean())
            results.append((np.mean(errors),*nnls(x,sigma**2)[0]))
        yield (phase,len(sub),min(gain)*40,max(gain)*40,*results[0],*results[1])


if __name__ == '__main__':
    data = measure(Path(sys.argv[1]))
    with Path(sys.argv[2]).open('w') as stream:
        writer = csv.writer(stream)
        writer.writerow('frame phase gain signal_dn spatial_sigma_dn patches'.split())
        writer.writerows(data)
    writer = csv.writer(sys.stdout)
    writer.writerow('phase bins min_gain max_gain base_mae base_a base_b gain_mae gain_a gain_b'.split())
    writer.writerows(evaluate(data))
