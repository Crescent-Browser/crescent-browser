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
// Each entry has `id` (required: dotted lowercase, held by one entry), `title` (required), exactly one of `url`, `open`, `steps` and `run`, and the optional
// `aliases` (up to 3 one-word names), `sites` (the entry is offered only on these sites and their subdomains), `timeout` (a run) and `notify` (a run or a chain).
// An entry that runs a program of its own (a run, a provider, a chain with a run step) may have `secrets`, the names of the secrets those programs get (secrets.h).
// An entry that is wrong in any way on its own (a missing or malformed field, an unknown key, a value of the wrong type, an id that breaks the prefix rules below, a
// placeholder that does not exist, a step that is not well formed, ...) is ignored and reported as one warning ("entry 3: ..."; the status line and Settings put
// "commands.jsonc: " in front, as the file's name goes in front of the other files' warnings); every other entry still applies.
//
// A provider is an entry with a `provider` object instead (docs/plans/v0.2/files-and-rules.md, item b): the command bar runs the person's own program as they type
// and shows what it prints as rows. It takes at least one alias, and at most one of `open`, `run` and `steps` for what Return does with a chosen row (with none of them,
// the row's value must be an http(s) address, and Return opens it); `url` is not written with it. Return's templates may use {query}, {value} and {label}: not the page's
// {url}, {host} or {title}. The object has `run` (the program, with {query} and nothing else but a leading {path:name}) and the optional `min_chars` (0 to 20, default 1),
// `timeout_ms` (200 to 10,000, default 2,000), `cache_seconds` (0 to 3,600, default 30) and `max_rows` (1 to 20, default 6). The command bar runs it once the alias, a
// space and at least `min_chars` characters are typed (chromium/crescent/command_providers.h). provider_rows.h reads what the program prints, provider_cache.h remembers
// it.
//
// `url` is an http(s) page. `open`, `steps` and `run` are parsed, checked and resolved here and left with an empty `url`. The browser runs all five kinds
// (chromium/crescent/command_actions.h); a key and a menu row run four of them, not a provider (CommandRunsFromKey). A path whose `{path:name}` is not in local/paths.toml stays in the list, inert, with a status. A `mode`
// step turns a mode on, or the one that is on off.
//
// Which entries are kept (DecideList in commands_map.cc: one pass for each rule, so it is linear in the size of the file and the same every time):
//   1. Each entry is read on its own first. An entry with a shape or field error is refused; it holds no id and takes no place.
//   2. Among the entries that are not chains (url, open, run and provider), the first one in the file holds its id. A later entry with that id is refused as a duplicate, and
//      the warning names the entry that holds the id.
//   3. A `steps` entry (a chain) whose id an entry that is not a chain holds is refused as a duplicate of it, whichever of them was written first. Among chains, the
//      first one in the file holds its id.
//   4. In the order of the file, the first kMaxCommandEntries entries that hold an id (chains included) are kept; the rest are refused as past the limit, with one
//      warning for the first of them.
//   5. A kept chain, and a kept provider whose Return action is `steps`, is good only if every step names a registry command or an entry that is not a chain, not a
//      provider and is inside the limit. A step may name an entry written later in the file. A step that names a `steps` entry (a chain, or itself) is refused with
//      "a step cannot run another steps entry"; one that names a provider (itself included) is refused with "a step cannot run a provider". A chain or a provider
//      never depends on another chain or provider, so the order they are written in cannot change anything. One that is not good is refused with the step at fault,
//      and it keeps its place and its id: a `steps` entry that is refused for its steps still counts toward the kMaxCommandEntries and keeps its id (a later chain
//      with that id is its duplicate, and a step that names it is told it is a steps entry), so a page the limit leaves out because of it stays out. This is a limit
//      of the rule, written down in the manual.
// A provider holds its id as a url, open or run entry does (rule 2): it is not a chain, whatever its Return action is.
// The ids are decided before the limit (rules 2 and 3 read the whole file): an entry the limit leaves out still holds its id against a chain written before it.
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
#include <utility>
#include <vector>

