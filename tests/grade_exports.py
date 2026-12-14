"""Check all shipped LUTs through fresh decode, scene reuse and reseeding."""
from pathlib import Path
import subprocess
import sys
import tempfile

from PIL import Image


def verify(raw, media):
    cubes = sorted((media / 'luts').glob('*.cube'))
    if len(cubes) != 11:
        raise ValueError(f'Expected 11 LUTs, got {len(cubes)}')
    with tempfile.TemporaryDirectory() as folder:
        subprocess.run(['build/grade-exports', raw, folder, media / 'grain/pan400.f3gt', *cubes],
                       check=True)
        for i, cube in enumerate(cubes):
            fresh, cached, seeded = [Path(folder) / f'{i:02d}-{j}.jpg' for j in range(3)]
            if fresh.read_bytes() != cached.read_bytes():
                raise ValueError(f'{cube}: cached output differs')
            with Image.open(fresh) as a, Image.open(seeded) as b:
                if any(im.size != (640, 480) or im.mode != 'RGB' for im in (a, b)):
                    raise ValueError(f'{cube}: unexpected JPEG format')
                if a.tobytes() == b.tobytes():
                    raise ValueError(f'{cube}: seed had no effect')
            print('PASS', cube.stem)


if __name__ == '__main__':
    verify(Path(sys.argv[1]), Path(sys.argv[2]))
