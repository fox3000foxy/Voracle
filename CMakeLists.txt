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

enable_testing()

if(VORACLE_BUILD_DESKTOP AND NOT ANDROID)
  add_subdirectory(apps/desktop)
endif()
