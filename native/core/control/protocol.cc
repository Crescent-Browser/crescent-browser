// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/protocol.h"

#include <algorithm>
#include <array>
#include <exception>

namespace crescent::control {

namespace {

struct CodeName {
  ErrorCode code;
  std::string_view name;
};

constexpr auto kCodeNames = std::to_array<CodeName>({
    {ErrorCode::kNotRunning, "not_running"},
    {ErrorCode::kConnectFailed, "connect_failed"},
    {ErrorCode::kBadToken, "bad_token"},
    {ErrorCode::kConnectionLost, "connection_lost"},
    {ErrorCode::kVersionMismatch, "version_mismatch"},
    {ErrorCode::kBadRequest, "bad_request"},
    {ErrorCode::kUnknownVerb, "unknown_verb"},
    {ErrorCode::kBadArgs, "bad_args"},
    {ErrorCode::kTooLarge, "too_large"},
    {ErrorCode::kGrantRequired, "grant_required"},
    {ErrorCode::kNeverAllowed, "never_allowed"},
    {ErrorCode::kProfileNotOpen, "profile_not_open"},
    {ErrorCode::kNoWindow, "no_window"},
    {ErrorCode::kPrivateWindow, "private_window"},
    {ErrorCode::kNotFound, "not_found"},
    {ErrorCode::kAmbiguous, "ambiguous"},
    {ErrorCode::kNotArchivable, "not_archivable"},
    {ErrorCode::kLastSpace, "last_space"},
    {ErrorCode::kInvalidName, "invalid_name"},
    {ErrorCode::kLimitReached, "limit_reached"},
    {ErrorCode::kUnknownCommand, "unknown_command"},
    {ErrorCode::kCommandNotRunnable, "command_not_runnable"},
    {ErrorCode::kCommandDisabled, "command_disabled"},
    {ErrorCode::kNotForScripts, "not_for_scripts"},
    {ErrorCode::kBusy, "busy"},
    {ErrorCode::kUnknownRef, "unknown_ref"},
    {ErrorCode::kTabGone, "tab_gone"},
    {ErrorCode::kTabLocked, "tab_locked"},
    {ErrorCode::kTabInSplit, "tab_in_split"},
    {ErrorCode::kTabPinned, "tab_pinned"},
    {ErrorCode::kTabWouldAsk, "tab_would_ask"},
    {ErrorCode::kSiteNotAllowed, "site_not_allowed"},
    {ErrorCode::kNotEditable, "not_editable"},
    {ErrorCode::kReadOnly, "read_only"},
    {ErrorCode::kDisabled, "disabled"},
    {ErrorCode::kNotCheckable, "not_checkable"},
    {ErrorCode::kOptionNotFound, "option_not_found"},
    {ErrorCode::kNotMultiple, "not_multiple"},
    {ErrorCode::kElementCovered, "element_covered"},
    {ErrorCode::kElementHidden, "element_hidden"},
    {ErrorCode::kMalformedValue, "malformed_value"},
    {ErrorCode::kTimeout, "timeout"},
    {ErrorCode::kNavigationFailed, "navigation_failed"},
    {ErrorCode::kSecretField, "secret_field"},
    {ErrorCode::kEvalNotAllowed, "eval_not_allowed"},
    {ErrorCode::kEvalFailed, "eval_failed"},
    {ErrorCode::kUnsupported, "unsupported"},
    {ErrorCode::kBadSelector, "bad_selector"},
    {ErrorCode::kInternal, "internal"},
});

constexpr auto kAllCodes = [] {
  std::array<ErrorCode, kCodeNames.size()> codes{};
  for (size_t i = 0; i < kCodeNames.size(); ++i) codes[i] = kCodeNames[i].code;
  return codes;
}();

template <class T>
Parsed<T> Refuse(ErrorCode code, std::string why) {
  Parsed<T> parsed;
  parsed.code = code;
  parsed.why = std::move(why);
  return parsed;
}

template <class T>
Parsed<T> Accept(T value) {
  Parsed<T> parsed;
  parsed.value = std::move(value);
  return parsed;
}

// The checks every line gets, and its object: the size, no newline inside, UTF-8, JSON, an object, and a `v` the reader speaks.
Parsed<Json> ReadLine(std::string_view line, size_t limit, VersionRange versions) {
  if (line.size() > limit) return Refuse<Json>(ErrorCode::kTooLarge, "the line is over " + std::to_string(limit) + " bytes");
  if (line.find('\n') != std::string_view::npos || line.find('\r') != std::string_view::npos) {
    return Refuse<Json>(ErrorCode::kBadRequest, "the line has a newline inside it");
  }
  const std::string text(line);
  if (!crescent::sync::ValidUtf8(text)) return Refuse<Json>(ErrorCode::kBadRequest, "the line is not valid UTF-8");
  Json value;
  try {
    crescent::sync::ParseOptions options;
    options.strict_keys = false;  // an argument key that does not exist is bad_args (verbs.h), not bad JSON
    value = crescent::sync::ParseJson(text, options);
  } catch (const std::exception& error) {
    return Refuse<Json>(ErrorCode::kBadRequest, std::string("the line is not JSON: ") + error.what());
  }
  if (!value.is_object()) return Refuse<Json>(ErrorCode::kBadRequest, "the line is not a JSON object");
  const Json* v = value.Get("v");
  if (!v) return Refuse<Json>(ErrorCode::kBadRequest, "\"v\" is missing");
  if (!v->is_int()) return Refuse<Json>(ErrorCode::kBadRequest, "\"v\" is not an integer");
  if (v->as_int() < versions.min || v->as_int() > versions.max) {
    return Refuse<Json>(ErrorCode::kVersionMismatch, "protocol version " + std::to_string(v->as_int()) + " is not one of " + std::to_string(versions.min) +
                                                         " to " + std::to_string(versions.max));
  }
  return Accept(std::move(value));
}

// Members of an object, read with their types: a member that is there with another type spoils the whole object, never just itself.
class Fields {
 public:
  explicit Fields(const Json& object) : object_(object) {}

