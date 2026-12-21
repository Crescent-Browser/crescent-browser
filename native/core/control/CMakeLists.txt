# Copyright 2026 Crescent Authors. MIT License.
# The control channel's portable half (docs/plans/v0.2/cli-and-agents.md, part A): the wire format, the verb table, capabilities, command classes, the script
# log's line and where the running browser is found. C++20, standard library, POSIX (run_dir.cc) and the other cores only; no Chromium. Left out of the Windows
# build with the command-line tool. chromium/crescent/BUILD.gn builds the same sources (control_core). Compiled with exceptions on: the sync core's JSON parser
# throws, and every throw is caught here.
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)
set(CRESCENT_CONTROL_SOURCES actions.cc protocol.cc verbs.cc capabilities.cc command_classes.cc grants.cc grants_file.cc grants_item.cc script_log.cc listing.cc page_rules.cc page_session.cc page_verbs.cc run_dir.cc server.cc server_files.cc)
list(TRANSFORM CRESCENT_CONTROL_SOURCES PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
add_library(crescent_control_core STATIC ${CRESCENT_CONTROL_SOURCES})
target_link_libraries(crescent_control_core PUBLIC crescent_sync_core crescent_config_core crescent_fs_core)
target_include_directories(crescent_control_core PUBLIC ${PROJECT_SOURCE_DIR})
target_compile_features(crescent_control_core PUBLIC cxx_std_20)
target_compile_options(crescent_control_core PRIVATE ${CRESCENT_STRICT})

# The command core is linked for the test alone: every op a verb stands for has to be one the command layer's policy knows. The arguments are the lists of
# released command ids and verb names.
add_executable(crescent_control_test ${CMAKE_CURRENT_SOURCE_DIR}/test/control_test.cc)
target_link_libraries(crescent_control_test PRIVATE crescent_control_core crescent_command_core)
target_sources(crescent_control_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)  # with the fault hook
target_compile_options(crescent_control_test PRIVATE ${CRESCENT_STRICT})
# The sealed grants file needs real crypto: the sync core's test provider, where OpenSSL 3 is found.
if(TARGET crescent_sync_test_crypto)
  target_link_libraries(crescent_control_test PRIVATE crescent_sync_test_crypto)
  target_compile_definitions(crescent_control_test PRIVATE CRESCENT_CONTROL_TEST_CRYPTO=1)
endif()
add_test(NAME crescent_control COMMAND crescent_control_test ${PROJECT_SOURCE_DIR}/native/core/config/command_ids.lock ${CMAKE_CURRENT_SOURCE_DIR}/verbs.lock)
