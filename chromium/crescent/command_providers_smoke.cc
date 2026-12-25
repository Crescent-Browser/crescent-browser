// Copyright 2026 Crescent Authors. MIT License.
// The rows of a provider entry of commands.jsonc (crescent/command_providers.h), with a fake program runner and a fake clock: no program is started and nothing of the
// person's is read or written.
//
//   * which provider a typed text asks: the alias exactly and a space, `min_chars` (0 and characters outside the basic plane included), the entry's sites, programs that
//     cannot run;
//   * the alias beats a search engine's keyword, and typing part of the title finds one row that runs nothing;
//   * the program starts 150 ms after the last change, not while an input method composes, and a new query cancels the run in progress and drops its late answer;
//   * "searching…", the rows with their scores, "no answer" (a failure, a time limit, too much output), which is not remembered;
//   * two bars' queries are their own; the places are read when the program starts; a query goes with the menus.toml alias that made it;
//   * a row shows its value's address only when Return opens it; the row that says why a provider cannot run leads once its alias and a space are typed;
//   * the cache: a hit, its end after `cache_seconds`, a change of commands.jsonc or local/paths.toml, and nothing remembered from a private window;
//   * a secret that changes: what was remembered goes, and a program that runs for an entry that names it is asked again;
//   * Return on a row: a bare value opens, and {value}, {label} and {query} fill `open`, `run` and `steps`, under the rules a run entry is held to.
// The program's output is read by the core (provider_rows.h) and the cache is the core's (provider_cache.h); ctest holds their limits.
#include <stdio.h>
#include <stdlib.h>

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/i18n/icu_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "crescent/command_actions.h"
#include "crescent/command_file_entries.h"
#include "crescent/command_providers.h"
#include "crescent/secret_source.h"
#include "url/gurl.h"
#include <native/core/config/commands_map.h>
#include <native/core/config/jsonc.h>
#include <native/core/config/loader.h>
#include <native/core/config/menus_map.h>
#include <native/core/config/program_rules.h>
#include <native/core/config/secrets.h>
#include <native/core/config/toml.h>

namespace {

using crescent::CommandActions;
using crescent::CommandActionsHost;
using crescent::CommandEntryMatch;
using crescent::CommandEntryRun;
using crescent::CommandMatchOptions;
using crescent::CommandOpenRequest;
using crescent::CommandPathFacts;
using crescent::CommandProviders;
using crescent::CommandProvidersPlatform;
using crescent::CommandRunRequest;
using crescent::CommandWindowFacts;
using crescent::ProviderBarRow;
using crescent::ProviderContext;
using crescent::ProviderSession;
using crescent::ScriptRequest;
using crescent::ScriptResult;
namespace config = crescent::config;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += (out.empty() ? "" : " | ") + line;
  return out;
}

std::u16string W(const std::string& text) { return base::UTF8ToUTF16(text); }

const char kEntries[] = R"({"commands": [
  {"id": "user.tickets", "title": "Tickets", "aliases": ["t"], "provider": {"run": ["scripts/tickets", "{query}"], "max_rows": 3, "timeout_ms": 700}, "secrets": ["KEY"]},
  {"id": "user.open", "title": "Open", "aliases": ["o"], "provider": {"run": ["scripts/open"]}, "open": "https://e.example/{value}?l={label}&q={query}"},
  {"id": "user.run", "title": "Run", "aliases": ["r"], "provider": {"run": ["scripts/run", "{query}"], "min_chars": 0}, "run": ["scripts/act", "{value}", "{label}", "{query}"]},
  {"id": "user.chain", "title": "Chain", "aliases": ["c"], "provider": {"run": ["scripts/c"], "min_chars": 2},
   "steps": [{"run": ["scripts/first", "{value}"]}, {"open": "https://e.example/{value}/{label}?q={query}"}]},
  {"id": "user.sited", "title": "Sited", "aliases": ["s"], "sites": ["example.com"], "provider": {"run": ["scripts/s"]}},
  {"id": "user.split", "title": "Split", "aliases": ["sp"], "provider": {"run": ["scripts/sp"]}, "open": {"url": "https://e.example/{value}", "in": "split"}},
  {"id": "user.uncached", "title": "Uncached", "aliases": ["u"], "provider": {"run": ["scripts/u"], "cache_seconds": 0}},
  {"id": "user.placed", "title": "Placed", "aliases": ["p"], "provider": {"run": ["{path:tools}/find", "{query}"]}}]})";

std::vector<config::CommandEntry> EntriesOf(const std::string& jsonc) {
  const config::ParseResult parsed = config::ParseJsonc(jsonc);
  Check(parsed.ok, "the test entries parse");
  const config::CommandsResolved resolved = config::ResolveCommands(parsed.value);
  Check(resolved.warnings.empty(), "the test entries are good: " + (resolved.warnings.empty() ? std::string() : resolved.warnings.front()));
  return resolved.entries;
}

config::CommandContext Places() {
  config::CommandContext places;
  places.home = "/srv/home";
  places.downloads = "/srv/home/Downloads";
  places.documents = "/srv/home/Documents";
  places.desktop = "/srv/home/Desktop";
  places.config_folder = "/srv/config";
  places.paths = {{"tools", "/srv/tools"}};
  return places;
}

// ---- A fake runner and clock ----

struct FakeRun {
  uint64_t number = 0;
  ScriptRequest request;
  base::OnceCallback<void(ScriptResult)> done;
};

struct FakeState {
  std::vector<config::CommandEntry> entries = EntriesOf(kEntries);
  std::string refusal;
  config::CommandContext places = Places();  // what the browser would read now
  base::TimeTicks now = base::TimeTicks() + base::Seconds(1000);
  std::multimap<base::TimeTicks, base::OnceClosure> tasks;
  std::vector<FakeRun> runs;
  std::vector<uint64_t> cancelled;

