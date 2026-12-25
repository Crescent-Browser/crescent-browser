// Copyright 2026 Crescent Authors. MIT License.
// The rows of a provider entry: see command_providers.h.
#include "crescent/command_providers.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "crescent/command_bar_selection.h"
#include "crescent/command_file_entries.h"
#include "crescent/config_service.h"
#include "crescent/secret_source.h"

namespace crescent {

namespace {

// The browser's runner, clock, entries and files.
class BrowserProvidersPlatform final : public CommandProvidersPlatform {
 public:
  const config::CommandEntry* FindEntry(const std::string& id) override { return CommandFileEntries::Get().Find(id); }
  std::string ProgramsRefusal() override { return ScriptRunner::Get().StartRefusal(); }
  base::FilePath DeclaredIn(const std::string& file) override {
    ConfigService* service = ConfigService::Get();
    return service && !service->config_folder().empty() ? service->config_folder().AppendASCII(file) : base::FilePath();
  }
  uint64_t Run(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) override { return ScriptRunner::Get().Run(std::move(request), std::move(done)); }
  void Cancel(uint64_t run) override { ScriptRunner::Get().Cancel(run); }
  base::TimeTicks Now() override { return base::TimeTicks::Now(); }
  void After(base::TimeDelta delay, base::OnceClosure task) override {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, std::move(task), delay);
  }
};

}  // namespace

CommandProviders::Flight::Flight() = default;
CommandProviders::Flight::Flight(Flight&&) = default;
CommandProviders::Flight& CommandProviders::Flight::operator=(Flight&&) = default;
CommandProviders::Flight::~Flight() = default;

// static
CommandProviders& CommandProviders::Get() {
  static base::NoDestructor<CommandProviders> instance(std::make_unique<BrowserProvidersPlatform>());
  return *instance;
}

CommandProviders::CommandProviders(std::unique_ptr<CommandProvidersPlatform> platform) : platform_(std::move(platform)), cache_secrets_(SecretsGeneration()) {
  // Unretained: the subscription is a member, and goes with this object.
  files_subscription_ = CommandFileEntries::Get().SubscribeFiles(base::BindRepeating(&CommandProviders::FileChanged, base::Unretained(this)));
}

CommandProviders::~CommandProviders() = default;

int64_t CommandProviders::NowMs() {
  return (platform_->Now() - base::TimeTicks()).InMilliseconds();
}

ProviderAnswer CommandProviders::Query(const std::string& entry_id, const std::string& query, ProviderContext context, base::OnceCallback<void(ProviderAnswer)> done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const config::CommandEntry* entry = platform_->FindEntry(entry_id);
  if (!entry || entry->kind != config::CommandKind::kProvider || !platform_->ProgramsRefusal().empty()) return ProviderAnswer();
  const std::string content = config::ProviderCacheContent(*entry);
  if (cache_secrets_ != SecretsGeneration()) FileChanged();
  if (std::optional<std::vector<config::ProviderRow>> rows = cache_.Get(entry_id, content, query, NowMs())) {
    return {ProviderAnswer::State::kRows, std::move(*rows), 0};
  }
  Flight flight;
  flight.entry_id = entry_id;
  flight.content = content;
  flight.query = query;
  flight.context = std::move(context);
  flight.done = std::move(done);
  const uint64_t ticket = ++last_ticket_;
  flights_[ticket] = std::move(flight);
  platform_->After(kProviderDebounce, base::BindOnce(&CommandProviders::Send, weak_.GetWeakPtr(), ticket));
  return {ProviderAnswer::State::kSearching, {}, ticket};
}

void CommandProviders::Cancel(uint64_t ticket) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = flights_.find(ticket);
  if (found == flights_.end()) return;
  const uint64_t run = found->second.run;
  flights_.erase(found);
  if (run) platform_->Cancel(run);
}

void CommandProviders::FileChanged() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  cache_.Clear();
  cache_secrets_ = SecretsGeneration();
  ++epoch_;
}

