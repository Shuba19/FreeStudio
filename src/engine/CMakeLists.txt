# Real-time engine: transport, audio graph, built-in devices.
# Rule: nothing reachable from AudioGraph::process() may lock, allocate or do I/O.
add_library(freestudio_engine AudioGraph.cpp WorkerPool.cpp)
add_library(freestudio::engine ALIAS freestudio_engine)
target_include_directories(freestudio_engine PUBLIC include)
target_link_libraries(freestudio_engine PUBLIC freestudio::core)

find_package(Threads REQUIRED)
target_link_libraries(freestudio_engine PUBLIC Threads::Threads)

# Real-time priority for the audio workers from rtkit, for users outside the audio group.
if(FREESTUDIO_WITH_RTKIT)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(DBUS IMPORTED_TARGET dbus-1)
  endif()
  if(DBUS_FOUND)
    target_link_libraries(freestudio_engine PRIVATE PkgConfig::DBUS)
    target_compile_definitions(freestudio_engine PRIVATE FREESTUDIO_HAVE_DBUS=1)
  else()
    message(STATUS "FreeStudio: dbus-1 not found, no rtkit support")
  endif()
endif()