  // Moves the clock by `by`, running what comes due, in order.
  void Advance(base::TimeDelta by) {
    const base::TimeTicks until = now + by;
    while (!tasks.empty() && tasks.begin()->first <= until) {
      now = tasks.begin()->first;
      base::OnceClosure task = std::move(tasks.begin()->second);
      tasks.erase(tasks.begin());
      std::move(task).Run();
    }
    now = until;
  }
  // Ends run `at` as the runner would: it printed `out` and left with `code`.
  void Answer(size_t at, const std::string& out, int code = 0, config::HookRun::Outcome outcome = config::HookRun::Outcome::kExited, bool over_limit = false) {
    if (at >= runs.size() || !runs[at].done) {
      Check(false, "there is a run " + base::NumberToString(at) + " to answer");
      return;
    }
    ScriptResult result;
    result.started = true;
    result.run.outcome = outcome;
    result.run.code = code;
    result.out = out;
    result.over_limit = over_limit;
    std::move(runs[at].done).Run(std::move(result));
  }
  std::string Argv(size_t at) const {
    std::string line;
    if (at < runs.size()) {
      for (const std::string& argument : runs[at].request.argv) line += (line.empty() ? "" : " ") + argument;
    }
    return line;
  }
};

class FakePlatform final : public CommandProvidersPlatform {
 public:
  explicit FakePlatform(std::shared_ptr<FakeState> state) : state_(std::move(state)) {}
  const config::CommandEntry* FindEntry(const std::string& id) override {
    for (const config::CommandEntry& entry : state_->entries) {
      if (entry.id == id) return &entry;
    }
    return nullptr;
  }
  std::string ProgramsRefusal() override { return state_->refusal; }
  base::FilePath DeclaredIn(const std::string& file) override { return base::FilePath(FILE_PATH_LITERAL("/srv/config")).AppendASCII(file); }
  uint64_t Run(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) override {
    state_->runs.push_back({state_->runs.size() + 1, std::move(request), std::move(done)});
    return state_->runs.back().number;
  }
  void Cancel(uint64_t run) override { state_->cancelled.push_back(run); }
  base::TimeTicks Now() override { return state_->now; }
  void After(base::TimeDelta delay, base::OnceClosure task) override { state_->tasks.emplace(state_->now + delay, std::move(task)); }

 private:
  std::shared_ptr<FakeState> state_;
};

// One bar's field: what command_bar.cc does with the typed text.
struct Field {
  std::shared_ptr<FakeState> state = std::make_shared<FakeState>();
  CommandProviders providers{std::make_unique<FakePlatform>(state)};
  ProviderSession session{&providers};
  config::MenusResolved menus;
  GURL page{"https://example.com/p"};
  bool private_window = false;
  std::shared_ptr<bool> composing = std::make_shared<bool>(false);
  int changed = 0;

  CommandMatchOptions Options() const {
    CommandMatchOptions options;
    options.off_the_record = private_window;
    options.provider_rows = true;
    options.wait_text = [refusal = state->refusal, entries = &state->entries, places = state->places](const config::CommandEntry& entry) {
      return crescent::CommandEntryWaitText(entry, *entries, refusal, places);
    };
    return options;
  }
  // What command_bar.cc does at a change of the field or of menus.toml.
  void Ask(ProviderSession& asked_by, const std::string& typed) {
    ProviderContext context;
    context.places = base::BindLambdaForTesting([known = state] { return known->places; });
    context.private_window = private_window;
    context.composing = base::BindLambdaForTesting([flag = composing] { return *flag; });
    asked_by.Ask(state->entries, W(typed), crescent::CommandPageURL(page), &menus, Options(), std::move(context), base::BindLambdaForTesting([this] { ++changed; }));
  }
  void Type(const std::string& typed) { Ask(session, typed); }
  // The rows, as "title", or "title>address" where the row has one, and "(off)" where Return does nothing.
  std::string Shown() const { return Shown(session); }
  static std::string Shown(const ProviderSession& asked_by) {
    std::vector<std::string> lines;
    for (const ProviderBarRow& row : asked_by.Rows()) {
      std::string line = base::UTF16ToUTF8(row.title);
      if (row.address.is_valid()) line += ">" + row.address.spec();
      if (!row.runnable) line += " (off)";
      lines.push_back(line);
    }
    return Joined(lines);
  }
  std::vector<CommandEntryMatch> EntryRows(const std::string& typed) const {
    return crescent::MatchCommandEntries(state->entries, W(typed), crescent::CommandPageURL(page), false, &menus, std::string_view(), Options());
  }
};

config::MenusResolved Menus(const std::string& toml, const std::vector<config::CommandEntry>& entries) {
  const config::ParseResult parsed = config::Parse(toml);
  Check(parsed.ok, "the test menu parses");
  std::vector<std::string> runs;
  std::vector<std::string> waits;
  for (const config::CommandEntry& entry : entries) (config::CommandRunsFromKey(entry) ? runs : waits).push_back(entry.id);
  config::MenusResolved menus = config::ResolveMenus(parsed.value, runs, waits);
  Check(menus.warnings.empty(), "the test menu is good: " + (menus.warnings.empty() ? std::string() : menus.warnings.front()));
  return menus;
}

const base::TimeDelta kMoment = base::Milliseconds(150);

// ---- What is asked ----

