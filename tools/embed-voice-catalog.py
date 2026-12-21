#!/usr/bin/env python3
"""Regenerate apps/desktop/voice-catalog-embedded.h from the shared
built-in catalog (android/app/src/main/assets/voice-catalog.json).
Run from the repo root after editing that catalog."""
import pathlib
src = pathlib.Path("android/app/src/main/assets/voice-catalog.json").read_bytes()
out = pathlib.Path("apps/desktop/voice-catalog-embedded.h")
body = ",".join(f"0x{b:02x}" for b in src)
out.write_text(f"""#pragma once
// Built-in voice catalog, embedded in the FLTK binary exactly like the
// Qt build embeds it via assets.qrc (:/voracle/voice-catalog.json).
// Generated content mirrors android/app/src/main/assets/voice-catalog.json;
// regenerate with tools/embed-voice-catalog.py when the catalog changes.
static const unsigned char kBuiltinVoiceCatalogJson[] = {{{body}}};
static const unsigned int kBuiltinVoiceCatalogJsonLen = {len(src)};
""")
print(f"wrote {out} ({len(src)} bytes)")
