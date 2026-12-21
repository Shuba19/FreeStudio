# Project model: no Qt, no audio, fully unit-testable.
add_library(beatloom_core Project.cpp)
add_library(beatloom::core ALIAS beatloom_core)
target_include_directories(beatloom_core PUBLIC include)
