<!-- Copyright 2026 Crescent Authors. MIT License. -->
# v0.2.0: customization by people and their agents

v0.2.0 lets people, and the coding agents they already use, change and extend the Crescent they installed, without rebuilding it. That covers rules, commands, menus, widgets, panels, their own pages, SuperBoosts, a CLI and skills for agents. It ships in the second public release. v0.1.x (the local Hub and cloud hosting) does not wait for any of it.

The research behind this plan (27 use cases, the owner's picks, and a sync design) is in `research/customization/`.

## How the work is kept apart from v0.1.x

- Everything lands on the branch **`next/v0.2`**, never on `main`. When v0.2.0 is ready, one pull request merges `next/v0.2` into `main`.
- Each step is one or more pull requests into `next/v0.2`, squash-merged. Branches are named `v0.2/<topic>`.
- `main` is merged into `next/v0.2` regularly, with merge commits rather than rebases, so v0.1.x fixes arrive here and the final merge stays small.
- A Chromium build or live test of this branch happens only when no other Chromium build is running on the computer.

## How each pull request is made

1. **Design first, for the hard parts** (the CLI's control channel, mods and `chrome.crescent`, code trust, agent chats): one design pass by Claude Fable.
2. **Built** by Claude Sonnet, or by Codex Astra for self-contained parts. The reviewer always comes from the other family.
3. **Reviewed** by Codex Astra (gpt-6.3-astra, xhigh), or by Claude Sonnet when Astra built it. Review rounds repeat until no critical finding is left.
4. **Live tested** in a `.dev` test copy with its own `--user-data-dir` and its own `CRESCENT_CONFIG_DIR`, never the person's own folder.
5. **Squash-merged** into `next/v0.2`, with the branch deleted afterwards.

## Steps

Each step names the use cases it covers. The numbers match the customization map.

| Step | What | Use cases | State |
| --- | --- | --- | --- |
| 1 | The `crescent` command-line tool with `config check` and `skills`; the skills `crescent` and `crescent-make-theme` | 22, 26 (check) | merged (#375); follow-ups #374 |
| 2 | Ids on every entry; the account link for config sync, also used by theme sync; one folder marker; `config-backups/` | sync phase 1 | done: PR 7 (#378), PR 1 (#385), PR 2 (#386, follow-ups #387), PR 3 (#392, follow-ups #390), PR 4 (#394), PR 5 (#396, follow-ups #395), PR 6 computer records (#401, SPEC 6.14, follow-ups #397) |
| 3 | Commands that act (steps, argv, open), command-bar providers, dotted-id menus, Live Folders from a script; safe mode | 4, 5, 6, 9, 26 | done: PR 3.1 foundation, 3.2 program runner, 3.3 commands that act (core), 3.5 provider core (#3), 3.7 `menus.toml`, 3.4 running commands, 3.6 providers in the bar, 3.8 Live Folders from a script (#51), 3.9 live rows, 3.10 safe mode |
| 4 | The CLI: tabs, Spaces, pins, folders, commands `--json`, and page automation in agent-browser's syntax, asking per site | 21 | done: the `crescent` commands with `--json`, page reading and page actions where a person allowed the site, throwaway sessions for scripts, the manual |
| 5 | `rules.toml` (with the Cmd+D folder), `downloads.toml`, modes, widget slots, more key triggers and the Keybindings file tab; per-entry sync of settings, rules and menus; secrets | 7, 11, 18, 19; sync phases 2, 3 | done: `rules.toml`, `downloads.toml` (also cleaning up and opening), modes, key sequences, mouse buttons, swipes and held modifiers, the Keybindings file tab, secrets, the `local/` files; per-entry sync of settings, rules and menus |
| 6 | The command bar's look per Space (its edge and line, in theme files and the Space's theme editor); theme variables for pages and templates; SuperBoost | owner 2026-12-13, 13, 12 | done: theme variables for pages, theme templates, theme CSS, SuperBoost with CSS, Zap and scripts. Being built: the command bar's look per Space |
| 7 | Mods (a manifest, `chrome.crescent`, installed switched off): side panels, sidebar widgets, your own pages and their schedule; the code trust path | 2, 1, 14; sync phase 4 | done: mods, side panels, widgets, your own pages with their feeds, the start page slot, code trust. Mods that sync are left out of v0.2 |
| 8 | Look tools, crash to agent, history, undo and sharing, agent chats from Cmd+T over ACP | 23, 24, 25, 27; sync phase 6 | done: the look tool, the crash note, the history of the config files with undo, shared files. Agent chats over ACP come after v0.2 |
| 9 | Sync of SuperBoosts, mods, layout, modes and `commands.jsonc` by entry | sync phase 5 | done: panels, widgets, modes and commands (`docs/plans/v0.2/step-9.md`). SuperBoosts without a script come in a later 0.2 release; mods and scripts stay out of v0.2 |
| Later | More events and pre-hooks; mini-apps | 10, 15 | |
| Release | Merge `main` in, run the full QA, write the release notes and the manual, then the pull request into `main` | | |

Not planned (the owner skipped them): rearranging the window (3), Space blueprints (8), site apps (16), cloning a built-in (17), and notices from scripts (20).

## Rules that hold throughout

- **Never touched:** shipped files, the app bundle, the person's Profile data, cookies, passwords and sync keys. Skills and tools say so, and tools enforce it.
- **Code goes through people.** Code that came from somewhere else (sync, a shared bundle, a git URL) runs only after the person approves it in Crescent's own window. The CLI, scripts, mods and agents can never give that approval.
- **Machine values are local.** Absolute paths, programs, OS key sections, agent logins and secrets stay in `local/` or the keychain, and never sync.
- **The phone is left out for now.** Records for these features must not raise the reader version or add a scope, so older phones keep working.
- **Hooks and events send no URLs or page content by default.** Each event that needs the site has its own setting, off by default.
