// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/verbs.h"

#include <string>

namespace crescent::control {

namespace {

using enum ArgType;
using enum VerbKind;

constexpr VerbArg Need(std::string_view key, ArgType type) { return {key, type, true}; }
constexpr VerbArg May(std::string_view key, ArgType type) { return {key, type, false}; }
template <class... A>
constexpr VerbArgs Args(A... args) {
  static_assert(sizeof...(A) <= kMaxVerbArgs);
  return VerbArgs{{args...}, sizeof...(A)};
}

#define CRESCENT_VERB(name, words, kind, capability, command_id, ops, summary, arguments) \
  Verb{name, words, kind, capability, command_id, ops, summary, arguments},
constexpr auto kVerbs = std::to_array<Verb>({
#include "native/core/control/verbs_table.h"
});
#undef CRESCENT_VERB

const char* TypeWords(ArgType type) {
  switch (type) {
    case kString: return "a string";
    case kBool: return "true or false";
    case kInt: return "a whole number";
    case kStringList: return "a list of strings with at least one";
  }
  return "another type";
}

bool Matches(const Json& value, ArgType type) {
  switch (type) {
    case kString: return value.is_string();
    case kBool: return value.is_bool();
    case kInt: return value.is_int();
    case kStringList: {
      if (!value.is_array() || value.items().empty()) return false;
      for (const Json& item : value.items()) {
        if (!item.is_string()) return false;
      }
      return true;
    }
  }
  return false;
}

}  // namespace

std::span<const Verb> Verbs() { return kVerbs; }

const Verb* FindVerb(std::string_view name) {
  for (const Verb& verb : kVerbs) {
    if (verb.name == name) return &verb;
  }
  return nullptr;
}

std::vector<std::string_view> VerbOps(const Verb& verb) {
  std::vector<std::string_view> ops;
  std::string_view rest = verb.ops;
  while (!rest.empty()) {
    const size_t space = rest.find(' ');
    ops.push_back(rest.substr(0, space));
    rest.remove_prefix(space == std::string_view::npos ? rest.size() : space + 1);
  }
  return ops;
}

std::string_view CapabilityToCloseSessionTab(bool opened_by_session) {
  return opened_by_session ? std::string_view("open") : FindVerb("tab.close")->capability;
}

std::string_view CapabilityToPinTab(bool opened_by_session) {
  return opened_by_session ? std::string_view("pins.add") : FindVerb("pin")->capability;
}

std::optional<Error> CheckArgs(std::string_view name, const Json& args) {
  const Verb* verb = FindVerb(name);
  if (!verb) return MakeError(ErrorCode::kUnknownVerb, "Crescent has no verb \"" + std::string(name) + "\".");
  const std::string prefix = "\"" + std::string(verb->name) + "\" ";
  if (!args.is_null() && !args.is_object()) return MakeError(ErrorCode::kBadArgs, prefix + "takes its arguments as an object.");
  if (args.is_object()) {
    for (const Json::Member& member : args.members()) {
      const VerbArg* found = nullptr;
      for (const VerbArg& arg : verb->args()) {
        if (arg.key == member.first) found = &arg;
      }
      if (!found) return MakeError(ErrorCode::kBadArgs, prefix + "takes no argument \"" + member.first + "\".");
      if (!Matches(member.second, found->type)) {
        return MakeError(ErrorCode::kBadArgs, prefix + "needs \"" + member.first + "\" to be " + TypeWords(found->type) + ".");
      }
    }
  }
  for (const VerbArg& arg : verb->args()) {
    if (arg.required && !(args.is_object() && args.Has(std::string(arg.key)))) {
      return MakeError(ErrorCode::kBadArgs, prefix + "needs the argument \"" + std::string(arg.key) + "\".");
    }
  }
  return std::nullopt;
}

}  // namespace crescent::control
