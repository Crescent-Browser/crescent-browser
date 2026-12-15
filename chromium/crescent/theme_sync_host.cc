// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/theme_sync_host.h"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>

#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/location.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "crescent/read_regular_file.h"
#include "crescent/theme_files.h"
#include "crescent/theme_sync_files.h"
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent {

struct ThemeSyncPass {
  int run = 0;
  // What the file sequence is given.
  base::FilePath config_folder;
  base::FilePath defaults_folder;
  base::FilePath memory_file;
  std::string vault;
  std::string device;
  std::string records;
  std::set<std::string> confirm;
  bool refuse = false;
  int64_t now_ms = 0;
  sync::ThemeStandings before;
  // Taken from the host and given back.
  sync::ThemeMemory memory;
  sync::ThemeMemory saved;
  bool loaded = false;
  sync::ThemeQuietTime quiet;
  sync::ThemeRetries retries;
  base::Time began;
  int offs = 0;                 // how often sync had been seen off when the pass was made
  bool turn_off_first = false;  // it was off since the last pass
  bool turn_off_after = false;  // it was off while this one ran
  bool may_write = false;       // turning off: an interrupted take may be finished
  // What the pass did.
  bool planned = false;
  sync::ThemeStandings standings;
  std::vector<sync::ThemeStep> commands;
  size_t next = 0;
  sync::ThemeBase base_before;
  std::optional<sync::ThemeMarker> marker;  // the one in the themes folder
  bool wrote = false;
  bool sent = false;
  std::optional<int64_t> due_ms;
  std::string problem;
};

namespace {

constexpr size_t kMaxMemoryBytes = 1024 * 1024;
constexpr char kFolderProblem[] = "Themes aren't synced: the themes folder is a link, or can't be read.";
constexpr char kMemoryProblem[] = "Themes aren't synced: this computer can't save its sync notes.";

std::string FreshId() { return base::ToLowerASCII(base::HexEncode(base::RandBytesAsVector(16))); }

void LoadMemory(ThemeSyncPass* pass) {
  if (pass->loaded) return;
  std::string text;
  // Anything but a whole memory is none, which deletes nothing.
  if (ReadRegularFile(pass->memory_file, kMaxMemoryBytes, &text) == ReadOutcome::kOk) sync::ReadThemeMemory(text, &pass->memory);
  pass->saved = pass->memory;
  pass->loaded = true;
}

bool SaveMemory(ThemeSyncPass* pass) {
  if (!sync::ThemeMemoryNeedsSaving(pass->saved, pass->memory)) return true;
  const std::string text = sync::WriteThemeMemory(pass->memory);
  if (text.empty() || !base::ImportantFileWriter::WriteFileAtomically(pass->memory_file, text)) return false;
  pass->saved = pass->memory;
  return true;
}

// Finishes the takes that were cut short, before their folders are read. Returns the themes that stay unfinished.
std::set<std::string> FinishTakes(ThemeSyncPass* pass, const sync::Crypto& crypto) {
  sync::ThemeMemory& memory = pass->memory;
  const std::optional<sync::ThemeMarker> found = ReadThemeMarker(pass->config_folder);
  std::set<std::string> unfinished;
  for (auto it = memory.taking.begin(); it != memory.taking.end();) {
    const auto& [id, taking] = *it;
    // In another themes folder than it was made in, there is nothing of it.
    const bool elsewhere = found && !memory.marker.empty() && found->folder != memory.marker.folder;
    const std::string what = "finish " + taking.backup;
    bool finished = elsewhere;
    if (!finished && pass->retries.May(id, what, pass->now_ms)) {
      finished = FinishInterruptedTake(pass->config_folder, crypto, id, taking, base::Time::Now());
      if (finished) {
        pass->retries.Done(id);
        pass->wrote = true;
      } else {
        pass->retries.Failed(id, what, pass->now_ms);
      }
    }
    if (finished) {
      it = memory.taking.erase(it);
    } else {
      unfinished.insert(id);
      ++it;
    }
  }
  return unfinished;
}

// A step that changes files here.
ThemeWrite WriteStep(ThemeSyncPass* pass, const sync::Crypto& crypto, const sync::ThemeStep& step) {
  ThemeWrite outcome = ThemeWrite::kFailed;
  switch (step.action) {
    case sync::ThemeStep::Action::kDownload:
      outcome = DownloadTheme(pass->config_folder, step.id, step.content);
      if (outcome == ThemeWrite::kDone) pass->quiet.Wrote(step.id, step.content, pass->now_ms);
      break;
    case sync::ThemeStep::Action::kTake:
      // The take is saved before any file is replaced, so a crash in the middle of it is finished at the next look.
      outcome = TakeTheme(pass->config_folder, crypto, step.id, step.expected, step.content, base::Time::Now(), [pass, &step](const std::string& backup) {
        pass->memory.taking[step.id] = sync::ThemeTaking{step.expected, step.hash, backup};
        if (SaveMemory(pass)) return true;
        pass->problem = kMemoryProblem;
        return false;
      });
      if (outcome != ThemeWrite::kUnfinished) pass->memory.taking.erase(step.id);
      if (outcome == ThemeWrite::kDone) pass->quiet.Wrote(step.id, step.content, pass->now_ms);
      break;
    case sync::ThemeStep::Action::kRemove:
      outcome = RemoveTheme(pass->config_folder, crypto, step.id, step.expected, base::Time::Now());
      if (outcome == ThemeWrite::kDone) pass->quiet.Removed(step.id);
      break;
    case sync::ThemeStep::Action::kNone:
    case sync::ThemeStep::Action::kSend:
    case sync::ThemeStep::Action::kTombstone:
      break;
  }
  return outcome;
}

// Plans, saves what must be saved before anything is changed, and does the steps that only change files here.
std::unique_ptr<ThemeSyncPass> PlanOnFiles(std::unique_ptr<ThemeSyncPass> pass) {
  LoadMemory(pass.get());
  sync::ThemeMemory& memory = pass->memory;
  if (pass->turn_off_first) sync::TurnOffThemeMemory(&memory);
  sync::BindThemeMemory(&memory, pass->vault, pass->device, pass->config_folder.AsUTF8Unsafe());
  if (pass->refuse) sync::RefuseThemeDeletions(&memory);
  if (!pass->confirm.empty()) sync::ConfirmThemeDeletions(&memory, std::vector<std::string>(pass->confirm.begin(), pass->confirm.end()));

  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  const std::set<std::string> unfinished = FinishTakes(pass.get(), crypto);
  SweepThemeLeftovers(pass->config_folder, unfinished, pass->began);
  sync::ThemeSyncInput input;
  if (!sync::ReadThemeRecords(provider.table(), pass->records, &input)) {
    if (!SaveMemory(pass.get())) pass->problem = kMemoryProblem;
    return pass;
  }
  std::set<std::string> remembered, known;
  for (const auto& [id, entry] : memory.base) remembered.insert(id);
  known = remembered;
  for (const auto& [id, record] : input.records) known.insert(id);
  const ShippedThemes shipped = ReadShippedThemes(pass->defaults_folder);
  ThemeSnapshot snapshot = ReadThemeSnapshot(pass->config_folder, shipped.files, known);
  if (snapshot.themes == sync::ThemesDir::kUnusable) {
    pass->problem = SaveMemory(pass.get()) ? kFolderProblem : kMemoryProblem;
    return pass;
  }
  for (const std::string& id : unfinished) {
    if (const auto folder = snapshot.folders.find(id); folder != snapshot.folders.end()) folder->second.held = true;
  }
  std::set<std::string> recent;
  if (snapshot.themes == sync::ThemesDir::kReady) recent = pass->quiet.Apply(&snapshot.folders, remembered, pass->now_ms);
  input.themes = snapshot.themes;
  input.folders = std::move(snapshot.folders);
  sync::ThemePass plan = sync::PlanThemePass(provider.table(), std::move(input), snapshot.marker, FreshId(), &memory);
  pass->marker = snapshot.marker;
  if (plan.folder_changed && !memory.marker.empty() && WriteThemeMarker(pass->config_folder, memory.marker)) pass->marker = memory.marker;
  if (!SaveMemory(pass.get())) {
    pass->problem = kMemoryProblem;
    return pass;
  }
  pass->planned = true;
  pass->base_before = memory.base;

  std::set<std::string> writing = unfinished;  // the themes a failed write is still remembered for
  for (sync::ThemeStep& step : plan.steps) {
    if (step.action == sync::ThemeStep::Action::kSend || step.action == sync::ThemeStep::Action::kTombstone) {
      pass->commands.push_back(std::move(step));
      continue;
    }
    bool done = true;
    bool cannot_write = false;
    if (step.action != sync::ThemeStep::Action::kNone) {
      writing.insert(step.id);
      const std::string what = base::NumberToString(static_cast<int>(step.action)) + " " + step.expected + " " + step.hash;
      ThemeWrite outcome = ThemeWrite::kFailed;
      if (pass->retries.May(step.id, what, pass->now_ms)) {
        outcome = WriteStep(pass.get(), crypto, step);
        if (outcome == ThemeWrite::kFailed || outcome == ThemeWrite::kUnfinished) {
          pass->retries.Failed(step.id, what, pass->now_ms);
        } else {
          pass->retries.Done(step.id);
        }
      }
      done = outcome == ThemeWrite::kDone;
      cannot_write = outcome == ThemeWrite::kFailed || outcome == ThemeWrite::kUnfinished;
    }
    if (done) {
      sync::FinishThemePassStep(step, &memory);
      if (step.action != sync::ThemeStep::Action::kNone) pass->wrote = true;
    }
    if (cannot_write) {
      pass->standings[step.id] = sync::ThemeStanding{step.id, false, "CANNOT_WRITE"};
    } else {
      sync::NoteThemeStanding(step, recent.count(step.id) > 0, done, pass->before, &pass->standings);
    }
  }
  for (const std::string& id : unfinished) pass->standings[id] = sync::ThemeStanding{id, false, "CANNOT_WRITE"};
  pass->retries.Keep(writing);
  const std::optional<int64_t> quiet = pass->quiet.NextDue(pass->now_ms);
  const std::optional<int64_t> retry = pass->retries.NextDue(pass->now_ms);
  pass->due_ms = quiet && retry ? std::min(*quiet, *retry) : quiet ? quiet : retry;
  return pass;
}

std::unique_ptr<ThemeSyncPass> SaveOnFiles(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->turn_off_after) sync::TurnOffThemeMemory(&pass->memory);
  // The marker is renewed only after a pass that changed which themes are remembered, their versions or what may delete, so a quiet pass wakes no watcher. It is
  // written before the memory: a crash between the two leaves a marker ahead of the memory, which is harmless. A themes folder put in place of the one the plan
  // read is not stamped with this one's marker: the next pass sees that it is another.
  if (pass->planned && sync::ThemeBaseMoved(pass->base_before, pass->memory.base) && ReadThemeMarker(pass->config_folder) == pass->marker) {
    const sync::ThemeMarker next = sync::NextThemeMarker(pass->memory, pass->marker, FreshId());
    if (WriteThemeMarker(pass->config_folder, next)) pass->memory.marker = next;
  }
  if (!SaveMemory(pass.get())) pass->problem = kMemoryProblem;
  return pass;
}

std::unique_ptr<ThemeSyncPass> TurnOffOnFiles(std::unique_ptr<ThemeSyncPass> pass) {
  LoadMemory(pass.get());
  sync::TurnOffThemeMemory(&pass->memory);
  if (pass->may_write && !pass->memory.taking.empty()) {
    sync::providers::OpenSslCrypto provider;
    FinishTakes(pass.get(), sync::Crypto(provider.table()));
  }
  SaveMemory(pass.get());
  return pass;
}

std::optional<base::DictValue> Answer(const std::string& text) {
  std::optional<base::DictValue> answer = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!answer || !answer->FindBool("ok").value_or(false)) return std::nullopt;
  return answer;
}

}  // namespace

