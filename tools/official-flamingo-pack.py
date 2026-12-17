#!/usr/bin/env python3
"""Stage/convert the official Flamingo pack (Official-Flamingo-Pack.zip).

Voracle is a single fixed-identity application: there are no build-time
editions, app-name/id/icon overrides, or edition tooling. The pinned
official ZIP is only the upstream source asset for the built-in voices;
CI downloads it, verifies its SHA-256, and stages the built-in catalog and
models from it (no separate model tarball). It is also the source of the
canonical runtime voice-pack ZIP.

Two jobs share one strict reader for the pinned source format
(edition.json + voice-catalog.json + icon.* + models/*.weights, plus
optional runtime icons):

  runtime  Convert the pinned ZIP (or a directory with the same layout)
           into the canonical runtime voice-pack ZIP described in
           docs/voice-packs.md: pack.json and voice-catalog.json at the
           root, optional icon.png and icons/<voice_id>.png, and
           models/*.weights under models/. edition.json and icon.ico are
           dropped (upstream source metadata, not runtime data). A source
           icon.png / icons/*.png is carried over only if it satisfies the
           runtime icon rules (PNG, <= 1 MiB, <= 512x512, per-voice icons
           must name a catalog voice); otherwise conversion fails. The
           source is only read, never modified. Entry order, timestamps
           and permissions are fixed, so the entry list and uncompressed
           contents are reproducible.

  stage    Stage the built-in voice-catalog.json and/or models/*.weights
           from the pinned ZIP. Source icons are ignored here: built-in
           voices render with the generic fallback icon.

Validation mirrors the runtime importers: exact model set/sizes,
contiguous speaker indices, integer pitch in -12..12, unique voice IDs,
safe ZIP entry names, no duplicates/symlinks.
"""
import argparse
import hashlib
import json
import re
import shutil
import sys
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

OFFICIAL_PACK_ID = "official-flamingo"
FIXED_DATE = (1980, 1, 1, 0, 0, 0)
MAX_TOTAL = 2 * 1024 ** 3
MAX_ENTRIES = 4096

# Runtime pack icons (docs/voice-packs.md): PNG only, capped in bytes and in
# actual pixel dimensions, checked from the PNG header before any decode.
MAX_ICON_BYTES = 1024 * 1024
MAX_ICON_DIMENSION = 512
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"

PHONE, PITCH = 14541440, 7019116
SHARED_VOCODER, SPEAKER = 17465356, 1573888

VOICE_ID_RE = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*\Z")
PACK_ID_RE = re.compile(r"[a-z0-9][a-z0-9._-]*\Z")
VERSION_RE = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+\Z")
APPID_RE = re.compile(r"[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z][A-Za-z0-9_]*)+\Z")
RESERVED = {"con", "prn", "aux", "nul"} | {f"com{i}" for i in range(1, 10)} | {f"lpt{i}" for i in range(1, 10)}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def clean_text(value, message, max_len):
    require(isinstance(value, str) and value.strip() and len(value) <= max_len
            and not any(ord(c) < 32 for c in value), message)


def valid_pack_id(pack_id):
    return (isinstance(pack_id, str) and 1 <= len(pack_id) <= 64
            and PACK_ID_RE.match(pack_id) and ".." not in pack_id
            and pack_id[-1].isalnum() and pack_id.split(".")[0] not in RESERVED)


def validate_catalog(catalog):
    """Return voice count; catalog must satisfy the runtime import rules."""
    require(isinstance(catalog, dict) and catalog.get("schema_version") == 1, "Invalid voice catalog")
    voices = catalog.get("voices")
    require(isinstance(voices, list) and voices, "Invalid voice catalog")
    ids = set()
    for v in voices:
        require(isinstance(v, dict), "Invalid voice catalog")
        vid = v.get("id")
        require(isinstance(vid, str) and len(vid) <= 64 and VOICE_ID_RE.match(vid)
                and ".." not in vid and vid[-1].isalnum(), "Invalid voice ID")
        require(vid not in ids, "Duplicate voice ID")
        ids.add(vid)
        clean_text(v.get("label"), "Invalid voice label", 256)
        require(type(v.get("speaker")) is int, "Invalid speaker index")
        require(type(v.get("pitch")) is int and -12 <= v["pitch"] <= 12, "Invalid pitch")
    require(sorted(v["speaker"] for v in voices) == list(range(len(voices))),
            "Speaker indices must be contiguous")
    require(catalog.get("default_voice") in ids, "Invalid default voice")
    return len(voices)


