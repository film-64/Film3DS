"""Read a FilmAEProbe run without modifying evidence. Python 3.9+."""
import argparse
import csv
import hashlib
import json
import math
import re
import statistics
import struct
from collections import defaultdict
from pathlib import Path


def raw_stats(path):
    data = path.read_bytes()
    if len(data) != 2048 + 640*480*2 or data[:4] != b'II*\0':
        raise ValueError(f"Expected Film3DS VGA DNG: {path}")
    tags = dict()
    for i in range(struct.unpack_from('<H', data, 8)[0]):
        tag, _, _, v = struct.unpack_from('<HHII', data, 10+12*i)
        tags[tag] = v
    raw = data[2048:]
    if (tags[256], tags[257], tags[273]) != (640, 480, 2048) or hashlib.md5(raw).digest() != data[tags[50972]:tags[50972]+16]:
        raise ValueError(f"Invalid DNG layout or digest: {path}")
    pixels = struct.unpack('<307200H', raw)
    if max(pixels)>1023:
        raise ValueError("Out of range RAW10")
    center = [pixels[y*640+x] for y in range(180,300) for x in range(240,400)]
    return dict(center=statistics.mean(center), clip=pixels.count(1023)/len(pixels),
                dark=sum(v<=8 for v in pixels)/len(pixels))


def first(rows, test):
    return next((int(r['frame']) for r in rows if test(r)), None)


def describe(rows):
    start = rows[0]
    channels = 'coarse gr r b gb isp0 isp1 isp2 isp3'.split()
    return dict(n=len(rows), y_start=float(start['y']), y_end=float(rows[-1]['y']),
                first_change={k:first(rows,lambda r:r[k]!=start[k]) for k in channels},
                first_isp133=first(rows,lambda r:any(int(r[f'isp{i}'])==133 for i in range(4))),
                first_length_error=first(rows,lambda r:int(r['lines'])<=int(r['coarse'])),
                camu_ae=sorted({int(r['ae']) for r in rows}),
                mcu_ae=sorted({int(r['seq'])&1 for r in rows}),
                vsync_errors=sum(int(r['vsync_rc'],16)!=0 for r in rows),
                y_span=max(float(r['y']) for r in rows)-min(float(r['y']) for r in rows))


LIGHT_CASES=('B0','B5','B1','C4')


def light_report(groups, errors):
    signals={}
    controls=('coarse','gr','r','b','gb','dg')
    isp=('isp0','isp1','isp2','isp3')
    for case in LIGHT_CASES:
        rows=groups.get(case+'_light',[])
        seed=groups.get(case+'_seed',[])
        release=groups.get(case+'_release',[])
        if len(rows)!=128 or not seed or not release:
            signals[case]=dict(verdict='incomplete')
            continue
        y=[int(float(r['y'])) for r in rows]
        low=min(y[24:88])
        dark=any(max(y[i:i+3])<=y[23]-35 for i in range(24,86))
        clear=any(min(y[i:i+3])>=low+35 for i in range(88,126))
        def changed(keys):
            return first(rows,lambda r:any(r[k]!=rows[0][k] for k in keys))
        flags=all(int(r['ae'])==int(case!='B5') and
                  int(r['seq'])&1==int(case in ('B0','C4')) for r in rows)
        restored=all(int(r['ae']) and int(r['seq'])&1 for r in release)
        drift=changed(controls)
        isp_drift=changed(isp)
        jump=[k for k in controls+isp if seed[-1][k]!=rows[0][k]]
        verdict='inconclusive'
        if not errors and dark and clear and flags and restored:
            if case=='B0':
                if any(any(r[k]!=rows[0][k] for k in controls) for r in rows[24:88]):
                    verdict='responsive'
            elif signals['B0']['verdict']=='responsive':
                verdict='drift' if drift or isp_drift else 'entry_change' if jump else 'held_this_run'
        signals[case]=dict(verdict=verdict,light_ok=dark and clear,flags_ok=flags,
                           release_ae=restored,first_control_change=drift,first_isp_change=isp_drift,
                           entry_changes=jump,open_y=y[23],min_y=low)
    return signals


