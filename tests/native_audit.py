import csv
import json
import shutil
from pathlib import Path
import sys
import tempfile
import unittest
import numpy as np
from PIL import Image

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import native_audit as n
from camera_runtime_contract import header


class NativeEvidence(unittest.TestCase):
    def test_registration(self):
        for source in (n.SOURCE,n.PAIR,n.REPLAY):
            rule=n.CONTRACT_MATRIX[source]
            self.assertEqual([rule[k] for k in ('compute','lane_admission','override','proof','queues','retries')],
                             [True,False,None,'local_trace',False,0])
            with self.assertRaises(ValueError):
                header(dict(n.CONTRACT_MATRIX,**{source:dict(rule,retries=1)}))
        with self.assertRaises(ValueError):
            n.run(None,'unknown')

    def test_missing_snapshot(self):
        with self.assertRaises(ValueError):
            n.snapshot([],n.REG)
        with self.assertRaises(ValueError):
            n.extra([])

    def test_alias_and_unavailable(self):
        addresses=[*range(0xa332,0xa348),*range(0xab3c,0xab62),*range(0x3604,0x3640,2),
                   0x3210,0x32c0,0x32c2,0xa353,0xa354,0x2332]
        block=[dict(address=f'{a:04X}',op='R',bus='REG' if 0x3000<=a<0x4000 else 'MCU',
                    status='0',rc='00000000',value='0') for a in addresses]
        block[0]['value']='255'
        self.assertIsNone(n.extra(block)['ccm_candidate'])
        block[-1]['value']='65280'
        self.assertEqual(n.extra(block)['ccm_candidate'][0],-256)
        block[1]['rc']='D8A053EA'
        self.assertIsNone(n.extra(block)['ccm_candidate'])

    def test_yuv(self):
        data=np.full((480,1280),128,dtype=np.uint8)
        data[:,::2]=16
        self.assertEqual(n.yuv(data,1).max(),0)
        self.assertAlmostEqual(n.yuv(data,0).mean(),16/255)
        with self.assertRaises(ValueError):
            n.yuv(data,4)

    def test_full_replay(self):
        with tempfile.TemporaryDirectory() as temp:
            folder=Path(temp)
            def generate(fault):
                with (folder/'replay.csv').open('w') as f:
                    w=csv.writer(f)
                    w.writerow('source id pass grain pair gpu seed lut_crc raw_crc rgb_crc tiles decode_us render_us jpeg_us total_us status'.split())
                    for i in range(12):
                        pair=i%6//2
                        gpu=(i^pair)&1
                        w.writerow([n.REPLAY,4,i,i//6,pair,gpu,9,123,456,789,0 if fault else gpu,10,20,30,60,0])
                        Image.new('RGB',(640,480)).save(folder/f'{i:02d}.jpg')
            generate(False)
            self.assertEqual(n.run(folder)['results'][1]['median_speedup'],1)
            generate(True)
            with self.assertRaisesRegex(ValueError,'GPU path'):
                n.run(folder)

    @unittest.skipUnless(Path("build/archive5/4321695791903_F").is_dir(),"local archive needed")
    def test_synthetic_pair_transport(self):
        # Real DNG and Y; synthetic neutral chroma and synthetic audit rows.
        src=Path("build/archive5/4321695791903_F")
        old=n.rows(src/'registers.csv')
        frames=n.rows(src/'frames.csv')
        with tempfile.TemporaryDirectory() as tmp:
            d=Path(tmp)
            (d/'summary.json').write_text(json.dumps(dict(source=n.PAIR,group='I',complete=True,
                passed=1,failed=0,restore_unverified=False,cancelled=False,frames=640)))
            (d/'cases.csv').write_text('case,status,recovery\nI0,pass,verified\n')
            ops=['pair_yuv status=0 matrix=0']
            data=[]
            video=[r for r in frames if r['stage'] in ('F0_seed','F0_release')]
            for i,level in enumerate(n.CONTRACT_MATRIX[n.PAIR]['levels']):
                name=f'I_pair_{i}'
                base=f'F_scene_1_level_{level if level in (-1,-2) else 0}'
                org=[r for r in old if r['stage']==base and r['frame']=='40']
                targets=n.CONTRACT_MATRIX['film-camera-native-exposure/v1']['firmware_base_targets']
                for r in org:
                    if r['address']=='A24F': r['value']=str(targets[level+5])
                    if r['address']=='A11D': r['value']='2' if level else '1'
                data.extend(dict(r,stage=name) for r in org[:59]+org[16:])
                for side in ('before','after'):
                    for a in [*range(0xa332,0xa348),*range(0xab3c,0xab62),*range(0x3604,0x3640,2),
                              0x3210,0x32c0,0x32c2,0xa353,0xa354,0x2332]:
                        data.append(dict(org[0],address=f'{a:04X}',stage=name+'_'+side,value='0',
                                         bus='REG' if 0x3000<=a<0x4000 else 'MCU'))
                video.extend(dict(r,stage=name) for r in frames if r['stage']==base)
                ops.append(name+' raw=0 valid=1 restore=0 outcome=1')
                shutil.copyfile(src/(base+'.dng'),d/(name+'.dng'))
                buf=np.full((480,1280),128,dtype=np.uint8)
                with Image.open(src/(base+'.pgm')) as im:
                    buf[:,::2]=np.asarray(im)
                buf.tofile(d/(name+'.yuyv'))
            for key,items in [('frames',video),('registers',data)]:
                with (d/(key+'.csv')).open('w') as f:
                    w=csv.DictWriter(f,fieldnames=items[0].keys())
                    w.writeheader()
                    w.writerows(items)
            (d/'operations.log').write_text('\n'.join(ops))
            res=n.run(d)
            self.assertEqual(res['stable_frames'],15)
            self.assertEqual(res['noise'],[])
            self.assertFalse(res['calibration_validated'])
            self.assertIn('preview_rgb_mean',res['frames'][0])
            np.zeros_like(buf).tofile(d/'I_pair_0.yuyv')
            with self.assertRaisesRegex(ValueError,'preview evidence'):
                n.run(d)

    def test_reject_incomplete(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder=Path(tmp)
            (folder/'summary.json').write_text('{"source":"film-native-pair/v1","group":"I","complete":false}')
            (folder/'cases.csv').write_text('case,status')
            with self.assertRaisesRegex(ValueError,'recovery'):
                n.run(folder)


if __name__=='__main__':
    unittest.main()
