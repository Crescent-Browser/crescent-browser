# Copyright 2026 Crescent Authors. MIT License.
# The `crescent` command-line tool (issue #280): C++20, standard library and the config core only. Built and tested from the repository root with the other cores
# (the config core's library is added first, in native/core/config). chromium/crescent/BUILD.gn builds the same sources into the app (crescent_cli).
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)
set(CRESCENT_NO_EXCEPTIONS $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>)
set(CRESCENT_CLI_SOURCES cli.cc config_check.cc history.cc mods.cc skills.cc control_client.cc verbs_browser.cc)
list(TRANSFORM CRESCENT_CLI_SOURCES PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
add_library(crescent_cli_core STATIC ${CRESCENT_CLI_SOURCES})
target_link_libraries(crescent_cli_core PUBLIC crescent_config_core crescent_fs_core crescent_control_core)
# The default data folder is named in the Info.plist of the app the tool is in (control_client.cc), which may be binary.
if(APPLE)
  target_link_libraries(crescent_cli_core PUBLIC "-framework CoreFoundation")
endif()
target_compile_features(crescent_cli_core PUBLIC cxx_std_20)
target_compile_options(crescent_cli_core PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})

add_executable(crescent ${CMAKE_CURRENT_SOURCE_DIR}/main.cc)
target_link_libraries(crescent PRIVATE crescent_cli_core)
target_compile_options(crescent PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})

# The tests call Run with a made-up environment and a temporary HOME. The arguments are the shipped defaults folder (whose five themes and skills they use and check)
# the BUILD.gn that has to ship every file of the skills, the real program (a few tests run it with its own environment) and the repository folder (the manual's exit-code table is compared with the program's).
add_executable(crescent_cli_test ${CMAKE_CURRENT_SOURCE_DIR}/test/cli_test.cc)
# The fake browser of the status tests runs on a thread.
find_package(Threads REQUIRED)
target_link_libraries(crescent_cli_test PRIVATE crescent_cli_core Threads::Threads)
target_sources(crescent_cli_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)  # with the fault hook; the `crescent` tool has none
target_compile_options(crescent_cli_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_cli COMMAND crescent_cli_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults ${PROJECT_SOURCE_DIR}/chromium/crescent/BUILD.gn $<TARGET_FILE:crescent> ${PROJECT_SOURCE_DIR})
