cmake_minimum_required(VERSION 3.22)
project(voracle_android LANGUAGES C CXX)

if(NOT EXISTS "${RNNOISE_ROOT}/src/rnnoise_data.c")
    message(FATAL_ERROR "Set -PrnnoiseRoot to the prepared RNNoise source tree")
endif()
add_library(rnnoise STATIC)
foreach(source denoise rnn pitch kiss_fft celt_lpc nnet nnet_default parse_lpcnet_weights rnnoise_data rnnoise_tables)
    target_sources(rnnoise PRIVATE "${RNNOISE_ROOT}/src/${source}.c")
endforeach()
target_include_directories(rnnoise PUBLIC "${RNNOISE_ROOT}/include" PRIVATE "${RNNOISE_ROOT}/src")
target_compile_definitions(rnnoise PRIVATE RNNOISE_BUILD)
set_target_properties(rnnoise PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_compile_options(rnnoise PRIVATE -O3)

# Beatrice 20k RNNoise JNI (com.fox3000foxy.voracle.audio.RnNoise).
# Reuses the rnnoise static target above; no engine/ changes.
add_library(voracle_noise SHARED noise_jni.cpp)
target_link_libraries(voracle_noise PRIVATE rnnoise)

# Environmental audio DSP and local Opus decoder (shared engine; see
# engine/audio_post_processing). Same relative style as BEATRICE_ROOT below.
set(VORACLE_ENABLE_OPUS ON CACHE BOOL "Build local Ogg Opus decoder" FORCE)
get_filename_component(AUDIO_POST_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../engine/audio_post_processing" ABSOLUTE)
add_subdirectory("${AUDIO_POST_ROOT}" "${CMAKE_BINARY_DIR}/audio_post_processing")
add_library(voracle_environment SHARED "${AUDIO_POST_ROOT}/environment_jni.cpp")
target_link_libraries(voracle_environment PRIVATE voracle_environment_renderer)

# Silero VAD breath gate (shared engine; see engine/silero-vad). No ONNX Runtime.
get_filename_component(SILERO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../engine/silero-vad" ABSOLUTE)
add_library(voracle_silero SHARED silero_jni.cpp "${SILERO_ROOT}/silero_vad.cpp" "${SILERO_ROOT}/silero_weights.cpp" "${SILERO_ROOT}/breath_gate.cpp")
target_include_directories(voracle_silero PRIVATE "${SILERO_ROOT}")
target_compile_features(voracle_silero PRIVATE cxx_std_17)
target_compile_options(voracle_silero PRIVATE -O3)

# Shared desktop/mobile Beatrice engine.
get_filename_component(BEATRICE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../engine/beatrice" ABSOLUTE)
if(NOT EXISTS "${POCKETFFT_ROOT}/pocketfft_hdronly.h")
    message(FATAL_ERROR "Set -PpocketfftRoot to the pocketfft header directory")
endif()
add_library(voracle_beatrice SHARED beatrice_jni.cpp "${BEATRICE_ROOT}/stream.cpp")
target_include_directories(voracle_beatrice PRIVATE "${BEATRICE_ROOT}" "${POCKETFFT_ROOT}")
target_compile_features(voracle_beatrice PRIVATE cxx_std_17)
target_compile_options(voracle_beatrice PRIVATE -O3)
