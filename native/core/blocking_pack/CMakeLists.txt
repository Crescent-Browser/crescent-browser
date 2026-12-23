# Copyright 2026 Crescent Authors. MIT License.
# The blocking pack's signed description (docs/plans/blocking-pack.md) and the changeover between the pack and the blocker in the app: C++20, standard library and the update
# core; Ed25519 is the host's. The test needs OpenSSL 3, as the update core's vector test does (which looks for it first).
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)

add_library(crescent_blocking_pack STATIC manifest.cc)
target_link_libraries(crescent_blocking_pack PUBLIC crescent_update_core)
target_compile_options(crescent_blocking_pack PRIVATE ${CRESCENT_STRICT})

add_executable(crescent_blocking_handover_test ${PROJECT_SOURCE_DIR}/chromium/crescent/blocking_handover_smoke.cc)
target_include_directories(crescent_blocking_handover_test PRIVATE ${PROJECT_SOURCE_DIR}/chromium)
target_compile_features(crescent_blocking_handover_test PRIVATE cxx_std_20)
target_compile_options(crescent_blocking_handover_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_blocking_handover COMMAND crescent_blocking_handover_test)

if(APPLE AND NOT OPENSSL_ROOT_DIR)
  execute_process(COMMAND brew --prefix openssl@3 OUTPUT_VARIABLE CRESCENT_BREW_OPENSSL OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(CRESCENT_BREW_OPENSSL)
    set(OPENSSL_ROOT_DIR ${CRESCENT_BREW_OPENSSL})
  endif()
endif()
find_package(OpenSSL 3.0 QUIET)
if(OpenSSL_FOUND AND NOT WIN32)
  add_executable(crescent_blocking_pack_test test/manifest_test.cc)
  target_link_libraries(crescent_blocking_pack_test PRIVATE crescent_blocking_pack OpenSSL::Crypto)
  target_compile_options(crescent_blocking_pack_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_blocking_pack COMMAND crescent_blocking_pack_test ${PROJECT_SOURCE_DIR}/tests/fixtures/blocking-pack-manifest-vectors.json)
else()
  message(STATUS "OpenSSL 3 not found (or Windows): the blocking pack manifest test is not built")
endif()
