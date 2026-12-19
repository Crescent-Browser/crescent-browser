// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/script_log.h"

#include <algorithm>

#include "native/core/config/migrations.h"  // Sha256Hex
#include "native/core/control/capabilities.h"
#include "native/core/control/verbs.h"

namespace crescent::control {

namespace {

// The words a caller chose, or nothing: letters, digits and the given punctuation only, and not long.
std::string Plain(const std::string& text, size_t limit, std::string_view punctuation) {
  if (text.size() > limit) return std::string();
  const bool plain = std::all_of(text.begin(), text.end(), [punctuation](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || punctuation.find(c) != std::string_view::npos;
  });
  return plain ? text : std::string();
}

// The verbs whose `url` is where the caller is going.
bool OpensAnAddress(std::string_view verb) { return verb == "open" || verb == "tabs.open" || verb == "tab.new" || verb == "pins.add"; }

const std::string* StringArg(const Request& request, const char* key) {
  if (!request.args.is_object()) return nullptr;
  const Json* value = request.args.Get(key);
  return value && value->is_string() ? &value->as_string() : nullptr;
}

}  // namespace

std::string LogLine(const LogContext& context, const Request& request) {
  const std::string verb = FindVerb(request.verb) ? request.verb : std::string("unknown");

  std::string address = context.page_address;
  if (OpensAnAddress(verb)) {
    if (const std::string* url = StringArg(request, "url")) address = *url;
  }

  std::string chat;
  if (context.chat) chat = Plain(context.chat->substr(0, context.chat->find(':')), 64, "-_");

  Json line = Json::MakeObject();
  line.Set("seq", context.seq);
  line.Set("at", Plain(context.at, 32, "-:.+"));
  line.Set("actor", Plain(context.actor, 64, ":-_"));
  line.Set("client", Plain(context.client, 64, " .-_/"));
  line.Set("pid", context.pid);
  const size_t slash = context.exe.find_last_of("/\\");
  line.Set("exe", Plain(slash == std::string::npos ? context.exe : context.exe.substr(slash + 1), 64, " .-_"));
  line.Set("chat", chat.empty() ? Json() : Json(chat));
  line.Set("cause", Plain(request.cause, 64, ".:-_"));
  line.Set("verb", verb);
  line.Set("profile", Plain(context.profile, 128, " .-_"));
  line.Set("tab", Plain(context.tab, 64, "-_"));
  line.Set("site", NormalizeSite(address).value_or(std::string()));
  if (verb == "fill" || verb == "type") {
    if (const std::string* text = StringArg(request, "text")) line.Set("length", text->size());
  } else if (verb == "eval") {
    if (const std::string* script = StringArg(request, "script")) {
      line.Set("length", script->size());
      line.Set("sha256", crescent::config::Sha256Hex(*script));
    }
  }
  line.Set("verdict", Plain(context.verdict, 16, ""));
  line.Set("code", Plain(context.code, 64, "_"));
  line.Set("ms", context.ms);

  std::string out;
  if (!WriteJson(line, &out)) out.clear();  // every string above is ASCII
  return out;
}

}  // namespace crescent::control
