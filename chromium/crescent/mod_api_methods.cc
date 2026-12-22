// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_methods.h"

#include <string>

#include "crescent/mod_api_permissions.h"
#include "crescent/workspace_registry.h"

namespace crescent {

ActiveSpaceMemory::ActiveSpaceMemory() = default;
ActiveSpaceMemory::~ActiveSpaceMemory() = default;

ThemeContext::ThemeContext() = default;
ThemeContext::ThemeContext(const ThemeContext& other) : key(other.key), look(other.look.Clone()) {}
ThemeContext& ThemeContext::operator=(const ThemeContext& other) {
  if (this != &other) {
    key = other.key;
    look = other.look.Clone();
  }
  return *this;
}
ThemeContext::ThemeContext(ThemeContext&&) = default;
ThemeContext& ThemeContext::operator=(ThemeContext&&) = default;
ThemeContext::~ThemeContext() = default;

ModApiResult::ModApiResult() = default;
ModApiResult::ModApiResult(ModApiResult&&) = default;
ModApiResult& ModApiResult::operator=(ModApiResult&&) = default;
ModApiResult::~ModApiResult() = default;

namespace {

ModApiResult Failed(std::string error) {
  ModApiResult result;
  result.error = std::move(error);
  return result;
}

ModApiResult Answer(base::Value value) {
  ModApiResult result;
  result.ok = true;
  result.values.Append(std::move(value));
  return result;
}

ModApiResult BadArguments(std::string_view method, std::string_view what) {
  return Failed("BAD_ARGUMENTS: crescent." + std::string(method) + " takes " + std::string(what));
}

}  // namespace

base::ListValue SpacesListValue(const base::DictValue& registry, std::string_view profile_dir) {
  base::ListValue spaces;
  if (registry.empty() || !IsValidWorkspaceRegistry(registry)) return spaces;
  for (const base::Value& value : *registry.FindList("spaces")) {
    const base::DictValue& record = value.GetDict();
    if (IsDraftSpaceRecord(record)) continue;
    const auto text = [&record](const char* key) {
      const std::string* found = record.FindString(key);
      return found ? *found : std::string();
    };
    spaces.Append(base::DictValue().Set("id", text("id")).Set("name", text("name")).Set("icon", text("icon")).Set("profile", std::string(profile_dir)));
  }
  return spaces;
}

base::DictValue SpacesActiveChangedValue(int window_id, std::string_view space_id) {
  return base::DictValue().Set("windowId", window_id).Set("spaceId", std::string(space_id));
}

ModApiResult RunModApi(std::string_view method, const base::ListValue& args, const config::ModApiCaller& caller, ModApiBackend* backend) {
  // First, and for every method: a caller that may not use the API gets the refusal and nothing else is done.
  const config::ModApiVerdict verdict = config::CheckModApiCall(caller, method);
  if (!verdict.allowed) return Failed(verdict.message);

  if (method == "theme.get") {
    if (!args.empty()) return BadArguments(method, "no arguments");
    return Answer(base::Value(backend->ThemeGet()));
  }
  if (method == "spaces.list") {
    if (!args.empty()) return BadArguments(method, "no arguments");
    return Answer(base::Value(backend->SpacesList()));
  }
  if (method == "spaces.getActive") {
    if (args.size() > 1) return BadArguments(method, "at most one argument, a window's number");
    int window_id = kModApiWindowIdCurrent;
    if (!args.empty() && !args[0].is_none()) {
      if (!args[0].is_int()) return BadArguments(method, "a window's number");
      window_id = args[0].GetInt();
    }
    const ModApiBackend::ActiveSpaceAnswer answer = backend->SpacesGetActive(window_id);
    if (answer.kind == ModApiBackend::ActiveSpaceAnswer::Kind::kNoWindow) return Failed("NOT_AVAILABLE: there is no such window");
    if (answer.kind == ModApiBackend::ActiveSpaceAnswer::Kind::kNoSpaces) {
      ModApiResult result;
      result.ok = true;  // no value: a window that has no Spaces is not an error
      return result;
    }
    return Answer(base::Value(answer.space));
  }
  // An event, or a method of a version this Crescent does not have.
  return Failed("NOT_AVAILABLE: crescent." + std::string(method) + " is not a method of this version of chrome.crescent");
}

std::string ActiveSpaceMemory::Resolve(const base::DictValue& registry, int window_id, std::string_view active) {
  if (active.empty()) {
    Forget(window_id);
    return std::string();
  }
  if (!IsDraftSpaceId(registry, active)) {
    by_window_[window_id] = std::string(active);
    return std::string(active);
  }
  // A draft: the Space the window showed before it, when that is known.
  const auto before = by_window_.find(window_id);
  if (before == by_window_.end()) return std::string();
  if (!HasRealSpaceID(registry, before->second)) {
    by_window_.erase(before);  // deleted while the panel was open
    return std::string();
  }
  return before->second;
}

void ActiveSpaceMemory::Forget(int window_id) { by_window_.erase(window_id); }

bool ThemeChangedFor(std::map<std::string, base::DictValue>& last, const std::vector<ThemeContext>& now, bool baseline) {
  bool changed = false;
  for (const ThemeContext& context : now) {
    const auto before = last.find(context.key);
    if (before != last.end() && before->second != context.look) changed = true;
  }
  last.clear();
  for (const ThemeContext& context : now) last.emplace(context.key, context.look.Clone());
  return changed && !baseline;
}

bool ActiveSpaceTold(const std::string* before, const std::string& now) { return before ? *before != now : !now.empty(); }

bool ModApiWindowListed(const ModApiWindowFacts& facts) {
  return facts.in_this_profile && !facts.off_the_record && facts.normal_type && !facts.delete_scheduled && !facts.closing_all;
}

int FirstListedWindow(const std::vector<ModApiWindowFacts>& windows) {
  for (size_t i = 0; i < windows.size(); ++i) {
    if (ModApiWindowListed(windows[i])) return static_cast<int>(i);
  }
  return -1;
}

std::vector<std::string> EventRecipients(std::string_view event, const std::vector<std::pair<std::string, config::ModApiCaller>>& callers) {
  std::vector<std::string> recipients;
  const std::string_view method = ModApiMethodOfEvent(event);
  if (method.empty()) return recipients;
  for (const auto& [id, caller] : callers) {
    if (config::CheckModApiCall(caller, method).allowed) recipients.push_back(id);
  }
  return recipients;
}

}  // namespace crescent