void CommandProviders::SecretChanged(const std::string& name) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  FileChanged();
  std::vector<uint64_t> stopped;
  for (auto& [ticket, flight] : flights_) {
    if (!flight.run) continue;  // not started: it is given the values there are then
    const config::CommandEntry* entry = platform_->FindEntry(flight.entry_id);
    if (!entry || entry->secrets.empty() || (!name.empty() && std::ranges::find(entry->secrets, name) == entry->secrets.end())) continue;
    stopped.push_back(flight.run);
    Again(ticket, flight);
  }
  for (const uint64_t run : stopped) platform_->Cancel(run);
}

void CommandProviders::Again(uint64_t ticket, Flight& flight) {
  flight.run = 0;
  ++flight.attempt;
  platform_->After(kProviderDebounce, base::BindOnce(&CommandProviders::Send, weak_.GetWeakPtr(), ticket));
}

void CommandProviders::Send(uint64_t ticket) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = flights_.find(ticket);
  if (found == flights_.end()) return;  // cancelled: this one is never sent
  Flight& flight = found->second;
  if (flight.context.composing && flight.context.composing.Run()) {
    platform_->After(kProviderDebounce, base::BindOnce(&CommandProviders::Send, weak_.GetWeakPtr(), ticket));
    return;
  }
  const config::CommandEntry* entry = platform_->FindEntry(flight.entry_id);
  if (!entry || config::ProviderCacheContent(*entry) != flight.content) {
    flights_.erase(found);  // the file changed meanwhile: the bar asks again for the entry as it is now
    return;
  }
  config::RunTexts texts;
  texts.query = flight.query;
  // The places and the epoch are taken at the same moment, so that rows are never remembered under an epoch their program's path did not belong to.
  const config::CommandContext places = flight.context.places ? flight.context.places.Run() : config::CommandContext();
  flight.epoch = epoch_;
  const config::FilledRun filled = config::FillRunArguments(entry->provider.argv, texts, places);
  if (!filled.ok) {
    LOG(WARNING) << "Crescent commands: " << entry->title << ": " << filled.problem;
    Finish(ticket, {ProviderAnswer::State::kNoAnswer, {}, 0});
    return;
  }
  flight.cache_seconds = entry->provider.cache_seconds;
  flight.limits = config::ProviderRowLimitsFor(*entry);
  ScriptRequest request;
  request.kind = ScriptKind::kProvider;
  request.id = flight.entry_id;
  request.declared_in = platform_->DeclaredIn(config::CommandFileOf(*entry));
  request.argv = filled.argv;
  request.secrets = entry->secrets;
  if (!entry->secrets.empty()) flight.secrets = SecretsGeneration();
  request.timeout = base::Milliseconds(entry->provider.timeout_ms);
  flight.run = platform_->Run(std::move(request), base::BindOnce(&CommandProviders::Ended, weak_.GetWeakPtr(), ticket, flight.attempt));
}

void CommandProviders::Ended(uint64_t ticket, int attempt, ScriptResult result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = flights_.find(ticket);
  if (found == flights_.end() || found->second.attempt != attempt) return;  // late: the query it answers is not asked any more, or was asked again
  Flight& flight = found->second;
  // A secret was changed while it ran, and SecretChanged is not told yet: it may have been given the old value.
  if (flight.secrets && *flight.secrets != SecretsGeneration()) {
    Again(ticket, flight);
    return;
  }
  ProviderAnswer answer;
  answer.state = ProviderAnswer::State::kNoAnswer;
  if (result.wants_secret) answer.why = result.skipped;
  if (result.ok()) {
    config::ProviderRows parsed = config::ParseProviderRows(result.out, flight.limits);
    if (!parsed.over_limit) {
      if (parsed.dropped) VLOG(1) << "Crescent commands: " << flight.entry_id << ": " << parsed.dropped << " lines were not rows";
      answer.state = ProviderAnswer::State::kRows;
      answer.rows = std::move(parsed.rows);
      if (!flight.context.private_window && flight.epoch == epoch_) {
        cache_.Put(flight.entry_id, flight.content, flight.query, answer.rows, flight.cache_seconds, NowMs());
      }
    }
  }
  Finish(ticket, std::move(answer));
}

