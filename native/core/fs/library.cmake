# Copyright 2026 Crescent Authors. MIT License.
# The file layer's library, included by this directory's CMakeLists.txt and by native/core/config/library.cmake (the safe-mode marker is read through it), so that it
# is defined once wherever it is first needed, including when the sync core is built on its own. POSIX only: the callers leave it out on Windows.
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)
set(CRESCENT_NO_EXCEPTIONS $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>)
if(NOT TARGET crescent_fs_core)
  add_library(crescent_fs_core STATIC ${CMAKE_CURRENT_LIST_DIR}/fs.cc)
  get_filename_component(CRESCENT_FS_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../.. ABSOLUTE)
  target_include_directories(crescent_fs_core PUBLIC ${CRESCENT_FS_ROOT})
  target_compile_features(crescent_fs_core PUBLIC cxx_std_20)
  target_compile_options(crescent_fs_core PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
endif()
