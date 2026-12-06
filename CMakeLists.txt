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

add_library(glide_engine STATIC
  engine/src/automation.cpp
  engine/src/draw_curve.cpp
  engine/src/fft.cpp
  engine/src/spectral_engine.cpp
  engine/src/glide_processor.cpp
  engine/src/wav_io.cpp
)
target_include_directories(glide_engine PUBLIC engine/include)
if(MSVC)
  target_compile_options(glide_engine PRIVATE /W4 /fp:precise)
else()
  target_compile_options(glide_engine PRIVATE -Wall -Wextra -fno-fast-math)
endif()

if(GLIDE_BUILD_TOOLS)
  add_executable(glide_render harness/glide_render.cpp harness/wsola_reference.cpp)
  target_link_libraries(glide_render PRIVATE glide_engine)
  add_executable(cry_bench harness/cry_bench.cpp)
  target_link_libraries(cry_bench PRIVATE glide_engine)
  add_executable(glide_tests tests/test_main.cpp)
  target_link_libraries(glide_tests PRIVATE glide_engine)
  target_include_directories(glide_tests PRIVATE harness)
  enable_testing()
  add_test(NAME glide_tests COMMAND glide_tests)
endif()

if(GLIDE_BUILD_PLUGIN)
  add_subdirectory(plugin)
endif()