void CommandProviders::Finish(uint64_t ticket, ProviderAnswer answer) {
  const auto found = flights_.find(ticket);
  if (found == flights_.end()) return;
  base::OnceCallback<void(ProviderAnswer)> done = std::move(found->second.done);
  flights_.erase(found);
  if (done) std::move(done).Run(std::move(answer));
}

ProviderSession::ProviderSession(CommandProviders* providers) : providers_(providers) {}

ProviderSession::~ProviderSession() {
  Reset();
}

void ProviderSession::Ask(const std::vector<config::CommandEntry>& entries, std::u16string_view typed, const GURL& page, const config::MenusResolved* menus,
                          const CommandMatchOptions& options, ProviderContext context, base::RepeatingClosure changed) {
  std::u16string query;
  const config::CommandEntry* entry = CommandProviderAsked(entries, typed, page, menus, options, &query);
  const std::u16string title = entry ? MenuShownName(MenuOverride(menus, entry->id), base::UTF8ToUTF16(entry->title)) : std::u16string();
  Update(entry, title, query, std::move(context), std::move(changed));
}

void ProviderSession::Update(const config::CommandEntry* entry, const std::u16string& title, const std::u16string& query, ProviderContext context,
                             base::RepeatingClosure changed) {
  if (!entry) {
    Reset();
    return;
  }
  // With where the places it names are now: an answer of a program in another place is not this one's.
  std::string content = config::ProviderCacheContent(*entry);
  if (context.places) content += BarNamedPlaces(content, context.places.Run());
  title_ = title;
  if (entry->id == id_ && content == content_ && query == query_) return;
  Reset();
  id_ = entry->id;
  content_ = content;
  title_ = title;
  query_ = query;
  opens_value_ = entry->provider.action == config::ProviderAction::kOpenAddress;
  answer_ = providers_->Query(id_, base::UTF16ToUTF8(query_), std::move(context),
                              base::BindOnce(&ProviderSession::Answered, weak_.GetWeakPtr(), generation_, std::move(changed)));
}

void ProviderSession::Reset() {
  if (answer_.state == ProviderAnswer::State::kSearching) providers_->Cancel(answer_.ticket);
  ++generation_;
  id_.clear();
  content_.clear();
  title_.clear();
  query_.clear();
  answer_ = ProviderAnswer();
}

void ProviderSession::Answered(uint64_t generation, base::RepeatingClosure changed, ProviderAnswer answer) {
  if (generation != generation_) return;
  answer_ = std::move(answer);
  if (changed) changed.Run();
}

std::vector<ProviderBarRow> ProviderSession::Rows() const {
  std::vector<ProviderBarRow> rows;
  const auto status = [this, &rows](const std::u16string& words) {
    ProviderBarRow row;
    row.title = title_ + words;
    row.score = kCommandBarProviderScore;
    rows.push_back(std::move(row));
  };
  switch (answer_.state) {
    case ProviderAnswer::State::kNone: break;
    case ProviderAnswer::State::kSearching: status(u": searching\u2026"); break;
    case ProviderAnswer::State::kNoAnswer: status(answer_.why.empty() ? std::u16string(u": no answer") : u": " + base::UTF8ToUTF16(answer_.why)); break;
    case ProviderAnswer::State::kRows: {
      const std::string query = base::UTF16ToUTF8(query_);
      int at = 0;
      for (const config::ProviderRow& found : answer_.rows) {
        ProviderBarRow row;
        row.title = base::UTF8ToUTF16(found.label);
        row.subtitle = base::UTF8ToUTF16(found.subtitle);
        // An entry with its own open, run or steps does something else with the value, so the row does not show it as where Return goes.
        if (opens_value_ && config::IsPlainWebAddress(found.value)) row.address = GURL(found.value);
        row.score = kCommandBarProviderScore - at++;
        row.runnable = true;
        row.choice = {found.value, found.label, query};
        rows.push_back(std::move(row));
      }
      break;
    }
  }
  return rows;
}

}  // namespace crescent
