# Plain assert-style tests so the skeleton builds offline. Swap to Catch2 when tests grow.
function(freestudio_test name)
  add_executable(${name} ${name}.cpp)
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(${name} PRIVATE freestudio::core freestudio::engine freestudio::io freestudio::packages freestudio::vinyl freestudio::midi freestudio::rig)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

freestudio_test(test_project)
freestudio_test(test_engine)
freestudio_test(test_packages)
freestudio_test(test_vinyl)
freestudio_test(test_audio_io)
# White-box access to the io module's private helpers (sample formats, FIFO).
target_include_directories(test_audio_io PRIVATE ${PROJECT_SOURCE_DIR}/src/io)
freestudio_test(test_midi)
target_compile_definitions(test_midi PRIVATE FREESTUDIO_TEST_PROFILE_DIR="${PROJECT_SOURCE_DIR}/profiles/controllers")
freestudio_test(test_rig)
target_compile_definitions(test_rig PRIVATE FREESTUDIO_RIG_ART_DIR="${FREESTUDIO_RIG_ART_DIR}")
freestudio_test(test_rig_live)

freestudio_test(test_studio)
target_link_libraries(test_studio PRIVATE freestudio::studio)

# ---- plugin hosting -------------------------------------------------------
freestudio_test(test_plugin_registry)
target_link_libraries(test_plugin_registry PRIVATE freestudio::plugins)

# Test CLAP plugins, built as real .clap files: a well-behaved gain plus broken variants.
function(freestudio_test_clap name)
  add_library(${name} MODULE plugins/test_gain.cpp)
  target_include_directories(${name} SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/clap/include)
  target_compile_definitions(${name} PRIVATE ${ARGN})
  set_target_properties(${name} PROPERTIES PREFIX "" SUFFIX ".clap"
                        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/clap)
endfunction()
freestudio_test_clap(bl_gain)
freestudio_test_clap(bl_crash_in_init BL_CRASH_IN_INIT BL_PLUGIN_ID="org.freestudio.test.crash-init")
freestudio_test_clap(bl_hang_in_init BL_HANG_IN_INIT BL_PLUGIN_ID="org.freestudio.test.hang-init")
freestudio_test_clap(bl_crash_in_process BL_CRASH_AFTER_BLOCKS=4 BL_PLUGIN_ID="org.freestudio.test.crash-process")
freestudio_test_clap(bl_hang_in_process BL_HANG_AFTER_BLOCKS=4 BL_PLUGIN_ID="org.freestudio.test.hang-process")
freestudio_test_clap(bl_synth BL_INSTRUMENT BL_PLUGIN_ID="org.freestudio.test.synth")

# Test VST3 plugin, laid out as a real bundle: fs_test_gain.vst3/Contents/<arch>-linux/fs_test_gain.so
set(vst3_root ${PROJECT_SOURCE_DIR}/third_party/vst3/pluginterfaces)
add_library(fs_test_gain MODULE plugins/test_vst3_gain.cpp ${PROJECT_SOURCE_DIR}/src/plugins/Vst3Iids.cpp
            ${vst3_root}/base/funknown.cpp ${vst3_root}/base/coreiids.cpp)
target_include_directories(fs_test_gain SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/vst3)
target_compile_options(fs_test_gain PRIVATE -w)
set_target_properties(fs_test_gain PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden
  LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/vst3/fs_test_gain.vst3/Contents/${CMAKE_SYSTEM_PROCESSOR}-linux)

freestudio_test(test_plugin_sandbox)
target_link_libraries(test_plugin_sandbox PRIVATE freestudio::plugins)
add_dependencies(test_plugin_sandbox freestudio-plugin-host bl_gain bl_crash_in_init bl_hang_in_init
                 bl_crash_in_process bl_hang_in_process bl_synth fs_test_gain)
target_compile_definitions(test_plugin_sandbox PRIVATE
  BL_HOST_EXE="$<TARGET_FILE:freestudio-plugin-host>"
  BL_CLAP_DIR="${CMAKE_CURRENT_BINARY_DIR}/clap"
  BL_VST3_DIR="${CMAKE_CURRENT_BINARY_DIR}/vst3")
get_property(have_lv2 GLOBAL PROPERTY FREESTUDIO_HAVE_LV2)
if(have_lv2)
  target_compile_definitions(test_plugin_sandbox PRIVATE BL_HAVE_LV2=1)
endif()
set_tests_properties(test_plugin_sandbox PROPERTIES TIMEOUT 60)

# ---- the window -----------------------------------------------------------
if(TARGET freestudio_gui)
  freestudio_test(test_gui)
  target_link_libraries(test_gui PRIVATE freestudio_gui)
  add_dependencies(test_gui freestudio-plugin-host fs_test_gain)
  set_tests_properties(test_gui PROPERTIES TIMEOUT 60 ENVIRONMENT
    "FREESTUDIO_PLUGIN_HOST=$<TARGET_FILE:freestudio-plugin-host>;VST3_PATH=${CMAKE_CURRENT_BINARY_DIR}/vst3")
endif()
