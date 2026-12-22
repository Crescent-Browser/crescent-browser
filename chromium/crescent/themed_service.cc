// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/themed_service.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/task/thread_pool.h"
#include "crescent/config_service.h"

namespace crescent {

ThemedServiceOptions::ThemedServiceOptions() = default;
ThemedServiceOptions::ThemedServiceOptions(const ThemedServiceOptions&) = default;
ThemedServiceOptions::ThemedServiceOptions(ThemedServiceOptions&&) = default;
ThemedServiceOptions& ThemedServiceOptions::operator=(const ThemedServiceOptions&) = default;
ThemedServiceOptions& ThemedServiceOptions::operator=(ThemedServiceOptions&&) = default;
ThemedServiceOptions::~ThemedServiceOptions() = default;

ThemedRunOptions::ThemedRunOptions() = default;
ThemedRunOptions::ThemedRunOptions(const ThemedRunOptions&) = default;
ThemedRunOptions::ThemedRunOptions(ThemedRunOptions&&) = default;
ThemedRunOptions& ThemedRunOptions::operator=(const ThemedRunOptions&) = default;
ThemedRunOptions& ThemedRunOptions::operator=(ThemedRunOptions&&) = default;
ThemedRunOptions::~ThemedRunOptions() = default;

namespace {

std::unique_ptr<ThemedService>& BrowserThemed() {
  static base::NoDestructor<std::unique_ptr<ThemedService>> service;
  return *service;
}

config::ThemedStatus StatusWithWarning(std::string warning) {
  config::ThemedStatus status;
  status.checked = true;
  status.warnings.push_back(std::move(warning));
  return status;
}

}  // namespace

ThemedService::ThemedService(ConfigService* config, std::unique_ptr<ThemedHost> host, ThemedServiceOptions options)
    : config_(config),
      host_(std::move(host)),
      options_(std::move(options)),
      engine_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN})) {
  themed_subscription_ = config_->SubscribeToThemed(base::BindRepeating(&ThemedService::Request, base::Unretained(this)));
  Request();
}

ThemedService::~ThemedService() {
  // Passes that are queued on the engine's sequence run after this (the sequence is first in, first out) and find this set: they start nothing. One that is writing a file
  // finishes it and writes no other.
  cancel_->store(true);
}

// static
void ThemedService::StartBrowserService(std::unique_ptr<ThemedHost> host, ThemedServiceOptions options) {
  std::unique_ptr<ThemedService>& service = BrowserThemed();
  ConfigService* config = ConfigService::Get();
  if (service || !config || !host) return;
  service = std::make_unique<ThemedService>(config, std::move(host), std::move(options));
}

// static
void ThemedService::StopBrowserService() { BrowserThemed().reset(); }

// static
ThemedService* ThemedService::Get() { return BrowserThemed().get(); }

bool ThemedService::may_write() const { return config_->may_change_files() && !config_->safe_mode_on() && !config_->config_folder().empty(); }

void ThemedService::SetBeforeRenameForTesting(base::RepeatingCallback<bool(const base::FilePath&)> callback) {
  engine_.AsyncCall(&ThemedEngine::SetBeforeRenameForTesting).WithArgs(std::move(callback));
}

void ThemedService::NoteLookMayHaveChanged() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ThemedLook profile;
  std::optional<ThemedLook> space;
  if (!host_->Looks(&profile, &space)) return;
  if (!asked_before_look_ && last_profile_ && *last_profile_ == profile && last_space_ == space) return;
  asked_before_look_ = false;
  Request();
}

// static
int64_t ThemedService::NowMs() { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }

void ThemedService::Request() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  hook_guard_.NoteAsk(NowMs());
  if (collect_timer_.IsRunning()) return;
  collect_timer_.Start(FROM_HERE, options_.collect, base::BindOnce(&ThemedService::StartCollected, base::Unretained(this)));
}

