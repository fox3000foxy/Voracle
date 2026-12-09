cmake_minimum_required(VERSION 3.22)
project(voracle_android LANGUAGES C CXX)

get_filename_component(ENGINE "${CMAKE_CURRENT_LIST_DIR}/../../../../../engine" ABSOLUTE)
set(ORT_LIBRARY "${ORT_ANDROID_ROOT}/jni/${ANDROID_ABI}/libonnxruntime.so")
if(NOT EXISTS "${ORT_LIBRARY}" OR NOT EXISTS "${ORT_ANDROID_ROOT}/headers/onnxruntime_cxx_api.h")
    message(FATAL_ERROR "Set -PortAndroidRoot to an unpacked ONNX Runtime Android AAR")
endif()
if(NOT EXISTS "${POCKETFFT_ROOT}/pocketfft_hdronly.h")
    message(FATAL_ERROR "Set -PpocketfftRoot to the directory containing pocketfft_hdronly.h")
endif()

add_library(onnxruntime SHARED IMPORTED)
set_target_properties(onnxruntime PROPERTIES IMPORTED_LOCATION "${ORT_LIBRARY}")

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

if(NOT EXISTS "${RUBBERBAND_ROOT}/single/RubberBandSingle.cpp")
    message(FATAL_ERROR "Set -PrubberbandRoot to the Rubber Band 3.3.0 source directory")
endif()
add_library(rubberband STATIC "${RUBBERBAND_ROOT}/single/RubberBandSingle.cpp")
target_compile_features(rubberband PRIVATE cxx_std_17)
target_include_directories(rubberband PUBLIC "${RUBBERBAND_ROOT}")
target_compile_options(rubberband PRIVATE -O3)
set_target_properties(rubberband PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(voracle_jni SHARED bridge.cpp "${ENGINE}/src/api.cpp"
    "${ENGINE}/src/istft.cpp" "${ENGINE}/src/rnnoise.cpp")
target_compile_features(voracle_jni PRIVATE cxx_std_17)
target_include_directories(voracle_jni PRIVATE "${ENGINE}/include" "${ORT_ANDROID_ROOT}/headers" "${POCKETFFT_ROOT}")
target_link_libraries(voracle_jni PRIVATE onnxruntime rnnoise rubberband)

# Keep DSP and RNNoise fast in the installable debug build.
target_compile_options(rnnoise PRIVATE -O3)
target_compile_options(voracle_jni PRIVATE -O3)
