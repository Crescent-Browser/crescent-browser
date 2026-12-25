// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/script_log.h"

#include <algorithm>
#include <exception>

#include "native/core/config/command_registry.h"
#include "native/core/config/migrations.h"  // Sha256Hex
#include "native/core/control/actions.h"  // IsIdShaped
#include "native/core/control/capabilities.h"
#include "native/core/control/grants.h"  // ShownProgram
#include "native/core/control/page_session.h"  // IsSessionName
#include "native/core/control/verbs.h"
#include "native/core/fs/fs.h"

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

std::string LoggedCause(const Request& request) { return Plain(request.cause, 64, ".:-_"); }

std::string LogLine(const LogContext& context, const Request& request) {
  const std::string verb = FindVerb(request.verb) ? request.verb : std::string("unknown");

  std::string address = context.page_address;
  if (OpensAnAddress(verb)) {
    if (const std::string* url = StringArg(request, "url")) address = *url;
  }

  // Nor for a call that asked for a throwaway session and got none, whatever refused it.
  const Json* const isolated = request.args.is_object() ? request.args.Get("isolated") : nullptr;
  if (context.throwaway || (isolated && !(isolated->is_bool() && !isolated->as_bool()))) address.clear();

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
  // What started the caller, when the system told: the whole path of its file, since two programs can have one name.
  if (const std::string from = ShownProgram(context.from); !from.empty()) {
    line.Set("from", from);
    line.Set("from_pid", context.from_pid);
  }
  line.Set("chat", chat.empty() ? Json() : Json(chat));
  line.Set("cause", LoggedCause(request));
  line.Set("verb", verb);
  line.Set("profile", Plain(context.profile, 128, " .-_"));
  line.Set("tab", Plain(context.tab, 64, "-_"));
  // Which script session's tab: "t1" is one tab in each. Only a name in the form of one, and never the secret, should a caller have put it there.
  if (IsSessionName(context.session) && context.session != request.session_key) line.Set("session", context.session);
  if (context.throwaway) line.Set("throwaway", true);
  // Which tabs or which Space: the browser's ids when it acted, else what the caller asked for, where it has the form of an id (never other text of the caller's).
  std::vector<std::string> ids;
  for (const std::string& id : context.ids) ids.push_back(Plain(id, 64, "-_"));
  if (const Json* asked = ids.empty() && request.args.is_object() ? request.args.Get("ids") : nullptr; asked && asked->is_array()) {
    for (const Json& id : asked->items()) {
      if (id.is_string() && IsIdShaped(id.as_string())) ids.push_back(id.as_string());
    }
  }
  // A move of one thing that was refused before anything was found still says which.
  const char* const one = verb == "pin" ? "tab" : verb == "pins.move" ? "id" : verb == "folders.move" ? "folder" : nullptr;
  if (const std::string* asked = ids.empty() && one ? StringArg(request, one) : nullptr; asked && IsIdShaped(*asked)) ids.push_back(*asked);
  if (!ids.empty()) {
    Json list = Json::MakeArray();
    for (size_t i = 0; i < std::min(ids.size(), kMaxLoggedIds); ++i) list.Push(ids[i]);
    line.Set("ids", std::move(list));
    if (ids.size() > kMaxLoggedIds) line.Set("moreIds", ids.size() - kMaxLoggedIds);
  }
  line.Set("site", NormalizeSite(address).value_or(std::string()));
  if (verb == "commands.run") {
    // Which command, when it is one: an id of Crescent's own, never other text of the caller's.
    if (const std::string* id = StringArg(request, "id"); id && crescent::config::FindCommand(*id)) line.Set("command", *id);
  } else if (verb == "fill" || verb == "type") {
    if (const std::string* text = StringArg(request, "text")) line.Set("length", text->size());
  } else if (verb.starts_with("find.")) {
    if (const std::string* value = StringArg(request, "value")) line.Set("length", value->size());
  } else if (verb == "eval") {
    if (const std::string* script = StringArg(request, "script")) {
      line.Set("length", script->size());
      line.Set("sha256", crescent::config::Sha256Hex(*script));
    }
  }
  line.Set("verdict", Plain(context.verdict, 16, "_"));
  line.Set("code", Plain(context.code, 64, "_"));
  line.Set("ms", context.ms);

  std::string out;
  if (!WriteJson(line, &out)) out.clear();  // every string above is ASCII, but `from`, which ShownProgram made UTF-8
  return out;
}

std::vector<LogGroup> GroupLog(std::span<const std::string> lines) {
  std::vector<LogGroup> groups;
  for (size_t index = lines.size(); index > 0; --index) {
    Json line;
    try {
      crescent::sync::ParseOptions options;
      options.strict_keys = false;
      line = crescent::sync::ParseJson(lines[index - 1], options);
    } catch (const std::exception&) {
      continue;
    }
    if (!line.is_object()) continue;
    const auto text = [&line](const char* key) {
      const Json* value = line.Get(key);
      // Shown to the person: a line another program wrote into the file cannot reorder or break the words.
      return value && value->is_string() ? crescent::fs::ShownName(value->as_string()) : std::string();
    };
    LogRow row;
    row.at = text("at");
    row.verb = text("verb");
    row.command = text("command");
    row.verdict = text("verdict");
    row.code = text("code");
    row.client = text("client");
    row.cause = text("cause");
    row.from = text("from");
    const auto number = [&line](const char* key) -> int64_t {
      const Json* value = line.Get(key);
      return value && value->is_int() ? value->as_int() : 0;
    };
    row.pid = number("pid");
    row.from_pid = number("from_pid");
    if (row.verb.empty()) continue;
    LogGroup* group = nullptr;
    for (LogGroup& held : groups) {
      if (held.cause == row.cause && (!row.cause.empty() || held.pid == row.pid)) {
        group = &held;
        break;
      }
    }
    if (!group) {
      groups.push_back({row.cause, row.pid, {}});
      group = &groups.back();
    }
    group->rows.push_back(std::move(row));
  }
  return groups;
}

std::string LogRowOutcome(const LogRow& row) {
  if (row.verdict == kNotLoadedVerdict) return "not run: Crescent had not yet read what you allowed";
  return row.code.empty() ? row.verdict : row.verdict + " (" + row.code + ")";
}

std::string LogGroupTitle(const LogGroup& group) {
  if (!group.cause.empty()) return "Run " + group.cause;
  return "Process " + std::to_string(group.pid);
}

std::string LogRowCaller(const LogRow& row) {
  std::string out = row.client.empty() ? std::string("a program with no name") : "\"" + row.client + "\" (its own name for itself)";
  out += ", process " + std::to_string(row.pid);
  if (!row.from.empty()) out += ", started from " + row.from + " (pid " + std::to_string(row.from_pid) + ")";
  return out;
}

}  // namespace crescent::control
