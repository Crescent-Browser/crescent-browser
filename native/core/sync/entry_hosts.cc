// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/entry_hosts.h"

#include <algorithm>
#include <utility>

#include "native/core/sync/entry_modes.h"
#include "native/core/sync/entry_tables.h"

namespace crescent::sync {

namespace {

void AddNew(const std::vector<std::string>& from, std::vector<std::string>* to) {
  for (const std::string& text : from) {
    if (std::find(to->begin(), to->end(), text) == to->end()) to->push_back(text);
  }
}

}  // namespace

EntryHosts::EntryHosts(const crescent_crypto* crypto, EntryKept kept, std::vector<std::unique_ptr<EntryAdapter>> adapters) : kept_(std::move(kept)) {
  for (std::unique_ptr<EntryAdapter>& adapter : adapters) {
    File file;
    file.host = std::make_unique<EntryHost>(crypto, kept_, std::move(adapter));
    files_.push_back(std::move(file));
  }
  active_ = files_.size();
  Show();
}
EntryHosts::~EntryHosts() = default;

EntryHosts::File::File() = default;
EntryHosts::File::File(File&&) noexcept = default;
EntryHosts::File& EntryHosts::File::operator=(File&&) noexcept = default;
EntryHosts::File::~File() = default;

EntryTask EntryHosts::Look(const EntryPlace& place, int64_t now_ms) {
  if (busy()) {
    active().Look(place, now_ms);  // it keeps in mind to look again, and so does the round (soonest_)
    if (active().cancelled()) {
      stop_ = true;
      for (File& file : files_) file.host->ForgetPresses();  // also of a file whose turn did not come
    }
    Show();
    return EntryTask();
  }
  if (files_.empty()) return EntryTask();
  active_ = 0;
  stop_ = false;
  look_in_.reset();
  soonest_.reset();
  active().SetKept(kept_);
  return Go(active().Look(place, now_ms), place, now_ms);
}

EntryTask EntryHosts::Go(EntryTask task, const EntryPlace& place, int64_t now_ms) {
  for (;;) {
    kept_ = active().kept();
    if (task.kind != EntryTask::Kind::kNone) break;
    if (const std::optional<int64_t> due = active().look_in()) soonest_ = std::min(soonest_.value_or(*due), *due);
    if (stop_) {
      End(kEntryLookSoonMillis);
      break;
    }
    if (++active_ == files_.size()) {
      End(soonest_);
      break;
    }
    active().SetKept(kept_);
    task = active().Look(place, now_ms);
  }
  Show();
  return task;
}

void EntryHosts::End(std::optional<int64_t> look_in) {
  active_ = files_.size();
  look_in_ = look_in;
}

EntryTask EntryHosts::Answered(const std::string& answer, const EntryPlace& place, int64_t now_ms) {
  return busy() ? Go(active().Answered(answer, place, now_ms), place, now_ms) : EntryTask();
}

EntryTask EntryHosts::Read(EntryLook look, const EntryPlace& place, int64_t now_ms) {
  if (!busy()) return EntryTask();
  for (File& file : files_) {
    file.notes_lost = file.notes_lost || look.notes_lost;
    file.folder_changed = file.folder_changed || look.folder_changed;
  }
  look.notes_lost = std::exchange(files_[active_].notes_lost, false);
  look.folder_changed = std::exchange(files_[active_].folder_changed, false);
  return Go(active().Read(std::move(look), place, now_ms), place, now_ms);
}

EntryTask EntryHosts::Written(EntryWritten written, const EntryPlace& place, int64_t now_ms) {
  return busy() ? Go(active().Written(std::move(written), place, now_ms), place, now_ms) : EntryTask();
}

EntryTask EntryHosts::Noted(EntryNoted noted, const EntryPlace& place, int64_t now_ms) {
  return busy() ? Go(active().Noted(std::move(noted), place, now_ms), place, now_ms) : EntryTask();
}

void EntryHosts::GiveUp() {
  if (!busy()) return;
  active().GiveUp();
  kept_ = active().kept();
  End(0);
  Show();
}

void EntryHosts::Answer(const std::vector<EntryShown>& asked, bool use_here) {
  for (File& file : files_) file.host->Answer(asked, use_here);  // each knows its own entries, and no other
  Show();
}

void EntryHosts::Show() {
  EntryView all;
  if (!files_.empty()) {
    all.on = files_.front().host->view().on;
    all.available = files_.front().host->view().available;
  }
  std::vector<std::string> problems;
  for (const File& file : files_) {
    const EntryView& one = file.host->view();
    all.paused = all.paused || one.paused;
    all.waiting = all.waiting || one.waiting;
    if (!one.problem.empty()) AddNew({one.problem}, &problems);
    all.entries.insert(all.entries.end(), one.entries.begin(), one.entries.end());
    AddNew(one.notices, &all.notices);
    AddNew(one.saves, &all.saves);
    AddNew(one.on_its_way, &all.on_its_way);
  }
  for (const std::string& problem : problems) all.problem += (all.problem.empty() ? "" : " ") + problem;
  all.left = kept_.left;
  view_ = std::move(all);
}

std::vector<std::unique_ptr<EntryAdapter>> EntryFileAdapters(config::PatternNormalizer normalizer, config::SiteNormalizer site_normalizer) {
  std::vector<std::unique_ptr<EntryAdapter>> all;
  all.push_back(MakeSettingsAdapter());
  all.push_back(MakeRulesAdapter(normalizer));
  all.push_back(MakeCommandsAdapter(std::move(site_normalizer), {}));
  all.push_back(MakeMenusAdapter(EntryCommands()));
  all.push_back(MakeLayoutAdapter(EntryCommands()));
  all.push_back(MakeModesAdapter(std::move(normalizer)));
  return all;
}

}  // namespace crescent::sync
