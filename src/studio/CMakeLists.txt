# Everything behind the main window that is not Qt: the sequencer node that plays a
# core::Project, the sample bank, the project file and offline export.
add_library(freestudio_studio
  SampleBank.cpp
  StudioNode.cpp
  Voices.cpp
  Deck.cpp
  PluginRack.cpp
  ProjectFile.cpp
  Templates.cpp
  Render.cpp)
add_library(freestudio::studio ALIAS freestudio_studio)
target_include_directories(freestudio_studio PUBLIC include)
target_link_libraries(freestudio_studio PUBLIC
  freestudio::core freestudio::engine freestudio::io freestudio::midi
  freestudio::rig freestudio::vinyl freestudio::plugins)