  void String(const char* key, std::string* out, bool required) {
    const Json* found = Find(key, required);
    if (!found) return;
    if (!found->is_string()) return Fail(key, "a string");
    *out = found->as_string();
  }
  void OptionalString(const char* key, std::optional<std::string>* out) {
    const Json* found = object_.Get(key);
    if (!found || found->is_null()) return;
    if (!found->is_string()) return Fail(key, "a string");
    *out = found->as_string();
  }
  void Bool(const char* key, bool* out, bool required) {
    const Json* found = Find(key, required);
    if (!found) return;
    if (!found->is_bool()) return Fail(key, "true or false");
    *out = found->as_bool();
  }
  void Int(const char* key, int* out, bool required) {
    const Json* found = Find(key, required);
    if (!found) return;
    if (!found->is_int() || found->as_int() < 0 || found->as_int() > 1000000) return Fail(key, "a small whole number");
    *out = static_cast<int>(found->as_int());
  }
  const Json* Object(const char* key, bool required) {
    const Json* found = Find(key, required);
    if (!found) return nullptr;
    if (!found->is_object()) {
      Fail(key, "an object");
      return nullptr;
    }
    return found;
  }
  const Json* Array(const char* key, bool required) {
    const Json* found = Find(key, required);
    if (!found) return nullptr;
    if (!found->is_array()) {
      Fail(key, "a list");
      return nullptr;
    }
    return found;
  }
  bool ok() const { return why_.empty(); }
  const std::string& why() const { return why_; }

