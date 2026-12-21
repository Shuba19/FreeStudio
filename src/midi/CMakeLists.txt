# MIDI controllers: message parsing, controller profiles, MIDI learn, pad mode,
# a test drum node, and device access (ALSA sequencer, which PipeWire also serves).
add_library(freestudio_midi
  MidiMessage.cpp
  Json.cpp
  ControllerProfile.cpp
  MidiLearn.cpp
  PadMode.cpp
  PadEngineNode.cpp)
add_library(freestudio::midi ALIAS freestudio_midi)
target_include_directories(freestudio_midi PUBLIC include)
target_link_libraries(freestudio_midi PUBLIC freestudio::core freestudio::engine)
# Bundled controller profiles are found from the source tree in development builds.
target_compile_definitions(freestudio_midi PRIVATE
  FREESTUDIO_BUNDLED_CONTROLLER_DIR="${PROJECT_SOURCE_DIR}/profiles/controllers")

if(FREESTUDIO_WITH_ALSA)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(ALSA IMPORTED_TARGET alsa)
  endif()
  if(ALSA_FOUND)
    find_package(Threads REQUIRED)
    target_sources(freestudio_midi PRIVATE AlsaSeqBackend.cpp)
    target_link_libraries(freestudio_midi PRIVATE PkgConfig::ALSA Threads::Threads)
    target_compile_definitions(freestudio_midi PUBLIC FREESTUDIO_HAVE_ALSA=1)
    message(STATUS "FreeStudio: ALSA MIDI backend enabled")
  else()
    message(STATUS "FreeStudio: ALSA not found, MIDI devices unavailable (logic and tests still build)")
  endif()
endif()
