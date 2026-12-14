"""Read-only natural-scene audit. No calibration is promoted to production."""
import argparse
import json
import re
from pathlib import Path

import numpy as np
from PIL import Image
from ae_report import raw_stats
from offline_replay import CONTRACT_MATRIX, raw_plane, require, rows, sha

SOURCE = 'film-native-audit/v1'
PAIR = 'film-native-pair/v2'
LEGACY = 'film-native-pair/v1'
REPLAY = 'film-full-replay/v1'
FAST = '001A 001C A102 A21B A21C 221F 300A 3012 3056 3058 305A 305C 32D4 32D6 32D8 32DA'.split()
REG = ('001A 001C A102 A103 A104 A111 A11D A11E A11F A202 A203 A206 A207 A20B A20C '
       'A20D A20E 2212 A217 A218 A21B A21C 221F A24A A24B A24C A24F 300A 300C 3012 '
       '3014 3056 3058 305A 305C 32D4 32D6 32D8 32DA A34E A34F A350 A355').split()


def snapshot(block, keys):
    require([r['address'] for r in block]==keys,'snapshot order or size')
    values = {}
    for r in block:
        a = r['address']
        bus = 'CAMU' if a in ('001A','001C') else 'REG' if a.startswith('3') else 'MCU'
        require(r['bus']==bus and r['op']=='R' and r['status']=='0' and int(r['rc'],16)==0,a)
        values[a] = int(r['value'])
    return values


def extra(block):
    addresses = [*range(0xa332,0xa348),*range(0xab3c,0xab62),*range(0x3604,0x3640,2),
                 0x3210,0x32c0,0x32c2,0xa353,0xa354,0x2332]
    require([r['address'] for r in block]==[f'{a:04X}' for a in addresses],'ISP snapshot incomplete')
    valid = {}
    for a,r in zip(addresses,block):
        require(r['op']=='R' and r['bus']==('REG' if 0x3000<=a<0x4000 else 'MCU'),'ISP bus')
        if r['status']=='0' and int(r['rc'],16)==0 and 0<=int(r['value'])<=(255 if a>=0x8000 else 65535):
            valid[a] = int(r['value'])
    words = None
    if all(a in valid for a in addresses[:22]):
        w = [valid[a]*256+valid[a+1] for a in addresses[:22:2]]
        if w[0]==valid.get(0x2332):
            words = [v-65536 if v>=32768 else v for v in w]
    return dict(ccm_candidate=words,unavailable=[f'{a:04X}' for a in addresses if a not in valid],
                values={f'{a:04X}':v for a,v in valid.items()})


def yuv(data, matrix):
    require(matrix in range(4),'unknown YUV matrix')
    y,u,_,v = data.reshape(480,320,4).astype(float).transpose(2,0,1)
    limited = matrix%2
    y = (data[:,::2].astype(float)-16*limited)/(219 if limited else 255)
    u,v = [(a.repeat(2,1)-128)/(224 if limited else 255) for a in (u,v)]
    r,g,h,b = (1.5748,.187324,.468124,1.8556) if matrix>=2 else (1.402,.344136,.714136,1.772)
    return np.clip(np.stack((y+r*v,y-g*u-h*v,y+b*u),-1),0,1)