#include "native/core/config/toml.h"

namespace crescent::config {

// The file this reads (loader.h's kKnownFiles has it too).
inline constexpr char kCommandsFileName[] = "commands.jsonc";
// The same file for this computer only, laid over it by id (CombineCommandFiles, loader.h).
inline constexpr char kLocalCommandsFileName[] = "local/commands.jsonc";

inline constexpr size_t kMaxCommandEntries = 200;
inline constexpr size_t kMaxCommandIdBytes = 64;
inline constexpr size_t kMaxCommandTitleBytes = 200;
inline constexpr size_t kMaxCommandUrlBytes = 2048;
inline constexpr size_t kMaxCommandAliases = 3;
inline constexpr size_t kMaxCommandAliasBytes = 40;
inline constexpr size_t kMaxCommandSites = 10;
// A steps list, and the arguments of one run (the same cap FillArguments uses).
inline constexpr size_t kMaxCommandSteps = 20;
inline constexpr size_t kMaxCommandArgs = 32;
// How many warnings are kept for the file; the ones left out are counted (CommandsResolved::more_warnings).
inline constexpr size_t kMaxCommandsWarnings = 20;
// The keys an unknown-key warning names, in the order an entry writes them.
inline constexpr char kCommandEntryKeys[] = "id, title, url, open, steps, run, provider, timeout, notify, secrets, aliases and sites";
// A provider's own keys (`provider.<key>`): the ranges and defaults.
inline constexpr char kProviderKeys[] = "run, min_chars, timeout_ms, cache_seconds and max_rows";
inline constexpr int kProviderDefaultMinChars = 1;
inline constexpr int kProviderMaxMinChars = 20;
inline constexpr int kProviderDefaultCacheSeconds = 30;
inline constexpr int kProviderMaxCacheSeconds = 3600;
inline constexpr int kProviderDefaultMaxRows = 6;
inline constexpr int kProviderMaxMaxRows = 20;
// timeout_ms is 200 to 10,000, default 2,000: the provider's ProgramLimits (program_rules.h, LimitsFor(ScriptKind::kProvider)).

// Where an item of the merged list was written: the person's file, their local/commands.jsonc or the file Crescent ships, and its 1-based place in that file's list (counting the entries that were
// ignored), which is the number a warning uses ("entry 3" for the person's files, "shipped entry 3" for the shipped one). `refusal` is not empty for an entry the id rules
// of OverlayCommandsChecked turned away: its text is the warning, and the entry is ignored.
enum class CommandLayer { kUser, kLocal, kShipped };
struct CommandOrigin {
  CommandLayer layer = CommandLayer::kUser;
  size_t number = 0;
  std::string refusal;
};

// What an entry does. kUrl opens a page; kOpen opens a page or a path with a place; kSteps runs a chain; kRun runs a program. kProvider is an entry with a `provider`
// object: its program prints the rows of a list in the command bar, and what Return does with a row is `provider.action`, kept in the entry's own `open`, `steps` and
// `argv`.
enum class CommandKind { kUrl, kOpen, kSteps, kRun, kProvider };

// Where an open page goes. kTab is the default: where a typed page opens, and the bar's Cmd and Shift choices still apply unless `in` was written.
enum class OpenIn { kTab, kBackground, kSplit, kWindow };

// When a notice is shown after a run or a chain.
enum class CommandNotify { kFailure, kAlways, kNever };

// One way to open. A page has `url` set and `path` empty; a file or folder has `path` set and `url` empty.
struct OpenSpec {
  std::string url;
  std::string path;  // as written
  OpenIn in = OpenIn::kTab;
  bool in_set = false;  // a written `in` wins over held modifiers
  std::string space;    // a Space's name, as written; empty when the entry names none
  bool uses_query = false;
  bool uses_page = false;
  bool uses_title = false;  // {title}, and not in the host: the host stays literal for every placeholder
  bool local_only = false;
  bool inert = false;
  std::string inert_code;  // kInertNoPath when the place is not on this computer
  std::string status;      // the sentence, when inert
  bool operator==(const OpenSpec&) const = default;
};

// One step of a chain. A string in the file is kCommand with optional false.
enum class StepKind { kCommand, kOpen, kRun, kWait, kMode };

struct CommandStep {
  StepKind kind = StepKind::kCommand;
  bool optional = false;
  std::string command;  // a registry id, an action id, or another entry whose kind is not steps
  OpenSpec open;
  std::vector<std::string> argv;
  bool wait = true;  // a run step waits for the program; wait defaults to true
  int wait_ms = 0;   // 50 to 5000, for kWait
  std::string mode;  // kMode: the mode to turn on, or "off" (modes_map.h)
  bool local_only = false;
  bool inert = false;
  std::string inert_code;
  std::string status;
  bool operator==(const CommandStep&) const = default;
};

// What Return does with the row a person chose in a provider's list. kOpenAddress: none of open, run and steps was written, so the row's value is the address that
// opens. The others are the entry's `open`, `run` (its `argv`) and `steps`.
enum class ProviderAction { kOpenAddress, kOpen, kRun, kSteps };

// The `provider` object of a kProvider entry. The program is `argv` (the object's `run`, checked like a run entry's argument list, with {query} and nothing else but a
// leading {path:name}); the entry's own `argv` is what Return runs when the action is kRun.
struct ProviderSpec {
  std::vector<std::string> argv;
  int min_chars = kProviderDefaultMinChars;  // how many characters after the alias before the program runs; 0 runs it with an empty query
  int timeout_ms = 2000;
  int cache_seconds = kProviderDefaultCacheSeconds;
  int max_rows = kProviderDefaultMaxRows;
  ProviderAction action = ProviderAction::kOpenAddress;
  bool operator==(const ProviderSpec&) const = default;
};

// One entry that read cleanly. For kUrl, `url` is the page the browser opens. For the other kinds `url` is empty, so today's opener does nothing. A field added to this
// struct, to OpenSpec, to CommandStep or to ProviderSpec has to be written in ProviderCacheContent too (provider_cache.cc reads each through a structured binding, so it
// stops compiling until it is): a provider's cached answers are only valid for the entry as it was.
struct CommandEntry {
  size_t number = 0;  // 1-based place in the list of the file it was written in, counting the entries that were ignored ("entry 3")
  bool shipped = false;  // written in the file Crescent ships (an entry of the person's file that changes it counts as the person's)
  bool local = false;    // written in local/commands.jsonc
  std::string id;
  std::string title;                 // trimmed
  std::string url;                   // the URL as written (trimmed), with its placeholders; empty unless kind is kUrl
  std::vector<std::string> aliases;  // folded (FoldName), each one word, no repeats
  std::vector<std::string> sites;    // normalized; empty: offered everywhere
  bool uses_query = false;           // {query}: a template, filled with what is typed after the alias
  bool uses_page = false;            // {url} or {host}: offered only on a web page
  CommandKind kind = CommandKind::kUrl;
  OpenSpec open;
  std::vector<CommandStep> steps;
  std::vector<std::string> argv;
  ProviderSpec provider;  // meaningful when kind is kProvider
  int timeout_s = 0;  // 0: the command's own limit (30 seconds). A written timeout is 1 to 300.
  CommandNotify notify = CommandNotify::kFailure;
  bool uses_title = false;
  bool local_only = false;  // some path is written out in full, not as a place, a ~/ or a folder word
  bool inert = false;
  std::string inert_code;
  std::string status;  // why it waits, when inert or when this computer will not run its program
  std::vector<std::string> secrets;  // the names its own programs are given (secrets.h); a step that names another entry uses that entry's
  bool operator==(const CommandEntry&) const = default;
};

// The name of the file an entry was written in, for a text and for what the owner check of its programs looks at: the person's commands.jsonc or local/commands.jsonc.
// (A shipped entry counts as the first: whoever could change that file could change the entry.)
inline const char* CommandFileOf(const CommandEntry& entry) { return entry.local ? kLocalCommandsFileName : kCommandsFileName; }

// The browser's rule for turning what the file says into the site Settings' "Site is" would store ("https://www.Example.com/x" -> "example.com"). Returns none when
// it is not a usable site. The text is trimmed and not empty. Without one, ResolveCommands only trims and lowercases (and refuses a site with a space in it).
using SiteNormalizer = std::function<std::optional<std::string>(std::string_view text)>;

// What a problem is about. Callers that put the problems on the right file (CombineCommandFiles) read this, never the sentence.
enum class CommandDiagnosticKind {
  kFile,        // the file as a whole: a key that is not "commands", a "commands" that is not a list
  kEntry,       // one entry, judged on its own: a missing or bad field, an id rule
  kDuplicate,   // an id another entry of the list holds; judged on the list as a whole
  kStepTarget,  // a chain's step names something that is not there, a steps entry, or an entry the limit leaves out; judged on the list as a whole
  kNote,        // the entry is kept and something about it is worth saying: a place this computer does not have, or programs that do not run here
  kLimit,       // the list is longer than kMaxCommandEntries
};

// One problem, before any cap. `at` is the index in the list; npos when it is about the file. `number` and `shipped` are the entry's place in the file it was written
// in (0 for a problem of the file), which is how problems of two files are put in order. `key` is the key an unknown-key problem is about, as it was written, and none
// for every other problem: a key written as "" is a key (it is not none), so an unknown key "" and a problem that names no key are not the same problem. With the place,
// the kind and the key, two problems are the same problem or not, whatever their sentences say (a long key is cut in the sentence, so two keys can read alike).
struct CommandDiagnostic {
  CommandDiagnosticKind kind = CommandDiagnosticKind::kFile;
  size_t at = std::string::npos;
  size_t number = 0;
  bool shipped = false;
  std::string text;
  std::optional<std::string> key;
  bool operator==(const CommandDiagnostic&) const = default;
};

struct CommandsResolved {
  std::vector<CommandEntry> entries;  // the entries that are kept, in order, at most kMaxCommandEntries
  std::vector<std::string> placed;    // the ids that have a place under that limit: of `entries`, and of what is refused for its steps
  std::vector<std::string> warnings;  // one line per problem, in the order of the list, at most kMaxCommandsWarnings
  size_t more_warnings = 0;           // how many more problems there were than are listed
  std::vector<CommandDiagnostic> diagnostics;  // every problem, before the cap, in the order of the list (a problem of the file first); `warnings` is the first of them
  bool operator==(const CommandsResolved&) const = default;
};

// What ResolveCommands needs beyond the file: the named places, and whether this computer runs programs. Absent, a `{path:name}` is inert with no warning (the
// places are not known here) and a program is not refused for the platform. `check_places` is what `crescent config check` sets, so an unknown place is also a warning.
struct CommandContext {
  bool check_places = false;
  bool windows = false;  // a run entry and a provider are listed and inert (kInertNotRun), with kProgramsPlatformMessage as their status; check_places adds the warning
  std::string home;
  std::string downloads;
  std::string documents;
  std::string desktop;
  std::string config_folder;
  std::vector<std::pair<std::string, std::string>> paths;  // name, then the value as written in local/paths.toml
};

// Reads the merged commands.jsonc (OverlayCommandsChecked of the shipped default and the user's file; `origins` is its answer's, and gives each item's file and number
// for the warnings; without it every item counts as the person's file, numbered by its place in `merged`). Never fails: whatever is wrong becomes a warning, and the
// rest still applies. Warnings read: `entry 3: needs a title`, `shipped entry 2: ...` and `entry 4: unknown key "colour"; use id, title, url, open, steps, run, provider, timeout, notify, secrets, aliases and sites`.
// A step that names nothing is `entry 3: step 2 names split.creat, which is not a command`.
CommandsResolved ResolveCommands(const Value& merged, const SiteNormalizer& normalizer = SiteNormalizer(), const std::vector<CommandOrigin>* origins = nullptr,
                                 const CommandContext* context = nullptr);

// Which entries a key and a row of menus.toml run: a url, an open, a steps and a run entry. This is the one place that says so; every switch over the kind names all five
// kinds, so a sixth cannot be added without this being read. An entry that cannot run now (a place this computer does not have, Run my programs turned off, a private
// window) is still one of these: the bar lists it and says why it waits. A provider is not: it works from the command bar only, after its alias, on the text typed there.
inline bool CommandRunsFromKey(const CommandEntry& entry) {
  switch (entry.kind) {
    case CommandKind::kUrl:
    case CommandKind::kOpen:
    case CommandKind::kSteps:
    case CommandKind::kRun: return true;
    case CommandKind::kProvider: return false;
  }
  return false;
}

// The ids keybindings.toml and menus.toml may name. `runs` are the entries a key runs (CommandRunsFromKey). `waits` is for an entry that reads cleanly and that no key runs:
// a provider. A key or a menu row that names one is read and does nothing, and says so.
struct CommandKeyIds {
  std::vector<std::string> runs;
  std::vector<std::string> waits;
};
CommandKeyIds KeyIdsOf(const std::vector<CommandEntry>& entries);

// The shipped default overlaid by the user's file (the rule in the header comment). Pure; not an error for either side to be anything: if either is not a table the
// result is `user`.
struct CommandsOverlay {
  Value merged;
  std::vector<CommandOrigin> origins;  // one for each item of merged's "commands" list; empty when there is no list to place
  std::vector<std::string> shipped_ids;  // ids the shipped file defines (a "crescent." id local/commands.jsonc may use)
};
// The id rules are checked here, on each layer before they meet (the shipped file's entries may only use "crescent." ids; the person's file adds entries with "user."
// ids, and may use a "crescent." id only to change, field by field, an entry the shipped file defines; any other prefix, and a "crescent." id that changes nothing, is
// refused with a warning). A refused entry stays in the list with its `refusal` set.
CommandsOverlay OverlayCommandsChecked(const Value& defaults, const Value& user);
// The merged value alone.
Value OverlayCommands(const Value& defaults, const Value& user);
// local/commands.jsonc replaces an entry as a whole, so this does not merge it into the shipped file. The same id rules still apply: an id must start with
// "user.", and a "crescent." id is kept only when `shipped_ids` contains it. `merged` is `local` unchanged. `origins` has one item per commands entry.
CommandsOverlay CheckLocalCommands(const Value& local, const std::vector<std::string>& shipped_ids);

// A path argument of a run is checked here, while the file is read, only as it is written: a placeholder that is not a place is stood in for by a word with no
// separator and no dot, which proves the shape of the path and nothing about the text a placeholder will really bring. An empty {title} turns `{downloads}/..{title}/x`
// into a real `..`, and `{title}/notes` into `/notes`. The contract:
//
//   The runner validates each filled path argument again, after filling, with the same places check, before it starts a program (FillRunArguments does it).
//
// CheckFilledPathArgument is that check. `written` is the argument as it was written in the file, `filled` is the text the program would be given. It returns the
// sentence that refuses the argument, or an empty text when it may be given. An argument that is a path as it is written (it starts with a place, `~/` or a full
// path) must still be one after filling, with no `..` and no control character. An argument that is not written as a path must not become one by filling: a text that
// starts with `/` (or a drive and a slash on Windows) or `~/` is refused.
//
// A path must also resolve now: an unknown {path:name} (inert while the file is read), or a folder word or `~/` whose folder `context` does not give, is refused, so
// nothing is started with a place left in it. Pass the same `context` the runner fills with.
//
// `role` says which argument it is. argv[0] is the program and is checked with kProgram: `scripts/<name>` is a path there, and it may be given as written or as the
// absolute path it resolves to; a program that is not written as a path is refused. Every other argument is kArgument. FillRunArguments calls this for every argument of a
// `run` and of a `run` step, argv[0] included.
enum class ArgumentRole { kArgument, kProgram };
std::string CheckFilledPathArgument(std::string_view written, std::string_view filled, const CommandContext* context = nullptr,
                                    ArgumentRole role = ArgumentRole::kArgument);

// What a run is filled with when it runs (docs/plans/v0.2/files-and-rules.md 0.6). A text that is not set is a value the run was not given: a placeholder that needs it
// refuses the run (it is never left in an argument as written). A text that is set may be empty: an empty {title} is a real value.
struct RunTexts {
  std::optional<std::string> query;  // what was typed after the alias
  std::optional<std::string> url;    // the page's address, without its user name, password and fragment; not set when the tab shows no web page
  std::optional<std::string> host;
  std::optional<std::string> title;  // the tab's title
  std::optional<std::string> space;  // the Space's name
  std::optional<std::string> date;   // 2026-12-13, local time
  std::optional<std::string> time;   // 141502, local time
  std::optional<std::string> value;  // the value of the row a person chose in a provider's list
  std::optional<std::string> label;  // that row's label
};

// The row a person chose in a provider's list, and the text its program was asked with: what Return's `open`, `run` and `steps` fill {value}, {label} and {query} with.
struct ProviderChoice {
  std::string value;
  std::string label;
  std::string query;  // may be empty (min_chars 0)
};

// A provider's Return action as an entry of its own kind (open, run or steps), with everything else of the provider entry: what runs when a row is chosen, and what the
// rules for programs, places and private windows are asked about. An entry that is not a provider, or has no Return action (kOpenAddress), comes back as it is.
CommandEntry ProviderReturnEntry(const CommandEntry& entry);

struct FilledRun {
  bool ok = false;
  std::vector<std::string> argv;  // each element one argument, as the program gets it; argv[0] is the program as a path
  std::string problem;            // one sentence for the person when !ok
};

// Fills the arguments of a `run` or a `run` step (`written` is `CommandEntry::argv` or `CommandStep::argv`) and checks them, so that nothing is started with a place that does
// not resolve:
//   * each element is one argument: a value is put inside its element as it is, never split and never escaped, and is cut at its first NUL (FillArguments);
//   * a `{path:name}` and a folder word are put in as the full path `context` gives them; one it does not give is refused;
//   * each filled element goes through CheckFilledPathArgument with the same `context` (argv[0] with ArgumentRole::kProgram), the check the file read could only make on the
//     written text: an empty {title} that turns `{downloads}/..{title}/x` into `..` is refused here;
//   * an element written with a leading `~/` is given as the full path that was checked (nothing else would expand it), argv[0] included;
//   * more than kMaxCommandArgs arguments, or an element longer than 4,096 bytes once filled, is refused.
// `context` must be the one the runner starts the program with (home, downloads, documents, desktop, config_folder and paths).
FilledRun FillRunArguments(const std::vector<std::string>& written, const RunTexts& texts, const CommandContext& context);

// Whether running this entry would hand the page's address, its host or its tab's title to a program: a `run` whose template uses {url}, {host} or {title}, or a chain
// with such a run step, or with a step that names such an entry (`entries` is the list the step ids are looked up in). A provider is judged by what its Return does
// (ProviderReturnEntry): its program is given {query} and no more. A private or guest window does not offer such an entry, and refuses it before anything of it starts
// (0.7). A `url` entry, an `open` entry and an `open` step are not: they open a page in that window, and work as in any window.
bool CommandGivesPageTextToProgram(const CommandEntry& entry, const std::vector<CommandEntry>& entries);

// A path an `open` entry or step opens (`open.path`, as written): a place, a folder word, `~/` or a full path. Filled and checked as an argument that is a path is: a place
// that does not resolve, a `..` and a control character refuse it. `path` is the full path to open when ok.
struct FilledPath {
  bool ok = false;
  std::string path;
  std::string problem;
};
FilledPath FillOpenPath(std::string_view written, const CommandContext& context);

// The first place of this entry that `context` cannot resolve now, in one sentence ("choose a folder for `finance` on this computer"), or empty when every place resolves.
// The service reads commands.jsonc without the places of local/paths.toml, so an entry's `inert` flag only says that it names a place; this says whether the place is
// there. A chain is judged by its own `open` and `run` steps and by the entries its steps name (`entries`). A provider is judged by its own program and then by what its
// Return does. Texts stand in for the page and the row, so a placeholder never decides it.
std::string CommandPlaceProblem(const CommandEntry& entry, const std::vector<CommandEntry>& entries, const CommandContext& context);

// Whether running this entry starts a program: a `run`, a chain with a `run` step, a chain that names a `run` entry, or a provider (its rows come from a program). The bar
// says "turn on Run my programs" for such an entry while the switch is off.
bool CommandRunsProgram(const CommandEntry& entry, const std::vector<CommandEntry>& entries);

// The rule for a command's title, shared by every text the person reads from a file or a program: true when `text` has a control character (C0, DEL, C1), a line or
// paragraph separator or a bidirectional control. A byte that is not UTF-8 counts as a character of its own.
bool HasControlLikeCharacter(std::string_view text);

// A program's name as another file writes it (a Live Folder's `run`: argv[0], trimmed by the caller), judged by the decision a command's `run` makes for its program: it is
// scripts/<name>, a place, ~/ or a full path (never a bare name looked up on PATH), with no `..`, no control character and at most kMaxTemplateArgBytes bytes. An unknown
// {path:name} is not a mistake: the entry waits (`inert`, with the sentence in `status`). With `context->check_places` it is also in `warn`. A folder word or ~/ whose folder
// `context` does not give is valid as written.
struct ProgramNameRead {
  bool ok = false;
  std::string problem;  // when !ok
  std::string warn;     // the entry stays, and this is said when the places are being checked
  bool local_only = false;
  bool inert = false;
  std::string inert_code;
  std::string status;
  std::string place;  // the full path of a program that is written with a {path:name} `context` has; else empty
};
ProgramNameRead ReadProgramName(std::string_view program, const CommandContext* context = nullptr);

// The argument list of a program whose arguments are plain text, as another file writes it (a Live Folder's `run`, a widget's `exec`): 1 to kMaxTemplateArgs texts, the
// first being the program (trimmed here, and judged by ReadProgramName) and no placeholder anywhere but a leading {path:name} of the program. `key` names the list in the
// sentences and `example` is a program they show. The other fields are ReadProgramName's answer for the program; `argv` is set when ok.
struct ProgramListRead : ProgramNameRead {
  std::vector<std::string> argv;
};
ProgramListRead ReadProgramList(const Value& list, std::string_view key, std::string_view example, const CommandContext* context = nullptr);

// A one-line text key of a table that another file holds (a Live Folder's `name`, a widget's `title`), by the rules of a command's title: trimmed, not empty, at most
// `max_bytes`, no control character. False (with `problem` set) when the key is there and is not such a text; true with `*present` false when it is not there.
bool ReadTitleKey(const Value& table, std::string_view key, size_t max_bytes, std::string* out, bool* present, std::string* problem);

// The text rules a title and an alias follow. commands.jsonc reads its own with them, and so does menus.toml (menus_map.h), so a title that one file takes the other takes.
//   TrimTitleText      the text without the ASCII white space and the no-break and other Unicode spaces at both ends
//   HasControlCharacter  a C0 or C1 control, a line or paragraph separator, or a bidirectional control (which could make a text read in another order)
//   IsOneWord          no space (ASCII, or the ideographic space CJK input methods type) and no control character
//   ShownText          a piece of what the person wrote, for a warning: controls become spaces and a long text is cut with an ellipsis
std::string_view TrimTitleText(std::string_view text);
bool HasControlCharacter(std::string_view text);
bool IsOneWord(std::string_view text);
std::string ShownText(std::string_view text);

// The URL with {query}, {url} and {host} replaced by the three texts given (the caller escapes them for a URL first). `url_template` is an entry's `url`, which
// ResolveCommands has checked, so there is nothing else in braces.
std::string FillCommandUrl(std::string_view url_template, std::string_view query, std::string_view page_url, std::string_view host);

}  // namespace crescent::config
