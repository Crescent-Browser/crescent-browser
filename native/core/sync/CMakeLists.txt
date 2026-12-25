# Copyright 2026 Crescent Authors. MIT License.
# The sync core: C++20, standard library only, no Chromium, no CEF, no network. Builds on its own:
#   cmake -S native/core/sync -B build/sync -G Ninja && cmake --build build/sync && ctest --test-dir build/sync
# or from the repository root (CRESCENT_CORE_ONLY=ON), where it is a subdirectory.
# The conformance tests need OpenSSL 3 as a test crypto provider (Homebrew openssl@3 on macOS, libssl-dev on Linux); without it, and on Windows, they are skipped.
cmake_minimum_required(VERSION 3.21)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(CrescentSyncCore LANGUAGES C CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_C_STANDARD 11)
  enable_testing()
  set(CRESCENT_REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
else()
  set(CRESCENT_REPO_ROOT ${PROJECT_SOURCE_DIR})
endif()

# Strict warnings on GCC and Clang; MSVC gets its own level and no -Werror (the same flags would be spelled differently).
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)

# The library sources are listed in sources.txt, which the Chromium build and the iOS Swift package read too.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/sources.txt CRESCENT_SYNC_SOURCES_RAW)
set(CRESCENT_SYNC_SOURCES "")
foreach(line ${CRESCENT_SYNC_SOURCES_RAW})
  if(NOT line MATCHES "^#" AND NOT line STREQUAL "")
    list(APPEND CRESCENT_SYNC_SOURCES ${line})
  endif()
endforeach()
# desktop_sources.txt: what only a desktop host builds (the Hub's half); the iOS package does not.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/desktop_sources.txt CRESCENT_DESKTOP_SOURCES_RAW)
foreach(line ${CRESCENT_DESKTOP_SOURCES_RAW})
  if(NOT line MATCHES "^#" AND NOT line STREQUAL "")
    list(APPEND CRESCENT_SYNC_SOURCES ${line})
  endif()
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/sources.txt ${CMAKE_CURRENT_SOURCE_DIR}/desktop_sources.txt)
add_library(crescent_sync_core STATIC ${CRESCENT_SYNC_SOURCES})
# theme_sync.cc (desktop only) checks theme folders with the config core. From the repository root its own subdirectory defines it; on its own, this build does.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  include(${CMAKE_CURRENT_SOURCE_DIR}/../config/library.cmake)
endif()
target_link_libraries(crescent_sync_core PRIVATE crescent_config_core)
if(UNIX)
  target_sources(crescent_sync_core PRIVATE desktop_transport.cc entry_files.cc entry_modes.cc entry_host.cc entry_hosts.cc)
  target_link_libraries(crescent_sync_core PUBLIC crescent_fs_core)  # entry_files.h: the file layer, POSIX only
endif()
target_include_directories(crescent_sync_core PUBLIC ${CRESCENT_REPO_ROOT})
target_compile_features(crescent_sync_core PUBLIC cxx_std_20)
target_compile_options(crescent_sync_core PRIVATE ${CRESCENT_STRICT})

add_executable(crescent_sync_header_test header_test.cc header_test.c)
target_link_libraries(crescent_sync_header_test PRIVATE crescent_sync_core)
target_compile_options(crescent_sync_header_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_sync_header COMMAND crescent_sync_header_test)

# The reducer's observer (model.h: ApplyObserver) reports every change of a node: pure, no crypto.
add_executable(crescent_sync_observer_test test/observer_test.cc)
target_link_libraries(crescent_sync_observer_test PRIVATE crescent_sync_core)
target_compile_options(crescent_sync_observer_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_sync_observer COMMAND crescent_sync_observer_test)

# Whose vault this computer's config folder syncs with (config_link.h): pure rules, no crypto.
add_executable(crescent_sync_config_link_test test/config_link_test.cc)
target_link_libraries(crescent_sync_config_link_test PRIVATE crescent_sync_core)
target_compile_options(crescent_sync_config_link_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_sync_config_link COMMAND crescent_sync_config_link_test)

# Computer records (dev_record.h, SPEC 6.14): the shape, the guard's rule and when a computer writes: pure rules, no crypto.
add_executable(crescent_sync_dev_record_test test/dev_record_test.cc)
target_link_libraries(crescent_sync_dev_record_test PRIVATE crescent_sync_core)
target_compile_options(crescent_sync_dev_record_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_sync_dev_record COMMAND crescent_sync_dev_record_test)

