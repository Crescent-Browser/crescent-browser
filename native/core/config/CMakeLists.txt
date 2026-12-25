# Copyright 2026 Crescent Authors. MIT License.
# The config core (issues #279, #281, #282): a portable TOML 1.0.0 parser, serializer, overlay merge and comment-preserving editor. C++20, standard library
# only; no Chromium, no file I/O. Built and tested from the repository root with the other cores. Compiled without exceptions on GCC and Clang, like Chromium.
# The library itself is in library.cmake, which the sync core's own build includes too (theme sync reads themes with it). It sets the compile options used below.
include(${CMAKE_CURRENT_SOURCE_DIR}/library.cmake)

add_executable(crescent_config_test ${CMAKE_CURRENT_SOURCE_DIR}/test/config_test.cc)
target_link_libraries(crescent_config_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config COMMAND crescent_config_test)

# The edits of one whole [table] (v0.2 entry sync): bytes, refusals, the readers of rules, menus, layout and modes, a seeded random test, broken and large files.
add_executable(crescent_config_table_edit_test ${CMAKE_CURRENT_SOURCE_DIR}/test/table_edit_test.cc)
target_link_libraries(crescent_config_table_edit_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_table_edit_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_table_edit COMMAND crescent_config_table_edit_test)

# The loader's portable half (folder rules, layering, status document, write preparation).
add_executable(crescent_config_loader_test ${CMAKE_CURRENT_SOURCE_DIR}/test/loader_test.cc)
target_link_libraries(crescent_config_loader_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_loader_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_loader COMMAND crescent_config_loader_test)

# The settings map (issue #279, PR 3): which settings.toml key is which browser preference, in words. The last argument is the shipped default file, which the test parses.
add_executable(crescent_config_settings_test ${CMAKE_CURRENT_SOURCE_DIR}/test/settings_map_test.cc)
target_link_libraries(crescent_config_settings_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_settings_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_settings COMMAND crescent_config_settings_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/settings.toml)

# links.toml (issue #279, PR 5a): entries, the cap, name matching and how a file's rules apply to one Profile. The last argument is the shipped default file, which the test parses.
# The case folding table against the Unicode data it is made from.
add_executable(crescent_config_case_fold_test ${CMAKE_CURRENT_SOURCE_DIR}/test/case_fold_test.cc)
target_link_libraries(crescent_config_case_fold_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_case_fold_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_case_fold COMMAND crescent_config_case_fold_test ${CMAKE_CURRENT_SOURCE_DIR}/unicode/CaseFolding.txt)

add_executable(crescent_config_links_test ${CMAKE_CURRENT_SOURCE_DIR}/test/links_map_test.cc)
target_link_libraries(crescent_config_links_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_links_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_links COMMAND crescent_config_links_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/links.toml)

# rules.toml (v0.2 step 5, PR 5.1): conditions, actions, order, local/rules.toml, the limits, every warning, pin_to and links.toml as rules. The last argument is the shipped default file, which the test parses.
add_executable(crescent_config_rules_test ${CMAKE_CURRENT_SOURCE_DIR}/test/rules_map_test.cc)
target_link_libraries(crescent_config_rules_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_rules_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_rules COMMAND crescent_config_rules_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/rules.toml)

# The id of a config entry (v0.2 step 2, PR 7): the one rule every map that has entry ids uses.
add_executable(crescent_config_entry_id_test ${CMAKE_CURRENT_SOURCE_DIR}/test/entry_id_test.cc)
target_link_libraries(crescent_config_entry_id_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_entry_id_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_entry_id COMMAND crescent_config_entry_id_test)

# JSON with comments (issue #279, PR 5b): the parser for commands.jsonc.
add_executable(crescent_config_jsonc_test ${CMAKE_CURRENT_SOURCE_DIR}/test/jsonc_test.cc)
target_link_libraries(crescent_config_jsonc_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_jsonc_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_jsonc COMMAND crescent_config_jsonc_test)

# commands.jsonc (issue #279, PR 5b): the overlay rule, entries, limits and URL templates. The last argument is the shipped default file, which the test parses.
add_executable(crescent_config_commands_test ${CMAKE_CURRENT_SOURCE_DIR}/test/commands_map_test.cc)
target_link_libraries(crescent_config_commands_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_commands_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_commands COMMAND crescent_config_commands_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/commands.jsonc)

