# Guitar rig: stompbox pedals, amp heads and cabinets chained in series on a pedalboard.
# Same real-time rules as the engine: nothing reachable from Pedalboard::process() may lock,
# allocate or do I/O.
add_library(freestudio_rig
  Device.cpp
  Pedals.cpp
  Amps.cpp
  Catalog.cpp
  Pedalboard.cpp
  ChainPreset.cpp
  MiniJson.cpp
  DemoGuitar.cpp
  Presets.cpp
  LiveInput.cpp)
add_library(freestudio::rig ALIAS freestudio_rig)
target_include_directories(freestudio_rig PUBLIC include)
# io is for live input: the device callback and the input picker.
target_link_libraries(freestudio_rig PUBLIC freestudio::engine freestudio::io)

# Default artwork (one SVG plus a control layout per device) ships with the app's default theme.
set(FREESTUDIO_RIG_ART_DIR "${PROJECT_SOURCE_DIR}/assets/themes/default/art/rig" CACHE INTERNAL "")