def audit(folder):
    summary = json.loads((folder/'summary.json').read_text())
    native = summary['source'] in (PAIR,LEGACY) and summary['group']=='I'
    require(native or (summary['source']=='film-ae-probe/v2' and summary['group']=='F'),'unsupported group')
    cases = rows(folder/'cases.csv')
    require(summary['complete'] and not summary['cancelled'] and not summary['restore_unverified']
            and not summary['failed'] and summary['passed']==len(cases)==(1 if native else 12)
            and [c['case'] for c in cases]==(['I0'] if native else [f'F{i}' for i in range(12)])
            and all(c['status']=='pass' and c['recovery']=='verified' for c in cases),'incomplete recovery')
    regs,frames = rows(folder/'registers.csv'),rows(folder/'frames.csv')
    log = (folder/'operations.log').read_text().splitlines()
    levels = CONTRACT_MATRIX[PAIR]['levels'] if native else (0,-1,-2)*4
    if summary['source']==LEGACY:
        levels = (0,0,0,0,-1,-2)
    require(summary['frames']==len(frames)==(40+40*len(levels) if native else 960),'frame count')
    matrices = [int(m[1]) for x in log if (m:=re.fullmatch('pair_yuv status=0 matrix=([0-3])',x))]
    result = dict(source=SOURCE,input=summary['source'],factory=[x for x in log if x.startswith(('CAM factory','factory_c'))],
                  frames=[],noise=[],calibration_validated=False)
    planes = []
    for i,level in enumerate(levels):
        stage = f'I_pair_{i}' if native else f'F_scene_{i//3}_level_{level}'
        require(log.count(stage+' raw=0 valid=1 restore=0 outcome=1')==1,stage)
        group = [r for r in regs if r['stage']==stage and r['frame']=='40']
        require(len(group)==(145 if native else 102),stage+' snapshot size')
        fast = snapshot(group[:16],FAST)
        end = snapshot(group[16:59],REG)
        pre = snapshot(group[-86:-43],REG)
        post = snapshot(group[-43:],REG)
        require(int(group[-44]['ms'])<int(group[-43]['ms']),'time order')
        control = CONTRACT_MATRIX['film-camera-native-exposure/v1']
        require(pre['A24F']==control['firmware_base_targets'][level+5] and
                pre['A11D']==control['firmware_compensated_mode' if level else 'firmware_neutral_mode'],
                stage+' requested level does not match readback')
        changed = [a for a in REG if len({fast.get(a,end[a]),end[a],pre[a],post[a]})>1]
        path = folder/(stage+'.dng')
        raw_stats(path)
        raw = raw_plane(path).reshape(240,2,320,2).transpose(0,2,1,3).reshape(240,320,4)
        planes.append(raw)
        item = dict(stage=stage,level=level,pre=pre,post=post,changed=changed,raw_sha=sha(path),
                    target=pre['A206'],measured=pre['A218'],base=pre['A24F'],
                    integration_clocks=pre['3012']*pre['300C']+pre['3014'],
                    raw_mean=raw.mean((0,1)).tolist(),saturation=np.bincount((raw==1023).sum(2).ravel(),minlength=5).tolist())
        if native:
            for side in ('before','after'):
                item[side] = extra([r for r in regs if r['stage']==stage+'_'+side and r['frame']=='40'])
            image = folder/(stage+'.yuyv')
            data = np.fromfile(image,np.uint8).reshape(480,1280)
            if len(matrices)==1:
                item['preview_rgb_mean'] = yuv(data,matrices[0]).mean((0,1)).tolist()
            preview = data[:,::2]
            item['isp_stable'] = (item['before']==item['after'] and not item['before']['unavailable']
                                  and item['before']['ccm_candidate'] is not None)
        else:
            image = folder/(stage+'.pgm')
            with Image.open(image) as im:
                preview = np.asarray(im)
        samples = [r for r in frames if r['stage']==stage]
        require([int(r['frame']) for r in samples]==list(range(1,41)) and preview.shape==(480,640)
                and samples[-1]['vsync_rc']=='00000000' and int(samples[-1]['vsync'])>0
                and np.array_equal(np.bincount(preview.ravel(),minlength=256),
                                   list(map(int,samples[-1]['hist'].split()))),'preview evidence mismatch')
        item.update(preview_sha=sha(image),preview_y=float(preview.mean()),stable=not changed)
        result['frames'].append(item)
    result['stable_frames'] = sum(x['stable'] for x in result['frames'])
    result['exposure_groups'] = []
    for start in ([3] if native else range(0,12,3)):
        trio = result['frames'][start:] if native else result['frames'][start:start+3]
        record = dict(stages=[f['stage'] for f in trio],stable=all(x['stable'] for x in trio))
        if record['stable']:
            # Relative changes only. Y and AE target codes are not linear light.
            green = np.array([np.mean(f['raw_mean'][1:3]) for f in trio])
            gain = np.array([f['pre']['A21C'] for f in trio])
            clocks = np.array([f['integration_clocks'] for f in trio])
            if np.all(green>0) and np.all(gain>0) and np.all(clocks>0):
                record['green_code_ratio'] = (green/green[0]).tolist()
                record['virtual_gain_interval_ratio'] = (gain*clocks/(gain[0]*clocks[0])).tolist()
            record['target'] = [x['target'] for x in trio]
            record['measured'] = [x['measured'] for x in trio]
        result['exposure_groups'].append(record)
    if native:
        for i in range(3):
            a,b = result['frames'][i:i+2]
            if not (a['stable'] and b['stable'] and a['pre']==b['pre'] and not np.array_equal(planes[i],planes[i+1])):
                continue
            diff = planes[i].astype(float)-planes[i+1]
            # Spatial change can contaminate a temporal difference. Report, never fit silently.
            result['noise'].append(dict(pair=[i,i+1],signal=a['raw_mean'],
                difference_sigma=(diff.std((0,1))/np.sqrt(2)).tolist(),
                block_drift_p95=np.percentile(abs(diff.reshape(15,16,20,16,4).mean((1,3))),95,axis=(0,1)).tolist()))
    return result


