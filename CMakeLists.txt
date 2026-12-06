cmake_minimum_required(VERSION 3.22)
# The release version has one source: the VERSION file. It feeds the plug-in's factory info, the Windows
# version resource, moduleinfo.json, the installer and the CI artifact names.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" CRY_VERSION LIMIT_COUNT 1)
project(Glide VERSION ${CRY_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(GLIDE_BUILD_PLUGIN "Build the VST3 plug-in (needs the VST3 SDK)" OFF)
option(GLIDE_BUILD_TOOLS "Build render harness and tests" ON)
set(GLIDE_VST3_SDK "" CACHE PATH "Path to the VST3 SDK root")

set(GLIDE_ENGINE_SOURCES
  engine/src/automation.cpp
  engine/src/draw_curve.cpp
  engine/src/fft.cpp
  engine/src/input_align.cpp
  engine/src/spectral_engine.cpp
  engine/src/glide_processor.cpp
  engine/src/voicing.cpp
  engine/src/output_guard.cpp
  engine/src/wav_io.cpp
)
function(glide_engine_flags tgt)
  target_include_directories(${tgt} PUBLIC engine/include)
  if(MSVC)
    target_compile_options(${tgt} PRIVATE /W4 /fp:precise)
  else()
    target_compile_options(${tgt} PRIVATE -Wall -Wextra -fno-fast-math)
    # the output guard's finite checks must never be optimised away
    set_source_files_properties(engine/src/output_guard.cpp TARGET_DIRECTORY ${tgt} PROPERTIES
      COMPILE_OPTIONS "-fno-finite-math-only;-fno-fast-math")
  endif()
endfunction()
add_library(glide_engine STATIC ${GLIDE_ENGINE_SOURCES})
glide_engine_flags(glide_engine)
# Diagnostic build of the same sources with fault-injection hooks (harness only; never in the plug-in).
add_library(glide_engine_diag STATIC ${GLIDE_ENGINE_SOURCES})
glide_engine_flags(glide_engine_diag)
target_compile_definitions(glide_engine_diag PUBLIC GLIDE_FAULT_INJECTION=1)

if(GLIDE_BUILD_TOOLS)
  add_executable(glide_render harness/glide_render.cpp harness/wsola_reference.cpp)
  target_link_libraries(glide_render PRIVATE glide_engine)
  add_executable(cry_bench harness/cry_bench.cpp)
  target_link_libraries(cry_bench PRIVATE glide_engine)
  add_executable(glide_tests tests/test_main.cpp)
  target_link_libraries(glide_tests PRIVATE glide_engine)
  target_include_directories(glide_tests PRIVATE harness)
  add_executable(cry_tests_v150 tests/test_v150.cpp)
  target_link_libraries(cry_tests_v150 PRIVATE glide_engine_diag)
  add_executable(cry_tests_v160 tests/test_v160.cpp)
  target_link_libraries(cry_tests_v160 PRIVATE glide_engine)
  enable_testing()
  add_test(NAME glide_tests COMMAND glide_tests)
  add_test(NAME cry_tests_v150 COMMAND cry_tests_v150)
  add_test(NAME cry_tests_v160 COMMAND cry_tests_v160)
endif()

if(GLIDE_BUILD_PLUGIN)
  add_subdirectory(plugin)
endif()
