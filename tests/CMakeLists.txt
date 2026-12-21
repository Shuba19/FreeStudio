# Plain assert-style tests so the skeleton builds offline. Swap to Catch2 when tests grow.
function(beatloom_test name)
  add_executable(${name} ${name}.cpp)
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(${name} PRIVATE beatloom::core beatloom::engine beatloom::io beatloom::packages beatloom::vinyl beatloom::midi beatloom::rig)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

beatloom_test(test_project)
beatloom_test(test_engine)
beatloom_test(test_packages)
beatloom_test(test_vinyl)
beatloom_test(test_audio_io)
# White-box access to the io module's private helpers (sample formats, FIFO).
target_include_directories(test_audio_io PRIVATE ${PROJECT_SOURCE_DIR}/src/io)
beatloom_test(test_midi)
target_compile_definitions(test_midi PRIVATE BEATLOOM_TEST_PROFILE_DIR="${PROJECT_SOURCE_DIR}/profiles/controllers")
beatloom_test(test_rig)
target_compile_definitions(test_rig PRIVATE BEATLOOM_RIG_ART_DIR="${BEATLOOM_RIG_ART_DIR}")