ThemeSyncHost::ThemeSyncHost(Options options) : options_(std::move(options)) {}
ThemeSyncHost::~ThemeSyncHost() = default;

void ThemeSyncHost::Start() {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ThemeSyncHost::Look, weak_.GetWeakPtr()));
}

base::CallbackListSubscription ThemeSyncHost::Subscribe(base::RepeatingClosure callback) { return subscribers_.Add(std::move(callback)); }

void ThemeSyncHost::Show(View view) {
  if (view == view_) return;
  view_ = std::move(view);
  subscribers_.Notify();
}

bool ThemeSyncHost::Stopped() const {
  const Place place = options_.place.Run();
  return !place.on || !place.available || place.held;
}

std::unique_ptr<ThemeSyncPass> ThemeSyncHost::NewPass() {
  auto pass = std::make_unique<ThemeSyncPass>();
  pass->run = run_;
  pass->config_folder = options_.config_folder;
  pass->defaults_folder = options_.defaults_folder;
  pass->memory_file = options_.memory_file;
  pass->vault = vault_;
  pass->device = device_;
  pass->now_ms = (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds();
  pass->before = view_.standings;
  pass->memory = memory_;
  pass->saved = saved_;
  pass->loaded = loaded_;
  pass->quiet = quiet_;
  pass->retries = retries_;
  pass->began = base::Time::Now();
  pass->offs = offs_;
  pass->turn_off_first = offs_ != offs_applied_;
  return pass;
}

void ThemeSyncHost::Look() {
  const Place place = options_.place.Run();
  if (!place.on) ++offs_;
  if (busy_) {
    if (base::TimeTicks::Now() - started_ < kPassTimeout) {
      again_ = true;
      return;
    }
    // Given up on. What it already saved is newer than what is held here, so it is read again.
    ++run_;
    busy_ = false;
    loaded_ = false;
  }
  if (!place.on) {
    TurnOff(place);
    return;
  }
  if (!timer_.IsRunning()) timer_.Start(FROM_HERE, kLookEvery, base::BindRepeating(&ThemeSyncHost::Look, base::Unretained(this)));
  View view = view_;
  view.on = true;
  view.available = place.available;
  if (!place.available) {
    view.standings.clear();
    view.ask_delete.clear();
    view.problem.clear();
    Show(std::move(view));
    return;
  }
  Show(std::move(view));
  if (place.held) return;
  busy_ = true;
  started_ = base::TimeTicks::Now();
  options_.call.Run("status", "{}", base::BindOnce(&ThemeSyncHost::OnStatus, weak_.GetWeakPtr(), run_));
}

void ThemeSyncHost::TurnOff(const Place& place) {
  timer_.Stop();
  soon_.Stop();
  due_.Stop();
  retries_ = sync::ThemeRetries();
  confirm_.clear();
  refuse_ = false;
  View view;
  view.available = place.available;
  Show(std::move(view));
  quiet_ = sync::ThemeQuietTime();
  if (loaded_ && !memory_.on && memory_.confirmed.empty() && (memory_.taking.empty() || !place.available)) return;
  busy_ = true;
  started_ = base::TimeTicks::Now();
  std::unique_ptr<ThemeSyncPass> pass = NewPass();
  pass->may_write = place.available;
  options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&TurnOffOnFiles, std::move(pass)),
                                                   base::BindOnce(&ThemeSyncHost::OnTurnedOff, weak_.GetWeakPtr()));
}

