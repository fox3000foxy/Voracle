"""Lossless v1 packing of the native Beatrice vocoder layout."""
import argparse
from pathlib import Path
import shutil

RANGES = ((595968, 1024), (2700800, 393216), (4449288, 393216),
          (6197776, 393216), (7946264, 393216))
SIZE = 17465356

def pack(source, target, count):
    target.mkdir(parents=True, exist_ok=True)
    base = (source / "vocoder-0.weights").read_bytes()
    if len(base) != SIZE:
        raise ValueError("Unexpected vocoder layout")
    common = bytearray(base)
    for offset, size in RANGES:
        common[offset:offset+size] = bytes(size)
    for i in range(count):
        data = (source / f"vocoder-{i}.weights").read_bytes()
        restored = bytearray(common)
        specific = bytearray()
        for offset, size in RANGES:
            chunk = data[offset:offset+size]
            specific.extend(chunk)
            restored[offset:offset+size] = chunk
        if restored != data:
            raise ValueError(f"Speaker {i}: unexpected differences outside conditioning")
        (target / f"speaker-{i}.weights").write_bytes(specific)
    (target / "vocoder-shared-v1.weights").write_bytes(common)
    for name in ("phone.weights", "pitch.weights"):
        shutil.copyfile(source / name, target / name)

if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    p.add_argument("target", type=Path)
    p.add_argument("--count", type=int, default=15)
    a = p.parse_args()
    if a.count < 1 or a.source.resolve() == a.target.resolve():
        p.error("Use a positive count and separate output directory")
    pack(a.source, a.target, a.count)
