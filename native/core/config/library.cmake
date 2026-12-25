# Copyright 2026 Crescent Authors. MIT License.
# The config core's library: included by this directory's CMakeLists.txt and, when the sync core is built on its own, by native/core/sync/CMakeLists.txt.
# C++20, standard library only. Compiled without exceptions on GCC and Clang, like Chromium.
set(CRESCENT_STRICT $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall$<SEMICOLON>-Wextra$<SEMICOLON>-Werror>$<$<CXX_COMPILER_ID:MSVC>:/W3>)
set(CRESCENT_NO_EXCEPTIONS $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>)
set(CRESCENT_CONFIG_SOURCES value.cc numeric.cc parser.cc serialize.cc editor.cc folder.cc layers.cc status.cc write.cc settings_map.cc links_map.cc jsonc.cc commands_map.cc commands_edit.cc hooks.cc reset.cc safe_mode.cc migrations.cc theme_files.cc theme_palette.cc theme_save.cc theme_template.cc theme_css.cc themed.cc themed_status.cc command_registry.cc keybindings_map.cc keybindings_edit.cc keybindings_lines.cc keybindings_page.cc key_sequence.cc key_hold.cc places.cc templates.cc program_rules.cc provider_rows.cc provider_cache.cc menus_map.cc program_queue.cc live_folders_map.cc rules_map.cc case_fold.cc downloads_map.cc boost_files.cc boost_write.cc zap_css.cc unicode_normalize.cc canonical_json.cc code_item.cc layout_map.cc modes_map.cc pages_map.cc pages_schedule.cc pages_net.cc pages_feed.cc pages_calendar.cc history_match.cc toml_lines.cc mod_manifest.cc mod_widgets.cc script_widgets.cc mod_api_gate.cc mod_api_refusals.cc mods_state.cc mods_page.cc code_trust.cc secrets.cc secret_scan.cc secret_uses.cc program_check.cc crash_note.cc base64.cc bundle_read.cc bundle_rules.cc bundle_plan.cc bundle_make.cc command_alone.cc)
# Reading and staging a mod's folder go through the file layer, which is POSIX only.
if(NOT WIN32)
  list(APPEND CRESCENT_CONFIG_SOURCES mod_folder_read.cc mod_stage.cc mods_stamp.cc code_quarantine.cc config_history.cc config_undo.cc bundle_disk.cc history_page.cc)
endif()
list(TRANSFORM CRESCENT_CONFIG_SOURCES PREPEND ${CMAKE_CURRENT_LIST_DIR}/)
add_library(crescent_config_core STATIC ${CRESCENT_CONFIG_SOURCES})
get_filename_component(CRESCENT_CONFIG_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../.. ABSOLUTE)
target_include_directories(crescent_config_core PUBLIC ${CRESCENT_CONFIG_ROOT})
target_compile_features(crescent_config_core PUBLIC cxx_std_20)
target_compile_options(crescent_config_core PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
# The safe-mode marker (safe_mode.cc) is read through the file layer, which is POSIX only; the Windows build has no marker calls.
if(NOT WIN32)
  include(${CMAKE_CURRENT_LIST_DIR}/../fs/library.cmake)
  target_link_libraries(crescent_config_core PUBLIC crescent_fs_core)
endif()
