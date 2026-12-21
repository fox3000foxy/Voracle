cmake_minimum_required(VERSION 3.20)

# Root entry point.
#
#   FLTK app   cmake -S . -B <build> -DVORACLE_BUILD_FLTK=ON
#   CLI        cmake -S . -B <build> -DVORACLE_BUILD_CLI=ON
#   Tests      cmake -S tests -B <build-tests>
#   Android    gradle via android/app/build.gradle (src/main/cpp/CMakeLists.txt)
#
# The shared native cores (Beatrice, Silero VAD, RNNoise, environmental DSP)
# live in cmake/VoracleNative.cmake + effects/environmental/CMakeLists.txt
# and are consumed by every frontend and Android. Android does not go
# through this file (Gradle/NDK CMake); it includes the same module.
project(Voracle LANGUAGES C CXX)

# Default to Release when the user did not pick a build type: without
# one, CMAKE_CXX_FLAGS is empty and the UI/Opus targets silently build
# unoptimized (-O0). Explicit choices (Debug, RelWithDebInfo, ...) win.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
 set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# The FLTK frontend and headless CLI define the same voracle_*_core
# targets, so exactly one frontend may be enabled per configure:
#   cmake -S . -DVORACLE_BUILD_FLTK=ON
#   cmake -S . -DVORACLE_BUILD_CLI=ON
option(VORACLE_BUILD_FLTK "Build the FLTK desktop application" ON)
option(VORACLE_BUILD_CLI "Build the headless CLI" OFF)

enable_testing()

if(VORACLE_BUILD_FLTK AND VORACLE_BUILD_CLI)
  message(FATAL_ERROR "Enable only one of VORACLE_BUILD_FLTK / VORACLE_BUILD_CLI per configure (shared voracle_*_core targets)")
endif()

if(VORACLE_BUILD_FLTK AND NOT ANDROID)
  add_subdirectory(apps/fltk)
endif()
if(VORACLE_BUILD_CLI AND NOT ANDROID)
  add_subdirectory(apps/cli)
endif()
