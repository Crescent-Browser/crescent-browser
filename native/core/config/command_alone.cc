// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/command_alone.h"

#include <algorithm>
#include <utility>

#include "native/core/config/bundle_internal.h"
#include "native/core/config/code_item.h"
#include "native/core/config/command_bar_words.h"
#include "native/core/config/links_map.h"
#include "native/core/config/program_check.h"

namespace crescent::config {

namespace {

const Value* Member(const Value& value, std::string_view key) { return value.IsTable() ? value.Find(key) : nullptr; }

bool OpensPath(const Value& holder) {
  const Value* const open = Member(holder, "open");
  return open && Member(*open, "path");
}
const Value* StepsOf(const Value& value) {
  const Value* const steps = Member(value, "steps");
  return steps && steps->IsArray() ? steps : nullptr;
}

// What the entry says of itself that keeps it here, whether or not the reader takes the rest.
CommandVerdict AsWritten(const Value& value) {
  bool program = OpensPath(value), mode = false, own = false;
  for (const char* const key : {"run", "provider", "secrets", "timeout"}) program = program || Member(value, key);
  const Value* const steps = StepsOf(value);
  for (size_t i = 0; steps && i < steps->size(); ++i) {
    const Value& step = steps->item(i);
    program = program || Member(step, "run") || OpensPath(step);
    mode = mode || Member(step, "mode");
    const Value* const command = step.IsTable() ? step.Find("command") : &step;
    if (!command || !command->IsString()) continue;
    const std::string_view id = TrimTitleText(command->string_value());
    own = own || id.starts_with("user.") || id.starts_with("crescent.");
  }
  if (program) return CommandVerdict::kProgram;
  if (own) return CommandVerdict::kOwnCommand;
  return mode ? CommandVerdict::kStays : CommandVerdict::kOk;
}

std::string Listed(const std::vector<std::string>& items) {
  std::string all;
  for (const std::string& item : items) all += (all.empty() ? "" : ", ") + ExactCodeText(item);
  return all;
}

// Without `in`: a new tab, and Cmd and Shift choose another place, as in the command bar. An entry with `url` does the very same.
constexpr char kWhereByDefault[] = " where a typed page opens";

std::string OpenText(const OpenSpec& open) {
  std::string text = "opens " + ExactCodeText(open.url.empty() ? open.path : open.url);
  if (!open.in_set) {
    if (open.path.empty()) text += kWhereByDefault;
  } else {
    switch (open.in) {
      case OpenIn::kTab: text += " in a new tab"; break;
      case OpenIn::kBackground: text += " in a tab in the background"; break;
      case OpenIn::kSplit: text += " in a split"; break;
      case OpenIn::kWindow: text += " in a new window"; break;
    }
  }
  if (!open.space.empty()) text += ", in the Space " + ExactCodeText(open.space);
  return text;
}

std::string StepText(const CommandStep& step) {
  switch (step.kind) {
    case StepKind::kCommand: return "runs " + ExactCodeText(step.command);
    case StepKind::kOpen: return OpenText(step.open);
    case StepKind::kWait: return "waits " + std::to_string(step.wait_ms) + " milliseconds";
    case StepKind::kRun: return "runs a program";
    case StepKind::kMode: return "turns a mode on or off";
  }
  return std::string();
}

std::string Sentence(std::string text) {
  if (!text.empty() && text.front() >= 'a' && text.front() <= 'z') text.front() = static_cast<char>(text.front() - 'a' + 'A');
  return text;
}

}  // namespace

CommandAlone::CommandAlone() = default;
CommandAlone::CommandAlone(const CommandAlone&) = default;
CommandAlone::CommandAlone(CommandAlone&&) noexcept = default;
CommandAlone& CommandAlone::operator=(const CommandAlone&) = default;
CommandAlone& CommandAlone::operator=(CommandAlone&&) noexcept = default;
CommandAlone::~CommandAlone() = default;

CommandAlone JudgeCommandAlone(const std::string& id, const Value& value, const SiteNormalizer& normalizer) {
  CommandAlone alone;
  const bundle_internal::CommandsJudged judged = bundle_internal::JudgeCommands({{id, value}}, normalizer, /*context=*/nullptr);
  if (const CommandEntry* const entry = bundle_internal::FindEntry(judged.entries, id)) alone.entry = *entry;
  alone.verdict = AsWritten(value);
  if (alone.verdict != CommandVerdict::kOk || judged.problems.front().empty()) return alone;
  // A shared file refuses it. The rest is only which of the reasons it is.
  alone.verdict = CommandVerdict::kMistake;
  if (!bundle_internal::StepNames(value).empty()) {
    alone.verdict = CommandVerdict::kUnknownCommand;
  } else if (alone.entry) {
    const ProgramFinding finding = CheckCommandId(id, judged.entries);
    const std::vector<std::string> addresses = bundle_internal::AddressesOf(*alone.entry);
    if (finding.answer == ProgramAnswer::kProgram) {
      alone.verdict = CommandVerdict::kProgram;
    } else if (MayStartProgram(finding)) {
      alone.verdict = CommandVerdict::kStays;
    } else if (!std::all_of(addresses.begin(), addresses.end(), &bundle_internal::HasPlainHost)) {
      alone.verdict = CommandVerdict::kHost;
    } else if (std::any_of(alone.entry->aliases.begin(), alone.entry->aliases.end(), &bundle_internal::MayBeAnAddress)) {
      alone.verdict = CommandVerdict::kWord;
    }
  }
  return alone;
}

bool NamesHomeFolder(std::string_view text, const std::vector<std::string>& homes) { return bundle_internal::HoldsHomePath(text, homes); }

CommandWord TakenWord(const CommandEntry& entry, const std::optional<std::vector<std::string>>& search_keywords, const std::vector<CommandEntry>& commands, const std::vector<MenuWord>& menu_words, const WordFold& fold) {
  const auto same = [&fold](std::string_view a, std::string_view b) { return fold(a) == fold(b); };
  const auto has = [&same](const std::vector<std::string>& words, const std::string& word) { return std::any_of(words.begin(), words.end(), [&](const std::string& one) { return same(one, word); }); };
  const CommandEntry* const mine = bundle_internal::FindEntry(commands, entry.id);
  for (const std::string& word : entry.aliases) {
    // What this command answers to here already is its own, by its entry or by menus.toml, whatever else has the word.
    if (mine && has(mine->aliases, word)) continue;
    if (std::any_of(menu_words.begin(), menu_words.end(), [&](const MenuWord& menu) { return menu.command == entry.id && same(menu.word, word); })) continue;
    if (!search_keywords) return {CommandWord::Taken::kNotKnown, word};
    if (has(*search_keywords, word)) return {CommandWord::Taken::kSearch, word};
    bool other = std::any_of(menu_words.begin(), menu_words.end(), [&](const MenuWord& menu) { return same(menu.word, word); });
    for (const CommandBarWords& row : kCommandBarWords) {
      for (const std::u16string_view one : row.words) other = other || same(std::string(one.begin(), one.end()), word);
    }
    for (const CommandEntry& command : commands) other = other || (command.id != entry.id && has(command.aliases, word));
    if (other) return {CommandWord::Taken::kOther, word};
  }
  return CommandWord();
}

bool NamesCommand(const Value& keybindings, std::string_view id) {
  if (keybindings.IsString()) return TrimTitleText(keybindings.string_value()) == id;
  if (!keybindings.IsTable() && !keybindings.IsArray()) return false;
  for (size_t i = 0; i < keybindings.size(); ++i) {
    if (NamesCommand(keybindings.item(i), id)) return true;
  }
  return false;
}

LocalCommand LocalCommandHere(const Value* local, const std::vector<CommandEntry>& in_use, std::string_view id) {
  for (const CommandEntry& entry : in_use) {
    if (entry.id == id) return entry.local ? LocalCommand::kUsed : LocalCommand::kNone;
  }
  const Value* const list = local && local->IsTable() ? local->Find("commands") : nullptr;
  for (size_t i = 0; list && list->IsArray() && i < list->size(); ++i) {
    const Value* const own = list->item(i).IsTable() ? list->item(i).Find("id") : nullptr;
    if (own && own->IsString() && own->string_value() == id) return LocalCommand::kNotUsed;
  }
  return LocalCommand::kNone;
}

std::vector<std::string> CommandLines(const CommandEntry& entry) {
  std::vector<std::string> lines = {"Called " + ExactCodeText(entry.title)};
  if (entry.kind == CommandKind::kUrl) lines.push_back("Opens " + ExactCodeText(entry.url) + kWhereByDefault);
  if (entry.kind == CommandKind::kOpen) lines.push_back(Sentence(OpenText(entry.open)));
  size_t number = 0;
  for (const CommandStep& step : entry.steps) lines.push_back("Step " + std::to_string(++number) + " " + StepText(step) + (step.optional ? " (goes on when it cannot)" : ""));
  if (entry.kind == CommandKind::kRun || entry.kind == CommandKind::kProvider) lines.push_back("Runs a program");
  if (entry.uses_query) lines.push_back("What you type goes where {query} is");
  if (entry.uses_page) lines.push_back("The address of the page you are on goes where {url} or {host} is");
  if (entry.uses_title) lines.push_back("The title of the page you are on goes where {title} is");
  if (!entry.aliases.empty()) lines.push_back("Answers to " + Listed(entry.aliases));
  if (!entry.sites.empty()) lines.push_back("Only offered on " + Listed(entry.sites));
  if (entry.notify == CommandNotify::kAlways) lines.push_back("Always says when it is done");
  if (entry.notify == CommandNotify::kNever) lines.push_back("Does not say when it fails");
  return lines;
}

}  // namespace crescent::config
