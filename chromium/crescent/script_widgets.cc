// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/script_widgets.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/live_script_state.h"
#include "crescent/secret_source.h"
#include <native/core/config/loader.h>
#include <native/core/config/places.h>
#include <native/core/config/program_queue.h>
#include <native/core/config/program_rules.h>

namespace crescent {
namespace {

class BrowserScriptWidgetsPlatform final : public ScriptWidgetsPlatform {
 public:
  void SetService(ConfigService* service) override { service_ = service; }
  const config::LayoutResolved* Layout() override { return service_ ? service_->layout_resolved() : nullptr; }
  config::CommandContext Places() override {
    // The same places the file sequence reads layout.toml with (ConfigService's WidgetPlaces).
    config::CommandContext places;
#if BUILDFLAG(IS_WIN)
    places.windows = true;
    const config::Os os = config::Os::kWindows;
#elif BUILDFLAG(IS_MAC)
    const config::Os os = config::Os::kMac;
#else
    const config::Os os = config::Os::kLinux;
#endif
    places.home = CommandHomeFolder();
    if (service_) {
      if (!service_->config_folder().empty()) places.config_folder = service_->config_folder().AsUTF8Unsafe();
      if (const config::Value* paths = service_->merged(config::kPathsFileName)) places.paths = config::ResolvePaths(*paths, os).paths;
    }
    return places;
  }
  std::string ProgramsRefusal() override { return ScriptRunner::Get().StartRefusal(); }
  base::FilePath DeclaredIn(const std::string& file) override {
    return service_ && !service_->config_folder().empty() ? service_->config_folder().AppendASCII(file) : base::FilePath();
  }
  uint64_t Run(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) override { return ScriptRunner::Get().Run(std::move(request), std::move(done)); }
  void Cancel(uint64_t run) override { ScriptRunner::Get().Cancel(run); }
  void CancelUnlessStarted(uint64_t run) override { ScriptRunner::Get().CancelUnlessStarted(run); }
  void Declare(std::vector<config::ProgramEntry> programs) override {
    if (service_) service_->SetDeclaredProgramsOfKind(config::ScriptKindName(ScriptKind::kWidget), std::move(programs));
  }
  config::WidgetClock Now() override {
    return {(base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(), base::Time::Now().InMillisecondsSinceUnixEpoch()};
  }
  std::string ClockText() override { return LiveClockText(base::Time::Now()); }

 private:
  raw_ptr<ConfigService> service_ = nullptr;  // set back to null in Detach, before the service goes
};

}  // namespace

ScriptWidgetsPlatform::~ScriptWidgetsPlatform() = default;

// static
ScriptWidgets& ScriptWidgets::Get() {
  static base::NoDestructor<ScriptWidgets> instance(std::make_unique<BrowserScriptWidgetsPlatform>());
  return *instance;
}

ScriptWidgets::ScriptWidgets(std::unique_ptr<ScriptWidgetsPlatform> platform) : platform_(std::move(platform)) {
  // A window that closes may have been the last one that shows a slot.
  places_.set_removal_callback(base::BindRepeating(&ScriptWidgets::LookSoon, weak_.GetWeakPtr()));
}

ScriptWidgets::~ScriptWidgets() = default;

void ScriptWidgets::Attach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_ == service) return;
  if (service_) Detach(service_);
  service_ = service;
  platform_->SetService(service);
  if (!service) return;
  // Unretained: the subscription is a member, and goes with this object.
  files_changed_ = service->Subscribe(base::BindRepeating(&ScriptWidgets::FilesChanged, base::Unretained(this)));
  FilesChanged();
}

void ScriptWidgets::Detach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service || service_ != service) return;
  files_changed_ = base::CallbackListSubscription();
  service_ = nullptr;
  platform_->SetService(nullptr);
  timer_.Stop();
  bool changed = false;
  Cancel(source_.Follow(config::LayoutResolved(), config::CommandContext(), &changed));
  // The runner quits next and tells of no end any more. Nothing may wait for one.
  source_.Forget();
  runs_.clear();
  declared_.reset();
  if (changed) changed_.Notify();
}

base::CallbackListSubscription ScriptWidgets::AddPlace(base::RepeatingCallback<void(config::WidgetSlotsShown*)> ask) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  base::CallbackListSubscription subscription = places_.Add(std::move(ask));
  LookSoon();
  return subscription;
}

base::CallbackListSubscription ScriptWidgets::OnChanged(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return changed_.Add(std::move(callback));
}

void ScriptWidgets::LookSoon() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (look_posted_) return;
  look_posted_ = true;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ScriptWidgets::Look, weak_.GetWeakPtr()));
}