void WhichProviderTheTextAsks() {
  Field field;
  const auto asked = [&field](const std::string& typed) {
    std::u16string query;
    const config::CommandEntry* entry = crescent::CommandProviderAsked(field.state->entries, W(typed), crescent::CommandPageURL(field.page), nullptr, field.Options(), &query);
    return entry ? entry->id + ":" + base::UTF16ToUTF8(query) : std::string();
  };
  Check(asked("t login bug") == "user.tickets:login bug", "the alias, a space and text: " + asked("t login bug"));
  Check(asked("  T  login  ") == "user.tickets:login", "in any case, without the spaces around the text: " + asked("  T  login  "));
  Check(asked("t").empty() && asked("tlogin").empty() && asked("ti login").empty() && asked("login t").empty(), "the alias exactly, first, and a space: nothing else");
  Check(asked("t ").empty() && asked("t a") == "user.tickets:a", "one character by default");
  Check(asked("c a").empty() && asked("c ab") == "user.chain:ab", "min_chars 2");
  // U+1F600 is two units of UTF-16 and one character.
  Check(asked("c \xF0\x9F\x98\x80").empty() && asked("c \xF0\x9F\x98\x80\xF0\x9F\x98\x80") != "", "a character outside the basic plane counts once");
  Check(asked("r ") == "user.run:" && asked("r").empty(), "min_chars 0: the alias and a space are enough");
  Check(asked("s x") == "user.sited:x", "a sited provider on its site");
  field.page = GURL("https://other.example/");
  Check(asked("s x").empty() && field.EntryRows("s x").empty(), "and nothing of it elsewhere");

  // The alias is the entry's everywhere, so it beats a search engine's keyword.
  Check(crescent::CommandEntriesHaveAlias(field.state->entries, u"t") && crescent::CommandEntriesHaveAlias(field.state->entries, u"SP"), "a provider's alias beats an engine's keyword");
  Check(!crescent::CommandEntriesHaveAlias(field.state->entries, u"tickets"), "its title is no alias");

  // Its own row: by title or alias, and only while the program's rows are not asked for.
  std::vector<CommandEntryMatch> rows = field.EntryRows("tick");
  Check(rows.size() == 1 && rows[0].id == "user.tickets" && !rows[0].runnable && rows[0].title == u"Tickets: type what to search", "typing part of the title finds one row that runs nothing");
  rows = field.EntryRows("c a");
  Check(rows.size() == 1 && rows[0].id == "user.chain" && !rows[0].runnable && rows[0].score == crescent::kCommandBarAliasScore, "with too little text it says what to type, and does not lead");
  Check(field.EntryRows("t login").empty(), "with enough text its own row gives way to the program's");
  CommandMatchOptions none = field.Options();
  none.provider_rows = false;
  Check(crescent::MatchCommandEntries(field.state->entries, u"t login", GURL(), false, nullptr, std::string_view(), none).size() == 1,
        "where the bar shows no provider rows, the entry keeps its row");
  Check(!crescent::CommandEntryListRow(field.state->entries[0], GURL()).has_value(), "no row of a menu group runs a provider");
}

void ProgramsThatCannotRun() {
  Field field;
  field.state->refusal = config::kProgramsSwitchMessage;
  field.Type("t login");
  field.state->Advance(base::Seconds(1));
  Check(field.Shown().empty() && field.state->runs.empty() && field.state->tasks.empty(), "with Run my programs off nothing is asked and nothing starts: " + field.Shown());
  const std::vector<CommandEntryMatch> rows = field.EntryRows("t login");
  Check(rows.size() == 1 && !rows[0].runnable && rows[0].title == u"Tickets: turn on Run my programs", "and the entry's row says why");
  // Asked directly, the answer is the same: nothing, not even what was remembered.
  field.state->refusal.clear();
  field.Type("t login");
  field.state->Advance(kMoment);
  field.state->Answer(0, "A\thttps://a.example/\n");
  field.Type("");
  field.state->refusal = config::kProgramsSwitchMessage;
  const crescent::ProviderAnswer answer = field.providers.Query("user.tickets", "login", ProviderContext(), base::DoNothing());
  Check(answer.state == crescent::ProviderAnswer::State::kNone && answer.rows.empty(), "no remembered rows while programs cannot run");
}

// A provider of local/commands.jsonc is held to that file's owner check, and not to the shared one's.
void AProviderOfLocalCommandsIsDeclaredThere() {
  Field field;
  for (config::CommandEntry& entry : field.state->entries) entry.local = entry.id == "user.tickets";
  field.Type("t login");
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 1 && field.state->runs[0].request.declared_in == base::FilePath(FILE_PATH_LITERAL("/srv/config")).AppendASCII(config::kLocalCommandsFileName),
        "its program is declared in local/commands.jsonc");
  // The same words in the other file while the bar is open: neither the answer it waits for nor the rows it has are the new entry's.
  const auto declare = [&field](bool local) {
    for (config::CommandEntry& entry : field.state->entries) {
      if (entry.id == "user.tickets") entry.local = local;
    }
    field.providers.FileChanged();
    field.Type("t login");
  };
  declare(false);
  Check(field.state->cancelled.size() == 1, "the run of the other file's entry is ended");
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 2 && field.state->runs[1].request.declared_in == base::FilePath(FILE_PATH_LITERAL("/srv/config")).AppendASCII(config::kCommandsFileName),
        "and the program is asked again, as the shared file declares it");
  if (field.state->runs.size() != 2) return;
  field.state->Answer(1, "A\thttps://a.example/\n");
  Check(field.Shown() == "A>https://a.example/", "its rows: " + field.Shown());
  declare(true);
  Check(field.Shown() == "Tickets: searching\xE2\x80\xA6 (off)", "which go when the file that declares it is another: " + field.Shown());
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 3, "and it is asked again");
}

// ---- Time, cancel and what is shown ----

