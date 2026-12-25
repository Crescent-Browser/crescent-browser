// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/entry_sync_host.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "components/prefs/pref_service.h"
#include "crescent/command_file_entries.h"
#include "crescent/config_service.h"
#include "crescent/link_file_routes.h"
#include "crescent/workspace_prefs.h"

namespace crescent {

namespace {

// kEntrySyncPref: {"id":<of the notes>,"count":"<number>","vault":<id>,"left":[<file>...]}. What cannot be read is as if it were not there: the notes then count for what they say.
sync::EntryKept ReadKept(const PrefService* local) {
  sync::EntryKept kept;
  if (!local || !local->FindPreference(kEntrySyncPref)) return kept;
  const base::DictValue& stored = local->GetDict(kEntrySyncPref);
  kept.checkpoint = ReadEntryCheckpoint(local);
  if (const std::string* const vault = stored.FindString("vault")) kept.vault = *vault;
  if (const base::ListValue* const left = stored.FindList("left")) {
    for (const base::Value& file : *left) {
      if (file.is_string()) kept.left.push_back(file.GetString());
    }
  }
  return kept;
}

base::DictValue KeptDict(const sync::EntryKept& kept) {
  base::DictValue stored;
  if (kept.checkpoint) {
    stored.Set("id", kept.checkpoint->id);
    stored.Set("count", base::NumberToString(kept.checkpoint->count));
  }
  stored.Set("vault", kept.vault);
  base::ListValue left;
  for (const std::string& file : kept.left) left.Append(file);
  stored.Set("left", std::move(left));
  return stored;
}

int64_t Now() { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }

}  // namespace

EntrySyncHost::Options::Options() = default;
EntrySyncHost::Options::Options(Options&&) = default;
EntrySyncHost::Options& EntrySyncHost::Options::operator=(Options&&) = default;
EntrySyncHost::Options::~Options() = default;

EntrySyncHost::EntrySyncHost(Options options)
    : options_(std::move(options)), kept_(ReadKept(options_.local_state)), host_(provider_.table(), kept_, sync::EntryFileAdapters(FileRouteNormalizer(), CommandSiteNormalizer())), told_(host_.view()) {}

EntrySyncHost::~EntrySyncHost() { Cancel(); }

void EntrySyncHost::Cancel() {
  if (cancel_) cancel_->data.store(true);
}

base::CallbackListSubscription EntrySyncHost::Subscribe(base::RepeatingClosure callback) { return subscribers_.Add(std::move(callback)); }

void EntrySyncHost::Look() {
  const sync::EntryPlace place = options_.place.Run();
  if (host_.busy()) {
    host_.Look(place, Now());  // another pass follows this one
    if (host_.cancelled()) Cancel();
    Tell();
    return;
  }
  cancel_ = base::MakeRefCounted<ConfigEntriesCancel>(std::in_place, false);
  Go(host_.Look(place, Now()));
}

void EntrySyncHost::PlaceMayHaveChanged() {
  if (host_.busy() && host_.BegunElsewhere(options_.place.Run())) Look();
}

void EntrySyncHost::Go(sync::EntryTask task) {
  const int run = ++run_;
  next_look_.Stop();
  watch_.Stop();
  const bool first = Keep();
  if (task.kind == sync::EntryTask::Kind::kNone) {
    if (const std::optional<int64_t> in = host_.look_in()) next_look_.Start(FROM_HERE, base::Milliseconds(*in), base::BindOnce(&EntrySyncHost::Look, base::Unretained(this)));
    Tell();
    return;
  }
  watch_.Start(FROM_HERE, kTaskTimeout, base::BindOnce(&EntrySyncHost::GiveUp, base::Unretained(this)));
  if (first) {
    options_.local_state->CommitPendingWrite(base::BindOnce(&EntrySyncHost::CarryOut, weak_.GetWeakPtr(), run, std::move(task)));
  } else {
    CarryOut(run, std::move(task));
  }
  Tell();
}

void EntrySyncHost::CarryOut(int run, sync::EntryTask task) {
  using Kind = sync::EntryTask::Kind;
  if (run != run_) return;
  ConfigService* const config = options_.config.Run();
  if (!config) return;  // the browser is quitting
  if (task.kind == Kind::kAsk) {
    std::function<bool()> still_wanted = [cancel = cancel_] { return !cancel->data.load(); };
    // With a file it is a command of what that file says, and the vault pulls before it makes one. What the person edits or undoes meanwhile is not sent.
    if (!task.file.empty()) still_wanted = ConfigEntryStillSends(config->config_folder(), task.file, task.folder, task.marker, task.change.step, cancel_, commands_, task.modes);
    options_.call.Run(std::move(still_wanted), task.action, task.args, base::BindOnce(&EntrySyncHost::OnAnswer, weak_.GetWeakPtr(), run));
    return;
  }
  if (task.kind == Kind::kRead) {
    ConfigEntriesKnown known;
    known.checkpoint = task.checkpoint;
    known.rows = std::move(task.row_keys);
    known.place.emplace();
    known.place->vault = task.vault;
    known.place->device = task.device;
    known.place->told = std::move(task.told);
    config->ReadEntries(task.file, options_.notes_file, std::move(known), cancel_, base::BindOnce(&EntrySyncHost::OnRead, weak_.GetWeakPtr(), run));
  } else if (task.kind == Kind::kWrite) {
    config->WriteEntries(task.file, options_.notes_file, std::move(read_), std::move(task.steps), cancel_, base::BindOnce(&EntrySyncHost::OnWritten, weak_.GetWeakPtr(), run));
    read_ = ConfigEntriesRead();
  } else if (task.kind == Kind::kNote && task.change.kind == sync::EntryNoteChange::Kind::kSend) {
    config->NoteEntrySend(task.file, options_.notes_file, task.checkpoint, task.folder, task.modes, std::move(task.change), cancel_, base::BindOnce(&EntrySyncHost::OnNoted, weak_.GetWeakPtr(), run));
  } else if (task.kind == Kind::kNote) {  // what became of a command: also when the pass is over
    config->ChangeEntryNotes(options_.notes_file, task.checkpoint, base::BindOnce(&sync::ChangeEntryNote, std::move(task.change)),
                             base::BindOnce(&EntrySyncHost::OnNoted, weak_.GetWeakPtr(), run));
  }
}

void EntrySyncHost::OnAnswer(int run, std::string answer) {
  if (run == run_) Go(host_.Answered(answer, options_.place.Run(), Now()));
}

void EntrySyncHost::OnRead(int run, ConfigEntriesRead read) {
  if (run != run_) return;
  read_ = std::move(read);
  sync::EntryLook look;
  look.problem = read_.problem;
  look.settled = read_.settled;
  look.notes_lost = read_.notes_lost;
  look.folder_changed = read_.folder_changed;
  look.tell = read_.tell;
  look.left = read_.left;
  look.saves = read_.saves;
  look.set_aside = read_.set_aside;
  look.file = read_.file;
  look.modes = read_.modes;
  look.notes = read_.notes;
  Go(host_.Read(std::move(look), options_.place.Run(), Now()));
}

void EntrySyncHost::OnWritten(int run, ConfigEntriesWritten written) {
  if (run != run_) return;
  sync::EntryWritten done;
  done.problem = std::move(written.problem);
  done.set_aside = std::move(written.set_aside);
  done.result = std::move(written.result);
  done.files = std::move(written.files);
  done.notes = std::move(written.notes);
  Go(host_.Written(std::move(done), options_.place.Run(), Now()));
}

void EntrySyncHost::OnNoted(int run, ConfigEntryNotes noted) {
  if (run != run_) return;
  commands_ = std::move(noted.commands);
  sync::EntryNoted done;
  done.problem = std::move(noted.problem);
  done.changed = noted.changed;
  done.notes = std::move(noted.notes);
  Go(host_.Noted(std::move(done), options_.place.Run(), Now()));
}

void EntrySyncHost::GiveUp() {
  Cancel();
  host_.GiveUp();
  Go(sync::EntryTask());
}

base::RepeatingClosure EntrySyncHost::AnswerTo(std::vector<sync::EntryShown> asked, bool use_here) {
  return base::BindRepeating(&EntrySyncHost::OnPressed, weak_.GetWeakPtr(), std::move(asked), use_here);
}

void EntrySyncHost::OnPressed(const std::vector<sync::EntryShown>& asked, bool use_here) {
  host_.Answer(asked, use_here);
  Look();
}

bool EntrySyncHost::Keep() {
  const sync::EntryKept& now = host_.kept();
  if (now == kept_ || !options_.local_state || !options_.local_state->FindPreference(kEntrySyncPref)) return false;
  const bool more = std::ranges::any_of(now.left, [this](const std::string& file) { return std::ranges::find(kept_.left, file) == kept_.left.end(); });
  kept_ = now;
  options_.local_state->SetDict(kEntrySyncPref, KeptDict(kept_));
  if (!more) options_.local_state->CommitPendingWrite();  // otherwise the caller asks for it, and waits
  return more;
}

void EntrySyncHost::Tell() {
  if (host_.view() == told_) return;
  told_ = host_.view();
  subscribers_.Notify();
}

}  // namespace crescent