# The edits of one entry of commands.jsonc (v0.2 entry sync): bytes, commas and comments, refusals, the file's reader, seeded random tests, broken and large files.
add_executable(crescent_config_commands_edit_test ${CMAKE_CURRENT_SOURCE_DIR}/test/commands_edit_test.cc)
target_link_libraries(crescent_config_commands_edit_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_commands_edit_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_commands_edit COMMAND crescent_config_commands_edit_test)

# Hooks (issue #279, PR 6): events and arguments, which files run and why one does not, the order, debounce and queue rules, status text.
add_executable(crescent_config_hooks_test ${CMAKE_CURRENT_SOURCE_DIR}/test/hooks_test.cc)
target_link_libraries(crescent_config_hooks_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_hooks_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_hooks COMMAND crescent_config_hooks_test)

# Copy example, Reset and migrations (issue #279, PR 7): the file table, backup names, the diff, reading and planning migrations. The arguments are the shipped
# migrations folder and the BUILD.gn that has to list what is in it.
add_executable(crescent_config_migrations_test ${CMAKE_CURRENT_SOURCE_DIR}/test/migrations_test.cc)
target_link_libraries(crescent_config_migrations_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_migrations_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_migrations COMMAND crescent_config_migrations_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/migrations ${PROJECT_SOURCE_DIR}/chromium/crescent/BUILD.gn)

# Theme folders (issue #281): crescent.toml and colors.toml. The arguments are the shipped themes folder, every file of which has to read without a warning,
# themes.h, whose ThemeTokens fields the token names have to match, the BUILD.gn that has to ship the folder, and the manual page that lists the tokens.
add_executable(crescent_config_themes_test ${CMAKE_CURRENT_SOURCE_DIR}/test/theme_files_test.cc)
target_link_libraries(crescent_config_themes_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_themes_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_themes COMMAND crescent_config_themes_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/themes ${PROJECT_SOURCE_DIR}/chromium/crescent/themes.h ${PROJECT_SOURCE_DIR}/chromium/crescent/BUILD.gn ${PROJECT_SOURCE_DIR}/docs/manual/themes.md)

# Theme templates (v0.2 step 6): placeholders, filters and mixes, the colours a look gives them, the hue table, which files are read, and hostile input. The
# arguments are README.md, whose hue table is the source of kTemplateHues, and themes.h, whose colour mix a template's is held against.
add_executable(crescent_config_theme_template_test ${CMAKE_CURRENT_SOURCE_DIR}/test/theme_template_test.cc)
target_link_libraries(crescent_config_theme_template_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_theme_template_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_theme_template COMMAND crescent_config_theme_template_test ${CMAKE_CURRENT_SOURCE_DIR}/README.md ${PROJECT_SOURCE_DIR}/chromium/crescent/themes.h)
# A scan that goes over a template more than once per brace would take minutes on its largest cases.
set_tests_properties(crescent_config_theme_template PROPERTIES TIMEOUT 60)

# Theme variables (v0.2 step 6): the fixed names and the lock that keeps them, every variable's text, the middle stop, see-through colours, the block, light and
# dark, hostile text, and the manual page that lists every name. The arguments are the names lock and the manual's theme page.
add_executable(crescent_config_theme_css_test ${CMAKE_CURRENT_SOURCE_DIR}/test/theme_css_test.cc)
target_link_libraries(crescent_config_theme_css_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_theme_css_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_theme_css COMMAND crescent_config_theme_css_test ${CMAKE_CURRENT_SOURCE_DIR}/theme_css_names.lock ${PROJECT_SOURCE_DIR}/docs/manual/themes.md)

# The command registry (issue #282): ids, groups and chords follow the rules. The arguments are the shipped keybindings.reference.toml, which has to be the one it
# writes (tools/keybindings_reference.py), the list of released ids, and the two browser sources whose commands all need an id.
add_executable(crescent_config_command_registry_test ${CMAKE_CURRENT_SOURCE_DIR}/test/command_registry_test.cc)
target_link_libraries(crescent_config_command_registry_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_command_registry_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_command_registry COMMAND crescent_config_command_registry_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/keybindings.reference.toml ${CMAKE_CURRENT_SOURCE_DIR}/command_ids.lock ${PROJECT_SOURCE_DIR}/chromium/crescent/sidebar_commands.h ${PROJECT_SOURCE_DIR}/chromium/crescent/command_bar.cc)

