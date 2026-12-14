import csv
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from lut_limits import SOURCE, CONTRACT_MATRIX, HOST_GRID, KEYS, summarize
from camera_runtime_contract import header


class Limits(unittest.TestCase):
    def test_contract(self):
        rule=CONTRACT_MATRIX[SOURCE]
        self.assertEqual([rule[k] for k in ('compute','lane_admission','override','proof','queues','retries')],
                         [True,False,None,'local_trace',False,0])
        with self.assertRaises(ValueError):
            header(dict(CONTRACT_MATRIX,**{SOURCE:dict(rule,queues=True)}))
        for source in ('unknown','film-ev-grid/v1'):
            self.assertEqual(subprocess.run([HOST_GRID.with_name('lut-limits'),source,'x','y']).returncode,2)

    def test_invalid_counts(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder=Path(tmp)
            for both,reason in [(1,'invalid pixel'),(0,'incomplete matrix')]:
                with (folder/'limits.csv').open('w') as f:
                    w=csv.writer(f)
                    w.writerow(['frame','look',*KEYS])
                    w.writerow(['natural','lut',0,0,0,0,0,1200,0,0,0,0,0,0,2,0,both])
                with self.assertRaisesRegex(ValueError,reason):
                    summarize(folder)

    @unittest.skipUnless(Path('build/limits/limits.csv').is_file(),'requires local observations')
    def test_controls(self):
        with Path('build/limits/limits.csv').open() as f:
            inputs={}
            for row in csv.DictReader(f):
                key=tuple(row[x] for x in ('frame','look','tick','raw_mid'))
                value=tuple(row[x] for x in ('low','high','clamp','extend','mapped_max'))
                self.assertEqual(inputs.setdefault(key,value),value)
            self.assertTrue(inputs)


if __name__=='__main__':
    unittest.main()