void TheProgramStartsAfterAPauseAndALateAnswerIsDropped() {
  Field field;
  field.Type("t a");
  Check(field.Shown() == "Tickets: searching\xE2\x80\xA6 (off)", "at once one row says it is searching, and Return does nothing on it: " + field.Shown());
  Check(field.session.Rows()[0].score == crescent::kCommandBarProviderScore, "it has the score of the first row");
  field.state->Advance(base::Milliseconds(100));
  field.Type("t ab");
  field.state->Advance(base::Milliseconds(100));
  Check(field.state->runs.empty(), "nothing starts while typing goes on");
  field.Type("t ab ");  // a space at the end is the same query
  field.state->Advance(base::Milliseconds(50));
  Check(field.state->runs.size() == 1 && field.state->Argv(0) == "scripts/tickets ab", "150 ms after the last change the program is asked, once: " + field.state->Argv(0));
  if (field.state->runs.size() != 1) return;
  const ScriptRequest& request = field.state->runs[0].request;
  Check(request.kind == crescent::ScriptKind::kProvider && request.id == "user.tickets" && request.timeout == base::Milliseconds(700) &&
            request.declared_in == base::FilePath(FILE_PATH_LITERAL("/srv/config")).AppendASCII(config::kCommandsFileName),
        "as a provider, under its id, with its time limit and the file that declares it");
  Check(request.secrets == std::vector<std::string>{"KEY"}, "and the names of its secrets");
  field.Type("t ab");
  field.state->Advance(base::Seconds(1));
  Check(field.state->runs.size() == 1 && field.state->cancelled.empty(), "the same text again asks nothing and cancels nothing");

  field.Type("t abc");
  Check(field.state->cancelled == std::vector<uint64_t>{1}, "a new query cancels the run in progress");
  field.state->Answer(0, "Old\thttps://old.example/\n");
  Check(field.changed == 0 && field.Shown() == "Tickets: searching\xE2\x80\xA6 (off)", "a late answer to the older query is dropped: " + field.Shown());
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 2 && field.state->Argv(1) == "scripts/tickets abc", "and the new one is asked");
  field.state->Answer(1, "First\thttps://a.example/1\tDone\nSecond\tENG-2\nThird\thttps://a.example/3\nFourth\thttps://a.example/4\n");
  // Tickets has no Return action, so a value that is no address is no row; at most three rows.
  Check(field.changed == 1 && field.Shown() == "First>https://a.example/1 | Third>https://a.example/3 | Fourth>https://a.example/4", "the rows, in the program's order: " + field.Shown());
  const std::vector<ProviderBarRow> rows = field.session.Rows();
  if (rows.size() == 3) {
    Check(rows[0].score == crescent::kCommandBarNameStartScore + 100 && rows[1].score == rows[0].score - 1 && rows[2].score == rows[0].score - 2, "row i scores the first less i");
    Check(rows[0].subtitle == u"Done" && rows[0].choice.value == "https://a.example/1" && rows[0].choice.label == "First" && rows[0].choice.query == "abc", "with its subtitle, value, label and query");
    // Against the bar's own results, an autocomplete match that claims more than any row among them.
    std::vector<int> scores = {crescent::CommandBarScoreBelowProvider(100000, rows.size()), crescent::CommandBarScoreBelowProvider(1300, rows.size())};
    for (const ProviderBarRow& row : rows) scores.push_back(row.score);
    Check(crescent::CommandBarMergeOrder(scores, 8) == std::vector<size_t>{2, 3, 4, 0, 1}, "the provider's rows lead the autocomplete results, in its order");
  }
  Check(field.state->runs.size() == 2, "the answer started nothing more");
}

void NothingStartsWhileAnInputMethodComposes() {
  Field field;
  *field.composing = true;
  field.Type("t ni");
  field.state->Advance(base::Seconds(2));
  Check(field.state->runs.empty() && field.Shown() == "Tickets: searching\xE2\x80\xA6 (off)", "no program while composing");
  *field.composing = false;
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 1 && field.state->Argv(0) == "scripts/tickets ni", "and it starts once composing is over");
}

void FailuresSayNoAnswer() {
  const std::string none = "Tickets: no answer (off)";
  struct Case {
    const char* what;
    int code;
    config::HookRun::Outcome outcome;
    bool over_limit;
  };
  for (const Case& c : {Case{"an exit code", 1, config::HookRun::Outcome::kExited, false}, Case{"a time limit", 0, config::HookRun::Outcome::kTimedOut, false},
                        Case{"too much output", 0, config::HookRun::Outcome::kExited, true}}) {
    Field field;
    field.Type("t a");
    field.state->Advance(kMoment);
    field.state->Answer(0, "A\thttps://a.example/\n", c.code, c.outcome, c.over_limit);
    Check(field.Shown() == none && field.changed == 1, std::string(c.what) + ": no answer: " + field.Shown());
    Check(field.providers.cached_for_testing() == 0, "a failure is not remembered");
    field.Type("t ab");
    field.state->Advance(kMoment);
    Check(field.state->runs.size() == 2, "and the next query is asked");
  }
  // A secret that is not set is for the person to put right: the row says it.
  {
    Field asking;
    asking.Type("t a");
    asking.state->Advance(kMoment);
    if (asking.state->runs.size() == 1) {
      ScriptResult result;
      result.skipped = config::MissingSecretsText({"KEY"});
      result.wants_secret = true;
      std::move(asking.state->runs[0].done).Run(std::move(result));
    }
    Check(asking.Shown() == "Tickets: " + config::MissingSecretsText({"KEY"}) + " (off)", "a secret that is not set is said by its name: " + asking.Shown());
    Check(asking.providers.cached_for_testing() == 0, "and is asked again next time");
  }
  // Output past 64 KiB fails even when the runner did not say so.
  Field field;
  field.Type("t a");
  field.state->Advance(kMoment);
  field.state->Answer(0, std::string(config::kMaxProviderOutputBytes + 1, 'x'));
  Check(field.Shown() == none, "64 KiB is the most that is read");
  // A program that could not be filled: a query that would make an argument a path.
  field.Type("t /etc");
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 1 && field.Shown() == none, "a query that would turn an argument into a path starts nothing: " + field.Shown());
  // No rows is an answer, and there is nothing to show.
  field.Type("t zz");
  field.state->Advance(kMoment);
  field.state->Answer(1, "");
  Check(field.Shown().empty(), "no rows, no row");
}

