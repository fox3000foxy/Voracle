# Headless tests and benches (no Qt anywhere):
#   cmake -S . -B build -DVORACLE_BUILD_TESTS=ON
# plus the FLTK app and CLI via the root entry point. The native cores
# (Beatrice, Silero VAD, RNNoise) come from cmake/VoracleNative.cmake,
# shared with Android.
cmake_minimum_required(VERSION 3.20)
project(VoracleTests LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
set(POCKETFFT_ROOT "" CACHE PATH "Directory containing pocketfft_hdronly.h")
include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/VoracleNative.cmake)
set(VORACLE_CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../core)
set(VORACLE_WINDOWS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../platform/windows)
option(VORACLE_R8BRAIN "Use r8brain for fixed internal resampling stages (several times less CPU, +3ms/stage latency)" ON)
set(VORACLE_SIMD "auto" CACHE STRING "auto, avx2, sse2 or neon")
if(VORACLE_SIMD STREQUAL "auto")
 if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$" OR CMAKE_GENERATOR_PLATFORM STREQUAL "ARM64")
  set(VORACLE_SIMD neon)
 else()
  set(VORACLE_SIMD avx2)
 endif()
endif()
if(MSVC)
 set(VORACLE_OPT /O2)
 if(VORACLE_SIMD STREQUAL "avx2")
  list(APPEND VORACLE_OPT /arch:AVX2)
 endif()
else()
 set(VORACLE_OPT -O3)
 if(VORACLE_SIMD STREQUAL "avx2")
  list(APPEND VORACLE_OPT -mavx2 -mfma)
 elseif(VORACLE_SIMD STREQUAL "sse2")
  list(APPEND VORACLE_OPT -march=x86-64 -msse2 -mno-avx -mno-fma)
 elseif(VORACLE_SIMD STREQUAL "neon")
  list(APPEND VORACLE_OPT -march=armv8-a+simd)
 endif()
endif()
if(NOT VORACLE_SIMD MATCHES "^(avx2|sse2|neon)$")
 message(FATAL_ERROR "Unsupported VORACLE_SIMD: ${VORACLE_SIMD}")
endif()
voracle_add_beatrice_core()
add_library(beatrice ALIAS voracle_beatrice_core)
target_compile_options(voracle_beatrice_core PRIVATE ${VORACLE_OPT})
voracle_add_silero_core()
add_library(silero-vad ALIAS voracle_silero_core)
target_compile_options(voracle_silero_core PRIVATE ${VORACLE_OPT})
voracle_add_rnnoise_core()
target_compile_options(voracle_rnnoise_core PRIVATE ${VORACLE_OPT})
set(VORACLE_ENABLE_OPUS ON CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../effects/environmental environmental)

# GUI-independent pack store, shared by the FLTK frontend, the CLI and
# headless runs.
add_library(voracle_pack_store STATIC ${VORACLE_CORE_DIR}/pack-store.cpp)
target_include_directories(voracle_pack_store PUBLIC ${VORACLE_CORE_DIR})
target_link_libraries(voracle_pack_store PUBLIC ZLIB::ZLIB)
if(NOT MSVC)
 target_compile_options(voracle_pack_store PRIVATE -O3)
endif()

enable_testing()
set(VORACLE_CORE_TESTS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/core)

add_executable(core-foundation-test ${VORACLE_CORE_TESTS_DIR}/core-foundation-test.cpp)
target_include_directories(core-foundation-test PRIVATE ${VORACLE_CORE_DIR})
target_link_libraries(core-foundation-test PRIVATE Threads::Threads voracle_pack_store)
add_test(NAME core-foundation COMMAND $<TARGET_FILE:core-foundation-test>)

add_executable(core-interfaces-test ${VORACLE_CORE_TESTS_DIR}/core-interfaces-test.cpp)
target_include_directories(core-interfaces-test PRIVATE ${VORACLE_CORE_DIR})
add_test(NAME core-interfaces COMMAND $<TARGET_FILE:core-interfaces-test>)