 private:
  const Json* Find(const char* key, bool required) {
    const Json* found = object_.Get(key);
    if (!found && required && why_.empty()) why_ = std::string("\"") + key + "\" is missing";
    return found;
  }
  void Fail(const char* key, const char* wanted) {
    if (why_.empty()) why_ = std::string("\"") + key + "\" is not " + wanted;
  }
  const Json& object_;
  std::string why_;
};

bool ReadError(const Json& object, Error* error, std::string* why) {
  Fields fields(object);
  fields.String("code", &error->code, /*required=*/true);
  fields.String("message", &error->message, /*required=*/true);
  fields.String("grant", &error->grant, false);
  fields.String("prompt", &error->prompt, false);
  fields.String("site", &error->site, false);
  fields.String("sessionKey", &error->session_key, false);
  if (const Json* candidates = fields.Array("candidates", false)) error->candidates = *candidates;
  if (!fields.ok()) *why = fields.why();
  return fields.ok();
}

bool Finish(const Json& message, size_t limit, std::string* line, ErrorCode* why) {
  line->clear();
  if (!WriteJson(message, line)) {
    if (why) *why = ErrorCode::kBadRequest;
    line->clear();
    return false;
  }
  if (line->size() > limit) {
    if (why) *why = ErrorCode::kTooLarge;
    line->clear();
    return false;
  }
  return true;
}

bool WriteScalar(const Json& value, std::string* out) {
  // The canonical writer's own escaping; it throws for a string that is not UTF-8.
  try {
    *out += crescent::sync::CanonicalJson(value);
  } catch (const std::exception&) {
    return false;
  }
  return true;
}

bool WriteValue(const Json& value, int depth, std::string* out) {
  if (depth > 96) return false;  // deeper than anything the parser lets in
  if (value.is_array()) {
    out->push_back('[');
    bool first = true;
    for (const Json& item : value.items()) {
      if (!first) out->push_back(',');
      first = false;
      if (!WriteValue(item, depth + 1, out)) return false;
    }
    out->push_back(']');
    return true;
  }
  if (value.is_object()) {
    out->push_back('{');
    bool first = true;
    for (const Json::Member& member : value.members()) {
      if (!first) out->push_back(',');
      first = false;
      if (!WriteScalar(Json(member.first), out)) return false;
      out->push_back(':');
      if (!WriteValue(member.second, depth + 1, out)) return false;
    }
    out->push_back('}');
    return true;
  }
  return WriteScalar(value, out);
}

}  // namespace

std::optional<int> NegotiateVersion(VersionRange client, VersionRange server) {
  const int highest = std::min(client.max, server.max);
  if (highest < std::max(client.min, server.min)) return std::nullopt;
  return highest;
}

std::string_view ErrorCodeName(ErrorCode code) {
  for (const CodeName& entry : kCodeNames) {
    if (entry.code == code) return entry.name;
  }
  return "internal";
}

std::optional<ErrorCode> ParseErrorCode(std::string_view name) {
  for (const CodeName& entry : kCodeNames) {
    if (entry.name == name) return entry.code;
  }
  return std::nullopt;
}

std::span<const ErrorCode> AllErrorCodes() { return kAllCodes; }

int ExitCodeFor(ErrorCode code) {
  switch (code) {
    case ErrorCode::kNotRunning:
    case ErrorCode::kConnectFailed:
    case ErrorCode::kBadToken:
      return kExitNoBrowser;
    case ErrorCode::kVersionMismatch:
      return kExitVersion;
    case ErrorCode::kUnknownVerb:
    case ErrorCode::kBadArgs:
    case ErrorCode::kBadSelector:
      return kExitWrongUsage;
    case ErrorCode::kGrantRequired:
    case ErrorCode::kNeverAllowed:
    case ErrorCode::kSiteNotAllowed:
    case ErrorCode::kCommandNotRunnable:
    case ErrorCode::kNotForScripts:
    case ErrorCode::kEvalNotAllowed:
      return kExitRefused;
    default:
      return kExitFailed;
  }
}

int ExitCodeForName(std::string_view code) {
  const std::optional<ErrorCode> known = ParseErrorCode(code);
  return known ? ExitCodeFor(*known) : kExitFailed;
}

Error MakeError(ErrorCode code, std::string message) {
  Error error;
  error.code = ErrorCodeName(code);
  error.message = std::move(message);
  return error;
}

Parsed<Hello> ParseHello(std::string_view line, VersionRange versions) {
  const Parsed<Json> message = ReadLine(line, kMaxRequestLine, versions);
  if (!message) return Refuse<Hello>(message.code, message.why);
  Hello hello;
  Fields top(*message.value);
  top.Int("v", &hello.v, true);
  if (const Json* body = top.Object("hello", true)) {
    Fields fields(*body);
    fields.String("token", &hello.token, true);
    fields.OptionalString("chat", &hello.chat);
    if (const Json* client = fields.Object("client", false)) {
      Fields names(*client);
      names.String("name", &hello.client_name, false);
      names.String("version", &hello.client_version, false);
      if (!names.ok()) return Refuse<Hello>(ErrorCode::kBadRequest, names.why());
    }
    if (!fields.ok()) return Refuse<Hello>(ErrorCode::kBadRequest, fields.why());
  }
  if (!top.ok()) return Refuse<Hello>(ErrorCode::kBadRequest, top.why());
  return Accept(std::move(hello));
}

Parsed<Request> ParseRequest(std::string_view line, VersionRange versions) {
  Parsed<Json> message = ReadLine(line, kMaxRequestLine, versions);
  if (!message) return Refuse<Request>(message.code, message.why);
  Request request;
  Fields fields(*message.value);
  fields.Int("v", &request.v, true);
  fields.String("id", &request.id, true);
  fields.String("verb", &request.verb, true);
  if (const Json* args = fields.Object("args", false)) request.args = *args;
  if (const Json* target = fields.Object("target", false)) {
    Fields inner(*target);
    inner.OptionalString("profile", &request.profile);
    if (!inner.ok()) return Refuse<Request>(ErrorCode::kBadRequest, inner.why());
  }
  fields.String("session", &request.session, false);
  fields.String("sessionKey", &request.session_key, false);
  fields.String("cause", &request.cause, false);
  fields.Bool("wait", &request.wait, false);
  if (!fields.ok()) return Refuse<Request>(ErrorCode::kBadRequest, fields.why());
  if (request.id.empty() || request.id.size() > 64) return Refuse<Request>(ErrorCode::kBadRequest, "\"id\" is empty or over 64 bytes");
  return Accept(std::move(request));
}

Parsed<ServerLine> ParseServerLine(std::string_view line, VersionRange versions) {
  Parsed<Json> message = ReadLine(line, kMaxReplyLine, versions);
  if (!message) return Refuse<ServerLine>(message.code, message.why);
  Json& object = *message.value;
  ServerLine out;
  Fields fields(object);
  if (!object.Has("ok") && object.Has("event")) {
    out.is_event = true;
    fields.Int("v", &out.event.v, true);
    fields.String("id", &out.event.id, false);
    fields.String("event", &out.event.event, true);
    if (Json* data = object.Get("data")) out.event.data = std::move(*data);
  } else {
    fields.Int("v", &out.reply.v, true);
    fields.String("id", &out.reply.id, false);
    fields.Bool("ok", &out.reply.ok, true);
    if (fields.ok() && out.reply.ok) {
      if (Json* data = object.Get("data")) out.reply.data = std::move(*data);
    } else if (fields.ok()) {
      if (const Json* error = fields.Object("error", true)) {
        std::string why;
        if (!ReadError(*error, &out.reply.error, &why)) return Refuse<ServerLine>(ErrorCode::kBadRequest, why);
      }
    }
  }
  if (!fields.ok()) return Refuse<ServerLine>(ErrorCode::kBadRequest, fields.why());
  return Accept(std::move(out));
}

Parsed<HelloData> ParseHelloData(const Json& data) {
  if (!data.is_object()) return Refuse<HelloData>(ErrorCode::kBadRequest, "the reply to the hello has no data");
  HelloData out;
  Fields fields(data);
  // The browser always sends it. A client does not use it, so a reply without it is read; one that has it must have it in this shape.
  if (data.Has("connection")) {
    fields.String("connection", &out.connection, true);
    if (fields.ok() && (out.connection.empty() || out.connection.size() > 128)) return Refuse<HelloData>(ErrorCode::kBadRequest, "\"connection\" is empty or over 128 bytes");
  }
  fields.String("browser", &out.browser, true);
  if (const Json* protocol = fields.Object("protocol", true)) {
    Fields range(*protocol);
    range.Int("min", &out.protocol.min, true);
    range.Int("max", &out.protocol.max, true);
    if (!range.ok()) return Refuse<HelloData>(ErrorCode::kBadRequest, range.why());
  }
  if (const Json* profiles = fields.Array("profiles", true)) {
    for (const Json& item : profiles->items()) {
      if (!item.is_object()) return Refuse<HelloData>(ErrorCode::kBadRequest, "a Profile is not an object");
      Profile profile;
      Fields one(item);
      one.String("dir", &profile.dir, true);
      one.String("name", &profile.name, true);
      one.Bool("active", &profile.active, false);
      if (!one.ok()) return Refuse<HelloData>(ErrorCode::kBadRequest, one.why());
      out.profiles.push_back(std::move(profile));
    }
  }
  if (!fields.ok()) return Refuse<HelloData>(ErrorCode::kBadRequest, fields.why());
  return Accept(std::move(out));
}

bool Serialize(const Hello& hello, std::string* line, ErrorCode* why) {
  Json client = Json::MakeObject();
  client.Set("name", hello.client_name);
  client.Set("version", hello.client_version);
  Json body = Json::MakeObject();
  body.Set("token", hello.token);
  body.Set("client", std::move(client));
  body.Set("chat", hello.chat ? Json(*hello.chat) : Json());
  Json message = Json::MakeObject();
  message.Set("v", hello.v);
  message.Set("hello", std::move(body));
  return Finish(message, kMaxRequestLine, line, why);
}

bool Serialize(const Request& request, std::string* line, ErrorCode* why) {
  Json message = Json::MakeObject();
  message.Set("v", request.v);
  message.Set("id", request.id);
  message.Set("verb", request.verb);
  message.Set("args", request.args);
  if (request.profile) {
    Json target = Json::MakeObject();
    target.Set("profile", *request.profile);
    message.Set("target", std::move(target));
  }
  message.Set("session", request.session);
  if (!request.session_key.empty()) message.Set("sessionKey", request.session_key);
  message.Set("cause", request.cause);
  message.Set("wait", request.wait);
  return Finish(message, kMaxRequestLine, line, why);
}

bool Serialize(const Reply& reply, std::string* line, ErrorCode* why) {
  Json message = Json::MakeObject();
  message.Set("v", reply.v);
  if (!reply.id.empty()) message.Set("id", reply.id);
  message.Set("ok", reply.ok);
  if (reply.ok) {
    message.Set("data", reply.data);
  } else {
    message.Set("error", ErrorJson(reply.error));
  }
  return Finish(message, kMaxReplyLine, line, why);
}

bool Serialize(const Event& event, std::string* line, ErrorCode* why) {
  Json message = Json::MakeObject();
  message.Set("v", event.v);
  message.Set("id", event.id);
  message.Set("event", event.event);
  message.Set("data", event.data);
  return Finish(message, kMaxReplyLine, line, why);
}

Json HelloDataJson(const HelloData& data) {
  Json protocol = Json::MakeObject();
  protocol.Set("min", data.protocol.min);
  protocol.Set("max", data.protocol.max);
  Json profiles = Json::MakeArray();
  for (const Profile& profile : data.profiles) {
    Json item = Json::MakeObject();
    item.Set("dir", profile.dir);
    item.Set("name", profile.name);
    item.Set("active", profile.active);
    profiles.Push(std::move(item));
  }
  Json out = Json::MakeObject();
  out.Set("connection", data.connection);
  out.Set("browser", data.browser);
  out.Set("protocol", std::move(protocol));
  out.Set("profiles", std::move(profiles));
  return out;
}

Json ErrorJson(const Error& error) {
  Json out = Json::MakeObject();
  out.Set("code", error.code);
  out.Set("message", error.message);
  if (!error.grant.empty()) out.Set("grant", error.grant);
  if (!error.prompt.empty()) out.Set("prompt", error.prompt);
  if (!error.site.empty()) out.Set("site", error.site);
  if (!error.session_key.empty()) out.Set("sessionKey", error.session_key);
  if (error.candidates.is_array()) out.Set("candidates", error.candidates);
  return out;
}

bool WriteJson(const Json& value, std::string* out) { return WriteValue(value, 0, out); }

bool TokenMatches(std::string_view expected, std::string_view given) {
  // Every byte of the expected token is compared, whatever was given, and nothing returns early.
  volatile unsigned char difference = expected.empty() || expected.size() != given.size() ? 1 : 0;
  for (size_t i = 0; i < expected.size(); ++i) {
    const char other = given.empty() ? '\0' : given[i % given.size()];
    difference = static_cast<unsigned char>(difference | static_cast<unsigned char>(expected[i] ^ other));
  }
  return difference == 0;
}

}  // namespace crescent::control
