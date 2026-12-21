cmake_minimum_required(VERSION 3.20)

# Root entry point (2.5.0 architecture refactor, phase 1).
#
# Existing entry points keep working unchanged:
#   desktop   cmake -S apps/desktop -B <build>   (Qt app + tests)
#   Android   gradle via android/app/build.gradle (src/main/cpp/CMakeLists.txt)
# This root file builds the same desktop app by add_subdirectory and is the
# canonical configure command going forward:
#   cmake -S . -B <build>
#
# The shared native cores (Beatrice, Silero VAD, RNNoise, environmental DSP)
# live in cmake/VoracleNative.cmake + effects/environmental/CMakeLists.txt
# and are consumed by both the desktop and Android builds. Android does not
# go through this file (Gradle/NDK CMake); it includes the same module.
project(Voracle LANGUAGES C CXX)

option(VORACLE_BUILD_DESKTOP "Build the Qt desktop application" ON)
# 2.6.0 phase 2: FLTK frontend and headless CLI are opt-in so the default
# Qt build is unchanged. They define the same voracle_*_core targets as
# apps/desktop, so exactly one frontend may be enabled per configure:
#   cmake -S . -DVORACLE_BUILD_DESKTOP=OFF -DVORACLE_BUILD_FLTK=ON
#   cmake -S . -DVORACLE_BUILD_DESKTOP=OFF -DVORACLE_BUILD_CLI=ON
option(VORACLE_BUILD_FLTK "Build the FLTK desktop application (2.6.0)" OFF)
option(VORACLE_BUILD_CLI "Build the headless CLI (2.6.0)" OFF)

enable_testing()

if(VORACLE_BUILD_FLTK AND VORACLE_BUILD_CLI)
  message(FATAL_ERROR "Enable only one of VORACLE_BUILD_FLTK / VORACLE_BUILD_CLI per configure (shared voracle_*_core targets)")
endif()
if((VORACLE_BUILD_FLTK OR VORACLE_BUILD_CLI) AND VORACLE_BUILD_DESKTOP)
  message(FATAL_ERROR "FLTK/CLI builds share voracle_*_core targets with the Qt desktop: set -DVORACLE_BUILD_DESKTOP=OFF")
endif()

if(VORACLE_BUILD_DESKTOP AND NOT ANDROID)
  add_subdirectory(apps/desktop)
endif()
if(VORACLE_BUILD_FLTK AND NOT ANDROID)
  add_subdirectory(apps/fltk)
endif()
if(VORACLE_BUILD_CLI AND NOT ANDROID)
  add_subdirectory(apps/cli)
endif()
