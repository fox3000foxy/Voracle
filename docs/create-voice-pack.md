# Create your own Voracle voice pack

This tutorial takes existing Beatrice v2 models and packages them for Voracle
2.4.2 or newer on Android, Windows and Linux. No app rebuild is needed.
It does not cover training a voice model. Only use models you have permission
to use and distribute.

## 1. Prepare the native weights

If you already have Voracle-compatible native weights, skip the export.
For a compatible Beatrice v2 checkpoint and its trainer source tree, run
from the repository root:

```sh
python tools/beatrice/export_native.py checkpoint.gz /path/to/trainer native
```

The exporter requires PyTorch and the compatible trainer code. A generic
ONNX, RVC or MeanVC2 model cannot be used directly.

For multiple speakers, optionally deduplicate the vocoder weights:

```sh
python tools/beatrice/deduplicate_native.py native shared --count 2
```

Use the actual speaker count instead of 2. Use either full vocoders or
shared weights with speaker-specific weights, never both.

## 2. Create the pack metadata

Create a directory named my-pack and save this as pack.json:

```json
{"schema_version":1,"pack_id":"my-pack","pack_name":"My Voice Pack","version":"1.0.0"}
```

Choose a unique, stable lowercase pack ID. Do not use the reserved
official-flamingo ID. Keep the ID unchanged when releasing updates and
increment the version.

## 3. Define the voices

Save this as voice-catalog.json:

```json
{
  "schema_version": 1,
  "default_voice": "alice",
  "voices": [
    {"id":"alice","label":"Alice","speaker":0,"pitch":0},
    {"id":"bob","label":"Bob","speaker":1,"pitch":2}
  ]
}
```

For one voice, remove Bob. Speaker indices must start at zero and be
contiguous; they identify the exported model files, not arbitrary labels.
Voice IDs must be unique within the pack. Pitch is an integer from -12
to +12 semitones; start at zero and adjust by listening to representative
speech. The user can adjust pitch in Voracle afterwards.

## 4. Assemble the files

Copy the native weights into models/. For the two-voice full-vocoder example:

```text
my-pack/
  pack.json
  voice-catalog.json
  models/
    phone.weights
    pitch.weights
    vocoder-0.weights
    vocoder-1.weights
  icon.png                 (optional)
  icons/
    alice.png              (optional)
    bob.png                (optional)
```

For the shared format, replace both vocoder files with
vocoder-shared-v1.weights, speaker-0.weights and speaker-1.weights.
Each PNG must be at most 512 x 512 pixels and 1 MiB. A voice without
an icon inherits the pack icon, or the generic app icon.

## 5. Build and validate the ZIP

Run from the repository root:

```sh
python tools/create-voice-pack.py my-pack My-Voice-Pack.zip
```

The script checks metadata, model names and exact byte sizes, icons and
archive limits. It uses only Python's standard library. Run it without
arguments for an interactive prompt. A metadata-only starter directory
is available at templates/voice-pack/; copy it and supply your own models.

The ZIP must contain pack.json directly at its root, not inside my-pack/.
Do not include training checkpoints, README files or other extra files.
The script does not verify model quality or numerical compatibility.

## 6. Import and test

Open Voracle, select **Import voice pack** in the voice section, and choose
the ZIP. Select each new voice and test speech, pitch and switching between
voices. Restart the app to confirm persistence. To update the pack, import
a ZIP with the same pack ID and an equal or newer version.

## Troubleshooting

- Missing or unexpected weights: check the speaker indices and model format.
- Invalid metadata: check JSON syntax, IDs, version and default voice.
- Invalid icon: check PNG format, dimensions, size and matching voice ID.
- Pack rejected as already built in: choose your own unique pack ID.
- Voice sounds wrong despite successful import: check the exported checkpoint,
  speaker mapping and pitch. Structural validation cannot establish quality.

See [the full pack specification](voice-packs.md) for the exact runtime rules.
