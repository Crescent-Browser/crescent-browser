// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/themed_engine.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string_view>
#include <utility>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "build/build_config.h"
#include "crescent/themed_files.h"
#include "crypto/hash.h"
#include <native/core/config/toml.h>

namespace crescent {

ThemedLook::ThemedLook() = default;
ThemedLook::ThemedLook(const ThemedLook&) = default;
ThemedLook::ThemedLook(ThemedLook&&) = default;
ThemedLook& ThemedLook::operator=(const ThemedLook&) = default;
ThemedLook& ThemedLook::operator=(ThemedLook&&) = default;
ThemedLook::~ThemedLook() = default;

bool ThemedLook::operator==(const ThemedLook& other) const {
  return look.light == other.look.light && look.name == other.look.name && look.colors == other.look.colors && palette == other.palette;
}

ThemedAnswer::ThemedAnswer() = default;
ThemedAnswer::ThemedAnswer(std::string name_in, std::string path_in, unsigned long long device_in, unsigned long long inode_in, std::string seen_in)
    : name(std::move(name_in)), path(std::move(path_in)), device(device_in), inode(inode_in), seen(std::move(seen_in)) {}
ThemedAnswer::ThemedAnswer(const ThemedAnswer&) = default;
ThemedAnswer::ThemedAnswer(ThemedAnswer&&) = default;
ThemedAnswer& ThemedAnswer::operator=(const ThemedAnswer&) = default;
ThemedAnswer& ThemedAnswer::operator=(ThemedAnswer&&) = default;
ThemedAnswer::~ThemedAnswer() = default;

ThemedRunRequest::ThemedRunRequest() = default;
ThemedRunRequest::ThemedRunRequest(const ThemedRunRequest&) = default;
ThemedRunRequest::ThemedRunRequest(ThemedRunRequest&&) = default;
ThemedRunRequest& ThemedRunRequest::operator=(const ThemedRunRequest&) = default;
ThemedRunRequest& ThemedRunRequest::operator=(ThemedRunRequest&&) = default;
ThemedRunRequest::~ThemedRunRequest() = default;

ThemedEngine::ThemedEngine() = default;
ThemedEngine::~ThemedEngine() = default;

void ThemedEngine::SetBeforeRenameForTesting(base::RepeatingCallback<bool(const base::FilePath&)> callback) { before_rename_ = std::move(callback); }
void ThemedEngine::SetBeforePublishForTesting(base::RepeatingCallback<bool(const base::FilePath&)> callback) { before_publish_ = std::move(callback); }

namespace {

using BeforeRename = base::RepeatingCallback<bool(const base::FilePath&)>;

// The hooks of the tests (themed_engine.h), for each write.
struct TestHooks {
  BeforeRename before_rename;
  BeforeRename before_publish;
};

// At most this many entries of themed/ are looked at, as a theme folder's are.
constexpr size_t kMaxFolderEntries = 1024;
constexpr size_t kMaxTargetsFileBytes = 64 * 1024;
constexpr size_t kMaxRecordBytes = 1024 * 1024;
constexpr size_t kMaxSecondNames = 64;

struct Warn {
  raw_ptr<std::vector<std::string>> list;
  raw_ptr<size_t> more;
  void Add(std::string text) {
    if (list->size() < config::kMaxThemedWarnings) {
      list->push_back(std::move(text));
    } else {
      ++*more;
    }
  }
};

std::string Sha256Hex(std::string_view data) { return base::ToLowerASCII(base::HexEncode(crypto::hash::Sha256(data))); }

std::string LowerAscii(std::string text) {
  for (char& c : text) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return text;
}

bool Cancelled(const ThemedRunRequest& request) { return request.cancel && request.cancel->load(); }

// What a write judges an old file by: it holds the bytes of this hash; or anything (an output is Crescent's).
bool HashIs(const std::string& want, const std::string& bytes) { return Sha256Hex(bytes) == want; }
bool AnyBytes(const std::string&) { return true; }


// ---- Files ----

std::vector<std::string> ListNames(const base::FilePath& folder, bool* cut_short) {
  std::vector<std::string> names;
  if (!base::DirectoryExists(folder)) return names;
  base::FileEnumerator enumerator(folder, /*recursive=*/false, base::FileEnumerator::FILES);
  for (base::FilePath path = enumerator.Next(); !path.empty(); path = enumerator.Next()) {
    if (names.size() >= kMaxFolderEntries) {
      *cut_short = true;
      break;
    }
    names.push_back(path.BaseName().AsUTF8Unsafe());
  }
  return names;
}

// ---- What a pass wrote before ----

// By target name: the path, the SHA-256 of the bytes Crescent last wrote there, and the SHA-256 of the bytes the person chose Leave for. A record of another path is no
// record: it is another file. A record that is missing, does not parse, or lacks a target gives "" and the file is asked about.
class Records {
 public:
  explicit Records(const base::FilePath& file) : file_(file) {
    std::string text;
    if (file_.empty() || ReadRegularFile(file_, kMaxRecordBytes, &text) != ReadOutcome::kOk) return;
    const std::optional<base::DictValue> root = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
    if (const base::ListValue* seconds = root ? root->FindList("second_names") : nullptr) {
      for (const base::Value& item : *seconds) {
        const base::DictValue* entry = item.GetIfDict();
        const std::string* folder = entry ? entry->FindString("folder") : nullptr;
        const std::string* name = entry ? entry->FindString("name") : nullptr;
        const std::string* second = entry ? entry->FindString("second") : nullptr;
        if (folder && name && second && seconds_.size() < kMaxSecondNames) seconds_.push_back({*folder, *name, *second});
      }
    }
    const base::DictValue* targets = root ? root->FindDict("targets") : nullptr;
    if (!targets) return;
    for (const auto [key, value] : *targets) {
      const base::DictValue* entry = value.GetIfDict();
      const std::string* path = entry ? entry->FindString("path") : nullptr;
      if (!path) continue;
      const std::string* sha = entry->FindString("sha256");
      const std::string* left = entry->FindString("left");
      items_[std::string(key)] = {*path, sha ? *sha : std::string(), left ? *left : std::string()};
    }
  }