void ThemedService::StartCollected() { RunPass(ThemedRunOptions(), StatusCallback()); }

void ThemedService::Answer(ThemedAnswer answer, ThemedChoice choice) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ThemedRunOptions options;
  (choice == ThemedChoice::kReplace ? options.replace : options.leave).push_back(std::move(answer));
  RunNow(std::move(options), StatusCallback());
}

ThemedRunRequest ThemedService::MakeRequest(const ThemedRunOptions& options, bool* have_look) {
  ThemedRunRequest request;
  request.config_folder = config_->config_folder();
  request.defaults_folder = config_->defaults_folder();
  request.data_folder = options_.data_folder;
  request.app_bundle = options_.app_bundle;
  if (!options_.data_folder.empty()) request.record_file = options_.data_folder.AppendASCII(kThemedRecordFileName);
  request.places = host_->Places();
  request.fill_places = host_->SystemFolders();
  request.cancel = cancel_;
  *have_look = host_->Looks(&request.profile_look, &request.space_look);
  request.write = !options.check && may_write();
  request.only = options.only;
  request.replace = options.replace;
  request.leave = options.leave;
  return request;
}

void ThemedService::RunNow(ThemedRunOptions options, StatusCallback done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A person's render, a script's, or an answer from Settings is an ask like any other: it is not the hook's doing.
  if (!options.check) hook_guard_.NoteAsk(NowMs());
  RunPass(std::move(options), std::move(done));
}

void ThemedService::RunPass(ThemedRunOptions options, StatusCallback done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (config_->safe_mode_on()) {
    if (done) std::move(done).Run(StatusWithWarning("safe mode is on: no template is rendered"));
    return;
  }
  bool have_look = false;
  ThemedRunRequest request = MakeRequest(options, &have_look);
  if (!have_look) {
    // The first window asks again through NoteLookMayHaveChanged.
    asked_before_look_ = true;
    if (done) std::move(done).Run(StatusWithWarning("Crescent has no window to take a look from yet"));
    return;
  }
  // A pass of the browser's own: everything, or a Replace. A check and a run of one template say what they did to whoever asked, and only to them.
  const bool own = !options.check && options.only.empty();
  if (own) {
    last_profile_ = request.profile_look;
    last_space_ = request.space_look;
  }
  const bool writes = request.write;
  engine_.AsyncCall(&ThemedEngine::Run)
      .WithArgs(std::move(request))
      .Then(base::BindOnce(&ThemedService::OnPass, weak_factory_.GetWeakPtr(), own, writes, std::move(done)));
}

void ThemedService::HookEnded() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  hook_guard_.HookEnded(NowMs());
}

void ThemedService::OnPass(bool own, bool writes, StatusCallback done, config::ThemedStatus status) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ++passes_;
  // The hook is run for a pass that wrote files, unless files it changed started pass after pass.
  const bool wrote = writes && status.files_written > 0;
  const bool run_hook = writes && hook_guard_.PassEnded(NowMs(), wrote);
  status.hook_paused = hook_guard_.paused();
  if (status.hook_paused && wrote && !run_hook) {
    status.warnings.push_back("the themed-written hook was not run: files it changed started pass after pass, so it is paused until a change that did not follow it");
  }
  if (own) {
    if (!may_write()) {
      status.warnings.insert(status.warnings.begin(),
                             "this copy of Crescent does not write your files (it has a data folder of its own and the config folder of your own copy); this is what it would write");
    }
    status_ = status;
    config_->SetThemedStatus(status);
  }
  // The files are in place: now anything that reads them is told, whoever asked for the pass (a run of one template that wrote counts; a check never does).
  if (run_hook) {
    hook_guard_.HookStarted(NowMs());
    host_->Written(config::ThemedHookPaths(status), base::BindOnce(&ThemedService::HookEnded, weak_factory_.GetWeakPtr()));
  }
  if (done) std::move(done).Run(std::move(status));
}

}  // namespace crescent
