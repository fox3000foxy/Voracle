Environmental Effects presets, sample rate 24 kHz.

Ambience recordings: La Sonotheque (https://lasonotheque.org/), CC0
per maintainer confirmation. Individual original source URLs and license
records have not been independently recovered. Recordings were adapted
into seamless mono Opus loops.

The native bridge decodes Ogg Opus 48 kHz on a background worker and
feeds a 250 ms PCM ring at 24 kHz. Output supports 24 and 48 kHz.
Profile changes take effect in the next session.

Storage: the .opus files are stored at 24 kHz / 32 kbps mono (the
pipeline only ever consumes 24 kHz; libopusfile decodes to 48 kHz
and the existing downsampler brings it back). The two longest
recordings (forest, strong wind in trees) are looped 120 s seamless
segments instead of their full ~6 min takes: the presets loop the
ambience indefinitely and sit 16-40 dB under the voice, so the
stored band/level above the 24 kHz working rate was pure weight.
Total: 12.2 MB -> 3.6 MB.
