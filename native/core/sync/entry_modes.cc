// Copyright 2026 Crescent Authors. MIT License.
// Entry sync of modes/ (see entry_modes.h).
#include "native/core/sync/entry_modes.h"

#include <algorithm>
#include <cerrno>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

#include "native/core/config/canonical_json.h"
#include "native/core/config/loader.h"
#include "native/core/config/modes_map.h"
#include "native/core/config/secret_scan.h"
#include "native/core/config/program_check.h"
#include "native/core/config/toml.h"
#include "native/core/fs/publish.h"
#include "native/core/sync/entry_tables.h"

namespace crescent::sync {

namespace {

constexpr std::string_view kSuffix = ".toml";
constexpr size_t kMostNames = 4096;  // of modes/: a folder with more is not a person's modes
constexpr unsigned kNewFolderMode = 0700;

std::string FileOf(const std::string& id) { return EntryFileName({EntryKind::kMode, id}); }
std::string LeafOf(const std::string& id) { return id + std::string(kSuffix); }
std::string KeyOf(const std::string& id) { return FormatEntryKey({EntryKind::kMode, id}); }
std::string IdOfKey(const std::string& key) {
  const std::optional<EntryKey> parsed = ParseEntryKey(key);
  return parsed && parsed->kind == EntryKind::kMode ? parsed->id : std::string();
}

std::optional<std::string> Edited(config::EditResult edited) {
  if (edited.status != config::EditStatus::kOk || edited.rewrote_table) return std::nullopt;
  return std::move(edited.text);
}

class ModeAdapter : public EntryAdapter {
 public:
  // `id` empty: all modes, for the keys and the records alone.
  ModeAdapter(std::string id, config::PatternNormalizer normalizer) : id_(std::move(id)), normalizer_(std::move(normalizer)) {}
  ~ModeAdapter() override = default;

  std::string FileName() const override { return id_.empty() ? std::string(kEntryModesFile) : FileOf(id_); }
  std::string NewText() const override {
    return "# " + FileName() + "\n# This mode came from another of your computers. You can edit it by hand. Crescent keeps your comments and layout, and updates keep your changes.\n\n";
  }
  bool Owns(const EntryKey& key) const override { return key.kind == EntryKind::kMode && config::IsModeId(key.id) && (id_.empty() || key.id == id_); }

  std::optional<EntryListing> List(const std::string& text) const override {
    if (id_.empty()) return std::nullopt;
    EntryListing listing;
    EntryHere& here = listing.here[KeyOf(id_)];
    if (text.size() > config::kMaxModeFileBytes) {  // the browser does not read it
      here.problem = kEntryTooLarge;
      return listing;
    }
    const config::ParseResult parsed = config::Parse(text);
    if (!parsed.ok) return std::nullopt;
    const config::Mode mode = config::ResolveMode(id_, parsed.value, normalizer_);
    listing.warnings = Whole(parsed.value, mode) ? 0 : 1;
    here.value = config::CanonicalJson(parsed.value).value_or(std::string());
    if (here.value.empty()) {
      here.problem = kEntryHasMistake;
    } else if (!Travels(here.value)) {
      here.problem = kEntryStaysHere;
    } else if (EntryHoldsSecret(parsed.value)) {  // before a mistake: that one can be asked about, and a question shows the value
      here.problem = kEntryHoldsSecret;
    } else if (listing.warnings > 0) {
      here.problem = kEntryHasMistake;
    } else if (NamesProgram(mode)) {
      here.problem = kEntryNamesProgram;
    }
    return listing;
  }

  bool Takes(const EntryKey& key, const std::string& value) const override {
    const std::optional<config::Value> file = Owns(key) && Travels(value) ? EntryTable(value) : std::nullopt;
    if (!file) return false;
    const config::Mode mode = config::ResolveMode(key.id, *file, normalizer_);
    return Whole(*file, mode) && !NamesProgram(mode);
  }

