"""The difference is signed, computed per channel without uint8 wraparound."""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"tools"))
from jpeg_roundtrip import errors, np

a = np.array([[[255, 1, 1], [0, 1, 1]]], dtype=np.uint8)
b = np.array([[[0, 1, 4], [255, 1, 5]]], dtype=np.uint8)
m = errors(a, b)
assert m["R"] == dict(bias=0, mae=255, rmse=255, p99=255, peak=255)
assert not any(m["G"].values())
assert m["B"] == dict(bias=3.5, mae=3.5, rmse=12.5**.5, p99=4, peak=4)
assert errors(b,a)["B"]["bias"] == -3.5
try:
    errors(a,b[:,:1])
except (ValueError, AssertionError):
    pass
else:
    raise AssertionError("geometry mismatch accepted")
