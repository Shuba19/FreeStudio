cmake_minimum_required(VERSION 3.24)
project(Beatloom VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(BEATLOOM_BUILD_TESTS "Build unit tests" ON)
option(BEATLOOM_WITH_PIPEWIRE "Build the native PipeWire backend if libpipewire is found" ON)
option(BEATLOOM_WITH_JACK  "Build the JACK audio backend if JACK is found" ON)
option(BEATLOOM_WITH_ALSA  "Build the direct ALSA backend if alsa-lib is found" ON)
option(BEATLOOM_WITH_QT    "Build the Qt 6 GUI if Qt 6 is found" ON)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wpedantic -Wconversion -Wno-sign-conversion)
endif()

add_subdirectory(src/core)
add_subdirectory(src/engine)
add_subdirectory(src/packages)
add_subdirectory(src/io)
add_subdirectory(src/vinyl)
add_subdirectory(src/app)

if(BEATLOOM_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
