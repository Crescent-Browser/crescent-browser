// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_engine.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/logging.h"
#include <native/core/config/migrations.h>
#include "crescent/superboost_read.h"
#include "crescent/superboost_scripts.h"

namespace crescent {

// One registration pass: what to remove, and what to register (with the fingerprint each will have once the loader has taken it).
struct SuperBoostEngine::Pass {
  Pass() = default;
  Pass(const Pass&) = delete;
  Pass& operator=(const Pass&) = delete;
  ~Pass() = default;

  std::set<std::string> to_remove;
  extensions::UserScriptList scripts;
  std::set<std::string> to_replace;
  std::map<std::string, std::string> fingerprints;           // of every script the plan wants, by id
  std::map<std::string, SuperBoostRegistration> registrations;  // of every stylesheet script the plan wants, by id
};

namespace {

// Two registrations with the same fingerprint are the same script to Chromium: the same pages, frames and stylesheets (an address holds a hash of the text).
std::string FingerprintOf(const SuperBoostRegistration& registration) {
  std::string out = registration.all_frames ? "all" : "top";
  for (const std::string& pattern : registration.patterns) out += "\x1f" + pattern;
  out += "\x1e";
  for (const SuperBoostCss& css : registration.css) out += "\x1f" + css.url;
  return out;
}

// The same for a boost's script: a change of the shim, of one byte of the code, of where or when it runs is another fingerprint.
std::string FingerprintOfScript(const SuperBoostScriptRun& run) {
  std::string out = run.script.all_frames ? "all" : "top";
  out += "\x1f" + std::to_string(static_cast<int>(run.script.run_at)) + "\x1f" + run.script.world_id;
  for (const std::string& pattern : run.script.patterns) out += "\x1f" + pattern;
  out += "\x1e" + config::Sha256Hex(run.shim) + "\x1f" + config::Sha256Hex(run.code);
  return out;
}

// A boost that is for pages Chromium takes none of the sites of (a pattern it refuses, such as a bad punycode label) cannot be registered, and is not applied by the
// browser either: the status says so, in place of a boost that is on and does nothing.
void NoteRefused(SuperBoostSnapshot* snapshot) {
  for (SuperBoostEntry& entry : snapshot->boosts) {
    if (!entry.applies || !SuperBoostIsRegistered(entry.file)) continue;
    SuperBoostRegistration registration;
    registration.script_id = std::string(kSuperBoostCssScriptIdBase) + entry.file.id;
    registration.patterns = config::BoostMatchPatterns(entry.file);
    std::vector<std::string> refused;
    if (BuildSuperBoostCssScript(registration, &refused)) continue;
    entry.applies = false;
    entry.status.state = SuperBoostState::kNoPage;
    entry.status.message = "Chromium does not take its sites.";
    for (SuperBoostStatus& status : snapshot->statuses) {
      if (status.id == entry.file.id) status = entry.status;
    }
  }
}

}  // namespace

SuperBoostEngine::SuperBoostEngine(base::FilePath config_folder, config::Os os, scoped_refptr<base::SequencedTaskRunner> blocking_runner,
                                   base::FilePath home_folder)
    : config_folder_(std::move(config_folder)),
      home_folder_(std::move(home_folder)),
      os_(os),
      runner_(std::move(blocking_runner)),
      snapshot_(std::make_shared<const SuperBoostSnapshot>()),
      registered_(std::make_shared<const SuperBoostRegisteredSet>()) {
  snapshot_key_ = SuperBoostSnapshotKey(*snapshot_);
}

SuperBoostEngine::~SuperBoostEngine() = default;

base::CallbackListSubscription SuperBoostEngine::Subscribe(base::RepeatingClosure callback) { return changed_.Add(std::move(callback)); }

void SuperBoostEngine::Rescan() {
  if (read_pending_) {
    rescan_ = true;
    return;
  }
  read_pending_ = true;
  rescan_ = false;
  checked_ = gate_.approvals;
  // The last good snapshot goes with the read: a boost whose files stop reading cleanly keeps its version in it.
  runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadSuperBoosts, config_folder_, os_, SuperBoostSnapshot(*snapshot_), home_folder_),
                                      base::BindOnce(&SuperBoostEngine::OnRead, weak_factory_.GetWeakPtr()));
}

void SuperBoostEngine::OnRead(SuperBoostSnapshot read) {
  read_pending_ = false;
  has_read_ = true;
  ++reads_;
  NoteRefused(&read);
  std::string key = SuperBoostSnapshotKey(read);
  const bool other = key != snapshot_key_;
  if (other) {
    snapshot_key_ = std::move(key);
    snapshot_ = std::make_shared<const SuperBoostSnapshot>(std::move(read));
  }
  const std::vector<std::string> revoked = DropOutdatedApprovals();
  SuperBoostFillGate(*snapshot_, &gate_);
  if (other || !revoked.empty()) {
    ++snapshot_generation_;
    changed_.Notify();
  }
  // Also on the first read, which may find nothing: a loader that is waiting has then nothing to take, and is told so.
  Register();
  if (!revoked.empty() && revoked_) revoked_.Run(revoked);
  if (rescan_) Rescan();
}

