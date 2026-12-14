"""Build optional CRC-bound Film3DS shot WB records from stable natural pairs."""
from pathlib import Path
import struct
import sys
import zlib
import numpy as np
from native_audit import audit
from offline_replay import require, sha


def export(folder, out):
    out.mkdir(parents=True, exist_ok=True)
    for frame in audit(folder)['frames']:
        if not frame['stable']:
            continue
        raw = folder / (frame['stage'] + '.dng')
        require(sha(raw) == frame['raw_sha'], 'DNG identity mismatch')
        keys = ('A34E', 'A34F', 'A350')
        gains = [frame['pre'][k] for k in keys]
        require(gains == [frame['post'][k] for k in keys] and
                all(0 < x <= 255 and .25 <= x / gains[1] <= 4 for x in gains),
                'invalid or unstable gains')
        pixels = np.frombuffer(raw.read_bytes(), dtype='<u2', offset=2048)
        wire = np.column_stack((pixels >> 2, pixels & 3)).astype('u1')
        crc = zlib.crc32(wire, zlib.crc32(struct.pack('<III', 640, 480, 4)))
        record = struct.pack('<5sI3B', b'F3WB1', crc, *gains)
        data = record + struct.pack('<I', zlib.crc32(record))
        path = out / f'{crc:08x}.f3wb'
        require(not path.exists() or path.read_bytes() == data, 'conflicting WB')
        path.write_bytes(data)
        print(raw.stem, path.name)


if __name__ == '__main__':
    export(Path(sys.argv[1]), Path(sys.argv[2]))
