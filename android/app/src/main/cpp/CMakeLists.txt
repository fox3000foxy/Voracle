cmake_minimum_required(VERSION 3.22)
project(voracle_android LANGUAGES C CXX)

# Shared native cores (2.5.0 architecture refactor, phase 1): Beatrice,
# Silero VAD and RNNoise are defined once in cmake/VoracleNative.cmake (the
# same module the desktop build uses) and linked into the JNI libraries
# below. Library file names are unchanged (libvoracle_beatrice.so,
# libvoracle_silero.so, libvoracle_noise.so, libvoracle_environment.so);
# -O3 and PIC are applied exactly as before.
set(VORACLE_NATIVE_PIC ON)
get_filename_component(VORACLE_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
include("${VORACLE_REPO_ROOT}/cmake/VoracleNative.cmake")

# RNNoise: in-tree third_party/rnnoise by default; -DRNNOISE_ROOT (Gradle
# -PrnnoiseRoot) still accepted for historical compatibility.
voracle_add_rnnoise_core()
target_compile_options(voracle_rnnoise_core PRIVATE -O3)

# Beatrice 20k RNNoise JNI (com.fox3000foxy.voracle.audio.RnNoise).
add_library(voracle_noise SHARED noise_jni.cpp)
target_link_libraries(voracle_noise PRIVATE voracle_rnnoise_core)

# Environmental audio DSP and local Opus decoder (shared effects; see
# effects/environmental).
set(VORACLE_ENABLE_OPUS ON CACHE BOOL "Build local Ogg Opus decoder" FORCE)
get_filename_component(AUDIO_POST_ROOT "${VORACLE_REPO_ROOT}/effects/environmental" ABSOLUTE)
add_subdirectory("${AUDIO_POST_ROOT}" "${CMAKE_BINARY_DIR}/audio_post_processing")
add_library(voracle_environment SHARED "${AUDIO_POST_ROOT}/environment_jni.cpp")
target_link_libraries(voracle_environment PRIVATE voracle_environment_renderer)

# Silero VAD breath gate (shared core; see effects/silero-vad). No ONNX Runtime.
voracle_add_silero_core()
target_compile_options(voracle_silero_core PRIVATE -O3)
add_library(voracle_silero SHARED silero_jni.cpp)
target_link_libraries(voracle_silero PRIVATE voracle_silero_core)

# Shared desktop/mobile Beatrice engine.
if(NOT EXISTS "${POCKETFFT_ROOT}/pocketfft_hdronly.h")
    message(FATAL_ERROR "Set -PpocketfftRoot to the pocketfft header directory")
endif()
voracle_add_beatrice_core()
target_compile_options(voracle_beatrice_core PRIVATE -O3)
add_library(voracle_beatrice SHARED beatrice_jni.cpp)
target_link_libraries(voracle_beatrice PRIVATE voracle_beatrice_core)
