# Cry VST3 plug-in (built on the Glide engine). Configure from the repository root with
#   -DGLIDE_BUILD_PLUGIN=ON -DGLIDE_VST3_SDK=/path/to/vst3sdk
if(NOT GLIDE_VST3_SDK)
  message(FATAL_ERROR "Set GLIDE_VST3_SDK to the VST3 SDK root (tested: v3.8.1_build_84, MIT)")
endif()

option(GLIDE_WITH_EDITOR "Build the VSTGUI editor" ON)
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES ON CACHE BOOL "" FORCE)  # builds the validator
set(SMTG_ENABLE_VSTGUI_SUPPORT ${GLIDE_WITH_EDITOR} CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
if(MINGW AND GLIDE_WITH_EDITOR)
  # The SDK's VSTGUI setup forces VSTGUI's standalone library on, which has no MinGW
  # sources, and its hosting examples include an MSVC-only VSTGUI app. For MinGW we
  # add VSTGUI ourselves (below) and build the validator from a GLIDE_WITH_EDITOR=OFF tree.
  set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
  set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(GLIDE_OWN_VSTGUI ON)
endif()
if(CMAKE_CROSSCOMPILING)
  set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)   # run it under the target OS (or wine) instead
else()
  set(SMTG_RUN_VST_VALIDATOR ON CACHE BOOL "" FORCE)
endif()

set(vst3sdk_SOURCE_DIR ${GLIDE_VST3_SDK})
list(APPEND CMAKE_MODULE_PATH "${GLIDE_VST3_SDK}/cmake/modules")
add_subdirectory(${GLIDE_VST3_SDK} ${CMAKE_BINARY_DIR}/vst3sdk)
smtg_enable_vst3_sdk()

if(WIN32 AND NOT CMAKE_HOST_WIN32)
  # Cross-compiling for Windows: the SDK's folder-icon step runs Windows' `attrib`.
  # Copy the icon files without it (the icon is cosmetic only).
  function(smtg_target_add_folder_icon target icon)
    get_target_property(_pkg ${target} SMTG_PLUGIN_PACKAGE_PATH)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy ${icon} ${_pkg}/PlugIn.ico
      COMMAND ${CMAKE_COMMAND} -E copy ${GLIDE_VST3_SDK}/cmake/templates/desktop.ini.in ${_pkg}/desktop.ini)
  endfunction()
  # moduleinfotool.exe is a Windows program: run it through the toolchain's emulator
  # (wine) when there is one, otherwise skip moduleinfo.json (it is optional for hosts).
  function(smtg_target_create_module_info_file target)
    if(NOT CMAKE_CROSSCOMPILING_EMULATOR)
      message(WARNING "No Windows emulator (wine): ${target} is built without moduleinfo.json")
      return()
    endif()
    add_dependencies(${target} moduleinfotool)
    get_target_property(_pkg ${target} SMTG_PLUGIN_PACKAGE_PATH)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:moduleinfotool> -create -version ${PROJECT_VERSION}
        -path "${_pkg}" -output "${_pkg}/Contents/Resources/moduleinfo.json"
      WORKING_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
  endfunction()
endif()

if(MINGW)
  # MinGW has no std::aligned_alloc; only the SDK's DataExchange utility uses it and
  # Glide does not, so leave it out of the sdk library.
  get_target_property(_sdk_srcs sdk SOURCES)
  list(FILTER _sdk_srcs EXCLUDE REGEX "dataexchange\\.cpp$")
  set_target_properties(sdk PROPERTIES SOURCES "${_sdk_srcs}")
endif()