std::vector<std::string> SuperBoostEngine::DropOutdatedApprovals() {
  std::vector<std::string> revoked;
  if (gate_.safe_mode) return revoked;
  for (const auto& [id, approval] : gate_.approvals) {
    const SuperBoostEntry* entry = snapshot_->Find(id);
    if (!entry || !SuperBoostApprovalOutdated(*entry, approval)) continue;
    if (const auto was = checked_.find(id); was == checked_.end() || was->second != approval) {
      rescan_ = true;  // approved while this read ran: the next one says
      continue;
    }
    revoked.push_back(id);
  }
  for (const std::string& id : revoked) gate_.approvals.erase(id);
  return revoked;
}

void SuperBoostEngine::SetScriptGate(SuperBoostScriptGate gate) {
  if (gate.safe_mode == gate_.safe_mode && gate.unsupported == gate_.unsupported && gate.approvals == gate_.approvals) return;
  gate_ = std::move(gate);
  SuperBoostFillGate(*snapshot_, &gate_);
  ++snapshot_generation_;
  changed_.Notify();
  Register();
}

void SuperBoostEngine::SetLoader(SuperBoostLoader* loader) {
  // A pass that was under way belongs to the loader that went.
  pass_factory_.InvalidateWeakPtrs();
  answer_timer_.Stop();
  retry_timer_.Stop();
  retry_after_ = base::TimeDelta();
  pass_.reset();
  registering_ = false;
  register_again_ = false;
  fingerprints_.clear();
  maybe_scripts_.clear();
  acknowledged_.clear();
  possible_.clear();
  registered_for_ = -1;
  loader_ = loader;
  registered_ = std::make_shared<const SuperBoostRegisteredSet>();
  // The pages are told whether anything was registered or not: with a loader they may put a boost on a page, and without one they cannot.
  changed_.Notify();
  if (loader_) Register();
}

namespace {

void AddOnce(std::vector<SuperBoostRegistration>* list, const SuperBoostRegistration& registration) {
  if (std::ranges::find(*list, registration) == list->end()) list->push_back(registration);
}

}  // namespace

void SuperBoostEngine::Register() {
  if (!loader_ || !has_read_) return;
  retry_timer_.Stop();
  if (registering_) {
    register_again_ = true;
    return;
  }
  const std::shared_ptr<const SuperBoostSnapshot> current = snapshot_;
  pass_generation_ = snapshot_generation_;
  register_again_ = false;
  auto pass = std::make_unique<Pass>();
  for (const SuperBoostRegistration& registration : PlanRegistrations(*current)) {
    std::unique_ptr<extensions::UserScript> script = BuildSuperBoostCssScript(registration, nullptr);
    if (!script) continue;
    const std::string id = script->id();
    std::string fingerprint = FingerprintOf(registration);
    const auto have = fingerprints_.find(id);
    // A script that a pass left in an unknown state is asked for again, whatever it was.
    if (have == fingerprints_.end() || have->second != fingerprint || possible_.contains(id)) {
      pass->scripts.push_back(std::move(script));
      pass->to_replace.insert(id);
    }
    pass->fingerprints[id] = std::move(fingerprint);
    pass->registrations[id] = registration;
  }
  // The boosts' scripts that are to run. Their worlds are set up first, those of boosts whose scripts the browser puts on each document too.
  std::set<std::string> worlds;
  for (const SuperBoostScriptRun& run : PlanSuperBoostScripts(*current, gate_)) {
    if (!run.script.main_world) worlds.insert(run.script.world_id);
    if (!run.registered) continue;
    std::unique_ptr<extensions::UserScript> script = BuildSuperBoostUserScript(run.script, run.shim, run.code, nullptr);
    if (!script) continue;
    const std::string id = script->id();
    std::string fingerprint = FingerprintOfScript(run);
    const auto have = fingerprints_.find(id);
    if (have == fingerprints_.end() || have->second != fingerprint) {
      pass->scripts.push_back(std::move(script));
      pass->to_replace.insert(id);
      maybe_scripts_.insert(id);
    }
    pass->fingerprints[id] = std::move(fingerprint);
  }
  loader_->ConfigureWorlds(worlds);
  for (const std::string& id : maybe_scripts_) {
    if (!pass->fingerprints.contains(id)) pass->to_remove.insert(id);
  }
  // What may be registered and is no longer wanted: what the loader took, and what a pass left in an unknown state.
  for (const auto& [id, fingerprint] : fingerprints_) {
    if (!pass->fingerprints.contains(id)) pass->to_remove.insert(id);
  }
  for (const auto& [id, versions] : possible_) {
    if (!pass->fingerprints.contains(id)) pass->to_remove.insert(id);
  }
  // From now on each of these may or may not be registered, until the loader says: a page that begins to load meanwhile may or may not be given its CSS.
  for (const std::string& id : pass->to_remove) {
    if (const auto found = acknowledged_.find(id); found != acknowledged_.end()) AddOnce(&possible_[id], found->second);
  }
  for (const std::string& id : pass->to_replace) {
    if (const auto found = acknowledged_.find(id); found != acknowledged_.end()) AddOnce(&possible_[id], found->second);
    // Only stylesheets: a script has no key that a page's tab looks for.
    if (const auto asked = pass->registrations.find(id); asked != pass->registrations.end()) AddOnce(&possible_[id], asked->second);
  }
  pass_ = std::move(pass);
  registering_ = true;
  PublishRegistered();
  StepRemove();
}

