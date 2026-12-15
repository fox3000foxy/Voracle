#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -fL https://repo.maven.apache.org/maven2/com/microsoft/onnxruntime/onnxruntime-android/1.26.0/onnxruntime-android-1.26.0.aar -o "$tmp/ort.aar"
mkdir -p android/app/libs android/app/src/main/jniLibs/arm64-v8a
unzip -p "$tmp/ort.aar" classes.jar > android/app/libs/onnxruntime-api.jar
for lib in libonnxruntime.so libonnxruntime4j_jni.so; do
  unzip -p "$tmp/ort.aar" "jni/arm64-v8a/$lib" > "android/app/src/main/jniLibs/arm64-v8a/$lib"
done
for file in embedding_setter.bin phone_extractor.bin pitch_estimator.bin speaker_embeddings.bin waveform_generator.bin; do
  curl -fL "https://huggingface.co/fox3000foxy/beatrice-fr-multispeaker/resolve/7cdf8890a7a0c52424f4b30bff70589c46f3a214/beatrice/$file" -o "android/app/src/main/assets/beatrice20k/$file"
done
