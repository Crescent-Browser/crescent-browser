# Copyright 2026 Crescent Authors. MIT License.
# The updater core (docs/plans/in-app-updater.md): the manifest verifier, the release pointer, the offer rules and the updater's state machine.
# C++20, standard library only; Ed25519 is the host's. Built from the repository root. The logic test needs nothing else; the conformance test
# needs OpenSSL 3 as its Ed25519 and SHA-256 provider, as the sync core's conformance tests do, and is skipped without it and on Windows.
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)

add_library(crescent_update_core STATIC
  json_value.cc
  manifest.cc
  offer.cc
  pointer.cc
  sha256.cc
  updater.cc
  version.cc)
target_include_directories(crescent_update_core PUBLIC ${PROJECT_SOURCE_DIR})
target_compile_features(crescent_update_core PUBLIC cxx_std_20)
target_compile_options(crescent_update_core PRIVATE ${CRESCENT_STRICT})

add_executable(crescent_update_logic_test test/logic_test.cc)
target_link_libraries(crescent_update_logic_test PRIVATE crescent_update_core)
target_compile_options(crescent_update_logic_test PRIVATE ${CRESCENT_STRICT})
target_compile_definitions(crescent_update_logic_test PRIVATE
  CRESCENT_UPDATE_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test")
add_test(NAME crescent_update_logic COMMAND crescent_update_logic_test)

# The browser's updater policy (chromium/crescent/updater/updater_policy.h): header-only, standard library plus this core.
add_executable(crescent_updater_policy_test ${PROJECT_SOURCE_DIR}/chromium/crescent/updater/updater_smoke.cc)
target_link_libraries(crescent_updater_policy_test PRIVATE crescent_update_core)
target_include_directories(crescent_updater_policy_test PRIVATE ${PROJECT_SOURCE_DIR}/chromium)
target_compile_options(crescent_updater_policy_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_updater_policy COMMAND crescent_updater_policy_test)

if(APPLE AND NOT OPENSSL_ROOT_DIR)
  execute_process(COMMAND brew --prefix openssl@3 OUTPUT_VARIABLE CRESCENT_BREW_OPENSSL OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(CRESCENT_BREW_OPENSSL)
    set(OPENSSL_ROOT_DIR ${CRESCENT_BREW_OPENSSL})
  endif()
endif()
find_package(OpenSSL 3.0 QUIET)
if(OpenSSL_FOUND AND NOT WIN32)
  add_executable(crescent_update_vectors_test test/vectors_test.cc)
  target_link_libraries(crescent_update_vectors_test PRIVATE crescent_update_core OpenSSL::Crypto)
  target_compile_options(crescent_update_vectors_test PRIVATE ${CRESCENT_STRICT})
  target_compile_definitions(crescent_update_vectors_test PRIVATE
    CRESCENT_UPDATE_VECTORS="${PROJECT_SOURCE_DIR}/tests/fixtures/update-manifest-vectors.json"
    CRESCENT_UPDATE_KEYS="${PROJECT_SOURCE_DIR}/release/update-signing-keys.json"
    CRESCENT_UPDATE_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test")
  add_test(NAME crescent_update_vectors COMMAND crescent_update_vectors_test)
else()
  message(STATUS "OpenSSL 3 not found (or Windows): the update manifest vector test is not built")
endif()
