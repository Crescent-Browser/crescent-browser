# Copyright 2026 Crescent Authors. MIT License.
# The control channel's portable half (docs/plans/v0.2/cli-and-agents.md, part A): the wire format, the verb table, capabilities, command classes, the script
# log's line and where the running browser is found. C++20, standard library, POSIX (run_dir.cc) and the other cores only; no Chromium. Left out of the Windows
# build with the command-line tool. chromium/crescent/BUILD.gn builds the same sources (control_core). Compiled with exceptions on: the sync core's JSON parser
# throws, and every throw is caught here.
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)
set(CRESCENT_CONTROL_SOURCES actions.cc protocol.cc verbs.cc capabilities.cc command_classes.cc grants.cc grants_file.cc grants_item.cc script_log.cc script_runs.cc listing.cc page_act.cc page_read.cc page_reader.cc page_rules.cc page_session.cc page_verbs.cc record.cc script_opening.cc snapshot_text.cc run_dir.cc server.cc server_files.cc)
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

# The verbs that read a page: a snapshot's text from recorded trees, the functions that run in the page, and the reader against a port that answers from a script.
add_executable(crescent_read_test ${CMAKE_CURRENT_SOURCE_DIR}/test/read_test.cc)
target_link_libraries(crescent_read_test PRIVATE crescent_control_core)
target_compile_options(crescent_read_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_read COMMAND crescent_read_test)

add_executable(crescent_act_test ${CMAKE_CURRENT_SOURCE_DIR}/test/act_test.cc)
target_link_libraries(crescent_act_test PRIVATE crescent_control_core)
target_compile_options(crescent_act_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_act COMMAND crescent_act_test)

# The functions themselves, run against a stub of a page with Node (skipped where there is none): what they refuse, and what they stop at.
find_program(CRESCENT_NODE node)
if(CRESCENT_NODE)
  add_executable(crescent_dump_read_functions ${CMAKE_CURRENT_SOURCE_DIR}/test/dump_functions.cc)
  target_link_libraries(crescent_dump_read_functions PRIVATE crescent_control_core)
  target_compile_options(crescent_dump_read_functions PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_read_functions
           COMMAND ${CMAKE_COMMAND} -DDUMP=$<TARGET_FILE:crescent_dump_read_functions> -DNODE=${CRESCENT_NODE}
                   -DTEST=${CMAKE_CURRENT_SOURCE_DIR}/test/read_functions_test.cjs -DOUT=${CMAKE_CURRENT_BINARY_DIR}/read_functions.json
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/test/run_read_functions.cmake)
  add_test(NAME crescent_act_functions
           COMMAND ${CMAKE_COMMAND} -DDUMP=$<TARGET_FILE:crescent_dump_read_functions> -DNODE=${CRESCENT_NODE}
                   -DTEST=${CMAKE_CURRENT_SOURCE_DIR}/test/act_functions_test.cjs -DOUT=${CMAKE_CURRENT_BINARY_DIR}/act_functions.json
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/test/run_read_functions.cmake)
endif()
