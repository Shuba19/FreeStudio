# Project model: no Qt, no audio, fully unit-testable.
add_library(freestudio_core Project.cpp)
add_library(freestudio::core ALIAS freestudio_core)
target_include_directories(freestudio_core PUBLIC include)