def product_stages():
    out={}
    for i in range(6):
        out[f'P{i}_seed']=32
        out[f'P{i}_release']=8
    for i in range(3):
        out[f'P{i}_settle']=24
    for prefix in ('P0_dr','P1_dr','P2_dr','P3_burst','P3_black','P5_black'):
        out.update({f'{prefix}_{j}':3 for j in range(2)})
    out.update(P0_window=1,P3_before=8,P3_locked=8,P3_move=1,P3_zoom=8,P3_return=8,
               P3_cover=1,P3_clear=1,P3_hold=128,P3_unlock_center=40,
               P5_cover=1,P5_dark=32,P5_clear=1,P5_return=40)
    for i in range(30):
        out[f'P4_{i:02d}_lock']=2
        out[f'P4_{i:02d}_free']=3
    return out


def pair_stats(paths):
    # Only called after raw_stats checked both Film3DS DNG digests.
    a,b=[struct.unpack('<307200H',path.read_bytes()[2048:]) for path in paths]
    channels={}
    for ch,x,y in [('R',0,0),('Gr',1,0),('Gb',0,1),('B',1,1)]:
        indexes=[row*640+col for row in range(y,480,2) for col in range(x,640,2)]
        values=sorted(a[i] for i in indexes)
        diff=[a[i]-b[i] for i in indexes]
        channels[ch]=dict(median=statistics.median(values),p999=values[int(.999*len(values))],
                          max_code=values[-1],saturated=values.count(1023)/len(values),
                          pair_difference_sigma_dn=statistics.pstdev(diff)/math.sqrt(2))
    return channels


def product_report(root,groups,raw,errors):
    result={'pairs':{},'flags':[]}
    def state(row):
        return tuple(int(row[k]) for k in ('coarse','gr','r','b','gb','dg'))
    for prefix in ('P0_dr','P1_dr','P2_dr','P3_burst','P3_black','P5_black'):
        keys=[prefix+'_0',prefix+'_1']
        if all(k in raw and groups.get(k) for k in keys):
            result['pairs'][prefix]=dict(channels=pair_stats([root/(k+'.dng') for k in keys]),
                same_exposure=state(groups[keys[0]][-1])==state(groups[keys[1]][-1]),
                exposure=[state(groups[k][-1]) for k in keys])
    if not any(raw[k]['clip'] for k in raw if k.startswith('P0_dr')):
        result['flags'].append('No reference clipping: highlight retention inconclusive')
    if groups.get('P3_locked') and groups.get('P3_before'):
        first_row=groups['P3_locked'][0]
        before=groups['P3_before'][-1]
        result['entry_delta_y']=float(first_row['y'])-float(before['y'])
        result['entry_changed']=state(before)!=state(first_row)
        held=[row for stage,rows in groups.items() if stage.startswith('P3_') and
              stage not in ('P3_seed','P3_before','P3_release','P3_unlock_center') for row in rows]
        result['first_drift']=next(((r['stage'],r['frame']) for r in held if
             int(r['ae']) or int(r['seq'])&1 or state(r)!=state(first_row)),None)
        result['isp_changed']=any(any(r[f'isp{i}']!=first_row[f'isp{i}'] for i in range(4)) for r in held)
        if not groups.get('P3_black_0') or float(first_row['y'])-float(groups['P3_black_0'][-1]['y'])<35:
            result['flags'].append('Insufficient locked light change')
    for stage in ('P3_unlock_center','P5_return'):
        rows=groups.get(stage,[])
        if rows:
            end=statistics.median(float(r['y']) for r in rows[-5:])
            result[stage+'_settle_ms']=next((int(r['ms'])-int(rows[0]['ms']) for i,r in enumerate(rows[:-3])
                if all(abs(float(t['y'])-end)<=3 for t in rows[i:i+4])),None)
    cycles=0
    for i in range(30):
        lock=groups.get(f'P4_{i:02d}_lock',[])
        free=groups.get(f'P4_{i:02d}_free',[])
        if len(lock)==2 and len(free)==3 and all(not int(r['ae']) and not int(r['seq'])&1 for r in lock) and all(
                int(r['ae']) and int(r['seq'])&1 for r in free):
            cycles+=1
    result['verified_cycles']=cycles
    if cycles!=30:result['flags'].append('Incomplete or mismatched AE cycles')
    result['complete_evidence']=not errors
    return result


