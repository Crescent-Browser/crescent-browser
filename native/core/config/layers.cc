// Copyright 2026 Crescent Authors. MIT License.
// One config file as two layers: the shipped default and the user's file (see loader.h).
#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/loader.h"

namespace crescent::config {

const char* FileStateName(FileState state) {
  switch (state) {
    case FileState::kOk: return "ok";
    case FileState::kMissing: return "missing";
    case FileState::kError: return "error";
    case FileState::kSymlink: return "symlink";
    case FileState::kUnreadable: return "unreadable";
    case FileState::kTooLarge: return "too_large";
  }
  return "unreadable";
}

bool operator==(const FileStatus& a, const FileStatus& b) {
  return a.name == b.name && a.state == b.state && a.symlink == b.symlink && a.read_only == b.read_only && a.hard_linked == b.hard_linked && a.foreign_owner == b.foreign_owner && a.defaults_error == b.defaults_error &&
         a.warnings == b.warnings && a.more_warnings == b.more_warnings &&
         (a.state != FileState::kError || (a.error.line == b.error.line && a.error.column == b.error.column && a.error.message == b.error.message));
}

ParseResult ParseFile(std::string_view name, std::string_view text) {
  return FormatOfFile(name) == FileFormat::kJsonc ? ParseJsonc(text) : Parse(text);
}

Value MergeFile(std::string_view name, const Value& defaults, const Value& user) {
  return name == kCommandsFileName ? OverlayCommands(defaults, user) : Merge(defaults, user);
}

LayerOutput LoadLayer(const LayerInput& input) {
  LayerOutput out;
  out.status.name = input.name;
  out.status.symlink = input.user.symlink;

  // The shipped default. It is ours, so a failure here is a bad build, not a person's mistake: the file then has no defaults and says so.
  Value defaults;
  if (input.defaults_text.has_value()) {
    ParseResult parsed = ParseFile(input.name, *input.defaults_text);
    if (parsed.ok) {
      defaults = std::move(parsed.value);
    } else {
      out.status.defaults_error = "line " + std::to_string(parsed.error.line) + ": " + parsed.error.message;
    }
  } else if (input.defaults_unreadable) {
    out.status.defaults_error = "cannot be read";
  }

  // Failures keep the last good user layer: a half-saved edit never turns the person's settings off.
  auto keep_last_good = [&]() {
    if (input.last_good_user != nullptr) out.user_layer = *input.last_good_user;
  };
  switch (input.user.kind) {
    case UserRead::Kind::kMissing:
      out.status.state = FileState::kMissing;
      out.status.symlink = false;
      break;
    case UserRead::Kind::kUnreadable:
      out.status.state = FileState::kUnreadable;
      keep_last_good();
      break;
    case UserRead::Kind::kTooLarge:
      out.status.state = FileState::kTooLarge;
      keep_last_good();
      break;
    case UserRead::Kind::kContent: {
      if (input.user.text.size() > kMaxUserFileBytes) {
        out.status.state = FileState::kTooLarge;
        keep_last_good();
        break;
      }
      ParseResult parsed = ParseFile(input.name, input.user.text);
      if (parsed.ok) {
        out.status.state = input.user.symlink ? FileState::kSymlink : FileState::kOk;
        out.user_layer = std::move(parsed.value);
      } else {
        out.status.state = FileState::kError;
        out.status.error = parsed.error;
        keep_last_good();
      }
      break;
    }
  }
  if (input.name == kCommandsFileName) {
    // Both layers go through the id rules, also when the person's file is missing (the shipped file may only use "crescent." ids).
    CommandsOverlay overlay = OverlayCommandsChecked(defaults, out.user_layer.has_value() ? *out.user_layer : Value());
    out.merged = std::move(overlay.merged);
    out.command_origins = std::move(overlay.origins);
    return out;
  }
  out.merged = out.user_layer.has_value() ? MergeFile(input.name, defaults, *out.user_layer) : defaults;
  return out;
}

}  // namespace crescent::config