def compare(folder, result, cubes):
    from offline_isp import render
    require(result['input']!=REPLAY and len(set(cubes))==len(cubes),'invalid look comparison')
    result['luts'] = {str(c):sha(c) for c in cubes}
    for f in result['frames']:
        if not f['stable']:
            continue
        r = f['pre']
        require(r['A34F']>0,'zero AWB green')
        awb = [r['A34E']/r['A34F'],1,r['A350']/r['A34F']]
        trials = {}
        for name,wb,ccm in [('off',[1]*3,0),('ccm',[1]*3,1),('awb',awb,0),('awb_ccm',awb,1)]:
            scene,grid = render(folder/(f['stage']+'.dng'),cubes,[0]*4,wb,ccm)
            item = dict(negative_fraction=float((scene<0).any(-1).mean()),
                        above_one_fraction=float((scene>1).any(-1).mean()),
                        endpoints_look_by_ev=((grid==0)|(grid==65535)).any(-1).mean(-1).tolist())
            if f.get('isp_stable') and 'preview_rgb_mean' in f:
                # Compare average display codes, no claim of registered pixels or colorimetric truth.
                item['mean_code_difference'] = (grid[0,1].mean(0)/65535-f['preview_rgb_mean']).tolist()
            trials[name] = item
        f['trials'] = trials
    result['grid_order'] = dict(looks=['neutral']+list(result['luts']),ev=[-2,0,2])


def replay(folder):
    records = rows(folder/'replay.csv')
    require(len(records)==12,'incomplete replay')
    for key in ('id','seed','lut_crc','raw_crc'):
        require(len({int(r[key]) for r in records})==1,'changed '+key)
    cases = {}
    for i,row in enumerate(records):
        require(row['source']==REPLAY and int(row['status'])==0,'source or status')
        pair,gpu,grain = (i%6)//2,(i^((i%6)//2))&1,i//6
        require([int(row[k]) for k in ('pass','grain','pair','gpu')]==[i,grain,pair,gpu],'pass mismatch')
        require(not gpu or int(row['tiles'])>0,'GPU path unproven')
        times = [int(row[k+'_us']) for k in ('decode','render','jpeg','total')]
        require(min(times)>0 and abs(sum(times[:3])-times[3])<=3,'timing mismatch')
        with Image.open(folder/f'{i:02d}.jpg') as im:
            require(im.format=='JPEG' and im.size==(640,480) and im.mode=='RGB','unexpected image')
            cases[grain,pair,gpu] = (times[-1],row['rgb_crc'],np.array(im,dtype=np.int16))
    out = dict(source=SOURCE,input=REPLAY,results=[])
    for grain in (0,1):
        speed,mae,p99 = [],[],[]
        for pair in range(3):
            cpu,gpu = [cases[grain,pair,k] for k in (0,1)]
            diff = abs(cpu[2]-gpu[2])
            speed.append(cpu[0]/gpu[0])
            mae.append(float(diff.mean()))
            p99.append(float(np.percentile(diff,99)))
        repeat = [len({cases[grain,p,k][1] for p in range(3)})==1 for k in (0,1)]
        out['results'].append(dict(grain=grain,median_speedup=float(np.median(speed)),ratios=speed,
                                    jpeg_mae=mae,jpeg_p99=p99,cpu_repeat=repeat[0],gpu_repeat=repeat[1]))
    return out


def run(folder,source=SOURCE):
    require(source==SOURCE and source in CONTRACT_MATRIX,'unknown audit')
    require((folder/'replay.csv').exists()!=(folder/'summary.json').exists(),'ambiguous run')
    return replay(folder) if (folder/'replay.csv').exists() else audit(folder)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--cubes',nargs='+',type=Path)
    args = parser.parse_args()
    report = run(args.folder)
    if args.cubes:
        compare(args.folder,report,args.cubes)
    print(json.dumps(report,indent=2,allow_nan=False))