if(GLIDE_OWN_VSTGUI)
  set(VSTGUI_STANDALONE OFF)
  set(VSTGUI_STANDALONE_EXAMPLES OFF)
  set(VSTGUI_TOOLS OFF)
  set(VSTGUI_DISABLE_UNITTESTS 1)
  set(_vg ${GLIDE_VST3_SDK}/vstgui4)
  add_subdirectory(${_vg}/vstgui ${CMAKE_BINARY_DIR}/VSTGUI.build)
  # mingw-w64's dwrite_3.h names the IDWriteFontSet overloads differently; Glide ships no
  # custom fonts, so build without VSTGUI's custom-font loader.
  target_compile_definitions(vstgui PRIVATE VSTGUI_WIN32_CUSTOMFONT_SUPPORT=0)
  # MSVC's Concurrency Runtime (<ppltasks.h>) is not in mingw-w64: use a small shim.
  target_include_directories(vstgui BEFORE PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/mingw)
  set_source_files_properties(${_vg}/vstgui/lib/platform/win32/win32directcomposition.cpp
    TARGET_DIRECTORY vstgui PROPERTIES
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/mingw/glide_mingw_dcomp_shim.h")
  set_source_files_properties(${_vg}/vstgui/lib/platform/win32/win32frame.cpp
    TARGET_DIRECTORY vstgui PROPERTIES COMPILE_OPTIONS "-include;codecvt;-include;locale")
  add_library(vstgui_support STATIC
    ${_vg}/vstgui/plugin-bindings/vst3groupcontroller.cpp
    ${_vg}/vstgui/plugin-bindings/vst3padcontroller.cpp
    ${_vg}/vstgui/plugin-bindings/vst3editor.cpp
    ${GLIDE_VST3_SDK}/public.sdk/source/vst/vstguieditor.cpp
    ${GLIDE_VST3_SDK}/public.sdk/source/vst/vstgui_win32_bundle_support.cpp)
  # bitmaps are loaded from the bundle's Resources folder
  target_compile_definitions(vstgui_support PUBLIC SMTG_MODULE_IS_BUNDLE=1)
  target_link_libraries(vstgui_support PUBLIC base vstgui vstgui_uidescription)
  target_include_directories(vstgui_support PUBLIC ${_vg})
  # MSVC links these through #pragma comment(lib); MinGW needs them listed.
  target_link_libraries(vstgui PUBLIC d2d1 dwrite d3d11 dxgi dcomp windowscodecs opengl32 imm32
    shlwapi dwmapi ole32 oleaut32 uuid comdlg32 shell32 user32 gdi32 winmm)
endif()

set(glide_plugin_sources
  source/cry_theme.cpp
  source/cry_theme.h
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
  list(APPEND glide_plugin_sources source/cry_editor.cpp source/cry_editor.h source/cry_layout.h)
endif()

smtg_add_vst3plugin(Cry ${glide_plugin_sources})
configure_file(source/cry_version.h.in ${CMAKE_BINARY_DIR}/generated/cry_version.h @ONLY)
target_include_directories(Cry PRIVATE ${CMAKE_BINARY_DIR}/generated)
target_compile_features(Cry PUBLIC cxx_std_20)
target_link_libraries(Cry PRIVATE sdk glide_engine)
if(GLIDE_WITH_EDITOR)
  target_link_libraries(Cry PRIVATE vstgui_support)
  target_compile_definitions(Cry PRIVATE GLIDE_WITH_EDITOR=1)
  # The rendered panel: one set of bitmaps per theme, in the bundle's Resources folder.
  set(_themes cobalt cerulean steel ultramarine)
  set(cry_resources "")
  foreach(_t ${_themes})
    foreach(_k bg knob inout switch mix)
      list(APPEND cry_resources resource/${_k}_${_t}.png)
    endforeach()
  endforeach()
  smtg_target_add_plugin_resources(Cry RESOURCES ${cry_resources})
endif()
if(APPLE)
  target_link_libraries(Cry PRIVATE "-framework ApplicationServices")   # key state for the theme switch
endif()
if(SMTG_WIN)
  target_sources(Cry PRIVATE resource/win32resource.rc)
endif()
smtg_target_configure_version_file(Cry)

# In-process host harness for the built bundle (not a DAW test).
set(_hp ${GLIDE_VST3_SDK}/public.sdk/source)
set(glide_hosttest_platform ${_hp}/vst/hosting/module_linux.cpp)
if(SMTG_WIN)
  set(glide_hosttest_platform ${_hp}/vst/hosting/module_win32.cpp)
endif()
add_executable(glide_hosttest tests/hosttest.cpp source/glide_state.cpp ${_hp}/vst/hosting/plugprovider.cpp
  ${_hp}/common/memorystream.cpp ${_hp}/vst/moduleinfo/moduleinfoparser.cpp ${glide_hosttest_platform})
target_link_libraries(glide_hosttest PRIVATE glide_engine sdk_hosting sdk ${CMAKE_DL_LIBS})
if(SMTG_LINUX)
  target_link_libraries(glide_hosttest PRIVATE stdc++fs)
endif()
target_compile_features(glide_hosttest PRIVATE cxx_std_20)
target_include_directories(glide_hosttest PRIVATE ${CMAKE_BINARY_DIR}/generated)

# Linux-only editor smoke test (opens the editor in an X11 window; run under xvfb-run).
if(SMTG_LINUX AND GLIDE_WITH_EDITOR)
  add_executable(glide_uishot tests/uishot_linux.cpp source/glide_state.cpp ${_hp}/vst/hosting/plugprovider.cpp
    ${_hp}/common/memorystream.cpp ${_hp}/vst/moduleinfo/moduleinfoparser.cpp ${glide_hosttest_platform})
  target_link_libraries(glide_uishot PRIVATE glide_engine sdk_hosting sdk X11 ${CMAKE_DL_LIBS} stdc++fs)
  target_compile_features(glide_uishot PRIVATE cxx_std_20)
  # real-input editor test (XTest): right-click routing, cent motion, MIX trim, toggles
  add_executable(cry_uitest tests/uitest_linux.cpp ${_hp}/vst/hosting/plugprovider.cpp ${glide_hosttest_platform})
  target_link_libraries(cry_uitest PRIVATE sdk_hosting sdk X11 Xtst ${CMAKE_DL_LIBS} stdc++fs)
  target_compile_features(cry_uitest PRIVATE cxx_std_20)
endif()

# Long-run exposure harness (null sink) for the built bundle.
add_executable(cry_soak tests/soak.cpp ${_hp}/vst/hosting/plugprovider.cpp ${glide_hosttest_platform})
target_link_libraries(cry_soak PRIVATE glide_engine sdk_hosting sdk ${CMAKE_DL_LIBS})
if(SMTG_LINUX)
  target_link_libraries(cry_soak PRIVATE stdc++fs)
endif()
target_compile_features(cry_soak PRIVATE cxx_std_20)
add_executable(cry_exposure tests/exposure.cpp ${_hp}/vst/hosting/plugprovider.cpp ${glide_hosttest_platform})
target_link_libraries(cry_exposure PRIVATE sdk_hosting sdk ${CMAKE_DL_LIBS})
if(SMTG_LINUX)
  target_link_libraries(cry_exposure PRIVATE stdc++fs)
endif()
target_compile_features(cry_exposure PRIVATE cxx_std_20)
