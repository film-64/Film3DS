"""Synthetic records test report integrity, never camera performance."""
import json
import sys
import tempfile
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from tools.ae_report import describe, expected, report

assert sum(expected('*').values())==6300
base=dict.fromkeys('gr r b gb isp0 isp1 isp2 isp3'.split(),'128')
base.update(frame='1',y='35',ae='1',seq='14',coarse='64',lines='704',vsync_rc='00000000')
stats=describe([base,dict(base,frame='2',isp3='133')])
assert stats['first_isp133']==stats['first_change']['isp3']==2
assert stats['camu_ae']==[1] and stats['mcu_ae']==[0]
with tempfile.TemporaryDirectory() as directory:
    path=Path(directory)
    for name in ('operations.log','registers.csv','frames.csv'):
        (path/name).touch()
    summary=dict(source='film-ae-probe/v1',complete=True,cancelled=False,restore_unverified=False,frames=0,group='B')
    (path/'summary.json').write_text(json.dumps(summary))
    errors=report(path)['evidence_errors']
    assert 'Missing or unordered frames B1_fixed' in errors
    assert 'Missing recovery B1_release' in errors
    summary['source']='unknown'
    (path/'summary.json').write_text(json.dumps(summary))
    try:
        report(path)
    except ValueError:
        pass
    else:
        raise AssertionError('Unknown source accepted')

# Build a complete synthetic B run with the same schema as the device.
import csv
import re
probe=(Path(__file__).resolve().parents[1]/'source/platform/ae_probe_3ds.c').read_text()
headers=re.findall(r'fputs\("(stage,[^"]+)\\n",p->',probe)
addresses=re.findall(r'0x([a-f0-9]{4})',probe.split('addresses[]={')[1].split('};')[0])
with tempfile.TemporaryDirectory() as directory:
    root=Path(directory)
    summary.update(source='film-ae-probe/v1',frames=sum(expected('B').values()))
    (root/'summary.json').write_text(json.dumps(summary))
    (root/'operations.log').write_text(''.join(f'case=B{i} restore_verified=1\n' for i in range(6)))
    with (root/'frames.csv').open('w') as f,(root/'registers.csv').open('w') as reg:
        reg.write(headers[0]+'\n')
        writer=csv.DictWriter(f,fieldnames=headers[1].split(','))
        writer.writeheader()
        for stage,count in expected('B').items():
            (root/(stage+'.pgm')).write_bytes(b'P5\n640 480\n255\n'+bytes(640*480))
            for address in addresses+['001a','001c']:
                reg.write(f'{stage},0,0,R,MCU,{address.upper()},0,0,00000000\n')
            for i in range(count):
                writer.writerow(dict(base,stage=stage,frame=i+1,width=640,height=480,hist='307200'+' 0'*255))
    result=report(root)
    assert not result['evidence_errors'], result['evidence_errors']
    assert result['stages']['B1_vary']['first_driver_reenable'] is None
    assert result['stages']['B2_fixed']['first_driver_reenable']==1
    assert result['stages']['B5_fixed']['first_camu_mismatch']==1
    summary.update(source='film-ae-probe/v2',passed=5,failed=1)
    (root/'summary.json').write_text(json.dumps(summary))
    rows=['case,status,last_stage,frame,recovery','B0,fail,B0_fixed,7,verified']
    rows.extend(f'B{i},pass,B{i}_vary,128,verified' for i in range(1,6))
    (root/'cases.csv').write_text('\n'.join(rows)+'\n')
    result=report(root)
    assert result['evidence_errors']==['B0 fail at B0_fixed frame 7']
    assert result['cases'][-1]['case']=='B5' and 'B5_vary' in result['stages']
    assert len([k for k in expected('*',2) if k.endswith('_seed')])==53

from tools.ae_report import light_report, LIGHT_CASES
assert sum(expected('L',2).values())==800
samples={}
base["dg"]="128"
for case in LIGHT_CASES:
    row=dict(base,ae='0' if case=='B5' else '1',seq='15' if case in ('C4','B0') else '14')
    samples[case+'_seed']=samples[case+'_release']=[dict(base,seq='15')]
    samples[case+'_light']=[dict(row,frame=str(i+1),y='10' if 24<=i<88 else '120')
                            for i in range(128)]
assert light_report(samples,[])['B5']['verdict']=='inconclusive'
samples['B0_light'][47]['coarse']='128'
samples['B1_light'][56]['isp0']='133'
signals=light_report(samples,[])
assert signals['B5']['verdict']=='held_this_run'
assert signals['B1']['verdict']=='drift'
assert light_report(samples,['missing'])['C4']['verdict']=='inconclusive'

from tools.ae_report import product_report
assert sum(expected('P',2).values())==776
assert len([k for k in expected('P',2) if k.endswith('_seed')])==6
groups={}
for i in range(30):
    groups[f'P4_{i:02d}_lock']=[dict(base,ae='0',seq='14')]*2
    groups[f'P4_{i:02d}_free']=[dict(base,ae='1',seq='15')]*3
assert product_report(None,groups,{},[])['verified_cycles']==30
groups['P4_09_free'][0]['seq']='14'
assert product_report(None,groups,{},[])['verified_cycles']==29