# keybindings.toml (issue #282): chords, the keys each system keeps, presets, group switches, layers and one warning for each bad line. The argument is a file
# of known conflicts, every one of which has to be caught on its line; then the files whose example people copy, which may not take a shipped key.
add_executable(crescent_config_keybindings_test ${CMAKE_CURRENT_SOURCE_DIR}/test/keybindings_map_test.cc)
target_link_libraries(crescent_config_keybindings_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_keybindings_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_keybindings COMMAND crescent_config_keybindings_test ${CMAKE_CURRENT_SOURCE_DIR}/test/keybindings_conflicts.toml ${PROJECT_SOURCE_DIR}/docs/manual/keybindings.md ${PROJECT_SOURCE_DIR}/docs/manual/config-folder.md ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/keybindings.reference.toml)

# Settings > Shortcuts' edits of keybindings.toml (issue #282, PR 4): record, priority, Reset, the clash check and the move of the choices Settings saved before.
add_executable(crescent_config_keybindings_edit_test ${CMAKE_CURRENT_SOURCE_DIR}/test/keybindings_edit_test.cc)
target_link_libraries(crescent_config_keybindings_edit_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_keybindings_edit_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_keybindings_edit COMMAND crescent_config_keybindings_edit_test)

# Settings > Shortcuts > Keybindings file (v0.2 step 5, PR 5.11): the note of each line, held against what the reader binds, and the page made of them.
add_executable(crescent_config_keybindings_lines_test ${CMAKE_CURRENT_SOURCE_DIR}/test/keybindings_lines_test.cc)
target_link_libraries(crescent_config_keybindings_lines_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_keybindings_lines_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_keybindings_lines COMMAND crescent_config_keybindings_lines_test)

# Sequences in use (v0.2 step 5, PR 5.10): the state machine, with the time given to it.
add_executable(crescent_config_key_sequence_test ${CMAKE_CURRENT_SOURCE_DIR}/test/key_sequence_test.cc)
target_link_libraries(crescent_config_key_sequence_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_key_sequence_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_key_sequence COMMAND crescent_config_key_sequence_test)

# One modifier held alone (v0.2 step 5, PR 5.14): when a hold: line runs, as stories and random orders of events.
add_executable(crescent_config_key_hold_test ${CMAKE_CURRENT_SOURCE_DIR}/test/key_hold_test.cc)
target_link_libraries(crescent_config_key_hold_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_key_hold_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_key_hold COMMAND crescent_config_key_hold_test)

# Named places (v0.2 step 3, PR 3.1): local/paths.toml and {path:}.
add_executable(crescent_config_places_test ${CMAKE_CURRENT_SOURCE_DIR}/test/places_test.cc)
target_link_libraries(crescent_config_places_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_places_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_places COMMAND crescent_config_places_test)

# Templates shared by the later files (v0.2 step 3, PR 3.1). {secret:NAME} is refused in all of them.
add_executable(crescent_config_templates_test ${CMAKE_CURRENT_SOURCE_DIR}/test/templates_test.cc)
target_link_libraries(crescent_config_templates_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_templates_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_templates COMMAND crescent_config_templates_test)

# Secrets (v0.2 step 5): names, values, the environment, where each is used, and the scanner for a secret written in the clear. Every token in it is made up.
add_executable(crescent_config_secrets_test ${CMAKE_CURRENT_SOURCE_DIR}/test/secrets_test.cc)
target_link_libraries(crescent_config_secrets_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_secrets_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_secrets COMMAND crescent_config_secrets_test)
# A scan that goes over a line more than a fixed number of times would take minutes on its largest cases.
set_tests_properties(crescent_config_secrets PROPERTIES TIMEOUT 60)

# Which programs may run (v0.2 step 3, PR 3.1). Nothing is started.
add_executable(crescent_config_program_rules_test ${CMAKE_CURRENT_SOURCE_DIR}/test/program_rules_test.cc)
target_link_libraries(crescent_config_program_rules_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_program_rules_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_program_rules COMMAND crescent_config_program_rules_test)

# How many programs run at once, a program's environment and the programs section of config-status.json (v0.2 step 3, PR 3.2). Nothing is started.
add_executable(crescent_config_program_queue_test ${CMAKE_CURRENT_SOURCE_DIR}/test/program_queue_test.cc)
target_link_libraries(crescent_config_program_queue_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_program_queue_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_program_queue COMMAND crescent_config_program_queue_test)

