// Copyright 2026 Crescent Authors. MIT License.
// Entry sync's files (see entry_files.h).
#include "native/core/sync/entry_files.h"

#include <algorithm>
#include <cerrno>
#include <optional>
#include <set>
#include <utility>

#include "native/core/config/loader.h"
#include "native/core/fs/publish.h"

namespace crescent::sync {

namespace {

constexpr unsigned kNewFileMode = 0600;
constexpr unsigned kOwnerWrites = 0200;

// Whether nothing is known of the entry but that it is there. The file layer cannot say whose a file is that could not be opened, so its word on that does not count then.
bool Unknown(const fs::Existing& found) {
  return found.why == fs::PublishWhy::kUnknownType || (!found.readable && !found.too_large && found.why != fs::PublishWhy::kNotRegular);
}

// Whether `folder` is there and is no folder: a link whose target is gone (a disk that is not mounted), say. A file in it is then not deleted: nothing is known of it.
bool LeadsNowhere(const std::string& folder) { return fs::KindOf(folder) != fs::PathKind::kAbsent && fs::FollowedKindOf(folder) != fs::PathKind::kFolder; }

// The name of the file in the folder that holds it: a mode's is in modes/.
std::string LeafOf(const std::string& file) { return file.substr(file.rfind('/') + 1); }

// Which file it is, for as long as it is in this folder: an exchange changes neither number. The time is there because a file system may give the number of a file that is gone to the next
// one, and because a program may write into the same file again. (Not the device: it can be another one after a restart.) Empty when it is no file, or cannot be told.
std::string FileId(const fs::Folder& folder, const std::string& name) {
  fs::EntryStat stat;
  if (folder.StatOfEntry(name, &stat) != fs::PathKind::kFile) return std::string();
  return std::to_string(stat.inode) + "." + std::to_string(stat.modified_ns);
}

// What a name holds, for settling: nothing, a plain file with this hash, something else, or it cannot be told.
struct Held {
  enum class Kind { kNothing, kText, kOther, kUnknown } kind = Kind::kUnknown;
  std::string text, hash, id;
  // The very file with this hash, where it is known which that was.
  bool Is(const std::string& wanted, const std::string& file) const { return kind == Kind::kText && hash == wanted && (file.empty() || id == file); }
};
Held LookAt(const fs::Folder& folder, const Crypto& crypto, const std::string& name) {
  Held held;
  fs::Existing found = fs::LookAtEntry(folder, name, config::kMaxUserFileBytes);
  if (!found.present) {
    held.kind = Held::Kind::kNothing;
  } else if (Unknown(found)) {
    held.kind = Held::Kind::kUnknown;
  } else if (found.why != fs::PublishWhy::kNone || found.too_large) {
    held.kind = Held::Kind::kOther;
  } else {
    held.id = FileId(folder, name);
    held.kind = held.id.empty() ? Held::Kind::kUnknown : Held::Kind::kText;
    held.hash = EntryVersion(crypto, found.bytes);
    held.text = std::move(found.bytes);
  }
  return held;
}

// The versions of a listing's entries; empty for one that has no value.
std::map<std::string, std::string> VersionsOf(const Crypto& crypto, const EntryListing& listing) {
  std::map<std::string, std::string> versions;
  for (const auto& [key, entry] : listing.here) versions[key] = entry.value.empty() ? std::string() : EntryVersion(crypto, entry.value);
  return versions;
}

// Why another entry than those of `changes` is held back in `after` and was not in `before`: a menu group that lost its title or its place takes its rows with it. Empty: none is.
std::string NewlyHeld(const EntryListing& before, const EntryListing& after, const std::map<std::string, std::string>& changes) {
  for (const auto& [key, entry] : after.here) {
    if (entry.problem.empty() || changes.count(key) != 0) continue;
    const auto had = before.here.find(key);
    if (had != before.here.end() && had->second.problem.empty()) return entry.problem;
  }
  return std::string();
}

// Whether `after` is `before` with exactly `changes` made, as the reader of the file sees it.
bool OnlyThese(const Crypto& crypto, const EntryListing& before, const EntryListing& after, const std::map<std::string, std::string>& changes) {
  if (after.warnings > before.warnings) return false;
  std::map<std::string, std::string> expected = VersionsOf(crypto, before);
  for (const auto& [key, version] : changes) {
    if (version == kEntryDeleted) {
      expected.erase(key);
      continue;
    }
    expected[key] = version;
    const auto entry = after.here.find(key);
    if (entry == after.here.end() || !(entry->second.problem.empty() || EntryHeldFromSending(entry->second.problem))) return false;
  }
  if (!NewlyHeld(before, after, changes).empty()) return false;
  return VersionsOf(crypto, after) == expected;
}

EntryWrite OutcomeOf(const fs::PublishResult& published) {
  switch (published.verdict) {
    case fs::PublishVerdict::kWritten:
      return EntryWrite::kWritten;
    case fs::PublishVerdict::kChanged:
      return EntryWrite::kChanged;
    case fs::PublishVerdict::kRefused:
      return published.why == fs::PublishWhy::kReadOnly ? EntryWrite::kReadOnly : EntryWrite::kNotPlain;
    case fs::PublishVerdict::kNoExchange:
      return EntryWrite::kNoExchange;
    case fs::PublishVerdict::kBackupExists:  // no backup is asked for
    case fs::PublishVerdict::kFailed:
      return EntryWrite::kFailed;
  }
  return EntryWrite::kFailed;
}

// The new text and the intent for it, without the name of the file beside; none when no step can be made.
struct Candidate {
  std::string text;
  EntryIntent intent;
};
// The steps that change the file, in an order that never leaves a menu row without its group on the way: what goes, the deepest first, and then what comes, a group before its rows.
std::vector<const EntryStep*> InOrder(const EntryAdapter& adapter, const std::vector<EntryStep>& steps) {
  std::vector<const EntryStep*> removals, takes;
  for (const EntryStep& step : steps) {
    const std::optional<EntryKey> key = ParseEntryKey(step.key);
    if (!key || !adapter.Owns(*key)) continue;
    if (step.action == EntryStep::Action::kRemove) removals.push_back(&step);
    if (step.action == EntryStep::Action::kTake) takes.push_back(&step);
  }
  const auto before = [](const EntryStep* a, const EntryStep* b) { return a->key < b->key; };
  std::sort(removals.begin(), removals.end(), [&before](const EntryStep* a, const EntryStep* b) { return before(b, a); });
  std::sort(takes.begin(), takes.end(), before);
  removals.insert(removals.end(), takes.begin(), takes.end());
  return removals;
}

// One step after another, each judged by the reader, for a file where not all of them can be made: the others are not held for the ones that cannot.
Candidate OneByOne(const Crypto& crypto, const EntryAdapter& adapter, std::string text, EntryListing now, const std::vector<const EntryStep*>& steps, std::map<std::string, std::string>* held) {
  Candidate made;
  made.text = std::move(text);
  for (const EntryStep* step : steps) {
    const bool take = step->action == EntryStep::Action::kTake;
    const EntryKey key = *ParseEntryKey(step->key);
    const std::optional<std::string> value = take ? std::optional<std::string>(step->value) : std::nullopt;
    std::optional<std::string> next = adapter.Edit(made.text, key, value);
    std::optional<EntryListing> after = next ? adapter.List(*next) : std::nullopt;
    std::string reason = next ? kEntryNotEditable : adapter.WhyNot(made.text, key, value);
    if (after) {
      const std::map<std::string, std::string> change = {{step->key, take ? EntryVersion(crypto, step->value) : std::string(kEntryDeleted)}};
      if (OnlyThese(crypto, now, *after, change)) {
        made.text = std::move(*next);
        made.intent.entries.insert(change.begin(), change.end());
        now = std::move(*after);
        continue;
      }
      const auto entry = after->here.find(step->key);
      const std::string others = NewlyHeld(now, *after, change);
      if (take && entry != after->here.end() && !entry->second.problem.empty() && entry->second.problem != kEntryHasMistake) {
        reason = entry->second.problem;
      } else if (!others.empty()) {
        reason = others == kEntryNoGroup ? std::string(kEntryHoldsRows) : others;
      }
    }
    (*held)[step->key] = std::move(reason);
  }
  return made;
}

// All steps at once. False: one cannot be made, or the reader sees something else than these changes.
bool AllTogether(const Crypto& crypto, const EntryAdapter& adapter, const std::string& text, const EntryListing& before, const std::vector<const EntryStep*>& steps, Candidate* made) {
  *made = Candidate();
  made->text = text;
  for (const EntryStep* step : steps) {
    const bool take = step->action == EntryStep::Action::kTake;
    std::optional<std::string> next = adapter.Edit(made->text, *ParseEntryKey(step->key), take ? std::optional<std::string>(step->value) : std::nullopt);
    if (!next) return false;
    made->text = std::move(*next);
    made->intent.entries[step->key] = take ? EntryVersion(crypto, step->value) : std::string(kEntryDeleted);
  }
  const std::optional<EntryListing> after = adapter.List(made->text);
  return after && OnlyThese(crypto, before, *after, made->intent.entries);
}

std::optional<Candidate> CandidateFor(const Crypto& crypto, const EntryAdapter& adapter, const EntryFile& seen, const std::vector<EntryStep>& steps, std::map<std::string, std::string>* held) {
  const bool present = seen.state == EntryFileState::kReady;
  const std::string old_text = present ? seen.text : adapter.NewText();
  // The plan was made with what the reader said then. What a menu row starts is said by files of their own (commands.jsonc and local/commands.jsonc), which may have changed since.
  std::optional<EntryListing> again = present ? adapter.List(seen.text) : std::nullopt;
  const EntryListing now = again ? std::move(*again) : seen.listing;
  std::vector<const EntryStep*> ordered = InOrder(adapter, steps);
  std::erase_if(ordered, [&now, held](const EntryStep* step) {
    const auto here = now.here.find(step->key);
    if (step->action != EntryStep::Action::kRemove || here == now.here.end()) return false;
    std::string own = EntryOwnFor(step->key, &here->second);
    if (own.empty() && !now.commands_known && here->second.problem == kEntryUnknownCommand) own = here->second.problem;  // it may start a program: it waits until that is known
    if (!own.empty()) (*held)[step->key] = EntryStaysFor(own, /*gone=*/true);
    return !own.empty();
  });
  Candidate made;
  if (!AllTogether(crypto, adapter, old_text, now, ordered, &made)) {
    // Two that only work together, such as two panels that change their mods, are not held for one that cannot be edited: that one is left out, and the rest tried together once more.
    std::vector<const EntryStep*> rest;
    std::map<std::string, std::string> out;
    for (const EntryStep* step : ordered) {
      const EntryKey key = *ParseEntryKey(step->key);
      const std::optional<std::string> value = step->action == EntryStep::Action::kTake ? std::optional<std::string>(step->value) : std::nullopt;
      if (adapter.Edit(old_text, key, value)) rest.push_back(step);
      else out[step->key] = adapter.WhyNot(old_text, key, value);
    }
    if (!out.empty() && AllTogether(crypto, adapter, old_text, now, rest, &made)) {
      held->insert(out.begin(), out.end());
    } else {
      made = OneByOne(crypto, adapter, old_text, now, ordered, held);
    }
  }
  if (made.intent.entries.empty()) return std::nullopt;
  if (made.text == seen.text) {
    for (const auto& [key, version] : made.intent.entries) (*held)[key] = kEntryNotEditable;
    return std::nullopt;
  }
  made.intent.from = present ? EntryVersion(crypto, seen.text) : std::string();
  made.intent.to = EntryVersion(crypto, made.text);
  return made;
}

// Before notes with other bases are saved. The marker is flushed too: after a power failure notes that know a later one would take the folder for an older copy.
bool Marked(const fs::Folder& folder, const MarkEntryFolder& mark, const EntryNotes& notes, EntryNotes* next) {
  if (!mark || next->entries == notes.entries) return true;
  if (!mark(next)) return false;
  const int flushed = folder.Flush();
  return flushed == 0 || flushed == ENOTSUP;
}

}  // namespace

EntryFile ReadEntryFile(const fs::Folder& folder, const EntryAdapter& adapter) {
  EntryFile file;
  file.folder = folder.Id();
  if (!file.folder) return file;
  fs::Existing found = fs::LookAtEntry(folder, LeafOf(adapter.FileName()), config::kMaxUserFileBytes);
  if (!found.present) {
    file.state = EntryFileState::kNotThere;
  } else if (Unknown(found)) {
    file.state = EntryFileState::kUnreadable;
  } else if (found.why != fs::PublishWhy::kNone) {
    file.state = EntryFileState::kNotPlain;
  } else if (found.too_large) {
    file.state = EntryFileState::kTooLarge;
  } else if (std::optional<EntryListing> listing = adapter.List(found.bytes)) {
    file.state = EntryFileState::kReady;
    file.listing = std::move(*listing);
    file.text = std::move(found.bytes);
    file.writable = (found.mode & kOwnerWrites) != 0;
  } else {
    file.state = EntryFileState::kDoesNotParse;
  }
  return file;
}

std::vector<EntryStep> WritableEntrySteps(const crescent_crypto* crypto, const EntryAdapter& adapter, const EntryFile& seen, std::vector<EntryStep> steps, std::map<std::string, std::string>* held) {
  held->clear();
  if (!seen.Usable()) return steps;
  try {
    CandidateFor(Crypto(crypto), adapter, seen, steps, held);
  } catch (...) {
    held->clear();  // the write will say it
  }
  for (EntryStep& step : steps) {
    if (held->count(step.key) != 0) step.action = EntryStep::Action::kNone;
  }
  return steps;
}

std::string EntryCommandFiles(const crescent_crypto* crypto, const std::string& config_folder) {
  std::string files;
  for (const char* const name : {"commands.jsonc", "local/commands.jsonc"}) {
    std::string bytes;
    const fs::ReadOutcome outcome = fs::ReadRegularFile(config_folder + "/" + name, config::kMaxUserFileBytes, &bytes);
    files += std::to_string(static_cast<int>(outcome)) + (outcome == fs::ReadOutcome::kOk ? EntryVersion(Crypto(crypto), bytes) : std::string());
    if (outcome == fs::ReadOutcome::kAbsent && LeadsNowhere(config_folder + "/local")) files += "?";
    files += ".";
  }
  return files;
}

bool EntryStillAsPlanned(const crescent_crypto* crypto, const EntryFile& now, const EntryStep& step) {
  if (!now.Usable()) return false;
  const auto entry = now.listing.here.find(step.key);
  if (entry == now.listing.here.end()) {
    const std::optional<EntryKey> key = ParseEntryKey(step.key);
    return step.here.empty() && key && now.listing.unread.count(key->kind) == 0;
  }
  return !step.here.empty() && entry->second.problem.empty() && !entry->second.value.empty() && EntryVersion(Crypto(crypto), entry->second.value) == step.here;
}

EntryWriteResult WriteEntryFile(const fs::Folder& folder, const std::string& config_folder, const crescent_crypto* table, const EntryAdapter& adapter, const EntryFile& seen, const std::vector<EntryStep>& steps,
                                const std::function<bool()>& keep_copy, const SetEntryAside& set_aside, const SaveEntryNotes& save_notes, EntryNotes* notes,
                                const std::function<bool()>& still_wanted, const MarkEntryFolder& mark) {
  EntryWriteResult result;
  auto end = [&result](EntryWrite outcome, std::string detail = std::string()) {
    result.outcome = outcome;
    result.detail = std::move(detail);
    return result;
  };
  auto save = [&](EntryNotes next) {
    if (!save_notes(&next)) return false;
    *notes = std::move(next);
    return true;
  };
  try {
    const std::string file = adapter.FileName(), name = LeafOf(file);
    if (notes->intents.count(file) != 0) {
      result.settled = false;
      return end(EntryWrite::kUnsettled);
    }
    if (std::none_of(steps.begin(), steps.end(), [](const EntryStep& step) { return step.action == EntryStep::Action::kTake || step.action == EntryStep::Action::kRemove; })) {
      return end(EntryWrite::kNothing);
    }
    if (!seen.Usable()) return end(EntryWrite::kNotPlain, "the file was not usable when it was read");
    if (seen.folder && folder.Id() != seen.folder) return end(EntryWrite::kChanged, "another folder has the place of the one that was read");
    const std::optional<Candidate> candidate = CandidateFor(Crypto(table), adapter, seen, steps, &result.held);
    if (!candidate) return end(EntryWrite::kNothing);
    if (!seen.writable) return end(EntryWrite::kReadOnly);
    if (const int error = folder.Flush(); error != 0) return end(error == ENOTSUP ? EntryWrite::kNoFlush : EntryWrite::kFailed, "the folder could not be flushed");
    if (!keep_copy()) return end(EntryWrite::kNoCopy);

    std::string beside;
    bool noted = false, given_up = false;
    fs::PublishRequest request;
    request.name = name;
    request.text = candidate->text;
    request.new_mode = kNewFileMode;
    request.max_old_bytes = config::kMaxUserFileBytes;
    request.refuse_read_only = true;
    request.keep_displaced = true;
    request.flush_to_drive = true;
    request.may_link = false;
    request.expect_absent = seen.state == EntryFileState::kNotThere;
    request.expects = [&seen](const std::string& bytes) { return bytes == seen.text; };
    request.before_rename = [&](const std::string& temp) {
      EntryNotes next = *notes;
      EntryIntent intent = candidate->intent;
      intent.temp = temp;
      intent.from_file = FileId(folder, name);
      intent.to_file = FileId(folder, temp);
      intent.folder = config_folder;
      intent.folder_id = EntryFolderId(folder);
      if (intent.folder_id.empty()) return false;
      if (intent.to_file.empty() || intent.from_file.empty() != intent.from.empty()) return false;  // the file came or went, or it cannot be looked at
      beside = temp;
      next.intents[file] = std::move(intent);
      noted = save(std::move(next));
      return noted;
    };
    request.before_publish = [&](const std::string&) {
      given_up = still_wanted && !still_wanted();
      return !given_up;
    };
    const fs::PublishResult published = fs::PublishFile(folder, request);
    if (!noted) {
      result.settled = beside.empty();  // a save that failed may have left the intent on the disk
      return end(beside.empty() ? OutcomeOf(published) : EntryWrite::kNotNoted, published.detail);
    }

    const bool written = published.verdict == fs::PublishVerdict::kWritten;
    if (published.displaced && !written) {  // exchanged, and taken back or not: what is there now decides
      // Not asked whether the pass is still wanted. The exchange that can be left to do puts a save of the person's back in its place, and writes nothing of another computer's. With the
      // switch off there may be no next pass for a long time, and the save would stay beside the file under a name nobody knows, with the new text in its place.
      result.settled = SettleEntryFile(folder, config_folder, table, adapter, set_aside, save_notes, notes, /*still_wanted=*/nullptr, mark);
      return end(OutcomeOf(published), published.detail);
    }
    // The intent goes only when nothing of the write is left, and when the names are on the disk: after a power failure the old text would else look like an edit, and be sent. Else it
    // stays, and SettleEntryFile looks again.
    if (published.displaced) set_aside(beside, EntryAside::kReplaced);  // whether it is gone from there is looked at below
    EntryNotes next = *notes;
    if (written) {
      result.text = candidate->text;
      FinishEntryIntent(file, &next);
    } else {
      next.intents.erase(file);
    }
    result.settled = folder.Kind(beside) == fs::PathKind::kAbsent && folder.Flush() == 0 && Marked(folder, mark, *notes, &next) && save(std::move(next));
    if (given_up) return end(EntryWrite::kChanged, "the pass that planned this was given up");
    return end(OutcomeOf(published), published.detail);
  } catch (...) {
    result.settled = notes->intents.count(adapter.FileName()) == 0;
    return end(EntryWrite::kFailed, "the new text could not be made");
  }
}

EntryWriteResult RemoveEntryFile(const fs::Folder& folder, const std::string& config_folder, const crescent_crypto* table, const EntryAdapter& adapter, const EntryFile& seen, const std::string& key,
                                 const std::function<bool()>& keep_copy, const SetEntryAside& set_aside, const SaveEntryNotes& save_notes, EntryNotes* notes, const std::function<bool()>& still_wanted,
                                 const MarkEntryFolder& mark) {
  EntryWriteResult result;
  auto end = [&result](EntryWrite outcome, std::string detail = std::string()) {
    result.outcome = outcome;
    result.detail = std::move(detail);
    return result;
  };
  auto save = [&](EntryNotes next) {
    if (!save_notes(&next)) return false;
    *notes = std::move(next);
    return true;
  };
  try {
    const std::string file = adapter.FileName(), name = LeafOf(file);
    if (notes->intents.count(file) != 0) {
      result.settled = false;
      return end(EntryWrite::kUnsettled);
    }
    if (seen.state != EntryFileState::kReady) return end(EntryWrite::kNotPlain, "the file was not usable when it was read");
    if (seen.folder && folder.Id() != seen.folder) return end(EntryWrite::kChanged, "another folder has the place of the one that was read");
    if (!seen.writable) return end(EntryWrite::kReadOnly);
    if (const int error = folder.Flush(); error != 0) return end(error == ENOTSUP ? EntryWrite::kNoFlush : EntryWrite::kFailed, "the folder could not be flushed");
    if (!keep_copy()) return end(EntryWrite::kNoCopy);

    const Crypto crypto(table);
    bool noted = false, tried = false, given_up = false;
    fs::PublishRequest request;
    request.name = name;
    request.backup_name = fs::PublishTempName();
    request.max_old_bytes = config::kMaxUserFileBytes;
    request.refuse_read_only = true;
    request.expects = [&seen](const std::string& bytes) { return bytes == seen.text; };
    request.before_rename = [&](const std::string& temp) {
      EntryNotes next = *notes;
      EntryIntent intent;
      intent.from = EntryVersion(crypto, seen.text);
      intent.temp = temp;
      intent.entries[key] = kEntryDeleted;
      intent.from_file = FileId(folder, name);
      intent.folder = config_folder;
      intent.folder_id = EntryFolderId(folder);
      if (intent.folder_id.empty() || intent.from_file.empty()) return false;
      next.intents[file] = std::move(intent);
      tried = true;
      noted = save(std::move(next));
      return noted;
    };
    request.before_publish = [&](const std::string&) {
      given_up = still_wanted && !still_wanted();
      return !given_up;
    };
    const fs::PublishResult taken = fs::TakeFileAway(folder, request, folder);
    if (!noted) {
      result.settled = !tried;  // a save that failed may have left the intent on the disk
      return end(tried ? EntryWrite::kNotNoted : OutcomeOf(taken), taken.detail);
    }
    const bool written = taken.verdict == fs::PublishVerdict::kWritten;
    if (!written && folder.Kind(request.backup_name) != fs::PathKind::kAbsent) {  // it changed at the last moment, and could not be given its name again
      result.settled = SettleEntryFile(folder, config_folder, table, adapter, set_aside, save_notes, notes, /*still_wanted=*/nullptr, mark);
      return end(OutcomeOf(taken), taken.detail);
    }
    result.removed = written;
    if (written) set_aside(request.backup_name, EntryAside::kReplaced);  // whether it is gone from there is looked at below
    EntryNotes next = *notes;
    if (written) {
      FinishEntryIntent(file, &next);
    } else {
      next.intents.erase(file);
    }
    result.settled = folder.Kind(request.backup_name) == fs::PathKind::kAbsent && folder.Flush() == 0 && Marked(folder, mark, *notes, &next) && save(std::move(next));
    if (given_up) return end(EntryWrite::kChanged, "the pass that planned this was given up");
    return end(OutcomeOf(taken), taken.detail);
  } catch (...) {
    result.settled = notes->intents.count(adapter.FileName()) == 0;
    return end(EntryWrite::kFailed, "the file could not be taken away");
  }
}

EntryNotesRead ReadEntryNotesFile(const fs::Folder& folder, const std::string& name, EntryNotes* notes) {
  *notes = EntryNotes();
  if (!folder.ok()) return EntryNotesRead::kUnreadable;
  std::string text;
  int error = 0;
  unsigned long names = 0;
  unsigned long long size = 0;
  switch (folder.ReadEntry(name, kMaxEntryNotesBytes, &text, &error, &names, &size)) {
    case fs::ReadOutcome::kOk:
      return ReadEntryNotes(text, notes);
    case fs::ReadOutcome::kAbsent:
      return EntryNotesRead::kOk;
    case fs::ReadOutcome::kTooLarge:
      return EntryNotesRead::kDamaged;
    case fs::ReadOutcome::kNotRegular:
    case fs::ReadOutcome::kFailed:
      break;
  }
  return EntryNotesRead::kUnreadable;
}

bool SaveEntryNotesFile(const fs::Folder& folder, const std::string& name, EntryNotes* notes) {
  EntryNotes next = *notes;
  ++next.count;
  const std::string text = WriteEntryNotes(next);
  if (text.empty() || !folder.ok()) return false;
  const std::string fresh = name + ".new";  // this file's own: what a stop left there was never the notes
  if (folder.Kind(fresh) != fs::PathKind::kAbsent && folder.Unlink(fresh) != 0) return false;
  bool made = false;
  if (folder.WriteNewFileWithMode(fresh, kNewFileMode, text, &made, /*to_drive=*/true) != 0 || folder.RenameEntry(fresh, name) != 0) {
    if (made) folder.Unlink(fresh);
    return false;
  }
  if (folder.Flush() != 0) return false;
  *notes = std::move(next);
  return true;
}

std::string EntryFolderId(const fs::Folder& folder) {
  const std::optional<fs::Identity> id = folder.Id();
  return id ? std::to_string(id->device) + "." + std::to_string(id->inode) : std::string();
}

bool EntryIntentIsHere(const fs::Folder& folder, const std::string& file, const EntryIntent& intent) {
  const std::string id = EntryFolderId(folder);
  if (id.empty() || intent.folder_id.empty()) return false;
  if (id == intent.folder_id) return true;
  const auto inode = [](const std::string& of) { return of.substr(of.find('.') + 1); };
  if (inode(id) != inode(intent.folder_id) || !IsEntryTempName(intent.temp)) return false;
  for (const std::string& name : {LeafOf(file), intent.temp}) {
    const std::string found = FileId(folder, name);
    if (!found.empty() && (found == intent.from_file || found == intent.to_file)) return true;
  }
  return false;
}

bool SettleEntryFile(const fs::Folder& folder, const std::string& config_folder, const crescent_crypto* table, const EntryAdapter& adapter, const SetEntryAside& set_aside,
                     const SaveEntryNotes& save_notes, EntryNotes* notes, const std::function<bool()>& still_wanted, const MarkEntryFolder& mark) {
  const std::string whole_name = adapter.FileName(), name = LeafOf(whole_name);
  const auto found = notes->intents.find(whole_name);
  if (found == notes->intents.end()) return true;
  if (!folder.ok() || config_folder != found->second.folder || !EntryIntentIsHere(folder, name, found->second)) return false;  // a disk that is not there now, or another folder: neither says what became of the write
  auto save = [&](EntryNotes next) {
    if (!save_notes(&next)) return false;
    *notes = std::move(next);
    return true;
  };
  try {
    const Crypto crypto(table);
    const EntryIntent intent = found->second;
    Held file = LookAt(folder, crypto, name);
    Held beside;
    beside.kind = Held::Kind::kNothing;
    if (IsEntryTempName(intent.temp)) beside = LookAt(folder, crypto, intent.temp);
    if (file.kind == Held::Kind::kUnknown || beside.kind == Held::Kind::kUnknown) return false;

    // What is beside and is neither the old file nor the new one came there by an exchange, and is a save of the person's that is not in place.
    auto is_new = [&intent](const Held& held) { return held.Is(intent.to, intent.to_file); };
    auto is_save = [&] { return beside.kind != Held::Kind::kNothing && !is_new(beside) && !beside.Is(intent.from, intent.from_file); };
    if (is_save() && is_new(file)) {
      // The new text has the name, so nothing was put back yet. If yet another save came in between, all is swapped back, and the next look decides.
      if (still_wanted && !still_wanted()) return false;
      if (folder.ExchangeEntries(intent.temp, name) != 0) return false;
      file = LookAt(folder, crypto, name);
      beside = LookAt(folder, crypto, intent.temp);
      if (beside.kind == Held::Kind::kUnknown) return false;  // most likely the new text, which would get the name again: as it is now, a save of the person's has it, and the next look decides
      if (!is_new(beside)) {
        // Not asked again: given up here, the older save would stay in place of the later one.
        folder.ExchangeEntries(intent.temp, name);
        return false;
      }
    }

    if (intent.to.empty() && file.kind == Held::Kind::kOther) return false;  // as a file that cannot be read, below
    const bool removal = intent.to.empty();  // RemoveEntryFile: there is no new file. What is beside is what had the name when it was taken away
    // (The old file in place and nothing beside it is no sign that it was not taken away: the person can have moved it back from the copies, and then it is the very file.)
    bool not_made = is_new(beside);
    if (removal && is_save() && file.kind == Held::Kind::kNothing) {
      // The person saved right before it was taken away. That is an edit, and it gets its name again. (Not asked whether the pass is still wanted: this writes nothing of another computer's.)
      if (folder.RenameEntryExclusive(intent.temp, name) != 0) return false;
      file = LookAt(folder, crypto, name);
      beside = LookAt(folder, crypto, intent.temp);
      if (file.kind == Held::Kind::kUnknown || beside.kind != Held::Kind::kNothing) return false;
      not_made = true;
    }
    EntryCut cut = not_made ? EntryCut::kNotMade : is_save() ? EntryCut::kAskAll : EntryCut::kNotKnown;
    std::map<std::string, std::string> here;
    if ((cut == EntryCut::kAskAll || (cut == EntryCut::kNotKnown && file.hash != intent.to)) && file.kind != Held::Kind::kNothing) {
      const std::optional<EntryListing> listing = file.kind == Held::Kind::kText ? adapter.List(file.text) : std::nullopt;
      if (!listing || !listing->unread.empty()) return false;  // what became of the entries can only be said once the file can be read again
      here = VersionsOf(crypto, *listing);
    }
    if (cut == EntryCut::kAskAll) {
      // Two saves, and nothing says which is the later. That is in the notes before the one beside goes: a stop after the move leaves no sign of it.
      std::set<std::string> keys;
      for (const auto& [key, version] : here) keys.insert(key);
      if (beside.kind == Held::Kind::kText) {
        const std::optional<EntryListing> other = adapter.List(beside.text);
        for (const auto& [key, entry] : other ? other->here : std::map<std::string, EntryHere>()) keys.insert(key);
      }
      EntryNotes next = *notes;
      DistrustEntryFile(whole_name, keys, &next);
      if (!(next == *notes) && !save(std::move(next))) return false;
    }
    if (beside.kind != Held::Kind::kNothing && !set_aside(intent.temp, cut == EntryCut::kAskAll ? EntryAside::kSave : EntryAside::kReplaced)) return false;
    // Where a folder cannot be flushed no write is begun, but the folder can have been moved there since. The intent does not stay for ever, and nothing is taken for certain.
    const int flushed = folder.Flush();
    if (flushed != 0 && flushed != ENOTSUP) return false;
    if (flushed == ENOTSUP) cut = EntryCut::kAskAll;
    EntryNotes next = *notes;
    SettleEntryIntent(whole_name, file.hash, cut, here, &next);
    return Marked(folder, mark, *notes, &next) && save(std::move(next));
  } catch (...) {
    return false;
  }
}

}  // namespace crescent::sync
