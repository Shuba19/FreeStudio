# Audio I/O: device backends behind one AudioBackend interface, the device manager
# (driver fallback, hotplug, reconnect), settings, latency probe and file writers.
add_library(freestudio_io
  AudioDevice.cpp
  AudioBackend.cpp
  AudioDeviceManager.cpp
  AudioSettings.cpp
  DummyBackend.cpp
  LatencyProbe.cpp
  WavWriter.cpp
  WavReader.cpp)
add_library(freestudio::io ALIAS freestudio_io)
target_include_directories(freestudio_io PUBLIC include)
target_link_libraries(freestudio_io PUBLIC freestudio::engine)
find_package(Threads REQUIRED)
target_link_libraries(freestudio_io PRIVATE Threads::Threads)

find_package(PkgConfig QUIET)

# Each driver is optional and found with pkg-config. Missing ones just drop out of Auto.
function(freestudio_io_backend option pkg define source)
  if(NOT ${option} OR NOT PkgConfig_FOUND)
    return()
  endif()
  pkg_check_modules(${define} IMPORTED_TARGET ${pkg})
  if(${define}_FOUND)
    target_sources(freestudio_io PRIVATE ${source})
    target_link_libraries(freestudio_io PRIVATE PkgConfig::${define})
    target_compile_definitions(freestudio_io PUBLIC FREESTUDIO_HAVE_${define}=1)
    message(STATUS "FreeStudio: ${pkg} backend enabled")
  else()
    message(STATUS "FreeStudio: ${pkg} not found, backend skipped")
  endif()
endfunction()

freestudio_io_backend(FREESTUDIO_WITH_PIPEWIRE libpipewire-0.3 PIPEWIRE PipeWireBackend.cpp)
freestudio_io_backend(FREESTUDIO_WITH_JACK jack JACK JackBackend.cpp)
freestudio_io_backend(FREESTUDIO_WITH_ALSA alsa ALSA AlsaBackend.cpp)

# PipeWire's C headers use GNU extensions and implicit conversions in inline helpers.
set_source_files_properties(PipeWireBackend.cpp PROPERTIES COMPILE_OPTIONS
  "-Wno-pedantic;-Wno-conversion;-Wno-missing-field-initializers;-Wno-unused-parameter")
