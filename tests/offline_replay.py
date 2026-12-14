import subprocess
import sys
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import offline_replay as r
import numpy as np


class TestReplay(unittest.TestCase):
    def test_contract(self):
        rule=r.CONTRACT_MATRIX[r.SOURCE]
        self.assertEqual((rule['compute'],rule['lane_admission'],rule['override'],rule['proof']),
                         (True,False,None,'local_trace'))
        self.assertFalse(rule['queues'] or rule['retries'] or rule['camera_calls'])
        with self.assertRaises(ValueError):
            r.run(None,None,None,None,'film-pica-suite/v1')
        for source in ('unknown','film-pica-suite/v1'):
            self.assertEqual(subprocess.run([r.HOST,source,'missing','missing','scene']).returncode,2)

    def test_offset_and_gain(self):
        a=np.arange(640*480,dtype=np.int64).reshape(480,640)%251
        a[1::2,1::2]*=2
        self.assertEqual(r.residual(r.spans(2*a+15),r.spans(a),2),[0]*4)
        with self.assertRaises(ValueError):
            r.spans(np.zeros_like(a))
        with self.assertRaises(ValueError):
            r.residual(np.ones(4),np.ones(4),0)

    def test_signed_error(self):
        a=np.zeros((1,1,3),np.uint16)
        self.assertEqual(r.delta(a,a+65535)['peak'],65535)
        with self.assertRaises(ValueError):
            r.delta(a,a[:,:,0])

    def test_real_evidence_when_available(self):
        archive=r.HOST.parent/'archive5'
        if not archive.exists():
            self.skipTest('local archive not present')
        fdir, = [p for p in archive.glob('*_F') if list(p.glob('F_scene*.dng'))]
        names=[f'F_scene_{i}_level_{j}' for i in range(4) for j in (0,-1,-2)]
        batch={p.stem:m for p,m in r.captures(fdir,names,40)}
        self.assertEqual(len(batch),12)
        base=batch['F_scene_3_level_0']
        self.assertEqual((base['last_preview_gain'],base['pre']['A21C']),(50,35))
        self.assertEqual([k for k,v in batch.items() if v['changed']],['F_scene_2_level_0'])
        with self.assertRaises(ValueError):
            list(r.captures(fdir,names,39))
        with self.assertRaises(ValueError):
            list(r.captures(fdir,names[:-1],40))

    def test_input_domain(self):
        cpu=r.ocio.Config.CreateRaw().getProcessor(r.ocio.MatrixTransform()).getDefaultCPUProcessor()
        pixels=np.array([[[0.,0.,0.],[1.,1.,1.],[100.,100.,100.],[-1.,-1.,-1.]]])
        _,stats=r.reference(pixels,cpu)
        self.assertEqual((stats['high'],stats['low']),(1,1))


if __name__=='__main__':
    unittest.main()
