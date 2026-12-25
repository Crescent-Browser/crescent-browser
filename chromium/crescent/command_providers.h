// Copyright 2026 Crescent Authors. MIT License.
// The rows of a provider entry of commands.jsonc (docs/plans/v0.2/files-and-rules.md, "Command-bar providers"; PR 3.6). A provider runs the person's own program with
// what is typed after the entry's alias, and the command bar lists the rows it prints. Which provider the typed text asks is CommandProviderAsked
// (command_file_entries.h); what Return does with a row is PlanCommandEntryRun there and command_actions.h.
//
// CommandProviders, one for the browser, asks the program:
//   * the program starts 150 ms after the last change of the query, and not while an input method is composing text;
//   * a new query of a field cancels the one that field had asked and the run in progress for it, and a late answer is dropped. Each field's query is its own, also when two
//     ask the same. The runner runs one at a time for each provider and keeps one waiting, so while one field's query runs, a newer query of any field for that provider
//     replaces the one waiting, and the field whose query was replaced shows "no answer";
//   * an answer is remembered for `cache_seconds` (config::ProviderCache), in memory only, by the entry's id and content and the exact query. A change of commands.jsonc
//     or local/paths.toml drops every answer. An answer asked for in a private or guest window is not remembered;
//   * the program is filled, with the places as they are when it starts, and checked as a `run` is (config::FillRunArguments), started by ScriptRunner as ScriptKind::kProvider (one run for each provider, two in all),
//     and its output read by config::ParseProviderRows.
// It starts nothing while programs cannot run (Run my programs off, or a system programs do not run on).
//
// ProviderSession is what one bar's field has asked and what it shows for it: "<title>: searching…", the rows, or "<title>: no answer".
//
// The program runner and the clock are behind CommandProvidersPlatform, so command_providers_smoke.cc fakes both. All of it runs on the UI thread.
#ifndef CRESCENT_COMMAND_PROVIDERS_H_
#define CRESCENT_COMMAND_PROVIDERS_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "crescent/command_bar_rank.h"
#include "crescent/script_runner.h"
#include "url/gurl.h"
#include <native/core/config/commands_map.h>
#include <native/core/config/menus_map.h>
#include <native/core/config/provider_cache.h>
#include <native/core/config/provider_rows.h>

namespace crescent {

struct CommandMatchOptions;  // command_file_entries.h

// How long after the last change of the query the program starts.
inline constexpr base::TimeDelta kProviderDebounce = base::Milliseconds(150);

// What a provider has for one query.
struct ProviderAnswer {
  enum class State {
    kNone,       // nothing is asked: no such provider, or programs cannot run
    kSearching,  // the program has not answered yet
    kRows,       // its rows (there may be none)
    kNoAnswer,   // it failed, took too long, or could not be started
  };
  State state = State::kNone;
  std::vector<config::ProviderRow> rows;
  uint64_t ticket = 0;  // while kSearching: the number CommandProviders::Cancel takes
  std::string why = std::string();  // with kNoAnswer: what the person has to put right (a secret that is not set), else empty
};

// What the providers need of the browser. The real one is in command_providers.cc.
class CommandProvidersPlatform {
 public:
  virtual ~CommandProvidersPlatform() = default;
  // The entry of commands.jsonc with this id as it is now, or null.
  virtual const config::CommandEntry* FindEntry(const std::string& id) = 0;
  // Why programs cannot run now (config::ProgramStartRefusal), or empty.
  virtual std::string ProgramsRefusal() = 0;
  // Where `file`, which declares a program (config::CommandFileOf), is: in the config folder. Empty when there is none.
  virtual base::FilePath DeclaredIn(const std::string& file) = 0;
  // ScriptRunner::Run and ScriptRunner::Cancel. `done` is not run before Run returns.
  virtual uint64_t Run(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) = 0;
  virtual void Cancel(uint64_t run) = 0;
  // The clock, and a task run after `delay` on this sequence.
  virtual base::TimeTicks Now() = 0;
  virtual void After(base::TimeDelta delay, base::OnceClosure task) = 0;
};

// What the asking window gives with a query.
struct ProviderContext {
  // What the program's path is filled with, read when the program starts (local/paths.toml may change while the query waits). Null: no places.
  base::RepeatingCallback<config::CommandContext()> places;
  bool private_window = false;    // a private or guest window: its answers are not remembered
  // Whether an input method is composing text in the field now: no program starts while it is. Null: never.
  base::RepeatingCallback<bool()> composing;
};

class CommandProviders {
 public:
  // The browser's one. Tests make their own.
  static CommandProviders& Get();
  explicit CommandProviders(std::unique_ptr<CommandProvidersPlatform> platform);
  CommandProviders(const CommandProviders&) = delete;
  CommandProviders& operator=(const CommandProviders&) = delete;
  ~CommandProviders();

