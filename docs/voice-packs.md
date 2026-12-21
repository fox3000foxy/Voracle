# Voracle runtime voice packs

Imported voice packs let users add voices to a running Voracle installation
(Android and Qt desktop) without rebuilding the app.

Voracle is a single application with one fixed public identity
(`Voracle`, Android application ID `com.fox3000foxy.voracle`). There are no
build-time editions and no app-name/application-ID/icon overrides; the
built-in voices are the official Flamingo pack, staged by CI from a pinned
upstream ZIP (see below).

For a practical walkthrough, see [Create your own voice pack](create-voice-pack.md).

## Pack format

A pack is a ZIP with files at the root. As a convenience, a single
wrapper folder around the whole pack is also accepted (compressing the
pack folder in Explorer/Finder yields `pack.json` inside a folder
instead of at the root); nothing else may sit outside that folder
except OS junk entries (`__MACOSX/` resource forks, `.DS_Store`),
which are ignored:

```text
pack.json
voice-catalog.json
icon.png                     (optional)
icons/<voice_id>.png         (optional, one per voice)
models/phone.weights
models/pitch.weights
models/vocoder-shared-v1.weights
models/speaker-0.weights
```

Add one `speaker-N.weights` per voice, or use full `vocoder-N.weights`
files instead of the shared+specific pair — never mix the two formats.
Model files must have the exact sizes produced by
`tools/beatrice/export_native.py` (and `tools/beatrice/deduplicate_native.py`
for the shared format).

### pack.json

```json
{"schema_version":1,"pack_id":"mypack","pack_name":"My Pack","version":"1.0.0"}
```

- `pack_id` — stable identifier, `[a-z0-9][a-z0-9._-]*`, max 64 chars.
  It namespaces every voice in the pack as `<pack_id>:<voice_id>`, so pack
  voices can never collide with the 15 built-in voices or each other.
- `pack_name` — display name (no control characters, max 128 chars).
- `version` — `MAJOR.MINOR.PATCH`. Re-importing a pack requires an equal
  or newer version than the installed one.

### voice-catalog.json

```json
{"schema_version":1,"default_voice":"alice","voices":[{"id":"alice","label":"Alice","speaker":0,"pitch":2}]}
```

Same rules on both platforms: unique voice IDs, contiguous speaker
indices starting at zero, integer pitch offsets from -12 to 12, and
`default_voice` must name one of the pack's voices. Voice IDs are
`[A-Za-z0-9][A-Za-z0-9._-]*` (the `:` separator is reserved for
namespacing).

### Icons (optional)

- `icon.png` — pack icon, shown in pack management.
- `icons/<voice_id>.png` — per-voice icon, shown in the voice selector.
  `<voice_id>` must be a voice in the pack catalog.

Rules (enforced at import and when scanning installed packs, before any
image decoding):

- PNG only (signature + IHDR checked from the header bytes).
- At most 1 MiB per image and at most 512×512 px (actual PNG dimensions).
- Strict safe paths and catalog membership: no `icons/` entries other
  than `<voice_id>.png` for catalog voices, no duplicates.

Iconless packs remain fully valid — including older packs with no icons —
and render with a generic fallback (the Voracle app icon). A voice without
its own icon inherits its pack icon when present, then the generic
fallback. Only the listed files may appear in the ZIP; anything else is
rejected.

## Import safety

Both platforms apply the same validation before anything is installed:

- Strict ZIP entry checks: no absolute paths, no `..`, no drive letters,
  no duplicate entries, no symlinks, at most 4096 entries and 2 GiB
  uncompressed. Backslashes in entry names are normalized to `/` before
  validation, so archives created by Windows tools import the same as
  POSIX ones. Only `pack.json`, `voice-catalog.json`, `icon.png`,
  `icons/<voice_id>.png` and `models/*.weights` are allowed.
- Exact model set and sizes; unexpected or missing files are rejected.
- Metadata (`pack.json`, `voice-catalog.json`) is size-capped (16 MiB);
  icons are capped at 1 MiB and header-validated as above.
- Extraction goes to a staging directory with SHA-256 verified model
  files and a `manifest.json`; a failed import never touches an existing
  installation, and a newer version atomically replaces the old one.

## Where packs live

- Android: `filesDir/voice-packs/<pack_id>/` — survives restarts and app
  updates, removed with the app data.
- Desktop (Qt and FLTK share the directory): `<AppDataLocation>/voice-packs/<pack_id>/`.
  Because no application name is set, Qt derives the app subfolder from
  the executable name: `~/.local/share/voracle-desktop/voice-packs/`
  on Linux and `%APPDATA%\voracle-desktop\voice-packs\` on Windows.
  The FLTK build uses the identical roots, so packs imported by either
  frontend are visible in the other. (Packs imported by older FLTK
  builds under `Voracle/voice-packs` are still listed and removable.)

Each pack is loaded from its own `models/` directory, so a pack voice
never reuses files from the built-in set or from another pack.

## Using packs

- Android: **Import voice pack** in the main voice section; imported packs
  are listed there (with their pack icon when supplied) with a **Delete**
  button. The voice selector shows each voice's icon when supplied.
- Desktop: **Import voice pack** under the voice selector in the main
  page; imported packs are listed (with their pack icon when supplied)
  with a **Delete** button. The voice selector shows each voice's icon
  when supplied.

Built-in voices cannot be deleted — only imported packs can. Deleting the
pack that owns the currently selected voice falls back to the default
built-in voice.

Only distribute models you have permission to share.

## Official Flamingo pack

The 15 `[Official] Flamingo Pack` voices ship **built in** — assets on
Android, `models/` next to the executable (plus the embedded catalog) on
desktop. CI pins the official upstream ZIP
(`Official-Flamingo-Runtime-Pack.zip`, SHA-256
`a9e1f1ad0d7087c91b48b53c492871a905db9b04de6fa266b7f5bf6857c77b0f`, release
`models-beatrice-native-v1`) and stages the built-in catalog/models from it with
`tools/official-flamingo-pack.py stage`. The canonical runtime ZIP contains
`pack.json`, `voice-catalog.json`, optional icons and `models/*.weights`.
Because those voices
are already built in, both importers refuse the reserved pack id
`official-flamingo` at import, scan and delete time, so importing the
canonical ZIP can never duplicate (or delete) the built-in voices.
Runtime packs with any other id import normally.
