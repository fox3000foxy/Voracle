# Voice bank

The bank is a set of static files served from a GitHub release; there is no server.
The desktop app reads it from the address in `apps/fltk/cloud-bank.cpp`. Set
`VORACLE_BANK_URL` to use another copy (a folder served over HTTP is enough).

| File | Content |
| --- | --- |
| `index.json` | list of voices, file sizes and SHA-256 digests |
| `portraits.bin` | every portrait (JPEG), addressed by offset |
| `phone.weights`, `pitch.weights`, `vocoder-shared-v1.weights` | weights shared by all voices |
| `speaker-N.weights` | one voice |
| `preview-N.wav` | sample of that voice, 24 kHz mono 16-bit |

`core/voice-bank.hpp` describes the index and `parseBankIndex` rejects anything unexpected.
Each file is downloaded under a temporary name, then kept only if its size and SHA-256 match.
The phone and pitch weights are copied from the app when they are identical.

Installed voices are stored next to the voice packs, in `voice-bank/models`.
Removing a voice deletes only its `speaker-N.weights`.

## Origin of the voices

The voices are 196 of the 200 LibriTTS-R speakers (CC BY 4.0) of the official Beatrice 2 base checkpoint
(MIT, `151_checkpoint_libritts_r_200_02750000`). Its authors also list ReazonSpeech, VocalSet and
the DNS Challenge noises among the pretraining data. Names, portraits and default pitches were chosen for Voracle:
they say nothing about the people who recorded the corpus.