  // The parts that differ, each by its own edit: the title, and the tables of [settings.<section>], [rule.<id>] and [widget.<id>]. A mode that goes is not an edit (RemoveEntryFile).
  std::optional<std::string> Edit(const std::string& text, const EntryKey& key, const std::optional<std::string>& value) const override {
    if (id_.empty() || !Owns(key) || !value) return std::nullopt;
    const std::optional<config::Value> wanted = EntryTable(*value);
    const config::ParseResult parsed = config::Parse(text);
    if (!wanted || !parsed.ok) return std::nullopt;
    std::optional<std::string> now = text;
    for (size_t i = 0; now && i < parsed.value.size(); ++i) {
      const std::string& name = parsed.value.key(i);
      const config::Value& old = parsed.value.item(i);
      const config::Value* const fresh = wanted->Find(name);
      if (!old.IsTable()) {
        if (!fresh || fresh->IsTable()) now = Edited(config::RemoveValue(*now, {name}, /*keep_comment=*/true));
        continue;
      }
      for (size_t j = 0; now && j < old.size(); ++j) {
        if (fresh && fresh->IsTable() && fresh->Find(old.key(j))) continue;
        now = old.item(j).IsTable() ? Edited(config::RemoveTable(*now, {name, old.key(j)}, config::TablesInside::kFields)) : Edited(config::RemoveValue(*now, {name, old.key(j)}, /*keep_comment=*/true));
      }
    }
    // In the order of the manual.
    for (const char* const name : {"title", "settings", "rule", "widget"}) {
      const config::Value* const fresh = wanted->Find(name);
      if (!now || !fresh) continue;
      if (!fresh->IsTable()) {
        const config::Value* const old = parsed.value.Find(name);
        if (!old || config::CanonicalJson(*old) != config::CanonicalJson(*fresh)) now = Edited(config::SetValue(*now, {name}, *fresh));
        continue;
      }
      for (size_t i = 0; now && i < fresh->size(); ++i) {
        if (!fresh->item(i).IsTable()) return std::nullopt;
        now = Edited(config::SetTable(*now, {name, fresh->key(i)}, fresh->item(i), config::TablesInside::kFields));
      }
    }
    if (!now) return std::nullopt;
    // A table that holds nothing: [settings] of its own, which goes or comes with the entry like any other part.
    for (const char* const name : {"settings", "rule", "widget"}) {
      const config::ParseResult made = config::Parse(*now);
      if (!made.ok) return std::nullopt;
      const config::Value* const has = made.value.Find(name);
      const config::Value* const fresh = wanted->Find(name);
      if (has && !fresh) now = Edited(config::RemoveTable(*now, {name}, config::TablesInside::kFields));
      if (!has && fresh) now = Edited(config::SetTable(*now, {name}, *fresh, config::TablesInside::kFields));
      if (!now) return std::nullopt;
    }
    const config::ParseResult made = config::Parse(*now);
    if (!made.ok || config::CanonicalJson(made.value) != *value) return std::nullopt;
    return now;
  }

 private:
  static bool Travels(const std::string& value) {
    try {
      return EntryMayTravel(EntryKind::kMode, ParseJson(value));
    } catch (const ProtocolError&) {
      return false;
    }
  }
  // Whether the reader uses all that is in the file. It also says of a rule that another one comes first, or that a title is not known yet: that is no mistake, here as in rules.toml, so the rules
  // are counted and everything else has to be read without a word.
  bool Whole(const config::Value& file, const config::Mode& mode) const {
    config::Value rest = file;
    rest.Erase("rule");
    const config::Mode alone = config::ResolveMode(mode.id, rest, normalizer_);
    const config::Value* const rules = file.Find("rule");
    return alone.warnings.empty() && alone.more_warnings == 0 && (!rules || (rules->IsTable() && mode.rules.size() + mode.disabled_rules.size() == rules->size()));
  }
  // (Today no action of a rule can start a program.)
  static bool NamesProgram(const config::Mode& mode) {
    return std::any_of(mode.rules.begin(), mode.rules.end(), [](const config::Rule& rule) { return config::MayStartProgram(config::CheckRule(rule)); });
  }