def png_dimensions(data, label):
    """(width, height) from the PNG header only; rejects non-PNG/oversized."""
    require(len(data) >= 24 and data[:8] == PNG_SIGNATURE, f"Invalid PNG icon: {label}")
    require(data[12:16] == b"IHDR", f"Invalid PNG icon: {label}")
    width = int.from_bytes(data[16:20], "big")
    height = int.from_bytes(data[20:24], "big")
    require(1 <= width <= MAX_ICON_DIMENSION and 1 <= height <= MAX_ICON_DIMENSION,
            f"PNG icon too large: {label} ({width}x{height})")
    return width, height


def validate_source_meta(meta):
    # Fields of the pinned official source file; validated, then only
    # pack_name/version_name are reused for the runtime pack metadata.
    require(isinstance(meta, dict) and meta.get("schema_version") == 1, "Unsupported source schema")
    clean_text(meta.get("pack_name"), "Invalid pack name", 128)
    clean_text(meta.get("title"), "Invalid title", 512)
    require(isinstance(meta.get("android_application_id"), str)
            and APPID_RE.match(meta["android_application_id"]), "Invalid Android application ID")
    require(isinstance(meta.get("version_name"), str)
            and VERSION_RE.match(meta["version_name"]), "Invalid version")
    code = meta.get("version_code")
    require(type(code) is int and 0 < code <= 2100000000, "Invalid version code")


def expected_models(files, voice_count):
    sizes = {"phone.weights": PHONE, "pitch.weights": PITCH}
    if "vocoder-shared-v1.weights" in files:
        sizes["vocoder-shared-v1.weights"] = SHARED_VOCODER
        sizes.update({f"speaker-{i}.weights": SPEAKER for i in range(voice_count)})
    else:
        sizes.update({f"vocoder-{i}.weights": SHARED_VOCODER for i in range(voice_count)})
    require(set(files) == set(sizes), "Unexpected or missing model files")
    return sizes