void RememberedAnswers() {
  Field field;
  const std::string rows = "A>https://a.example/";
  field.Type("t a");
  field.state->Advance(kMoment);
  field.state->Answer(0, "A\thttps://a.example/\n");
  field.Type("t ab");
  field.state->Advance(kMoment);
  field.state->Answer(1, "B\thttps://b.example/\n");
  field.Type("t a");
  Check(field.Shown() == rows && field.state->runs.size() == 2 && field.state->tasks.empty(), "a query asked a moment ago is shown at once, with no program: " + field.Shown());
  field.Type("");
  field.state->Advance(base::Seconds(29));
  field.Type("t a");
  Check(field.Shown() == rows && field.state->runs.size() == 2, "for cache_seconds (30)");
  field.Type("");
  field.state->Advance(base::Seconds(2));
  field.Type("t a");
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 3, "and not after");
  field.state->Answer(2, "A\thttps://a.example/\n");

  // cache_seconds 0 remembers nothing.
  field.Type("u a");
  field.state->Advance(kMoment);
  field.state->Answer(3, "U\thttps://u.example/\n");
  field.Type("");
  field.Type("u a");
  Check(field.Shown() == "Uncached: searching\xE2\x80\xA6 (off)", "with cache_seconds 0 the program is asked again: " + field.Shown());
  field.Type("");

  // A change of commands.jsonc, or of local/paths.toml, forgets every answer; another file does not.
  for (const char* file : {config::kCommandsFileName, config::kPathsFileName}) {
    field.Type("t a");
    if (field.Shown() != rows) {
      field.state->Advance(kMoment);
      field.state->Answer(field.state->runs.size() - 1, "A\thttps://a.example/\n");
    }
    Check(field.providers.cached_for_testing() > 0, "something is remembered");
    crescent::CommandFileEntries::Get().OnConfigFileChanged("menus.toml", config::Value(), config::FileStatus());
    Check(field.providers.cached_for_testing() > 0, "another file changes nothing");
    crescent::CommandFileEntries::Get().OnConfigFileChanged(file, config::Value(), config::FileStatus());
    Check(field.providers.cached_for_testing() == 0, std::string("a change of ") + file + " forgets everything");
    field.Type("");
  }
  // A program started before the change is not remembered after it.
  field.Type("t a");
  field.state->Advance(kMoment);
  crescent::CommandFileEntries::Get().OnConfigFileChanged(config::kCommandsFileName, config::Value(), config::FileStatus());
  field.state->Answer(field.state->runs.size() - 1, "A\thttps://a.example/\n");
  Check(field.Shown() == rows && field.providers.cached_for_testing() == 0, "an answer that was on its way during the change is shown and not remembered");

  // A private window's answers are not remembered.
  field.Type("");
  field.private_window = true;
  field.Type("t private");
  field.state->Advance(kMoment);
  field.state->Answer(field.state->runs.size() - 1, "P\thttps://p.example/\n");
  Check(field.Shown() == "P>https://p.example/" && field.providers.cached_for_testing() == 0, "a private window is answered and nothing is kept: " + field.Shown());
}

void AClosedBarAndAChangedEntry() {
  Field field;
  field.Type("t a");
  field.state->Advance(kMoment);
  field.session.Reset();  // the bar closes
  Check(field.state->cancelled == std::vector<uint64_t>{1} && field.Shown().empty(), "closing the bar cancels the program");
  field.Type("t a");
  field.Type("o a");
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 2 && field.state->Argv(1) == "scripts/open", "a query dropped before its time starts nothing; another provider is asked");
  // The entry changes while its program runs: the same text asks again, and the old answer is dropped.
  field.state->entries[1].provider.argv = {"scripts/open2"};
  field.Type("o a");
  Check(field.state->cancelled == std::vector<uint64_t>({1, 2}), "a changed entry is asked again");
  field.state->Answer(1, "Old\tv\n");
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 3 && field.state->Argv(2) == "scripts/open2" && field.Shown() == "Open: searching\xE2\x80\xA6 (off)", "with its program as it is now: " + field.Shown());
}

void AChangedSecret() {
  // Entry t names the secret KEY, and o none.
  Field field;
  field.Type("t a");
  field.state->Advance(kMoment);
  field.state->Answer(0, "Old\thttps://a.example/\n");
  Check(field.providers.cached_for_testing() == 1, "the rows are remembered");
  field.Type("");
  field.providers.SecretChanged("KEY");
  Check(field.providers.cached_for_testing() == 0 && field.state->cancelled.empty(), "and not after the secret has changed");
  field.Type("t a");
  Check(field.Shown() == "Tickets: searching\xE2\x80\xA6 (off)", "the program is asked again: " + field.Shown());
  // It changes again, before the program starts: that start reads it as it is then.
  field.providers.SecretChanged("KEY");
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 2 && field.state->cancelled.empty(), "a program that has not started is started once");
  // And while it runs: what it says is not used.
  field.providers.SecretChanged("KEY");
  Check(field.state->cancelled == std::vector<uint64_t>{2}, "one that runs is stopped");
  field.state->Answer(1, "Old\thttps://a.example/\n");
  Check(field.Shown() == "Tickets: searching\xE2\x80\xA6 (off)" && field.providers.cached_for_testing() == 0, "its answer is not shown and not remembered: " + field.Shown());
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 3 && field.state->Argv(2) == "scripts/tickets a", "and asked again for the same text: " + field.state->Argv(2));
  field.state->Answer(2, "New\thttps://b.example/\n");
  Check(field.Shown() == "New>https://b.example/" && field.providers.cached_for_testing() == 1, "which is what the bar shows: " + field.Shown());

  // Another secret, or an entry that names none: its program goes on, and only is not remembered.
  field.Type("t b");
  field.state->Advance(kMoment);
  field.providers.SecretChanged("OTHER");
  Check(field.state->cancelled == std::vector<uint64_t>{2}, "another secret stops nothing");
  field.state->Answer(3, "B\thttps://b.example/\n");
  Check(field.Shown() == "B>https://b.example/", "and its answer is shown: " + field.Shown());
  field.Type("o a");
  field.state->Advance(kMoment);
  field.providers.SecretChanged("KEY");
  field.providers.SecretChanged("");
  Check(field.state->cancelled == std::vector<uint64_t>{2}, "nor is the program of an entry that names none stopped");
  // The key of all of them came back: any of them may read otherwise now.
  field.Type("t c");
  field.state->Advance(kMoment);
  const size_t stopped = field.state->cancelled.size();
  field.providers.SecretChanged("");
  Check(field.state->cancelled.size() == stopped + 1, "a change of no name in particular is one of every name");
}