  // The record of a target is for the file at `path`, written as it was: or, when the recorded path is spelled otherwise (only the case of a name changed, a link
  // was put in the way), for the same file: its identity is `id` (the file now there).
  std::string HashFor(const std::string& name, const std::string& path, const ThemedFileLook& look) const {
    const Entry* entry = Find(name, path, look);
    return entry ? entry->sha : std::string();
  }
  std::string LeftFor(const std::string& name, const std::string& path, const ThemedFileLook& look) const {
    const Entry* entry = Find(name, path, look);
    return entry ? entry->left : std::string();
  }
  // Crescent wrote `sha` there: the file is Crescent's, and a Leave no longer stands.
  void Set(const std::string& name, const std::string& path, const std::string& sha) { Put(name, {path, sha, std::string()}); }
  // The person chose Leave for the file as it is (`seen`): it is not asked about again until it changes.
  void SetLeft(const std::string& name, const std::string& path, const ThemedFileLook& look, const std::string& seen) {
    const Entry* found = Find(name, path, look);
    Entry entry = found ? *found : Entry{path, std::string(), std::string()};
    entry.path = path;
    entry.left = seen;
    Put(name, std::move(entry));
  }
  // The file `name` that was just written in `folder` still has the name `second` too.
  void AddSecondName(const base::FilePath& folder, const std::string& name, const std::string& second) {
    if (seconds_.size() >= kMaxSecondNames) seconds_.erase(seconds_.begin());
    seconds_.push_back({folder.AsUTF8Unsafe(), name, second});
    dirty_ = true;
  }
  // Takes the second names away that an earlier pass left. One that cannot be removed now, or whose folder cannot be opened, waits for the next pass.
  void DropSecondNames() {
    const size_t gone = std::erase_if(seconds_, [](const SecondName& item) {
      ThemedOpenFailure failure = ThemedOpenFailure::kNone;
      const ThemedFolder folder = ThemedFolder::Open(base::FilePath::FromUTF8Unsafe(item.folder), &failure);
      return folder.ok() && folder.DropSecondName(item.name, item.second);
    });
    if (gone > 0) dirty_ = true;
  }
  // Forgets the targets that local/themed.toml no longer has.
  void Keep(const std::set<std::string>& names) {
    for (auto it = items_.begin(); it != items_.end();) {
      if (names.contains(it->first)) {
        ++it;
      } else {
        it = items_.erase(it);
        dirty_ = true;
      }
    }
  }
  // False when the record could not be written: a target Crescent wrote will be asked about at the next pass.
  bool Save() {
    if (!dirty_ || file_.empty()) return true;
    base::DictValue targets;
    for (const auto& [name, entry] : items_) {
      base::DictValue value;
      value.Set("path", entry.path);
      if (!entry.sha.empty()) value.Set("sha256", entry.sha);
      if (!entry.left.empty()) value.Set("left", entry.left);
      targets.Set(name, std::move(value));
    }
    base::DictValue root;
    root.Set("v", 1);
    root.Set("targets", std::move(targets));
    if (!seconds_.empty()) {
      base::ListValue seconds;
      for (const SecondName& item : seconds_) seconds.Append(base::DictValue().Set("folder", item.folder).Set("name", item.name).Set("second", item.second));
      root.Set("second_names", std::move(seconds));
    }
    const std::optional<std::string> text = base::WriteJson(root);
    if (!text) return false;
    base::CreateDirectory(file_.DirName());
    if (!base::ImportantFileWriter::WriteFileAtomically(file_, *text)) return false;
    dirty_ = false;
    return true;
  }