  const std::string id_;
  const config::PatternNormalizer normalizer_;
};

fs::Folder OpenModes(const fs::Folder& config, fs::OpenResult* opened) {
  *opened = fs::OpenResult::kFailed;
  if (!config.ok()) return fs::Folder();
  return config.OpenChild(config::kModesFolderName, opened);
}
// Whether `modes` has the path still: it was opened before.
bool StillThere(const fs::Folder& config, const fs::Folder& modes) {
  fs::OpenResult opened;
  const fs::Folder now = OpenModes(config, &opened);
  return now.ok() && now.Id() && now.Id() == modes.Id();
}

// Whether what is found as `leaf` has that very name. On a disk that does not tell capital letters apart, Focus.toml is found as focus.toml. Nothing there: yes.
bool HasItsName(const fs::Folder& modes, const std::string& leaf) {
  if (modes.Kind(leaf) == fs::PathKind::kAbsent) return true;
  bool more = false;
  int error = 0;
  const std::vector<std::string> names = modes.NamesUpTo(kMostNames, &more, &error);
  return error == 0 && std::binary_search(names.begin(), names.end(), leaf);
}

// The mode of `adapter`, looked up by its name. `names`: of the folder, sorted.
EntryFile ReadOne(const fs::Folder& modes, const EntryAdapter& adapter, const std::vector<std::string>& names, bool* other_name) {
  EntryFile file = ReadEntryFile(modes, adapter);
  const std::string leaf = LeafOf(EntryModeId(adapter.FileName()));
  auto named = [&leaf](const std::vector<std::string>& all) { return std::binary_search(all.begin(), all.end(), leaf); };
  *other_name = false;
  if (file.state == EntryFileState::kNotThere || named(names)) return file;
  // It came since the names were read, or it has another one.
  bool more = false;
  int error = 0;
  const std::vector<std::string> now = modes.NamesUpTo(kMostNames, &more, &error);
  if (error != 0) file.state = EntryFileState::kUnreadable;
  *other_name = error == 0 && !named(now);
  return file;
}

std::string ReasonOf(const EntryFile& file, bool other_name, bool unsettled) {
  if (other_name) return kEntryOtherName;
  switch (file.state) {
    case EntryFileState::kReady:
    case EntryFileState::kNotThere:
      return unsettled ? kEntryUnsettled : "";
    case EntryFileState::kNotPlain:
      return kEntryNotAFile;
    case EntryFileState::kUnreadable:
      return kEntryUnreadable;
    case EntryFileState::kTooLarge:
      return kEntryTooLarge;
    case EntryFileState::kDoesNotParse:
      return kEntryHasMistake;
  }
  return kEntryUnreadable;
}

// What the quiet time and the retries compare.
std::string TextOf(const EntryModeFiles& files) {
  std::string all;
  for (const auto& [name, file] : files) {
    if (file.state == EntryFileState::kNotThere) continue;
    all += name + "\n" + std::to_string(static_cast<int>(file.state)) + " " + std::to_string(file.text.size()) + "\n" + file.text + "\n";
  }
  return all;
}

// The hands for one file. `saved` turns false when the notes could not be saved: nothing more is done with them then.
struct Bound {
  SetEntryAside set_aside;
  SaveEntryNotes save_notes;
  std::function<bool()> still_wanted;  // for what is settled: that puts the person's own text back, whatever the case of the file's name is by now
  std::function<bool()> may_write;     // right before a file is written or taken away
  MarkEntryFolder mark;
};
Bound BindTo(const fs::Folder& config, const fs::Folder& modes, const std::string& file, const EntryModeHands& hands, bool* saved) {
  Bound bound;
  bound.set_aside = [&hands, &modes, file](const std::string& name, EntryAside what) { return hands.set_aside(modes, file, name, what); };
  bound.save_notes = [&hands, saved](EntryNotes* next) {
    if (*saved) *saved = hands.save_notes(next);
    return *saved;
  };
  // Nothing is written into a modes/ that has lost its place.
  bound.still_wanted = [&hands, &config, &modes] { return (!hands.still_wanted || hands.still_wanted()) && StillThere(config, modes); };
  // The person can have renamed focus.toml to Focus.toml since the look. The bytes are the same, and the file is no mode any more (kEntryOtherName).
  bound.may_write = [wanted = bound.still_wanted, &modes, file] { return wanted() && HasItsName(modes, LeafOf(EntryModeId(file))); };
  if (hands.mark) {
    bound.mark = [&hands, &config, &modes](EntryNotes* next) {
      if (!StillThere(config, modes) || !hands.mark(next)) return false;
      const int flushed = config.Flush();  // the marker is in the config folder, and not in the one that was written into
      return flushed == 0 || flushed == ENOTSUP;
    };
  }
  return bound;
}

// The file the write left beside, in a folder that is not known to be the one it was begun in. It is moved to the copies all the same, and to the saves unless it is one of the write's own texts.
bool ClearBeside(const fs::Folder& modes, const Crypto& crypto, const EntryIntent& intent, const Bound& bound) {
  if (!IsEntryTempName(intent.temp) || modes.Kind(intent.temp) == fs::PathKind::kAbsent) return true;
  const fs::Existing found = fs::LookAtEntry(modes, intent.temp, config::kMaxUserFileBytes);
  const std::string hash = found.present && found.readable && !found.too_large && found.why == fs::PublishWhy::kNone ? EntryVersion(crypto, found.bytes) : std::string();
  const bool own = !hash.empty() && (hash == intent.from || hash == intent.to);
  return bound.set_aside(intent.temp, own ? EntryAside::kReplaced : EntryAside::kSave);
}

}  // namespace

EntryModeHands::EntryModeHands() = default;
EntryModeHands::EntryModeHands(const EntryModeHands&) = default;
EntryModeHands& EntryModeHands::operator=(const EntryModeHands&) = default;
EntryModeHands::~EntryModeHands() = default;

std::string EntryModeId(const std::string& file) {
  const std::string_view folder = kEntryModesFolder;
  if (!file.starts_with(folder) || !file.ends_with(kSuffix) || file.size() <= folder.size() + kSuffix.size()) return std::string();
  const std::string id = file.substr(folder.size(), file.size() - folder.size() - kSuffix.size());
  return config::IsModeId(id) ? id : std::string();
}

std::string EntryFileShown(const std::string& file) {
  const std::string id = EntryModeId(file);
  return id.empty() ? file : FileOf(config::IdWithoutSecret(id));
}

std::unique_ptr<EntryAdapter> MakeModesAdapter(config::PatternNormalizer normalizer) { return std::make_unique<ModeAdapter>(std::string(), std::move(normalizer)); }
std::unique_ptr<EntryAdapter> MakeModeAdapter(const std::string& id, config::PatternNormalizer normalizer) { return std::make_unique<ModeAdapter>(id, std::move(normalizer)); }

EntryFile ReadModeFiles(const fs::Folder& config, const config::PatternNormalizer& normalizer, const EntryNotes& notes, const std::vector<std::string>& row_keys, EntryModeFiles* files) {
  files->clear();
  EntryFile all;
  all.folder = config.Id();
  if (!all.folder) return all;
  fs::OpenResult opened;
  const fs::Folder modes = OpenModes(config, &opened);
  if (!modes.ok()) {
    int error = 0;
    const fs::PathKind kind = config.Kind(config::kModesFolderName, &error);
    if (opened == fs::OpenResult::kMissing && kind == fs::PathKind::kAbsent) all.state = EntryFileState::kNotThere;
    if (kind == fs::PathKind::kLink || kind == fs::PathKind::kFile || kind == fs::PathKind::kOther) all.state = EntryFileState::kNotPlain;
    return all;
  }
  bool more = false;
  int error = 0;
  const std::vector<std::string> names = modes.NamesUpTo(kMostNames, &more, &error);
  if (error != 0 || !modes.Id()) return all;
  if (more) {
    all.state = EntryFileState::kTooLarge;
    return all;
  }
  std::set<std::string> ids;
  for (const std::string& name : names) {
    const std::string id = EntryModeId(kEntryModesFolder + name);
    if (!id.empty()) ids.insert(id);
  }
  for (const std::string& key : row_keys) ids.insert(IdOfKey(key));
  for (const auto& [key, note] : notes.entries) ids.insert(IdOfKey(key));
  for (const auto& [file, intent] : notes.intents) ids.insert(EntryModeId(file));
  ids.erase(std::string());
  size_t read = 0;  // modes that the browser has seen, in the order it takes them
  for (const std::string& id : ids) {
    const std::string file = FileOf(id), key = KeyOf(id);
    bool other_name = false;
    EntryFile one = ReadOne(modes, *MakeModeAdapter(id, normalizer), names, &other_name);
    if (other_name) one.state = EntryFileState::kNotPlain;
    const std::string reason = ReasonOf(one, other_name, notes.intents.count(file) != 0);
    if (!reason.empty()) {
      all.listing.here[key] = EntryHere{std::string(), reason};
    } else if (one.state == EntryFileState::kReady) {
      EntryHere here = one.listing.here[key];
      if (read >= config::kMaxModes && here.problem.empty()) here.problem = kEntryTooManyModes;
      all.listing.here[key] = std::move(here);
    }
    read += !other_name && one.state != EntryFileState::kNotThere;
    (*files)[file] = std::move(one);
  }
  all.modes = modes.Id();
  all.state = EntryFileState::kReady;
  all.text = TextOf(*files);
  return all;
}

bool SettleModeFiles(const fs::Folder& config, const std::string& config_folder, const crescent_crypto* table, const config::PatternNormalizer& normalizer, const EntryModeHands& hands, EntryNotes* notes) {
  std::vector<std::string> waiting;
  for (const auto& [file, intent] : notes->intents) {
    if (!EntryModeId(file).empty()) waiting.push_back(file);
  }
  if (waiting.empty()) return true;
  fs::OpenResult opened;
  const fs::Folder modes = OpenModes(config, &opened);
  if (!modes.ok()) return false;
  bool saved = true;
  for (const std::string& file : waiting) {
    const EntryIntent intent = notes->intents.at(file);
    if (intent.folder != config_folder) continue;  // of a config folder that is not this one: it holds its mode alone
    const Bound bound = BindTo(config, modes, file, hands, &saved);
    if (EntryIntentIsHere(modes, file, intent)) {
      SettleEntryFile(modes, config_folder, table, *MakeModeAdapter(EntryModeId(file), normalizer), bound.set_aside, bound.save_notes, notes, bound.still_wanted, bound.mark);
    } else {
      // The unsure mode is in the notes before anything is moved, as in SettleEntryFile.
      EntryNotes next = *notes;
      DistrustEntryFile(file, {}, &next);
      if (!(next == *notes)) {
        if (!bound.save_notes(&next)) return false;
        *notes = std::move(next);
      }
      try {
        if (!ClearBeside(modes, Crypto(table), intent, bound)) continue;
      } catch (...) {
        continue;
      }
      next = *notes;
      next.intents.erase(file);
      if (bound.save_notes(&next)) *notes = std::move(next);
    }
    if (!saved) return false;
  }
  return true;
}

std::vector<EntryStep> WritableModeSteps(const crescent_crypto* crypto, const config::PatternNormalizer& normalizer, const EntryFile& seen, const EntryModeFiles& files, std::vector<EntryStep> steps,
                                         std::map<std::string, std::string>* held) {
  held->clear();
  if (!seen.Usable()) return steps;
  // How many the browser would have to read: the files that go make room.
  size_t there = 0;
  for (const auto& [name, file] : files) there += file.state != EntryFileState::kNotThere;
  for (const EntryStep& step : steps) there -= step.action == EntryStep::Action::kRemove && files.count(FileOf(IdOfKey(step.key))) != 0;
  for (EntryStep& step : steps) {
    const std::string id = IdOfKey(step.key);
    if (step.action != EntryStep::Action::kTake || id.empty()) continue;
    const auto found = files.find(FileOf(id));
    EntryFile file;
    if (found == files.end()) {
      file.state = EntryFileState::kNotThere;
    } else {
      file = found->second;
    }
    std::map<std::string, std::string> refused;
    const std::vector<EntryStep> tried = WritableEntrySteps(crypto, *MakeModeAdapter(id, normalizer), file, {step}, &refused);
    const bool fresh = file.state == EntryFileState::kNotThere;
    if (refused.empty() && fresh && there >= config::kMaxModes) refused[step.key] = kEntryTooManyModes;
    if (!refused.empty()) {
      held->insert(refused.begin(), refused.end());
      step.action = EntryStep::Action::kNone;
    } else {
      there += fresh;
    }
  }
  return steps;
}

EntryModesWritten WriteModeFiles(const fs::Folder& config, const std::string& config_folder, const crescent_crypto* crypto, const config::PatternNormalizer& normalizer, const EntryFile& seen,
                                 const EntryModeFiles& files, const std::vector<EntryStep>& steps, const EntryModeHands& hands, EntryNotes* notes) {
  EntryModesWritten written;
  EntryWriteResult& all = written.result;
  all.outcome = EntryWrite::kNothing;
  auto end = [&](EntryWrite outcome, std::string detail) {
    all.outcome = outcome;
    all.detail = std::move(detail);
    return written;
  };
  std::vector<const EntryStep*> ordered;
  for (const auto action : {EntryStep::Action::kRemove, EntryStep::Action::kTake}) {
    for (const EntryStep& step : steps) {
      if (step.action == action && !IdOfKey(step.key).empty()) ordered.push_back(&step);
    }
  }
  if (ordered.empty()) return written;
  if (!seen.Usable()) return end(EntryWrite::kNotPlain, "modes/ was not usable when it was read");
  if (!config.ok() || (seen.folder && config.Id() != seen.folder)) return end(EntryWrite::kChanged, "another folder has the place of the one that was read");
  fs::OpenResult opened;
  fs::Folder modes = OpenModes(config, &opened);
  if (!seen.modes) {
    if (modes.ok() || opened != fs::OpenResult::kMissing) return end(EntryWrite::kChanged, "modes/ came since it was read");
    if (hands.still_wanted && !hands.still_wanted()) return end(EntryWrite::kChanged, "the pass that planned this was given up");
    if (const int error = config.MakeFolder(config::kModesFolderName, kNewFolderMode); error != 0) {
      return end(error == EEXIST ? EntryWrite::kChanged : error == EACCES || error == EPERM || error == EROFS ? EntryWrite::kReadOnly : EntryWrite::kFailed, "modes/ could not be made");
    }
    if (const int error = config.Flush(); error != 0) return end(error == ENOTSUP ? EntryWrite::kNoFlush : EntryWrite::kFailed, "the config folder could not be flushed");
    modes = OpenModes(config, &opened);
    if (!modes.ok()) return end(EntryWrite::kChanged, "modes/ went away again");
  } else if (!modes.ok() || modes.Id() != seen.modes) {
    return end(EntryWrite::kChanged, "another modes/ has the place of the one that was read");
  }

  EntryModeFiles after = files;
  bool saved = true;
  for (const EntryStep* const step : ordered) {
    const std::string id = IdOfKey(step->key), file = FileOf(id);
    const auto there = std::count_if(after.begin(), after.end(), [](const auto& each) { return each.second.state != EntryFileState::kNotThere; });
    if (step->action == EntryStep::Action::kTake && static_cast<size_t>(there) >= config::kMaxModes && (after.count(file) == 0 || after[file].state == EntryFileState::kNotThere)) {
      written.files[file].outcome = EntryWrite::kChanged;  // one that was to make room is still there
      if (all.outcome == EntryWrite::kNothing) all.outcome = EntryWrite::kChanged;
      continue;
    }
    const std::unique_ptr<EntryAdapter> adapter = MakeModeAdapter(id, normalizer);
    const auto found = files.find(file);
    EntryFile one;
    if (found == files.end()) {
      one.state = EntryFileState::kNotThere;
      one.folder = modes.Id();
    } else {
      one = found->second;
    }
    const Bound bound = BindTo(config, modes, file, hands, &saved);
    auto keep_copy = [&] { return hands.keep_copy(file); };
    EntryWriteResult result = step->action == EntryStep::Action::kRemove
                                  ? RemoveEntryFile(modes, config_folder, crypto, *adapter, one, step->key, keep_copy, bound.set_aside, bound.save_notes, notes, bound.may_write, bound.mark)
                                  : WriteEntryFile(modes, config_folder, crypto, *adapter, one, {*step}, keep_copy, bound.set_aside, bound.save_notes, notes, bound.may_write, bound.mark);
    all.held.insert(result.held.begin(), result.held.end());
    all.settled = all.settled && result.settled;
    if (result.outcome == EntryWrite::kWritten) {
      all.outcome = EntryWrite::kWritten;
      after[file].state = step->action == EntryStep::Action::kRemove ? EntryFileState::kNotThere : EntryFileState::kReady;
      after[file].text = result.text;
    } else if (all.outcome != EntryWrite::kWritten && result.outcome != EntryWrite::kNothing) {
      all.outcome = result.outcome;
      all.detail = result.detail;
    }
    written.files[file] = std::move(result);
    if (!saved) break;
  }
  all.text = TextOf(after);
  return written;
}

bool ModeStillAsPlanned(const fs::Folder& config, const crescent_crypto* crypto, const EntryAdapter& adapter, const std::optional<fs::Identity>& modes, const EntryStep& step) {
  const std::string id = IdOfKey(step.key);
  if (id.empty() || adapter.FileName() != FileOf(id) || !modes) return false;
  fs::OpenResult opened;
  const fs::Folder now = OpenModes(config, &opened);
  if (!now.ok() || now.Id() != modes) return false;
  bool more = false, other_name = false;
  int error = 0;
  const std::vector<std::string> names = now.NamesUpTo(kMostNames, &more, &error);
  if (error != 0 || more) return false;
  const EntryFile file = ReadOne(now, adapter, names, &other_name);
  return !other_name && EntryStillAsPlanned(crypto, file, step);
}

}  // namespace crescent::sync
