# Command-line tool: renders a test tone, or plays it through JACK/PipeWire.
add_executable(beatloom-cli cli_main.cpp vinyl_cli.cpp midi_cli.cpp rig_cli.cpp plugins_cli.cpp)
target_link_libraries(beatloom-cli PRIVATE beatloom::core beatloom::engine beatloom::io beatloom::packages beatloom::vinyl beatloom::midi beatloom::rig beatloom::plugins)

# Sandbox and scan helper: the only executable that loads third-party plugin code.
add_executable(beatloom-plugin-host plugin_host_main.cpp)
target_link_libraries(beatloom-plugin-host PRIVATE beatloom::plugin_hosting)

# Qt 6 GUI (optional until milestone 1).
if(BEATLOOM_WITH_QT)
  find_package(Qt6 QUIET COMPONENTS Widgets)
  if(Qt6_FOUND)
    qt_standard_project_setup()
    qt_add_executable(beatloom gui_main.cpp)
    target_link_libraries(beatloom PRIVATE Qt6::Widgets beatloom::core beatloom::engine beatloom::io)
    message(STATUS "Beatloom: Qt 6 GUI enabled")
  else()
    message(STATUS "Beatloom: Qt 6 not found, GUI skipped")
  endif()
endif()