class Source:
    """Read-only official pack source (ZIP file or directory), validated."""

    def __init__(self, path, need_icons=False):
        self.path = Path(path)
        require(self.path.exists(), f"Missing pack source: {path}")
        if self.path.is_dir():
            self._open = None
            self._names = self._dir_names()
        else:
            self._open = zipfile.ZipFile(self.path)
            self._names = self._zip_names()
        require(("edition.json" in self._names) != ("pack.json" in self._names), "Expected exactly one pack metadata file")
        require("voice-catalog.json" in self._names, "Missing voice-catalog.json")
        if "pack.json" in self._names:
            self.meta = self._load_json("pack.json")
            require(self.meta.get("schema_version") == 1 and self.meta.get("pack_id") == OFFICIAL_PACK_ID, "Invalid official runtime metadata")
            require(isinstance(self.meta.get("pack_name"), str) and isinstance(self.meta.get("version"), str), "Invalid official runtime metadata")
            require("icon.ico" not in self._names, "Legacy icon in runtime pack")
            self.meta["version_name"] = self.meta["version"]
        else:
            self.meta = self._load_json("edition.json")
            validate_source_meta(self.meta)
        self.catalog_bytes = self.read("voice-catalog.json")
        catalog = json.loads(self.catalog_bytes.decode("utf-8"))
        self.voice_count = validate_catalog(catalog)
        self.voice_ids = [v["id"] for v in catalog["voices"]]
        if need_icons:
            # Only the runtime conversion carries icons over; staging for
            # built-ins ignores them (generic fallback renders instead).
            self._validate_source_icons()
        model_files = {n[len("models/"):] for n in self._names if n.startswith("models/")}
        self.sizes = expected_models(model_files, self.voice_count)
        for name, size in self.sizes.items():
            require(self.size(f"models/{name}") == size, f"Invalid model: {name}")

    # -- ZIP ---------------------------------------------------------------
    def _zip_names(self):
        z = self._open
        infos = z.infolist()
        require(len(infos) <= MAX_ENTRIES, "Too many ZIP entries")
        seen, total = set(), 0
        for info in infos:
            name = info.filename
            path = PurePosixPath(name)
            require(name and not path.is_absolute() and ".." not in path.parts
                    and "\\" not in name and ":" not in name, f"Unsafe ZIP path: {name}")
            require(name not in seen, f"Duplicate ZIP entry: {name}")
            require((info.external_attr >> 16) & 0o170000 != 0o120000, f"ZIP symlink forbidden: {name}")
            seen.add(name)
            total += info.file_size
            require(total <= MAX_TOTAL, "Pack exceeds 2 GiB")
        allowed_root = {"pack.json", "edition.json", "voice-catalog.json", "icon.png", "icon.ico"}
        for name in seen:
            if name.endswith("/"):
                require(name in ("models/", "icons/", "./", "models", "icons"),
                        f"Unexpected directory: {name}")
                continue
            if name.startswith("icons/"):
                icon = name[6:]
                require("/" not in icon and icon.endswith(".png"), f"Unexpected entry: {name}")
                continue
            require(name in allowed_root or (name.startswith("models/") and "/" not in name[7:]),
                    f"Unexpected entry: {name}")
        return {info.filename.rstrip("/") for info in infos if not info.filename.endswith("/")}

    # -- directory ----------------------------------------------------------
    def _dir_names(self):
        names = set()
        for entry in sorted(self.path.iterdir()):
            require(not entry.is_symlink(), f"Symlink in pack directory: {entry.name}")
            if entry.is_dir():
                require(entry.name in ("models", "icons"), f"Unexpected directory: {entry.name}")
                for sub in sorted(entry.iterdir()):
                    require(sub.is_file() and not sub.is_symlink(), f"Unexpected entry: {entry.name}/{sub.name}")
                    if entry.name == "icons":
                        require(sub.name.endswith(".png"), f"Unexpected entry: icons/{sub.name}")
                    names.add(f"{entry.name}/{sub.name}")
            elif entry.name in ("pack.json", "edition.json", "voice-catalog.json", "icon.png", "icon.ico"):
                require(entry.is_file(), f"Unexpected entry: {entry.name}")
                names.add(entry.name)
            else:
                raise ValueError(f"Unexpected entry: {entry.name}")
        return names

    def _validate_source_icons(self):
        """Check carried icons against the runtime rules (membership + PNG)."""
        names = self._names
        if "icon.png" in names:
            require(self.size("icon.png") <= MAX_ICON_BYTES, "PNG icon too large: icon.png")
            png_dimensions(self.read("icon.png")[:24], "icon.png")
        for name in sorted(names):
            if not name.startswith("icons/"):
                continue
            voice_id = name[6:-4]
            require(voice_id in self.voice_ids, f"Icon for unknown voice: {name}")
            require(self.size(name) <= MAX_ICON_BYTES, f"PNG icon too large: {name}")
            png_dimensions(self.read(name)[:24], name)

    def icon_names(self):
        """Runtime icon entries to carry over, in canonical order."""
        result = []
        if "icon.png" in self._names:
            result.append("icon.png")
        for voice_id in self.voice_ids:
            if f"icons/{voice_id}.png" in self._names:
                result.append(f"icons/{voice_id}.png")
        return result

    # -- access --------------------------------------------------------------
    def _load_json(self, name):
        try:
            return json.loads(self.read(name).decode("utf-8"))
        except Exception as exc:
            raise ValueError(f"Invalid {name}: {exc}") from exc

    def size(self, name):
        if self._open is not None:
            return self._open.getinfo(name).file_size
        return (self.path / name).stat().st_size

    def read(self, name):
        with self.open(name) as stream:
            return stream.read()

    def open(self, name):
        if self._open is not None:
            return self._open.open(name)
        return open(self.path / name, "rb")

    def model_order(self):
        order = ["phone.weights", "pitch.weights"]
        if "vocoder-shared-v1.weights" in self.sizes:
            order.append("vocoder-shared-v1.weights")
            order.extend(f"speaker-{i}.weights" for i in range(self.voice_count))
        else:
            order.extend(f"vocoder-{i}.weights" for i in range(self.voice_count))
        return order

    def close(self):
        if self._open is not None:
            self._open.close()
            self._open = None


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def add_entry(zf, name, data=None, source=None, source_name=None):
    info = zipfile.ZipInfo(name, date_time=FIXED_DATE)
    info.create_system = 3
    info.external_attr = 0o100644 << 16
    info.compress_type = zipfile.ZIP_DEFLATED
    with zf.open(info, "w") as out:
        if data is not None:
            out.write(data)
        else:
            with source.open(source_name) as stream:
                shutil.copyfileobj(stream, out, 1024 * 1024)