  // Asks the provider `entry_id` for `query`. Returns what can be shown now: the remembered rows, kSearching, or kNone when nothing is asked. After kSearching, `done` is
  // run once with the answer, unless Cancel with the answer's ticket comes first (or the entry changes before the program starts, when the asker asks again).
  ProviderAnswer Query(const std::string& entry_id, const std::string& query, ProviderContext context, base::OnceCallback<void(ProviderAnswer)> done);
  // Drops the query with this ticket, if it has not been answered: its program is cancelled and its `done` is not run. No other query is touched.
  void Cancel(uint64_t ticket);
  // commands.jsonc or local/paths.toml changed: every remembered answer is dropped.
  void FileChanged();
  // The secret `name` was added, replaced or removed, or (empty) any of them may have been: every remembered answer is dropped, and a program that runs for an entry that
  // names it is stopped and asked again. Rows that a bar shows already stay until its text changes.
  void SecretChanged(const std::string& name);

  size_t cached_for_testing() const { return cache_.Size(); }

 private:
  // One query that waits for its time or for its program.
  struct Flight {
    Flight();
    Flight(Flight&&);
    Flight& operator=(Flight&&);
    ~Flight();
    std::string entry_id;
    std::string content;  // config::ProviderCacheContent of the entry that was asked
    std::string query;
    uint64_t run = 0;  // 0 until the program is asked for
    int attempt = 0;   // goes up when its program is asked again: what an earlier one says is not used
    uint64_t epoch = 0;  // taken with the places, when the program starts
    std::optional<uint64_t> secrets;  // for an entry that names secrets: SecretsGeneration() at that moment
    int cache_seconds = 0;
    config::ProviderRowLimits limits;
    ProviderContext context;
    base::OnceCallback<void(ProviderAnswer)> done;
  };

  int64_t NowMs();
  void Send(uint64_t ticket);
  void Ended(uint64_t ticket, int attempt, ScriptResult result);
  // The program of this query is asked again; what the one before says is not used.
  void Again(uint64_t ticket, Flight& flight);
  void Finish(uint64_t ticket, ProviderAnswer answer);

  std::unique_ptr<CommandProvidersPlatform> platform_;
  std::map<uint64_t, Flight> flights_;  // by ticket
  config::ProviderCache cache_;
  uint64_t cache_secrets_;  // SecretsGeneration() when the cache was last emptied: with another number nothing in it is given, also before SecretChanged is told
  uint64_t last_ticket_ = 0;
  uint64_t epoch_ = 0;  // moves at each FileChanged and SecretChanged: a program started before it is not remembered
  base::CallbackListSubscription files_subscription_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<CommandProviders> weak_{this};
};

// One row the bar shows for the provider its field asks.
struct ProviderBarRow {
  std::u16string title;     // the row's label, or "<title>: searching…" and "<title>: no answer"
  std::u16string subtitle;  // the program's own third field
  GURL address;             // the row's value when it is a web address and Return opens it (no open, run or steps): the row's detail shows it
  int score = 0;
  bool runnable = false;         // false: Return does nothing
  config::ProviderChoice choice;  // when runnable
};

class ProviderSession {
 public:
  explicit ProviderSession(CommandProviders* providers);
  ProviderSession(const ProviderSession&) = delete;
  ProviderSession& operator=(const ProviderSession&) = delete;
  ~ProviderSession();

  // What the bar does at each change of its field, of commands.jsonc and of menus.toml: asks the provider `typed` names on `page` (CommandProviderAsked; `page` as
  // CommandPageURL gives it), with the title `menus` gives it, or drops the query when the text names none.
  void Ask(const std::vector<config::CommandEntry>& entries, std::u16string_view typed, const GURL& page, const config::MenusResolved* menus,
           const CommandMatchOptions& options, ProviderContext context, base::RepeatingClosure changed);
  // The provider the field's text asks now (null: none), its title as the bar shows it, and the query. It is asked only when the entry, a place it names or the query is not
  // what is asked already. `changed` is run when a later answer to it comes in.
  void Update(const config::CommandEntry* entry, const std::u16string& title, const std::u16string& query, ProviderContext context, base::RepeatingClosure changed);
  // The bar is closing: the query is dropped.
  void Reset();

  // What the bar lists for the provider, in order.
  std::vector<ProviderBarRow> Rows() const;
  // The entry asked; empty when none is.
  const std::string& entry_id() const { return id_; }

 private:
  void Answered(uint64_t generation, base::RepeatingClosure changed, ProviderAnswer answer);

  raw_ptr<CommandProviders> providers_;
  std::string id_;
  std::string content_;  // config::ProviderCacheContent of the entry, and where the places it names are
  std::u16string title_;
  std::u16string query_;
  bool opens_value_ = false;  // the entry has no open, run or steps: Return opens a row's value
  ProviderAnswer answer_;
  uint64_t generation_ = 0;  // moves at each new query and at Reset: an answer to an older one is dropped
  base::WeakPtrFactory<ProviderSession> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_COMMAND_PROVIDERS_H_
