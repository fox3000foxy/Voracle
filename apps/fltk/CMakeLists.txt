cmake_minimum_required(VERSION 3.20)
project(VoracleFltk LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# FLTK frontend (2.6.0 phase 2): full-parity alternative to the Qt desktop.
# FLTK is consumed from an isolated static install (no system packages);
# set FLTK_ROOT to its prefix, or use the default build-dir location.
set(FLTK_ROOT "" CACHE PATH "Isolated FLTK install prefix (static)")
if(NOT FLTK_ROOT)
 set(FLTK_ROOT "/partitions/donnees/builds/voracle-260/toolkit-bench/deps/fltk145-install")
endif()
set(FLTK_INCLUDE_DIR ${FLTK_ROOT}/include)
set(FLTK_LIBRARY ${FLTK_ROOT}/lib/libfltk.a)
set(FLTK_IMAGES_LIBRARY ${FLTK_ROOT}/lib/libfltk_images.a)
if(NOT EXISTS ${FLTK_LIBRARY} OR NOT EXISTS ${FLTK_INCLUDE_DIR}/FL/Fl.H)
 message(FATAL_ERROR "FLTK static install not found at ${FLTK_ROOT}; build FLTK 1.4.5 static or set -DFLTK_ROOT=")
endif()

# Text shaping deps (HarfBuzz/FriBidi/FreeType): isolated dev headers were
# extracted under ../../deps-text; runtime libs are system shared libs.
set(VORACLE_DEPS_TEXT "/partitions/donnees/builds/voracle-260/deps-text" CACHE PATH "Isolated harfbuzz/fribidi/freetype/fontconfig headers")
set(VORACLE_HAS_SHAPING OFF)
if(EXISTS ${VORACLE_DEPS_TEXT}/harfbuzz/hb.h AND EXISTS ${VORACLE_DEPS_TEXT}/fribidi/fribidi.h)
 set(VORACLE_HAS_SHAPING ON)
endif()

find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse-simple)
pkg_check_modules(SAMPLERATE REQUIRED IMPORTED_TARGET samplerate)
if(VORACLE_HAS_SHAPING)
 pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
 pkg_check_modules(FRIBIDI REQUIRED IMPORTED_TARGET fribidi)
 pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
 pkg_check_modules(FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
endif()

# Shared native cores (same module as desktop/Android).
include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/VoracleNative.cmake)
set(VORACLE_CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../core)
set(VORACLE_WINDOWS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../platform/windows)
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
voracle_add_beatrice_core()
target_compile_options(voracle_beatrice_core PRIVATE ${VORACLE_OPT})
voracle_add_silero_core()
target_compile_options(voracle_silero_core PRIVATE ${VORACLE_OPT})
voracle_add_rnnoise_core()
target_compile_options(voracle_rnnoise_core PRIVATE ${VORACLE_OPT})
set(VORACLE_ENABLE_OPUS ON CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../effects/environmental environmental)

# Pack store (shared static lib, also used by the Qt build via its own copy).
add_library(voracle_pack_store_fltk STATIC ${VORACLE_CORE_DIR}/pack-store.cpp)
target_include_directories(voracle_pack_store_fltk PUBLIC ${VORACLE_CORE_DIR})
target_link_libraries(voracle_pack_store_fltk PUBLIC ZLIB::ZLIB)
if(NOT MSVC)
 target_compile_options(voracle_pack_store_fltk PRIVATE -O3)
endif()

# Text shaping (optional at build time; frontends fall back to plain draw).
add_library(voracle_shaping STATIC ${VORACLE_CORE_DIR}/shaping.cpp)
target_include_directories(voracle_shaping PUBLIC ${VORACLE_CORE_DIR})
if(VORACLE_HAS_SHAPING)
 target_compile_definitions(voracle_shaping PRIVATE VORACLE_HAS_SHAPING=1)
 target_include_directories(voracle_shaping PRIVATE ${VORACLE_DEPS_TEXT})
 target_include_directories(voracle_shaping PUBLIC ${VORACLE_DEPS_TEXT} ${VORACLE_DEPS_TEXT}/harfbuzz ${VORACLE_DEPS_TEXT}/fribidi ${VORACLE_DEPS_TEXT}/freetype2)
# Unversioned -l symlinks exist only with system -dev packages; link the
 # versioned runtime libs by path in isolated builds.
 foreach(_lib harfbuzz fribidi freetype fontconfig)
  file(GLOB _found /lib/x86_64-linux-gnu/lib${_lib}.so.*)
  list(GET _found 0 _first)
  target_link_libraries(voracle_shaping PUBLIC ${_first})
 endforeach()
