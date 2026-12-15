// Copyright 2026 Crescent Authors. MIT License.
// commands.jsonc (issue #279, PR 5b): command-bar entries a person writes in a file. The portable half: the overlay rule for the file's list, reading the entries,
// checking each one on its own, the limits, and filling a URL template. The browser half (chromium/crescent/command_file_entries.*, command_bar.cc) normalizes the
// sites with GURL, escapes the text that goes into a template, matches what is typed against the entries and opens the page.
//
//   {
//     "commands": [
//       // Opens a page.
//       { "id": "user.jira", "title": "Jira Board", "url": "https://jira.example.com/board", "aliases": ["board"] },
//       // A template: what you type after the alias fills {query}.
//       { "id": "user.github_search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"] },
//       // Uses the current page; offered only on these sites.
//       { "id": "user.archive", "title": "Open in the Web Archive", "url": "https://web.archive.org/web/{url}", "sites": ["example.com"] }
//     ]
//   }
//
// Each entry has `id` (required: dotted lowercase, unique in the file), `title` (required), `url` (required: http or https, written with the scheme), `aliases`
// (optional: up to 3 one-word names) and `sites` (optional: the entry is offered only on these sites and their subdomains). An entry that is wrong in any way
// (a missing or malformed field, an unknown key, a value of the wrong type, an id that breaks the prefix rules below, an id used before, a placeholder that does not exist, ...) is ignored on its
// own and reported as one warning ("entry 3: ..."; the status line and Settings put "commands.jsonc: " in front, as the file's name goes in front of the other
// files' warnings); every other entry still applies. The file holds at most kMaxCommandEntries entries that read cleanly; the rest are ignored with one warning.
//
// Placeholders in the URL: {query} (what was typed after the alias), {url} (the current page's address, without its user name, password and fragment) and {host} (its host). Anything else in braces, or a stray
// brace, refuses the entry. The scheme and the host (up to the first / ? or #) are literal: a placeholder can only fill the path, the query or the fragment, so an
// entry always opens the site it names. The placeholders are filled only when the entry runs (FillCommandUrl); the browser checks the result is a valid http(s)
// address then.
//
// Ids: the person's file adds entries with ids that start with "user." (such as "user.jira"). It may also write a "crescent." id, but only to change an entry the shipped
// file defines; any other "crescent." id, and every other first part, is refused. The shipped file may only use "crescent." ids. Both files are checked before they are
// merged, and a warning's number is the entry's place in the file it came from.
//
// Aliases are one word and may not start with "@": the command bar keeps those for its own scopes. An alias beats a search engine's keyword with the same text.
//
// Merging with the shipped default (OverlayCommands): the shipped entries come first; a user entry with a shipped entry's id replaces it field by field (the fields it
// names), and any other user entry is added after the shipped ones. A key whose value is null counts as not written (jsonc.h), so it can't remove a shipped field.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/toml.h"

namespace crescent::config {

// The file this reads (loader.h's kKnownFiles has it too).
inline constexpr char kCommandsFileName[] = "commands.jsonc";

inline constexpr size_t kMaxCommandEntries = 200;
inline constexpr size_t kMaxCommandIdBytes = 64;
inline constexpr size_t kMaxCommandTitleBytes = 200;
inline constexpr size_t kMaxCommandUrlBytes = 2048;
inline constexpr size_t kMaxCommandAliases = 3;
inline constexpr size_t kMaxCommandAliasBytes = 40;
inline constexpr size_t kMaxCommandSites = 10;
// How many warnings are kept for the file; the ones left out are counted (CommandsResolved::more_warnings).
inline constexpr size_t kMaxCommandsWarnings = 20;

// Where an item of the merged list was written: the person's file or the file Crescent ships, and its 1-based place in that file's list (counting the entries that were
// ignored), which is the number a warning uses ("entry 3" for the person's file, "shipped entry 3" for the shipped one). `refusal` is not empty for an entry the id rules
// of OverlayCommandsChecked turned away: its text is the warning, and the entry is ignored.
enum class CommandLayer { kUser, kShipped };
struct CommandOrigin {
  CommandLayer layer = CommandLayer::kUser;
  size_t number = 0;
  std::string refusal;
};

// One entry that read cleanly.
struct CommandEntry {
  size_t number = 0;  // 1-based place in the list of the file it was written in, counting the entries that were ignored ("entry 3")
  bool shipped = false;  // written in the file Crescent ships (an entry of the person's file that changes it counts as the person's)
  std::string id;
  std::string title;                 // trimmed
  std::string url;                   // the URL as written (trimmed), with its placeholders
  std::vector<std::string> aliases;  // folded (FoldName), each one word, no repeats
  std::vector<std::string> sites;    // normalized; empty: offered everywhere
  bool uses_query = false;           // {query}: a template, filled with what is typed after the alias
  bool uses_page = false;            // {url} or {host}: offered only on a web page
  bool operator==(const CommandEntry&) const = default;
};

// The browser's rule for turning what the file says into the site Settings' "Site is" would store ("https://www.Example.com/x" -> "example.com"). Returns none when
// it is not a usable site. The text is trimmed and not empty. Without one, ResolveCommands only trims and lowercases (and refuses a site with a space in it).
using SiteNormalizer = std::function<std::optional<std::string>(std::string_view text)>;

struct CommandsResolved {
  std::vector<CommandEntry> entries;  // the entries that read cleanly, in order, at most kMaxCommandEntries
  std::vector<std::string> warnings;  // one line per problem, at most kMaxCommandsWarnings
  size_t more_warnings = 0;           // how many more problems there were than are listed
  bool operator==(const CommandsResolved&) const = default;
};

// Reads the merged commands.jsonc (OverlayCommandsChecked of the shipped default and the user's file; `origins` is its answer's, and gives each item's file and number
// for the warnings; without it every item counts as the person's file, numbered by its place in `merged`). Never fails: whatever is wrong becomes a warning, and the
// rest still applies. Warnings read: `entry 3: needs a title`, `shipped entry 2: ...` and `entry 4: unknown key "colour"; use id, title, url, aliases and sites`.
CommandsResolved ResolveCommands(const Value& merged, const SiteNormalizer& normalizer = SiteNormalizer(), const std::vector<CommandOrigin>* origins = nullptr);

// The shipped default overlaid by the user's file (the rule in the header comment). Pure; not an error for either side to be anything: if either is not a table the
// result is `user`.
struct CommandsOverlay {
  Value merged;
  std::vector<CommandOrigin> origins;  // one for each item of merged's "commands" list; empty when there is no list to place
};
// The id rules are checked here, on each layer before they meet (the shipped file's entries may only use "crescent." ids; the person's file adds entries with "user."
// ids, and may use a "crescent." id only to change, field by field, an entry the shipped file defines; any other prefix, and a "crescent." id that changes nothing, is
// refused with a warning). A refused entry stays in the list with its `refusal` set.
CommandsOverlay OverlayCommandsChecked(const Value& defaults, const Value& user);
// The merged value alone.
Value OverlayCommands(const Value& defaults, const Value& user);

// The URL with {query}, {url} and {host} replaced by the three texts given (the caller escapes them for a URL first). `url_template` is an entry's `url`, which
// ResolveCommands has checked, so there is nothing else in braces.
std::string FillCommandUrl(std::string_view url_template, std::string_view query, std::string_view page_url, std::string_view host);

}  // namespace crescent::config