# The request budget of the anonymous GET /v2/locate (SPEC 10.7): pure.
add_executable(crescent_sync_locate_budget_test test/locate_budget_test.cc)
target_link_libraries(crescent_sync_locate_budget_test PRIVATE crescent_sync_core)
target_compile_options(crescent_sync_locate_budget_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_sync_locate_budget COMMAND crescent_sync_locate_budget_test)

if(APPLE AND NOT OPENSSL_ROOT_DIR)
  execute_process(COMMAND brew --prefix openssl@3 OUTPUT_VARIABLE CRESCENT_BREW_OPENSSL OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(CRESCENT_BREW_OPENSSL)
    set(OPENSSL_ROOT_DIR ${CRESCENT_BREW_OPENSSL})
  endif()
endif()
find_package(OpenSSL 3.0 QUIET)
if(OpenSSL_FOUND AND NOT WIN32)
  add_library(crescent_sync_test_crypto STATIC providers/openssl_crypto.cc)
  target_link_libraries(crescent_sync_test_crypto PUBLIC crescent_sync_core OpenSSL::Crypto)
  target_compile_options(crescent_sync_test_crypto PRIVATE ${CRESCENT_STRICT})

  add_executable(crescent_sync_vectors test/vectors_test.cc test/vectors_more.cc)
  target_link_libraries(crescent_sync_vectors PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_vectors PRIVATE ${CRESCENT_STRICT})
  target_compile_definitions(crescent_sync_vectors PRIVATE CRESCENT_VECTORS_DIR="${CRESCENT_REPO_ROOT}/packages/protocol/vectors")
  add_test(NAME crescent_sync_vectors COMMAND crescent_sync_vectors)

  add_executable(crescent_sync_core_test test/core_test.cc)
  target_link_libraries(crescent_sync_core_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_core_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_core COMMAND crescent_sync_core_test)

  add_executable(crescent_sync_desktop_test test/desktop_test.cc)
  target_link_libraries(crescent_sync_desktop_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_desktop_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_desktop COMMAND crescent_sync_desktop_test)
  add_executable(crescent_sync_publisher_test test/publisher_test.cc)
  target_link_libraries(crescent_sync_publisher_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_publisher_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_publisher COMMAND crescent_sync_publisher_test)

  add_executable(crescent_sync_apply_test test/apply_test.cc)
  target_link_libraries(crescent_sync_apply_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_apply_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_apply COMMAND crescent_sync_apply_test)

  add_executable(crescent_sync_link_test test/link_test.cc)
  target_link_libraries(crescent_sync_link_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_link_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_link COMMAND crescent_sync_link_test)

  # Theme records and the theme sync plan (SPEC 6.11, theme_sync.h), and the joined computer's guard for them.
  add_executable(crescent_sync_theme_test test/theme_sync_test.cc)
  target_link_libraries(crescent_sync_theme_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_theme_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_theme COMMAND crescent_sync_theme_test)

  # The shared record-and-plan code (record_sync.h, record_host.h; docs/plans/v0.2/sync-phase-1.md section 6): the plan's table over a made-up kind, the root marker's rules,
  # and the golden file for WriteThemeMemory.
  add_executable(crescent_sync_record_test test/record_sync_test.cc)
  target_link_libraries(crescent_sync_record_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_record_test PRIVATE ${CRESCENT_STRICT})
  target_compile_definitions(crescent_sync_record_test PRIVATE CRESCENT_SYNC_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test")
  add_test(NAME crescent_sync_record COMMAND crescent_sync_record_test)

  # Entry sync, the pure half (entry_sync.h; docs/plans/v0.2/entry-sync.md): rows, the plan, the notes, and a simulation of two and three computers.
  add_executable(crescent_sync_entry_test test/entry_sync_test.cc)
  target_link_libraries(crescent_sync_entry_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_entry_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_entry COMMAND crescent_sync_entry_test)
  # Entry sync in the replica (entry_rows.h): `entryRecords` and `entryCommand` over a real Hub, joined computers and an older one, with every request and every write failed.
  add_executable(crescent_sync_entry_rows_test test/entry_rows_test.cc)
  target_link_libraries(crescent_sync_entry_rows_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_entry_rows_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_entry_rows COMMAND crescent_sync_entry_rows_test)
  # The same for files (entry_files.h, entry_adapter.h): real files in a temporary folder, with the file layer's fault hook to fail and to stop at every call.
  add_executable(crescent_sync_entry_files_test test/entry_files_test.cc)
  target_link_libraries(crescent_sync_entry_files_test PRIVATE crescent_sync_test_crypto)
  target_sources(crescent_sync_entry_files_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)
  target_compile_options(crescent_sync_entry_files_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_entry_files COMMAND crescent_sync_entry_files_test)
  # Rules and menus (entry_tables.h): what holds an entry back, random files against a second reader, and the trial of a plan.
  add_executable(crescent_sync_entry_tables_test test/entry_tables_test.cc)
  target_link_libraries(crescent_sync_entry_tables_test PRIVATE crescent_sync_test_crypto crescent_config_core)
  target_compile_options(crescent_sync_entry_tables_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_entry_tables COMMAND crescent_sync_entry_tables_test)
  # Modes (entry_modes.h): one file for each, that comes, changes and goes, with the fault hook as above.
  add_executable(crescent_sync_entry_modes_test test/entry_modes_test.cc)
  target_link_libraries(crescent_sync_entry_modes_test PRIVATE crescent_sync_test_crypto crescent_config_core)
  target_sources(crescent_sync_entry_modes_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)
  target_compile_options(crescent_sync_entry_modes_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_entry_modes COMMAND crescent_sync_entry_modes_test)
  # Its passes (entry_host.h): computers with real files and a real Hub, driven one task at a time.
  add_executable(crescent_sync_entry_host_test test/entry_host_test.cc)
  target_link_libraries(crescent_sync_entry_host_test PRIVATE crescent_sync_test_crypto)
  target_sources(crescent_sync_entry_host_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)
  target_compile_options(crescent_sync_entry_host_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_entry_host COMMAND crescent_sync_entry_host_test)
  # The passes of all its files together (entry_hosts.h), with other commands on each computer.
  add_executable(crescent_sync_entry_hosts_test test/entry_hosts_test.cc)
  target_link_libraries(crescent_sync_entry_hosts_test PRIVATE crescent_sync_test_crypto crescent_config_core)
  target_sources(crescent_sync_entry_hosts_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)
  target_compile_options(crescent_sync_entry_hosts_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_entry_hosts COMMAND crescent_sync_entry_hosts_test)

  # Site icon records and the icon sync plan (SPEC 6.12, icon_sync.h).
  add_executable(crescent_sync_icon_test test/icon_sync_test.cc)
  target_link_libraries(crescent_sync_icon_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_icon_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_icon COMMAND crescent_sync_icon_test)
  # Look records and the look sync plan (SPEC 6.13, look_sync.h).
  add_executable(crescent_sync_look_test test/look_sync_test.cc)
  target_link_libraries(crescent_sync_look_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_look_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_look COMMAND crescent_sync_look_test)

  # The reporter of the hosted vault's sweep (SPEC 8.8, sweep_report.h): hosted replicas and a phone against a played Crescent Cloud, every duty and random runs.
  add_executable(crescent_sync_sweep_test test/sweep_report_test.cc)
  target_link_libraries(crescent_sync_sweep_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_sweep_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_sweep COMMAND crescent_sync_sweep_test)

  add_executable(crescent_sync_capi_test test/capi_test.cc)
  target_link_libraries(crescent_sync_capi_test PRIVATE crescent_sync_test_crypto)
  target_compile_options(crescent_sync_capi_test PRIVATE ${CRESCENT_STRICT})
  add_test(NAME crescent_sync_capi COMMAND crescent_sync_capi_test)

  if(NOT WIN32)
    add_library(crescent_sync_tools STATIC tools/http.cc tools/file_blob_store.cc)
    target_link_libraries(crescent_sync_tools PUBLIC crescent_sync_core)
    target_compile_options(crescent_sync_tools PRIVATE ${CRESCENT_STRICT})
    find_package(Threads REQUIRED)
    add_executable(crescent_sync_e2e test/e2e_test.cc)
    target_link_libraries(crescent_sync_e2e PRIVATE crescent_sync_tools crescent_sync_test_crypto Threads::Threads)
    target_compile_options(crescent_sync_e2e PRIVATE ${CRESCENT_STRICT})
    add_test(NAME crescent_sync_e2e COMMAND crescent_sync_e2e)

    add_executable(crescent_desktop_replica_test test/desktop_replica_test.cc)
    target_link_libraries(crescent_desktop_replica_test PRIVATE crescent_sync_tools crescent_sync_test_crypto Threads::Threads)
    target_compile_options(crescent_desktop_replica_test PRIVATE ${CRESCENT_STRICT})
    add_test(NAME crescent_desktop_replica COMMAND crescent_desktop_replica_test)
    add_test(NAME crescent_hosted_desktop COMMAND crescent_desktop_replica_test --hosted-only)

    # Two desktops and a phone around one Hub (docs/design/mac-to-mac-sync.md): random edits, faults, and the three settle on one tree.
    add_executable(crescent_sync_two_desktop_test test/two_desktop_test.cc)
    target_link_libraries(crescent_sync_two_desktop_test PRIVATE crescent_sync_test_crypto)
    target_compile_options(crescent_sync_two_desktop_test PRIVATE ${CRESCENT_STRICT})
    add_test(NAME crescent_sync_two_desktop COMMAND crescent_sync_two_desktop_test)

    # Moving the Hub from one computer to another (docs/design/hub-switch.md): the real calls, the Hub as oracle.
    add_executable(crescent_sync_hub_move_test test/hub_move_test.cc)
    target_link_libraries(crescent_sync_hub_move_test PRIVATE crescent_sync_test_crypto)
    target_compile_options(crescent_sync_hub_move_test PRIVATE ${CRESCENT_STRICT})
    add_test(NAME crescent_sync_hub_move COMMAND crescent_sync_hub_move_test)

    # Moving the whole Hub to Crescent Cloud and back: the authority state, its rules against a move between computers, and the staging of both.
    add_executable(crescent_sync_hosting_test test/hosting_test.cc)
    target_link_libraries(crescent_sync_hosting_test PRIVATE crescent_sync_test_crypto)
    target_compile_options(crescent_sync_hosting_test PRIVATE ${CRESCENT_STRICT})
    add_test(NAME crescent_sync_hosting COMMAND crescent_sync_hosting_test)

    # The driver of that move (hosting_move.h) against a played sync service and accounts service: every call failed every way, a crash around every durable write.
    add_executable(crescent_sync_hosting_move_test test/hosting_move_test.cc)
    target_link_libraries(crescent_sync_hosting_move_test PRIVATE crescent_sync_test_crypto)
    target_compile_options(crescent_sync_hosting_move_test PRIVATE ${CRESCENT_STRICT})
    add_test(NAME crescent_sync_hosting_move COMMAND crescent_sync_hosting_move_test)
    # The same played services answer the browser's own calls for following such a move (chromium/crescent/hosted_follow_core.cc), built with stand-ins for what it takes of Chromium.
    target_sources(crescent_sync_hosting_move_test PRIVATE ${CRESCENT_REPO_ROOT}/chromium/crescent/hosted_follow_core.cc)
    target_include_directories(crescent_sync_hosting_move_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/follow ${CRESCENT_REPO_ROOT}/chromium)
    target_compile_definitions(crescent_sync_hosting_move_test PRIVATE CRESCENT_TEST_BROWSER_FOLLOW)

    # A phone for testing the desktop without one (see tools/fake_phone.cc): pairs with a code, syncs, can pin a page and check what arrived.
    add_executable(crescent_fake_phone tools/fake_phone.cc)
    target_link_libraries(crescent_fake_phone PRIVATE crescent_sync_tools crescent_sync_test_crypto Threads::Threads)
    target_compile_options(crescent_fake_phone PRIVATE ${CRESCENT_STRICT})

    # A headless desktop Hub for joint tests with a phone (see tools/dev_hub.cc); its self test is a fake phone pairing and syncing with it.
    add_executable(crescent_dev_hub tools/dev_hub.cc)
    target_link_libraries(crescent_dev_hub PRIVATE crescent_sync_tools crescent_sync_test_crypto Threads::Threads)
    target_compile_options(crescent_dev_hub PRIVATE ${CRESCENT_STRICT})
    add_test(NAME crescent_dev_hub_self_test COMMAND crescent_dev_hub --self-test)

    # Hosted desktop replicas over stdin and stdout, driven against the real sync Worker (tools/hosted_replica.cc; packages/cloud/worker/native-interop.test.mjs).
    add_executable(crescent_hosted_replica tools/hosted_replica.cc)
    target_link_libraries(crescent_hosted_replica PRIVATE crescent_sync_tools crescent_sync_test_crypto Threads::Threads)
    target_compile_options(crescent_hosted_replica PRIVATE ${CRESCENT_STRICT})
  endif()
else()
  message(STATUS "OpenSSL 3 not found (or Windows): the conformance vector tests are not built")
endif()