# local/<file> laid over the shared file (v0.2 step 3, PR 3.1).
add_executable(crescent_config_overlay_test ${CMAKE_CURRENT_SOURCE_DIR}/test/overlay_test.cc)
target_link_libraries(crescent_config_overlay_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_overlay_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_overlay COMMAND crescent_config_overlay_test)
# Its large case is what a scan per entry would take minutes over.
set_tests_properties(crescent_config_overlay PROPERTIES TIMEOUT 60)

# Safe mode (v0.2 step 3, PR 3.10): the decision, the early-exit count, the dialog text, and the marker file.
add_executable(crescent_config_safe_mode_test ${CMAKE_CURRENT_SOURCE_DIR}/test/safe_mode_test.cc)
target_link_libraries(crescent_config_safe_mode_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_safe_mode_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_safe_mode COMMAND crescent_config_safe_mode_test)

# What a command-bar provider prints and the memory of its answers (v0.2 step 3, PR 3.5). Nothing is started.
add_executable(crescent_config_provider_rows_test ${CMAKE_CURRENT_SOURCE_DIR}/test/provider_rows_test.cc)
target_link_libraries(crescent_config_provider_rows_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_provider_rows_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_provider_rows COMMAND crescent_config_provider_rows_test)

add_executable(crescent_config_provider_cache_test ${CMAKE_CURRENT_SOURCE_DIR}/test/provider_cache_test.cc)
target_link_libraries(crescent_config_provider_cache_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_provider_cache_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_provider_cache COMMAND crescent_config_provider_cache_test)

# menus.toml (v0.2 step 3, PR 3.7): the three kinds of node, reserved names, quoted keys, fields written as tables, the limits, the order, entries the browser does not
# run, the same title and alias rules as commands.jsonc, local/menus.toml laid over the shared file. The argument is the shipped default file, which the test parses.
add_executable(crescent_config_menus_test ${CMAKE_CURRENT_SOURCE_DIR}/test/menus_map_test.cc)
target_link_libraries(crescent_config_menus_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_menus_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_menus COMMAND crescent_config_menus_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/menus.toml)

# Whether following a menu entry or a rule can start a program (v0.2, entry sync): every kind of entry and step, chains to any depth, circles, ids that do not exist or
# that mean something else later, that every command of the registry has been judged, and the way that is told.
add_executable(crescent_config_program_check_test ${CMAKE_CURRENT_SOURCE_DIR}/test/program_check_test.cc)
target_link_libraries(crescent_config_program_check_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_program_check_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_program_check COMMAND crescent_config_program_check_test)

# The crash note (v0.2 step 8, row 8.12): the whole text, each fact that is missing, its bounds, and that nothing private put into any fact comes out.
add_executable(crescent_config_crash_note_test ${CMAKE_CURRENT_SOURCE_DIR}/test/crash_note_test.cc)
target_link_libraries(crescent_config_crash_note_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_crash_note_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_crash_note COMMAND crescent_config_crash_note_test)

# live-folders.toml and what a person's program prints for a Live Folder (v0.2 step 3, PR 3.8): the entry's keys and their limits, both JSON shapes, every kind of bad item, the
# empty list against a failure, the retry and failure-mark rules, what an answer changes in a folder, and the liveFolders part of config-status.json. The argument is the
# shipped default file, which the test parses.
add_executable(crescent_config_live_folders_test ${CMAKE_CURRENT_SOURCE_DIR}/test/live_folders_map_test.cc)
target_link_libraries(crescent_config_live_folders_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_live_folders_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_live_folders COMMAND crescent_config_live_folders_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/live-folders.toml)

# downloads.toml: the rules of the file and every warning, matching, the folder refusals of each system, names with hostile values, the open decision
# and the cleanup decision. The argument is the shipped default file, which the test parses.
add_executable(crescent_config_downloads_test ${CMAKE_CURRENT_SOURCE_DIR}/test/downloads_map_test.cc)
target_link_libraries(crescent_config_downloads_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_downloads_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_downloads COMMAND crescent_config_downloads_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/downloads.toml)

# layout.toml (v0.2 step 5, PR 5.7): the widget declarations and limits, local/layout.toml, what a widget's program prints (hostile output included) and the places the file is registered. The last argument is the shipped default file, which the test parses.
add_executable(crescent_config_layout_test ${CMAKE_CURRENT_SOURCE_DIR}/test/layout_map_test.cc)
target_link_libraries(crescent_config_layout_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_layout_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_layout COMMAND crescent_config_layout_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/layout.toml)

