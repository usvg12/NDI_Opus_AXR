# Host tests. See docs/TESTING.md.

add_library(lp_testing STATIC testing.cpp)
target_link_libraries(lp_testing PUBLIC lp_core PRIVATE lp_options)

function(lp_add_test name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE lp_testing lp_options)
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 300)
endfunction()

lp_add_test(test_base test_base.cpp)
lp_add_test(test_video test_video.cpp)
lp_add_test(test_audio test_audio.cpp)

find_package(JNI QUIET COMPONENTS)

# Loaded with dlopen, exactly like the real runtime.
add_library(fake_ndi MODULE fake_ndi/fake_ndi.cpp)
target_include_directories(fake_ndi PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(fake_ndi PRIVATE lp_ndi_headers Threads::Threads ${CMAKE_DL_LIBS} lp_options)
if(JAVA_INCLUDE_PATH AND JAVA_INCLUDE_PATH2)
  target_sources(fake_ndi PRIVATE jni_host/fake_ndi_jni.cpp)
  target_include_directories(fake_ndi SYSTEM PRIVATE ${JAVA_INCLUDE_PATH} ${JAVA_INCLUDE_PATH2})
endif()

foreach(name test_ndi test_player)
  lp_add_test(${name} ${name}.cpp)
  target_compile_definitions(${name} PRIVATE LP_FAKE_NDI_PATH="$<TARGET_FILE:fake_ndi>")
  add_dependencies(${name} fake_ndi)
endforeach()
lp_add_test(test_ndi_real test_ndi_real.cpp)

# GPU tests run on any Vulkan device, including a software one, and are skipped if there is none.
lp_add_test(test_render test_render.cpp gpu_harness.cpp)
lp_add_test(test_render_loop test_render_loop.cpp gpu_harness.cpp)
lp_add_test(test_engine test_engine.cpp gpu_harness.cpp)
target_compile_definitions(test_engine PRIVATE LP_FAKE_NDI_PATH="$<TARGET_FILE:fake_ndi>")
add_dependencies(test_engine fake_ndi)

# The JNI library for this computer, so that the Kotlin side can be tested against the real engine
# (see engine/build.gradle.kts).
if(JAVA_INCLUDE_PATH AND JAVA_INCLUDE_PATH2)
  add_library(lumaport_engine SHARED ${CMAKE_SOURCE_DIR}/jni/jni_bridge.cpp jni_host/platform_host.cpp)
  target_include_directories(lumaport_engine SYSTEM PRIVATE ${JAVA_INCLUDE_PATH} ${JAVA_INCLUDE_PATH2})
  target_link_libraries(lumaport_engine PRIVATE lp_core lp_options)
endif()
