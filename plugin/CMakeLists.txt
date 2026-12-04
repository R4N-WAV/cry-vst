# Glide VST3 plug-in. Configure from the repository root with
#   -DGLIDE_BUILD_PLUGIN=ON -DGLIDE_VST3_SDK=/path/to/vst3sdk
if(NOT GLIDE_VST3_SDK)
  message(FATAL_ERROR "Set GLIDE_VST3_SDK to the VST3 SDK root (tested: v3.8.1_build_84, MIT)")
endif()

option(GLIDE_WITH_EDITOR "Build the VSTGUI editor" ON)
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES ON CACHE BOOL "" FORCE)  # builds the validator
set(SMTG_ENABLE_VSTGUI_SUPPORT ${GLIDE_WITH_EDITOR} CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR ON CACHE BOOL "" FORCE)

set(vst3sdk_SOURCE_DIR ${GLIDE_VST3_SDK})
list(APPEND CMAKE_MODULE_PATH "${GLIDE_VST3_SDK}/cmake/modules")
add_subdirectory(${GLIDE_VST3_SDK} ${CMAKE_BINARY_DIR}/vst3sdk)
smtg_enable_vst3_sdk()

set(glide_plugin_sources
  source/glide_entry.cpp
  source/glide_ids.h
  source/glide_state.cpp
  source/glide_state.h
  source/glide_vst_controller.cpp
  source/glide_vst_controller.h
  source/glide_vst_processor.cpp
  source/glide_vst_processor.h
  source/version.h
)
if(GLIDE_WITH_EDITOR)
  list(APPEND glide_plugin_sources source/glide_editor.cpp source/glide_editor.h)
endif()

smtg_add_vst3plugin(Glide ${glide_plugin_sources})
target_compile_features(Glide PUBLIC cxx_std_20)
target_link_libraries(Glide PRIVATE sdk glide_engine)
if(GLIDE_WITH_EDITOR)
  target_link_libraries(Glide PRIVATE vstgui_support)
  target_compile_definitions(Glide PRIVATE GLIDE_WITH_EDITOR=1)
endif()
if(SMTG_WIN)
  target_sources(Glide PRIVATE resource/win32resource.rc)
endif()
smtg_target_configure_version_file(Glide)

# In-process host harness for the built bundle (not a DAW test).
set(_hp ${GLIDE_VST3_SDK}/public.sdk/source)
set(glide_hosttest_platform ${_hp}/vst/hosting/module_linux.cpp)
if(SMTG_WIN)
  set(glide_hosttest_platform ${_hp}/vst/hosting/module_win32.cpp)
endif()
add_executable(glide_hosttest tests/hosttest.cpp ${_hp}/vst/hosting/plugprovider.cpp ${_hp}/common/memorystream.cpp
  ${_hp}/vst/moduleinfo/moduleinfoparser.cpp ${glide_hosttest_platform})
target_link_libraries(glide_hosttest PRIVATE sdk_hosting sdk ${CMAKE_DL_LIBS})
if(SMTG_LINUX)
  target_link_libraries(glide_hosttest PRIVATE stdc++fs)
endif()
target_compile_features(glide_hosttest PRIVATE cxx_std_20)

# Linux-only editor smoke test (opens the editor in an X11 window; run under xvfb-run).
if(SMTG_LINUX AND GLIDE_WITH_EDITOR)
  add_executable(glide_uishot tests/uishot_linux.cpp source/glide_state.cpp ${_hp}/vst/hosting/plugprovider.cpp
    ${_hp}/common/memorystream.cpp ${_hp}/vst/moduleinfo/moduleinfoparser.cpp ${glide_hosttest_platform})
  target_link_libraries(glide_uishot PRIVATE glide_engine sdk_hosting sdk X11 ${CMAKE_DL_LIBS} stdc++fs)
  target_compile_features(glide_uishot PRIVATE cxx_std_20)
endif()