void SuperBoostEngine::StepRemove() {
  if (pass_->to_remove.empty()) {
    StepReplace();
    return;
  }
  std::set<std::string> ids = pass_->to_remove;
  StartAnswerTimer(/*replacing=*/false);
  loader_->Remove(std::move(ids), base::BindOnce(&SuperBoostEngine::OnRemoved, pass_factory_.GetWeakPtr()));
}

void SuperBoostEngine::OnRemoved(bool ok) {
  answer_timer_.Stop();
  if (!ok) {
    FinishPass(false);
    return;
  }
  for (const std::string& id : pass_->to_remove) {
    fingerprints_.erase(id);
    acknowledged_.erase(id);
    possible_.erase(id);
    maybe_scripts_.erase(id);
  }
  StepReplace();
}

void SuperBoostEngine::StepReplace() {
  if (pass_->scripts.empty()) {
    FinishPass(true);
    return;
  }
  // Taken out first: the loader may answer before it returns, and the answer ends the pass.
  extensions::UserScriptList scripts = std::move(pass_->scripts);
  std::set<std::string> ids = pass_->to_replace;
  StartAnswerTimer(/*replacing=*/true);
  loader_->Replace(std::move(scripts), std::move(ids), base::BindOnce(&SuperBoostEngine::OnReplaced, pass_factory_.GetWeakPtr()));
}

void SuperBoostEngine::OnReplaced(bool ok) {
  answer_timer_.Stop();
  for (const std::string& id : pass_->to_replace) {
    if (ok) {
      fingerprints_[id] = pass_->fingerprints[id];
      if (const auto asked = pass_->registrations.find(id); asked != pass_->registrations.end()) acknowledged_[id] = asked->second;
      possible_.erase(id);
    } else {
      // Not known to be there, and not known to be gone: asked again at the next pass, and meanwhile in `possible_`.
      fingerprints_.erase(id);
      acknowledged_.erase(id);
    }
  }
  FinishPass(ok);
}

void SuperBoostEngine::StartAnswerTimer(bool replacing) {
  replacing_ = replacing;
  answer_timer_.Start(FROM_HERE, timing_.answer, base::BindOnce(&SuperBoostEngine::OnAnswerTimeout, base::Unretained(this)));
}

void SuperBoostEngine::OnAnswerTimeout() {
  LOG(WARNING) << "Crescent: the SuperBoost extension did not answer a change to its scripts.";
  // A late answer is not listened to: what this pass asked for is taken as not known, and asked again.
  pass_factory_.InvalidateWeakPtrs();
  if (!registering_ || !pass_) return;
  if (replacing_) {
    OnReplaced(false);
  } else {
    FinishPass(false);
  }
}

void SuperBoostEngine::FinishPass(bool ok) {
  if (!ok) LOG(WARNING) << "Crescent: the SuperBoost extension did not take a change to its scripts.";
  answer_timer_.Stop();
  pass_.reset();
  registering_ = false;
  ++passes_;
  registered_for_ = ok ? pass_generation_ : -1;
  PublishRegistered();
  if (ok) retry_after_ = base::TimeDelta();
  // A change that came while this pass ran, or one that this pass did not see, is taken up now.
  if (register_again_ || (ok && pass_generation_ != snapshot_generation_)) {
    Register();
  } else if (!ok && loader_) {
    // A pass that failed is tried again, later each time, until the loader takes it: a person's boost is not to stay off because Chromium was busy once.
    retry_after_ = retry_after_.is_zero() ? timing_.retry_first : std::min(retry_after_ * 2, timing_.retry_max);
    retry_timer_.Start(FROM_HERE, retry_after_, base::BindOnce(&SuperBoostEngine::Retry, base::Unretained(this)));
  }
}

void SuperBoostEngine::Retry() { Register(); }

void SuperBoostEngine::PublishRegistered() {
  auto set = std::make_shared<SuperBoostRegisteredSet>();
  for (const auto& [id, registration] : acknowledged_) {
    if (!possible_.contains(id)) set->confirmed.push_back(registration);
  }
  for (const auto& [id, versions] : possible_) set->possible.insert(set->possible.end(), versions.begin(), versions.end());
  if (*set == *registered_) return;
  registered_ = std::move(set);
  changed_.Notify();
}

}  // namespace crescent
