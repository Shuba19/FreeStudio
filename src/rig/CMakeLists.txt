# Guitar rig: stompbox pedals, amp heads and cabinets chained in series on a pedalboard.
# Same real-time rules as the engine: nothing reachable from Pedalboard::process() may lock,
# allocate or do I/O.
add_library(beatloom_rig
  Device.cpp
  Pedals.cpp
  Amps.cpp
  Catalog.cpp
  Pedalboard.cpp
  ChainPreset.cpp
  MiniJson.cpp
  DemoGuitar.cpp
  Presets.cpp)
add_library(beatloom::rig ALIAS beatloom_rig)
target_include_directories(beatloom_rig PUBLIC include)
target_link_libraries(beatloom_rig PUBLIC beatloom::engine)

# Default artwork (one SVG plus a control layout per device) ships with the app's default theme.
set(BEATLOOM_RIG_ART_DIR "${PROJECT_SOURCE_DIR}/assets/themes/default/art/rig" CACHE INTERNAL "")
