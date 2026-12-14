"""Make an isolated replay input from one hash-checked native acquisition."""
import argparse
import hashlib
from pathlib import Path
import struct

from native_audit import audit
from offline_replay import require, sha


def fixture(folder, stage, target, *, evidence=None):
    receipt = folder.with_suffix(".sha256")
    expected = {line.split("  ",1)[1]: line[:64] for line in receipt.read_text().splitlines()}
    for name in ("registers.csv","operations.log","summary.json","frames.csv",stage+".dng",stage+".yuyv"):
        require(sha(folder/name)==expected[folder.name+"/"+name], name)
    if evidence is None:
        evidence = audit(folder)
    f = next(row for row in evidence["frames"] if row["stage"]==stage)
    require(f["stable"] and f["isp_stable"], "unstable native pair")
    gains = [f["pre"][k] for k in ("A34E","A34F","A350")]
    words = f["before"]["ccm_candidate"][:9]
    require(all(0 < v <= 255 and .25 <= v/gains[1] <= 4 for v in gains), "WB")
    path = folder/(stage+".dng")
    data = bytearray(path.read_bytes())
    require(hashlib.sha256(data).hexdigest()==f["raw_sha"], "changed original")
    count = struct.unpack_from("<H",data,8)[0]
    entries = {struct.unpack_from("<H",data,i)[0]:i for i in range(10,10+12*count,12)}
    require(270 not in entries and 12*count+26<=512 and not any(data[1900:2048]), "layout")
    tag, kind, n, pos = struct.unpack_from("<HHII",data,entries[50728])
    require((kind,n)==(5,3) and 512<=pos<=1876 and struct.unpack_from("<6I",data,pos)==(1,)*6, "neutral")
    for j,v in enumerate(gains):
        struct.pack_into("<II",data,pos+8*j,gains[1],v)
    words += [f["pre"][k] for k in ("3012","3014","3056","3058","305A","305C")]
    desc = ("Film3DS ISP1 "+''.join(f"{v&65535:04X}" for v in words)).encode()
    check = int.from_bytes(hashlib.md5(desc).digest()[:4],"little")
    desc += f" {check:08X}\0".encode()
    data[1900:1900+len(desc)] = desc
    start = entries[271]
    end = 14+12*count
    data[start+12:end+12] = data[start:end]
    struct.pack_into("<HHII",data,start,270,2,len(desc),1900)
    struct.pack_into("<H",data,8,count+1)
    require(data[2048:]==path.read_bytes()[2048:], "changed samples")
    with target.open("xb") as out:
        out.write(data)
    print(stage, f["raw_sha"], sha(target), gains, words)


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder",type=Path)
    parser.add_argument("stage",choices=[f"I_pair_{i}" for i in range(15)])
    parser.add_argument("target",type=Path)
    args=parser.parse_args()
    fixture(args.folder,args.stage,args.target)
