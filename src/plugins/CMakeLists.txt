# Plugin hosting and management.
#
# Two libraries on purpose:
#   beatloom::plugins          what the DAW links: registry, scanner driver, sandbox client,
#                              engine nodes, pack integration. Never loads plugin code.
#   beatloom::plugin_hosting   format hosts (CLAP, LV2, VST3 discovery) and the sandbox server.
#                              Linked only into beatloom-plugin-host.

add_library(beatloom_plugins
  PluginInfo.cpp
  PluginRegistry.cpp
  PluginScanner.cpp
  SandboxedPlugin.cpp
  PluginNode.cpp
  PackPlugins.cpp
  Process.cpp
  Vst3Scan.cpp        # reads moduleinfo.json only, no plugin code
)
add_library(beatloom::plugins ALIAS beatloom_plugins)
target_include_directories(beatloom_plugins PUBLIC include)
target_link_libraries(beatloom_plugins PUBLIC beatloom::engine beatloom::packages)
find_package(Threads REQUIRED)
target_link_libraries(beatloom_plugins PUBLIC Threads::Threads)

add_library(beatloom_plugin_hosting
  ClapHost.cpp
  PluginInstance.cpp
  ScanHelper.cpp
  SandboxHost.cpp
)
add_library(beatloom::plugin_hosting ALIAS beatloom_plugin_hosting)
target_link_libraries(beatloom_plugin_hosting PUBLIC beatloom::plugins ${CMAKE_DL_LIBS})
# CLAP headers are vendored (MIT, header-only); see third_party/clap/VENDORED.txt.
target_include_directories(beatloom_plugin_hosting SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/clap/include)

if(BEATLOOM_WITH_LV2)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(LILV IMPORTED_TARGET lilv-0)
  endif()
endif()
if(LILV_FOUND)
  target_sources(beatloom_plugin_hosting PRIVATE Lv2Host.cpp)
  target_link_libraries(beatloom_plugin_hosting PRIVATE PkgConfig::LILV)
  set_property(GLOBAL PROPERTY BEATLOOM_HAVE_LV2 ON)
  message(STATUS "Beatloom: LV2 hosting enabled (lilv ${LILV_VERSION})")
else()
  target_sources(beatloom_plugin_hosting PRIVATE Lv2Stub.cpp)
  message(STATUS "Beatloom: lilv not found, LV2 hosting disabled")
endif()
