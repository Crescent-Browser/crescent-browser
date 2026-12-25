// Copyright 2026 Crescent Authors. MIT License.
// One command of commands.jsonc judged by itself, as entry sync needs it (docs/plans/v0.2/step-9.md, section 1.1): whether it may leave this computer or be taken from another one, which
// of its words are taken here, and what a person sees of it before they agree. The rules are the ones of a shared file (bundle.h).
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/toml.h"

namespace crescent::config {

enum class CommandVerdict {
  kOk,
  kMistake,         // the reader refuses it
  kProgram,         // starts a program, or opens a file or an app; also `secrets` and `timeout`, which only a program has
  kStays,           // a step that turns a mode on or off, or of which nobody can say what it starts
  kOwnCommand,      // a step names an entry of commands.jsonc: "user." or "crescent."
  kUnknownCommand,  // a step names what is no command
  kHost,            // an address whose site is not in plain letters
  kWord,            // an alias with a dot, a slash or a colon
};
struct CommandAlone {
  CommandAlone();
  CommandAlone(const CommandAlone&);
  CommandAlone(CommandAlone&&) noexcept;
  CommandAlone& operator=(const CommandAlone&);
  CommandAlone& operator=(CommandAlone&&) noexcept;
  ~CommandAlone();

  CommandVerdict verdict = CommandVerdict::kMistake;
  std::optional<CommandEntry> entry;  // as the reader reads it alone; none when it does not
};
// `value`: the entry without its `id`. `id` starts with "user.".
CommandAlone JudgeCommandAlone(const std::string& id, const Value& value, const SiteNormalizer& normalizer);

// Whether a text holds the path of one of these home folders, also in the escapes of an address or of JSON. A path that is not there, or is too short to mean anything, is passed over.
bool NamesHomeFolder(std::string_view text, const std::vector<std::string>& homes);

// Which alias of `entry` does something else in the command bar here, the first one. An alias that the command of this id has here already is its own.
struct CommandWord {
  enum class Taken {
    kNo,
    kSearch,    // the word of a search engine
    kOther,     // of a row of Crescent's own, another command or a menu entry
    kNotKnown,  // the words of the search engines are not known
  };
  Taken taken = Taken::kNo;
  std::string word;
  bool operator==(const CommandWord&) const = default;
};
// A word that a menu entry answers to, and the command it runs (MenuNode::command; empty: a group).
struct MenuWord {
  std::string word, command;
};
// How the command bar makes two words one ("W" and "w"). The browser's knows more letters than FoldName.
using WordFold = std::function<std::string(std::string_view word)>;
// `search_keywords`: of every Profile; none when one of them is not known. `commands`: those in use here. `menu_words`: those of the menu entries here. A word that this command answers to already, by its entry
// here or by a menu entry that runs it, is its own, whatever else has it: that is looked at first.
CommandWord TakenWord(const CommandEntry& entry, const std::optional<std::vector<std::string>>& search_keywords, const std::vector<CommandEntry>& commands, const std::vector<MenuWord>& menu_words, const WordFold& fold);

// Whether a text anywhere in keybindings.toml is this id: a key for a command that is not here yet is a line that does nothing, and will.
bool NamesCommand(const Value& keybindings, std::string_view id);
// What local/commands.jsonc here does with an id.
enum class LocalCommand {
  kNone,     // nothing: no entry of it has the id
  kUsed,     // its entry is the one that is used
  kNotUsed,  // it has an entry with the id that is not used (it has a mistake, or there are too many commands), and that takes the place of the one of commands.jsonc all the same (OverlayCommandLayers)
};
// `local`: the file as it is read, null when there is none. `in_use`: the entries of both files (CommandsResolved::entries).
LocalCommand LocalCommandHere(const Value* local, const std::vector<CommandEntry>& in_use, std::string_view id);

// Everything the command does, a line for each, whole and exact (ExactCodeText): "Called Search", "Opens https://example.com/?q={query}", "What you type goes where {query} is", "Answers to gh".
std::vector<std::string> CommandLines(const CommandEntry& entry);

}  // namespace crescent::config
