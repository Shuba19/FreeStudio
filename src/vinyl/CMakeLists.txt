# Turntable vinyl control: timecode formats, decoder, signal generator and the scratch deck.
# The decoder and deck run on the audio thread: no locks, allocation or I/O in their process paths.
add_library(beatloom_vinyl TimecodeFormat.cpp TimecodeDecoder.cpp TimecodeGenerator.cpp ScratchDeck.cpp)
add_library(beatloom::vinyl ALIAS beatloom_vinyl)
target_include_directories(beatloom_vinyl PUBLIC include)
target_link_libraries(beatloom_vinyl PUBLIC beatloom::engine)