def cmd_runtime(args):
    require(valid_pack_id(args.pack_id), "Invalid pack ID")
    source = Source(args.edition_zip, need_icons=True)
    try:
        out = Path(args.out)
        require(not (out.exists() and not args.force), f"Output exists (use --force): {out}")
        if source._open is not None:
            require(out.resolve() != source.path.resolve(), "Output must differ from the source ZIP")
        pack_meta = {
            "schema_version": 1,
            "pack_id": args.pack_id,
            "pack_name": source.meta["pack_name"],
            "version": source.meta["version_name"],
        }
        pack_bytes = (json.dumps(pack_meta, ensure_ascii=False, sort_keys=True,
                                 separators=(",", ":")) + "\n").encode("utf-8")
        out.parent.mkdir(parents=True, exist_ok=True)
        tmp = None
        try:
            with tempfile.NamedTemporaryFile(prefix="." + out.name + ".", suffix=".tmp",
                                             dir=out.parent, delete=False) as handle:
                tmp = Path(handle.name)
            carried_icons = source.icon_names()
            with zipfile.ZipFile(tmp, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
                add_entry(zf, "pack.json", data=pack_bytes)
                add_entry(zf, "voice-catalog.json", data=source.catalog_bytes)
                for entry_name in carried_icons:
                    add_entry(zf, entry_name, source=source, source_name=entry_name)
                for name in source.model_order():
                    add_entry(zf, f"models/{name}", source=source, source_name=f"models/{name}")
            # Verify the written archive before publishing it.
            expected_names = ["pack.json", "voice-catalog.json"] + carried_icons + \
                             [f"models/{n}" for n in source.model_order()]
            with zipfile.ZipFile(tmp) as zf:
                require(zf.namelist() == expected_names, "Runtime pack entry list mismatch")
                require(zf.testzip() is None, "Runtime pack CRC check failed")
                require(json.loads(zf.read("pack.json").decode("utf-8")) == pack_meta,
                        "Runtime pack.json mismatch")
                require(zf.read("voice-catalog.json") == source.catalog_bytes,
                        "Runtime catalog mismatch")
                for entry_name in carried_icons:
                    require(zf.read(entry_name) == source.read(entry_name),
                            f"Runtime icon mismatch: {entry_name}")
                    png_dimensions(zf.read(entry_name)[:24], entry_name)
                for name in source.model_order():
                    require(zf.getinfo(f"models/{name}").file_size == source.sizes[name],
                            f"Runtime pack model size mismatch: {name}")
            tmp.replace(out)
            tmp = None
        finally:
            if tmp is not None and tmp.exists():
                tmp.unlink()
        print(f"created {out} sha256={sha256_file(out)} bytes={out.stat().st_size} "
              f"entries={len(expected_names)} pack_id={args.pack_id} "
              f"pack_name={pack_meta['pack_name']!r} version={pack_meta['version']}")
    finally:
        source.close()


def cmd_stage(args):
    require(args.catalog_out or args.models_dir, "Nothing to stage: pass --catalog-out and/or --models-dir")
    source = Source(args.zip)
    try:
        if args.catalog_out:
            dest = Path(args.catalog_out)
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(source.catalog_bytes)
            print(f"staged catalog -> {dest}")
        if args.models_dir:
            models_dir = Path(args.models_dir)
            models_dir.mkdir(parents=True, exist_ok=True)
            hashes = {}
            for name in source.model_order():
                digest = hashlib.sha256()
                with source.open(f"models/{name}") as stream, open(models_dir / name, "wb") as out:
                    while True:
                        chunk = stream.read(1024 * 1024)
                        if not chunk:
                            break
                        digest.update(chunk)
                        out.write(chunk)
                hashes[name] = digest.hexdigest()
            manifest = models_dir / "manifest.json"
            if args.manifest:
                manifest.write_text(json.dumps(hashes, sort_keys=True) + "\n")
                print(f"staged {len(hashes)} models + manifest -> {models_dir}")
            else:
                if manifest.exists():
                    manifest.unlink()
                print(f"staged {len(hashes)} models -> {models_dir}")
    finally:
        source.close()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="command", required=True)

    runtime = sub.add_parser("runtime", help="official pack ZIP/dir -> canonical runtime pack ZIP")
    runtime.add_argument("--edition-zip", required=True, help="official pack ZIP or directory (read-only)")
    runtime.add_argument("--out", required=True, help="runtime pack ZIP to create")
    runtime.add_argument("--pack-id", default=OFFICIAL_PACK_ID,
                         help=f"runtime pack_id (default: {OFFICIAL_PACK_ID})")
    runtime.add_argument("--force", action="store_true", help="replace --out if it already exists")
    runtime.set_defaults(func=cmd_runtime)

    stage = sub.add_parser("stage", help="stage catalog/models from the pinned official ZIP")
    stage.add_argument("--zip", required=True, help="official Flamingo pack ZIP")
    stage.add_argument("--catalog-out", help="write voice-catalog.json here")
    stage.add_argument("--models-dir", help="write models/*.weights here")
    stage.add_argument("--manifest", action="store_true",
                       help="also write manifest.json with SHA-256 per model")
    stage.set_defaults(func=cmd_stage)

    args = parser.parse_args(argv)
    try:
        args.func(args)
    except (ValueError, KeyError, zipfile.BadZipFile) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
