// Copyright 2026 Crescent Authors. MIT License.
// The verb table (verbs_table.h) as data, and the check of a request's arguments against it.
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "native/core/control/protocol.h"

namespace crescent::control {

enum class ArgType { kString, kBool, kInt, kStringList };
struct VerbArg {
  std::string_view key;
  ArgType type = ArgType::kString;
  bool required = false;
};
inline constexpr size_t kMaxVerbArgs = 6;
struct VerbArgs {
  std::array<VerbArg, kMaxVerbArgs> items{};
  size_t count = 0;
};

enum class VerbKind { kRead, kWrite };

struct Verb {
  std::string_view name;
  std::string_view words;
  VerbKind kind = VerbKind::kRead;
  std::string_view capability;
  std::string_view command_id;  // "" when it matches no command
  std::string_view ops;         // space-separated, or ""
  std::string_view summary;
  VerbArgs arguments;
  std::span<const VerbArg> args() const { return std::span<const VerbArg>(arguments.items).first(arguments.count); }
};

// Every verb, in the table's order.
std::span<const Verb> Verbs();
// The verb with this dotted name, or null.
const Verb* FindVerb(std::string_view name);
// The ops of a verb, one by one.
std::vector<std::string_view> VerbOps(const Verb& verb);

// What `tab close` needs for one tab. The verb's row holds the strict value, "tabs.close". This is the only place that lowers it, to "open", and only for a tab
// the session itself opened; one the person had open, which a session gets by `tab adopt`, keeps the row's value. Session code passes true for nothing else.
std::string_view CapabilityToCloseSessionTab(bool opened_by_session);
// What `pin` needs for one tab: pins.add for a tab the session opened, the row's organize for one the person had open.
std::string_view CapabilityToPinTab(bool opened_by_session);

// nullopt when `args` (an object, or null for none) is good for the verb; else unknown_verb or bad_args with a sentence. An unknown key is bad_args, never ignored.
std::optional<Error> CheckArgs(std::string_view verb, const Json& args);

}  // namespace crescent::control
