// Copyright 2026 Crescent Authors. MIT License.
// The rules of each kind of item of a `.crescent-bundle` file, the same for what leaves and what arrives, and what a person sees of one (bundle.h).
#include <algorithm>
#include <array>
#include <iterator>
#include <set>
#include <utility>

#include "native/core/config/boost_write.h"
#include "native/core/config/bundle.h"
#include "native/core/config/bundle_internal.h"
#include "native/core/config/command_registry.h"
#include "native/core/config/commands_edit.h"
#include "native/core/config/internal.h"
#include "native/core/config/keybindings_edit.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/program_check.h"
#include "native/core/config/theme_palette.h"

namespace crescent::config::bundle_internal {

namespace {

constexpr std::array<std::string_view, 3> kThemeFiles = {kThemePaletteFileName, kThemeFileName, kLightModeFileName};

const BundleFile* FindFile(const std::vector<BundleFile>& files, std::string_view path) {
  const auto found = std::find_if(files.begin(), files.end(), [path](const BundleFile& file) { return file.path == path; });
  return found == files.end() ? nullptr : &*found;
}

bool IsThemeFile(std::string_view path) { return std::find(kThemeFiles.begin(), kThemeFiles.end(), path) != kThemeFiles.end(); }

bool IsText(std::string_view bytes) { return internal::ValidUtf8(bytes) && bytes.find('\0') == std::string_view::npos; }

std::string CheckThemeFiles(const std::vector<BundleFile>& files) {
  for (const BundleFile& file : files) {
    if (file.path == kLightModeFileName) continue;  // whatever is in it stays out
    if (!IsThemeFile(file.path)) return "holds " + PrintableCodeText(file.path) + ", and a shared theme is crescent.toml, colors.toml and light.mode only";
    if (file.bytes.size() > kMaxThemeFileBytes) return "holds a " + file.path + " that is larger than " + std::to_string(kMaxThemeFileBytes / 1024) + " KB";
    if (!IsText(file.bytes)) return "holds a " + file.path + " that is not text";
  }
  if (!FindFile(files, kThemeFileName) && !FindFile(files, kThemePaletteFileName)) return "has neither a crescent.toml nor a colors.toml";
  return std::string();
}

// The host of an address as a person can read it: plain letters, so that no other alphabet stands in for them, and nothing a browser reads in another way than it looks.
bool HasPlainHost(std::string_view address) {
  const size_t scheme = address.find("://");
  if (scheme == std::string_view::npos) return false;
  const std::string_view rest = address.substr(scheme + 3);
  const std::string_view host = rest.substr(0, rest.find_first_of("/?#"));
  return !host.empty() && std::all_of(host.begin(), host.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == ':' || c == '[' || c == ']';
  });
}

std::vector<std::string> AddressesOf(const CommandEntry& entry) {
  std::vector<std::string> addresses;
  const auto add = [&](const std::string& address) {
    if (!address.empty()) addresses.push_back(address);
  };
  add(entry.url);
  add(entry.open.url);
  for (const CommandStep& step : entry.steps) add(step.open.url);
  return addresses;
}

// A keyword can be written in more ways than one ("https://example.com/", "www.example.com"), and each has one of these in it. The last five are what some keyboards type for them.
bool MayBeAnAddress(std::string_view alias) {
  constexpr std::array<std::string_view, 8> kMarks = {".", "/", ":", "\xE3\x80\x82", "\xEF\xBC\x8E", "\xEF\xBD\xA1", "\xEF\xBC\x8F", "\xEF\xBC\x9A"};
  return std::any_of(kMarks.begin(), kMarks.end(), [alias](std::string_view mark) { return alias.find(mark) != std::string_view::npos; });
}

// The ids that the steps of an entry name, as they are written: also of a chain that the reader refuses.
std::vector<std::string> StepNames(const Value& value) {
  std::vector<std::string> names;
  const Value* steps = value.IsTable() ? value.Find("steps") : nullptr;
  if (!steps || !steps->IsArray()) return names;
  for (size_t i = 0; i < steps->size() && i < kMaxCommandSteps; ++i) {
    const Value& step = steps->item(i);
    const Value* command = step.IsTable() ? step.Find("command") : &step;
    if (!command || !command->IsString()) continue;
    std::string name(TrimTitleText(command->string_value()));
    if (FindCommand(name) == nullptr && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(std::move(name));
  }
  return names;
}

std::string Lines(std::string_view text) {
  const size_t lines = ShownLineCount(text);
  return std::to_string(lines) + (lines == 1 ? " line" : " lines");
}

// What `one` says of a text that is not there to its end.
std::string CutNote(const BundleShownFile& one) {
  if (one.text.empty()) return "Its contents are not shown";
  if (one.text.back() != '\n') return "Only the start of its first line is shown";
  const std::string lines = Lines(one.text);
  return "Only the first " + lines + (lines == "1 line" ? " is shown" : " are shown");
}

// `whole`: every text to its end. Else the limits of the approval prompt, which shows the rest.
std::vector<BundleShownFile> Show(const std::vector<BundleFile>& files, bool whole) {
  std::vector<BundleShownFile> shown;
  size_t total = 0;
  for (const BundleFile& file : files) {
    BundleShownFile one;
    one.path = Exact(file.path);
    if (!internal::ValidUtf8(file.bytes)) {
      one.cut = true;
      one.note = "not text, " + FileSizeText(file.bytes.size()) + ". " + CutNote(one);
    } else {
      one.note = Lines(file.bytes);
      if (whole) {
        one.text = ShownFileText(file.bytes, std::string::npos, &one.cut);
      } else if (total < kMaxApprovalShownBytes) {
        one.text = ShownFileText(file.bytes, std::min(kMaxApprovalFileBytes, kMaxApprovalShownBytes - total), &one.cut);
        total += one.text.size();
      } else {
        one.cut = !file.bytes.empty();
      }
      if (one.cut) one.note += ", " + FileSizeText(file.bytes.size()) + ". " + CutNote(one);
    }
    shown.push_back(std::move(one));
  }
  return shown;
}

// The same in the summary of the item.
void AddCutFact(BundleView* view) {
  const auto cut = std::count_if(view->files.begin(), view->files.end(), [](const BundleShownFile& file) { return file.cut; });
  if (cut > 0) view->facts.push_back(std::to_string(cut) + " of its " + std::to_string(view->files.size()) + (cut == 1 ? " files is not shown in full" : " files are not shown in full"));
}

std::string Joined(const std::vector<std::string>& parts) {
  std::string out;
  for (const std::string& part : parts) out += (out.empty() ? "" : ", ") + part;
  return out;
}

}  // namespace

std::string Safe(std::string_view text) { return WholeCodeText(text); }
std::string Exact(std::string_view text) { return ExactCodeText(text); }

const CommandEntry* FindEntry(const std::vector<CommandEntry>& entries, std::string_view id) {
  const auto found = std::find_if(entries.begin(), entries.end(), [id](const CommandEntry& entry) { return entry.id == id; });
  return found == entries.end() ? nullptr : &*found;
}

bool IsTooDeep(std::string_view path) { return static_cast<size_t>(std::count(path.begin(), path.end(), '/')) > kMaxBundleFolders; }

bool HasFiles(BundleKind kind) { return kind == BundleKind::kTheme || kind == BundleKind::kBoost || kind == BundleKind::kMod; }

std::string_view FolderOf(BundleKind kind) {
  switch (kind) {
    case BundleKind::kTheme: return kThemesFolderName;
    case BundleKind::kBoost: return kSuperBoostsFolderName;
    case BundleKind::kMod: return kModsFolderName;
    case BundleKind::kCommand:
    case BundleKind::kKey: break;
  }
  return "";
}

std::string_view KindText(BundleKind kind) {
  switch (kind) {
    case BundleKind::kTheme: return "A theme";
    case BundleKind::kBoost: return "A SuperBoost";
    case BundleKind::kCommand: return "A command";
    case BundleKind::kKey: return "A key";
    case BundleKind::kMod: return "A mod";
  }
  return "";
}

std::string CheckId(BundleKind kind, std::string_view id) {
  switch (kind) {
    case BundleKind::kTheme:
      if (!IsThemeId(id)) return "is not a name for a theme's folder";
      if (IsReservedThemeId(id)) return "is the name of a theme that comes with Crescent";
      return CheckCodePath(id);  // "con" is a theme id, and a device on Windows
    case BundleKind::kBoost: return Safe(CheckCodeItemId(CodeKind::kBoost, id));
    case BundleKind::kMod:
      if (IsReservedModId(id)) return "is the name of a mod that ships with Crescent";
      return Safe(CheckCodeItemId(CodeKind::kMod, id));
    case BundleKind::kCommand:
      if (!id.starts_with("user.")) return "does not start with \"user.\"";
      return std::string();  // the reader judges the rest
    case BundleKind::kKey: return std::string();
  }
  return "is of a kind nobody has looked at";
}

// ---- Themes ----

std::vector<BundleFile> ThemeFilesOf(const std::vector<BundleFile>& files) {
  std::vector<BundleFile> taken;
  std::copy_if(files.begin(), files.end(), std::back_inserter(taken), [](const BundleFile& file) { return IsThemeFile(file.path); });
  std::sort(taken.begin(), taken.end(), [](const BundleFile& a, const BundleFile& b) { return a.path < b.path; });
  return taken;
}

std::vector<BundleFile> WithEmptyMark(std::vector<BundleFile> files) {
  for (BundleFile& file : files) {
    if (file.path == kLightModeFileName) file.bytes.clear();
  }
  return files;
}

std::vector<ThemeJudged> JudgeThemes(const std::vector<ThemeItem>& themes, const std::map<std::string, ThemeFile, std::less<>>& shipped) {
  std::vector<ThemeJudged> judged(themes.size());
  std::vector<std::string> written_base(themes.size());
  std::set<std::string, std::less<>> good;
  for (size_t i = 0; i < themes.size(); ++i) {
    judged[i].problem = CheckId(BundleKind::kTheme, themes[i].id);
    if (judged[i].problem.empty()) judged[i].problem = CheckThemeFiles(themes[i].files);
    if (!judged[i].problem.empty()) continue;
    judged[i].files = WithEmptyMark(themes[i].files);
    judged[i].mark_emptied = judged[i].files != themes[i].files;
    good.insert(themes[i].id);
    if (const BundleFile* file = FindFile(themes[i].files, kThemeFileName)) written_base[i] = ReadThemeFile(file->bytes).base;
  }
  // A theme that is built on one that is not good is not good either.
  const auto away = [&](size_t i) { return !written_base[i].empty() && !IsReservedThemeId(written_base[i]) && !good.contains(written_base[i]); };
  for (bool again = true; again;) {
    again = false;
    for (size_t i = 0; i < themes.size(); ++i) {
      if (!judged[i].problem.empty() || !away(i)) continue;
      judged[i].problem = "is built on the theme " + Safe(written_base[i]) + ", which is not in the file or has a problem of its own";
      good.erase(themes[i].id);
      again = true;
    }
  }
  std::vector<ThemeSource> sources;
  std::vector<size_t> places;
  for (size_t i = 0; i < themes.size(); ++i) {
    if (!judged[i].problem.empty()) continue;
    ThemeSource source;
    source.id = themes[i].id;
    if (const BundleFile* file = FindFile(themes[i].files, kThemeFileName)) source.text = file->bytes;
    if (const BundleFile* file = FindFile(themes[i].files, kThemePaletteFileName)) source.palette = file->bytes;
    source.light_mode_file = FindFile(themes[i].files, kLightModeFileName) != nullptr;
    sources.push_back(std::move(source));
    places.push_back(i);
  }
  const std::vector<UserThemeResult> results = ResolveUserThemes(sources, shipped);
  for (size_t k = 0; k < results.size(); ++k) {
    ThemeJudged& one = judged[places[k]];
    const ThemeStatus& status = results[k].status;
    if (!status.error.empty()) one.problem = "does not load: " + Safe(status.error);
    one.name = status.name;
    for (const std::string& base : status.base) {
      if (!IsReservedThemeId(base)) one.bases.push_back(base);
    }
  }
  return judged;
}

BundleView ViewOfTheme(const std::string& id, const ThemeJudged& judged) {
  BundleView view;
  view.kind = KindText(BundleKind::kTheme);
  view.name = Exact(judged.name.empty() ? id : judged.name);
  if (!judged.bases.empty()) view.facts.push_back("Is built on " + Exact(judged.bases.front()));
  if (judged.mark_emptied) view.facts.push_back("What is written in " + std::string(kLightModeFileName) + " is left out: that file is only a mark");
  view.files = Show(judged.files, true);
  return view;
}

// ---- SuperBoosts and mods ----

std::vector<BundleFile> WithoutHidden(const std::vector<BundleFile>& files) {
  std::vector<BundleFile> taken;
  std::copy_if(files.begin(), files.end(), std::back_inserter(taken), [](const BundleFile& file) { return !IsHiddenCodePath(file.path); });
  std::sort(taken.begin(), taken.end(), [](const BundleFile& a, const BundleFile& b) { return a.path < b.path; });
  return taken;
}

TrustBuild BuildItem(CodeKind kind, const std::string& id, const std::vector<BundleFile>& files) {
  std::vector<CodeFileInput> inputs;
  inputs.reserve(files.size());
  for (const BundleFile& file : files) {
    CodeFileInput input;
    input.path = file.path;
    input.bytes = file.bytes;
    inputs.push_back(std::move(input));
  }
  return BuildTrustItem(kind, id, std::move(inputs));
}

BoostJudged JudgeBoost(const std::string& id, const std::vector<BundleFile>& files, Os os) {
  BoostJudged judged;
  judged.problem = CheckId(BundleKind::kBoost, id);
  if (!judged.problem.empty()) return judged;
  judged.files = files;
  // The switch does not travel. The same edit as Settings makes, so a boost.toml that it would not touch is refused.
  auto toml = std::find_if(judged.files.begin(), judged.files.end(), [](const BundleFile& file) { return file.path == kBoostFileName; });
  std::optional<std::string> existing;
  if (toml != judged.files.end()) existing = toml->bytes;
  PreparedWrite off = PrepareBoostWrite(id, existing, BoostFileSeen(existing), {"enabled"}, Value::MakeBool(false), os, PublicSuffixCheck());
  if (off.status == WriteStatus::kOk) {
    if (toml == judged.files.end()) toml = judged.files.insert(judged.files.begin(), BundleFile{kBoostFileName, std::string()});
    toml->bytes = std::move(off.text);
  } else if (off.status != WriteStatus::kUnchanged) {
    judged.problem = "cannot be switched off: " + Safe(off.message);
    return judged;
  }
  std::sort(judged.files.begin(), judged.files.end(), [](const BundleFile& a, const BundleFile& b) { return a.path < b.path; });
  judged.trust = BuildItem(CodeKind::kBoost, id, judged.files);
  judged.code = judged.trust.Ok();
  if (!judged.code && !judged.trust.data_only) {
    judged.problem = "is not a SuperBoost that can be shared: " + (judged.trust.problems.empty() ? std::string("nobody can say why") : Safe(judged.trust.problems.front()));
    return judged;
  }
  const BundleFile* file = FindFile(judged.files, kBoostFileName);
  judged.boost = ReadBoostFile(id, file ? std::optional<std::string_view>(file->bytes) : std::nullopt, os, PublicSuffixCheck());
  return judged;
}

BundleView ViewOfBoost(const std::string& id, const BoostJudged& judged) {
  BundleView view;
  view.kind = KindText(BundleKind::kBoost);
  view.name = Exact(id);
  if (judged.boost) {
    const BoostFile& boost = *judged.boost;
    view.name = Exact(boost.name);
    for (const BoostSite& site : boost.sites) view.sites.push_back(Exact((site.subdomains ? "*." : "") + site.host));
    if (!boost.paths.empty()) view.facts.push_back("Only for " + Exact(Joined(boost.paths)));
    if (!boost.exclude.empty()) view.facts.push_back("Not for " + Exact(Joined(boost.exclude)));
    if (boost.http) view.facts.push_back("Also for pages without encryption (http)");
    if (boost.all_frames) view.facts.push_back("In every frame of a page");
  }
  if (judged.trust.item) {
    for (const CodeAsk& ask : DescribeCodeItem(nullptr, *judged.trust.item).asks) view.facts.push_back(Safe(ask.text));
  }
  view.facts.push_back("Arrives switched off");
  view.files = Show(judged.files, !judged.code);
  AddCutFact(&view);
  return view;
}

std::vector<std::string> SitesInBoth(const std::vector<BoostSite>& sites, const std::vector<BoostSite>& others) {
  const auto covers = [](const BoostSite& a, const BoostSite& b) { return a.host == b.host || (a.subdomains && b.host.ends_with("." + a.host)); };
  std::vector<std::string> both;
  for (const BoostSite& site : sites) {
    if (std::any_of(others.begin(), others.end(), [&](const BoostSite& other) { return covers(site, other) || covers(other, site); })) both.push_back((site.subdomains ? "*." : "") + site.host);
  }
  return both;
}

BundleView ViewOfMod(const TrustBuild& trust, const std::vector<BundleFile>& files) {
  BundleView view;
  view.kind = KindText(BundleKind::kMod);
  view.name = Exact(trust.name);
  if (trust.item) {
    for (const CodeAsk& ask : DescribeCodeItem(nullptr, *trust.item).asks) view.facts.push_back(Safe(ask.text));
  }
  view.facts.push_back("Arrives switched off");
  view.files = Show(files, false);
  AddCutFact(&view);
  return view;
}

// ---- Commands ----

Value EntryOf(const CommandItem& command) {
  Value entry = Value::MakeTable();
  entry.Set("id", Value::MakeString(command.id));
  for (size_t i = 0; command.value.IsTable() && i < command.value.size(); ++i) entry.Set(command.value.key(i), command.value.item(i));
  return entry;
}

std::string ProgramReason(const ProgramFinding& finding) {
  if (!MayStartProgram(finding)) return std::string();
  if (finding.way.size() < 2) return Safe(finding.why);
  return "runs " + Safe(finding.way.back()) + ", which " + Safe(finding.why);
}

CommandsJudged JudgeCommands(const std::vector<CommandItem>& commands, const SiteNormalizer& normalizer, const CommandContext* context) {
  CommandsJudged judged;
  judged.problems.resize(commands.size());
  judged.names.resize(commands.size());
  Value list = Value::MakeArray();
  std::vector<size_t> places;  // of the items of `list`
  std::set<std::string, std::less<>> readable;
  for (size_t i = 0; i < commands.size(); ++i) {
    std::string& problem = judged.problems[i];
    problem = CheckId(BundleKind::kCommand, commands[i].id);
    if (!problem.empty()) continue;
    if (!commands[i].value.IsTable()) {
      problem = "is not an entry of commands.jsonc";
      continue;
    }
    if (commands[i].value.Find("id")) {
      problem = "has a second id";
      continue;
    }
    Value entry = EntryOf(commands[i]);
    if (const EditResult alone = SetCommandEntry(std::string_view(), entry); alone.status != EditStatus::kOk) {
      problem = "is not a command that Crescent reads: " + Safe(alone.message);
      continue;
    }
    list.Append(std::move(entry));
    places.push_back(i);
    readable.insert(commands[i].id);
  }
  Value file = Value::MakeTable();
  file.Set("commands", std::move(list));
  const CommandsOverlay overlay = OverlayCommandsChecked(Value::MakeTable(), file);
  CommandsResolved resolved = ResolveCommands(overlay.merged, normalizer, &overlay.origins, context);
  for (size_t at = 0; at < places.size(); ++at) {
    const size_t i = places[at];
    std::string& problem = judged.problems[i];
    judged.names[i] = StepNames(commands[i].value);
    for (const std::string& name : judged.names[i]) {
      if (problem.empty() && !readable.contains(name)) problem = "runs " + PrintableCodeText(name) + ", which is not in the file or has a problem of its own";
    }
    if (!problem.empty()) continue;
    const CommandEntry* entry = FindEntry(resolved.entries, commands[i].id);
    if (!entry) {
      problem = "is not a command that Crescent reads";
      for (const CommandDiagnostic& diagnostic : resolved.diagnostics) {
        if (diagnostic.at == at && diagnostic.kind != CommandDiagnosticKind::kNote) problem += ": " + Safe(diagnostic.text);
      }
      continue;
    }
    problem = ProgramReason(CheckCommandId(commands[i].id, resolved.entries));
    if (!problem.empty()) continue;
    for (const std::string& address : AddressesOf(*entry)) {
      if (problem.empty() && !HasPlainHost(address)) problem = "opens an address whose site is not written in plain letters (an international name has a form that starts with xn--)";
    }
    for (const std::string& alias : entry->aliases) {
      if (problem.empty() && MayBeAnAddress(alias)) problem = "answers to " + Exact(alias) + ", and a word with a dot, a slash or a colon may be the word of a search engine in another spelling";
    }
  }
  // A chain is no better than what it runs. A chain runs no other chain, so once is enough.
  std::set<std::string, std::less<>> bad;
  for (size_t i = 0; i < commands.size(); ++i) {
    if (!judged.problems[i].empty()) bad.insert(commands[i].id);
  }
  for (size_t i = 0; i < commands.size(); ++i) {
    for (const std::string& name : judged.names[i]) {
      if (judged.problems[i].empty() && bad.contains(name)) judged.problems[i] = "runs " + PrintableCodeText(name) + ", which is not in the file or has a problem of its own";
    }
  }
  judged.entries = std::move(resolved.entries);
  return judged;
}

BundleView ViewOfCommand(const CommandItem& command, const std::vector<CommandEntry>& entries) {
  BundleView view;
  view.kind = KindText(BundleKind::kCommand);
  view.name = Exact(command.id);
  if (const CommandEntry* entry = FindEntry(entries, command.id)) {
    view.name = Exact(entry->title);
    for (const std::string& address : AddressesOf(*entry)) view.addresses.push_back(Exact(address));
    if (entry->kind == CommandKind::kSteps) {
      size_t number = 0;
      for (const CommandStep& step : entry->steps) {
        std::string what;
        switch (step.kind) {
          case StepKind::kCommand: what = "runs " + step.command; break;
          case StepKind::kOpen: what = "opens " + step.open.url + step.open.path; break;
          case StepKind::kWait: what = "waits " + std::to_string(step.wait_ms) + " milliseconds"; break;
          case StepKind::kRun: what = "runs a program"; break;
          case StepKind::kMode: what = "turns a mode on or off"; break;
        }
        view.facts.push_back("Step " + std::to_string(++number) + " " + Exact(what));
      }
    }
    if (!entry->aliases.empty()) view.facts.push_back("Answers to " + Exact(Joined(entry->aliases)));
    if (!entry->sites.empty()) view.facts.push_back("Only on " + Exact(Joined(entry->sites)));
    if (entry->uses_page) view.facts.push_back("Puts the address of the page you are on into what it opens");
    if (entry->uses_title) view.facts.push_back("Puts the title of the page you are on into what it opens");
  }
  // The line that SetCommandEntry writes, taken out of a file that holds nothing else.
  const EditResult alone = SetCommandEntry(std::string_view(), EntryOf(command));
  internal::JsoncLayout layout;
  layout.list_key = "commands";
  if (alone.status == EditStatus::kOk && internal::ParseJsoncWithLayout(alone.text, ParseOptions(), &layout).ok && layout.list.parts.size() == 1) {
    const internal::JsoncPart& part = layout.list.parts.front();
    view.files = Show({{kCommandsFileName, alone.text.substr(part.begin, part.end - part.begin)}}, true);
  }
  return view;
}

// ---- Keys ----

bool KeyRuns(const KeybindingsResolved& resolved, Os os, const KeyChord& chord, std::string_view command) {
  const KeyBinding* binding = resolved.Find(chord);
  if (!binding) return HolderOfKey(resolved, os, chord) == command;
  const CommandInfo* info = FindCommand(command);
  return binding->target != KeyTarget::kNone && !binding->starts_sequence && binding->id == command && binding->priority == (info ? info->priority : CommandPriority::kBrowser);
}

bool KeyRunsHere(const KeybindingsResolved& resolved, Os os, const std::vector<SettingsKey>& saved, const KeyChord& chord, std::string_view command) {
  const auto has_key = std::find_if(saved.begin(), saved.end(), [&](const SettingsKey& choice) { return choice.chord == chord; });
  if (has_key != saved.end()) return has_key->id == command;
  // A command with a choice has that key and no other, or none.
  if (std::any_of(saved.begin(), saved.end(), [&](const SettingsKey& choice) { return choice.id == command; })) return false;
  return KeyRuns(resolved, os, chord, command);
}

KeyJudged JudgeKey(const std::string& id, const Value& value, Os os, const std::vector<CommandEntry>& entries) {
  KeyJudged judged;
  if (value.IsTable()) {
    judged.problem = "says more than the command it runs, and a shared key says only that";
    return judged;
  }
  if (!value.IsString()) {
    judged.problem = "does not name a command";
    return judged;
  }
  if (value.string_value().empty()) {
    judged.problem = "turns a key off";
    return judged;
  }
  const ParsedTrigger parsed = ParseKeyTrigger(id, os);
  if (!parsed.trigger) {
    judged.problem = "is not a key on this system: " + Safe(parsed.problem);
    return judged;
  }
  if (parsed.trigger->kind != KeyTriggerKind::kChord) {
    judged.problem = "is a sequence, a held key, a mouse button or a swipe, and only keys that are pressed together are shared";
    return judged;
  }
  // [all] is for all three.
  for (const Os other : {Os::kMac, Os::kLinux, Os::kWindows}) {
    if (const ParsedTrigger there = ParseKeyTrigger(id, other); !there.trigger) {
      judged.problem = "is not a key on every system: " + Safe(there.problem);
      return judged;
    }
  }
  if (FindCommand(value.string_value()) == nullptr && !FindEntry(entries, value.string_value())) {
    judged.problem = "runs " + PrintableCodeText(value.string_value()) + ", which is neither one of Crescent's commands nor a command in the file";
    return judged;
  }
  judged.problem = ProgramReason(CheckCommandId(value.string_value(), entries));
  judged.chord = parsed.trigger->strokes.front();
  judged.command = value.string_value();
  return judged;
}

BundleView ViewOfKey(const std::string& id, const KeyJudged& judged, const std::vector<CommandEntry>& entries, Os os) {
  BundleView view;
  view.kind = KindText(BundleKind::kKey);
  view.name = Exact(judged.chord ? KeyChordText(*judged.chord, os) : id);
  std::string what = judged.command;
  if (const CommandEntry* entry = FindEntry(entries, judged.command)) what += " (" + entry->title + ")";
  else if (const CommandInfo* command = FindCommand(judged.command)) what += " (" + std::string(command->description) + ")";
  view.facts.push_back(view.name + " runs " + Exact(what));
  std::string line;
  if (Serialize(Value::MakeString(judged.command), &line)) view.files = Show({{kKeybindingsFileName, FormatKey(id) + " = " + line}}, true);
  return view;
}

}  // namespace crescent::config::bundle_internal
