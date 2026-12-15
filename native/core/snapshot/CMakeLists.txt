# Copyright 2026 Crescent Authors. MIT License.
# The snapshot core (README.md): the writer of Crescent Snapshot HTML and its WebP encoder. Built from the repository root (it needs the sync core's JSON).
# The encoder and the C interface need libwebp: found as CMake's WebP package or through pkg-config (Homebrew webp, Debian libwebp-dev); without it they
# and their test are skipped, and the writer is still tested with a fixed encoder.
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)

add_library(crescent_snapshot_core STATIC snapshot.cc)
target_link_libraries(crescent_snapshot_core PUBLIC crescent_sync_core)
target_compile_options(crescent_snapshot_core PRIVATE ${CRESCENT_STRICT})

add_executable(crescent_snapshot_test test/snapshot_test.cc)
target_link_libraries(crescent_snapshot_test PRIVATE crescent_snapshot_core)
target_compile_options(crescent_snapshot_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_snapshot COMMAND crescent_snapshot_test)

set(CRESCENT_WEBP_TARGET "")
find_package(WebP CONFIG QUIET)
if(TARGET WebP::webp)
  set(CRESCENT_WEBP_TARGET WebP::webp)
else()
  find_package(PkgConfig QUIET)
  if(PKG_CONFIG_FOUND)
    pkg_check_modules(CRESCENT_LIBWEBP QUIET IMPORTED_TARGET libwebp)
    if(CRESCENT_LIBWEBP_FOUND)
      set(CRESCENT_WEBP_TARGET PkgConfig::CRESCENT_LIBWEBP)
    endif()
  endif()
endif()
if(CRESCENT_WEBP_TARGET)
  add_library(crescent_snapshot_webp STATIC webp.cc crescent_snapshot.cc)
  target_link_libraries(crescent_snapshot_webp PUBLIC crescent_snapshot_core ${CRESCENT_WEBP_TARGET})
  target_compile_options(crescent_snapshot_webp PRIVATE ${CRESCENT_STRICT})
  add_executable(crescent_snapshot_webp_test test/webp_test.cc test/header_test.c)
  target_link_libraries(crescent_snapshot_webp_test PRIVATE crescent_snapshot_webp)
  target_compile_options(crescent_snapshot_webp_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_snapshot_webp COMMAND crescent_snapshot_webp_test)
else()
  message(STATUS "libwebp not found: the snapshot WebP encoder and its test are skipped")
endif()

# For tools/snapshot-extract-check.mjs: the writer run on the extractor's output, without pictures.
add_executable(crescent_snapshot_cli tools/snapshot_cli.cc)
target_link_libraries(crescent_snapshot_cli PRIVATE crescent_snapshot_core)
target_compile_options(crescent_snapshot_cli PRIVATE ${CRESCENT_STRICT})