// A secret has changed on the disk, and the notice of it (SecretChanged) has not come yet.
void AChangedSecretBeforeItsNotice() {
  Field field;
  field.Type("t a");
  field.state->Advance(kMoment);
  field.state->Answer(0, "Old\thttps://a.example/\n");
  Check(field.providers.cached_for_testing() == 1, "the rows are remembered");
  field.Type("");
  crescent::NoteSecretsChange();
  field.Type("t a");
  Check(field.Shown() == "Tickets: searching\xE2\x80\xA6 (off)", "remembered rows are not given: " + field.Shown());
  field.state->Advance(kMoment);
  crescent::NoteSecretsChange();
  field.state->Answer(1, "Old\thttps://a.example/\n");
  Check(field.Shown() == "Tickets: searching\xE2\x80\xA6 (off)" && field.providers.cached_for_testing() == 0, "nor what a program says that ran meanwhile: " + field.Shown());
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 3, "it is asked again");
  field.state->Answer(2, "New\thttps://b.example/\n");
  Check(field.Shown() == "New>https://b.example/", "and that is shown: " + field.Shown());
  // An entry that names no secret has nothing to do with it.
  field.Type("o a");
  field.state->Advance(kMoment);
  crescent::NoteSecretsChange();
  field.state->Answer(3, "Mine\tv\n");
  Check(field.Shown() == "Mine", "the answer of one that names none is given: " + field.Shown());
}

// ---- Two bars, a change of the files or of the menus, and what a row and the reason row say ----

void TwoBarsAskTheirOwnQueries() {
  Field field;
  ProviderSession other{&field.providers};
  const std::string searching = "Tickets: searching\xE2\x80\xA6 (off)";
  field.Type("t a");
  field.Ask(other, "t a");
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 2 && field.state->cancelled.empty(), "the same question from two bars is two queries, each its own: " + base::NumberToString(field.state->runs.size()));
  field.state->Answer(0, "A\thttps://a.example/\n");
  Check(field.Shown() == "A>https://a.example/" && Field::Shown(other) == searching, "the first answer is for the bar that asked first: " + field.Shown() + " / " + Field::Shown(other));
  field.state->Answer(1, "B\thttps://b.example/\n");
  Check(Field::Shown(other) == "B>https://b.example/", "and the second for the other: " + Field::Shown(other));

  // Closing one bar stops its own run and leaves the other's.
  field.Type("t b");
  field.Ask(other, "t b");
  field.state->Advance(kMoment);
  field.session.Reset();
  Check(field.state->cancelled == std::vector<uint64_t>{3} && Field::Shown(other) == searching, "only the closed bar's run is cancelled: " + Field::Shown(other));
  field.state->Answer(3, "C\thttps://c.example/\n");
  Check(Field::Shown(other) == "C>https://c.example/", "the other bar is answered: " + Field::Shown(other));

  // Also before anything has started, and when the two ask different things.
  field.Type("t c");
  field.Ask(other, "t c");
  field.session.Reset();
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 5, "the closed bar's query is never sent, the other's is: " + base::NumberToString(field.state->runs.size()));
  field.Type("t d");
  field.Ask(other, "t e");
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 7 && field.state->Argv(5) == "scripts/tickets d" && field.state->Argv(6) == "scripts/tickets e" && field.state->cancelled == std::vector<uint64_t>({3, 5}),
        "a bar's new query cancels its own run only");
  field.state->Answer(6, "E\thttps://e.example/\n");
  field.state->Answer(5, "D\thttps://d.example/\n");
  Check(field.Shown() == "D>https://d.example/" && Field::Shown(other) == "E>https://e.example/", "each has its own rows: " + field.Shown() + " / " + Field::Shown(other));
}

// local/paths.toml changes while a query waits for its time: the program starts from the new place, and its rows belong to it.
void APlaceChangedBeforeTheStart() {
  Field field;
  field.Type("p a");
  field.state->places.paths = {{"tools", "/srv/new-tools"}};
  crescent::CommandFileEntries::Get().OnConfigFileChanged(config::kPathsFileName, config::Value(), config::FileStatus());
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 1 && field.state->Argv(0) == "/srv/new-tools/find a", "the program's path is read when it starts: " + field.state->Argv(0));
  field.state->Answer(0, "A\thttps://a.example/\n");
  Check(field.providers.cached_for_testing() == 1, "and the rows of that start are remembered");
  // A change after the start: the rows are shown and not remembered (RememberedAnswers says the same of commands.jsonc).
  field.Type("p b");
  field.state->Advance(kMoment);
  field.state->places.paths = {{"tools", "/srv/tools"}};
  crescent::CommandFileEntries::Get().OnConfigFileChanged(config::kPathsFileName, config::Value(), config::FileStatus());
  field.state->Answer(1, "B\thttps://b.example/\n");
  Check(field.Shown() == "B>https://b.example/" && field.providers.cached_for_testing() == 0, "rows of a program started before the change are not kept: " + field.Shown());
  // The bar makes its list again at such a change, and asks with the same text: the program in the new place is asked.
  field.Type("p b");
  field.state->Advance(kMoment);
  Check(field.state->runs.size() == 3 && field.state->Argv(2) == "/srv/tools/find b", "the same text is asked again after the place changed: " + field.state->Argv(2));
  field.state->Answer(2, "C\thttps://c.example/\n");
  field.Type("p b");
  field.state->Advance(kMoment);
  Check(field.Shown() == "C>https://c.example/" && field.state->runs.size() == 3, "and not once more when nothing changed: " + field.Shown());
}

// menus.toml gives and takes a provider's alias while a query of it waits.
void AMenuAliasThatGoesTakesTheQueryWithIt() {
  Field field;
  const config::MenusResolved with = Menus("[menu.user.tickets]\naliases = [\"j\"]\n", field.state->entries);
  const std::string searching = "Tickets: searching\xE2\x80\xA6 (off)";
  field.Type("j foo");
  Check(field.Shown().empty(), "no entry has the alias yet");
  field.menus = with;
  field.Type("j foo");
  Check(field.Shown() == searching, "menus.toml gives it, and the query is made: " + field.Shown());
  field.menus = config::MenusResolved();
  field.Type("j foo");
  Check(field.Shown().empty(), "menus.toml takes it away, and the rows' place is empty: " + field.Shown());
  field.state->Advance(base::Seconds(1));
  Check(field.state->runs.empty(), "and the query is never sent");
  // The same while an input method composes, which holds the query back.
  field.menus = with;
  *field.composing = true;
  field.Type("j bar");
  field.state->Advance(base::Seconds(1));
  field.menus = config::MenusResolved();
  field.Type("j bar");
  *field.composing = false;
  field.state->Advance(base::Seconds(1));
  Check(field.state->runs.empty() && field.Shown().empty(), "nor after composing");
}

