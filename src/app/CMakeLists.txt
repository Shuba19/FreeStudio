# Command-line tool: renders a test tone, or plays it through JACK/PipeWire.
add_executable(freestudio-cli cli_main.cpp vinyl_cli.cpp midi_cli.cpp rig_cli.cpp plugins_cli.cpp plugins_live.cpp)
target_link_libraries(freestudio-cli PRIVATE freestudio::core freestudio::engine freestudio::io freestudio::packages freestudio::vinyl freestudio::midi freestudio::rig freestudio::plugins)

# Sandbox and scan helper: the only executable that loads third-party plugin code.
add_executable(freestudio-plugin-host plugin_host_main.cpp)
target_link_libraries(freestudio-plugin-host PRIVATE freestudio::plugin_hosting)

# Qt 6 GUI (optional until milestone 1).
if(FREESTUDIO_WITH_QT)
  find_package(Qt6 QUIET COMPONENTS Widgets)
  if(Qt6_FOUND)
    qt_standard_project_setup()
    qt_add_executable(freestudio gui_main.cpp)
    target_link_libraries(freestudio PRIVATE Qt6::Widgets freestudio::core freestudio::engine freestudio::io)
    message(STATUS "FreeStudio: Qt 6 GUI enabled")
  else()
    message(STATUS "FreeStudio: Qt 6 not found, GUI skipped")
  endif()
endif()