void ThemeSyncHost::OnTurnedOff(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->run != run_) return;
  memory_ = std::move(pass->memory);
  saved_ = std::move(pass->saved);
  loaded_ = true;
  offs_applied_ = pass->offs;
  if (pass->wrote && options_.wrote_themes) options_.wrote_themes.Run();
  End();
}

void ThemeSyncHost::OnStatus(int run, std::string answer) {
  if (run != run_) return;
  started_ = base::TimeTicks::Now();  // each answer is progress
  const std::optional<base::DictValue> status = Answer(answer);
  const std::string* vault = status ? status->FindString("vault") : nullptr;
  const std::string* device = status ? status->FindString("device") : nullptr;
  if (!vault || !device || vault->empty() || device->empty() || Stopped()) {
    End();
    return;
  }
  vault_ = *vault;
  device_ = *device;
  options_.call.Run("themeRecords", "{}", base::BindOnce(&ThemeSyncHost::OnRecords, weak_.GetWeakPtr(), run_));
}

void ThemeSyncHost::OnRecords(int run, std::string answer) {
  if (run != run_) return;
  started_ = base::TimeTicks::Now();
  if (!Answer(answer) || Stopped()) {
    End();
    return;
  }
  std::unique_ptr<ThemeSyncPass> pass = NewPass();
  pass->records = std::move(answer);
  pass->confirm = std::exchange(confirm_, {});
  pass->refuse = std::exchange(refuse_, false);
  options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&PlanOnFiles, std::move(pass)),
                                                   base::BindOnce(&ThemeSyncHost::OnPlanned, weak_.GetWeakPtr()));
}