 private:
  struct Entry {
    std::string path;
    std::string sha;
    std::string left;
    bool operator==(const Entry&) const = default;
  };
  struct SecondName {
    std::string folder;
    std::string name;
    std::string second;
  };
  const Entry* Find(const std::string& name, const std::string& path, const ThemedFileLook& look) const {
    const auto found = items_.find(name);
    if (found == items_.end()) return nullptr;
    if (found->second.path == path) return &found->second;
    ThemedFileId recorded;
    if (look.present && ThemedIdOf(base::FilePath::FromUTF8Unsafe(found->second.path), &recorded) && recorded == look.id) return &found->second;
    return nullptr;
  }
  void Put(const std::string& name, Entry entry) {
    auto found = items_.find(name);
    if (found != items_.end() && found->second == entry) return;
    items_[name] = std::move(entry);
    dirty_ = true;
  }

  base::FilePath file_;
  std::map<std::string, Entry> items_;
  std::vector<SecondName> seconds_;
  bool dirty_ = false;
};

// ---- Templates ----

struct TemplateItem {
  std::string file;    // "obsidian.css.tpl"
  std::string output;  // "obsidian.css"
  std::string source;  // "shipped" or "user"
  base::FilePath path;
  bool ok = false;
  std::string text;  // the output, when ok
};

// The person's themed/*.tpl over the shipped ones of the same file name (compared as ASCII letters of either case, as one volume may), in byte order of their
// output names, at most config::kMaxThemeTemplates.
std::vector<TemplateItem> CollectTemplates(const ThemedRunRequest& request, Warn* warn) {
  std::map<std::string, TemplateItem> by_output;
  auto take = [&](const base::FilePath& folder, const char* source) {
    if (folder.empty()) return;
    bool cut_short = false;
    config::ThemeTemplateFiles chosen = config::SelectThemeTemplates(ListNames(folder, &cut_short));
    for (const std::string& line : chosen.warnings) warn->Add(std::string(source) + " template " + line);
    if (chosen.more_warnings > 0) warn->Add(std::to_string(chosen.more_warnings) + " more template names were passed over");
    if (!chosen.over.empty()) warn->Add("themed/ has more than " + std::to_string(config::kMaxThemeTemplates) + " templates; " + std::to_string(chosen.over.size()) + " are not read");
    if (cut_short) warn->Add("themed/ has more than " + std::to_string(kMaxFolderEntries) + " entries; the rest are not looked at");
    for (const std::string& file : chosen.read) {
      const std::optional<std::string> output = config::ThemeTemplateOutputName(file);
      if (!output) continue;
      TemplateItem item;
      item.file = file;
      item.output = *output;
      item.source = source;
      item.path = folder.Append(base::FilePath::FromUTF8Unsafe(file));
      by_output[LowerAscii(*output)] = std::move(item);  // the person's, taken last, wins
    }
  };
  take(request.defaults_folder.empty() ? base::FilePath() : request.defaults_folder.AppendASCII(kShippedThemedFolderName), "shipped");
  take(request.config_folder.AppendASCII(config::kThemeTemplatesFolderName), "user");
  std::vector<TemplateItem> items;
  for (auto& entry : by_output) {
    if (items.size() >= config::kMaxThemeTemplates) {
      warn->Add("more than " + std::to_string(config::kMaxThemeTemplates) + " templates: " + entry.second.file + " and the ones after it are not read");
      break;
    }
    items.push_back(std::move(entry.second));
  }
  std::ranges::sort(items, [](const TemplateItem& a, const TemplateItem& b) { return a.output < b.output; });
  return items;
}

bool MatchesOnly(const std::string& only, const TemplateItem& item) { return only.empty() || only == item.file || only == item.output; }

// Reads and renders one template into `status` and `item`.
void RenderOne(TemplateItem* item, const config::TemplateColours& colours, config::ThemedTemplateStatus* status) {
  std::string text;
  const ReadOutcome outcome = ReadRegularFile(item->path, config::kMaxThemeTemplateBytes + 1, &text);
  if (outcome == ReadOutcome::kAbsent) {
    status->error = "the file is gone";
  } else if (outcome == ReadOutcome::kNotRegular) {
    status->error = "it is not a regular file";
  } else if (outcome == ReadOutcome::kFailed) {
    status->error = "it could not be read";
  } else if (outcome == ReadOutcome::kTooLarge) {
    status->error = "it is larger than " + std::to_string(config::kMaxThemeTemplateBytes / 1024) + " KiB";
  } else {
    const config::RenderedTemplate rendered = config::RenderTemplate(text, colours);
    if (rendered.ok) {
      item->ok = true;
      item->text = rendered.output;
      status->ok = true;
      return;
    }
    status->line = rendered.error.line;
    status->column = rendered.error.column;
    status->error = rendered.error.message;
  }
  status->ok = false;
}


// ---- themed/out/ ----

struct OutFolder {
  ThemedFolder folder;                  // open when themed/out/ is there
  bool usable = false;                  // outputs may be looked at and, with `write`, written; false: refused (the reason was warned of)
  std::vector<ThemedFileId> lineage;    // of the folder and every folder above it
};

// The folders no target may be inside: the app and the browser's data folder, by what they are.
std::vector<ThemedFileId> ForbiddenFolders(const ThemedRunRequest& request) {
  std::vector<ThemedFileId> ids;
  for (const base::FilePath& path : {request.app_bundle, request.data_folder}) {
    ThemedFileId id;
    if (!path.empty() && ThemedIdOf(path, &id)) ids.push_back(id);
  }
  return ids;
}

bool AnyShared(const std::vector<ThemedFileId>& chain, const std::vector<ThemedFileId>& ids) {
  return std::ranges::any_of(chain, [&ids](const ThemedFileId& id) { return std::ranges::find(ids, id) != ids.end(); });
}

OutFolder PrepareOutFolder(const ThemedRunRequest& request, const std::vector<ThemedFileId>& forbidden, Warn* warn) {
  OutFolder out;
  if (!base::DirectoryExists(request.config_folder)) {
    warn->Add("the config folder is not there, so nothing is written to themed/out");
    return out;
  }
  // The config folder is judged as opened, before themed/ or themed/out/ is made in it: one inside the data folder or the app gets nothing made.
  std::vector<ThemedFileId> config_chain;
  if (!ThemedLineageOf(request.config_folder, &config_chain)) {
    warn->Add("the config folder could not be looked at, so nothing is written to themed/out");
    return out;
  }
  if (AnyShared(config_chain, forbidden)) {
    warn->Add("the config folder is inside the browser's data folder or the app, and Crescent does not write there");
    return out;
  }
  std::vector<std::string> components;
  components.push_back(config::kThemeTemplatesFolderName);
  components.push_back(config::kThemedOutFolderName);
  ThemedOpenFailure failure = ThemedOpenFailure::kNone;
  size_t failed_at = 0;
  out.folder = ThemedFolder::OpenBelow(request.config_folder, components, request.write, &failure, &failed_at);
  const std::string where = failed_at == 0 ? "themed/" : "themed/out/";
  switch (failure) {
    case ThemedOpenFailure::kNone:
      if (!out.folder.Lineage(&out.lineage)) {
        warn->Add("themed/out could not be looked at, so nothing is written to it");
        out.folder = ThemedFolder();
      } else if (AnyShared(out.lineage, forbidden)) {
        warn->Add("the config folder is inside the browser's data folder or the app, and Crescent does not write there");
        out.folder = ThemedFolder();
        out.lineage.clear();
      } else {
        out.usable = true;
      }
      break;
    case ThemedOpenFailure::kMissing:
      if (request.write) {
        warn->Add("themed/out could not be made");
      } else {
        out.usable = true;  // a check makes nothing: not there yet, and every output is one that would be written
      }
      break;
    case ThemedOpenFailure::kLink: warn->Add(where + " is a link, and Crescent does not write through a link"); break;
    case ThemedOpenFailure::kNotFolder: warn->Add(where + " is not a folder, and Crescent does not write there"); break;
    case ThemedOpenFailure::kFailed: warn->Add(where + " could not be opened or made"); break;
  }
  return out;
}

// ---- The pass ----

// local/themed.toml as the pass reads it, and why it could not be (empty when it could, or is not there).
struct TargetsFile {
  config::ThemedConfig config;
  std::string error;
};

TargetsFile ReadTargets(const ThemedRunRequest& request, Warn* warn) {
  TargetsFile result;
  const base::FilePath file = request.config_folder.AppendASCII("local").AppendASCII("themed.toml");
  std::string text;
  const ReadOutcome outcome = ReadRegularFile(file, kMaxTargetsFileBytes, &text);
  if (outcome == ReadOutcome::kAbsent) return result;
  if (outcome != ReadOutcome::kOk) {
    result.error = "it is not a regular file, is over 64 KiB, or cannot be opened; no target is written";
    return result;
  }
  const config::ParseResult parsed = config::Parse(text);
  if (!parsed.ok) {
    result.error = "line " + std::to_string(parsed.error.line) + ": " + parsed.error.message + "; no target is written until it reads";
    return result;
  }
  result.config = config::ReadThemedConfig(parsed.value);
  for (const std::string& line : result.config.warnings) warn->Add("local/themed.toml: " + line);
  if (result.config.more_warnings > 0) warn->Add("local/themed.toml has " + std::to_string(result.config.more_warnings) + " more warnings");
  if (!result.config.errors.empty()) {
    // Wrong in its shape: no target is written, and what was written before is not forgotten, until it is mended.
    result.error = result.config.errors.front();
    if (result.config.errors.size() + result.config.more_errors > 1) result.error += " (and " + std::to_string(result.config.errors.size() + result.config.more_errors - 1) + " more)";
    result.error += "; no target is written until it reads";
  }
  return result;
}

// One target, from the first look to the last.
struct TargetPlan {
  config::ThemedTargetSpec spec;
  raw_ptr<const TemplateItem> item;
  config::ThemedTargetStatus status;
  bool wanted = true;    // the run is about this target (a run of one template plans all, writes and lists only its own)
  bool decided = false;  // refused or left already: there is nothing to write
  std::string entry;     // the file's name in its folder
  ThemedFolder parent;
  ThemedFileLook look;
};

// What the targets are judged against, and what the ones judged before claim.
struct Planning {
  raw_ptr<const ThemedRunRequest> request;
  raw_ptr<const std::vector<TemplateItem>> items;
  raw_ptr<const OutFolder> out;
  config::PlaceInputs places;
  config::ThemedFolders folders;
  std::vector<ThemedFileId> forbidden;
  std::optional<ThemedFileId> config_id;
  std::vector<std::string> taken;  // the paths, as text, of the targets before
  // What themed/out/ holds or will: by identity where the file is there, else by the folder and the name (ASCII case folded; composed and decomposed letters are not told
  // apart for a file that is not there yet, and then the second write finds the first and keeps it: TARGET_CHANGED).
  std::set<ThemedFileId> output_ids;
  std::set<std::pair<ThemedFileId, std::string>> output_names;
  std::set<ThemedFileId> target_ids;
  std::set<std::pair<ThemedFileId, std::string>> target_names;
};

void PlanTarget(Planning* planning, TargetPlan* target) {
  const config::ThemedTargetSpec& spec = target->spec;
  config::ThemedTargetStatus* status = &target->status;
  status->name = spec.name;
  status->template_name = spec.template_name;
  status->path = spec.path;
  auto refuse = [&](config::ThemedReason reason, std::string message = std::string()) {
    status->state = config::ThemedState::kRefused;
    status->reason = reason;
    status->message = message.empty() ? std::string(config::ThemedReasonMessage(reason)) : std::move(message);
    target->decided = true;
  };

  for (const TemplateItem& candidate : *planning->items) {
    if (candidate.output == spec.template_name) target->item = &candidate;
  }
  if (!target->item) {
    refuse(config::ThemedReason::kNoTemplate, "no template makes " + spec.template_name + " (it would be themed/" + spec.template_name + ".tpl)");
    return;
  }
  const config::ThemedPathJudgement judged = config::JudgeThemedTargetPath(spec.path, planning->places, planning->folders);
  if (!judged.ok) {
    refuse(judged.reason, judged.message);
    return;
  }
  status->resolved = judged.path;
  // Asked only of a target the run is about: a run of one template renders no other, and a target it is not about still claims its file.
  if (target->wanted && !target->item->ok) {
    status->state = config::ThemedState::kLeft;
    status->reason = config::ThemedReason::kTemplateError;
    status->message = config::ThemedReasonMessage(config::ThemedReason::kTemplateError);
    target->decided = true;
    return;
  }
  for (const std::string& other : planning->taken) {
    if (config::ThemedSamePath(planning->places.os, other, judged.path)) {
      refuse(config::ThemedReason::kDuplicatePath);
      return;
    }
  }

  const base::FilePath path = base::FilePath::FromUTF8Unsafe(judged.path);
  if (path.EndsWithSeparator()) {
    refuse(config::ThemedReason::kRefusedPath, "the path names a folder; it must name a file");
    return;
  }
  target->entry = path.BaseName().AsUTF8Unsafe();
  ThemedOpenFailure failure = ThemedOpenFailure::kNone;
  target->parent = ThemedFolder::Open(path.DirName(), &failure);
  if (!target->parent.ok()) {
    if (failure == ThemedOpenFailure::kLink) {
      refuse(config::ThemedReason::kRefusedPath, "the folder it goes in is a link, and Crescent does not write through a link there");
    } else {
      refuse(config::ThemedReason::kNoParent);
    }
    return;
  }
  // Where the folder really is, by what it is: every folder from it to the root.
  std::vector<ThemedFileId> chain;
  if (!target->parent.Lineage(&chain) || chain.empty()) {
    refuse(config::ThemedReason::kRefusedPath, "the folder it goes in could not be looked at");
    return;
  }
  if (AnyShared(chain, planning->forbidden)) {
    refuse(config::ThemedReason::kRefusedPath, "the folder it goes in is, or is inside, the Crescent app or the browser's data folder (compared by what they are, not by name); Crescent never writes there");
    return;
  }
  if (planning->config_id && std::ranges::find(chain, *planning->config_id) != chain.end()) {
    const OutFolder& out = *planning->out;
    const bool in_out = out.folder.ok() && !out.lineage.empty() && std::ranges::find(chain, out.lineage.front()) != chain.end();
    if (!in_out) {
      refuse(config::ThemedReason::kRefusedPath, "the folder it goes in is inside the config folder; only themed/out/ is written there, and Crescent does that by itself");
      return;
    }
  }

  target->look = target->parent.Look(target->entry, config::kMaxThemedTargetReadBytes + 1);
  const std::pair<ThemedFileId, std::string> key(chain.front(), LowerAscii(target->entry));
  // Only a plain file is known by what it is: a folder or a FIFO is refused as such, and is never taken for another one.
  const bool known = target->look.present && target->look.plain;
  const bool names_output = planning->output_names.contains(key) || (known && planning->output_ids.contains(target->look.id));
  const bool names_target = planning->target_names.contains(key) || (known && planning->target_ids.contains(target->look.id));
  if (names_output) {
    refuse(config::ThemedReason::kDuplicatePath, "that file is one Crescent writes itself in themed/out/");
    return;
  }
  if (names_target) {
    refuse(config::ThemedReason::kDuplicatePath, "another target already writes that file (the two names lead to one file)");
    return;
  }
  planning->target_names.insert(key);
  if (known) planning->target_ids.insert(target->look.id);
  planning->taken.push_back(judged.path);
}

// The person's answer for this target, if it is about what is there now: the same name, the same resolved path, the same file (device and inode) and the same bytes.
// An answer for anything else is no answer; the question is asked again.
const ThemedAnswer* AnswerFor(const std::vector<ThemedAnswer>& answers, const std::string& name, const std::string& path, const ThemedFileLook& look, const std::string& hash) {
  for (const ThemedAnswer& answer : answers) {
    if (answer.name == name && answer.path == path && look.present && answer.device == look.id.first && answer.inode == look.id.second && answer.seen == hash && !hash.empty()) {
      return &answer;
    }
  }
  return nullptr;
}

// What the pass does about a target that was planned: decides, and writes. `records` is saved after each change.
void WriteTarget(const ThemedRunRequest& request, const TestHooks& hooks, Records* records, TargetPlan* target, config::ThemedStatus* run) {
  if (target->decided) return;
  config::ThemedTargetStatus* status = &target->status;
  const TemplateItem& item = *target->item;
  const ThemedFileLook& look = target->look;
  const std::string& resolved = status->resolved;
  const std::string current_hash = (look.present && look.plain && look.readable) ? Sha256Hex(look.bytes) : std::string();
  const std::string output_hash = Sha256Hex(item.text);

  // The person's answers, for the bytes they were shown: a Leave is recorded; a Replace is used below.
  if (request.write && !current_hash.empty()) {
    if (AnswerFor(request.leave, status->name, resolved, look, current_hash)) records->SetLeft(status->name, resolved, look, current_hash);
  }
  const bool replace = AnswerFor(request.replace, status->name, resolved, look, current_hash) != nullptr;

  config::ThemedTargetFacts facts;
  facts.exists = look.present;
  facts.plain_file = look.plain;
  facts.safe = !look.unsafe && !look.unknown;
  facts.readable = look.readable;
  facts.current_hash = current_hash;
  facts.recorded_hash = records->HashFor(status->name, resolved, look);
  facts.left_hash = records->LeftFor(status->name, resolved, look);
  facts.output_hash = output_hash;
  const config::ThemedDecision decision = config::DecideThemedTarget(facts, replace);

  auto save = [&] {
    if (request.write && !records->Save()) run->record_failed = true;
  };
  auto refuse = [&](config::ThemedReason reason, std::string message = std::string()) {
    status->state = config::ThemedState::kRefused;
    status->reason = reason;
    status->message = message.empty() ? std::string(config::ThemedReasonMessage(reason)) : std::move(message);
  };

  if (decision.action == config::ThemedAction::kRefuse) {
    refuse(decision.reason);
    return;
  }
  if (decision.action == config::ThemedAction::kLeave) {
    status->state = config::ThemedState::kLeft;
    status->reason = decision.reason;
    status->message = config::ThemedReasonMessage(decision.reason);
    status->seen = current_hash;
    status->seen_device = look.id.first;
    status->seen_inode = look.id.second;
    status->asking = decision.ask;
    save();
    return;
  }
  if (decision.action == config::ThemedAction::kUnchanged) {
    status->state = config::ThemedState::kUnchanged;
    if (decision.adopt && request.write) records->Set(status->name, resolved, output_hash);
    save();
    return;
  }
  if (!request.write) {
    status->state = config::ThemedState::kWouldWrite;
    return;
  }

  ThemedWriteSpec spec;
  spec.name = target->entry;
  spec.text = item.text;
  spec.new_mode = 0644;  // a new file; an old one keeps its ordinary mode
  spec.keep_mode = true;
  spec.expect_absent = !look.present;
  if (look.present) spec.expects = base::BindRepeating(&HashIs, current_hash);
  spec.max_old_bytes = config::kMaxThemedTargetReadBytes + 1;
  // Replace keeps the old file once, whatever it holds: the very file, renamed; never skipped, never over another backup (refused before a byte is written).
  spec.back_up = replace && look.present;
  spec.before_rename = hooks.before_rename;
  spec.before_publish = hooks.before_publish;
  const ThemedWriteOutcome outcome = target->parent.Write(spec);
  switch (outcome.verdict) {
    case ThemedWriteVerdict::kWritten:
      status->state = config::ThemedState::kWritten;
      status->message = outcome.backed_up ? "the old file was kept as " + target->entry + config::kThemedBackupSuffix : std::string();
      records->Set(status->name, resolved, output_hash);
      if (outcome.second_name) records->AddSecondName(target->parent.path(), target->entry, outcome.leftover);
      save();
      if (!outcome.leftover.empty()) {
        // The write stands. A file that should not be there is: say so; the next pass accepts the target all the same.
        Warn warn{&run->warnings, &run->more_warnings};
        warn.Add(resolved + " was written, but " + outcome.leftover + " was left in its folder: " + outcome.detail);
      }
      break;
    case ThemedWriteVerdict::kChanged:
      // Not what was judged by the last look: given up, and asked about at the next pass.
      status->state = config::ThemedState::kLeft;
      status->reason = config::ThemedReason::kTargetChanged;
      status->message = "the file changed while it was being written, so Crescent left it alone";
      if (!outcome.leftover.empty()) status->message += ": " + outcome.detail;  // two saves at the last moment: the one that is not in place is still in the folder
      status->asking = true;
      break;
    case ThemedWriteVerdict::kLink: refuse(config::ThemedReason::kTargetLink); break;
    case ThemedWriteVerdict::kUnsafe: refuse(config::ThemedReason::kTargetUnsafe); break;
    case ThemedWriteVerdict::kBackupExists: refuse(config::ThemedReason::kBackupExists); break;
    case ThemedWriteVerdict::kNoExchange: refuse(config::ThemedReason::kNoExchange); break;
    case ThemedWriteVerdict::kFailed:
      status->state = config::ThemedState::kFailed;
      status->reason = config::ThemedReason::kWriteFailed;
      status->message = config::ThemedReasonMessage(config::ThemedReason::kWriteFailed) + (outcome.detail.empty() ? std::string() : " (" + outcome.detail + ")");
      break;
  }
}

}  // namespace

config::ThemedStatus ThemedEngine::Run(const ThemedRunRequest& request) {
  config::ThemedStatus status;
  status.checked = !request.write;
  Warn warn{&status.warnings, &status.more_warnings};
  if (request.config_folder.empty()) {
    warn.Add("there is no config folder, so there are no templates to write");
    return status;
  }
  if (Cancelled(request)) return status;
  Records records(request.record_file);
  if (request.write) records.DropSecondNames();  // before anything is looked at: a file with two names is refused

  config::PlaceInputs places = request.places;
  if (request.fill_places) request.fill_places.Run(&places);
  const TargetsFile targets_file = ReadTargets(request, &warn);
  const config::ThemedConfig& targets = targets_file.config;
  status.targets_error = targets_file.error;
  status.follow = config::ThemedFollowName(targets.follow);
  const ThemedLook& look = targets.follow == config::ThemedFollow::kSpace && request.space_look ? *request.space_look : request.profile_look;
  const config::TemplateColours colours = config::MakeTemplateColours(look.look, look.palette);

  std::vector<TemplateItem> items = CollectTemplates(request, &warn);
  const std::vector<ThemedFileId> forbidden = ForbiddenFolders(request);
  const OutFolder out = PrepareOutFolder(request, forbidden, &warn);

  bool found_only = request.only.empty();
  std::vector<size_t> shown;  // the templates the request is about, as indexes into `items`
  for (size_t i = 0; i < items.size(); ++i) {
    if (MatchesOnly(request.only, items[i])) {
      found_only = true;
      shown.push_back(i);
    }
  }
  if (!found_only) {
    config::ThemedTemplateStatus missing;
    missing.name = request.only;
    missing.source = "none";
    missing.error = "there is no template named " + request.only;
    status.templates.push_back(std::move(missing));
  }

  // ---- Look at everything first: the templates, their outputs, the targets. Nothing is written before every claim on a file is known. ----
  Planning planning;
  planning.request = &request;
  planning.items = &items;
  planning.out = &out;
  planning.places = places;
  planning.folders.os = places.os;
  planning.folders.app_bundle = request.app_bundle.AsUTF8Unsafe();
  planning.folders.data_folder = request.data_folder.AsUTF8Unsafe();
  planning.folders.config_folder = request.config_folder.AsUTF8Unsafe();
  planning.forbidden = forbidden;
  ThemedFileId config_id;
  if (ThemedIdOf(request.config_folder, &config_id)) planning.config_id = config_id;
  if (out.folder.ok() && !out.lineage.empty()) {
    for (const TemplateItem& item : items) planning.output_names.insert({out.lineage.front(), LowerAscii(item.output)});
  }

  const base::FilePath out_path = request.config_folder.AppendASCII(config::kThemeTemplatesFolderName).AppendASCII(config::kThemedOutFolderName);
  std::vector<ThemedFileLook> output_looks;  // for each of `shown`, what is in themed/out/ now
  for (const size_t index : shown) {
    TemplateItem& item = items[index];
    config::ThemedTemplateStatus entry;
    entry.name = item.file;
    entry.output = item.output;
    entry.source = item.source;
    RenderOne(&item, colours, &entry);
    ThemedFileLook output_look;
    if (entry.ok) {
      entry.path = out_path.AppendUTF8(item.output).AsUTF8Unsafe();
      if (out.folder.ok()) {
        output_look = out.folder.Look(item.output, config::kMaxThemeTemplateOutputBytes + 1);
        if (output_look.present && output_look.plain) planning.output_ids.insert(output_look.id);
      }
    } else {
      entry.reason = config::ThemedReason::kTemplateError;
    }
    output_looks.push_back(std::move(output_look));
    status.templates.push_back(std::move(entry));
  }

  std::vector<TargetPlan> plans;
  std::set<std::string> names;
  // Every target is planned, in the file's order, whatever template the run is about: what one claims, the others after it may not have. Only the ones the run is
  // about are written and listed.
  for (const config::ThemedTargetSpec& spec : targets.targets) {
    names.insert(spec.name);
    bool wanted = request.only.empty();
    for (const TemplateItem& item : items) wanted = wanted || (MatchesOnly(request.only, item) && item.output == spec.template_name);
    plans.emplace_back();
    plans.back().spec = spec;
    plans.back().wanted = wanted;
    PlanTarget(&planning, &plans.back());
  }

  // ---- Write: the outputs, then the targets. ----
  for (size_t n = 0; n < shown.size(); ++n) {
    if (Cancelled(request)) break;
    TemplateItem& item = items[shown[n]];
    config::ThemedTemplateStatus& entry = status.templates[n];
    if (!entry.ok) continue;
    const ThemedFileLook& old = output_looks[n];
    if (!out.usable) {
      entry.state = config::ThemedState::kRefused;
      entry.reason = config::ThemedReason::kTargetLink;
    } else if (old.present && !old.plain) {
      entry.state = config::ThemedState::kRefused;
      entry.reason = config::ThemedReason::kTargetLink;
    } else if (old.present && (old.unsafe || old.unknown)) {
      entry.state = config::ThemedState::kRefused;
      entry.reason = config::ThemedReason::kTargetUnsafe;
    } else if (old.present && old.readable && old.bytes == item.text) {
      entry.state = config::ThemedState::kUnchanged;
    } else if (!request.write) {
      entry.state = config::ThemedState::kWouldWrite;
    } else {
      ThemedWriteSpec spec;
      spec.name = item.output;
      spec.text = item.text;
      spec.new_mode = 0600;
      spec.keep_mode = false;
      spec.own = true;  // Crescent's own file: replaced by a rename
      spec.expect_absent = !old.present;
      if (old.present) spec.expects = base::BindRepeating(&AnyBytes);
      spec.max_old_bytes = config::kMaxThemeTemplateOutputBytes + 1;
      spec.before_rename = before_rename_;
      spec.before_publish = before_publish_;
      const ThemedWriteOutcome outcome = out.folder.Write(spec);
      if (outcome.verdict == ThemedWriteVerdict::kWritten) {
        entry.state = config::ThemedState::kWritten;
        ++status.files_written;
        if (outcome.second_name) {
          records.AddSecondName(out.folder.path(), item.output, outcome.leftover);
          if (!records.Save()) status.record_failed = true;
          warn.Add(entry.path + " was written, but " + outcome.leftover + " was left in its folder: " + outcome.detail);
        }
      } else if (outcome.verdict == ThemedWriteVerdict::kLink || outcome.verdict == ThemedWriteVerdict::kUnsafe) {
        entry.state = config::ThemedState::kRefused;
        entry.reason = outcome.verdict == ThemedWriteVerdict::kLink ? config::ThemedReason::kTargetLink : config::ThemedReason::kTargetUnsafe;
      } else {
        entry.state = config::ThemedState::kFailed;
        entry.reason = config::ThemedReason::kWriteFailed;
      }
    }
  }

  TestHooks hooks;
  hooks.before_rename = before_rename_;
  hooks.before_publish = before_publish_;
  for (TargetPlan& plan : plans) {
    if (Cancelled(request)) break;
    if (!plan.wanted) continue;
    WriteTarget(request, hooks, &records, &plan, &status);
    if (plan.status.state == config::ThemedState::kWritten) ++status.files_written;
  }
  for (TargetPlan& plan : plans) {
    if (plan.wanted) status.targets.push_back(std::move(plan.status));
  }
  // A local/themed.toml that does not read says nothing of which targets there are: what was written before is not forgotten until it is mended.
  if (request.write && request.only.empty() && !Cancelled(request) && targets_file.error.empty()) records.Keep(names);
  if (request.write && !records.Save()) status.record_failed = true;
  if (status.record_failed) warn.Add("what was written could not be recorded, so a target Crescent wrote may be reported as changed by something else");
  return status;
}

}  // namespace crescent
