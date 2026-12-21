# Audio I/O: device backends behind one AudioBackend interface, the device manager
# (driver fallback, hotplug, reconnect), settings, latency probe and file writers.
add_library(beatloom_io
  AudioDevice.cpp
  AudioBackend.cpp
  AudioDeviceManager.cpp
  AudioSettings.cpp
  DummyBackend.cpp
  LatencyProbe.cpp
  WavWriter.cpp
  WavReader.cpp)
add_library(beatloom::io ALIAS beatloom_io)
target_include_directories(beatloom_io PUBLIC include)
target_link_libraries(beatloom_io PUBLIC beatloom::engine)
find_package(Threads REQUIRED)
target_link_libraries(beatloom_io PRIVATE Threads::Threads)

find_package(PkgConfig QUIET)

# Each driver is optional and found with pkg-config. Missing ones just drop out of Auto.
function(beatloom_io_backend option pkg define source)
  if(NOT ${option} OR NOT PkgConfig_FOUND)
    return()
  endif()
  pkg_check_modules(${define} IMPORTED_TARGET ${pkg})
  if(${define}_FOUND)
    target_sources(beatloom_io PRIVATE ${source})
    target_link_libraries(beatloom_io PRIVATE PkgConfig::${define})
    target_compile_definitions(beatloom_io PUBLIC BEATLOOM_HAVE_${define}=1)
    message(STATUS "Beatloom: ${pkg} backend enabled")
  else()
    message(STATUS "Beatloom: ${pkg} not found, backend skipped")
  endif()
endfunction()

beatloom_io_backend(BEATLOOM_WITH_PIPEWIRE libpipewire-0.3 PIPEWIRE PipeWireBackend.cpp)
beatloom_io_backend(BEATLOOM_WITH_JACK jack JACK JackBackend.cpp)
beatloom_io_backend(BEATLOOM_WITH_ALSA alsa ALSA AlsaBackend.cpp)

# PipeWire's C headers use GNU extensions and implicit conversions in inline helpers.
set_source_files_properties(PipeWireBackend.cpp PROPERTIES COMPILE_OPTIONS
  "-Wno-pedantic;-Wno-conversion;-Wno-missing-field-initializers;-Wno-unused-parameter")