# modes/<id>.toml (v0.2 step 5, PR 5.8): which files are modes, what a mode may hold and every refusal, and its rules and widgets laid over the resolved ones.
add_executable(crescent_config_modes_test ${CMAKE_CURRENT_SOURCE_DIR}/test/modes_map_test.cc)
target_link_libraries(crescent_config_modes_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_modes_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_modes COMMAND crescent_config_modes_test)

# "10m", "2h": the length of time a file may name (v0.2 step 3, PR 3.8).
add_executable(crescent_config_durations_test ${CMAKE_CURRENT_SOURCE_DIR}/test/durations_test.cc)
target_link_libraries(crescent_config_durations_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_durations_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_durations COMMAND crescent_config_durations_test)

# SuperBoost folders (v0.2 step 6, PR 4): boost ids, boost.toml, hosts and path globs, what a stylesheet loads, the key of the Scripts switch and command ids. The
# last argument is the shipped example, which the test parses.
add_executable(crescent_config_boost_files_test ${CMAKE_CURRENT_SOURCE_DIR}/test/boost_files_test.cc)
target_link_libraries(crescent_config_boost_files_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_boost_files_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_boost_files COMMAND crescent_config_boost_files_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/superboosts/mail.google.com/boost.toml)
# Its hostile inputs are what a reader that is not linear would take minutes over.
set_tests_properties(crescent_config_boost_files PROPERTIES TIMEOUT 120)

# The one-key change of boost.toml that the switch writes (boost_write.cc, v0.2 step 6, PR 6).
add_executable(crescent_config_boost_write_test ${CMAKE_CURRENT_SOURCE_DIR}/test/boost_write_test.cc)
target_link_libraries(crescent_config_boost_write_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_boost_write_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_boost_write COMMAND crescent_config_boost_write_test)

# Zap (zap_css.cc, v0.2 step 6, PR 7): the selector grammar, adding and taking out one rule, hand-edited files.
add_executable(crescent_config_zap_css_test ${CMAKE_CURRENT_SOURCE_DIR}/test/zap_css_test.cc)
target_link_libraries(crescent_config_zap_css_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_zap_css_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_zap_css COMMAND crescent_config_zap_css_test)

# What the browser makes of the boost folders (chromium/crescent/superboost_plan.cc, v0.2 step 6, PR 5): entries and their status, the last good version, what is
# registered with Chromium and what is put on each tab, the keys that take a stylesheet off again and the theme variables. The plan is pure, so it is compiled here.
add_executable(crescent_config_superboost_plan_test ${CMAKE_CURRENT_SOURCE_DIR}/test/superboost_plan_test.cc ${PROJECT_SOURCE_DIR}/chromium/crescent/superboost_plan.cc
  ${PROJECT_SOURCE_DIR}/chromium/crescent/superboost_script_policy.cc ${PROJECT_SOURCE_DIR}/chromium/crescent/superboost_shim.cc)
target_include_directories(crescent_config_superboost_plan_test PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/chromium)
target_link_libraries(crescent_config_superboost_plan_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_superboost_plan_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_superboost_plan COMMAND crescent_config_superboost_plan_test)

# Which row of an open command bar stays selected when its rows are made again (chromium/crescent/command_bar_selection.h): pure, so it is compiled here.
add_executable(crescent_config_command_bar_selection_test ${CMAKE_CURRENT_SOURCE_DIR}/test/command_bar_selection_test.cc)
target_include_directories(crescent_config_command_bar_selection_test PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/chromium)
target_link_libraries(crescent_config_command_bar_selection_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_command_bar_selection_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_command_bar_selection COMMAND crescent_config_command_bar_selection_test)

# The start page slot's decision (chromium/crescent/start_slot.cc, v0.2 step 7, row 21), which is pure, so it is compiled here.
add_executable(crescent_config_start_slot_test ${CMAKE_CURRENT_SOURCE_DIR}/test/start_slot_test.cc ${PROJECT_SOURCE_DIR}/chromium/crescent/start_slot.cc)
target_include_directories(crescent_config_start_slot_test PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/chromium)
target_link_libraries(crescent_config_start_slot_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_start_slot_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_start_slot COMMAND crescent_config_start_slot_test)

