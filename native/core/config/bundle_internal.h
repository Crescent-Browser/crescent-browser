// Copyright 2026 Crescent Authors. MIT License.
// What the reader, the plan and the writer of a `.crescent-bundle` file share (bundle.h). Not part of the public API.
#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/config/bundle.h"
#include "native/core/config/boost_files.h"
#include "native/core/config/code_trust.h"
#include "native/core/config/program_check.h"

namespace crescent::config::bundle_internal {

struct Item {
  std::string kind_word;
  std::optional<BundleKind> kind;  // none: a word this version does not know, and then nothing below is set
  std::string id;
  std::vector<BundleFile> files;  // theme, boost, mod: sorted by path
  Value value;                    // command, key
};
struct Contents {
  std::vector<Item> items;
};
struct Access {
  static Bundle Make(std::shared_ptr<const Contents> contents);
  static const Contents& Of(const Bundle& bundle);  // an empty one for a default Bundle
};

bool HasFiles(BundleKind kind);
// "themes", "superboosts", "mods".
std::string_view FolderOf(BundleKind kind);

// ---- The rules of one item, the same for what leaves and what arrives. Each gives the reason in words that follow the id, or empty ----

std::string CheckId(BundleKind kind, std::string_view id);

// The files of a theme that are looked at, out of `files` (sorted by path).
std::vector<BundleFile> ThemeFilesOf(const std::vector<BundleFile>& files);
// The same with nothing in light.mode: what leaves, what arrives, and what two themes are compared by.
std::vector<BundleFile> WithEmptyMark(std::vector<BundleFile> files);
bool IsTooDeep(std::string_view path);  // kMaxBundleFolders
struct ThemeItem {
  std::string id;
  std::vector<BundleFile> files;
};
struct ThemeJudged {
  std::string problem;
  std::string name;
  std::vector<std::string> bases;  // of the same file, the nearest first
  std::vector<BundleFile> files;   // WithEmptyMark
  bool mark_emptied = false;       // something was written in light.mode
};
// Themes that stand together in one file, in their order.
std::vector<ThemeJudged> JudgeThemes(const std::vector<ThemeItem>& themes, const std::map<std::string, ThemeFile, std::less<>>& shipped);

// Everything without a part that starts with a dot.
std::vector<BundleFile> WithoutHidden(const std::vector<BundleFile>& files);
struct BoostJudged {
  std::string problem;
  bool code = false;
  std::vector<BundleFile> files;  // with `enabled = false`: what leaves, and what is written
  std::optional<BoostFile> boost;
  TrustBuild trust;
};
BoostJudged JudgeBoost(const std::string& id, const std::vector<BundleFile>& files, Os os);
// Those of `sites` that have a page in common with one of `others`, as they are written.
std::vector<std::string> SitesInBoth(const std::vector<BoostSite>& sites, const std::vector<BoostSite>& others);
TrustBuild BuildItem(CodeKind kind, const std::string& id, const std::vector<BundleFile>& files);

// Commands that stand together in one file.
struct CommandItem {
  std::string id;
  Value value;  // without the id
};
struct CommandsJudged {
  std::vector<std::string> problems;       // one for each
  std::vector<std::vector<std::string>> names;  // the other commands of the file that a chain runs
  std::vector<CommandEntry> entries;       // as the reader reads them together, those with a problem too when it reads them
};
CommandsJudged JudgeCommands(const std::vector<CommandItem>& commands, const SiteNormalizer& normalizer, const CommandContext* context);
Value EntryOf(const CommandItem& command);  // with its id first
bool HasPlainHost(std::string_view address);
std::vector<std::string> AddressesOf(const CommandEntry& entry);  // every one that it opens
bool MayBeAnAddress(std::string_view alias);
std::vector<std::string> StepNames(const Value& value);

// Whether the text holds the path of one of these home folders, in any of the ways a JSON text or an address writes it. No folders: false.
bool HoldsHomePath(std::string_view text, const std::vector<std::string>& homes);

struct KeyJudged {
  std::string problem;
  std::optional<KeyChord> chord;
  std::string command;
};
KeyJudged JudgeKey(const std::string& id, const Value& value, Os os, const std::vector<CommandEntry>& entries);

// "runs a program", or "names user.b, which runs a program". Empty for a clear no.
std::string ProgramReason(const ProgramFinding& finding);

// ---- What is shown ----

BundleView ViewOfTheme(const std::string& id, const ThemeJudged& judged);
BundleView ViewOfBoost(const std::string& id, const BoostJudged& judged);
BundleView ViewOfMod(const TrustBuild& trust, const std::vector<BundleFile>& files);
BundleView ViewOfCommand(const CommandItem& command, const std::vector<CommandEntry>& entries);
BundleView ViewOfKey(const std::string& id, const KeyJudged& judged, const std::vector<CommandEntry>& entries, Os os);
std::string_view KindText(BundleKind kind);

const CommandEntry* FindEntry(const std::vector<CommandEntry>& entries, std::string_view id);  // or null

// What a plain line `chord` = "command" would do is what the key does here now, whoever says so: a line of [all], one of this system's section, or Crescent.
bool KeyRuns(const KeybindingsResolved& resolved, Os os, const KeyChord& chord, std::string_view command);

// The same with the choices that Settings still holds, which stand above the file.
bool KeyRunsHere(const KeybindingsResolved& resolved, Os os, const std::vector<SettingsKey>& saved, const KeyChord& chord, std::string_view command);

std::string Safe(std::string_view text);   // a sentence that may quote the file, for one line on the screen
std::string Exact(std::string_view text);  // a text of the file itself (ExactCodeText)

}  // namespace crescent::config::bundle_internal
