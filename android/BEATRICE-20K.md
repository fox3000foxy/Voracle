# Beatrice 20k — intégration Android (15 voix FR multispeaker)

> Propriétaire : agent intégration Android. Ne pas modifier le moteur
> partagé (`engine/`) : l'interface lue est
> `engine/include/voracle_audio.h` + `audio_pipeline.hpp` (origin/main),
> en lecture seule.

## Source

- Export : `/partitions/donnees/beatrice-fr-multispeaker/results/output/paraphernalia_data_00020000/`
  (`phone_extractor.bin`, `pitch_estimator.bin`, `waveform_generator.bin`,
  `speaker_embeddings.bin`, `embedding_setter.bin`,
  `beatrice_paraphernalia_data_00020000.toml`, version `2.0.0-rc.0`).
- Ordre des speakers = `voice.N` du `.toml` :
  `axel harper justus lina maelle malo noe quinn sebastien siwis skye solara tom tristan zoe`
  (même ordre que `test15.py`).
- Pitch : `pitch-manifest.json` (provisional WORLD DIO/StoneMask vs
  Record-17), appliqué en **additif** au pitch utilisateur
  (`user + default`, clamp ±12). **Pas de formant shift.**
- Poids existants réutilisés tels quels, aucune ré-exportation.

## Backend

Runtime ONNX pur Kotlin (port du moteur Beatrice de référence
`~/voracle-public` Android, lui-même porté de beatrice-web MIT) :
`engine/` (Layouts, Model, Proto, Fft, PitchDsp, WaveformSynth,
Rc0Graphs, OrtSession, Rc0Processor, LiveProcessor) +
`audio/RnNoise.kt` + `hook/StreamResampler.kt`, package
`com.fox3000foxy.voracle.*`. Fichiers propres à Voracle :
`engine/BeatriceAdapter.kt`, `engine/BeatriceVoices.kt`.
Pas de binaire `libbeatrice.a` (non redistribuable, mono-speaker).

Chaîne audio (optimisations origin/main conservées : FIFO + fondus 5 ms
côté route, RNNoise pré/post, resampling streaming) :
48 kHz → 16 kHz → hops 160 → RNNoise pré (opt.) → Rc0 (2 trames
d'avance, 10 ms/trame) → RNNoise post (opt.) → 24 kHz → outputRate.

## Routage

Android utilise exclusivement les 15 voix Beatrice (`b20_<voix>`).
Les anciennes sélections sont migrées vers leur équivalent ou Skye.
RNNoise pré/post et pitch relatif restent disponibles. Les anciens profils
MeanVC2 ne sont plus proposés ; import custom non pris en charge.

## Assets APK

- `assets/beatrice20k/` : 5 `.bin` + `.toml` + `pitch-manifest.json`
  (~21 Mo). Copiés vers `filesDir/beatrice20k/` au premier usage
  (cache par nom, pas de SHA à chaque démarrage).
- `libs/onnxruntime-api.jar` (1.26.0) + `jniLibs/arm64-v8a/*.so`
  à fournir localement ; `voracle_noise` compilé par le CMake
  existant (seule cible JNI, `engine/` intact).

## Build local

Les poids `.bin` et bibliothèques ONNX Runtime `.so` ne sont pas inclus
au commit. Les fournir aux emplacements ci-dessus avant compilation.
Le JAR API est inclus. Utiliser `-PrnnoiseRoot` pour RNNoise.
