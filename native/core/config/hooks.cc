// Copyright 2026 Crescent Authors. MIT License.
// The rules of hooks (see hooks.h).
#include "native/core/config/hooks.h"

#include <algorithm>
#include <set>
#include <utility>

#include "native/core/config/loader.h"

namespace crescent::config {

namespace {

std::string Argument(std::string_view text) { return std::string(text.substr(0, text.find('\0'))); }

bool EndsWith(std::string_view text, std::string_view end) { return text.size() >= end.size() && text.substr(text.size() - end.size()) == end; }

// The end of `text` of at most `max_bytes`, not starting inside a UTF-8 sequence.
std::string_view Tail(std::string_view text, size_t max_bytes) {
  if (text.size() <= max_bytes) return text;
  text.remove_prefix(text.size() - max_bytes);
  while (!text.empty() && (static_cast<unsigned char>(text.front()) & 0xC0) == 0x80) text.remove_prefix(1);
  return text;
}

std::string_view TrimLineEnds(std::string_view text) {
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

}  // namespace

const char* HookEventName(HookEvent event) {
  switch (event) {
    case HookEvent::kSpaceSwitched: return "space-switched";
    case HookEvent::kThemeChanged: return "theme-changed";
    case HookEvent::kDownloadFinished: return "download-finished";
    case HookEvent::kProfileSwitched: return "profile-switched";
    case HookEvent::kPostUpdate: return "post-update";
    case HookEvent::kThemedWritten: return "themed-written";
  }
  return "";
}

std::string HookEventFolderName(HookEvent event) { return std::string(HookEventName(event)) + ".d"; }

HookInvocation SpaceSwitchedHook(std::string_view space_name, std::string_view space_id) {
  return {HookEvent::kSpaceSwitched, {Argument(space_name), Argument(space_id)}};
}
HookInvocation ThemeChangedHook(std::string_view theme_name, std::string_view colour_mode) {
  return {HookEvent::kThemeChanged, {Argument(theme_name), Argument(colour_mode)}};
}
HookInvocation DownloadFinishedHook(std::string_view file_path) { return {HookEvent::kDownloadFinished, {Argument(file_path)}}; }
HookInvocation ProfileSwitchedHook(std::string_view profile_name) { return {HookEvent::kProfileSwitched, {Argument(profile_name)}}; }
HookInvocation PostUpdateHook(std::string_view previous_version, std::string_view new_version) {
  return {HookEvent::kPostUpdate, {Argument(previous_version), Argument(new_version)}};
}

HookInvocation ThemedWrittenHook(const std::vector<std::string>& file_paths) {
  HookInvocation invocation;
  invocation.event = HookEvent::kThemedWritten;
  for (const std::string& path : file_paths) {
    if (invocation.arguments.size() >= 128) break;
    invocation.arguments.push_back(Argument(path));
  }
  return invocation;
}

std::optional<HookInvocation> PostUpdateAtStart(const std::optional<std::string>& recorded, std::string_view current, bool current_is_newer) {
  if (!recorded.has_value() || recorded->empty() || current.empty() || *recorded == current || !current_is_newer) return std::nullopt;
  return PostUpdateHook(*recorded, current);
}

bool HookMayFire(HookProfile profile) { return profile == HookProfile::kBrowser || profile == HookProfile::kRegular; }

bool IsStateHookEvent(HookEvent event) {
  return event == HookEvent::kSpaceSwitched || event == HookEvent::kThemeChanged || event == HookEvent::kProfileSwitched;
}

std::vector<HookInvocation> HookFrontTracker::Note(const HookFrontState& state, bool quiet) {
  std::vector<HookInvocation> fired;
  auto changed = [quiet](std::optional<std::string>& last, std::string value) {
    const bool different = last.has_value() && *last != value;
    last = std::move(value);
    return different && !quiet;
  };
  if (!state.profile_key.empty() && changed(profile_, state.profile_key)) fired.push_back(ProfileSwitchedHook(state.profile_name));
  if (!state.space_id.empty() && changed(space_, state.profile_key + '\n' + state.space_id)) {
    fired.push_back(SpaceSwitchedHook(state.space_name, state.space_id));
  }
  if (!state.theme.empty() && changed(theme_, state.theme + '\n' + state.colour_mode)) fired.push_back(ThemeChangedHook(state.theme, state.colour_mode));
  return fired;
}

bool IsIgnoredHookName(std::string_view name) { return name == ".DS_Store"; }

std::string HookNameSkipReason(std::string_view name) {
  if (!name.empty() && name.front() == '.') return "its name starts with a dot";
  if (EndsWith(name, "~")) return "its name ends in ~ (an editor's backup)";
  for (const char* end : {".bak", ".swp", ".disabled"}) {
    if (EndsWith(name, end)) return std::string("its name ends in ") + end;
  }
  return std::string();
}

bool LooksLikeProgram(std::string_view head) {
  if (head.substr(0, 2) == "#!") return true;
  if (head.size() < 4) return false;
  const std::string_view magic = head.substr(0, 4);
  // ELF, then Mach-O (32 and 64 bit, either byte order) and the universal ("fat") wrapper.
  for (std::string_view known : {std::string_view("\x7f" "ELF", 4), std::string_view("\xfe\xed\xfa\xce", 4), std::string_view("\xce\xfa\xed\xfe", 4),
                                 std::string_view("\xfe\xed\xfa\xcf", 4), std::string_view("\xcf\xfa\xed\xfe", 4), std::string_view("\xca\xfe\xba\xbe", 4),
                                 std::string_view("\xbe\xba\xfe\xca", 4)}) {
    if (magic == known) return true;
  }
  return false;
}

bool StartsLikeLinuxProgram(const char* head, size_t size) {
  if (size >= 2 && head[0] == '#' && head[1] == '!') return true;
  return size >= 4 && head[0] == '\x7f' && head[1] == 'E' && head[2] == 'L' && head[3] == 'F';
}

std::string HookFolderSkipReason(const std::vector<HookFolderFacts>& folders, uint32_t user) {
  for (const HookFolderFacts& folder : folders) {
    if (folder.owner != user && folder.owner != 0) return "the folder " + folder.path + " belongs to another user";
    if (folder.acl_writable) return "an access list lets others write to the folder " + folder.path + " (ls -lde)";
    const bool shared_but_safe = folder.owner == 0 && (folder.mode & 01000) != 0;
    if ((folder.mode & 0022) != 0 && !shared_but_safe) return "others can write to the folder " + folder.path + " (chmod go-w)";
  }
  return std::string();
}

std::string HookSkipReason(std::string_view name, const HookFileFacts& facts, uint32_t user) {
  std::string by_name = HookNameSkipReason(name);
  if (!by_name.empty()) return by_name;
  switch (facts.type) {
    case HookFileType::kRegular: break;
    case HookFileType::kFolder: return "it is a folder";
    case HookFileType::kOther: return "it is not a regular file";
    case HookFileType::kBrokenLink: return "it is a link to nothing";
    case HookFileType::kUnreadable: return "it cannot be looked at";
  }
  // A file of the person's own; through a link, also one that belongs to the system.
  if (facts.owner != user && !(facts.link && facts.owner == 0)) {
    return facts.link ? "it is a link to a file that belongs to another user" : "it is not owned by you";
  }
  if ((facts.mode & (facts.owner == user ? 0100 : 0001)) == 0) return "it is not executable (chmod +x)";
  if ((facts.mode & 0022) != 0) return "others can write to it (chmod go-w)";
  if (facts.acl_writable) return "an access list lets others write to it (ls -le)";
  std::string by_folder = HookFolderSkipReason(facts.folders, user);
  if (!by_folder.empty()) return by_folder;
  if (!facts.readable) return "it can't be read";
  if (!LooksLikeProgram(facts.head)) return "it does not start with #! and is not a program";
  return std::string();
}

void SortHookNames(std::vector<std::string>* names) { std::sort(names->begin(), names->end()); }  // std::string compares bytes as unsigned

std::map<std::string, std::string> InheritedProgramEnvironment(const std::map<std::string, std::string>& browser, std::string_view config_folder, bool linux_desktop) {
  std::map<std::string, std::string> environment;
  auto inherit = [&](const char* name) {
    const auto found = browser.find(name);
    if (found != browser.end()) environment.emplace(found->first, found->second);
  };
  for (const char* name : kInheritedHookEnvironment) inherit(name);
  if (linux_desktop) {
    for (const char* name : kInheritedLinuxHookEnvironment) inherit(name);
  }
  environment["CRESCENT_CONFIG_DIR"] = std::string(config_folder);
  return environment;
}

std::map<std::string, std::string> HookEnvironment(const std::map<std::string, std::string>& browser, std::string_view config_folder, HookEvent event,
                                                   bool linux_desktop) {
  std::map<std::string, std::string> environment = InheritedProgramEnvironment(browser, config_folder, linux_desktop);
  environment["CRESCENT_EVENT"] = HookEventName(event);
  return environment;
}

void HookDebouncer::Fire(HookInvocation invocation, int64_t now_ms) {
  if (!IsStateHookEvent(invocation.event)) {
    waiting_.push_back({now_ms, now_ms, std::move(invocation)});
    return;
  }
  int64_t first_ms = now_ms;
  std::erase_if(waiting_, [&](const Waiting& waiting) {
    if (waiting.invocation.event != invocation.event) return false;
    first_ms = waiting.first_ms;
    return true;
  });
  waiting_.push_back({first_ms, std::min(now_ms + window_ms_, first_ms + max_wait_ms_), std::move(invocation)});
}

std::vector<HookInvocation> HookDebouncer::TakeDue(int64_t now_ms) {
  std::vector<HookInvocation> due;
  std::vector<Waiting> later;
  for (Waiting& waiting : waiting_) {
    if (waiting.due_ms <= now_ms) {
      due.push_back(std::move(waiting.invocation));
    } else {
      later.push_back(std::move(waiting));
    }
  }
  waiting_ = std::move(later);
  return due;
}

std::optional<int64_t> HookDebouncer::NextDue() const {
  std::optional<int64_t> next;
  for (const Waiting& waiting : waiting_) {
    if (!next.has_value() || waiting.due_ms < *next) next = waiting.due_ms;
  }
  return next;
}

bool HookQueue::Add(uint64_t run, uint64_t firing) {
  if (std::ranges::count_if(waiting_, [](const Item& item) { return !item.state.has_value(); }) >= static_cast<std::ptrdiff_t>(kMaxWaitingHooks)) return false;
  waiting_.push_back({run, firing, std::nullopt});
  return true;
}

std::vector<uint64_t> HookQueue::AddState(HookEvent event, uint64_t firing, const std::vector<uint64_t>& runs) {
  const auto active = active_.find(event);
  std::vector<uint64_t> replaced;
  std::deque<Item> kept;
  std::optional<size_t> place;  // where the older firing waited: the latest takes its turn
  for (const Item& item : waiting_) {
    if (item.state == event && (active == active_.end() || item.firing != active->second)) {
      if (!place.has_value()) place = kept.size();
      replaced.push_back(item.run);
    } else {
      kept.push_back(item);
    }
  }
  size_t at = place.value_or(kept.size());
  for (uint64_t run : runs) kept.insert(kept.begin() + static_cast<std::ptrdiff_t>(at++), {run, firing, event});
  waiting_ = std::move(kept);
  return replaced;
}

std::optional<uint64_t> HookQueue::Start() {
  if (running_.size() >= kMaxRunningHooks) return std::nullopt;
  std::set<uint64_t> busy;
  for (const auto& [run, item] : running_) busy.insert(item.firing);
  for (auto it = waiting_.begin(); it != waiting_.end(); ++it) {
    const Item item = *it;
    if (busy.contains(item.firing)) continue;
    if (item.state.has_value()) {
      const auto active = active_.find(*item.state);
      if (active != active_.end() && active->second != item.firing) continue;
      active_[*item.state] = item.firing;
    }
    waiting_.erase(it);
    running_.emplace(item.run, item);
    return item.run;
  }
  return std::nullopt;
}

void HookQueue::Done(uint64_t run) {
  const auto found = running_.find(run);
  if (found == running_.end()) return;
  const Item item = found->second;
  running_.erase(found);
  if (!item.state.has_value()) return;
  auto same_firing = [&](const Item& other) { return other.firing == item.firing; };
  if (std::ranges::none_of(waiting_, same_firing) && std::ranges::none_of(running_, same_firing, [](const auto& entry) { return entry.second; })) {
    active_.erase(*item.state);
  }
}

std::string LastOutputLine(std::string_view output, size_t max_bytes) {
  std::string_view text = TrimLineEnds(output);
  const size_t newline = text.rfind('\n');
  if (newline != std::string_view::npos) text.remove_prefix(newline + 1);
  return std::string(Tail(text, max_bytes));
}

std::string LastOutputLines(std::string_view output, size_t max_lines, size_t max_bytes) {
  const std::string_view text = TrimLineEnds(output);
  size_t start = text.size();
  for (size_t line = 0; line < max_lines && start > 0; ++line) {
    const size_t newline = text.rfind('\n', start - 1);
    if (newline == std::string_view::npos) {
      start = 0;
      break;
    }
    start = line + 1 == max_lines ? newline + 1 : newline;
  }
  return std::string(Tail(text.substr(start), max_bytes));
}

std::string HookRunText(const HookRun& run) {
  switch (run.outcome) {
    case HookRun::Outcome::kExited: return "exited with " + std::to_string(run.code);
    case HookRun::Outcome::kTimedOut: return "timed out";
    case HookRun::Outcome::kSignalled: return "was stopped by signal " + std::to_string(run.code);
    case HookRun::Outcome::kNotStarted: return "could not be started";
    case HookRun::Outcome::kUnknown: return "ended with an unknown result";
  }
  return std::string();
}

std::string HookLabel(std::string_view path) {
  std::string label(path);
  const size_t folder = label.find(".d/");
  if (folder != std::string::npos) label.erase(folder, 2);
  return label;
}

std::string HooksStatusLine(const HooksStatus& status) {
  if (!status.supported) return status.folder_exists ? std::string(kHooksUnsupportedMessage) : std::string();
  std::string failed, skipped;
  size_t problems = 0;
  for (const HookEventStatus& event : status.events) {
    for (const HookEntry& hook : event.hooks) {
      if (!hook.skipped.empty()) {
        ++problems;
        if (skipped.empty()) skipped = "hooks: " + HookLabel(hook.path) + " skipped: " + hook.skipped;
      } else if (hook.last_run.has_value() && hook.last_run->failed()) {
        ++problems;
        if (failed.empty()) failed = "hooks: " + HookLabel(hook.path) + " " + HookRunText(*hook.last_run);
      }
    }
  }
  std::string line = failed.empty() ? skipped : failed;
  if (problems > 1) line += " (and " + std::to_string(problems - 1) + " more)";
  return line;
}

std::string BuildHooksJson(const HooksStatus& status) {
  if (!status.supported) return "{\"note\": " + JsonString(kHooksUnsupportedMessage) + "}";
  std::string out = "{\n    \"folderExists\": ";
  out += status.folder_exists ? "true" : "false";
  out += ",\n    \"events\": [";
  for (size_t e = 0; e < status.events.size(); ++e) {
    const HookEventStatus& event = status.events[e];
    out += e == 0 ? "\n      {" : ",\n      {";
    out += "\"event\": " + JsonString(HookEventName(event.event)) + ", \"hooks\": [";
    for (size_t h = 0; h < event.hooks.size(); ++h) {
      const HookEntry& hook = event.hooks[h];
      out += h == 0 ? "\n        {" : ",\n        {";
      out += "\"path\": " + JsonString(hook.path);
      if (!hook.skipped.empty()) out += ", \"skipped\": " + JsonString(hook.skipped);
      if (hook.last_run.has_value()) {
        const HookRun& run = *hook.last_run;
        out += ", \"lastRun\": {\"time\": " + JsonString(run.time) + ", \"exit\": ";
        out += run.outcome == HookRun::Outcome::kExited ? std::to_string(run.code) : JsonString(HookRunText(run));
        out += ", \"stderr\": " + JsonString(run.last_error_line) + "}";
      }
      out += "}";
    }
    out += event.hooks.empty() ? "]" : "\n      ]";
    if (event.more > 0) out += ", \"more\": " + std::to_string(event.more);
    out += "}";
  }
  out += status.events.empty() ? "]\n  }" : "\n    ]\n  }";
  return out;
}

}  // namespace crescent::config
