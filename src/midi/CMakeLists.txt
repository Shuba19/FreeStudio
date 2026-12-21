# MIDI controllers: message parsing, controller profiles, MIDI learn, pad mode,
# a test drum node, and device access (ALSA sequencer, which PipeWire also serves).
add_library(beatloom_midi
  MidiMessage.cpp
  Json.cpp
  ControllerProfile.cpp
  MidiLearn.cpp
  PadMode.cpp
  PadEngineNode.cpp)
add_library(beatloom::midi ALIAS beatloom_midi)
target_include_directories(beatloom_midi PUBLIC include)
target_link_libraries(beatloom_midi PUBLIC beatloom::core beatloom::engine)
# Bundled controller profiles are found from the source tree in development builds.
target_compile_definitions(beatloom_midi PRIVATE
  BEATLOOM_BUNDLED_CONTROLLER_DIR="${PROJECT_SOURCE_DIR}/profiles/controllers")

if(BEATLOOM_WITH_ALSA)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(ALSA IMPORTED_TARGET alsa)
  endif()
  if(ALSA_FOUND)
    find_package(Threads REQUIRED)
    target_sources(beatloom_midi PRIVATE AlsaSeqBackend.cpp)
    target_link_libraries(beatloom_midi PRIVATE PkgConfig::ALSA Threads::Threads)
    target_compile_definitions(beatloom_midi PUBLIC BEATLOOM_HAVE_ALSA=1)
    message(STATUS "Beatloom: ALSA MIDI backend enabled")
  else()
    message(STATUS "Beatloom: ALSA not found, MIDI devices unavailable (logic and tests still build)")
  endif()
endif()