endif()

# Translation catalogs: compile each .ts to a binary catalog, embed via xxd.
add_executable(ts2catalog ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ts2catalog.cpp)
set(VORACLE_LANGS en fr de es it pt ru tr ar hi zh ja ko id th vi)
set(VORACLE_CAT_BINS "")
set(VORACLE_CAT_HEADERS "")
foreach(lang IN LISTS VORACLE_LANGS)
 set(bin ${CMAKE_BINARY_DIR}/catalogs/voracle_${lang}.bin)
 set(hdr ${CMAKE_BINARY_DIR}/catalogs/voracle_${lang}.h)
 list(APPEND VORACLE_CAT_BINS ${bin})
 list(APPEND VORACLE_CAT_HEADERS ${hdr})
 add_custom_command(OUTPUT ${bin}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/catalogs
  COMMAND $<TARGET_FILE:ts2catalog>
    ${CMAKE_CURRENT_SOURCE_DIR}/../desktop/translations/voracle_${lang}.ts ${bin}
  DEPENDS ts2catalog ${CMAKE_CURRENT_SOURCE_DIR}/../desktop/translations/voracle_${lang}.ts
  COMMENT "catalog ${lang}")
 # Embed as a C array header (portable on Windows too, unlike rcc/xxd).
 add_custom_command(OUTPUT ${hdr}
  COMMAND ${CMAKE_COMMAND}
    -DBIN=${bin} -DOUT=${hdr} -DNAME=voracle_${lang}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_catalog.cmake
  DEPENDS ${bin} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_catalog.cmake
  COMMENT "embed ${lang}")
endforeach()
add_custom_target(voracle_catalogs DEPENDS ${VORACLE_CAT_HEADERS})

find_package(PkgConfig REQUIRED)
if(UNIX AND NOT APPLE)
 pkg_check_modules(DBUS REQUIRED IMPORTED_TARGET dbus-1)
endif()
add_library(voracle_fltk_ui STATIC main.cpp tray.cpp)
target_include_directories(voracle_fltk_ui PRIVATE ${CMAKE_BINARY_DIR}/catalogs)
# main.cpp carries the binary entry point (int main) for voracle-fltk.
target_include_directories(voracle_fltk_ui PRIVATE
  ${FLTK_INCLUDE_DIR} ${VORACLE_CORE_DIR} ${CMAKE_BINARY_DIR}/catalogs
  ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/desktop
  ${VORACLE_WINDOWS_DIR})
target_compile_definitions(voracle_fltk_ui PRIVATE VORACLE_AUDIO)
target_link_libraries(voracle_fltk_ui PUBLIC
  ${FLTK_LIBRARY} ${FLTK_IMAGES_LIBRARY}
  voracle_pack_store_fltk voracle_shaping
  voracle_beatrice_core voracle_silero_core voracle_rnnoise_core
  voracle_environment_renderer
  PkgConfig::PULSE PkgConfig::SAMPLERATE Threads::Threads ZLIB::ZLIB)
if(NOT WIN32)
 target_link_libraries(voracle_fltk_ui PUBLIC X11 Xcursor Xfixes Xrender Xinerama Xext)
endif()
if(UNIX AND NOT APPLE)
 target_link_libraries(voracle_fltk_ui PRIVATE PkgConfig::DBUS)
endif()
add_dependencies(voracle_fltk_ui voracle_catalogs)

add_executable(voracle-fltk main.cpp tray.cpp)
target_include_directories(voracle-fltk PRIVATE ${FLTK_INCLUDE_DIR} ${VORACLE_CORE_DIR} ${CMAKE_BINARY_DIR}/catalogs ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/desktop ${VORACLE_WINDOWS_DIR})
target_compile_definitions(voracle-fltk PRIVATE VORACLE_AUDIO)
target_link_libraries(voracle-fltk PRIVATE voracle_fltk_ui)
if(UNIX AND NOT APPLE)
 target_link_libraries(voracle-fltk PRIVATE PkgConfig::DBUS)
endif()
add_dependencies(voracle-fltk voracle_catalogs)
target_link_libraries(voracle-fltk PRIVATE voracle_fltk_ui)
if(UNIX AND NOT APPLE)
 target_link_libraries(voracle-fltk PRIVATE PkgConfig::DBUS)
endif()
if(WIN32)
 set_target_properties(voracle-fltk PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

# Headless smoke binary (no display needed beyond Xvfb/Offscreen).
add_executable(voracle-fltk-test test_main.cpp)
target_link_libraries(voracle-fltk-test PRIVATE voracle_fltk_ui)
