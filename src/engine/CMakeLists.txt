# Real-time engine: transport, audio graph, built-in devices.
# Rule: nothing reachable from AudioGraph::process() may lock, allocate or do I/O.
add_library(freestudio_engine AudioGraph.cpp)
add_library(freestudio::engine ALIAS freestudio_engine)
target_include_directories(freestudio_engine PUBLIC include)
target_link_libraries(freestudio_engine PUBLIC freestudio::core)
