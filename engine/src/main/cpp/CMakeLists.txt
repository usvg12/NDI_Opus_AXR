cmake_minimum_required(VERSION 3.22)
project(lumaport_engine CXX)

# The engine is one portable static library (core/). Gradle builds it into the Android JNI library; configured
# on a development machine, this same file builds the tests instead:
#
#   cmake -S engine/src/main/cpp -B build/host -G Ninja && cmake --build build/host && ctest --test-dir build/host

option(LP_WERROR "Treat compiler warnings as errors" OFF)
set(LP_SANITIZE "" CACHE STRING "Sanitizers for host builds, e.g. 'address,undefined' or 'thread'")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

if(LP_SANITIZE)
  add_compile_options(-fsanitize=${LP_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
  add_link_options(-fsanitize=${LP_SANITIZE})
endif()

find_package(Threads REQUIRED)

add_library(lp_options INTERFACE)
target_compile_options(lp_options INTERFACE
  -Wall -Wextra -Wshadow -Wconversion -Wnon-virtual-dtor -Woverloaded-virtual
  -Wno-missing-field-initializers $<$<BOOL:${LP_WERROR}>:-Werror>)

# Vendor headers are third-party code: do not hold them to our warning levels.
add_library(lp_ndi_headers INTERFACE)
target_include_directories(lp_ndi_headers SYSTEM INTERFACE third_party/ndi/include)

# Shaders become C arrays, included by video_renderer.cpp. The NDK ships the compiler.
find_program(LP_GLSLC glslc
  HINTS "${ANDROID_NDK}/shader-tools/${ANDROID_HOST_TAG}"
        "$ENV{ANDROID_NDK_HOME}/shader-tools/linux-x86_64"
        "$ENV{ANDROID_NDK_HOME}/shader-tools/darwin-x86_64"
  NO_CMAKE_FIND_ROOT_PATH REQUIRED)
set(LP_SHADER_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/core/render/shaders)
set(LP_SHADER_BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${LP_SHADER_BINARY_DIR})
set(LP_SHADER_OUTPUTS)
foreach(shader fullscreen.vert unpack.frag deinterlace.frag scale.frag)
  set(output ${LP_SHADER_BINARY_DIR}/${shader}.inc)
  add_custom_command(
    OUTPUT ${output}
    COMMAND ${LP_GLSLC} --target-env=vulkan1.1 -O -Werror -mfmt=c -MD -MF ${output}.d -o ${output} ${LP_SHADER_SOURCE_DIR}/${shader}
    DEPENDS ${LP_SHADER_SOURCE_DIR}/${shader}
    DEPFILE ${output}.d
    COMMENT "Compiling shader ${shader}"
    VERBATIM)
  list(APPEND LP_SHADER_OUTPUTS ${output})
endforeach()

add_library(lp_core STATIC
  ${LP_SHADER_OUTPUTS}
  core/audio/audio_pipeline.cpp
  core/base/json.cpp
  core/base/log.cpp
  core/base/parallel_copy.cpp
  core/base/unicode.cpp
  core/base/worker.cpp
  core/engine/engine.cpp
  core/engine/player.cpp
  core/engine/reception_monitor.cpp
  core/engine/viewer.cpp
  core/ndi/finder.cpp
  core/ndi/ndi_config.cpp
  core/ndi/ndi_receiver.cpp
  core/ndi/ndi_runtime.cpp
  core/ndi/xml_scan.cpp
  core/render/color_plan.cpp
  core/render/gpu.cpp
  core/render/output_sizer.cpp
  core/render/render_loop.cpp
  core/render/scaler.cpp
  core/render/surface_target.cpp
  core/render/video_renderer.cpp
  core/render/vk_api.cpp
  core/video/color.cpp
  core/video/color_math.cpp
  core/video/frame_pacer.cpp
  core/video/frame_pool.cpp
  core/video/stereo_detector.cpp
  core/video/test_pattern.cpp
  core/video/video_frame.cpp)
target_include_directories(lp_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE ${LP_SHADER_BINARY_DIR})
target_link_libraries(lp_core PUBLIC lp_ndi_headers Threads::Threads ${CMAKE_DL_LIBS} PRIVATE lp_options)

# The resampler's inner loop is the only hot scalar code in the engine, so optimise it even in debug builds.
set_source_files_properties(core/audio/audio_pipeline.cpp PROPERTIES COMPILE_OPTIONS "-O3")

if(ANDROID)
  add_library(lumaport_engine SHARED jni/jni_bridge.cpp android/platform_android.cpp)
  target_link_libraries(lumaport_engine PRIVATE lp_core lp_options aaudio android log nativewindow)
else()
  enable_testing()
  add_subdirectory(tests)
endif()
