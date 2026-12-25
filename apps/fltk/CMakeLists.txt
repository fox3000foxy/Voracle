cmake_minimum_required(VERSION 3.20)
project(VoracleFltk LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# FLTK frontend: full-parity alternative to the Qt desktop.
# FLTK is consumed from an isolated static install (no system packages);
# set FLTK_ROOT to its prefix, or use the default build-dir location.
set(FLTK_ROOT "" CACHE PATH "Isolated FLTK install prefix (static)")
if(NOT FLTK_ROOT AND DEFINED ENV{FLTK_ROOT})
 set(FLTK_ROOT $ENV{FLTK_ROOT})
endif()
if(NOT FLTK_ROOT)
 find_package(FLTK QUIET)
 if(FLTK_FOUND)
  set(FLTK_ROOT ${FLTK_INCLUDE_DIRS}/..)
 endif()
endif()
set(FLTK_INCLUDE_DIR ${FLTK_ROOT}/include)
# Prefer FLTK's own imported targets when the install provides a CMake
# package (MSVC installs fltk.lib; MinGW/GNU installs libfltk.a -- the
# exported targets carry the right codec/system dependencies either way).
set(_voracle_fltk_imported OFF)
if(FLTK_ROOT)
 find_package(FLTK CONFIG QUIET HINTS ${FLTK_ROOT}
  PATH_SUFFIXES CMake lib/cmake/fltk lib/cmake share/fltk share)
endif()
if(TARGET fltk::fltk AND TARGET fltk::images)
 set(_voracle_fltk_imported ON)
 set(FLTK_LIBRARY fltk::fltk)
 set(FLTK_IMAGES_LIBRARY fltk::images)
else()
 # File fallback: GNU installs libfltk.a, MSVC installs fltk.lib, each
 # either flat under lib/ or in a per-config lib/<config>/ subdir.
 file(GLOB _fltk_core ${FLTK_ROOT}/lib/libfltk.a ${FLTK_ROOT}/lib/fltk.lib
      ${FLTK_ROOT}/lib/*/libfltk.a ${FLTK_ROOT}/lib/*/fltk.lib)
 file(GLOB _fltk_images ${FLTK_ROOT}/lib/libfltk_images.a ${FLTK_ROOT}/lib/fltk_images.lib
      ${FLTK_ROOT}/lib/*/libfltk_images.a ${FLTK_ROOT}/lib/*/fltk_images.lib)
 if(_fltk_core)
  list(GET _fltk_core 0 FLTK_LIBRARY)
 else()
  set(FLTK_LIBRARY ${FLTK_ROOT}/lib/libfltk.a)
 endif()
 if(_fltk_images)
  list(GET _fltk_images 0 FLTK_IMAGES_LIBRARY)
 else()
  set(FLTK_IMAGES_LIBRARY ${FLTK_ROOT}/lib/libfltk_images.a)
 endif()
 # FLTK 1.4.5 splits image codec support: Fl_PNG_Image (in the images
 # lib) needs fltk_png_error from the png lib, which in turn needs the
 # renamed fltk_z_* zlib; jpeg is separate. Link all present
 # (self-contained; no clash with the system zlib).
 foreach(_fltk_img png z jpeg)
  file(GLOB _fltk_codec ${FLTK_ROOT}/lib/libfltk_${_fltk_img}.a ${FLTK_ROOT}/lib/fltk_${_fltk_img}.lib
       ${FLTK_ROOT}/lib/*/libfltk_${_fltk_img}.a ${FLTK_ROOT}/lib/*/fltk_${_fltk_img}.lib)
  if(_fltk_codec)
   list(GET _fltk_codec 0 _fltk_codec_lib)
   list(APPEND FLTK_IMAGES_LIBRARY ${_fltk_codec_lib})
  endif()
 endforeach()
endif()
if(NOT EXISTS ${FLTK_INCLUDE_DIR}/FL/Fl.H)
 message(FATAL_ERROR "FLTK headers not found at ${FLTK_INCLUDE_DIR}; build FLTK 1.4.5 static or set -DFLTK_ROOT=")
endif()
if(NOT _voracle_fltk_imported AND NOT EXISTS ${FLTK_LIBRARY})
 message(FATAL_ERROR "FLTK static library not found under ${FLTK_ROOT}/lib; build FLTK 1.4.5 static or set -DFLTK_ROOT=")
endif()

# Text shaping deps (HarfBuzz/FriBidi/FreeType): point VORACLE_DEPS_TEXT
# at the headers/libs prefix.
set(VORACLE_DEPS_TEXT "" CACHE PATH "HarfBuzz/FriBidi/FreeType/fontconfig headers prefix")
set(VORACLE_HAS_SHAPING OFF)
# Accept an include root directly (deps-text style), a sysroot prefix
# (…/include suffix), or the system include dir (CI: -dev packages).
set(_voracle_text_include_root ${VORACLE_DEPS_TEXT})
if(NOT WIN32)
 foreach(_cand ${VORACLE_DEPS_TEXT} ${VORACLE_DEPS_TEXT}/include /usr/include /usr/local/include)
  if(EXISTS ${_cand}/harfbuzz/hb.h AND EXISTS ${_cand}/fribidi/fribidi.h)
   set(VORACLE_HAS_SHAPING ON)
   set(_voracle_text_include_root ${_cand})
   break()
  endif()
 endforeach()
elseif(WIN32)
 # Windows shaping deps (harfbuzz/fribidi/freetype/fontconfig) may not
 # be present in the Windows toolchain; the frontend then falls back
 # to FLTK's native text path (Latin-correct, complex
 # scripts degraded) exactly as core/shaping.hpp documents. Re-enable by
 # pointing VORACLE_DEPS_TEXT at Windows-native headers/libs.
 message(STATUS "VORACLE_HAS_SHAPING=OFF on WIN32 (no Windows text deps yet; native fallback)")
endif()

find_package(Threads REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(WIN32 AND VORACLE_ZLIB_SRC_DIR)
 # Isolated cross build: zlib from sources (same pattern as samplerate
 # below). Native MSVC builds use find_package(ZLIB) as before.
 file(GLOB _zlib_srcs ${VORACLE_ZLIB_SRC_DIR}/*.c ${VORACLE_ZLIB_SRC_DIR}/contrib/minizip/*.c)
 list(REMOVE_ITEM _zlib_srcs ${VORACLE_ZLIB_SRC_DIR}/gzlib.c ${VORACLE_ZLIB_SRC_DIR}/gzread.c ${VORACLE_ZLIB_SRC_DIR}/gzwrite.c ${VORACLE_ZLIB_SRC_DIR}/gzclose.c ${VORACLE_ZLIB_SRC_DIR}/compress.c ${VORACLE_ZLIB_SRC_DIR}/uncompr.c ${VORACLE_ZLIB_SRC_DIR}/contrib/minizip/ioapi.c ${VORACLE_ZLIB_SRC_DIR}/contrib/minizip/zip.c ${VORACLE_ZLIB_SRC_DIR}/contrib/minizip/unzip.c)
 add_library(voracle_zlib_win STATIC ${_zlib_srcs})
 target_include_directories(voracle_zlib_win PUBLIC ${VORACLE_ZLIB_SRC_DIR} ${VORACLE_ZLIB_SRC_DIR}/contrib/minizip)
 add_library(ZLIB::ZLIB ALIAS voracle_zlib_win)
elseif(WIN32)
 find_package(ZLIB REQUIRED)
else()
 find_package(ZLIB REQUIRED)
endif()
if(NOT WIN32)
 find_package(PkgConfig REQUIRED)
 if(NOT VORACLE_LINUX_ALSA AND NOT VORACLE_LINUX_PIPEWIRE)
  pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse-simple)
 endif()
 if(VORACLE_LINUX_PIPEWIRE)
  pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)
  pkg_check_modules(SPA REQUIRED IMPORTED_TARGET libspa-0.2)
 endif()
 pkg_check_modules(SAMPLERATE REQUIRED IMPORTED_TARGET samplerate)
 if(VORACLE_LINUX_ALSA)
  pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)
 endif()
else()
 find_package(PkgConfig)
 # SampleRate for Windows: prefer an explicit src dir (isolated cross build:
 #   -DVORACLE_SAMPLERATE_SRC_DIR=<libsamplerate-0.2.2> with src/*.c), else
 # a CONFIG package like the Qt desktop (find_package(SampleRate CONFIG)).
 set(VORACLE_SAMPLERATE_SRC_DIR "" CACHE PATH "libsamplerate sources (src/*.c) for the isolated Windows build")
 set(VORACLE_ZLIB_SRC_DIR "" CACHE PATH "zlib sources for the isolated Windows cross build")
 if(VORACLE_SAMPLERATE_SRC_DIR)
  add_library(voracle_samplerate_win STATIC
    ${VORACLE_SAMPLERATE_SRC_DIR}/src/samplerate.c
    ${VORACLE_SAMPLERATE_SRC_DIR}/src/src_linear.c
    ${VORACLE_SAMPLERATE_SRC_DIR}/src/src_zoh.c
    ${VORACLE_SAMPLERATE_SRC_DIR}/src/src_sinc.c)
  target_include_directories(voracle_samplerate_win PUBLIC ${VORACLE_SAMPLERATE_SRC_DIR}/include)
  # src_get_version() uses PACKAGE/VERSION (upstream CMake defines them);
  # common.h needs HAVE_STDBOOL_H for <stdbool.h> (upstream check_include_file).
  # ENABLE_SINC_* are required too: without them src_set_converter rejects
  # every sinc converter ("Bad converter number" at runtime) because
  # upstream generates them via its config.h. The sinc
  # coefficients ship in src/, so defining them is sufficient.
  target_compile_definitions(voracle_samplerate_win PRIVATE PACKAGE="libvoracle-samplerate" VERSION="0.2.2" HAVE_STDBOOL_H=1 ENABLE_SINC_BEST_CONVERTER=1 ENABLE_SINC_MEDIUM_CONVERTER=1 ENABLE_SINC_FAST_CONVERTER=1)
  set_target_properties(voracle_samplerate_win PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
  add_library(SampleRate::samplerate ALIAS voracle_samplerate_win)
 else()
  # Native MSVC CI: vcpkg provides the SampleRate CONFIG package, found
  # through the toolchain's CMAKE_PREFIX_PATH (as the former Qt build did).
  find_package(SampleRate CONFIG QUIET)
  if(NOT TARGET SampleRate::samplerate)
   message(FATAL_ERROR "Windows FLTK build needs libsamplerate: set -DVORACLE_SAMPLERATE_SRC_DIR=<src> (isolated cross build) or provide a SampleRate CONFIG package via vcpkg")
  endif()
 endif()
endif()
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
option(VORACLE_LINUX_ALSA "Use ALSA instead of PulseAudio on Linux (opt-in; default PulseAudio)" OFF)
option(VORACLE_LINUX_PIPEWIRE "Use native PipeWire on Linux (opt-in; default PulseAudio, mutually exclusive with ALSA)" OFF)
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
 target_include_directories(voracle_shaping PRIVATE ${_voracle_text_include_root})
 target_include_directories(voracle_shaping PUBLIC ${_voracle_text_include_root} ${_voracle_text_include_root}/harfbuzz ${_voracle_text_include_root}/fribidi ${_voracle_text_include_root}/freetype2)
# Link the versioned runtime libs by path (isolated builds and CI both
# have the runtime libs; -dev packages only add the unversioned links).
# Glob only the target arch dir (a loose /lib/*/ glob would happily
# pick a foreign-arch compat dir first).
 foreach(_lib harfbuzz fribidi freetype fontconfig)
  file(GLOB _found /lib/${CMAKE_LIBRARY_ARCHITECTURE}/lib${_lib}.so.* /usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}/lib${_lib}.so.*)
  if(NOT _found)
   message(FATAL_ERROR "voracle_shaping: lib${_lib} not found under /lib/${CMAKE_LIBRARY_ARCHITECTURE}")
  endif()
  list(GET _found 0 _first)
  target_link_libraries(voracle_shaping PUBLIC ${_first})
 endforeach()
endif()

# Translation catalogs: compile each .ts to a binary catalog, embed via xxd.
# ts2catalog runs at build time on the host: in cross builds it must be a
# native binary, so build it with the host compiler via ExternalProject-free
# explicit invocation when CMAKE_CROSSCOMPILING (or -DVORACLE_TS2CATALOG=).
set(VORACLE_TS2CATALOG "" CACHE FILEPATH "Host-native ts2catalog (required when cross-compiling)")
if(VORACLE_TS2CATALOG)
 add_custom_target(ts2catalog)
elseif(CMAKE_CROSSCOMPILING)
 # Build the host tool now with the host compiler (same single TU).
 find_program(_host_cxx NAMES c++ g++)
 if(NOT _host_cxx)
  message(FATAL_ERROR "Cross build needs a host C++ compiler for ts2catalog (or set -DVORACLE_TS2CATALOG=)")
 endif()
 set(_ts2catalog_bin ${CMAKE_BINARY_DIR}/host-tools/ts2catalog)
 add_custom_command(OUTPUT ${_ts2catalog_bin}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/host-tools
  COMMAND ${_host_cxx} -std=c++20 -O2 -o ${_ts2catalog_bin} ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ts2catalog.cpp
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ts2catalog.cpp
  COMMENT "host ts2catalog")
 add_custom_target(ts2catalog DEPENDS ${_ts2catalog_bin})
 set(VORACLE_TS2CATALOG ${_ts2catalog_bin})
else()
 add_executable(ts2catalog ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ts2catalog.cpp)
 set(VORACLE_TS2CATALOG $<TARGET_FILE:ts2catalog>)
endif()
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
  COMMAND ${VORACLE_TS2CATALOG}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../i18n/translations/voracle_${lang}.ts ${bin}
  DEPENDS ts2catalog ${CMAKE_CURRENT_SOURCE_DIR}/../../i18n/translations/voracle_${lang}.ts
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

# Environmental ambience assets: embedded like the voice catalog so a
# standalone exe copied alone still lists and plays every post-treatment
# effect. External files beside the exe keep precedence at runtime
# (discovery order in main.cpp, mirroring Qt's <exe>/environmental/).
set(VORACLE_ENV_ASSETS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../android/app/src/main/assets/environmental)
file(GLOB _env_opus_files ${VORACLE_ENV_ASSETS_DIR}/ambiences/*.opus)
list(SORT _env_opus_files)
set(VORACLE_ENV_TUS "")
foreach(_opus IN LISTS _env_opus_files)
 get_filename_component(_opus_name ${_opus} NAME_WE)
 set(_tu ${CMAKE_BINARY_DIR}/env-assets/env_${_opus_name}.cpp)
 list(APPEND VORACLE_ENV_TUS ${_tu})
 add_custom_command(OUTPUT ${_tu}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/env-assets
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/embed-environment.py
    --one ${_opus} ${_tu} ${_opus_name}.opus
  DEPENDS ${_opus} ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/embed-environment.py
  COMMENT "embed ambience ${_opus_name}")
endforeach()
set(VORACLE_ENV_HEADER ${CMAKE_BINARY_DIR}/env-assets/env-assets.h)
add_custom_command(OUTPUT ${VORACLE_ENV_HEADER}
 COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/env-assets
 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/embed-environment.py
   --header ${VORACLE_ENV_ASSETS_DIR} ${VORACLE_ENV_HEADER}
 DEPENDS ${_env_opus_files} ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/embed-environment.py
 COMMENT "embed environmental profiles")
add_custom_target(voracle_env_assets DEPENDS ${VORACLE_ENV_HEADER} ${VORACLE_ENV_TUS})

# Voice portraits (md-avatars.hpp), one TU.
set(VORACLE_AVATAR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/avatars)
file(GLOB _avatar_files CONFIGURE_DEPENDS ${VORACLE_AVATAR_DIR}/*.jpg)
set(VORACLE_AVATAR_TU ${CMAKE_BINARY_DIR}/env-assets/avatars.cpp)
add_custom_command(OUTPUT ${VORACLE_AVATAR_TU}
 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/embed-avatars.py
   ${VORACLE_AVATAR_DIR} ${VORACLE_AVATAR_TU}
 DEPENDS ${_avatar_files} ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/embed-avatars.py
 COMMENT "embed voice portraits")

if(UNIX AND NOT APPLE)
 find_package(PkgConfig REQUIRED)
 pkg_check_modules(DBUS REQUIRED IMPORTED_TARGET dbus-1)
endif()
add_library(voracle_fltk_ui STATIC ${VORACLE_ENV_TUS} ${VORACLE_AVATAR_TU})
# Interface (PUBLIC) includes/definitions: the executable compiles
# main.cpp/tray.cpp itself (once) and needs the same FLTK/core/assets
# view as this library; the headless test gets it too (harmless).
target_include_directories(voracle_fltk_ui PUBLIC
  ${FLTK_INCLUDE_DIR} ${VORACLE_CORE_DIR} ${CMAKE_BINARY_DIR}/catalogs ${CMAKE_BINARY_DIR}/env-assets
  ${VORACLE_WINDOWS_DIR})
target_compile_definitions(voracle_fltk_ui PUBLIC VORACLE_AUDIO)
if(VORACLE_R8BRAIN)
 target_compile_definitions(voracle_fltk_ui PUBLIC VORACLE_R8BRAIN=1 VORACLE_R8BRAIN_FIXED=1)
 target_include_directories(voracle_fltk_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/r8brain)
endif()
if(WIN32)
 # FLTK Windows build compiles the shared WASAPI/MMDevice headers without
 # Qt (platform/windows/qt-compat.hpp stand-ins). The Qt desktop build
 # never defines this.
 target_compile_definitions(voracle_fltk_ui PUBLIC VORACLE_FLTK_NO_QT=1)
endif()
target_link_libraries(voracle_fltk_ui PUBLIC
  ${FLTK_LIBRARY} ${FLTK_IMAGES_LIBRARY}
  voracle_pack_store_fltk voracle_shaping
  voracle_beatrice_core voracle_silero_core voracle_rnnoise_core
  voracle_environment_renderer
  Threads::Threads ZLIB::ZLIB)
if(WIN32)
 # Native WASAPI/MMDevice (platform/windows) needs COM + GUID libs, exactly
 # like voracle-desktop; libsamplerate comes from the isolated src build
 # or the SampleRate CONFIG package above. gdiplus: FLTK's GDI+ driver.
 target_link_libraries(voracle_fltk_ui PUBLIC SampleRate::samplerate ole32 propsys uuid gdiplus ws2_32 user32)
 # MinGW 12 headers declare PKEY_Device_FriendlyName extern without an
 # INITGUID definition (no libpropsys symbol), so define it here with the
 # SDK value. MSVC defines it via propsys.lib and never reaches this.
 if(MINGW)
  target_compile_definitions(voracle_fltk_ui PUBLIC INITGUID)
 endif()
else()
 if(VORACLE_LINUX_PIPEWIRE)
  target_link_libraries(voracle_fltk_ui PUBLIC PkgConfig::PIPEWIRE PkgConfig::SPA PkgConfig::SAMPLERATE)
  target_compile_definitions(voracle_fltk_ui PUBLIC VORACLE_LINUX_PIPEWIRE=1)
  if(VORACLE_LINUX_ALSA)
   message(FATAL_ERROR "VORACLE_LINUX_ALSA and VORACLE_LINUX_PIPEWIRE are mutually exclusive")
  endif()
 elseif(VORACLE_LINUX_ALSA)
  target_link_libraries(voracle_fltk_ui PUBLIC PkgConfig::ALSA PkgConfig::SAMPLERATE)
  target_compile_definitions(voracle_fltk_ui PUBLIC VORACLE_LINUX_ALSA=1)
 else()
  target_link_libraries(voracle_fltk_ui PUBLIC PkgConfig::PULSE PkgConfig::SAMPLERATE)
 endif()
 # main.cpp uses FontConfig directly on Linux (__has_include), even when
 # shaping itself is off: link its versioned runtime lib explicitly.
 file(GLOB _voracle_fontconfig_lib /lib/${CMAKE_LIBRARY_ARCHITECTURE}/libfontconfig.so.* /usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}/libfontconfig.so.*)
 if(_voracle_fontconfig_lib)
  list(GET _voracle_fontconfig_lib 0 _voracle_fontconfig_lib)
  target_link_libraries(voracle_fltk_ui PUBLIC ${_voracle_fontconfig_lib})
 endif()
 target_link_libraries(voracle_fltk_ui PUBLIC X11 Xcursor Xfixes Xrender Xinerama Xext)
endif()
if(UNIX AND NOT APPLE)
 target_link_libraries(voracle_fltk_ui PRIVATE PkgConfig::DBUS)
endif()
add_dependencies(voracle_fltk_ui voracle_catalogs voracle_env_assets)

# main.cpp (entry point) and tray.cpp compile exactly once, into the
# executable; the ui library supplies everything else. The headless
# test binary links the library only (its own test_main provides main).
add_executable(voracle-fltk main.cpp tray.cpp cloud-bank.cpp)
if(WIN32)
 target_sources(voracle-fltk PRIVATE uia-win.cpp)
 target_link_libraries(voracle-fltk PRIVATE uiautomationcore comctl32 dwmapi winhttp winmm)
endif()
# Shipped name: identical to the Qt build's executable name in every
# release so far (voracle-desktop / voracle-desktop.exe), so installs,
# shortcuts, the single-instance identity and the packs root all stay
# stable whichever frontend a user runs. The CMake target keeps its
# voracle-fltk name; only the output file is renamed.
set_target_properties(voracle-fltk PROPERTIES OUTPUT_NAME "voracle-desktop")
# (Backend/Win32 compile definitions are PUBLIC on the ui library, so
# this executable's main.cpp/tray.cpp see the same view.)
target_link_libraries(voracle-fltk PRIVATE voracle_fltk_ui)
if(UNIX AND NOT APPLE)
 target_link_libraries(voracle-fltk PRIVATE PkgConfig::DBUS)
endif()
add_dependencies(voracle-fltk voracle_catalogs voracle_env_assets)
if(WIN32)
 set_target_properties(voracle-fltk PROPERTIES WIN32_EXECUTABLE TRUE)
 # App icon/version resource, same file the Qt desktop embeds.
 target_sources(voracle-fltk PRIVATE ${VORACLE_WINDOWS_DIR}/voracle.rc)
 # Packaging:
 # fully static MinGW runtime = one exe, 9.64 MiB stripped (vs 36.27 MiB
 # shared deployment). Default ON for MinGW cross builds; MSVC builds use
 # the CRT choice of their toolchain and ignore this.
 if(MINGW)
  option(VORACLE_WINDOWS_STATIC_RUNTIME "Link libstdc++/libgcc/pthread statically (single-exe distribution)" ON)
 else()
  set(VORACLE_WINDOWS_STATIC_RUNTIME OFF)
 endif()
 if(VORACLE_WINDOWS_STATIC_RUNTIME)
  target_link_options(voracle-fltk PRIVATE -static)
 endif()
 # Strip the installed exe in Release builds only. Debug builds keep
 # their symbols (stripping them would destroy the debug info the build
 # type exists to provide). Opt-out with -DVORACLE_WINDOWS_STRIP_EXE=OFF.
 option(VORACLE_WINDOWS_STRIP_EXE "Strip voracle-desktop.exe after linking (Release only)" ON)
 if(VORACLE_WINDOWS_STRIP_EXE AND CMAKE_BUILD_TYPE STREQUAL "Release")
  find_program(VORACLE_STRIP NAMES strip x86_64-w64-mingw32-strip)
  if(VORACLE_STRIP)
   add_custom_command(TARGET voracle-fltk POST_BUILD
    COMMAND ${VORACLE_STRIP} "$<TARGET_FILE:voracle-fltk>"
    COMMENT "strip voracle-desktop.exe (Release)")
  endif()
 endif()
endif()

# Desktop integration (Linux): executable, .desktop entry and icon.
if(UNIX AND NOT APPLE)
 # Strip the installed exe in Release builds, like the Windows rule
 # below (Debug keeps symbols). Saves the .symtab (~1-3 MB).
 option(VORACLE_LINUX_STRIP_EXE "Strip voracle-desktop at install time (Release only)" ON)
 if(VORACLE_LINUX_STRIP_EXE AND CMAKE_BUILD_TYPE STREQUAL "Release")
  install(CODE "
   execute_process(COMMAND strip \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/voracle-desktop\" ERROR_QUIET)" COMPONENT Runtime)
 endif()
 install(TARGETS voracle-fltk RUNTIME DESTINATION bin)
 install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../../platform/linux/voracle.desktop
         DESTINATION share/applications)
 install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../../platform/linux/voracle.png
         DESTINATION share/icons/hicolor/128x128/apps RENAME voracle.png)
endif()

# Headless smoke binary (no display needed beyond Xvfb/Offscreen).
add_executable(voracle-fltk-test test_main.cpp)
target_link_libraries(voracle-fltk-test PRIVATE voracle_fltk_ui)

# Automated GUI regression modes (need a display: Xvfb on Linux/CI).
# --layout-check: geometry invariants of both scroll pages.
# --interaction-check: device combos openable after enumeration +
# every range slider callback wired (regression test for the
# 2.7.0 slider-drag crash and dead device menus).
if(BUILD_TESTING)
  add_test(NAME fltk-layout-check COMMAND voracle-fltk --layout-check)
  add_test(NAME fltk-interaction-check COMMAND voracle-fltk --interaction-check)
  set_tests_properties(fltk-layout-check fltk-interaction-check PROPERTIES TIMEOUT 180)
endif()
