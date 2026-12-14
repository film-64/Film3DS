"""Local evidence replay. No camera access, manual calibration or profile export."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import subprocess

import numpy as np
import PyOpenColorIO as ocio
import rawpy
from camera_runtime_contract import CONTRACT_MATRIX
from pica_report import report

SOURCE = 'film-offline-replay/v1'
HOST = Path(__file__).resolve().parents[1] / 'build/offline-scene'
SHAPE = (480, 640, 3)
N = int(np.prod(SHAPE))
REGS = '3012 3014 3056 3058 305A 305C A21C A24F 221F 32D4 32D6 32D8 32DA A34E A34F A350'.split()


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def rows(path):
    with path.open() as f:
        return list(csv.DictReader(f))


def captures(folder, stages, frames):
    summary = json.loads((folder/'summary.json').read_text())
    require(summary['source']=='film-ae-probe/v2' and summary['complete']
            and summary['passed']==len(stages) and not summary['failed']
            and not summary['restore_unverified'] and not summary['cancelled'], 'invalid run')
    registers = rows(folder/'registers.csv')
    operations = (folder/'operations.log').read_text().splitlines()
    cases = rows(folder/'cases.csv')
    require(len(cases) == len(stages) and all(c['status']=='pass' and
            c['recovery']=='verified' for c in cases), 'incomplete case set')
    for stage in stages:
        require(operations.count(stage+' raw=0 valid=1 restore=0 outcome=1') == 1, stage)
        group = [r for r in registers if r['stage']==stage and int(r['frame'])==frames]
        # One fast read followed by the two complete snapshots bracketing RAW.
        require(len(group)==102 and all(r['status']=='0' and int(r['rc'],16)==0
                and r['op']=='R' for r in group), stage+' register error')
        fast, pre, post = group[:16], group[16:59], group[59:]
        require([(r['bus'],r['address']) for r in pre] ==
                [(r['bus'],r['address']) for r in post] and
                int(pre[-1]['ms']) < int(post[0]['ms']), stage+' snapshot mismatch')
        def values(block):
            return {r['address']:int(r['value']) for r in block}
        before, after = values(pre), values(post)
        yield folder/(stage+'.dng'), dict(pre={k:before[k] for k in REGS},
            last_preview_gain=values(fast)['A21C'],
            changed={k:after[k] for k in before if before[k]!=after[k]})


def raw_plane(path):
    with rawpy.imread(str(path)) as raw:
        require(raw.raw_image_visible.shape == SHAPE[:2] and
                raw.raw_pattern.tolist()==[[0,1],[3,2]], 'unexpected Bayer format')
        data = raw.raw_image_visible.copy()
    # Film3DS writer uses a single uncompressed little-endian strip.
    direct = np.fromfile(path,'<u2',offset=2048)
    require(np.array_equal(data.ravel(),direct) and data.max()<=1023, 'RAW mismatch')
    return data


def spans(raw):
    planes = raw.reshape(240,2,320,2).transpose(0,2,1,3).reshape(-1,4)
    v = np.ptp(np.percentile(planes,[5,95],axis=0),axis=0)
    require(np.all(v>0), 'insufficient signal')
    return v


def residual(current, base, ratio):
    require(np.isfinite(ratio) and ratio>0, 'invalid gain')
    return np.log2(current/base/ratio).round(6).tolist()


def host(path, cube, mode):
    return subprocess.check_output([HOST,SOURCE,path,cube,mode])


def scene_data(path, cube):
    buf = host(path,cube,'scene')
    require(len(buf)==6*N, 'incomplete C output')
    scene = np.frombuffer(buf,'=f4',count=N).reshape(SHAPE)
    require(np.isfinite(scene).all(), 'nonfinite scene')
    return scene, np.frombuffer(buf,'=u2',offset=4*N).reshape(SHAPE)


def processor(cube):
    lut = ocio.FileTransform(src=str(cube.resolve()), interpolation=ocio.INTERP_TETRAHEDRAL)
    return ocio.Config.CreateRaw().getProcessor(lut).getDefaultCPUProcessor()


def reference(scene, cpu, ev=0, mid=0, saturation=0):
    # Re-evaluate Film3DS F-Gamut C coefficients in float64. OCIO owns sampling.
    rgb = scene.astype(np.float64)*2.**ev
    if mid:
        y = rgb @ [.2126,.7152,.0722]
        weight = np.maximum(0,1-np.abs(np.log2(np.maximum(y,1e-10)/.18))/6)
        rgb *= np.exp2(mid*weight[...,None])
    if saturation:  # synthetic chroma stress, not the UI HSL slider
        y = (rgb @ [.2126,.7152,.0722])[...,None]
        rgb = y+(rgb-y)*(1+saturation)
    v = rgb @ np.array([[.517069024,.412934676,.069996300],
                        [.088617162,.809263150,.102119689],
                        [.017750040,.109447621,.872802339]]).T
    code = np.where(v<.000889,8.799461*v+.092864,
                    .245281*np.log10(5.555556*np.maximum(v,0)+.064829)+.384316)
    require(np.isfinite(code).all(), 'nonfinite LUT input')
    out = np.ascontiguousarray(code,np.float32)
    cpu.applyRGB(out.reshape(-1,3))
    require(np.isfinite(out).all(), 'nonfinite LUT output')
    linear = np.where(out<.081,out/4.5,((np.maximum(out,0)+.099)/1.099)**(1/.45))
    srgb = np.where(linear<=.0031308,12.92*linear,1.055*np.maximum(linear,0)**(1/2.4)-.055)
    metrics = dict(low=int((code<0).any(-1).sum()), high=int((code>1).any(-1).sum()),
                   max_code=float(code.max()), lut_white=int((out>=1).all(-1).sum()),
                   channel_ceiling=int((srgb>=1-1e-6).any(-1).sum()))
    return np.rint(srgb.clip(0,1)*65535).astype(np.uint16), metrics


def delta(a,b):
    require(a.shape==b.shape, 'shape mismatch')
    d = np.abs(a.astype(np.int32)-b)
    return dict(mae=float(d.mean()),p99=float(np.percentile(d,99)),peak=int(d.max()),
                changed=int((d>0).any(-1).sum()))


def check_device(root,cube):
    verified = report(root)
    require(verified['original_present'] and all('excluded' not in case
            for mode in verified['cases'].values() for case in mode.values()), 'invalid PICA run')
    data = np.fromfile(root/'stack_sqrt_full.rgb',np.uint8).reshape(16,3,120,160,3)
    local = np.frombuffer(host(root/'input.dng',cube,'pica'),np.uint8).reshape(16,2,120,160,3)
    return dict(cpu_exact=delta(local[:,0],data[:,0]),cpu_table=delta(local[:,1],data[:,1]),
                device_gpu_vs_host_exact=delta(local[:,0],data[:,2]),
                device_gpu_vs_device_table=delta(data[:,1],data[:,2]),faster=verified['faster'])


def roll_check(path, cube, cpu):
    import colour
    scene, baseline = scene_data(path,cube)
    names = ['base','-2','-1','+1','+2','+3','+4','raw_mid','output_mid',
             'color_10','color_100','returned']
    images = np.frombuffer(host(path,cube,'sweep'),np.uint16).reshape(len(names),*SHAPE)
    require(np.array_equal(images[0],baseline) and np.array_equal(images[-1],baseline),
            'baseline changed after parameter round trip')
    expected,_ = reference(scene,cpu)
    def lab(image):
        return colour.XYZ_to_Lab(colour.sRGB_to_XYZ(image.astype(float)/65535))
    error = colour.delta_E(lab(baseline),lab(expected),method='CIE 2000')
    result = dict(max_delta_e00=float(error.max()),mean_delta_e00=float(error.mean()))
    for i,(key,image) in enumerate(zip(names,images)):
        result[key] = dict(white=int((image==65535).all(-1).sum()),
                           ceiling=int((image==65535).any(-1).sum()),
                           floor=int((image==0).any(-1).sum()),
                           compared_to_base=delta(baseline,image))
        if i in (2,3,4,5,6,7):
            ev = 2 if i==7 else int(key)
            ref,metrics = reference(scene,cpu,ev,.5 if i==7 else 0)
            result[key].update(domain=metrics,c_vs_ocio_u16=delta(image,ref))
    return result


def run(archive, cube, pica, roll, source=SOURCE):
    require(source==SOURCE and source in CONTRACT_MATRIX,'unregistered replay')
    require(sha(cube)=='922182088e8ba42fd627dca3ab2622401158fe861bf06ad9e5c4239f51c9a37b'
            and not Path(str(cube)+'.f3a').exists(),'unexpected Classic Chrome asset')
    require(sha(roll)=='88eb72e5f2eed8860fec2db79a57741ce50d05896f2e29631b5a16d69d55b961',
            'unexpected ROLL0138')
    cpu = processor(cube)
    roll_result = roll_check(roll,cube,cpu)
    evidence, index, cache = {}, {}, {}
    ddir, = archive.glob('*_D')
    groups = [(ddir, ['D_step_%+d'%j for j in range(-3,4)],20)]
    fdir, = [p for p in archive.glob('*_F') if list(p.glob('F_scene*.dng'))]
    groups += [(fdir,[f'F_scene_{i}_level_{j}' for i in range(4) for j in (0,-1,-2)],40)]
    for folder,names,n in groups:
        evidence[folder.name] = {k:sha(folder/k) for k in ('operations.log','registers.csv','cases.csv','summary.json')}
        for path,meta in captures(folder,names,n):
            data = raw_plane(path)
            meta.update(span=spans(data).tolist(),sensor_white=int((data==1023).sum()))
            index[path.stem] = meta
    for stage,meta in index.items():
        native = stage.startswith('F')
        base = index[stage.rsplit('_',1)[0]+'_0' if native else 'D_step_+0']
        a,b = meta['pre'],base['pre']
        if native:
            require(all(a[k]==b[k] for k in ('3012','3014','221F')), 'mixed integration')
            ratio = a['A21C']/b['A21C']
        else:
            ratio = 2.**int(stage.split('_')[-1])  # commanded step, not an AE model
        meta['residual_ev_RGGB'] = residual(np.array(meta['span']),np.array(base['span']),ratio)
    paths = [folder/(name+'.dng') for folder,names,_ in groups for name in names]
    for path in (pica/'input.dng',roll):
        index[path.stem] = dict(sensor_white=int((raw_plane(path)==1023).sum()))
        paths.append(path)
    for path in paths:
        digest = sha(path)
        index.setdefault(path.stem,{})['sha256'] = digest
        if digest in cache:
            cache[digest]['paths'].append(str(path))
            continue
        scene, c = scene_data(path,cube)
        out,metrics = reference(scene,cpu)
        entry = dict(paths=[str(path)],c_vs_ocio_u16=delta(c,out),baseline=metrics,sweep={})
        cache[digest] = entry
        for ev in (-2,-1,0,1,2):
            for label,m,s in [('ev',0,0),('mid',.5,0),('mid_chroma',.5,.25)]:
                _,stats = reference(scene,cpu,ev,m,s)
                entry['sweep'][f'{ev}/{label}'] = stats
    return dict(source=source,local_trace=dict(cube_sha256=sha(cube),logs=evidence,
                captures=index,unique=cache,roll0138=roll_result,pica=check_device(pica,cube)))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('archive','cube','pica','roll'):
        parser.add_argument(name,type=Path)
    print(json.dumps(run(**vars(parser.parse_args())),indent=2,allow_nan=False))