void ScriptWidgets::FilesChanged() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const config::LayoutResolved* layout = platform_->Layout();
  if (!layout) return;
  bool changed = false;
  Cancel(source_.Follow(*layout, platform_->Places(), &changed));
  Declare(platform_->ProgramsRefusal());
  if (!changed) return;
  changed_.Notify();
  LookSoon();
}

void ScriptWidgets::SecretChanged(const std::string& name) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Cancel(source_.SecretChanged(name));
  LookSoon();
}

void ScriptWidgets::Look() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  look_posted_ = false;
  timer_.Stop();
  const std::string refusal = platform_->ProgramsRefusal();
  if (!refusal.empty()) {
    bool changed = false;
    Cancel(source_.StopAll(&changed));
    Declare(refusal);
    if (changed) changed_.Notify();
    return;  // the switch says when to look again
  }
  Declare(refusal);
  if (!source_.HasPrograms()) return;
  config::WidgetSlotsShown shown;
  places_.Notify(&shown);
  // What still waits, or whose files or secrets are being looked at, is not started for nobody. A program that runs goes on: its text is there when a sidebar is shown again.
  for (const uint64_t token : source_.Unseen(shown)) {
    if (const auto found = runs_.find(token); found != runs_.end()) platform_->CancelUnlessStarted(found->second);
  }
  const size_t at_once = config::LimitsFor(ScriptKind::kWidget).at_once;
  for (const std::string& id : source_.Due(platform_->Now(), shown)) {
    if (source_.Busy() >= at_once) break;  // a run that ends looks again
    Start(id);
  }
  timer_.Start(FROM_HERE, base::Milliseconds(source_.NextLookMs(platform_->Now(), shown)), base::BindOnce(&ScriptWidgets::Look, base::Unretained(this)));
}

void ScriptWidgets::Start(const std::string& id) {
  std::optional<config::WidgetRun> run = source_.Begin(id, platform_->Now());
  if (!run) return;
  ScriptRequest request;
  request.kind = ScriptKind::kWidget;
  request.id = run->id;
  request.declared_in = platform_->DeclaredIn(run->file);
  if (request.declared_in.empty()) {  // no config folder: safe mode
    source_.Abandon(run->token);
    return;
  }
  request.argv = std::move(run->argv);
  request.secrets = std::move(run->secrets);
  const std::optional<uint64_t> secrets = request.secrets.empty() ? std::nullopt : std::optional<uint64_t>(SecretsGeneration());
  runs_[run->token] = platform_->Run(std::move(request), base::BindOnce(&ScriptWidgets::Ended, weak_.GetWeakPtr(), run->token, secrets));
}

void ScriptWidgets::Ended(uint64_t token, std::optional<uint64_t> secrets, ScriptResult result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  runs_.erase(token);
  if (config::WidgetRunWasNotMade(result.skipped, result.cancelled)) {
    // Tried again at the next look and not at once: whoever kept it from running may still do so. A run that was stopped made room for another.
    source_.Abandon(token);
    if (result.cancelled || result.skipped == config::kCancelledMessage) LookSoon();
    return;
  }
  source_.NotePath(token, result.resolved);  // the look that follows declares it
  if (secrets && *secrets != SecretsGeneration()) {
    // A secret was changed while it ran, and SecretChanged is not told yet: it may have been given the old value.
    source_.Abandon(token, /*due_now=*/true);
    LookSoon();
    return;
  }
  config::WidgetRunEnd end;
  end.ok = result.ok();
  end.started = result.started;
  end.refused = !result.skipped.empty();
  end.at = platform_->ClockText();
  if (end.ok) {
    end.out = std::move(result.out);
  } else {
    end.what = result.skipped.empty() ? result.FailureText(ScriptKind::kWidget) : result.skipped;
  }
  if (source_.End(token, end)) changed_.Notify();
  LookSoon();
}

void ScriptWidgets::Cancel(const std::vector<uint64_t>& tokens) {
  for (const uint64_t token : tokens) {
    const auto found = runs_.find(token);
    if (found != runs_.end()) platform_->Cancel(found->second);
  }
}

void ScriptWidgets::Declare(const std::string& refusal) {
  const config::LayoutResolved* layout = platform_->Layout();
  if (!layout) return;
  std::vector<config::ProgramEntry> programs = config::LayoutProgramEntries(*layout, refusal, source_.Paths(), source_.Refusals());
  if (declared_ == programs) return;
  declared_ = programs;
  platform_->Declare(std::move(programs));
}

}  // namespace crescent
