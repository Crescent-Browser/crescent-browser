// Copyright 2026 Crescent Authors. MIT License.
// The name of a mode (modes_map.h) as keybindings.toml and a step of commands.jsonc write it. On its own so that they need none of what reads a mode's file.
//
// Pure, C++20, standard library only, no exceptions.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace crescent::config {

inline constexpr size_t kMaxModeIdBytes = 32;
// What a key, a step of a command and the command bar write to say that no mode is on. No mode can have this name.
inline constexpr char kModeOff[] = "off";
// "mode:focus" in keybindings.toml is a key for the mode focus.
inline constexpr std::string_view kModeKeyPrefix = "mode:";

// [a-z0-9][a-z0-9-]{0,31}, and not "off".
inline bool IsModeId(std::string_view id) {
  if (id.empty() || id.size() > kMaxModeIdBytes || id == kModeOff || id.front() == '-') return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

}  // namespace crescent::config
