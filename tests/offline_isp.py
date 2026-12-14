import sys
import subprocess
import unittest
from pathlib import Path
import numpy as np

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import offline_isp as isp


class TestIsp(unittest.TestCase):
    def test_source(self):
        rule = isp.CONTRACT_MATRIX[isp.SOURCE]
        self.assertEqual((rule['compute'],rule['lane_admission'],rule['override'],rule['proof']),
                         (True,False,None,'local_trace'))
        self.assertFalse(rule['queues'] or rule['retries'] or rule['camera_calls'])
        for source in ('unknown','film-offline-looks/v1','film-offline-replay/v1'):
            self.assertEqual(subprocess.run([isp.HOST,source,'missing','grid','missing']).returncode,2)

    def test_bad_parameters(self):
        params = np.array([0,0,0,0,1,1,1,0],dtype='f4')
        bad = [params.tobytes()[:-1],params.tobytes()+b'x']
        for i,value in ((0,-1),(1,129),(2,np.nan),(4,0),(5,np.inf),(7,.5)):
            trial = params.copy()
            trial[i] = value
            bad.append(trial.tobytes())
        for data in bad:
            self.assertEqual(subprocess.run([isp.HOST,isp.SOURCE,'missing','grid','missing'],
                                            input=data).returncode,2)

    def test_holdout(self):
        offsets = np.array([41,42,43,44])
        means = offsets+np.exp2(np.arange(-3,4))[:,None]*10
        means[-1] += 80
        black,err = isp.fit(means)
        np.testing.assert_allclose(black,offsets)
        np.testing.assert_allclose(err,1)

    def test_no_registers(self):
        self.assertEqual([v[0] for v in isp.variants(np.ones(4),None)],
                         ['off','ccm','black','black_ccm'])

    @unittest.skipUnless((isp.OUT/'manifest.json').exists(),'requires local joint run')
    def test_sample_and_repeat(self):
        import json
        manifest = json.loads((isp.OUT/'manifest.json').read_text())
        cubes = list(map(Path,manifest['cubes']))
        self.assertEqual(manifest['host'],isp.sha(isp.HOST))
        for p in cubes:
            self.assertEqual(isp.sha(p),manifest['cubes'][str(p)])
        for path,meta in isp.inputs():
            grid = np.load(isp.OUT/f'{path.stem}.off.npy')
            cache = Path('build/look-cache')/(path.name+'.rgb16')
            if not cache.exists():
                import offline_looks
                full = offline_looks.render(path,cubes)
            else:
                full = np.memmap(cache,mode='r',dtype='u2',shape=(len(cubes)+1,3,480,640,3))
            np.testing.assert_array_equal(grid,full[:,:,3::8,3::8].reshape(grid.shape))
            if path.stem=='F_scene_0_level_0':
                for name,black,wb,flag in isp.variants(manifest['black'],meta):
                    if name in ('off','awb_ccm','double_ccm'):
                        _,repeat = isp.render(path,cubes,black,wb,flag)
                        np.testing.assert_array_equal(repeat,np.load(isp.OUT/f'{path.stem}.{name}.npy'))


if __name__=='__main__':
    unittest.main()
