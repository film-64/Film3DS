"""Reproduce the registered shot-noise slopes with entire scenes held out."""
import sys
from pathlib import Path
import numpy as np
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from camera_runtime_contract import CONTRACT_MATRIX
from scene_noise import measure

rows = measure(Path(sys.argv[1])) + measure(Path(sys.argv[2]))
slopes = CONTRACT_MATRIX["film-raw-isp/v1"]["noise_slopes"]
for phase, registered in zip(("R","Gr","Gb","B"),slopes):
    samples = [r for r in rows if r[1]==phase]
    group = np.array([4 if r[0].startswith("I_pair_") else int(r[0].split("_")[2]) for r in samples])
    assert set(group)==set(range(5))
    gain, level, sigma = np.array([r[2:5] for r in samples]).T
    assert gain.min()==32 and gain.max()==54
    errors=[]
    for x in (level,level*gain/40):
        mae=[]
        for i in range(5):
            test=group==i
            train=x[~test]
            b=train@(sigma[~test]**2)/(train@train)
            mae.append(abs(np.sqrt(x[test]*b)-sigma[test]).mean())
        errors.append(np.mean(mae))
    slope=x@(sigma**2)/(x@x)
    assert abs(registered-slope)<1e-8 and errors[1]<errors[0]
    print(f"{phase}: {len(samples)} bins, slope {slope:.8f}, sigma MAE {errors[0]:.4f} -> {errors[1]:.4f} DN")