add_executable(controller-test ${VORACLE_CORE_TESTS_DIR}/controller-test.cpp)
target_include_directories(controller-test PRIVATE ${VORACLE_CORE_DIR})
target_link_libraries(controller-test PRIVATE Threads::Threads)
add_test(NAME controller COMMAND $<TARGET_FILE:controller-test>)

add_executable(audio-backlog-test ${VORACLE_CORE_TESTS_DIR}/audio-backlog-test.cpp)
target_include_directories(audio-backlog-test PRIVATE ${VORACLE_CORE_DIR})
add_test(NAME audio-backlog COMMAND $<TARGET_FILE:audio-backlog-test>)

add_executable(audio-pipeline-test ${VORACLE_CORE_TESTS_DIR}/audio-pipeline-test.cpp)
target_include_directories(audio-pipeline-test PRIVATE ${VORACLE_CORE_DIR})
target_link_libraries(audio-pipeline-test PRIVATE voracle_rnnoise_core)
add_test(NAME audio-pipeline COMMAND $<TARGET_FILE:audio-pipeline-test>)

add_executable(audio-recovery-test ${VORACLE_CORE_TESTS_DIR}/audio-recovery-test.cpp)
target_include_directories(audio-recovery-test PRIVATE ${VORACLE_CORE_DIR})
add_test(NAME audio-recovery COMMAND $<TARGET_FILE:audio-recovery-test>)

