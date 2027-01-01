// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_service.h"

#include <unistd.h>

#include <algorithm>
#include <utility>

#include "base/base64url.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/rand_util.h"
#include "base/strings/stringprintf.h"
#include "base/task/bind_post_task.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "components/prefs/pref_service.h"
#include "crescent/config_service.h"
#include "crescent/mods_add.h"
#include "crescent/workspace_prefs.h"

namespace crescent {

namespace {

// 32 random bytes, new at each start of the listener.
std::string NewToken() {
  std::string token;
  base::Base64UrlEncode(base::RandBytesAsVector(32), base::Base64UrlEncodePolicy::OMIT_PADDING, &token);
  return token;
}

// "2026-12-13T09:14:02Z"
std::string StartTime() {
  base::Time::Exploded now;
  base::Time::Now().UTCExplode(&now);
  return base::StringPrintf("%04d-%02d-%02dT%02d:%02d:%02dZ", now.year, now.month, now.day_of_month, now.hour, now.minute, now.second);
}

ControlService* g_browser_service = nullptr;

control::ControlPaths PathsOf(const ControlOptions& options) {
  control::ControlPaths paths;
  paths.run_dir = options.run_dir.value();
  paths.user_data_dir = options.user_data_dir.value();
  paths.pid = getpid();
  return paths;
}

}  // namespace

ControlFiles::ControlFiles(control::ControlPaths paths, std::string bundle_id, base::RepeatingCallback<std::string()> read_version)
    : paths_(std::move(paths)), bundle_id_(std::move(bundle_id)), read_version_(std::move(read_version)), log_(paths_.ControlFolder(), geteuid()) {}

ControlFiles::~ControlFiles() = default;

void ControlFiles::RemoveStale() {
  control::RemoveStaleControlFiles(paths_, geteuid());
  control::RemoveLeftSessionFolders(paths_.ControlFolder(), geteuid());
}

ControlPrepared ControlFiles::Prepare() {
  ControlPrepared prepared;
  if (!control::PrepareControlFiles(paths_, geteuid(), &prepared.why)) return prepared;
  version_ = read_version_ ? read_version_.Run() : std::string();
  prepared.version = version_;
  return prepared;
}

std::string ControlFiles::Publish(std::string token, std::string started_at) {
  const control::Instance instance{paths_.pid, paths_.user_data_dir, bundle_id_, control::ChannelFor(bundle_id_)};
  const control::Endpoint endpoint{1, paths_.pid, paths_.SocketPath(), std::move(token), control::kClientVersions, version_, std::move(started_at)};
  std::string why;
  control::PublishControlFiles(paths_, instance, endpoint, &why);
  return why;
}

void ControlFiles::Remove(std::string token) { control::RemoveControlFiles(paths_, geteuid(), token); }

std::vector<std::string> ControlFiles::RecentLog(size_t max) { return log_.Recent(max); }

void ControlFiles::Log(control::LogContext context, control::Request request) {
  std::string why;
  if (log_.Append(std::move(context), request, &why) || said_) return;
  said_ = true;  // once: a full disk would say it for every request
  LOG(ERROR) << "Crescent control: the script log cannot be written: " << why;
}

ControlOptions::ControlOptions() = default;
ControlOptions::ControlOptions(ControlOptions&&) = default;
ControlOptions::~ControlOptions() = default;

ControlService::ControlService(ControlOptions options)
    : options_(std::move(options)),
      file_runner_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN})) {
  const control::ControlPaths paths = PathsOf(options_);
  socket_path_ = paths.SocketPath();
  files_ = base::SequenceBound<ControlFiles>(file_runner_, paths, options_.bundle_id, options_.read_version);
  grants_ = std::make_unique<ControlGrants>(options_.user_data_dir.AppendASCII(control::kControlFolderName), options_.grants_keys, file_runner_);
  dispatcher_ = std::make_unique<ControlDispatcher>(options_.host.get(), grants_.get(), options_.config,
                                                    base::BindRepeating(&ControlService::Log, base::Unretained(this)), options_.clock.get(),
                                                    options_.prompt_hold);
  dispatcher_->SetLogReader(base::BindRepeating(&ControlService::ReadRecentLog, base::Unretained(this)));
  dispatcher_->SetReplyLimit(options_.reply_limit);
  dispatcher_->SetLookLimit(options_.look_limit);
}

