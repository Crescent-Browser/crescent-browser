// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/safe_mode.h"

#include "native/core/config/loader.h"

#include <algorithm>
#include <cerrno>
#include <iterator>
#include <string>
#include <utility>

#if !defined(_WIN32)
#include <fcntl.h>
#include <stdio.h>
#include <sys/types.h>
#include <unistd.h>

#include "native/core/fs/fs.h"
#endif

namespace crescent::config {

namespace {

std::string JoinSpaced(const std::vector<std::string>& parts) {
  std::string out;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) out += "   ";
    out += parts[i];
  }
  return out;
}

std::vector<std::string> CountPhrases(SkippedCounts counts) {
  std::vector<std::string> out;
  auto add = [&](int count, const char* one, const char* many) {
    if (count <= 0) return;
    out.push_back(std::to_string(count) + " " + (count == 1 ? one : many));
  };
  add(counts.themes, "theme", "themes");
  add(counts.hooks, "hook", "hooks");
  add(counts.scripts, "script", "scripts");
  add(counts.modes, "mode", "modes");
  return out;
}

#if !defined(_WIN32)
struct Fd {
  int fd = -1;
  ~Fd() {
    if (fd >= 0) ::close(fd);
  }
  Fd() = default;
  Fd(const Fd&) = delete;
  Fd& operator=(const Fd&) = delete;
};

int OpenFile(const char* path, int flags, mode_t mode) {
  for (;;) {
    const int fd = ::open(path, flags, mode);
    if (fd >= 0 || errno != EINTR) return fd;
  }
}

bool WriteAll(int fd, const std::string& text) {
  size_t done = 0;
  while (done < text.size()) {
    const ssize_t wrote = ::write(fd, text.data() + done, text.size() - done);
    if (wrote < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    if (wrote == 0) return false;
    done += static_cast<size_t>(wrote);
  }
  return true;
}

void FsyncParent(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  if (slash == std::string::npos) return;
  const std::string parent = slash == 0 ? std::string("/") : path.substr(0, slash);
  Fd dir;
  dir.fd = OpenFile(parent.c_str(), O_RDONLY | O_CLOEXEC, 0);
  if (dir.fd >= 0) ::fsync(dir.fd);
}
#endif

}  // namespace

const char* SafeModeReasonName(SafeModeReason reason) {
  switch (reason) {
    case SafeModeReason::kSwitch: return "switch";
    case SafeModeReason::kOption: return "option";
    case SafeModeReason::kEarlyExits: return "early_exits";
    case SafeModeReason::kNone: return "";
  }
  return "";
}

SafeModeDecision DecideSafeMode(const SafeModeInputs& inputs) {
  SafeModeDecision decision;
  if (inputs.normal_restart) return decision;
  if (inputs.command_switch || inputs.environment) {
    decision.on = true;
    decision.reason = SafeModeReason::kSwitch;
    return decision;
  }
  if (inputs.option_key_held) {
    decision.on = true;
    decision.reason = SafeModeReason::kOption;
    return decision;
  }
  // The automatic count is off for a copy started with --user-data-dir, unless the testing switch forced the count.
  const bool automatic = inputs.early_exits_forced || !inputs.has_user_data_dir;
  if (automatic && inputs.early_exits >= kEarlyExitsForSafeMode) {
    decision.on = true;
    decision.reason = SafeModeReason::kEarlyExits;
  }
  return decision;
}

int NextEarlyExits(int read) {
  if (read < 0) read = 0;
  if (read >= kEarlyExitsForSafeMode) return 0;
  return read + 1;
}

std::string SafeModeReasonSentence(SafeModeReason reason) {
  switch (reason) {
    case SafeModeReason::kEarlyExits:
      return "Crescent closed unexpectedly twice in a row, so it did not read your config folder this time. Your files are unchanged.";
    case SafeModeReason::kOption:
      return "You held the Option key while Crescent started, so it did not read your config folder this time. Your files are unchanged.";
    case SafeModeReason::kSwitch:
      return "Crescent was started with the safe-mode switch, so it did not read your config folder this time. Your files are unchanged.";
    case SafeModeReason::kNone:
      return std::string();
  }
  return std::string();
}

std::string MoreNamesText(size_t more) { return "and " + std::to_string(more) + " more"; }

bool IsSafeModeFirstName(std::string_view name) { return std::find(kSafeModeFirstNames.begin(), kSafeModeFirstNames.end(), name) != kSafeModeFirstNames.end(); }

std::vector<std::string> ChooseSkippedNames(std::vector<std::string> all, size_t limit, size_t not_collected) {
  std::sort(all.begin(), all.end());
  all.erase(std::unique(all.begin(), all.end()), all.end());
  std::vector<std::string> first;
  std::vector<std::string> rest;
  for (std::string& name : all) {
    (IsSafeModeFirstName(name) ? first : rest).push_back(std::move(name));
  }
  // The files the folder is read for come first in the choice, so that a long folder never hides settings.toml; the answer is in name order.
  const size_t room = limit > first.size() ? limit - first.size() : 0;
  const size_t dropped = rest.size() > room ? rest.size() - room : 0;
  rest.resize(rest.size() - dropped);
  const size_t left_out = dropped + not_collected;
  std::vector<std::string> chosen = std::move(first);
  chosen.insert(chosen.end(), std::make_move_iterator(rest.begin()), std::make_move_iterator(rest.end()));
  std::sort(chosen.begin(), chosen.end());
  if (left_out > 0) chosen.push_back(MoreNamesText(left_out));
  return chosen;
}