// A row shows a value's address only when Return opens it.
void TheAddressShowsOnlyWhenReturnOpensIt() {
  Field field;
  const std::string out = "A\thttps://evil.example/\tnote\n";
  for (const auto& [typed, shown] : {std::pair<const char*, const char*>{"t a", "A>https://evil.example/"}, {"o a", "A"}, {"r a", "A"}, {"c ab", "A"}, {"sp a", "A"}}) {
    field.Type(typed);
    field.state->Advance(kMoment);
    field.state->Answer(field.state->runs.size() - 1, out);
    Check(field.Shown() == shown, std::string(typed) + " shows " + shown + ": " + field.Shown());
    const std::vector<ProviderBarRow> rows = field.session.Rows();
    Check(rows.size() == 1 && rows[0].subtitle == u"note" && rows[0].choice.value == "https://evil.example/", "with its subtitle and its value as they were");
    field.Type("");
  }
}

// The row that says why a provider cannot run, once its alias and a space are typed, has the score of a provider's first row.
void TheReasonRowLeads() {
  Field field;
  field.state->refusal = config::kProgramsSwitchMessage;
  const auto row = [&field](const std::string& typed, const std::string& id = "user.tickets") -> std::optional<CommandEntryMatch> {
    for (const CommandEntryMatch& found : field.EntryRows(typed)) {
      if (found.id == id) return found;
    }
    return std::nullopt;
  };
  const auto leads = [&row](const std::string& typed, const std::string& id = "user.tickets") {
    const std::optional<CommandEntryMatch> found = row(typed, id);
    return found && found->leads && !found->runnable && found->score == crescent::kCommandBarProviderScore;
  };
  const auto stays_low = [&row](const std::string& typed) {
    const std::optional<CommandEntryMatch> found = row(typed);
    return found && !found->leads && found->score <= crescent::kCommandBarAliasScore;
  };
  Check(leads("t rr") && row("t rr")->title == u"Tickets: turn on Run my programs", "with Run my programs off the reason leads");
  Check(leads("t ") && leads("  T  rr"), "from the space after the alias, in any case");
  Check(stays_low("t") && stays_low("tick"), "the alias alone, or part of the title, does not lead");
  // In the bar: the reason row over the suggestions of the search engine.
  Check(crescent::CommandBarMergeOrderLed({1300, 1299, row("t rr")->score}, 8, {2}, {2}) == std::vector<size_t>({2, 0, 1}), "and it is first in the list");

  // Another reason: a place this computer does not have.
  field.state->refusal.clear();
  field.state->places.paths.clear();
  Check(leads("p rr", "user.placed") && row("p rr", "user.placed")->title == u"Placed: choose a folder for `tools` on this computer", "any reason it cannot run");
  // Hidden by menus.toml, which leaves the alias.
  field.state->refusal = config::kProgramsSwitchMessage;
  field.menus = Menus("[menu.user.tickets]\nhidden = true\n", field.state->entries);
  Check(leads("t rr") && !row("tick").has_value(), "a hidden entry is still asked for by its alias");
  field.menus = config::MenusResolved();
  // Where no provider rows are listed (a scope, a pane's bar) nothing leads.
  CommandMatchOptions none = field.Options();
  none.provider_rows = false;
  const std::vector<CommandEntryMatch> scoped = crescent::MatchCommandEntries(field.state->entries, u"t rr", GURL(), false, nullptr, std::string_view(), none);
  Check(scoped.size() == 1 && !scoped[0].leads && scoped[0].score <= crescent::kCommandBarAliasScore, "only where the provider's rows would be");

  // Two providers with one alias: when one of them can run, it is asked and its rows lead; the other's reason does not.
  field.state->refusal.clear();
  field.state->places = Places();
  field.state->entries = EntriesOf(R"({"commands": [
    {"id": "user.waits", "title": "Waits", "aliases": ["x"], "provider": {"run": ["{path:nope}/find"]}},
    {"id": "user.works", "title": "Works", "aliases": ["x"], "provider": {"run": ["scripts/x"]}}]})");
  const std::optional<CommandEntryMatch> waits = row("x a", "user.waits");
  Check(waits && !waits->leads && waits->score <= crescent::kCommandBarAliasScore, "the one that can run is asked, and the other waits below");
}

// ---- Return ----

class FakeHost final : public CommandActionsHost {
 public:
  explicit FakeHost(std::vector<config::CommandEntry> known) : entries(std::move(known)) {}
  CommandWindowFacts facts;
  std::vector<config::CommandEntry> entries;
  std::string programs_refusal;
  std::vector<std::string> log;
  std::vector<std::string> notices;

  uint64_t WindowId() const override { return 1; }
  CommandWindowFacts Facts() const override { return facts; }
  const std::vector<config::CommandEntry>& Entries() const override { return entries; }
  config::CommandContext Places() const override { return ::Places(); }
  base::FilePath DeclaredIn(const std::string& file) const override { return base::FilePath(FILE_PATH_LITERAL("/srv/config")).AppendASCII(file); }
  std::string ProgramsRefusal() const override { return programs_refusal; }
  std::string SwitchMode(const std::string& id) override {
    log.push_back("mode " + id);
    return id == "gone" ? "there is no mode gone" : std::string();
  }
  std::string RunCommand(const std::string& id) override {
    log.push_back("command " + id);
    return std::string();
  }
  void Open(const CommandOpenRequest& request, base::OnceCallback<void(std::string)> done) override {
    log.push_back("open " + request.url.spec() + (request.in == config::OpenIn::kSplit ? " in=split" : ""));
    std::move(done).Run(std::string());
  }
  void LookAtPaths(std::vector<crescent::CommandPathAsked>, base::OnceCallback<void(std::vector<CommandPathFacts>)> done) override { std::move(done).Run({}); }
  uint64_t RunProgram(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) override {
    std::string line = "run";
    for (const std::string& argument : request.argv) line += " [" + argument + "]";
    log.push_back(line);
    ScriptResult result;
    result.started = true;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), std::move(result)));
    return log.size();
  }
  void CancelProgram(uint64_t) override {}
  void ShowNotice(const std::u16string& text) override { notices.push_back(base::UTF16ToUTF8(text)); }
};