ControlService::~ControlService() {
  Stop();
}

void ControlService::Start() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  registrar_.Init(options_.local_state);
  registrar_.Add(kControlEnabledPref, base::BindRepeating(&ControlService::Follow, base::Unretained(this)));
  // With the switch off too: a crash may have left files, and the tool would go by them. Before Prepare, on the same sequence.
  files_.AsyncCall(&ControlFiles::RemoveStale);
  grants_->Load();
  Follow();
}

void ControlService::Stop() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!options_.local_state) return;  // stopped before
  registrar_.Reset();
  KillModFetches();  // a `mods add` that is cloning ends with the browser
  if (state_ != State::kOff) Disable();
  options_.local_state = nullptr;
  weak_.InvalidateWeakPtrs();
}

void ControlService::Follow() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const bool wanted = options_.local_state->GetBoolean(kControlEnabledPref);
  if (wanted && state_ == State::kOff) {
    Enable();
  } else if (!wanted && state_ != State::kOff) {
    Disable();
  }
}

void ControlService::Enable() {
  state_ = State::kStarting;
  const uint64_t generation = ++generation_;
  token_ = NewToken();
  started_at_ = StartTime();
  files_.AsyncCall(&ControlFiles::Prepare).Then(base::BindOnce(&ControlService::OnPrepared, weak_.GetWeakPtr(), generation));
}

void ControlService::Disable() {
  ++generation_;
  listener_.Reset();
  closing_.clear();
  stopping_.clear();
  dispatcher_->DropAll();  // the connections are gone: their prompts and "Allow once" grants with them
  files_.AsyncCall(&ControlFiles::Remove).WithArgs(token_);
  state_ = State::kOff;
}

void ControlService::OnPrepared(uint64_t generation, ControlPrepared prepared) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (generation != generation_) return;
  if (!prepared.why.empty()) return Fail(prepared.why);
  dispatcher_->SetVersion(prepared.version);

  ControlListener::Options options;
  options.socket_path = socket_path_;
  options.token = token_;
  options.clock = options_.clock;
  options.own_user_for_testing = options_.own_user_for_testing;
  options.stops = stops_;
  const scoped_refptr<base::SequencedTaskRunner> ui = base::SequencedTaskRunner::GetCurrentDefault();
  options.callbacks.hello = base::BindPostTask(ui, base::BindRepeating(&ControlService::Hello, weak_.GetWeakPtr()));
  // With the listener's number: a request that was on its way when the channel closed must raise no prompt.
  options.callbacks.request = base::BindPostTask(ui, base::BindRepeating(&ControlService::Request, weak_.GetWeakPtr(), generation));
  options.callbacks.closed = base::BindPostTask(ui, base::BindRepeating(&ControlService::Closed, weak_.GetWeakPtr(), generation));
  listener_ = base::SequenceBound<ControlListener>(options_.io_runner, std::move(options));
  listener_.AsyncCall(&ControlListener::Listen).Then(base::BindOnce(&ControlService::OnListening, weak_.GetWeakPtr(), generation));
}

void ControlService::OnListening(uint64_t generation, std::string why) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (generation != generation_) return;
  if (!why.empty()) return Fail(why);
  files_.AsyncCall(&ControlFiles::Publish)
      .WithArgs(token_, started_at_)
      .Then(base::BindOnce(&ControlService::OnPublished, weak_.GetWeakPtr(), generation));
}

void ControlService::OnPublished(uint64_t generation, std::string why) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (generation != generation_) return;
  if (!why.empty()) return Fail(why);
  state_ = State::kListening;
}

// The listener does not start, or does not stay. Turning the switch off and on tries again.
void ControlService::Fail(const std::string& why) {
  LOG(ERROR) << "Crescent control: not listening: " << why;
  Disable();
  state_ = State::kFailed;
}

