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

# ---- plugin hosting -------------------------------------------------------
beatloom_test(test_plugin_registry)
target_link_libraries(test_plugin_registry PRIVATE beatloom::plugins)

# Test CLAP plugins, built as real .clap files: a well-behaved gain plus broken variants.
function(beatloom_test_clap name)
  add_library(${name} MODULE plugins/test_gain.cpp)
  target_include_directories(${name} SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/clap/include)
  target_compile_definitions(${name} PRIVATE ${ARGN})
  set_target_properties(${name} PROPERTIES PREFIX "" SUFFIX ".clap"
                        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/clap)
endfunction()
beatloom_test_clap(bl_gain)
beatloom_test_clap(bl_crash_in_init BL_CRASH_IN_INIT BL_PLUGIN_ID="org.beatloom.test.crash-init")
beatloom_test_clap(bl_hang_in_init BL_HANG_IN_INIT BL_PLUGIN_ID="org.beatloom.test.hang-init")
beatloom_test_clap(bl_crash_in_process BL_CRASH_AFTER_BLOCKS=4 BL_PLUGIN_ID="org.beatloom.test.crash-process")
beatloom_test_clap(bl_hang_in_process BL_HANG_AFTER_BLOCKS=4 BL_PLUGIN_ID="org.beatloom.test.hang-process")

beatloom_test(test_plugin_sandbox)
target_link_libraries(test_plugin_sandbox PRIVATE beatloom::plugins)
add_dependencies(test_plugin_sandbox beatloom-plugin-host bl_gain bl_crash_in_init bl_hang_in_init
                 bl_crash_in_process bl_hang_in_process)
target_compile_definitions(test_plugin_sandbox PRIVATE
  BL_HOST_EXE="$<TARGET_FILE:beatloom-plugin-host>"
  BL_CLAP_DIR="${CMAKE_CURRENT_BINARY_DIR}/clap")
get_property(have_lv2 GLOBAL PROPERTY BEATLOOM_HAVE_LV2)
if(have_lv2)
  target_compile_definitions(test_plugin_sandbox PRIVATE BL_HAVE_LV2=1)
endif()
set_tests_properties(test_plugin_sandbox PROPERTIES TIMEOUT 60)
