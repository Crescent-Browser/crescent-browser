# Copyright 2026 Crescent Authors. MIT License.
# The command layer's portable half (issue #69): command types, the permission policy, the journal, the layer and per-actor undo. C++20, standard library and
# native/core/sync only; no Chromium. Built and tested from the repository root with the sync core.
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)
set(CRESCENT_COMMAND_SOURCES command.cc policy.cc layer.cc inverse.cc)
list(TRANSFORM CRESCENT_COMMAND_SOURCES PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
add_library(crescent_command_core STATIC ${CRESCENT_COMMAND_SOURCES})
target_link_libraries(crescent_command_core PUBLIC crescent_sync_core)
target_include_directories(crescent_command_core PUBLIC ${PROJECT_SOURCE_DIR})
target_compile_options(crescent_command_core PRIVATE ${CRESCENT_STRICT})

add_executable(crescent_command_test ${CMAKE_CURRENT_SOURCE_DIR}/test/command_test.cc)
target_link_libraries(crescent_command_test PRIVATE crescent_command_core)
target_compile_options(crescent_command_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_command COMMAND crescent_command_test)
