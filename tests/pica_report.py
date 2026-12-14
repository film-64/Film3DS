import sys
import tempfile
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from pica_report import compare, report, checksum, quality, np, CONTRACT_MATRIX
from unittest import TestCase, main

class TestPica(TestCase):
    def test_contract(self):
        for key in ('film-pica-suite/v1','film-pica-report/v1'):
            rule=CONTRACT_MATRIX[key]
            self.assertEqual((rule['proof'],rule['lane_admission'],rule['override']),('local_trace',False,None))
        with self.assertRaises(ValueError):
            report(None,'film-pica-suite/v1')

    def test_sampler_lifetime(self):
        platform=Path(__file__).resolve().parents[1]/'source/platform'
        entry=(platform/'pica_entry.inc').read_text()
        lab=(platform/'pica_lab_3ds.c').read_text()
        for unit in (1,2):
            self.assertIn(f'C3D_TexBind({unit},&app.texture)',entry)
        self.assertLess(lab.index('p_restore_units();'),lab.index('C3D_TexDelete'))
        self.assertNotRegex(lab,r'C3D_TexBind[^;]*NULL')
        self.assertLess(entry.index('strcmp(source,'),entry.index('mkdir('))

    def test_pair(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            buf=bytes(160*120*3)
            (root/'copy_stress.rgb').write_bytes(buf*3)
            row=dict.fromkeys('init bake upload exact fast wall pack flush submit transfer wait layout draws updates reads linear vram work'.split(),1)
            rows=[dict(row,mode='copy',input='stress',rep=i,tiles=1,status=0,
                       hash0=checksum(buf),hash1=checksum(buf),hash2=checksum(buf)) for i in range(3)]
            self.assertTrue(compare(root,rows,'copy','stress')['gpu']['passed'])
            for bad in (rows[:2],rows+[rows[0]],rows[:2]+[dict(rows[2],status=2)],rows[:2]+[dict(rows[2],hash2=0)]):
                with self.assertRaises(ValueError):
                    compare(root,bad,'copy','stress')
            (root/'pica.csv').write_text('mode,input,rep\n')
            self.assertFalse(report(root)['faster']['warm'])

    def test_seams(self):
        a=np.zeros((480,640,3),np.uint8)
        b=a.copy()
        b[:,159:161]=10
        self.assertFalse(quality(a,b)['passed'])

if __name__=='__main__':
    main()