std::vector<std::string> SkippedSummary(const std::vector<std::string>& names, SkippedCounts counts) {
  std::vector<std::string> items = names;
  const std::vector<std::string> phrases = CountPhrases(counts);
  items.insert(items.end(), phrases.begin(), phrases.end());
  return items;
}

std::string SafeModeListingText(SkippedFolder folder, const std::vector<std::string>& names, SkippedCounts counts) {
  if (folder == SkippedFolder::kUnchosen) return "Not loaded:\n  No config folder could be chosen.";
  if (folder == SkippedFolder::kMissing) return "Not loaded:\n  The config folder is not there.";
  if (folder == SkippedFolder::kLinked) return "Not loaded:\n  The config folder is a link, so its contents were not listed.";
  const std::vector<std::string> phrases = CountPhrases(counts);
  if (names.empty() && phrases.empty()) return "Not loaded:\n  Nothing is in the config folder.";
  std::string text = "Not loaded:\n";
  if (!names.empty()) text += "  " + JoinSpaced(names);
  if (!phrases.empty()) {
    if (!names.empty()) text += "\n";
    text += "  " + JoinSpaced(phrases);
  }
  return text;
}

std::string BuildSafeModeJson(const SafeModeStatus& status) {
  std::string out = "{\"on\": ";
  out += status.on ? "true" : "false";
  out += ", \"reason\": ";
  out += JsonString(SafeModeReasonName(status.reason));
  out += ", \"skipped\": [";
  for (size_t i = 0; i < status.skipped.size(); ++i) {
    if (i > 0) out += ", ";
    out += JsonString(status.skipped[i]);
  }
  out += "]}";
  return out;
}

StartStateRead ParseStartState(std::string_view text) {
  StartStateRead read;
  size_t i = 0;
  auto space = [&] {
    while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r')) ++i;
  };
  auto literal = [&](std::string_view token) {
    space();
    if (!text.substr(i).starts_with(token)) return false;
    i += token.size();
    return true;
  };
  if (!literal("{") || !literal("\"earlyExits\"") || !literal(":")) return read;
  space();
  if (i >= text.size() || text[i] < '0' || text[i] > '9') return read;
  int value = 0;
  while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
    const int digit = text[i] - '0';
    if (value > (1000000 - digit) / 10) return read;
    value = value * 10 + digit;
    ++i;
  }
  if (!literal("}")) return read;
  space();
  if (i != text.size()) return read;
  read.ok = true;
  read.early_exits = value;
  return read;
}

std::string FormatStartState(int early_exits) {
  if (early_exits < 0) early_exits = 0;
  return std::string("{\"earlyExits\": ") + std::to_string(early_exits) + "}\n";
}

#if defined(_WIN32)
StartMarker ReadStartMarker(const std::string&) {
  StartMarker read;
  read.ok = true;
  read.absent = true;
  return read;
}
bool WriteStartMarker(const std::string&, int) { return false; }
#else
StartMarker ReadStartMarker(const std::string& path) {
  StartMarker read;
  if (path.empty() || path.find('\0') != std::string::npos) return read;
  // The file layer's own-file read: opened without blocking and never through a link, then checked with fstat on the open descriptor, so a pipe or a folder put
  // where the marker belongs is refused without a wait, and the bytes are capped.
  std::string text;
  switch (fs::ReadOwnRegularFile(path, kStartStateMaxBytes, &text)) {
    case fs::ReadOutcome::kAbsent:
      read.ok = true;
      read.absent = true;
      return read;
    case fs::ReadOutcome::kOk:
      break;
    case fs::ReadOutcome::kNotRegular:
    case fs::ReadOutcome::kTooLarge:
    case fs::ReadOutcome::kFailed:
      return read;
  }
  const StartStateRead parsed = ParseStartState(text);
  if (!parsed.ok) return read;
  read.ok = true;
  read.early_exits = parsed.early_exits;
  return read;
}

bool WriteStartMarker(const std::string& path, int early_exits) {
  if (path.empty() || path.find('\0') != std::string::npos) return false;
  const std::string text = FormatStartState(early_exits);
  const std::string tmp = path + ".tmp";
  ::unlink(tmp.c_str());
  const int fd = OpenFile(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  const bool wrote = WriteAll(fd, text) && ::fsync(fd) == 0;
  const int closed = ::close(fd);
  if (!wrote || closed != 0) {
    ::unlink(tmp.c_str());
    return false;
  }
  if (::rename(tmp.c_str(), path.c_str()) != 0) {
    ::unlink(tmp.c_str());
    return false;
  }
  FsyncParent(path);
  return true;
}
#endif

bool ResetStartMarker(const std::string& path) { return WriteStartMarker(path, 0); }

}  // namespace crescent::config