# When a boost's script.js runs, what a call from it may do, and its commands and keys (superboost_script_policy.cc, v0.2 step 6, PR 10). Pure, so compiled here.
add_executable(crescent_config_superboost_script_test ${CMAKE_CURRENT_SOURCE_DIR}/test/superboost_script_test.cc ${PROJECT_SOURCE_DIR}/chromium/crescent/superboost_plan.cc
  ${PROJECT_SOURCE_DIR}/chromium/crescent/superboost_script_policy.cc ${PROJECT_SOURCE_DIR}/chromium/crescent/superboost_shim.cc)
target_include_directories(crescent_config_superboost_script_test PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/chromium)
target_link_libraries(crescent_config_superboost_script_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_superboost_script_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_superboost_script COMMAND crescent_config_superboost_script_test)

# NFC and NFD (unicode_normalize.cc) against the data their tables are made from, and against a part of Unicode's NormalizationTest.txt. The arguments are
# unicode/ and the test cases; the whole NormalizationTest.txt can be given as the second.
add_executable(crescent_config_unicode_normalize_test ${CMAKE_CURRENT_SOURCE_DIR}/test/unicode_normalize_test.cc)
target_link_libraries(crescent_config_unicode_normalize_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_unicode_normalize_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_unicode_normalize COMMAND crescent_config_unicode_normalize_test ${CMAKE_CURRENT_SOURCE_DIR}/unicode ${CMAKE_CURRENT_SOURCE_DIR}/test/normalization_cases.txt)

# Code items (v0.2 step 7, PR 8): the manifest of each kind, its canonical JSON and hash, every refusal, the change summary and the prompt's words. The
# arguments are the shipped vectors and the protocol's canonical JSON vectors. The sync core's JSON writer is compiled in, with exceptions, to compare bytes.
add_executable(crescent_config_code_item_test ${CMAKE_CURRENT_SOURCE_DIR}/test/code_item_test.cc ${PROJECT_SOURCE_DIR}/native/core/sync/json.cc)
target_link_libraries(crescent_config_code_item_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_code_item_test PRIVATE ${CRESCENT_STRICT})
add_test(NAME crescent_config_code_item COMMAND crescent_config_code_item_test ${CMAKE_CURRENT_SOURCE_DIR}/test/code_item_vectors.json ${PROJECT_SOURCE_DIR}/packages/protocol/vectors/canonical-json.json)
set_tests_properties(crescent_config_code_item PROPERTIES TIMEOUT 120)

# Your own pages (v0.2 step 7, row 19): page ids and folders, page.toml and every kind of section with its keys, limits and warnings, the addresses a section may fetch, what a
# page needs, the HTML check, what a script prints and a mod sets, and hostile input. The last argument is the shipped example page, which the test parses.
add_executable(crescent_config_pages_test ${CMAKE_CURRENT_SOURCE_DIR}/test/pages_map_test.cc)
target_link_libraries(crescent_config_pages_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_pages_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_pages COMMAND crescent_config_pages_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/pages/morning/page.toml)
set_tests_properties(crescent_config_pages PROPERTIES TIMEOUT 120)

# What a page of yours fetches (v0.2 step 7, row 22): the classes of addresses, RSS, Atom, JSON Feed and iCalendar, real and hostile.
add_executable(crescent_config_pages_fetch_test ${CMAKE_CURRENT_SOURCE_DIR}/test/pages_fetch_test.cc)
target_link_libraries(crescent_config_pages_fetch_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_pages_fetch_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_pages_fetch COMMAND crescent_config_pages_fetch_test)
set_tests_properties(crescent_config_pages_fetch PROPERTIES TIMEOUT 120)

# Which entries of a feed were opened, the agreement to read history and the bounds of chrome.crescent.history (v0.2 step 7, row 23).
add_executable(crescent_config_history_match_test ${CMAKE_CURRENT_SOURCE_DIR}/test/history_match_test.cc)
target_link_libraries(crescent_config_history_match_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_history_match_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_history_match COMMAND crescent_config_history_match_test)

# pages.toml and the schedule (v0.2 step 7, row 19): dates and weekdays, zone names and zone data, every key of an entry with its wrong values, which page opens when over day
# boundaries, weekdays, past midnight, overlaps, skipped pages, launch and new tab, daylight saving in both directions, "when it next changes" against a minute-by-minute
# search, and hostile input. The last argument is the shipped example, which the test parses.
add_executable(crescent_config_pages_schedule_test ${CMAKE_CURRENT_SOURCE_DIR}/test/pages_schedule_test.cc)
target_link_libraries(crescent_config_pages_schedule_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_pages_schedule_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_pages_schedule COMMAND crescent_config_pages_schedule_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/pages/pages.example.toml)
set_tests_properties(crescent_config_pages_schedule PROPERTIES TIMEOUT 300)