void ThemeSyncHost::OnPlanned(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->run != run_) return;
  started_ = base::TimeTicks::Now();
  RunCommands(std::move(pass));
}

void ThemeSyncHost::RunCommands(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->next >= pass->commands.size() || Stopped()) {
    Save(std::move(pass));
    return;
  }
  const std::string command = pass->commands[pass->next].command;
  options_.call.Run("command", command, base::BindOnce(&ThemeSyncHost::OnCommand, weak_.GetWeakPtr(), std::move(pass)));
}

void ThemeSyncHost::OnCommand(std::unique_ptr<ThemeSyncPass> pass, std::string answer) {
  if (pass->run != run_) return;
  started_ = base::TimeTicks::Now();
  const sync::ThemeStep& step = pass->commands[pass->next];
  const bool ok = Answer(answer).has_value();
  if (ok) {
    sync::FinishThemePassStep(step, &pass->memory);
    pass->sent = true;
  }
  sync::NoteThemeStanding(step, /*recent=*/false, ok, pass->before, &pass->standings);
  ++pass->next;
  RunCommands(std::move(pass));
}

void ThemeSyncHost::Save(std::unique_ptr<ThemeSyncPass> pass) {
  // What was not sent keeps what was said of it.
  for (size_t i = pass->next; i < pass->commands.size(); ++i) {
    sync::NoteThemeStanding(pass->commands[i], /*recent=*/true, /*done=*/false, pass->before, &pass->standings);
  }
  pass->turn_off_after = offs_ != pass->offs;
  options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&SaveOnFiles, std::move(pass)),
                                                   base::BindOnce(&ThemeSyncHost::OnSaved, weak_.GetWeakPtr()));
}

