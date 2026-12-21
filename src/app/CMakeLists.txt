# Command-line tool: renders a test tone, or plays it through JACK/PipeWire.
add_executable(freestudio-cli cli_main.cpp vinyl_cli.cpp midi_cli.cpp rig_cli.cpp plugins_cli.cpp plugins_live.cpp)
target_link_libraries(freestudio-cli PRIVATE freestudio::core freestudio::engine freestudio::io freestudio::packages freestudio::vinyl freestudio::midi freestudio::rig freestudio::plugins)

# Sandbox and scan helper: the only executable that loads third-party plugin code.
add_executable(freestudio-plugin-host plugin_host_main.cpp)
target_link_libraries(freestudio-plugin-host PRIVATE freestudio::plugin_hosting)

# Qt 6 GUI (skipped when Qt is not installed).
if(FREESTUDIO_WITH_QT)
  find_package(Qt6 QUIET COMPONENTS Widgets)
  if(Qt6_FOUND)
    qt_standard_project_setup()
    # A library, so tests/test_gui.cpp can drive the same window.
    qt_add_library(freestudio_gui STATIC
      gui/AudioDialog.cpp gui/Bars.cpp gui/Browser.cpp gui/ChannelRack.cpp gui/MainWindow.cpp gui/Mixer.cpp gui/Panel.cpp
      gui/Perform.cpp gui/PianoRoll.cpp gui/PluginDialog.cpp gui/StripKnob.cpp gui/Playlist.cpp gui/RigView.cpp gui/Studio.cpp gui/Surface.cpp gui/Theme.cpp
      gui/TimeCanvas.cpp)
    target_include_directories(freestudio_gui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/gui)
    target_link_libraries(freestudio_gui PUBLIC Qt6::Widgets freestudio::studio)
    target_compile_definitions(freestudio_gui PUBLIC QT_NO_KEYWORDS PRIVATE FREESTUDIO_THEME_DIR="${PROJECT_SOURCE_DIR}/assets/themes")
    qt_add_executable(freestudio gui_main.cpp)
    target_link_libraries(freestudio PRIVATE freestudio_gui)
    message(STATUS "FreeStudio: Qt 6 GUI enabled")
  else()
    message(STATUS "FreeStudio: Qt 6 not found, GUI skipped")
  endif()
endif()