void ControlService::Hello(base::OnceCallback<void(control::HelloData)> reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  dispatcher_->Hello(std::move(reply));
}

void ControlService::Request(uint64_t generation, ControlCall call, base::OnceCallback<void(std::string)> reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A request posted before Stop all was pressed acts on nothing, though it arrives after.
  if (generation != generation_ || call.stops != stops_->count() || closing_.contains(call.connection)) return;
  // Nor does one of a script that was stopped meanwhile: its connection was not known to be the script's.
  if (const control::ScriptRun run = control::RunOf(call.line.request.value_or(control::Request()), call.pid); std::ranges::find(stopping_, run) != stopping_.end()) {
    closing_.insert(call.connection);
    if (!listener_.is_null()) listener_.AsyncCall(&ControlListener::CloseThese).WithArgs(std::vector<std::string>{call.connection});
    return;
  }
  dispatcher_->Dispatch(std::move(call), std::move(reply));
}

void ControlService::Closed(uint64_t generation, std::string connection) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (generation != generation_) return;
  closing_.erase(connection);
  dispatcher_->ConnectionClosed(connection);
}

void ControlService::StopTab(const std::string& live, const std::string& site) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  dispatcher_->StopTab(live, site);
}

void ControlService::NewDocument(const std::string& live) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  dispatcher_->NewDocument(live);
}

void ControlService::ThrowawayChanged(const std::string& place, bool open) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  dispatcher_->ThrowawayChanged(place, open);
}

bool ControlService::MayTakeOpened(const std::string& from) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return dispatcher_->MayTakeOpened(from);
}

bool ControlService::TakeOpened(const std::string& from, const std::string& live, const std::string& identity) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return dispatcher_->TakeOpened(from, live, identity);
}

void ControlService::PrivateWindowAdded() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  dispatcher_->PrivateWindowAdded();
}

void ControlService::StopAllScripts() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // Here first, at once: what a connection from before has already posted is dropped when it arrives, a reply that is on its way to one is not sent, and
  // what waits or loads is dropped now. The connections close on their own thread.
  stops_->Stop();
  if (!listener_.is_null()) listener_.AsyncCall(&ControlListener::CloseConnections);
  dispatcher_->StopSessions();
}

std::string ControlService::StopScript(const control::ScriptRun& run) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const ControlDispatcher::RunStopped stopped = dispatcher_->StopRun(run);
  closing_.insert(stopped.connections.begin(), stopped.connections.end());
  if (!listener_.is_null()) {
    stopping_.push_back(run);
    // The answer comes after everything the listener's thread had posted before.
    listener_.AsyncCall(&ControlListener::CloseThese)
        .WithArgs(stopped.connections)
        .Then(base::BindOnce(&ControlService::StopSeen, weak_.GetWeakPtr(), generation_, run));
  }
  return control::ScriptStoppedText(stopped.connections.size(), stopped.sessions, stopped.film);
}

void ControlService::StopSeen(uint64_t generation, const control::ScriptRun& run) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (generation != generation_) return;
  // One entry for each stop: another may be under way.
  if (const auto found = std::ranges::find(stopping_, run); found != stopping_.end()) stopping_.erase(found);
}

void ControlService::ReadRecentLog(base::OnceCallback<void(std::vector<std::string>)> done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  files_.AsyncCall(&ControlFiles::RecentLog).WithArgs(control::kRecentLogLines).Then(std::move(done));
}

ControlService* ControlService::OfBrowser() { return g_browser_service; }

void ControlService::SetOfBrowser(ControlService* service) { g_browser_service = service; }

void ControlService::Log(control::LogContext context, control::Request request, base::OnceClosure done) {
  files_.AsyncCall(&ControlFiles::Log).WithArgs(std::move(context), std::move(request)).Then(std::move(done));
}

void ControlService::CheckLockoutForTesting(base::OnceClosure done) {
  if (listener_.is_null()) return std::move(done).Run();
  listener_.AsyncCall(&ControlListener::CheckLockout).Then(std::move(done));
}

}  // namespace crescent
