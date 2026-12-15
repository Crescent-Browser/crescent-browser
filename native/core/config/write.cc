// Copyright 2026 Crescent Authors. MIT License.
// What a change to one key does to a user file's text, and why a change is refused (see loader.h). The browser half does the file system part around this.
#include "native/core/config/loader.h"

namespace crescent::config {

const char* WriteStatusMessage(WriteStatus status) {
  switch (status) {
    case WriteStatus::kOk: return "written";
    case WriteStatus::kUnchanged: return "nothing to change";
    case WriteStatus::kRefusedSymlink: return "the file is a symbolic link, so Crescent does not change it";
    case WriteStatus::kRefusedReadOnly: return "the file is read-only";
    case WriteStatus::kRefusedTooLarge: return "the file is larger than 1 MiB";
    case WriteStatus::kRefusedParseError: return "the file does not parse";
    case WriteStatus::kEditRefused: return "that key cannot be changed in place";
    case WriteStatus::kIoError: return "the file could not be written";
    case WriteStatus::kVerifyFailed: return "the file read back does not hold the change";
    case WriteStatus::kFileChanged: return "the file changed while saving, so nothing was written; try again";
  }
  return "the file could not be written";
}

std::string NewFileHeader(std::string_view name) {
  std::string header = "# ";
  header.append(name);
  header +=
      "\n"
      "# Crescent created this file because you changed a setting. It holds only what you changed; everything else comes from Crescent's shipped defaults.\n"
      "# You can edit it by hand. Crescent keeps your comments and layout, and updates keep your changes.\n"
      "\n";
  return header;
}

PreparedWrite PrepareWrite(std::string_view name, const std::optional<std::string>& existing, const Path& path, const std::optional<Value>& value) {
  PreparedWrite out;
  if (!IsWritableFormat(name)) {
    out.status = WriteStatus::kEditRefused;
    out.message = std::string(name) + ": Crescent reads this file but never changes it; edit it yourself";
    return out;
  }
  if (existing.has_value() && existing->size() > kMaxUserFileBytes) {
    out.status = WriteStatus::kRefusedTooLarge;
    out.message = std::string(name) + ": " + WriteStatusMessage(out.status);
    return out;
  }
  if (!existing.has_value() && !value.has_value()) {
    out.status = WriteStatus::kUnchanged;
    return out;
  }
  const std::string base = existing.has_value() ? *existing : NewFileHeader(name);
  EditResult edit = value.has_value() ? SetValue(base, path, *value) : RemoveValue(base, path);
  switch (edit.status) {
    case EditStatus::kOk:
      break;
    case EditStatus::kParseError:
      out.status = WriteStatus::kRefusedParseError;
      out.message = std::string(name) + ", line " + std::to_string(edit.parse_error.line) + ": " + edit.parse_error.message;
      return out;
    default:
      out.status = WriteStatus::kEditRefused;
      out.message = std::string(name) + ": " + edit.message;
      return out;
  }
  if (!edit.changed && existing.has_value()) {
    out.status = WriteStatus::kUnchanged;
    return out;
  }
  out.status = WriteStatus::kOk;
  out.text = std::move(edit.text);
  return out;
}

}  // namespace crescent::config
