# third_party/rnnoise — provenance de l'arbre RNNoise préparé

Arbre RNNoise 0.2 préparé pour le build Android (arm64-v8a), assemblé le
09/12/2026. Voir `MODELS.md` (section RNNoise) pour le détail complet et
les SHA-256.

## Source

Archive Debian `rnnoise_0.2+ds.orig.tar.xz` (19 277 416 o) :

- URL : https://deb.debian.org/debian/pool/main/r/rnnoise/rnnoise_0.2+ds.orig.tar.xz
- SHA-256 : `db2718ee4a0b294bfbbe198fe94aabfdc8cd0d77cb9cd95d76c7a818ad805f0b`
  (conforme au `.dsc` signé de Debian, `rnnoise_0.2+ds-1.dsc`).
- Contenu copié ici : `src/` + `include/` + `COPYING` de `rnnoise-0.2/`.
- Le `+ds` signifie que Debian a reconditionné l'archive amont en y
  intégrant le modèle pré-entraîné : le script `debian/repack.sh`
  télécharge `https://media.xiph.org/rnnoise/models/rnnoise_data-<version>.tar.gz`
  (version lue dans `model_version`, ici `0b50c45`) et en extrait
  `src/rnnoise_data.{c,h}` dans l'archive. L'arbre est donc
  auto-cohérent : `src/rnnoise_data.c` (29 271 713 o) définit
  `rnnoise_arrays` et `init_rnnoise()`, utilisés par `src/denoise.c`
  quand `rnnoise_create(NULL)` est appelé (cas de `engine/src/rnnoise.cpp`).

## Patch appliqué (obligatoire sur arm64)

`fix-compilation-errors.patch` du paquet Debian (`debian/patches/`,
SHA-256 de `rnnoise_0.2+ds-1.debian.tar.xz` :
`a51dbd031514a5dd98244ffa6ecbe3f9d0f3159d7ee02c3a682179c19bdd55d4`) —
reprise verbatim du commit amont xiph/rnnoise `372f7b4`
(« Fix compilation errors », correctif de l'issue #222).

Sans ce patch, l'arbre 0.2 brut NE COMPILE PAS sur arm64 : `src/vec_neon.h`
inclut `os_support.h`, qui n'existe pas dans l'arbre RNNoise (il vient de
libopus) — erreur fatale sur la cible arm64-v8a de VoiceMaude. Le patch
remplace `OPUS_CLEAR` par `RNN_CLEAR` (défini dans `common.h`) et corrige
les inclusions x86. Fichiers modifiés : `src/common.h`, `src/vec.h`,
`src/vec_avx.h`, `src/vec_neon.h`, `src/x86/x86cpu.h`.

## Licence

BSD (voir `COPYING`) : Copyright Jean-Marc Valin, Xiph.Org Foundation,
Mozilla, Amazon, Mark Borgerding. Compatible avec la licence VoiceMaude.

## Vérifications effectuées le 09/12/2026

- Les 10 fichiers `.c` exigés par `android/app/src/main/cpp/CMakeLists.txt`
  (`denoise`, `rnn`, `pitch`, `kiss_fft`, `celt_lpc`, `nnet`, `nnet_default`,
  `parse_lpcnet_weights`, `rnnoise_data`, `rnnoise_tables`) + `include/rnnoise.h`
  sont présents.
- `gcc -fsyntax-only -DRNNOISE_BUILD` OK sur les 9 petits `.c` (hôte x86_64 ;
  le fichier de poids `rnnoise_data.c`, 270 198 lignes, n'a pas été compilé
  localement — machine limitée en mémoire — mais l'arbre est celui du paquet
  binaire Debian `librnnoise0 0.2+ds-1`, compilé et distribué par Debian).
- L'étape « Check RNNoise » du workflow `.github/workflows/build.yml` passe
  avec cet arbre (vérifié par simulation locale des mêmes tests).

## À ne pas faire

- Ne pas remplacer `src/rnnoise_data.c` par celui de la tarball Xiph de
  janvier 2025 (`rnnoise_data-0a8755f8….tar.gz`, 78 Mo) sans test de build :
  même format, mais version de modèle différente, non validée avec cet arbre.
- Ne pas cloner `xiph/rnnoise` master à la place : l'arborescence a changé
  (`rnn_data.c` au lieu de `rnnoise_data.c`, plus de `nnet.c` /
  `rnnoise_tables.c`) et ne correspond plus au `CMakeLists.txt`.