add_executable(breath-gate-test ${VORACLE_CORE_TESTS_DIR}/breath-gate-test.cpp)
target_include_directories(breath-gate-test PRIVATE ${VORACLE_CORE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../effects/silero-vad)
target_link_libraries(breath-gate-test PRIVATE silero-vad)
add_test(NAME breath-gate COMMAND $<TARGET_FILE:breath-gate-test>)

add_executable(live-settings-test ${VORACLE_CORE_TESTS_DIR}/live-settings-test.cpp)
target_include_directories(live-settings-test PRIVATE ${VORACLE_CORE_DIR})
add_test(NAME live-settings COMMAND $<TARGET_FILE:live-settings-test>)

add_executable(tray-policy-test ${VORACLE_CORE_TESTS_DIR}/tray-policy-test.cpp)
target_include_directories(tray-policy-test PRIVATE ${VORACLE_CORE_DIR})
add_test(NAME tray-policy COMMAND $<TARGET_FILE:tray-policy-test>)

add_executable(startup-timing-test ${VORACLE_CORE_TESTS_DIR}/startup-timing-test.cpp)
target_include_directories(startup-timing-test PRIVATE ${VORACLE_CORE_DIR})
add_test(NAME startup-timing COMMAND $<TARGET_FILE:startup-timing-test>)

add_executable(latency-trace-test ${VORACLE_CORE_TESTS_DIR}/latency-trace-test.cpp)
target_include_directories(latency-trace-test PRIVATE ${VORACLE_CORE_DIR})
add_test(NAME latency-trace COMMAND $<TARGET_FILE:latency-trace-test>)

add_executable(settings-migrate-test ${VORACLE_CORE_TESTS_DIR}/settings-migrate-test.cpp)
target_include_directories(settings-migrate-test PRIVATE ${VORACLE_CORE_DIR})
add_test(NAME settings-migrate COMMAND $<TARGET_FILE:settings-migrate-test>)

add_executable(voice-bank-test ${VORACLE_CORE_TESTS_DIR}/voice-bank-test.cpp)
target_include_directories(voice-bank-test PRIVATE ${VORACLE_CORE_DIR})
target_link_libraries(voice-bank-test PRIVATE voracle_pack_store)
add_test(NAME voice-bank COMMAND $<TARGET_FILE:voice-bank-test>)

add_executable(voice-packs-test ${VORACLE_CORE_TESTS_DIR}/voice-packs-test.cpp)
target_include_directories(voice-packs-test PRIVATE ${VORACLE_CORE_DIR})
target_link_libraries(voice-packs-test PRIVATE voracle_pack_store)
# Fixtures are generated by tools/voice-pack-fixtures.py; the test takes
# <fixture-dir> <work-dir>, so it is not registered with ctest.

add_executable(windows-wasapi-test ${VORACLE_CORE_TESTS_DIR}/windows-wasapi-test.cpp)
target_include_directories(windows-wasapi-test PRIVATE ${VORACLE_CORE_DIR} ${VORACLE_WINDOWS_DIR})
add_test(NAME windows-wasapi COMMAND $<TARGET_FILE:windows-wasapi-test>)

add_executable(r8brain-resampler-test ${VORACLE_CORE_TESTS_DIR}/r8brain-resampler-test.cpp)
target_include_directories(r8brain-resampler-test PRIVATE ${VORACLE_CORE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/r8brain)
target_link_libraries(r8brain-resampler-test PRIVATE voracle_rnnoise_core)
if(NOT WIN32)
 find_package(PkgConfig REQUIRED)
 pkg_check_modules(SAMPLERATE_TEST REQUIRED IMPORTED_TARGET samplerate)
 target_link_libraries(r8brain-resampler-test PRIVATE PkgConfig::SAMPLERATE_TEST)
else()
 # audio-queue.hpp always includes samplerate.h (the deviceRate path is
 # compiled even under VORACLE_R8BRAIN_FIXED), so the test needs the
 # libsamplerate headers/libs on Windows too: explicit sources for the
 # isolated cross build, SampleRate CONFIG (vcpkg) for native MSVC CI.
 set(VORACLE_SAMPLERATE_SRC_DIR "" CACHE PATH "libsamplerate sources (src/*.c) for the isolated Windows build")
 if(VORACLE_SAMPLERATE_SRC_DIR)
  if(NOT TARGET SampleRate::samplerate)
   add_library(voracle_samplerate_win_test STATIC
     ${VORACLE_SAMPLERATE_SRC_DIR}/src/samplerate.c
     ${VORACLE_SAMPLERATE_SRC_DIR}/src/src_linear.c
     ${VORACLE_SAMPLERATE_SRC_DIR}/src/src_zoh.c
     ${VORACLE_SAMPLERATE_SRC_DIR}/src/src_sinc.c)
   target_include_directories(voracle_samplerate_win_test PUBLIC ${VORACLE_SAMPLERATE_SRC_DIR}/include)
   # Same definitions as apps/fltk's isolated samplerate build: without
   # the ENABLE_SINC_* macros src_set_converter rejects every sinc
   # converter at runtime.
   target_compile_definitions(voracle_samplerate_win_test PRIVATE PACKAGE="libvoracle-samplerate" VERSION="0.2.2" HAVE_STDBOOL_H=1 ENABLE_SINC_BEST_CONVERTER=1 ENABLE_SINC_MEDIUM_CONVERTER=1 ENABLE_SINC_FAST_CONVERTER=1)
   set_target_properties(voracle_samplerate_win_test PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
   add_library(SampleRate::samplerate ALIAS voracle_samplerate_win_test)
  endif()
 else()
  find_package(SampleRate CONFIG QUIET)
  if(NOT TARGET SampleRate::samplerate)
   message(FATAL_ERROR "r8brain-resampler-test needs libsamplerate on Windows: set -DVORACLE_SAMPLERATE_SRC_DIR=<src> or provide the SampleRate CONFIG package via vcpkg")
  endif()
 endif()
 target_link_libraries(r8brain-resampler-test PRIVATE SampleRate::samplerate)
endif()
if(VORACLE_R8BRAIN)
 target_compile_definitions(r8brain-resampler-test PRIVATE VORACLE_R8BRAIN=1 VORACLE_R8BRAIN_FIXED=1)
endif()
add_test(NAME r8brain-resampler COMMAND $<TARGET_FILE:r8brain-resampler-test>)

add_executable(beatrice-bench ${CMAKE_CURRENT_SOURCE_DIR}/beatrice/bench.cpp)
target_link_libraries(beatrice-bench PRIVATE beatrice)
add_executable(beatrice-lifecycle-test ${CMAKE_CURRENT_SOURCE_DIR}/beatrice/lifecycle_test.cpp)
target_link_libraries(beatrice-lifecycle-test PRIVATE beatrice)
