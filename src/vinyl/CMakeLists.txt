# Turntable vinyl control: timecode formats, decoder, signal generator and the scratch deck.
# The decoder and deck run on the audio thread: no locks, allocation or I/O in their process paths.
add_library(freestudio_vinyl TimecodeFormat.cpp TimecodeDecoder.cpp TimecodeGenerator.cpp ScratchDeck.cpp)
add_library(freestudio::vinyl ALIAS freestudio_vinyl)
target_include_directories(freestudio_vinyl PUBLIC include)
target_link_libraries(freestudio_vinyl PUBLIC freestudio::engine)
