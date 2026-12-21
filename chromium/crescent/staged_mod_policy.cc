// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/staged_mod_policy.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <utility>
#include <vector>

#include "base/no_destructor.h"
#include <native/core/config/mod_manifest.h>
#include <native/core/config/mods_state.h>

namespace crescent {

namespace {

struct State {
  State();
  ~State();
  std::map<std::pair<base::FilePath, std::string>, StagedModRecord> records;  // (Profile, extension id) -> the live record
};

State::State() = default;
State::~State() = default;

State& Get() {
  static base::NoDestructor<State> state;
  return *state;
}

// A path's parts as UTF-8 (a FilePath's own are wide on Windows).
std::vector<std::string> Parts(const base::FilePath& path) {
  std::vector<std::string> out;
  for (const base::FilePath::StringType& part : path.GetComponents()) out.push_back(base::FilePath(part).AsUTF8Unsafe());
  return out;
}

bool IsHashName(const std::string& name) {
  return name.size() == 64 && std::all_of(name.begin(), name.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}  // namespace

StagedModRecord::StagedModRecord() = default;
StagedModRecord::StagedModRecord(const StagedModRecord&) = default;
StagedModRecord& StagedModRecord::operator=(const StagedModRecord&) = default;
StagedModRecord::~StagedModRecord() = default;

bool IsStagedPath(const base::FilePath& path) { return !path.empty() && config::IsStagingPath(Parts(path)); }

bool AuthorizeStagedMod(const base::FilePath& profile_path, const StagedModRecord& record) {
  if (profile_path.empty() || record.extension_id.empty() || !record.folder.IsAbsolute() || record.folder.ReferencesParent()) return false;
  // The folder has to be exactly <staging folder>/<mod id>/<content hash>, of the mod that has this extension id.
  const std::vector<std::string> parts = Parts(record.folder);
  if (parts.size() < 3 || parts[parts.size() - 3] != config::kStagedModsFolderName) return false;
  const std::vector<std::string> below = {parts[parts.size() - 2], parts.back()};
  if (!IsHashName(below[1]) || record.hash != below[1]) return false;
  if (!config::IsStagedModExtension(below, record.extension_id, config::ModExtensionKey(below[0]))) return false;
  Get().records[{profile_path, record.extension_id}] = record;
  return true;
}

void RevokeStagedMod(const base::FilePath& profile_path, const std::string& extension_id) { Get().records.erase({profile_path, extension_id}); }

void RevokeStagedModOfGeneration(const base::FilePath& profile_path, const std::string& extension_id, uint64_t generation) {
  State& state = Get();
  const auto found = state.records.find({profile_path, extension_id});
  if (found != state.records.end() && found->second.generation == generation) state.records.erase(found);
}

bool HasStagedModRecord(const base::FilePath& profile_path, const std::string& extension_id) { return Get().records.contains({profile_path, extension_id}); }

void ForgetStagedMods(const base::FilePath& profile_path) {
  State& state = Get();
  for (auto it = state.records.begin(); it != state.records.end();) it = it->first.first == profile_path ? state.records.erase(it) : std::next(it);
}

StagedModVerdict JudgeStagedExtension(const base::FilePath& profile_path, const base::FilePath& extension_path, const std::string& extension_id) {
  if (!IsStagedPath(extension_path)) return StagedModVerdict::kNotStaged;
  const State& state = Get();
  const auto found = state.records.find({profile_path, extension_id});
  if (found == state.records.end() || extension_path.ReferencesParent() || found->second.folder != extension_path) return StagedModVerdict::kRefused;
  return StagedModVerdict::kAuthorized;
}

bool StagedModMayLoad(const base::FilePath& profile_path, const base::FilePath& extension_path, const std::string& extension_id, bool owned_by_engine) {
  switch (JudgeStagedExtension(profile_path, extension_path, extension_id)) {
    case StagedModVerdict::kNotStaged: return true;
    case StagedModVerdict::kAuthorized: return owned_by_engine;
    case StagedModVerdict::kRefused: return false;
  }
  return false;
}

}  // namespace crescent