# Mods (v0.2 step 7, PR 12): the manifest of a mod and its crescent key, every refusal, the permission table and what it feeds, the conversion into a code item,
# the files of a new mod and input made to hurt.
add_executable(crescent_config_mod_manifest_test ${CMAKE_CURRENT_SOURCE_DIR}/test/mod_manifest_test.cc)
target_link_libraries(crescent_config_mod_manifest_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_mod_manifest_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_mod_manifest COMMAND crescent_config_mod_manifest_test)
set_tests_properties(crescent_config_mod_manifest PROPERTIES TIMEOUT 120)

# chrome.crescent's gate (v0.2 step 7, PR 15): who may call a method or receive an event, for every kind of caller, every method and event with and without its permission.
add_executable(crescent_config_mod_api_gate_test ${CMAKE_CURRENT_SOURCE_DIR}/test/mod_api_gate_test.cc)
target_link_libraries(crescent_config_mod_api_gate_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_mod_api_gate_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_mod_api_gate COMMAND crescent_config_mod_api_gate_test)
set_tests_properties(crescent_config_mod_api_gate PROPERTIES TIMEOUT 120)

# Mods load (v0.2 step 7, PR 13): the extension id and key a mod has, the path rule for a staged copy, the reader of a mod's folder, the staged copy (made from the bytes that
# were read and read back), the scan of mods/, and every decision about what runs. POSIX only, like the file layer.
if(NOT WIN32)
  add_executable(crescent_config_mods_load_test ${CMAKE_CURRENT_SOURCE_DIR}/test/mods_load_test.cc)
  target_link_libraries(crescent_config_mods_load_test PRIVATE crescent_config_core)
  target_sources(crescent_config_mods_load_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)  # with the fault hook
  target_compile_options(crescent_config_mods_load_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
  add_test(NAME crescent_config_mods_load COMMAND crescent_config_mods_load_test)
  set_tests_properties(crescent_config_mods_load PROPERTIES TIMEOUT 120)
endif()

# The history of the config folder (v0.2 step 8, row 8.8): what is kept and held, a secret that leaves nothing, the index and its damage, a stop and a failure at every call,
# pruning, a reader in another process, and forgetting; and undo: the plan, and carrying it out against saves, links and failures at every call. With CRESCENT_LONG_TESTS=1 the random
# runs are long. POSIX only, like the file layer.
if(NOT WIN32)
  foreach(name history undo)
    add_executable(crescent_config_${name}_test ${CMAKE_CURRENT_SOURCE_DIR}/test/config_${name}_test.cc)
    target_link_libraries(crescent_config_${name}_test PRIVATE crescent_config_core)
    target_sources(crescent_config_${name}_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)  # with the fault hook
    target_compile_options(crescent_config_${name}_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
    add_test(NAME crescent_config_${name} COMMAND crescent_config_${name}_test)
    set_tests_properties(crescent_config_${name} PROPERTIES TIMEOUT 600)
  endforeach()
endif()

# What Settings shows of that history (v0.2 step 8, row 8.10): rows, diffs, and an undo in which code is shown whole or left. POSIX only.
if(NOT WIN32)
  add_executable(crescent_config_history_page_test ${CMAKE_CURRENT_SOURCE_DIR}/test/history_page_test.cc)
  target_link_libraries(crescent_config_history_page_test PRIVATE crescent_config_core)
  target_sources(crescent_config_history_page_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)  # with the fault hook
  target_compile_options(crescent_config_history_page_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
  add_test(NAME crescent_config_history_page COMMAND crescent_config_history_page_test)
endif()

# Settings > Mods and `mods add` (v0.2 step 7, PR 14): the rows and the turn-on prompt, the addresses that are cloned, and the `mods` section of the status. POSIX only.
if(NOT WIN32)
  add_executable(crescent_config_mods_page_test ${CMAKE_CURRENT_SOURCE_DIR}/test/mods_page_test.cc)
  target_link_libraries(crescent_config_mods_page_test PRIVATE crescent_config_core)
  target_compile_options(crescent_config_mods_page_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
  add_test(NAME crescent_config_mods_page COMMAND crescent_config_mods_page_test)
  set_tests_properties(crescent_config_mods_page PROPERTIES TIMEOUT 120)
endif()

# The theme templates' targets (v0.2 step 6, row 3): local/themed.toml, where a target may be, the hash rule, the hook's arguments and what a pass says of itself.
add_executable(crescent_config_themed_test ${CMAKE_CURRENT_SOURCE_DIR}/test/themed_test.cc)
target_link_libraries(crescent_config_themed_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_themed_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_themed COMMAND crescent_config_themed_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/themed)

# The code trust path (v0.2 step 7, PR 9): the names and limits of quarantine, origin.json and the trust record, what may be approved, an item built again from files, the words of the
# approval prompt, quarantine on a disk (modes, links, leftovers, a version that is not what its name says), the copy an approval makes, and that no verb, command or permission names
# an approval. The arguments are the control protocol's verb list and the command id list. POSIX only, like the file layer.
if(NOT WIN32)
  add_executable(crescent_config_code_trust_test ${CMAKE_CURRENT_SOURCE_DIR}/test/code_trust_test.cc)
  target_link_libraries(crescent_config_code_trust_test PRIVATE crescent_config_core)
  target_compile_options(crescent_config_code_trust_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
  add_test(NAME crescent_config_code_trust COMMAND crescent_config_code_trust_test ${PROJECT_SOURCE_DIR}/native/core/control/verbs.lock ${CMAKE_CURRENT_SOURCE_DIR}/command_ids.lock)
  set_tests_properties(crescent_config_code_trust PROPERTIES TIMEOUT 300)
endif()

# The lines of mods in the sidebar's widget slot (v0.2 step 7, row 18): the limits and characters of a line, which widgets a mod may set, the rate, the rows as
# layout.toml places them and a mod that goes.
add_executable(crescent_config_mod_widgets_test ${CMAKE_CURRENT_SOURCE_DIR}/test/mod_widgets_test.cc)
target_link_libraries(crescent_config_mod_widgets_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_mod_widgets_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_mod_widgets COMMAND crescent_config_mod_widgets_test)

# The sidebar's lines of the person's programs: when each is due, the back-off, sleep, which windows count, what a change drops, the rows and their order beside the mods'.
add_executable(crescent_config_script_widgets_test ${CMAKE_CURRENT_SOURCE_DIR}/test/script_widgets_test.cc)
target_link_libraries(crescent_config_script_widgets_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_script_widgets_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_script_widgets COMMAND crescent_config_script_widgets_test)

add_executable(crescent_config_command_alone_test ${CMAKE_CURRENT_SOURCE_DIR}/test/command_alone_test.cc)
target_link_libraries(crescent_config_command_alone_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_command_alone_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_command_alone COMMAND crescent_config_command_alone_test)

# Sharing (v0.2 step 8, row 8.13): the `.crescent-bundle` file, what may leave, the plan for opening one, what is written, and random files. The argument is the folder of the
# themes that ship with Crescent.
add_executable(crescent_config_bundle_test ${CMAKE_CURRENT_SOURCE_DIR}/test/bundle_test.cc)
target_link_libraries(crescent_config_bundle_test PRIVATE crescent_config_core)
target_compile_options(crescent_config_bundle_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
add_test(NAME crescent_config_bundle COMMAND crescent_config_bundle_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults/themes)

# Shared files on a disk (v0.2 step 8, row 8.14): what is here, each write and each refusal, a change between the look and the write, a stop after each step, a call of the file layer
# that fails, and what a stop left. The argument is the folder of what ships with Crescent. POSIX only, like the file layer.
if(NOT WIN32)
  add_executable(crescent_config_bundle_disk_test ${CMAKE_CURRENT_SOURCE_DIR}/test/bundle_disk_test.cc)
  target_link_libraries(crescent_config_bundle_disk_test PRIVATE crescent_config_core)
  target_sources(crescent_config_bundle_disk_test PRIVATE $<TARGET_OBJECTS:crescent_fs_faults>)  # with the fault hook
  target_compile_options(crescent_config_bundle_disk_test PRIVATE ${CRESCENT_STRICT} ${CRESCENT_NO_EXCEPTIONS})
  add_test(NAME crescent_config_bundle_disk COMMAND crescent_config_bundle_disk_test ${PROJECT_SOURCE_DIR}/chromium/crescent/defaults)
  set_tests_properties(crescent_config_bundle_disk PROPERTIES TIMEOUT 300)
endif()
