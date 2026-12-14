"""Measure scene-linear contrast transfer with masks fixed by the unfiltered scene."""
import hashlib
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import numpy as np

root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root/"tools"))
from isp_fixture import fixture
from native_audit import audit

folder=Path(sys.argv[1])
evidence=audit(folder)
assert evidence["input"]=="film-native-pair/v2"
results=[]
digest=hashlib.sha256()
for f in evidence["frames"]:
    if not (f["stable"] and f["isp_stable"]):
        continue
    with TemporaryDirectory() as tmp:
        photo=Path(tmp)/"shot.dng"
        fixture(folder,f["stage"],photo,evidence=evidence)
        data=subprocess.check_output([root/"build/noise-quality",photo])
    digest.update(data)
    rgb=np.frombuffer(data,np.float32).reshape(3,480,640,3)
    assert np.isfinite(rgb).all()
    y=rgb @ [.2126,.7152,.0722]
    c=rgb[:,:,:,(0,2)]-rgb[:,:,:,1:2]
    metrics=[]
    for signal in (y,c):
        diff=np.concatenate([(signal[:,4:]-signal[:,:-4]).reshape(3,-1),
                             (signal[:,:,4:]-signal[:,:,:-4]).reshape(3,-1)],axis=1)
        # Fixed high-contrast samples, horizontal and vertical, four pixels apart.
        mask=abs(diff[0])>=np.quantile(abs(diff[0]),.95)
        ref=diff[0,mask].astype(float)
        assert ref@ref>0
        metrics.extend((diff[1:,mask]@ref)/(ref@ref))
    # Intermediate-contrast luma over 2x2 blocks, excluding the strongest edges.
    blocks=y.reshape(3,240,2,320,2).mean(axis=(2,4))
    detail=np.concatenate([np.diff(blocks,axis=a).reshape(3,-1) for a in (1,2)],axis=1)
    lo,hi=np.quantile(abs(detail[0]),[.75,.95])
    band=(abs(detail[0])>=lo)&(abs(detail[0])<hi)
    ref=detail[0,band]
    assert ref@ref>0
    metrics.extend((detail[1:,band]@ref)/(ref@ref))
    print(f["stage"],*metrics)
    results.append(metrics)
assert len(results)==11
print("minimum Y50 Y100 C50 C100 detail50 detail100",np.min(results,axis=0))
print("scene SHA256",digest.hexdigest())
# Regression floors for this fixed archive only, not a noise-free reference.
assert np.all(np.min(results,axis=0)>[.995,.99,.85,.75,.85,.70])
assert np.max(results)<1.02
