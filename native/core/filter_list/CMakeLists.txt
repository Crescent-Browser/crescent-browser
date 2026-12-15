# Copyright 2026 Crescent Authors. MIT License.
# The filter-list manifest verifier (docs/plans/filter-list-updates.md): C++20, standard library only; Ed25519 is the host's. Built from the repository
# root (its test reads the vectors with the sync core's JSON). Neither the browser nor the iOS package builds these files.
# The test needs OpenSSL 3 as its crypto provider, as the sync core's conformance tests do; without it, and on Windows, only the library is built.
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)

add_library(crescent_filter_list STATIC manifest.cc)
target_include_directories(crescent_filter_list PUBLIC ${PROJECT_SOURCE_DIR})
target_compile_options(crescent_filter_list PRIVATE ${CRESCENT_STRICT})

if(APPLE AND NOT OPENSSL_ROOT_DIR)
  execute_process(COMMAND brew --prefix openssl@3 OUTPUT_VARIABLE CRESCENT_BREW_OPENSSL OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(CRESCENT_BREW_OPENSSL)
    set(OPENSSL_ROOT_DIR ${CRESCENT_BREW_OPENSSL})
  endif()
endif()
find_package(OpenSSL 3.0 QUIET)
if(OpenSSL_FOUND AND NOT WIN32)
  add_executable(crescent_filter_list_test test/manifest_test.cc ed25519_openssl.cc)
  target_link_libraries(crescent_filter_list_test PRIVATE crescent_filter_list crescent_sync_core OpenSSL::Crypto)
  target_compile_options(crescent_filter_list_test PRIVATE ${CRESCENT_STRICT})
  target_compile_definitions(crescent_filter_list_test PRIVATE
    CRESCENT_FILTER_LIST_VECTORS="${PROJECT_SOURCE_DIR}/tests/fixtures/filter-list-manifest-vectors.json"
    CRESCENT_UPDATE_VECTORS="${PROJECT_SOURCE_DIR}/tests/fixtures/update-manifest-vectors.json"
    CRESCENT_UPDATE_KEYS="${PROJECT_SOURCE_DIR}/release/update-signing-keys.json")
  add_test(NAME crescent_filter_list COMMAND crescent_filter_list_test)
else()
  message(STATUS "OpenSSL 3 not found (or Windows): the filter-list manifest vector test is not built")
endif()