void ThemeSyncHost::OnSaved(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->run != run_) return;
  memory_ = std::move(pass->memory);
  saved_ = std::move(pass->saved);
  loaded_ = true;
  quiet_ = std::move(pass->quiet);
  retries_ = std::move(pass->retries);
  offs_applied_ = pass->offs;
  View view = view_;
  view.problem = pass->problem;
  if (pass->planned) {
    view.standings = std::move(pass->standings);
    view.ask_delete = sync::ThemesAwaitingDeletion(view.standings);
  }
  if (refuse_ || !confirm_.empty()) view.ask_delete.clear();  // answered while this pass ran
  const bool wrote = pass->wrote;
  const bool sent = pass->sent;
  const std::optional<int64_t> due = pass->due_ms;
  Show(std::move(view));
  if (wrote && options_.wrote_themes) options_.wrote_themes.Run();
  if (sent) soon_.Start(FROM_HERE, kLookAfterCommand, base::BindOnce(&ThemeSyncHost::Look, base::Unretained(this)));
  if (due) due_.Start(FROM_HERE, base::Milliseconds(*due), base::BindOnce(&ThemeSyncHost::Look, base::Unretained(this)));
  End();
}

void ThemeSyncHost::End() {
  busy_ = false;
  if (std::exchange(again_, false)) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ThemeSyncHost::Look, weak_.GetWeakPtr()));
  }
}

void ThemeSyncHost::DeleteEverywhere(std::vector<std::string> ids) {
  confirm_.insert(ids.begin(), ids.end());
  refuse_ = false;
  View view = view_;
  view.ask_delete.clear();
  Show(std::move(view));
  Look();
}

base::RepeatingClosure ThemeSyncHost::DeleteEverywhereAnswer() {
  return base::BindRepeating(&ThemeSyncHost::DeleteEverywhere, weak_.GetWeakPtr(), view_.ask_delete);
}

void ThemeSyncHost::BringBack() {
  confirm_.clear();
  refuse_ = true;
  View view = view_;
  view.ask_delete.clear();
  Show(std::move(view));
  Look();
}

}  // namespace crescent
