# Real-time engine: transport, audio graph, built-in devices.
# Rule: nothing reachable from AudioGraph::process() may lock, allocate or do I/O.
add_library(beatloom_engine AudioGraph.cpp)
add_library(beatloom::engine ALIAS beatloom_engine)
target_include_directories(beatloom_engine PUBLIC include)
target_link_libraries(beatloom_engine PUBLIC beatloom::core)
