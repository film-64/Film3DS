import sys
import unittest
from pathlib import Path
import numpy as np

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from ev_grid import TICKS, render
from ev_report import endpoints


class Exposure(unittest.TestCase):
    def test_ranges(self):
        self.assertEqual(list(TICKS),sorted(set(range(-60,61,3)) | set(range(-48,49,4))))
        self.assertEqual(len(TICKS),57)
        self.assertEqual(sum(abs(t)>48 for t in TICKS),8)

    def test_fail_closed(self):
        with self.assertRaises(ValueError):
            render(None,['unused'],[1]*3,0,'unknown')

    def test_counts(self):
        a=np.array([[0,1,65535],[65535]*3,[0]*3,[400]*3],dtype=np.uint16)
        np.testing.assert_allclose(endpoints(a),[.5,.5,.25,.25,.25,.25,.25,.25])


if __name__=='__main__':
    unittest.main()