def expected(group, version=1):
    if group=='P' and version==2:
        return product_stages()
    if group=='L' and version==2:
        return {case+'_'+stage:n for case in LIGHT_CASES for stage,n in
                (('seed',32),('light',128),('release',40))}
    if group == '*':
        return {k:v for g in 'ABCDF' for k,v in expected(g,version).items()}
    counts = dict(A=1,B=6,C=8,D=1,F=4)
    if version==2:
        counts.update(A=20,D=7,F=12)
    out = {}
    for i in range(counts[group]):
        name=f'{group}{i}'
        out[name+'_seed']=32
        out[name+'_release']=40 if version==1 or group in 'BC' else 8
        if group in 'BC':
            out[name+'_fixed']=out[name+'_vary']=128
        elif group=='F':
            scene=i if version==1 else i//3
            out.update({f'F_scene_{scene}_level_{ev}':40 for ev in (0,-1,-2)})
    if group=='A':
        out.update({f'A_{x}_{y}':16 for x in ('ae','awb') for y in ('on','off')})
        out.update({f'A_level_{ev:+d}':20 for ev in range(-5,6)})
        out.update({f'A_meter_{i}':20 for i in range(4)})
        if version==2:
            out['A_raw']=24
        out.update(A_light=128,A_restart=24,A_zoom2=16,A_zoom1=24,A_return=20)
    if group=='D':
        if version==1:
            out['D_init']=24
        else:
            out.update({f'D_init_{ev:+d}':24 for ev in range(-3,4)})
        for ev in range(-3,4):
            out[f'D_step_{ev:+d}']=20
            out[f'D_return_{ev:+d}']=8
    return out


