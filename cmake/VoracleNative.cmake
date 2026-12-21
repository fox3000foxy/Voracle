# Shared native targets for Voracle (desktop + Android).
#
# Phase 1 of the 2.5.0 architecture refactor: the Beatrice core, Silero VAD /
# breath gate and RNNoise used to be compiled separately by the desktop and
# Android CMake entry points (duplicated source lists, include dirs and
# feature flags). This module is the single definition of those targets;
# consumers keep their platform-specific wrappers and compile options:
#
#   voracle_beatrice_core  STATIC  core/beatrice/stream.cpp
#   voracle_silero_core    STATIC  effects/silero-vad/*.cpp
#   voracle_rnnoise_core   STATIC  third_party/rnnoise/src/*.c
#
# Desktop links them as `beatrice` / `silero-vad` / `voracle_noise` (aliases,
# historically named); Android links them into the JNI shared libraries
# `voracle_beatrice` / `voracle_silero` / `voracle_noise` (library file names
# unchanged, .so PIC on). Optimization flags stay with the callers
# (desktop SIMD selection, Android -O3) so no code generation changes.
#
# Variables:
#   POCKETFFT_ROOT       directory containing pocketfft_hdronly.h (required
#                        for the Beatrice core; desktop and Android both set it)
#   VORACLE_NATIVE_PIC   ON to build PIC cores (Android shared libraries)

include_guard(GLOBAL)

get_filename_component(VORACLE_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

option(VORACLE_NATIVE_PIC "Build shared native cores with position-independent code" OFF)

function(_voracle_apply_pic target)
  if(VORACLE_NATIVE_PIC)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
  endif()
endfunction()

# Beatrice voice-conversion core (C++17; desktop compiles at C++20 globally).
function(voracle_add_beatrice_core)
  if(NOT EXISTS "${POCKETFFT_ROOT}/pocketfft_hdronly.h")
    message(FATAL_ERROR "voracle_add_beatrice_core: set -DPOCKETFFT_ROOT to the pocketfft header directory (containing pocketfft_hdronly.h)")
  endif()
  add_library(voracle_beatrice_core STATIC "${VORACLE_REPO_ROOT}/core/beatrice/stream.cpp")
  target_include_directories(voracle_beatrice_core
    PUBLIC "${VORACLE_REPO_ROOT}/core/beatrice"
    PRIVATE "${POCKETFFT_ROOT}")
  target_compile_features(voracle_beatrice_core PUBLIC cxx_std_17)
  find_package(Threads REQUIRED)
  target_link_libraries(voracle_beatrice_core PUBLIC Threads::Threads)
  _voracle_apply_pic(voracle_beatrice_core)
endfunction()

# Silero VAD + streaming breath gate (plain C++17, no platform APIs, no
# ONNX Runtime; weights compiled in).
function(voracle_add_silero_core)
  add_library(voracle_silero_core STATIC
    "${VORACLE_REPO_ROOT}/effects/silero-vad/silero_vad.cpp"
    "${VORACLE_REPO_ROOT}/effects/silero-vad/silero_weights.cpp"
    "${VORACLE_REPO_ROOT}/effects/silero-vad/breath_gate.cpp")
  target_include_directories(voracle_silero_core PUBLIC "${VORACLE_REPO_ROOT}/effects/silero-vad")
  target_compile_features(voracle_silero_core PUBLIC cxx_std_17)
  _voracle_apply_pic(voracle_silero_core)
endfunction()

# RNNoise (vendored third_party/rnnoise). RNNOISE_ROOT may override the
# in-tree copy (Android Gradle passes -PrnnoiseRoot for historical reasons);
# the in-tree tree is the default and produces identical objects.
function(voracle_add_rnnoise_core)
  set(_rn "${VORACLE_REPO_ROOT}/third_party/rnnoise")
  if(DEFINED RNNOISE_ROOT AND EXISTS "${RNNOISE_ROOT}/src/rnnoise_data.c")
    set(_rn "${RNNOISE_ROOT}")
  endif()
  if(NOT EXISTS "${_rn}/src/rnnoise_data.c")
    message(FATAL_ERROR "voracle_add_rnnoise_core: RNNoise sources not found at ${_rn} (set -DRNNOISE_ROOT or use the in-tree third_party/rnnoise)")
  endif()
  add_library(voracle_rnnoise_core STATIC)
  foreach(_src denoise rnn pitch kiss_fft celt_lpc nnet nnet_default parse_lpcnet_weights rnnoise_data rnnoise_tables)
    target_sources(voracle_rnnoise_core PRIVATE "${_rn}/src/${_src}.c")
  endforeach()
  target_include_directories(voracle_rnnoise_core PUBLIC "${_rn}/include" PRIVATE "${_rn}/src")
  target_compile_definitions(voracle_rnnoise_core PRIVATE RNNOISE_BUILD)
  _voracle_apply_pic(voracle_rnnoise_core)
endfunction()
