import sys
import subprocess
import unittest
from pathlib import Path

import numpy as np

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import offline_looks as looks


class TestLooks(unittest.TestCase):
    def test_entry(self):
        rule=looks.CONTRACT_MATRIX[looks.SOURCE]
        self.assertEqual((rule['compute'],rule['lane_admission'],rule['override'],rule['proof']),
                         (True,False,None,'local_trace'))
        self.assertFalse(rule['queues'] or rule['retries'] or rule['camera_calls'])
        with self.assertRaises(ValueError):
            looks.render(None,['missing'],'film-offline-replay/v1')
        for source in ('unknown','film-offline-replay/v1'):
            self.assertEqual(subprocess.run([looks.HOST,source,'missing','looks','missing']).returncode,2)

    def test_levels_and_difference(self):
        pixels=np.full((2,3,480,640,3),20000,dtype=np.uint16)
        pixels[1,1]=40000
        pixels[1,2,:,0]=65535
        pairs,levels=looks.compare(pixels,['a','b'],'sample')
        self.assertEqual(pairs[0]['below2'],1)
        self.assertGreater(pairs[1]['mean'],10)
        self.assertLess(pairs[1]['color_only'],.01)
        self.assertEqual(levels[-1]['white'],480)
        with self.assertRaises(ValueError):
            looks.compare(pixels[:1],['a','b'],'sample')


if __name__=='__main__':
    unittest.main()
