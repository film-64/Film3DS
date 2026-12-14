"""Run parity tests on every matched natural pair, using the supplied looks."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tools"))
from isp_fixture import fixture
from native_audit import audit
from offline_replay import require

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("folder",type=Path)
parser.add_argument("looks",type=Path,nargs="+")
args = parser.parse_args()
evidence = audit(args.folder)
require(evidence["input"]=="film-native-pair/v2","expected I capture")
pairs = 0
for f in evidence["frames"]:
    if not (f["stable"] and f["isp_stable"]):
        continue
    with TemporaryDirectory() as tmp:
        photo = Path(tmp)/"shot.dng"
        fixture(args.folder,f["stage"],photo,evidence=evidence)
        subprocess.run([ROOT/"build/scene-replay",photo,*args.looks],
                       env={**os.environ,"FILM_TEST_FULL":"1"},check=True)
    pairs+=1
require(pairs>0,"no stable frames")
print(f"PASS {pairs} originals x {len(args.looks)} looks, preview vs resident and reopened output")