def report(root):
    meta=json.loads((root/'summary.json').read_text())
    if meta.get('source') not in ('film-ae-probe/v1','film-ae-probe/v2'):
        raise ValueError('Unknown source')
    if meta.get('group') not in ('*','A','B','C','D','F','L','P') or (meta['group'] in ('L','P') and meta['source']!='film-ae-probe/v2'):
        raise ValueError("Unknown group")
    version=int(meta['source'][-1])
    stages_expected=expected(meta['group'],version)
    groups=defaultdict(list)
    errors=[]
    with (root/'frames.csv').open() as f:
        for row in csv.DictReader(f):
            hist=list(map(int,row['hist'].split()))
            if len(hist)!=256 or sum(hist)!=int(row['width'])*int(row['height']):
                raise ValueError('Damaged histogram')
            groups[row['stage']].append(row)
    if not meta['complete'] or meta['restore_unverified'] or meta['cancelled']:
        errors.append('Incomplete or restoration not verified')
    if sum(map(len,groups.values()))!=meta['frames']:
        errors.append('Frame count mismatch')
    cases=[]
    if version==2:
        with (root/'cases.csv').open() as f:
            cases=list(csv.DictReader(f))
        planned=[name.removesuffix('_seed') for name in stages_expected if name.endswith('_seed')]
        if [case['case'] for case in cases]!=planned:
            errors.append('Missing, duplicated or out-of-order cases')
        for case in cases:
            if case['status']!='pass' or case['recovery']!='verified':
                errors.append(f"{case['case']} {case['status']} at {case['last_stage']} frame {case['frame']}")
        if (meta['passed']!=sum(c['status']=='pass' for c in cases) or
                meta['failed']!=sum(c['status'] in ('fail','unsafe') for c in cases)):
            errors.append('Case totals differ from summary')
    ops=(root/'operations.log').read_text()
    regs=defaultdict(dict)
    with (root/'registers.csv').open() as f:
        for row in csv.DictReader(f):
            if int(row['status']) or int(row['rc'],16)&0x80000000:
                errors.append(f"Register failure {row['stage']} {row['address']}")
            elif row['op']=='R':
                regs[row['stage']][row['address']]=int(row['value'])
            elif row['op']=='W':
                case=row['stage'].split('_')[0]
                allowed={'A102'} if re.fullmatch('B[1-4]',case) else (
                    {'A20B','A20C','A20D','A20E','2212','A207'} if re.fullmatch('C[1-7]',case) else set())
                if row['bus']!='MCU' or row['address'] not in allowed:
                    errors.append('Unexpected direct write '+row['stage'])
            else:
                errors.append('Unknown operation')
    raw={}
    for name,n in stages_expected.items():
        rows=groups.get(name,[])
        if [int(r['frame']) for r in rows]!=list(range(1,n+1)):
            errors.append('Missing or unordered frames '+name)
        if name.endswith('_release') and f"case={name.split('_')[0]} restore_verified=1" not in ops:
            errors.append('Missing recovery '+name)
        pgm=root/(name+'.pgm')
        w,h=(320,240) if name in ('A_zoom2','P3_zoom') else (640,480)
        header=f'P5\n{w} {h}\n255\n'.encode()
        if (not pgm.is_file() or pgm.stat().st_size!=len(header)+w*h or
                not pgm.read_bytes().startswith(header) or len(regs[name])<43):
            errors.append('Missing preview or snapshot '+name)
        if (name==('A_zoom1' if version==1 else 'A_raw') or name.startswith(('D_step_', 'F_scene_'))
                or re.fullmatch(r'P[0-5]_(dr|burst|black)_[01]',name)):
            path=root/(name+'.dng')
            if path.is_file():
                raw[name]=raw_stats(path)
            else:
                errors.append('Missing DNG '+name)
    extra=set(groups)-stages_expected.keys()
    if extra:
        errors.append("Unexpected stages "+str(sorted(extra)))
    stages={name:describe(rows) for name,rows in groups.items()}
    for name,values in stages.items():
        if name.endswith('_fixed'):
            seed=stages.get(name.replace('_fixed','_seed'))
            if seed:
                values['lock_delta_y']=values['y_start']-seed['y_end']
        rows=groups[name]
        if name.endswith(('_fixed','_vary')):
            case=name.split('_')[0]
            index=int(case[1:])
            if case[0]=='B' and 1<=index<=4:
                mask=(0,1,3,11,15)[index]
                values['first_driver_reenable']=first(rows,lambda r:int(r['seq'])&mask)
            values['first_camu_mismatch']=first(rows,lambda r:int(r['ae'])!=int(case!='B5'))
            if case[0]=='C':
                values['first_mcu_off']=first(rows,lambda r:not int(r['seq'])&1)
            fixed=groups.get(case+'_fixed')
            if fixed:
                keys='coarse gr r b gb isp0 isp1 isp2 isp3'.split()
                values['first_drift_from_fixed']=first(rows,lambda r:any(r[k]!=fixed[0][k] for k in keys))
        if name.startswith('D_step_'):
            level=int(name.split('_')[-1])
            target=(8,16,32,64,128,256,256)[level+3]
            gain=544 if level==3 else 528
            values['first_manual_mismatch']=first(rows,lambda r: int(r['coarse'])!=target or
                any(int(r[k])!=gain for k in ('gr','r','b','gb')) or
                any(int(r[f'isp{i}'])!=128 for i in range(4)))
            values['preview_center']=statistics.median(float(r['center']) for r in rows[-5:])
        if name.startswith('D_step_') and 'D_step_+0' in raw and name in raw:
            base=raw['D_step_+0']['center']
            if base and raw[name]['center']:
                values['raw_center_ratio_ev']=math.log2(raw[name]['center']/base)
                values['nominal_ev']=int(name.split('_')[-1])
    return dict(run=meta,product=product_report(root,groups,raw,errors) if meta['group']=='P' else {},
                light=light_report(groups,errors) if meta['group']=='L' else {},cases=cases,evidence_errors=errors,stages=stages,raw=raw,
                native_levels={k:v for k,v in regs.items() if k.startswith('A_level_')})


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run',type=Path)
    result=report(parser.parse_args().run)
    print(json.dumps(result,indent=2))
    raise SystemExit(bool(result['evidence_errors']))
