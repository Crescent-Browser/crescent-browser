# Copyright 2026 Crescent Authors. MIT License.
# The file layer (moved from native/core/cli): every question to the file system has three answers (present, absent, error), and a fault hook for tests.
# C++20, standard library and POSIX only. The command-line tool links it, and chromium/crescent/BUILD.gn builds the same source for the browser (fs_core).
include(${CMAKE_CURRENT_SOURCE_DIR}/library.cmake)

# What the browser's sync files added to it (the rest is tested through the command-line tool, `crescent_cli`).
add_executable(crescent_fs_test ${CMAKE_CURRENT_SOURCE_DIR}/test/fs_test.cc)
target_link_libraries(crescent_fs_test PRIVATE crescent_fs_core)
target_sources(crescent_fs_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)  # with the fault hook
target_compile_options(crescent_fs_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_fs COMMAND crescent_fs_test)
# The library as the tool and the browser have it has no fault hook: a hook installed in a program linked from it is never called.
add_executable(crescent_fs_no_faults_test ${CMAKE_CURRENT_SOURCE_DIR}/test/fs_no_faults_test.cc)
target_link_libraries(crescent_fs_no_faults_test PRIVATE crescent_fs_core)
target_compile_options(crescent_fs_no_faults_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_fs_no_faults COMMAND crescent_fs_no_faults_test)
# Writing a file another program may touch at the same moment (publish.h): ctest crescent_fs_publish, with the fault hook to make calls fail on purpose.
add_executable(crescent_fs_publish_test ${CMAKE_CURRENT_SOURCE_DIR}/test/publish_test.cc)
target_link_libraries(crescent_fs_publish_test PRIVATE crescent_fs_core)
target_sources(crescent_fs_publish_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)
target_compile_options(crescent_fs_publish_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_fs_publish COMMAND crescent_fs_publish_test)
