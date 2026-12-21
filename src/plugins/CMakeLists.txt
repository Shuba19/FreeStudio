# Plugin hosting and management.
#
# Two libraries on purpose:
#   freestudio::plugins          what the DAW links: registry, scanner driver, sandbox client,
#                              engine nodes, pack integration. Never loads plugin code.
#   freestudio::plugin_hosting   format hosts (CLAP, LV2, VST3) and the sandbox server.
#                              Linked only into freestudio-plugin-host.

add_library(freestudio_plugins
  PluginInfo.cpp
  PluginRegistry.cpp
  PluginScanner.cpp
  SandboxedPlugin.cpp
  PluginNode.cpp
  PackPlugins.cpp
  Process.cpp
  Vst3Scan.cpp        # reads moduleinfo.json only, no plugin code
)
add_library(freestudio::plugins ALIAS freestudio_plugins)
target_include_directories(freestudio_plugins PUBLIC include)
target_link_libraries(freestudio_plugins PUBLIC freestudio::engine freestudio::packages)
find_package(Threads REQUIRED)
target_link_libraries(freestudio_plugins PUBLIC Threads::Threads)

add_library(freestudio_plugin_hosting
  ClapHost.cpp
  Vst3Host.cpp
  Vst3Iids.cpp
  ${PROJECT_SOURCE_DIR}/third_party/vst3/pluginterfaces/base/funknown.cpp
  ${PROJECT_SOURCE_DIR}/third_party/vst3/pluginterfaces/base/coreiids.cpp
  PluginInstance.cpp
  ScanHelper.cpp
  SandboxHost.cpp
)
add_library(freestudio::plugin_hosting ALIAS freestudio_plugin_hosting)
target_link_libraries(freestudio_plugin_hosting PUBLIC freestudio::plugins ${CMAKE_DL_LIBS})
# CLAP headers are vendored (MIT, header-only); see third_party/clap/VENDORED.txt.
target_include_directories(freestudio_plugin_hosting SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/clap/include)
# VST3 interface headers are vendored (MIT since VST SDK 3.8); see third_party/vst3/VENDORED.txt.
target_include_directories(freestudio_plugin_hosting SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/vst3)
# The vendored SDK sources are third-party code: build them without our warning flags.
set_source_files_properties(
  ${PROJECT_SOURCE_DIR}/third_party/vst3/pluginterfaces/base/funknown.cpp
  ${PROJECT_SOURCE_DIR}/third_party/vst3/pluginterfaces/base/coreiids.cpp
  PROPERTIES COMPILE_OPTIONS "-w")

if(FREESTUDIO_WITH_LV2)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(LILV IMPORTED_TARGET lilv-0)
  endif()
endif()
if(LILV_FOUND)
  target_sources(freestudio_plugin_hosting PRIVATE Lv2Host.cpp)
  target_link_libraries(freestudio_plugin_hosting PRIVATE PkgConfig::LILV)
  set_property(GLOBAL PROPERTY FREESTUDIO_HAVE_LV2 ON)
  message(STATUS "FreeStudio: LV2 hosting enabled (lilv ${LILV_VERSION})")
else()
  target_sources(freestudio_plugin_hosting PRIVATE Lv2Stub.cpp)
  message(STATUS "FreeStudio: lilv not found, LV2 hosting disabled")
endif()
