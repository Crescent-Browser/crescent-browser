// Copyright 2026 Crescent Authors. MIT License.
// What a pass of the theme templates did, in words and JSON: see themed_status.h.
#include "native/core/config/themed_status.h"

#include <string>
#include <utility>

#include "native/core/config/loader.h"  // JsonString

namespace crescent::config {

ThemedTemplateStatus::ThemedTemplateStatus() = default;
ThemedTemplateStatus::ThemedTemplateStatus(const ThemedTemplateStatus&) = default;
ThemedTemplateStatus::ThemedTemplateStatus(ThemedTemplateStatus&&) = default;
ThemedTemplateStatus& ThemedTemplateStatus::operator=(const ThemedTemplateStatus&) = default;
ThemedTemplateStatus& ThemedTemplateStatus::operator=(ThemedTemplateStatus&&) = default;
ThemedTemplateStatus::~ThemedTemplateStatus() = default;

ThemedTargetStatus::ThemedTargetStatus() = default;
ThemedTargetStatus::ThemedTargetStatus(const ThemedTargetStatus&) = default;
ThemedTargetStatus::ThemedTargetStatus(ThemedTargetStatus&&) = default;
ThemedTargetStatus& ThemedTargetStatus::operator=(const ThemedTargetStatus&) = default;
ThemedTargetStatus& ThemedTargetStatus::operator=(ThemedTargetStatus&&) = default;
ThemedTargetStatus::~ThemedTargetStatus() = default;

ThemedStatus::ThemedStatus() = default;
ThemedStatus::ThemedStatus(const ThemedStatus&) = default;
ThemedStatus::ThemedStatus(ThemedStatus&&) = default;
ThemedStatus& ThemedStatus::operator=(const ThemedStatus&) = default;
ThemedStatus& ThemedStatus::operator=(ThemedStatus&&) = default;
ThemedStatus::~ThemedStatus() = default;

const char* ThemedReasonCode(ThemedReason reason) {
  switch (reason) {
    case ThemedReason::kNone: return "";
    case ThemedReason::kTargetChanged: return "TARGET_CHANGED";
    case ThemedReason::kTargetLink: return "TARGET_LINK";
    case ThemedReason::kNoParent: return "NO_PARENT";
    case ThemedReason::kRefusedPath: return "REFUSED_PATH";
    case ThemedReason::kNoTemplate: return "NO_TEMPLATE";
    case ThemedReason::kTemplateError: return "TEMPLATE_ERROR";
    case ThemedReason::kWriteFailed: return "WRITE_FAILED";
    case ThemedReason::kDuplicatePath: return "DUPLICATE_PATH";
    case ThemedReason::kNoPlace: return "NO_PLACE";
    case ThemedReason::kBackupExists: return "BACKUP_EXISTS";
    case ThemedReason::kTargetUnsafe: return "TARGET_UNSAFE";
    case ThemedReason::kNotOnThisSystem: return "NOT_ON_THIS_SYSTEM";
    case ThemedReason::kNoExchange: return "NO_EXCHANGE";
  }
  return "";
}

const char* ThemedReasonMessage(ThemedReason reason) {
  switch (reason) {
    case ThemedReason::kNone: return "";
    case ThemedReason::kTargetChanged: return "the file was changed by something else, so Crescent left it alone";
    case ThemedReason::kTargetLink: return "the file is a link, has another name, or is not a plain file, so Crescent does not write it";
    case ThemedReason::kNoParent: return "the folder the file goes in is not there; Crescent does not make folders outside the config folder";
    case ThemedReason::kRefusedPath: return "Crescent does not write there";
    case ThemedReason::kNoTemplate: return "no template makes that file";
    case ThemedReason::kTemplateError: return "the template does not render, so the file stays as it was";
    case ThemedReason::kWriteFailed: return "the file could not be written; it is as it was";
    case ThemedReason::kDuplicatePath: return "another target already writes that file";
    case ThemedReason::kNoPlace: return "the place it names is not on this computer";
    case ThemedReason::kBackupExists: return "the old file cannot be kept: a .crescent-bak copy is already there";
    case ThemedReason::kTargetUnsafe: return "the file belongs to another user, has a setuid, setgid or sticky bit, or is of a kind Crescent cannot tell, so Crescent does not write it";
    case ThemedReason::kNotOnThisSystem: return "Crescent does not write files outside its own folder on Windows yet";
    case ThemedReason::kNoExchange: return "this file system cannot swap two files at once, and Crescent does not replace a file of yours in any other way";
  }
  return "";
}

const char* ThemedStateName(ThemedState state) {
  switch (state) {
    case ThemedState::kUnchanged: return "unchanged";
    case ThemedState::kWritten: return "written";
    case ThemedState::kWouldWrite: return "would-write";
    case ThemedState::kLeft: return "left";
    case ThemedState::kRefused: return "refused";
    case ThemedState::kFailed: return "failed";
  }
  return "unchanged";
}

namespace {

// Two spaces for each level, below `base` spaces.
std::string Pad(int base, int level) { return std::string(static_cast<size_t>(base + 2 * level), ' '); }

}  // namespace

std::string BuildThemedJson(const ThemedStatus& status, int base_indent) {
  const std::string p0 = Pad(base_indent, 0), p1 = Pad(base_indent, 1), p2 = Pad(base_indent, 2), p3 = Pad(base_indent, 3), p4 = Pad(base_indent, 4);
  std::string out = "{\n";
  out += p1 + "\"follow\": " + JsonString(status.follow) + ",\n";
  out += p1 + "\"checked\": " + (status.checked ? "true" : "false") + ",\n";
  out += p1 + "\"filesWritten\": " + std::to_string(status.files_written) + ",\n";
  out += p1 + "\"templates\": [";
  for (size_t i = 0; i < status.templates.size(); ++i) {
    const ThemedTemplateStatus& item = status.templates[i];
    out += i ? ",\n" : "\n";
    out += p2 + "{\n";
    out += p3 + "\"name\": " + JsonString(item.name) + ",\n";
    out += p3 + "\"output\": " + JsonString(item.output) + ",\n";
    out += p3 + "\"source\": " + JsonString(item.source) + ",\n";
    out += p3 + "\"ok\": " + (item.ok ? "true" : "false");
    if (!item.ok) {
      out += ",\n" + p3 + "\"error\": {\n";
      out += p4 + "\"line\": " + std::to_string(item.line) + ",\n";
      out += p4 + "\"column\": " + std::to_string(item.column) + ",\n";
      out += p4 + "\"message\": " + JsonString(item.error) + "\n";
      out += p3 + "}";
    } else {
      out += ",\n" + p3 + "\"path\": " + JsonString(item.path);
      out += ",\n" + p3 + "\"state\": " + JsonString(ThemedStateName(item.state));
      out += ",\n" + p3 + "\"written\": " + (item.state == ThemedState::kWritten ? "true" : "false");
    }
    if (item.reason != ThemedReason::kNone) out += ",\n" + p3 + "\"reason\": " + JsonString(ThemedReasonCode(item.reason));
    out += "\n" + p2 + "}";
  }
  out += status.templates.empty() ? "],\n" : "\n" + p1 + "],\n";
  out += p1 + "\"targets\": [";
  for (size_t i = 0; i < status.targets.size(); ++i) {
    const ThemedTargetStatus& item = status.targets[i];
    out += i ? ",\n" : "\n";
    out += p2 + "{\n";
    out += p3 + "\"name\": " + JsonString(item.name) + ",\n";
    out += p3 + "\"template\": " + JsonString(item.template_name) + ",\n";
    out += p3 + "\"path\": " + JsonString(item.path) + ",\n";
    out += p3 + "\"state\": " + JsonString(ThemedStateName(item.state)) + ",\n";
    out += p3 + "\"written\": " + (item.state == ThemedState::kWritten ? "true" : "false");
    if (item.reason != ThemedReason::kNone) out += ",\n" + p3 + "\"reason\": " + JsonString(ThemedReasonCode(item.reason));
    if (!item.message.empty()) out += ",\n" + p3 + "\"message\": " + JsonString(item.message);
    if (!item.seen.empty()) out += ",\n" + p3 + "\"seen\": " + JsonString(item.seen) + ",\n" + p3 + "\"asking\": " + (item.asking ? "true" : "false");
    out += "\n" + p2 + "}";
  }
  out += status.targets.empty() ? "],\n" : "\n" + p1 + "],\n";
  if (!status.targets_error.empty()) out += p1 + "\"targetsError\": " + JsonString(status.targets_error) + ",\n";
  if (status.record_failed) out += p1 + "\"recordFailed\": true,\n";
  if (status.hook_paused) out += p1 + "\"hookPaused\": true,\n";
  out += p1 + "\"warnings\": [";
  for (size_t i = 0; i < status.warnings.size(); ++i) out += (i ? ", " : "") + JsonString(status.warnings[i]);
  out += "]";
  if (status.more_warnings > 0) out += ",\n" + p1 + "\"moreWarnings\": " + std::to_string(status.more_warnings);
  out += "\n" + p0 + "}";
  return out;
}

bool ThemedHasProblem(const ThemedStatus& status) {
  if (!status.targets_error.empty() || status.record_failed || status.hook_paused) return true;
  for (const ThemedTemplateStatus& item : status.templates) {
    if (!item.ok || item.state == ThemedState::kFailed || item.state == ThemedState::kRefused) return true;
  }
  for (const ThemedTargetStatus& item : status.targets) {
    if (item.state == ThemedState::kRefused || item.state == ThemedState::kFailed) return true;
  }
  return false;
}

std::string ThemedStatusLine(const ThemedStatus& status) {
  std::vector<std::string> problems;
  if (!status.targets_error.empty()) problems.push_back("local/themed.toml: " + status.targets_error);
  if (status.record_failed) problems.push_back("what was written could not be recorded");
  if (status.hook_paused) problems.push_back("the themed-written hook is paused: files it changed started pass after pass");
  for (const ThemedTemplateStatus& item : status.templates) {
    if (!item.ok) {
      problems.push_back(item.name + (item.line > 0 ? ", line " + std::to_string(item.line) : std::string()) + ": " + item.error);
    } else if (item.state == ThemedState::kFailed || item.state == ThemedState::kRefused) {
      problems.push_back(item.name + ": " + ThemedReasonMessage(item.reason));
    }
  }
  for (const ThemedTargetStatus& item : status.targets) {
    if (item.state == ThemedState::kRefused || item.state == ThemedState::kFailed || item.state == ThemedState::kLeft) {
      problems.push_back("target " + item.name + ": " + (item.message.empty() ? std::string(ThemedReasonMessage(item.reason)) : item.message));
    }
  }
  if (problems.empty()) return std::string();
  std::string line = "templates: " + problems.front();
  if (problems.size() > 1) line += " (and " + std::to_string(problems.size() - 1) + " more)";
  return line;
}

}  // namespace crescent::config