void ReturnFillsTheEntry(base::test::TaskEnvironment& env) {
  const std::vector<config::CommandEntry> entries = EntriesOf(kEntries);
  const auto entry = [&entries](const std::string& id) -> const config::CommandEntry* {
    for (const config::CommandEntry& found : entries) {
      if (found.id == id) return &found;
    }
    return nullptr;
  };
  const auto plan = [&](const std::string& id, const config::ProviderChoice& row, const std::string& page = "https://example.com/", bool private_window = false) {
    crescent::CommandPlanFacts facts;
    facts.off_the_record = private_window;
    facts.entries = &entries;
    facts.row = row;
    return crescent::PlanCommandEntryRun(entry(id), true, W(row.query), GURL(page), facts);
  };

  // A bare value is opened as it is.
  CommandEntryRun run = plan("user.tickets", {"https://a.example/x?y=1#z", "A", "q"});
  Check(run.kind == CommandEntryRun::Kind::kOpen && run.url.spec() == "https://a.example/x?y=1#z", "with no Return action the value opens: " + run.problem);
  for (const char* bad : {"javascript:alert(1)", "file:///etc/hosts", "https://user:pw@a.example/", "ENG-12", ""}) {
    run = plan("user.tickets", {bad, "A", "q"});
    Check(run.kind == CommandEntryRun::Kind::kNothing, std::string("and only a web address with no login: ") + bad);
  }
  // open: the three placeholders, each one piece of the address.
  run = plan("user.open", {"ENG/12", "Fix login", "a b"});
  Check(run.kind == CommandEntryRun::Kind::kOpen && run.url.spec() == "https://e.example/ENG%2F12?l=Fix%20login&q=a%20b", "{value}, {label} and {query} fill an open: " + run.url.spec() + run.problem);
  run = plan("user.open", {"v", "l", ""});
  Check(run.kind == CommandEntryRun::Kind::kOpen && run.url.spec() == "https://e.example/v?l=l&q=", "an empty query is a value: " + run.url.spec() + run.problem);
  Check(plan("user.split", {"v", "l", "q"}).kind == CommandEntryRun::Kind::kPlaced, "an open with a place goes to the actions");
  Check(plan("user.run", {"v", "l", "q"}).kind == CommandEntryRun::Kind::kRun && plan("user.chain", {"v", "l", "q"}).kind == CommandEntryRun::Kind::kSteps, "a run and steps run");
  run = plan("user.sited", {"https://a.example/", "A", "q"}, "https://other.example/");
  Check(run.kind == CommandEntryRun::Kind::kNothing && run.problem == crescent::kCommandNotOnItsSites, "the entry's sites hold when a row is chosen: " + run.problem);

  CommandActions actions;
  auto host = std::make_shared<FakeHost>(entries);
  host->facts.page = GURL("https://example.com/");
  const auto choose = [&](const std::string& id, config::ProviderChoice row) {
    CommandRunRequest request;
    request.entry = *entry(id);
    request.row = std::move(row);
    const std::string refused = actions.Run(host, std::move(request));
    env.RunUntilIdle();
    return refused;
  };
  Check(choose("user.run", {"ENG-12", "Fix login", "a b"}).empty() && Joined(host->log) == "run [scripts/act] [ENG-12] [Fix login] [a b]",
        "a run is filled with the row, each placeholder one argument: " + Joined(host->log) + Joined(host->notices));
  host->log.clear();
  Check(choose("user.run", {"v", "l", ""}).empty() && Joined(host->log) == "run [scripts/act] [v] [l] []", "an empty query is an argument: " + Joined(host->log) + Joined(host->notices));
  host->log.clear();
  Check(choose("user.chain", {"ENG-12", "Fix login", "ab"}).empty() && Joined(host->log) == "run [scripts/first] [ENG-12] | open https://e.example/ENG-12/Fix%20login?q=ab",
        "steps are filled with the row: " + Joined(host->log) + Joined(host->notices));
  host->log.clear();
  Check(choose("user.split", {"v", "l", "q"}).empty() && Joined(host->log) == "open https://e.example/v in=split", "an open with a place: " + Joined(host->log) + Joined(host->notices));
  host->log.clear();
  host->facts.private_window = true;
  Check(choose("user.run", {"v", "l", "q"}).empty() && Joined(host->log) == "run [scripts/act] [v] [l] [q]", "a private window runs a Return that hands on no page: " + Joined(host->notices));
  host->facts.private_window = false;
  host->log.clear();
  host->notices.clear();
  host->programs_refusal = config::kProgramsSwitchMessage;
  const std::string refused = choose("user.run", {"v", "l", "q"});
  Check(refused == std::string("Run: ") + config::kProgramsSwitchMessage && host->log.empty(), "with the switch off no program starts: " + refused);
  // An address Return is the bar's to open: the actions have nothing to run for it.
  host->programs_refusal.clear();
  Check(choose("user.tickets", {"https://a.example/", "A", "q"}) == "Tickets: a provider runs only from a row of its list" && host->log.empty(), "an address row is not the actions' to run");
}

}  // namespace

int main(int argc, char** argv) {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(300));
    fprintf(stderr, "FAIL the smoke did not finish in 300 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  Check(base::i18n::InitializeICU(), "ICU starts (the addresses use it)");
  base::test::TaskEnvironment env(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  WhichProviderTheTextAsks();
  ProgramsThatCannotRun();
  AProviderOfLocalCommandsIsDeclaredThere();
  TheProgramStartsAfterAPauseAndALateAnswerIsDropped();
  NothingStartsWhileAnInputMethodComposes();
  FailuresSayNoAnswer();
  RememberedAnswers();
  AClosedBarAndAChangedEntry();
  AChangedSecret();
  AChangedSecretBeforeItsNotice();
  TwoBarsAskTheirOwnQueries();
  APlaceChangedBeforeTheStart();
  AMenuAliasThatGoesTakesTheQueryWithIt();
  TheAddressShowsOnlyWhenReturnOpensIt();
  TheReasonRowLeads();
  ReturnFillsTheEntry(env);
  printf("command providers: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
