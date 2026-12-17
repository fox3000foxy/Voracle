#!/usr/bin/env python3
"""Build a Voracle runtime pack from a prepared directory."""
import argparse
import json
import re
import struct
import zipfile
from pathlib import Path

def require(condition, message):
    if not condition:
        raise ValueError(message)

def build(source, output):
    require(source.is_dir(), "Source must be a directory")
    files = {}
    for p in source.rglob("*"):
        require(not p.is_symlink(), f"Symlink: {p}")
        if p.is_file():
            files[p.relative_to(source).as_posix()] = p
    def metadata(name):
        require(name in files and files[name].stat().st_size <= 16*1024**2, f"Missing or oversized {name}")
        return json.loads(files[name].read_text(encoding="utf-8"))
    pack = metadata("pack.json")
    catalog = metadata("voice-catalog.json")
    require(pack["schema_version"] == catalog["schema_version"] == 1, "Unsupported schema")
    require(re.fullmatch(r"[a-z0-9][a-z0-9._-]{0,63}", pack["pack_id"]) and pack["pack_id"] != "official-flamingo", "Invalid or reserved pack ID")
    require(0 < len(pack["pack_name"]) <= 128 and not any(ord(c)<32 or ord(c)==127 for c in pack["pack_name"]), "Invalid pack name")
    require(re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", pack["version"]), "Invalid version")
    voices = catalog["voices"]
    ids = set()
    speakers = []
    for voice in voices:
        ident = voice["id"]
        require(re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", ident) and ident not in ids, "Invalid or duplicate voice ID")
        ids.add(ident)
        require(type(voice["speaker"]) is int and type(voice["pitch"]) is int and -12 <= voice["pitch"] <= 12, "Invalid speaker or pitch")
        require(isinstance(voice["label"], str) and bool(voice["label"].strip()), "Invalid voice label")
        speakers.append(voice["speaker"])
    require(sorted(speakers) == list(range(len(voices))) and catalog["default_voice"] in ids, "Invalid speaker sequence or default voice")
    sizes = {"phone.weights":14541440, "pitch.weights":7019116}
    if "models/vocoder-shared-v1.weights" in files:
        sizes["vocoder-shared-v1.weights"] = 17465356
        sizes.update({f"speaker-{i}.weights":1573888 for i in speakers})
    else:
        sizes.update({f"vocoder-{i}.weights":17465356 for i in speakers})
    expected = {"pack.json", "voice-catalog.json"} | {"models/"+n for n in sizes}
    for name, size in sizes.items():
        path = files.get("models/"+name)
        require(path is not None and path.stat().st_size == size, f"Missing or wrong size: {name} (expected {size} bytes)")
    optional = {"icon.png"} | {f"icons/{i}.png" for i in ids}
    require(set(files) <= expected | optional, f"Unexpected files: {set(files)-expected-optional}")
    for name in set(files) & optional:
        p = files[name]
        require(p.stat().st_size <= 1024**2, f"Oversized icon: {name}")
        with p.open("rb") as f:
            h = f.read(24)
        require(len(h)==24 and h[:16]==b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR", f"Invalid PNG: {name}")
        require(all(0 < n <= 512 for n in struct.unpack(">II",h[16:24])), f"Invalid dimensions: {name}")
    require(len(files)<=4096 and sum(p.stat().st_size for p in files.values())<=2*1024**3, "Archive limits exceeded")
    require(not output.resolve().is_relative_to(source.resolve()), "Output must be outside source directory")
    with zipfile.ZipFile(output, "x", compression=zipfile.ZIP_DEFLATED) as z:
        for name, p in sorted(files.items()):
            z.write(p,name)
    print(f"Created {output} ({len(voices)} voices)")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", nargs="?", type=Path)
    parser.add_argument("output", nargs="?", type=Path)
    args = parser.parse_args()
    try:
        build(args.source or Path(input("Pack directory: ")), args.output or Path(input("Output ZIP: ")))
    except (ValueError, KeyError, TypeError, OSError) as exc:
        parser.exit(1, f"Error: {exc}\n")

if __name__ == "__main__":
    main()
