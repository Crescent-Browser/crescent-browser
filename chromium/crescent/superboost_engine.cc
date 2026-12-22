// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_engine.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/logging.h"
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
  std::map<std::string, std::string> fingerprints;
  std::map<std::string, std::vector<std::string>> urls;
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

SuperBoostEngine::SuperBoostEngine(base::FilePath config_folder, config::Os os, scoped_refptr<base::SequencedTaskRunner> blocking_runner)
    : config_folder_(std::move(config_folder)),
      os_(os),
      runner_(std::move(blocking_runner)),
      snapshot_(std::make_shared<const SuperBoostSnapshot>()),
      registered_urls_(std::make_shared<const std::set<std::string>>()) {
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
  // The last good snapshot goes with the read: a boost whose files stop reading cleanly keeps its version in it.
  runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadSuperBoosts, config_folder_, os_, SuperBoostSnapshot(*snapshot_)),
                                      base::BindOnce(&SuperBoostEngine::OnRead, weak_factory_.GetWeakPtr()));
}

void SuperBoostEngine::OnRead(SuperBoostSnapshot read) {
  read_pending_ = false;
  has_read_ = true;
  ++reads_;
  NoteRefused(&read);
  std::string key = SuperBoostSnapshotKey(read);
  if (key != snapshot_key_) {
    snapshot_key_ = std::move(key);
    snapshot_ = std::make_shared<const SuperBoostSnapshot>(std::move(read));
    ++snapshot_generation_;
    changed_.Notify();
  }
  // Also on the first read, which may find nothing: a loader that is waiting has then nothing to take, and is told so.
  Register();
  if (rescan_) Rescan();
}

void SuperBoostEngine::SetLoader(SuperBoostLoader* loader) {
  // A pass that was under way belongs to the loader that went.
  pass_factory_.InvalidateWeakPtrs();
  pass_.reset();
  registering_ = false;
  register_again_ = false;
  registered_.clear();
  registered_by_id_.clear();
  registered_for_ = -1;
  loader_ = loader;
  registered_urls_ = std::make_shared<const std::set<std::string>>();
  // The pages are told whether anything was registered or not: with a loader they may put a boost on a page, and without one they cannot.
  changed_.Notify();
  if (loader_) Register();
}

void SuperBoostEngine::Register() {
  if (!loader_ || !has_read_) return;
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
    const auto have = registered_.find(id);
    if (have == registered_.end() || have->second != fingerprint) {
      pass->scripts.push_back(std::move(script));
      pass->to_replace.insert(id);
    }
    std::vector<std::string> urls;
    for (const SuperBoostCss& css : registration.css) urls.push_back(css.url);
    pass->urls[id] = std::move(urls);
    pass->fingerprints[id] = std::move(fingerprint);
  }
  for (const auto& [id, fingerprint] : registered_) {
    if (!pass->fingerprints.contains(id)) pass->to_remove.insert(id);
  }
  pass_ = std::move(pass);
  registering_ = true;
  StepRemove();
}

void SuperBoostEngine::StepRemove() {
  if (pass_->to_remove.empty()) {
    StepReplace();
    return;
  }
  std::set<std::string> ids = pass_->to_remove;
  loader_->Remove(std::move(ids), base::BindOnce(&SuperBoostEngine::OnRemoved, pass_factory_.GetWeakPtr()));
}

void SuperBoostEngine::OnRemoved(bool ok) {
  if (!ok) {
    FinishPass(false);
    return;
  }
  for (const std::string& id : pass_->to_remove) {
    registered_.erase(id);
    registered_by_id_.erase(id);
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
  loader_->Replace(std::move(scripts), std::move(ids), base::BindOnce(&SuperBoostEngine::OnReplaced, pass_factory_.GetWeakPtr()));
}

void SuperBoostEngine::OnReplaced(bool ok) {
  for (const std::string& id : pass_->to_replace) {
    if (ok) {
      registered_[id] = pass_->fingerprints[id];
      registered_by_id_[id] = pass_->urls[id];
    } else {
      // Not known to be there, and not known to be gone: asked again at the next pass.
      registered_.erase(id);
      registered_by_id_.erase(id);
    }
  }
  FinishPass(ok);
}

void SuperBoostEngine::FinishPass(bool ok) {
  if (!ok) LOG(WARNING) << "Crescent: the SuperBoost extension did not take a change to its scripts.";
  pass_.reset();
  registering_ = false;
  ++passes_;
  registered_for_ = ok ? pass_generation_ : -1;
  PublishRegistered();
  // A change that came while this pass ran, or one that this pass did not see, is taken up now. A pass that failed is not repeated until something changes.
  if (register_again_ || (ok && pass_generation_ != snapshot_generation_)) Register();
}

void SuperBoostEngine::PublishRegistered() {
  auto urls = std::make_shared<std::set<std::string>>();
  for (const auto& [id, list] : registered_by_id_) urls->insert(list.begin(), list.end());
  if (*urls == *registered_urls_) return;
  registered_urls_ = std::move(urls);
  changed_.Notify();
}

}  // namespace crescent
