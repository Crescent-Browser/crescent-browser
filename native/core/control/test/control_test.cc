// Copyright 2026 Crescent Authors. MIT License.
// Tests for native/core/control: the wire format, the verb table and its lock, capabilities and grants, command classes, the script log's line, and finding the
// running browser. Everything on disk happens under one temporary folder of its own; no run folder, data folder or home of the person's is looked at.
//
// The arguments are command_ids.lock and verbs.lock.
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "native/core/command/policy.h"
#include "native/core/config/command_registry.h"
#include "native/core/control/actions.h"
#include "native/core/control/capabilities.h"
#include "native/core/control/command_classes.h"
#include "native/core/control/grants.h"
#include "native/core/control/grants_file.h"
#include "native/core/control/grants_item.h"
#include "native/core/control/listing.h"
#include "native/core/control/protocol.h"
#include "native/core/control/run_dir.h"
#include "native/core/control/script_log.h"
#include "native/core/control/server.h"
#include "native/core/control/server_files.h"
#include "native/core/control/verbs.h"
#include "native/core/fs/fs.h"
#ifdef CRESCENT_CONTROL_TEST_CRYPTO
#include "native/core/sync/providers/openssl_crypto.h"
#endif

using namespace crescent::control;
namespace command = crescent::command;

namespace {

namespace fs = std::filesystem;

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
void CheckHas(const std::string& got, const std::string& part, const std::string& what) { Check(Has(got, part), what + ": \"" + part + "\" is not in " + got); }

std::string ReadFile(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  Check(file.good(), "can be read: " + path);
  std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  std::erase(text, '\r');  // a checkout that rewrites line ends
  return text;
}

// The lines of a lock file: not empty, not a comment.
std::vector<std::string> LockLines(const std::string& path) {
  std::vector<std::string> lines;
  const std::string text = ReadFile(path);
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    const std::string line = text.substr(start, end - start);
    if (!line.empty() && line[0] != '#') lines.push_back(line);
    start = end + 1;
  }
  return lines;
}

Json Object(std::initializer_list<std::pair<const char*, Json>> members) {
  Json out = Json::MakeObject();
  for (const auto& member : members) out.Set(member.first, member.second);
  return out;
}
Json List(std::initializer_list<Json> items) {
  Json out = Json::MakeArray();
  for (const Json& item : items) out.Push(item);
  return out;
}

// ---- The wire format ----

void Shapes() {
  g_section = "shapes";
  std::string line, again;

  Hello hello;
  hello.token = "tok-EN_1";
  hello.client_name = "crescent";
  hello.client_version = "0.2.0";
  Check(Serialize(hello, &line), "a hello is written");
  CheckEq(line, R"({"v":1,"hello":{"token":"tok-EN_1","client":{"name":"crescent","version":"0.2.0"},"chat":null}})", "the hello's line");
  Parsed<Hello> read_hello = ParseHello(line);
  Check(read_hello && read_hello.value->token == "tok-EN_1" && read_hello.value->client_name == "crescent" && read_hello.value->client_version == "0.2.0" &&
            !read_hello.value->chat,
        "the hello reads back");
  Check(Serialize(*read_hello.value, &again) && again == line, "and writes the same line");
  hello.chat = "c-9f2e:secret";
  Check(Serialize(hello, &line) && ParseHello(line).value->chat == "c-9f2e:secret", "a chat is carried");

  Request request;
  request.id = "7";
  request.verb = "tabs.list";
  request.args = Object({{"space", "Work \"quoted\" \n two"}, {"today", true}});
  request.profile = "Default";
  request.session = "s2";
  request.cause = "r-7f3a";
  request.wait = false;
  Check(Serialize(request, &line), "a request is written");
  Check(!Has(line, "\n"), "a newline inside a string is escaped, not written");
  Parsed<Request> read = ParseRequest(line);
  Check(read && read.value->id == "7" && read.value->verb == "tabs.list" && read.value->args == request.args && read.value->profile == "Default" &&
            read.value->session == "s2" && read.value->cause == "r-7f3a" && !read.value->wait,
        "the request reads back");
  Check(Serialize(*read.value, &again) && again == line, "and writes the same line");

  // Section 2.4's own example, and the defaults of what it leaves out.
  Parsed<Request> example = ParseRequest(R"({"v":1,"id":"1","verb":"tabs.list","args":{"space":"Work"},"target":{"profile":"Default"},"session":"default","cause":"r-7f3a","wait":true})");
  Check(example && example.value->profile == "Default" && example.value->wait, "the design's request reads");
  Parsed<Request> bare = ParseRequest(R"({"v":1,"id":"1","verb":"status","later":{"field":1}})");
  Check(bare && bare.value->args.is_object() && bare.value->args.members().empty() && !bare.value->profile && bare.value->session == "default" && bare.value->wait,
        "what is left out has its default, and a field of a later version is ignored");

  Reply reply;
  reply.id = "1";
  reply.ok = true;
  reply.data = Object({{"tabs", List({Object({{"id", "a"}, {"any key at all!", 1}})})}});
  Check(Serialize(reply, &line), "a reply is written");
  Parsed<ServerLine> read_reply = ParseServerLine(line);
  Check(read_reply && !read_reply.value->is_event && read_reply.value->reply.ok && read_reply.value->reply.id == "1" && read_reply.value->reply.data == reply.data,
        "the reply reads back");
  Check(Serialize(read_reply.value->reply, &again) && again == line, "and writes the same line");

  Reply refused;
  refused.id = "1";
  refused.error = MakeError(ErrorCode::kGrantRequired, "Reading tab addresses needs your OK in Crescent.");
  refused.error.grant = "tabs.read";
  refused.error.prompt = "timed_out";
  refused.error.site = "https://github.com";
  refused.error.candidates = List({"one", "two"});
  Check(Serialize(refused, &line), "a refusal is written");
  read_reply = ParseServerLine(line);
  Check(read_reply && !read_reply.value->reply.ok, "a refusal reads back");
  if (read_reply) {
    const Error& error = read_reply.value->reply.error;
    Check(error.code == "grant_required" && error.message == refused.error.message && error.grant == "tabs.read" && error.prompt == "timed_out" &&
              error.site == "https://github.com" && error.candidates == refused.error.candidates,
          "every field of the error");
    Check(Serialize(read_reply.value->reply, &again) && again == line, "and writes the same line");
  }

  Event event;
  event.id = "1";
  event.event = "prompt_shown";
  event.data = Object({{"grant", "tabs.read"}});
  Check(Serialize(event, &line), "a progress line is written");
  CheckEq(line, R"({"v":1,"id":"1","event":"prompt_shown","data":{"grant":"tabs.read"}})", "the design's progress line");
  Parsed<ServerLine> read_event = ParseServerLine(line);
  Check(read_event && read_event.value->is_event && read_event.value->event.event == "prompt_shown" && read_event.value->event.data == event.data, "it reads back");

  HelloData data;
  data.connection = "k3J9-connection";
  data.browser = "0.2.0";
  data.protocol = {1, 3};
  data.profiles = {{"Default", "Personal", true}, {"Profile 1", "Work", false}};
  Parsed<HelloData> read_data = ParseHelloData(HelloDataJson(data));
  Check(read_data && read_data.value->connection == "k3J9-connection" && read_data.value->browser == "0.2.0" && read_data.value->protocol.min == 1 && read_data.value->protocol.max == 3 &&
            read_data.value->profiles.size() == 2 && read_data.value->profiles[0].active && read_data.value->profiles[1].dir == "Profile 1" &&
            !read_data.value->profiles[1].active,
        "the hello's data reads back");
}

void BadInputs() {
  g_section = "bad inputs";
  const auto refused = [](const std::string& line, ErrorCode code, const std::string& what) {
    const Parsed<Request> parsed = ParseRequest(line);
    Check(!parsed && parsed.code == code && !parsed.why.empty(), what + ": want " + std::string(ErrorCodeName(code)) +
                                                                     (parsed ? std::string(", it was read") : std::string(", got ") + std::string(ErrorCodeName(parsed.code))));
  };
  refused(R"({"id":"1","verb":"status"})", ErrorCode::kBadRequest, "a missing v");
  refused(R"({"v":"1","id":"1","verb":"status"})", ErrorCode::kBadRequest, "v as a string");
  refused(R"({"v":1,"verb":"status"})", ErrorCode::kBadRequest, "no id");
  refused(R"({"v":1,"id":1,"verb":"status"})", ErrorCode::kBadRequest, "id as a number");
  refused(R"({"v":1,"id":"","verb":"status"})", ErrorCode::kBadRequest, "an empty id");
  refused(R"({"v":1,"id":"1"})", ErrorCode::kBadRequest, "no verb");
  refused(R"({"v":1,"id":"1","verb":"status","args":[]})", ErrorCode::kBadRequest, "args as a list");
  refused(R"({"v":1,"id":"1","verb":"status","target":{"profile":3}})", ErrorCode::kBadRequest, "a Profile as a number");
  refused(R"({"v":1,"id":"1","verb":"status","wait":"no"})", ErrorCode::kBadRequest, "wait as a string");
  refused(R"({"v":1,"id":"1","verb":"status","session":7})", ErrorCode::kBadRequest, "a session as a number");
  refused(R"({"v":1,"id":"1","verb":"status"} trailing)", ErrorCode::kBadRequest, "text after the object");
  refused(R"({"v":1,"v":1,"id":"1","verb":"status"})", ErrorCode::kBadRequest, "a key twice");
  refused(R"([1])", ErrorCode::kBadRequest, "not an object");
  refused("", ErrorCode::kBadRequest, "an empty line");
  refused("{\"v\":1,\"id\":\"1\",\n\"verb\":\"status\"}", ErrorCode::kBadRequest, "an embedded newline");
  refused("{\"v\":1,\"id\":\"1\",\r\"verb\":\"status\"}", ErrorCode::kBadRequest, "an embedded carriage return");
  refused("{\"v\":1,\"id\":\"1\",\"verb\":\"st\xff\"}", ErrorCode::kBadRequest, "invalid UTF-8");
  Check(!ParseHello(R"({"v":1,"hello":{}})"), "a hello without a token");
  Check(!ParseHello(R"({"v":1,"hello":{"token":5}})"), "a token as a number");
  Check(!ParseHello(R"({"v":1})"), "no hello");
  Check(!ParseServerLine(R"({"v":1,"id":"1"})"), "a reply without ok");
  Check(!ParseServerLine(R"({"v":1,"id":"1","ok":"yes"})"), "ok as a string");
  Check(!ParseServerLine(R"({"v":1,"id":"1","ok":false})"), "a refusal without an error");
  Check(!ParseServerLine(R"({"v":1,"id":"1","ok":false,"error":{"code":"x"}})"), "an error without a message");
  Check(!ParseHelloData(Object({{"browser", "1"}})), "hello data without protocol and profiles");
  const auto hello_data = [](Json connection) {
    return Object({{"connection", std::move(connection)}, {"browser", "1"}, {"protocol", Object({{"min", 1}, {"max", 1}})}, {"profiles", List({})}});
  };
  Check(static_cast<bool>(ParseHelloData(hello_data("c"))) && static_cast<bool>(ParseHelloData(hello_data(std::string(128, 'c')))), "a connection id");
  const Parsed<HelloData> without = ParseHelloData(Object({{"browser", "1"}, {"protocol", Object({{"min", 1}, {"max", 1}})}, {"profiles", List({})}}));
  Check(without && without.value->connection.empty(), "a client reads a reply without a connection id");
  Check(!ParseHelloData(hello_data("")) && !ParseHelloData(hello_data(std::string(129, 'c'))) && !ParseHelloData(hello_data(7)) && !ParseHelloData(hello_data(Json())),
        "one that is there has its shape and its limits");

  // The limits, to the byte.
  const std::string head = R"({"v":1,"id":"1","verb":"fill","args":{"text":")";
  const std::string tail = R"("}})";
  const std::string full = head + std::string(kMaxRequestLine - head.size() - tail.size(), 'a') + tail;
  Check(full.size() == (size_t{1} << 20), "the line is 1 MiB");
  Check(static_cast<bool>(ParseRequest(full)), "a request of exactly 1 MiB is read");
  refused(head + std::string(kMaxRequestLine - head.size() - tail.size() + 1, 'a') + tail, ErrorCode::kTooLarge, "a request over 1 MiB");
  Request large;
  large.id = "1";
  large.verb = "fill";
  large.args = Object({{"text", std::string(kMaxRequestLine, 'a')}});
  std::string line = "x";
  ErrorCode why = ErrorCode::kInternal;
  Check(!Serialize(large, &line, &why) && why == ErrorCode::kTooLarge && line.empty(), "a request over 1 MiB is not written");
  large.args = Object({{"text", std::string("\xff")}});
  Check(!Serialize(large, &line, &why) && why == ErrorCode::kBadRequest, "text that is not UTF-8 is not written");

  const std::string reply_head = R"({"v":1,"id":"1","ok":true,"data":")";
  const std::string reply = reply_head + std::string(kMaxReplyLine - reply_head.size() - 2, 'a') + "\"}";
  Check(reply.size() == (size_t{32} << 20) && static_cast<bool>(ParseServerLine(reply)), "a reply of exactly 32 MiB is read");
  const Parsed<ServerLine> over = ParseServerLine(reply_head + std::string(kMaxReplyLine - reply_head.size() - 1, 'a') + "\"}");
  Check(!over && over.code == ErrorCode::kTooLarge, "a reply over 32 MiB is too_large");
  Reply big;
  big.ok = true;
  big.data = Json(std::string(kMaxReplyLine, 'a'));
  Check(!Serialize(big, &line, &why) && why == ErrorCode::kTooLarge, "a reply over 32 MiB is not written");
}

void Versions() {
  g_section = "versions";
  const auto both = [](VersionRange a, VersionRange b) { return NegotiateVersion(a, b).value_or(0); };
  Check(both({1, 1}, {1, 1}) == 1, "the same");
  Check(both({1, 2}, {1, 1}) == 1, "a browser with a lower protocol.max is accepted");
  Check(both({1, 1}, {1, 5}) == 1, "a browser with a higher protocol.max");
  Check(both({1, 3}, {2, 5}) == 3, "the highest both have");
  Check(!NegotiateVersion({1, 1}, {2, 3}), "a newer major only");
  Check(!NegotiateVersion({3, 4}, {1, 2}), "an older major only");

  const Parsed<Request> newer = ParseRequest(R"({"v":2,"id":"1","verb":"status"})");
  Check(!newer && newer.code == ErrorCode::kVersionMismatch, "a request of another major is version_mismatch");
  const Parsed<ServerLine> reply = ParseServerLine(R"({"v":2,"ok":true,"data":{}})");
  Check(!reply && reply.code == ErrorCode::kVersionMismatch, "a reply of another major is version_mismatch");
  const Parsed<Request> zero = ParseRequest(R"({"v":0,"id":"1","verb":"status"})");
  Check(!zero && zero.code == ErrorCode::kVersionMismatch, "version 0 too");
  Check(static_cast<bool>(ParseServerLine(R"({"v":2,"ok":true})", {1, 2})), "a reader of two versions reads the second");
  Check(ExitCodeFor(ErrorCode::kVersionMismatch) == 5 && ExitCodeForName("version_mismatch") == 5, "version_mismatch ends with 5");
}

void Errors() {
  g_section = "errors";
  // Section 2.5, every code with its exit code.
  const std::map<std::string, int> expected = {
      {"not_running", 3},       {"connect_failed", 3},  {"bad_token", 3},           {"version_mismatch", 5}, {"bad_request", 1},      {"unknown_verb", 2},
      {"connection_lost", 1},
      {"bad_args", 2},          {"too_large", 1},       {"grant_required", 4},      {"never_allowed", 4},    {"profile_not_open", 1}, {"no_window", 1},
      {"private_window", 1},    {"not_found", 1},       {"ambiguous", 1},           {"not_archivable", 1},   {"last_space", 1},       {"invalid_name", 1},
      {"limit_reached", 1},     {"unknown_command", 1}, {"command_not_runnable", 4}, {"command_disabled", 1}, {"unknown_ref", 1},     {"tab_gone", 1},
      {"tab_locked", 1},        {"site_not_allowed", 4}, {"not_editable", 1},       {"read_only", 1},        {"disabled", 1},         {"not_checkable", 1},
      {"option_not_found", 1},  {"not_multiple", 1},    {"malformed_value", 1},     {"timeout", 1},          {"navigation_failed", 1}, {"secret_field", 1},
      {"eval_not_allowed", 4},  {"unsupported", 1},     {"internal", 1},
  };
  Check(AllErrorCodes().size() == expected.size(), "the codes are section 2.5's: " + std::to_string(AllErrorCodes().size()));
  std::set<std::string> seen;
  for (const ErrorCode code : AllErrorCodes()) {
    const std::string name(ErrorCodeName(code));
    seen.insert(name);
    Check(ParseErrorCode(name) == code, name + " reads back");
    const auto found = expected.find(name);
    Check(found != expected.end() && ExitCodeFor(code) == found->second && ExitCodeForName(name) == found->second, name + " has its exit code");
  }
  Check(seen.size() == expected.size(), "no code twice");
  Check(!ParseErrorCode("some_later_code") && ExitCodeForName("some_later_code") == 1, "a code of a later browser is exit 1");
}

void Token() {
  g_section = "token";
  Check(TokenMatches("abcdef", "abcdef"), "the token");
  Check(!TokenMatches("abcdef", "abcdeg"), "one byte off");
  Check(!TokenMatches("abcdef", "abc"), "a prefix");
  Check(!TokenMatches("abc", "abcabc"), "twice over");
  Check(!TokenMatches("abcdef", ""), "nothing");
  Check(!TokenMatches("", ""), "an empty token matches nothing");
  Check(!TokenMatches("", "a"), "nor something");
}

// ---- Verbs ----

void VerbTable(const std::string& lock_path) {
  g_section = "verbs";
  std::map<std::string, std::string> table;
  for (const Verb& verb : Verbs()) {
    const std::string name(verb.name);
    Check(table.emplace(name, std::string(verb.words)).second, name + ": once in the table");
    Check(!name.empty() && name.find_first_not_of("abcdefghijklmnopqrstuvwxyz.") == std::string::npos, name + ": a dotted name");
    Check(!verb.words.empty() && !verb.summary.empty() && verb.summary.back() != '.', name + ": words and a summary without a full stop");
    const CapabilityInfo* capability = FindCapability(verb.capability);
    Check(capability != nullptr, name + ": a known capability, not " + std::string(verb.capability));
    Check(!IsNeverAllowed(verb.capability) && !IsNeverAllowed(verb.name), name + ": nothing on the never list");
    for (const std::string_view word : UnsupportedPageWords()) {
      Check(verb.words != word && !verb.words.starts_with(std::string(word) + " "), name + ": not one of agent-browser's unsupported words");
    }
    if (!verb.command_id.empty()) {
      Check(crescent::config::FindCommand(verb.command_id) != nullptr, name + ": the command " + std::string(verb.command_id) + " exists");
    }
    for (const std::string_view op : VerbOps(verb)) {
      Check(command::KnownVerb(std::string(op)), name + ": the command layer knows the op " + std::string(op));
    }
    Check(verb.kind == VerbKind::kWrite || verb.ops.empty(), name + ": a read verb changes nothing");
    std::set<std::string_view> keys;
    for (const VerbArg& arg : verb.args()) {
      Check(!arg.key.empty() && keys.insert(arg.key).second, name + ": each argument once");
    }
  }

  // verbs.lock and the table are the same list: a released name is never removed, renamed or typed otherwise, and a new verb is added to the lock.
  std::set<std::string> locked;
  for (const std::string& line : LockLines(lock_path)) {
    const size_t space = line.find(' ');
    const std::string name = line.substr(0, space);
    const std::string words = space == std::string::npos ? std::string() : line.substr(space + 1);
    Check(locked.insert(name).second, name + ": once in verbs.lock");
    const auto found = table.find(name);
    Check(found != table.end(), name + ": a released verb is gone from the table");
    if (found != table.end()) Check(found->second == words, name + ": released as \"" + words + "\", now \"" + found->second + "\"");
  }
  for (const auto& [name, words] : table) Check(locked.contains(name), name + ": append \"" + name + " " + words + "\" to verbs.lock");

  // What each verb needs, for the ones section 3.3 names a capability for.
  const std::map<std::string, std::string> capabilities = {
      {"status", "status"},          {"instances", "status"},     {"log", "status"},              {"commands.list", "status"},     {"config.reload", "config.reload"},
      {"commands.run", "commands.safe"}, {"tabs.list", "structure.read"}, {"tabs.open", "open"},   {"tabs.close", "tabs.close"},    {"tabs.archive", "tabs.close"},
      {"tabs.move", "organize"},     {"tabs.mute", "organize"},   {"spaces.list", "structure.read"}, {"spaces.new", "spaces.write"}, {"spaces.switch", "spaces.write"},
      {"pins.list", "structure.read"}, {"pins.add", "pins.add"},  {"pin", "organize"},            {"pins.move", "organize"},       {"folders.list", "structure.read"},
      {"folders.new", "pins.add"},   {"folders.move", "organize"}, {"snapshot", "page.read"},     {"get.value", "page.read"},      {"is.checked", "page.read"},
      {"wait", "page.read"},         {"screenshot", "page.read"}, {"click", "page.act"},          {"fill", "page.act"},            {"type", "page.act"},
      {"press", "page.act"},         {"open", "open"},            {"tab.new", "open"},            {"eval", "page.isolated"},
      {"close", "open"},             {"tab.close", "tabs.close"},
  };
  for (const auto& [name, capability] : capabilities) {
    const Verb* verb = FindVerb(name);
    Check(verb && verb->capability == capability, name + " needs " + capability);
  }
}

void Arguments() {
  g_section = "arguments";
  const auto code = [](std::string_view verb, const Json& args) {
    const std::optional<Error> error = CheckArgs(verb, args);
    Check(!error || !error->message.empty(), "a refusal says why");
    return error ? error->code : std::string();
  };
  CheckEq(code("status", Json()), "", "no arguments");
  CheckEq(code("status", Object({})), "", "an empty object");
  CheckEq(code("tabs.list", Object({{"space", "Work"}, {"today", true}, {"older-than", "7d"}})), "", "good arguments");
  CheckEq(code("tabs.list", Object({{"spaec", "Work"}})), "bad_args", "an unknown key is never ignored");
  CheckEq(code("status", Object({{"verbose", true}})), "bad_args", "not even by a verb without arguments");
  CheckEq(code("tabs.list", Object({{"today", "yes"}})), "bad_args", "a string where a bool goes");
  CheckEq(code("scroll", Object({{"direction", "down"}, {"px", "100"}})), "bad_args", "a string where a number goes");
  CheckEq(code("scroll", Object({{"direction", "down"}, {"px", 100}})), "", "a number");
  CheckEq(code("tabs.open", Object({})), "bad_args", "a required argument left out");
  CheckEq(code("tabs.open", Json()), "bad_args", "with no arguments at all");
  CheckEq(code("tabs.open", Object({{"url", 5}})), "bad_args", "an address as a number");
  CheckEq(code("tabs.close", Object({{"ids", List({"a", "b"})}})), "", "a list of ids");
  CheckEq(code("tabs.close", Object({{"ids", List({})}})), "bad_args", "an empty list");
  CheckEq(code("tabs.close", Object({{"ids", List({"a", 2})}})), "bad_args", "a number in the list");
  CheckEq(code("tabs.close", Object({{"ids", "a"}})), "bad_args", "one id that is not a list");
  CheckEq(code("folders.move", Object({{"folder", "a"}, {"parent", ""}})), "", "an empty string is a value");
  CheckEq(code("status", List({})), "bad_args", "arguments that are a list");
  CheckEq(code("tabs.lsit", Object({})), "unknown_verb", "an unknown verb");
}

// ---- Capabilities ----

void CapabilityRules() {
  g_section = "capabilities";
  using enum CapabilityDefault;
  // Section 2.6's table.
  const std::map<std::string, std::pair<CapabilityDefault, bool>> expected = {
      {"status", {kGranted, false}},       {"config.reload", {kGranted, false}}, {"structure.read", {kGranted, false}}, {"open", {kGranted, false}},
      {"spaces.write", {kGranted, false}}, {"pins.add", {kGranted, false}},      {"commands.safe", {kGranted, false}},  {"tabs.read", {kPrompt, false}},
      {"tabs.close", {kPrompt, false}},    {"organize", {kPrompt, false}},       {"commands.all", {kPrompt, false}},    {"page.read", {kPrompt, true}},
      {"page.act", {kPrompt, true}},       {"page.isolated", {kGranted, false}},
  };
  Check(Capabilities().size() == expected.size(), "the capabilities are the design's");
  for (const CapabilityInfo& capability : Capabilities()) {
    const auto found = expected.find(std::string(capability.name));
    Check(found != expected.end() && found->second.first == capability.fallback && found->second.second == capability.per_site,
          std::string(capability.name) + ": its default and whether it is per site");
  }

  for (const char* never : {"cookies", "passwords", "autofill", "sync_keys", "recovery_kit", "account", "sync", "profile.create", "profile.delete",
                            "extensions.install", "history", "grants", "approve_code", "chrome_pages", "raw_protocol"}) {
    Check(IsNeverAllowed(never), std::string(never) + " is never allowed");
    Check(!FindCapability(never) && !ParseCapability(never), std::string(never) + " cannot be granted");
  }
  for (const NeverItem& item : NeverList()) Check(!item.reason.empty(), "each never item says why");
  Check(!IsNeverAllowed("tabs.read"), "a capability is not on the never list");

  const auto site = [](std::string_view address) { return NormalizeSite(address).value_or("-"); };
  CheckEq(site("https://github.com"), "https://github.com", "an origin");
  CheckEq(site("HTTPS://GitHub.COM/a/b?c=d#e"), "https://github.com", "path, query and fragment go, letters are lowered");
  CheckEq(site("https://github.com:443/x"), "https://github.com", "the usual port");
  CheckEq(site("http://github.com:80"), "http://github.com", "the usual port of http");
  CheckEq(site("https://github.com:80"), "https://github.com:80", "another port stays");
  CheckEq(site("http://localhost:8080/admin"), "http://localhost:8080", "a port");
  CheckEq(site("https://github.com:0443"), "https://github.com", "leading zeros");
  CheckEq(site("https://github.com:"), "https://github.com", "an empty port");
  CheckEq(site("https://me:secret@github.com/x"), "https://github.com", "a user name is dropped");
  CheckEq(site("https://github.com@evil.example/x"), "https://evil.example", "the host is after the last @");
  CheckEq(site("https://github.com\\@evil.example/"), "https://github.com", "a backslash ends the host, as in a browser");
  CheckEq(site("https://evil.example?https://github.com"), "https://evil.example", "a query is not the host");
  CheckEq(site("https://sub.github.com"), "https://sub.github.com", "a subdomain is its own site");
  CheckEq(site("http://[::1]:8000/"), "http://[::1]:8000", "an IPv6 address");
  for (const char* none : {"chrome://settings", "chrome-extension://abc/popup.html", "file:///etc/hosts", "about:blank", "data:text/html,x", "javascript:alert(1)",
                           "ftp://example.com", "github.com", "https://", "https:///path", "https://exa mple.com", "https://ex%61mple.com", "https://ex\xc3\xa4mple.com",
                           "https://example.com:65536", "https://example.com:8a", "https://[::1", "https://[example]", "https://.example.com", "https://a..b",
                           "https://*.example.com", ""}) {
    Check(!NormalizeSite(none), std::string("no site: ") + none);
  }

  const std::optional<Capability> read = ParseCapability("page.read:https://github.com");
  Check(read && read->name == "page.read" && read->site == "https://github.com", "a site capability");
  Check(ParseCapability("page.act:http://localhost:8080").has_value(), "with a port");
  Check(ParseCapability("tabs.read").has_value(), "a plain capability");
  for (const char* bad : {"page.read", "page.read:", "page.read:GitHub.com", "page.read:https://GitHub.com", "page.read:https://github.com/", "page.read:https://github.com:443",
                          "page.read:chrome://settings", "tabs.read:https://github.com", "tabs.write", "", "page"}) {
    Check(!ParseCapability(bad), std::string("not a capability: ") + bad);
  }
}

void Grants() {
  g_section = "grants";
  // Section 2.6's example of the stored table.
  const std::string stored =
      R"({"v":1,"grants":[{"actor":"script:cli","cap":"tabs.read","since":"2026-12-13T09:20:11Z"},{"actor":"script:chat","cap":"organize","profile":"p1","since":"2026-12-13T09:21:00Z"}]})";
  const std::optional<GrantTable> read = GrantTable::Parse(stored);
  Check(read && read->grants().size() == 2 && read->grants()[0].actor == "script:cli" && read->grants()[0].cap == "tabs.read" && read->grants()[0].profile.empty() &&
            read->grants()[1].profile == "p1",
        "the design's table reads");
  if (read) CheckEq(read->Serialize(), stored, "and writes back the same");
  Check(GrantTable::Parse(R"({"v":1,"grants":[]})").has_value(), "an empty table");
  for (const char* bad : {
           R"({"v":2,"grants":[]})", R"({"grants":[]})", R"({"v":1})", R"([])", "not json", "",
           R"({"v":1,"grants":[{"actor":"script:cli","cap":"cookies","since":""}]})",
           R"({"v":1,"grants":[{"actor":"script:cli","cap":"tabs.write","since":""}]})",
           R"({"v":1,"grants":[{"actor":"agent:x","cap":"tabs.read","since":""}]})",
           R"({"v":1,"grants":[{"actor":"user:","cap":"tabs.read","since":""}]})",
           R"({"v":1,"grants":[{"actor":"script:","cap":"tabs.read","since":""}]})",
           R"({"v":1,"grants":[{"actor":"script:cli","cap":"tabs.read"}]})",
           // A site is never allowed "always", so no stored table holds one, with a Profile or without.
           R"({"v":1,"grants":[{"actor":"script:cli","cap":"page.act:https://github.com","since":""}]})",
           R"({"v":1,"grants":[{"actor":"script:cli","cap":"page.act:https://github.com","profile":"p","since":""}]})",
           R"({"v":1,"grants":[{"actor":"script:cli","cap":"tabs.read","since":""},{"actor":"script:chat","cap":"page.read:https://github.com","profile":"p","since":""}]})",
           R"({"v":1,"grants":[{"actor":"script:cli","cap":"page.act:https://GitHub.com","profile":"p","since":""}]})",
           R"({"v":1,"grants":[{"actor":"script:cli","cap":"tabs.read","since":""},7]})",
       }) {
    Check(!GrantTable::Parse(bad), std::string("the whole table is refused: ") + bad);
  }

  const command::Actor person{command::ActorType::kUser, "settings"};
  GrantTable table;
  const Grant tabs{"script:cli", "tabs.read", "", "2026-12-13T09:20:11Z"};
  for (const command::Actor& other : {command::Actor{command::ActorType::kScript, "cli"}, command::Actor{command::ActorType::kScript, "chat"},
                                      command::Actor{command::ActorType::kScript, "applescript"}, command::Actor{command::ActorType::kScript, ""},
                                      command::Actor{command::ActorType::kAgent, ""}, command::Actor{command::ActorType::kImport, ""},
                                      command::Actor{command::ActorType::kSync, ""}}) {
    Check(!MayEditGrants(other), "only the person may edit");
    Check(!table.Add(other, tabs) && table.grants().empty(), "nothing was added by another actor");
    GrantTable held = *read;
    Check(!held.Remove(other, "script:cli", "tabs.read", "") && held.grants().size() == 2, "nothing was removed by another actor");
  }
  Check(MayEditGrants(person), "the person may");
  Check(table.Add(person, tabs) && table.grants().size() == 1, "the person adds a grant");
  Check(table.Add(person, tabs) && table.grants().size() == 1, "once");
  Check(!table.Add(person, {"script:cli", "cookies", "", ""}), "not even the person grants cookies");
  Check(!table.Add(person, {"script:cli", "page.read:https://github.com", "p1", ""}) && !table.Add(person, {"script:cli", "page.act:https://github.com", "", ""}),
        "a site is never allowed always");
  Check(!table.Add(person, {"user:x", "tabs.read", "", ""}), "only a script holds a grant");
  Check(!table.Remove(person, "script:chat", "tabs.read", ""), "there is no such grant");
  Check(table.Remove(person, "script:cli", "tabs.read", "") && table.grants().empty(), "the person removes it");

  const Capability plain{"tabs.read", ""};
  const Capability site{"page.act", "https://github.com"};
  for (const GrantScope scope : {GrantScope::kThisTime, GrantScope::kUntilQuit}) {
    Check(ScopeOffered(plain, scope) && ScopeOffered(site, scope), "this time and until quit are offered for both");
  }
  Check(ScopeOffered(plain, GrantScope::kAlways) && !ScopeOffered(site, GrantScope::kAlways), "always is not offered for a site");
}

// ---- The gate: lifetimes, the queue and the rest after a refusal ----

std::string Settled(const std::vector<GrantGate::Settled>& settled) {
  std::string out;
  for (const GrantGate::Settled& one : settled) out += (out.empty() ? "" : " ") + std::to_string(one.ticket) + (one.allowed ? "+" : "-");
  return out;
}

void Gate() {
  g_section = "gate";
  using Entry = GrantGate::Entry;
  const command::Actor person{command::ActorType::kUser, "prompt"};
  const command::Actor script{command::ActorType::kScript, "cli"};
  const auto ask = [](const std::string& connection, const std::string& capability, const std::string& profile = "Default", const std::string& actor = "script:cli") {
    return Ask{actor, connection, capability, profile};
  };

  {
    GrantGate gate;
    for (const CapabilityInfo& info : Capabilities()) {
      if (info.per_site) continue;
      const bool granted = info.fallback == CapabilityDefault::kGranted;
      Check(gate.Holds(ask("a", std::string(info.name))) == granted, std::string(info.name) + ": held without a grant only when it is a default");
    }
    Check(gate.Enter(1, ask("a", "commands.safe"), 0) == Entry::kAllowed && !gate.Front(), "a default is never asked about");
    for (const NeverItem& item : NeverList()) Check(gate.Enter(2, ask("a", std::string(item.id)), 0) == Entry::kNever, std::string(item.id) + ": never, not asked");
    Check(gate.Enter(3, ask("a", "tabs.write"), 0) == Entry::kNever && !gate.Front(), "a word that is no capability is never asked");
  }

  // "Once" is one connection.
  {
    GrantGate gate;
    Check(gate.Enter(1, ask("a", "tabs.close"), 0) == Entry::kHeld && gate.Front() && gate.Front()->ticket == 1, "held for the person");
    Check(gate.Answer(script, 1, PromptChoice::kOnce, 0, "t").empty() && gate.Front(), "a script cannot answer the prompt");
    Check(gate.Answer(person, 9, PromptChoice::kOnce, 0, "t").empty() && gate.Front(), "an answer for another prompt does nothing");
    CheckEq(Settled(gate.Answer(person, 1, PromptChoice::kOnce, 0, "t")), "1+", "allowed once");
    Check(!gate.Front() && gate.Holds(ask("a", "tabs.close")), "the connection holds it");
    Check(!gate.Holds(ask("b", "tabs.close")), "another connection does not");
    Check(!gate.Holds(ask("a", "tabs.read")), "nor this one another grant");
    Check(!gate.Holds(ask("a", "tabs.close", "Default", "script:chat")), "nor another actor");
    Check(gate.Granted().empty() && gate.stored().grants().empty(), "once is neither listed nor stored");
    Check(gate.CloseConnection("a").empty() && !gate.Holds(ask("a", "tabs.close")), "it ends with the connection");
    Check(gate.Answer(person, 1, PromptChoice::kOnce, 0, "t").empty() && !gate.Holds(ask("a", "tabs.close")), "a second answer does nothing");
  }

  // "Until I quit" covers every later connection of the actor, and is not stored.
  {
    GrantGate gate;
    gate.Enter(1, ask("a", "tabs.close"), 0);
    CheckEq(Settled(gate.Answer(person, 1, PromptChoice::kUntilQuit, 0, "now")), "1+", "allowed until quit");
    Check(gate.Enter(2, ask("b", "tabs.close"), 0) == Entry::kAllowed, "a second connection is covered");
    Check(!gate.Holds(ask("b", "tabs.close", "Default", "script:chat")), "not a chat");
    const std::vector<GrantGate::Held> granted = gate.Granted();
    Check(granted.size() == 1 && granted[0].capability == "tabs.close" && granted[0].scope == GrantScope::kUntilQuit && granted[0].since == "now", "listed");
    Check(gate.stored().grants().empty(), "never written");
    Check(!gate.Remove(script, "script:cli", "tabs.close", "") && gate.Holds(ask("c", "tabs.close")), "a script cannot take it away");
    Check(gate.Remove(person, "script:cli", "tabs.close", "") && !gate.Holds(ask("c", "tabs.close")), "the person removes it");
    Check(!gate.Remove(person, "script:cli", "tabs.close", ""), "and there is nothing left to remove");
  }

  // The channel switched off drops what is only in memory, as quit does. The stored grants stay, and so does the rest after "Not now".
  {
    GrantGate gate;
    gate.Enter(1, ask("a", "tabs.close"), 0);
    gate.Answer(person, 1, PromptChoice::kUntilQuit, 0, "t");
    gate.Enter(2, ask("a", "organize"), 0);
    gate.Answer(person, 2, PromptChoice::kAlways, 0, "t");
    gate.Enter(3, ask("a", "tabs.read"), 0);
    gate.Answer(person, 3, PromptChoice::kNotNow, 0, "t");
    gate.Enter(4, ask("a", "commands.all"), 0);
    gate.Answer(person, 4, PromptChoice::kOnce, 0, "t");
    Check(gate.Holds(ask("b", "tabs.close")) && gate.Holds(ask("a", "commands.all")), "held before");
    Check(gate.CloseAll().empty(), "nothing was waiting");
    Check(!gate.Holds(ask("b", "tabs.close")), "until quit ends with the channel");
    Check(!gate.Holds(ask("a", "commands.all")), "and so does once");
    Check(gate.Holds(ask("b", "organize")) && gate.Granted().size() == 1, "the stored grant stays");
    Check(gate.Enter(5, ask("b", "tabs.read"), 1) == Entry::kResting, "and the rest after Not now");
  }

  // "Always" is the stored table, which a restart reads again.
  {
    GrantGate gate;
    gate.Enter(1, ask("a", "organize"), 0);
    CheckEq(Settled(gate.Answer(person, 1, PromptChoice::kAlways, 0, "2026-12-19T10:00:00Z")), "1+", "allowed always");
    Check(gate.stored().grants().size() == 1 && gate.stored().grants()[0].cap == "organize" && gate.stored().grants()[0].profile.empty(), "it is in the table");
    GrantGate next;
    const std::optional<GrantTable> read = GrantTable::Parse(gate.stored().Serialize());
    Check(read.has_value(), "the table reads back");
    if (read) next.SetStored(*read);
    Check(next.Enter(1, ask("z", "organize"), 0) == Entry::kAllowed, "a new launch keeps it");
    Check(next.Granted().size() == 1 && next.Granted()[0].scope == GrantScope::kAlways, "listed as always");
    Check(next.Remove(person, "script:cli", "organize", "") && next.stored().grants().empty(), "removed from the table");
  }

  // A site: the Profile is part of the grant, and it is never stored.
  {
    GrantGate gate;
    const std::string page = "page.read:https://github.com";
    gate.Enter(1, ask("a", page), 0);
    Check(gate.Answer(person, 1, PromptChoice::kAlways, 0, "t").empty() && gate.Front(), "a site's prompt has no Always: the answer is not taken");
    CheckEq(Settled(gate.Answer(person, 1, PromptChoice::kUntilQuit, 0, "t")), "1+", "until quit");
    Check(gate.Holds(ask("b", page)) && !gate.Holds(ask("b", page, "Profile 1")), "for that Profile only");
    Check(gate.stored().grants().empty(), "not stored");
    gate.Enter(2, ask("a", "page.act:https://github.com"), 0);
    gate.Answer(person, 2, PromptChoice::kNotNow, 0, "t");
    // A site's Allow is held in memory, where the table's own guard is not in the way.
    Check(!gate.AllowRefused(script, "script:cli", "page.act:https://github.com", "Default", "t") && !gate.Holds(ask("c", "page.act:https://github.com")),
          "a script cannot allow a refused site");
    const auto allowed = gate.AllowRefused(person, "script:cli", "page.act:https://github.com", "Default", "t");
    Check(allowed && gate.stored().grants().empty() && gate.Holds(ask("c", "page.act:https://github.com")), "Settings' Allow of a site lasts until quit, unstored");
  }

  // Not now: the same grant is not asked for again for ten minutes.
  {
    GrantGate gate;
    gate.Enter(1, ask("a", "tabs.close"), 1000);
    CheckEq(Settled(gate.Answer(person, 1, PromptChoice::kNotNow, 2000, "then")), "1-", "refused");
    Check(!gate.Holds(ask("a", "tabs.close")) && !gate.Front(), "nothing is granted");
    Check(gate.refused().size() == 1 && gate.refused()[0].capability == "tabs.close" && gate.refused()[0].at == "then", "Settings lists it");
    Check(gate.Enter(2, ask("b", "tabs.close"), 2000 + kRefusalRestMs - 1) == Entry::kResting && !gate.Front(), "not asked for ten minutes");
    Check(gate.Enter(3, ask("b", "tabs.close", "Default", "script:chat"), 3000) == Entry::kHeld, "another actor is asked");
    gate.Withdraw(3);
    Check(gate.Enter(4, ask("b", "tabs.read"), 3000) == Entry::kHeld, "another grant is asked");
    gate.Withdraw(4);
    Check(gate.Enter(5, ask("b", "tabs.close"), 2000 + kRefusalRestMs) == Entry::kHeld, "asked again after ten minutes");
    gate.Answer(person, 5, PromptChoice::kNotNow, 2000 + kRefusalRestMs, "again");
    Check(gate.refused().size() == 1 && gate.refused()[0].at == "again", "one row for one grant");
    Check(!gate.AllowRefused(script, "script:cli", "tabs.close", "", "t") && !gate.Holds(ask("b", "tabs.close")), "a script cannot allow what was refused");
    const auto allowed = gate.AllowRefused(person, "script:cli", "tabs.close", "", "t");
    Check(allowed && allowed->empty() && gate.Holds(ask("b", "tabs.close")) && gate.refused().empty() && gate.stored().grants().size() == 1,
          "the person allows it from Settings, always");
  }

  // One prompt and three waiting.
  {
    GrantGate gate;
    Check(kMaxWaitingPrompts == 3, "three may wait");
    for (uint64_t ticket = 1; ticket <= 4; ++ticket) {
      Check(gate.Enter(ticket, ask("c" + std::to_string(ticket), ticket % 2 ? "tabs.close" : "tabs.read"), 0) == Entry::kHeld, "held " + std::to_string(ticket));
    }
    Check(gate.Enter(5, ask("c5", "tabs.close"), 0) == Entry::kFull, "the fourth that would wait is refused");
    CheckEq(Settled(gate.Answer(person, 2, PromptChoice::kOnce, 0, "t")), "", "only the oldest is being asked");
    CheckEq(Settled(gate.Answer(person, 1, PromptChoice::kOnce, 0, "t")), "1+", "once allows its own connection alone, though another waits for the same grant");
    Check(gate.Front() && gate.Front()->ticket == 2, "the next one's turn");
    // Not now decides every ask for the same grant.
    CheckEq(Settled(gate.Answer(person, 2, PromptChoice::kNotNow, 0, "t")), "2- 4-", "the same grant has its answer");
    Check(gate.Front() && gate.Front()->ticket == 3, "the other grant still waits");
    Check(gate.Enter(6, ask("c6", "tabs.close"), 0) == Entry::kHeld, "there is room again");
    CheckEq(Settled(gate.Answer(person, 3, PromptChoice::kUntilQuit, 0, "t")), "3+ 6+", "a lasting allow releases the ones behind");
    Check(!gate.Front(), "nothing waits");
  }

  // A waiting ask goes with its connection, with a time out and with the channel.
  {
    GrantGate gate;
    gate.Enter(1, ask("a", "tabs.close"), 0);
    gate.Enter(2, ask("b", "tabs.close"), 0);
    gate.Enter(3, ask("c", "tabs.close"), 0);
    const std::vector<uint64_t> gone = gate.CloseConnection("a");
    Check(gone == std::vector<uint64_t>{1} && gate.Front() && gate.Front()->ticket == 2, "a closed connection's prompt goes and the next comes");
    Check(gate.Answer(person, 1, PromptChoice::kAlways, 0, "t").empty() && gate.stored().grants().empty(), "its late answer grants nothing");
    gate.Withdraw(2);
    Check(gate.Front() && gate.Front()->ticket == 3, "a timed out ask goes");
    Check(gate.refused().empty(), "neither is a refusal");
    Check(gate.CloseAll() == std::vector<uint64_t>{3} && !gate.Front(), "the channel closing ends all");
  }
}

// One capability and nothing else (GCC warns about a designated initializer that leaves members out).
PromptFacts FactsFor(std::string capability) {
  PromptFacts facts;
  facts.capability = std::move(capability);
  return facts;
}

void Prompts() {
  g_section = "prompt";
  const auto labels = [](const Capability& capability) {
    std::string out;
    for (const PromptChoice choice : PromptChoices(capability)) out += std::string(ChoiceLabel(choice)) + ";";
    return out;
  };
  CheckEq(labels({"tabs.close", ""}), "Always allow;Allow all scripts until I quit;Allow once;Not now;", "the buttons left to right, the default last");
  CheckEq(labels({"page.act", "https://github.com"}), "Allow all scripts until I quit;Allow once;Not now;", "a site has no Always");
  Check(ChoiceTakesInput(PromptChoice::kNotNow, 0), "Not now at once");
  for (const PromptChoice allow : {PromptChoice::kOnce, PromptChoice::kUntilQuit, PromptChoice::kAlways}) {
    Check(!ChoiceTakesInput(allow, 0) && !ChoiceTakesInput(allow, kPromptGuardMs - 1) && ChoiceTakesInput(allow, kPromptGuardMs), "an allow waits half a second");
  }
  Check(kPromptGuardMs == 500 && kPromptHoldMs == 60000 && kRefusalRestMs == 600000, "half a second, a minute, ten minutes");

  // The half second runs from when the prompt can be seen and typed into, and again each time that comes back.
  {
    PromptGuard guard;
    const auto allows = [&guard](int64_t at) { return guard.TakesInput(PromptChoice::kAlways, at); };
    Check(!guard.in_view() && !allows(100000) && guard.TakesInput(PromptChoice::kNotNow, 0), "not on screen: no allow, however long it has been asked for");
    Check(!guard.Look(false, 10) && !allows(100000), "still not on screen");
    Check(guard.Look(true, 5000) && guard.in_view(), "it comes into view");
    Check(!allows(5000) && !allows(5000 + kPromptGuardMs - 1) && allows(5000 + kPromptGuardMs), "half a second from then");
    Check(!guard.Look(true, 5400) && allows(5000 + kPromptGuardMs), "another look does not start it again");
    Check(guard.Look(false, 6000) && !allows(9000) && guard.TakesInput(PromptChoice::kNotNow, 9000), "hidden: no allow");
    Check(guard.Look(true, 9000) && !allows(9000 + kPromptGuardMs - 1) && allows(9000 + kPromptGuardMs), "back: half a second again");
    Check(!allows(100), "a press from before it was in view");
    for (const PromptChoice allow : {PromptChoice::kOnce, PromptChoice::kUntilQuit}) Check(!guard.TakesInput(allow, 9001), "every allow waits");
  }

  const auto joined = [](const PromptText& text) {
    std::string out = text.title;
    for (const std::string& line : text.lines) out += "\n" + line;
    return out;
  };
  PromptFacts facts;
  facts.capability = "commands.all";
  facts.client = "crescent 0.2.0";
  facts.exe = "/opt/tools/bin/crescent";
  facts.pid = 4312;
  facts.command = "window.close";
  const std::string text = joined(DescribePrompt(facts));
  Check(Has(text, "run commands that ask first") && Has(text, "not only this one"), "what is asked, and that it is more than the one command");
  for (const char* covered : {"closing", "copying the page's address", "email", "picture or a snapshot of the page, to the clipboard or a file", "downloads",
                              "bookmarks", "permission question"}) {
    Check(Has(text, covered), std::string("commands.all names what it covers: ") + covered);
  }
  Check(Has(text, "Started from: unknown") && !Has(text, "Profile:"), "what is not known");
  Check(Has(text, "in every Profile"), "a stored grant is not one Profile's");
  Check(Has(text, "window.close") && Has(text, std::string(crescent::config::FindCommand("window.close")->description)), "the command that was asked for");
  Check(Has(text, "\"crescent 0.2.0\", as it calls itself"), "the client, as its own claim");
  Check(Has(text, "/opt/tools/bin/crescent") && Has(text, "4312"), "the program and its pid");
  Check(!Has(text, "Chat"), "no chat when there is none");
  facts.starter = "Terminal";
  facts.starter_pid = 4000;
  facts.profile = "Work";
  const std::string more = joined(DescribePrompt(facts));
  Check(Has(more, "Started from: Terminal (pid 4000), as the system reports it"), "what started it, as the system says: " + more);
  Check(Has(more, "Profile: Work") && !Has(more, "window (window") && !Has(more, "(window "), "the Profile, and no window when there is one");
  facts.window = "7";
  Check(Has(joined(DescribePrompt(facts)), "Profile: Work. It runs in this window (window 7)."), "and the window when there are several");
  facts.starter = "/Applications/Utilities/Terminal.app/Contents/MacOS/Terminal";
  Check(Has(joined(DescribePrompt(facts)), "Started from: /Applications/Utilities/Terminal.app/Contents/MacOS/Terminal (pid 4000)"), "the whole path");
  // A long path that ends as a real program's does still shows where it is.
  facts.starter = "/private/tmp/x/" + std::string(300, 'z') + "/System/Applications/Utilities/Terminal.app/Contents/MacOS/Terminal";
  Check(Has(joined(DescribePrompt(facts)), "Started from: " + facts.starter + " (pid"), "and no cut within what a path can be");
  facts.starter = "/a\n\xe2\x80\xae" + std::string(500, 'z');
  facts.profile = "w\n\xe2\x80\xae";
  const std::string unclean = joined(DescribePrompt(facts));
  Check(!Has(unclean, "\xe2\x80\xae") && !Has(unclean, "/a\nz"), "cleaned as the other words");
  facts.chat = "c-12:topsecret";
  const std::string chat = joined(DescribePrompt(facts));
  Check(Has(chat, "Chat it names: c-12") && !Has(chat, "topsecret"), "the chat's id and never its secret");
  facts.client = "x\n\xe2\x80\xaeyes";
  facts.exe.clear();
  facts.pid = 0;
  const std::string odd = joined(DescribePrompt(facts));
  Check(!Has(odd, "\xe2\x80\xae") && !Has(odd, "x\nyes") && !Has(odd, "x\n\\x"), "a name cannot reorder or break the words");
  Check(Has(odd, "Program: unknown") && Has(odd, "Process ID: unknown"), "what is not known says so");
  facts.client = std::string(500, 'a');
  facts.exe = "/" + std::string(1500, 'b') + "/name";
  const std::string longer = joined(DescribePrompt(facts));
  Check(!Has(longer, std::string(65, 'a')) && !Has(longer, std::string(1020, 'b')) && Has(longer, "Program: /bbb") && Has(longer, "bbb...bbb") &&
            Has(longer, "bbb/name"),
        "long words are cut: the client's end, a path's middle");
  // Cut between characters, not inside one.
  const std::string euros = [] {
    std::string out;
    for (int i = 0; i < 400; ++i) out += "\xe2\x82\xac";
    return out;
  }();
  const std::string cut = ShownProgram(euros);
  Check(cut.starts_with("\xe2\x82\xac") && cut.ends_with("\xe2\x82\xac") && cut.find("...") == 510 && cut.size() == 1023, "whole characters on both sides of the cut");
  // Padding in the middle pushes neither where the program is nor its name out of sight.
  const std::string hidden = ShownProgram("/private/tmp/planted/" + std::string(3000, '\x01') + "/Contents/MacOS/Terminal");
  Check(hidden.starts_with("/private/tmp/planted/") && hidden.ends_with("/Contents/MacOS/Terminal") && hidden.size() <= 1027, "both ends are kept: " + hidden);
  CheckEq(ShownProgram("/opt/bin/x"), "/opt/bin/x", "a short path as it is");
  Check(StarterByName("").empty() && StarterByName("Terminal") == "a program known only by the name it gives, \"Terminal\"", "a name alone says so");
  Check(!StarterByName(std::string(500, 'n')).starts_with("/") && !Has(StarterByName(std::string(500, 'n')), std::string(65, 'n')), "and is cut");
  Check(Has(joined(DescribePrompt(FactsFor("page.read:https://github.com"))), "on this site, in this Profile"), "a site's last line");
  CheckEq(DescribePrompt(FactsFor("page.read:https://github.com")).title, "Allow a script to read pages on https://github.com?", "a site's title");
  for (const CapabilityInfo& info : Capabilities()) {
    if (info.fallback == CapabilityDefault::kGranted) continue;
    const std::string name = std::string(info.name) + (info.per_site ? ":https://github.com" : "");
    Check(!CapabilityTitle(name).empty() && CapabilityTitle(name) != name && !DescribePrompt(FactsFor(name)).lines.empty(), name + " has its words");
  }
}

// ---- Command classes ----

void Classes(const std::string& lock_path) {
  g_section = "closing";
  Check(FindVerb("close")->capability == "open", "`close --tabs` closes only the session's own tabs");
  Check(FindVerb("tabs.close")->capability == "tabs.close" && FindVerb("tabs.archive")->capability == "tabs.close", "closing by id needs tabs.close");
  // A dispatcher that checks the row, as for every other verb, asks: the row is the strict value.
  const CapabilityInfo* by_row = FindCapability(FindVerb("tab.close")->capability);
  Check(FindVerb("tab.close")->capability == "tabs.close" && by_row && by_row->fallback == CapabilityDefault::kPrompt, "`tab close` is asked for by its row");
  Check(CapabilityToCloseSessionTab(true) == "open", "lowered for a tab the session opened");
  Check(CapabilityToCloseSessionTab(false) == "tabs.close", "not for one the person had open");
  Check(FindVerb("pin")->capability == "organize", "the pin row holds the strict value: pinning a tab the person had open moves it");
  Check(CapabilityToPinTab(true) == "pins.add", "lowered for a tab the session opened");
  Check(CapabilityToPinTab(false) == "organize", "not for one the person had open");
  g_section = "command classes";
  Check(ClassOf("downloads.open") == CommandClass::kAsk && ClassOf("history.open") == CommandClass::kNever, "what was fetched from where is asked for");
  Check(CapabilityForCommand("downloads.open") == "commands.all", "and needs commands.all");
  std::set<std::string> classed;
  for (const CommandClassEntry& entry : CommandClasses()) {
    Check(classed.insert(std::string(entry.id)).second, std::string(entry.id) + ": classed once");
    Check(crescent::config::FindCommand(entry.id) != nullptr, std::string(entry.id) + ": classed, but no such command");
  }
  size_t released = 0;
  for (const std::string& line : LockLines(lock_path)) {
    const std::string id = line.substr(0, line.find(' '));
    ++released;
    Check(ClassOf(id).has_value(), id + ": give it a class in native/core/control/command_classes.cc");
  }
  Check(released > 100, "command_ids.lock was read: " + std::to_string(released));
  for (const crescent::config::CommandInfo& info : crescent::config::Commands()) Check(ClassOf(info.id).has_value(), std::string(info.id) + ": has a class");

  for (const char* never : {"app.quit", "browsing_data.clear", "profile.show_menu", "devtools.open", "devtools.toggle", "devtools.open_console", "devtools.inspect",
                            "page.view_source", "page.save_as", "page.print", "page.print_system_dialog", "file.open", "window.new_private", "history.open",
                            "site.toggle_blocking", "welcome.open", "app.show_menu"}) {
    Check(ClassOf(never) == CommandClass::kNever && !CapabilityForCommand(never), std::string(never) + " is never run");
  }
  for (const char* ask : {"tab.archive", "today.clear", "window.close", "tab_group.close", "tab.toggle_pin", "url.copy_clean", "url.copy_markdown", "url.copy_quote"}) {
    Check(ClassOf(ask) == CommandClass::kAsk && CapabilityForCommand(ask) == "commands.all", std::string(ask) + " asks");
  }
  for (const char* safe : {"sidebar.toggle", "space.next", "split.create", "zoom.in", "page.reload", "settings.open", "archive.show"}) {
    Check(ClassOf(safe) == CommandClass::kSafe && CapabilityForCommand(safe) == "commands.safe", std::string(safe) + " is safe");
  }
  Check(!ClassOf("app.explode") && !CapabilityForCommand("app.explode"), "an id that is not there is not run");
}

// ---- The script log ----

void LogLines() {
  g_section = "script log";
  const std::string secret = "hunter2-SECRET";
  LogContext context;
  context.seq = 812;
  context.at = "2026-12-13T09:20:14.118Z";
  context.actor = "script:cli";
  context.client = "crescent 0.2.0";
  context.pid = 4312;
  context.exe = "/opt/tools/bin/crescent";
  context.profile = "Default";
  context.tab = "t2";
  context.page_address = "https://github.com/me/private-repository?token=" + secret;
  context.verdict = "ok";
  context.ms = 41;

  Request request;
  request.id = "1";
  request.verb = "fill";
  request.cause = "r-7f3a";
  request.args = Object({{"selector", "#password"}, {"text", secret}});
  CheckEq(LogLine(context, request),
          R"({"seq":812,"at":"2026-12-13T09:20:14.118Z","actor":"script:cli","client":"crescent 0.2.0","pid":4312,"exe":"crescent","chat":null,"cause":"r-7f3a","verb":"fill","profile":"Default","tab":"t2","site":"https://github.com","length":14,"verdict":"ok","code":"","ms":41})",
          "fill records a length, the site, and no more");
  request.verb = "type";
  Check(Has(LogLine(context, request), "\"length\":14") && !Has(LogLine(context, request), secret), "type records a length");

  request.verb = "eval";
  request.args = Object({{"script", "abc"}});
  Check(Has(LogLine(context, request), R"("length":3,"sha256":"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")"), "eval records a length and its SHA-256");
  Check(!Has(LogLine(context, request), "\"abc\""), "and not the script");

  for (const char* opens : {"open", "tabs.open", "tab.new", "pins.add"}) {
    request.verb = opens;
    request.args = Object({{"url", "https://bank.example.com:8443/accounts/" + secret + "?q=" + secret}});
    const std::string line = LogLine(context, request);
    Check(Has(line, "\"site\":\"https://bank.example.com:8443\"") && !Has(line, secret) && !Has(line, "accounts"), std::string(opens) + " records the site it opens, only");
  }
  request.verb = "open";
  request.args = Object({{"url", "data:text/html," + secret}});
  Check(Has(LogLine(context, request), "\"site\":\"\"") && !Has(LogLine(context, request), secret), "an address without a site leaves none");
  request.verb = "wait";
  request.args = Object({{"url", "https://other.example/**"}});
  Check(Has(LogLine(context, request), "\"site\":\"https://github.com\""), "a pattern to wait for is not where the verb was");

  // No argument of any verb reaches the line, whatever it holds.
  for (const Verb& verb : Verbs()) {
    Request every;
    every.id = "1";
    every.verb = verb.name;
    every.args = Json::MakeObject();
    for (const VerbArg& arg : verb.args()) {
      const std::string key(arg.key);
      if (arg.type == ArgType::kStringList) {
        every.args.Set(key, List({secret}));
      } else {
        every.args.Set(key, secret);
      }
    }
    Check(!Has(LogLine(context, every), "SECRET"), std::string(verb.name) + ": no argument is logged");
  }

  // Which tabs: the ids the caller asked for, where they have the form of one, until the browser says which it acted on.
  request.verb = "tabs.close";
  request.args = Object({{"ids", List({"0f3a9c2e-11d4-4a0e-9c1b-2f6d8a7b5c4d", "0F3A9C2E", "active", "0f3a9c2", secret.c_str(), "private-page",
                                       "0f3a9c2e-11d4-4a0e-9c1b-2f6d8a7b5c4d0"})}});
  CheckHas(LogLine(context, request), R"("ids":["0f3a9c2e-11d4-4a0e-9c1b-2f6d8a7b5c4d","0F3A9C2E","active"],)", "only id-shaped words");
  context.ids = {"1111aaaa-0000-4000-8000-000000000001"};
  CheckHas(LogLine(context, request), R"("ids":["1111aaaa-0000-4000-8000-000000000001"],)", "the browser's ids come first");
  context.ids.assign(kMaxLoggedIds + 3, "1111aaaa");
  {
    const std::string line = LogLine(context, request);
    size_t count = 0;
    for (size_t at = line.find("\"1111aaaa\""); at != std::string::npos; at = line.find("\"1111aaaa\"", at + 1)) ++count;
    Check(count == kMaxLoggedIds && Has(line, "\"moreIds\":3"), "a long list of ids is cut, and says by how many");
  }
  context.ids = {secret + " / page title"};
  Check(!Has(LogLine(context, request), "SECRET"), "an id that is no plain word is left empty");
  context.ids.clear();
  request.args = Object({{"ids", List({secret.c_str()})}});
  Check(!Has(LogLine(context, request), "\"ids\""), "no list when nothing has the form of an id");

  // Words a caller chose are kept only when short and plain.
  request.verb = secret + " is not a verb";
  request.cause = "what I typed: " + secret;
  request.args = Object({{"text", secret}});
  context.client = secret + "\n{\"verdict\":\"ok\"}";
  context.chat = "c-9f2e:" + secret;
  context.exe = "/opt/" + secret + "/tool";
  context.tab = secret + " / page title";
  context.verdict = "denied";
  context.code = "grant_required";
  const std::string line = LogLine(context, request);
  Check(!Has(line, "SECRET") && !Has(line, "typed") && !Has(line, "\n"), "nothing a caller wrote freely is in the line: " + line);
  Check(Has(line, "\"verb\":\"unknown\"") && Has(line, "\"cause\":\"\"") && Has(line, "\"chat\":\"c-9f2e\"") && Has(line, "\"exe\":\"tool\"") &&
            Has(line, "\"client\":\"\"") && Has(line, "\"verdict\":\"denied\",\"code\":\"grant_required\""),
        "the chat's id is kept without its secret: " + line);
}

// ---- Finding the browser ----

struct Folder {
  std::string path;
  Folder() {
    std::error_code ec;
    std::string pattern = fs::temp_directory_path(ec).string();
    while (pattern.size() > 1 && pattern.back() == '/') pattern.pop_back();
    if (pattern.size() > 60) pattern = "/tmp";  // a Unix socket's path has to stay under 104 bytes
    pattern += "/cc.XXXXXX";
    path = mkdtemp(pattern.data()) ? pattern : std::string();
  }
  ~Folder() {
    std::error_code ec;
    if (!path.empty()) fs::remove_all(path, ec);
  }
};

void Write(const std::string& path, const std::string& text, mode_t mode = 0600) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file << text;
  file.close();
  chmod(path.c_str(), mode);
}

void MakeFolder(const std::string& path, mode_t mode = 0700) {
  mkdir(path.c_str(), mode);
  chmod(path.c_str(), mode);
}

// A listening socket at `path`; -1 when it cannot be made.
int Listen(const std::string& path) {
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  if (path.size() >= sizeof(address.sun_path)) return -1;
  std::memcpy(&address.sun_path, path.data(), path.size());
  unlink(path.c_str());
  const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0 || bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 || listen(fd, 16) != 0) {
    if (fd >= 0) close(fd);
    return -1;
  }
  chmod(path.c_str(), 0600);
  return fd;
}

ssize_t ReadByte(int fd, char* byte) { return ::read(fd, byte, 1); }

// The id of a process that has ended.
long DeadPid() {
  const pid_t child = fork();
  if (child == 0) _exit(0);
  int status = 0;
  waitpid(child, &status, 0);
  return child;
}

void RunFolder() {
  g_section = "run folder";
  CheckEq(RunDirPath({true, "/var/folders/ab/T/", "", 501}), "/var/folders/ab/T/crescent-control", "macOS");
  CheckEq(RunDirPath({true, "", "/run/user/501", 501}), "/tmp/crescent-501", "macOS without its temporary folder; XDG is not its rule");
  CheckEq(RunDirPath({false, "", "/run/user/1000", 1000}), "/run/user/1000/crescent", "Linux");
  CheckEq(RunDirPath({false, "/var/T", "", 1000}), "/tmp/crescent-1000", "Linux without XDG_RUNTIME_DIR");
  CheckEq(RunDirPath({false, "", "relative", 1000}), "/tmp/crescent-1000", "a relative XDG_RUNTIME_DIR is not used");

  Folder root;
  Check(!root.path.empty(), "a temporary folder");
  const unsigned long me = geteuid();
  std::string why;

  const std::string good = root.path + "/good";
  MakeFolder(good);
  Check(CheckPrivateFolder(good, me, &why) == Safety::kSafe, "0700 and mine: " + why);
  Check(CheckPrivateFolder(good, me + 1, &why) == Safety::kRefused && Has(why, "another user"), "another owner");
  Check(CheckPrivateFolder(root.path + "/none", me, &why) == Safety::kAbsent, "not there");
  for (const mode_t mode : {0755, 0750, 0701, 0600}) {
    chmod(good.c_str(), mode);
    Check(CheckPrivateFolder(good, me, &why) == Safety::kRefused && Has(why, "0700"), "a folder of mode " + std::to_string(mode) + " is refused");
  }
  chmod(good.c_str(), 0700);
  const std::string link = root.path + "/link";
  Check(symlink(good.c_str(), link.c_str()) == 0, "a link was made");
  Check(CheckPrivateFolder(link, me, &why) == Safety::kRefused && Has(why, "link"), "a link to a good folder");
  Write(root.path + "/plain", "x");
  Check(CheckPrivateFolder(root.path + "/plain", me, &why) == Safety::kRefused, "a file is not a folder");

  Check(CheckPrivateFolder(link + "/", me, &why) == Safety::kRefused && Has(why, "link"), "nor with a slash after it: " + why);
  Check(CheckPrivateFolder(root.path + "/plain/under", me, &why) == Safety::kAbsent, "nothing under a file");

  crescent::fs::Folder folder;
  Check(OpenPrivateFolder(good, me, &folder, &why) == Safety::kSafe && folder.ok(), "opened: " + why);
  std::string text;
  const std::string file = good + "/file";
  Write(file, "hello");
  const auto read = [&folder, &text, &why](const std::string& name, unsigned long uid, size_t max = 100) {
    return ReadPrivateFile(folder, name, uid, max, &text, &why);
  };
  Check(read("file", me) == Safety::kSafe && text == "hello", "0600 and mine: " + why);
  Check(read("file", me + 1) == Safety::kRefused && text.empty(), "another owner's file");
  Check(read("file", me, 3) == Safety::kRefused, "too large");
  Check(read("none", me) == Safety::kAbsent, "a missing file");
  for (const mode_t mode : {0644, 0640, 0604, 0400, 0700}) {
    chmod(file.c_str(), mode);
    Check(read("file", me) == Safety::kRefused && text.empty(), "a file of mode " + std::to_string(mode) + " is refused");
  }
  chmod(file.c_str(), 0600);
  Check(symlink(file.c_str(), (good + "/linked").c_str()) == 0, "a file link was made");
  Check(read("linked", me) == Safety::kRefused && Has(why, "link"), "a link is not followed: " + why);
  Check(::link(file.c_str(), (good + "/second-name").c_str()) == 0, "a hard link was made");
  Check(read("file", me) == Safety::kRefused, "a file with two names");
}

void EndpointFiles() {
  g_section = "endpoint";
  Folder root;
  const unsigned long me = geteuid();
  const std::string run = root.path + "/run";
  const std::string control = root.path + "/data/Crescent Control";
  MakeFolder(run);
  MakeFolder(root.path + "/data");
  MakeFolder(control);
  const std::string socket_path = run + "/" + std::to_string(getpid()) + ".sock";
  const int listener = Listen(socket_path);
  Check(listener >= 0, "listening at " + socket_path);
  const std::string path = control + "/endpoint.json";
  // What a browser writes beside its socket.
  const auto beside = [](const std::string& folder, long pid, const std::string& data) {
    Write(folder + "/" + std::to_string(pid) + ".json", SerializeInstance({pid, data, "com.crescentbrowser.macos.dev", "dev"}));
  };
  const std::string instance_path = run + "/" + std::to_string(getpid()) + ".json";
  beside(run, getpid(), root.path + "/data");

  Endpoint endpoint;
  endpoint.pid = getpid();
  endpoint.socket = socket_path;
  endpoint.token = "c2VjcmV0LXRva2Vu";
  endpoint.browser = "0.2.0";
  endpoint.started_at = "2026-12-13T09:14:02Z";
  std::string why;
  const std::optional<Endpoint> again = ParseEndpoint(SerializeEndpoint(endpoint), &why);
  Check(again && again->pid == endpoint.pid && again->socket == socket_path && again->token == endpoint.token && again->browser == "0.2.0" &&
            again->started_at == endpoint.started_at && again->protocol.min == 1 && again->protocol.max == 1,
        "an endpoint reads back: " + why);
  // Section 2.2's own example.
  Check(ParseEndpoint(R"({"v":1,"pid":4312,"socket":"/var/folders/x/T/crescent-control/4312.sock","token":"abc","protocol":{"min":1,"max":1},"browser":"0.2.0","startedAt":"2026-12-13T09:14:02Z"})", &why)
            .has_value(),
        "the design's endpoint reads: " + why);
  for (const std::string& bad : {std::string("{}"), std::string("x"), std::string(R"({"v":1,"pid":1,"socket":"rel.sock","token":"a","protocol":{"min":1,"max":1}})"),
                                std::string(R"({"v":1,"pid":0,"socket":"/a","token":"a","protocol":{"min":1,"max":1}})"),
                                std::string(R"({"v":1,"pid":-1,"socket":"/a","token":"a","protocol":{"min":1,"max":1}})"),
                                std::string(R"({"v":1,"pid":1,"socket":"/a","token":"","protocol":{"min":1,"max":1}})"),
                                std::string(R"({"v":1,"pid":1,"socket":"/a","token":"a","protocol":{"min":2,"max":1}})"),
                                std::string(R"({"v":1,"pid":1,"socket":"/a","token":"a"})"),
                                R"({"v":1,"pid":1,"socket":"/)" + std::string(103, 'a') + R"(","token":"a","protocol":{"min":1,"max":1}})"}) {
    Check(!ParseEndpoint(bad, &why), "not an endpoint: " + bad);
  }

  const auto read = [&path, me] { return ReadEndpoint(path, me); };
  Check(read().outcome == EndpointOutcome::kNotRunning, "no file: not running");
  Check(ReadEndpoint(root.path + "/nothing/Crescent Control/endpoint.json", me).outcome == EndpointOutcome::kNotRunning, "no folder: not running");
  Write(path, SerializeEndpoint(endpoint));
  EndpointResult found = read();
  Check(found.outcome == EndpointOutcome::kFound && found.endpoint.token == endpoint.token, "a live endpoint: " + found.why);
  Check(ReadEndpoint(path, me + 1).outcome == EndpointOutcome::kRefused, "another owner");
  {
    const std::string dotted = path.substr(0, path.size() - std::string("/endpoint.json").size()) + "/./endpoint.json";
    const EndpointResult result = ReadEndpoint(dotted, me);
    Check(result.outcome == EndpointOutcome::kRefused && Has(result.why, "part"), "an endpoint path with a \".\" part: " + result.why);
  }
  chmod(path.c_str(), 0644);
  Check(read().outcome == EndpointOutcome::kRefused && Has(read().why, "0600"), "a file others can read");
  chmod(path.c_str(), 0600);
  chmod(control.c_str(), 0755);
  Check(read().outcome == EndpointOutcome::kRefused && Has(read().why, "0700"), "a folder others can read");
  chmod(control.c_str(), 0700);
  rename(path.c_str(), (path + ".real").c_str());
  Check(symlink((path + ".real").c_str(), path.c_str()) == 0, "linked");
  Check(read().outcome == EndpointOutcome::kRefused && Has(read().why, "link"), "a link in the endpoint's place");
  unlink(path.c_str());
  Write(path, "not json");
  Check(read().outcome == EndpointOutcome::kRefused, "a file that cannot be read as an endpoint");

  Endpoint stale = endpoint;
  stale.pid = DeadPid();
  Write(path, SerializeEndpoint(stale));
  Check(!ProcessAlive(stale.pid) && ProcessAlive(getpid()) && !ProcessAlive(0) && !ProcessAlive(-1), "which processes are alive");
  Check(read().outcome == EndpointOutcome::kNotRunning, "a stale endpoint: its process is gone");

  Write(path, SerializeEndpoint(endpoint));
  chmod(socket_path.c_str(), 0666);
  Check(read().outcome == EndpointOutcome::kRefused && Has(read().why, "connect"), "a socket others can connect to");
  chmod(socket_path.c_str(), 0600);
  chmod(run.c_str(), 0755);
  Check(read().outcome == EndpointOutcome::kRefused, "a socket in a folder others can use");
  chmod(run.c_str(), 0700);
  // The socket need not be in this environment's run folder: one under its process's name in another folder of the person's own is taken.
  const std::string name = std::to_string(getpid()) + ".sock";
  const std::string other_folder = root.path + "/other";
  MakeFolder(other_folder);
  const std::string other_socket = other_folder + "/" + name;
  beside(other_folder, getpid(), root.path + "/data");
  const int other_listener = Listen(other_socket);
  Check(other_listener >= 0, "listening at " + other_socket);
  const auto naming = [&](const std::string& socket) {
    Endpoint elsewhere = endpoint;
    elsewhere.socket = socket;
    Write(path, SerializeEndpoint(elsewhere));
    return read();
  };
  const auto refused = [&naming](const std::string& socket, const std::string& because) {
    const EndpointResult result = naming(socket);
    Check(result.outcome == EndpointOutcome::kRefused && Has(result.why, because), "refused (" + because + "): " + socket + ": " + result.why);
  };
  found = naming(other_socket);
  Check(found.outcome == EndpointOutcome::kFound && found.endpoint.socket == other_socket, "a socket in another private folder: " + found.why);
  {
    const EndpointResult gone = naming(root.path + "/gone/" + name);
    Check(gone.outcome == EndpointOutcome::kRefused && Has(gone.why, "still running"),
          "no socket folder while the process lives: said so, not \"not running\": " + gone.why);
  }
  // Only the process's own name.
  for (const std::string& socket : {run + "/else.sock", run + "/" + std::to_string(getpid() + 1) + ".sock", other_folder + "/" + std::to_string(getpid()),
                                    other_folder + "/x" + name}) {
    refused(socket, "its name is not " + name);
  }
  // Only a folder that is no link, of mode 0700 and the person's own.
  Check(symlink(other_folder.c_str(), (root.path + "/other-link").c_str()) == 0, "linked");
  refused(root.path + "/other-link/" + name, "it is a link");
  for (const std::string& socket : {run + "/./" + name, root.path + "/other-link/./" + name, other_folder + "/../run/" + name}) {
    refused(socket, "part");
  }
  chmod(other_folder.c_str(), 0750);
  refused(other_socket, "its mode is 0750, not 0700");
  chmod(other_folder.c_str(), 0700);
  if (me != 0) refused("/usr/" + name, "another user");  // root's folder; as root there is no folder of another's to name
  // And the socket in it has to pass, whatever the run folder's one is like.
  chmod(other_socket.c_str(), 0666);
  refused(other_socket, "lets others connect");
  chmod(other_socket.c_str(), 0600);
  // The socket is looked at in the folder that was checked: one swapped into its place after the check changes nothing.
  {
    const std::string decoy = root.path + "/decoy";
    MakeFolder(decoy);
    Write(decoy + "/" + name, "not a socket");
    beside(decoy, getpid(), root.path + "/data");
    bool swapped = false;
    const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
      if (op == "fstat" && at == other_folder && !swapped) {
        swapped = rename(other_folder.c_str(), (other_folder + ".real").c_str()) == 0 && rename(decoy.c_str(), other_folder.c_str()) == 0;
      }
      return 0;
    };
    EndpointResult during;
    {
      const crescent::fs::ScopedFaults faults(&hook);
      during = naming(other_socket);
    }
    Check(swapped, "the socket's folder was swapped after it was opened");
    Check(during.outcome == EndpointOutcome::kFound, "the checked folder's socket was looked at: " + during.why);
    rename(other_folder.c_str(), decoy.c_str());
    rename((other_folder + ".real").c_str(), other_folder.c_str());
  }
  close(other_listener);
  Write(path, SerializeEndpoint(endpoint));
  rename(socket_path.c_str(), (socket_path + ".away").c_str());
  Check(read().outcome == EndpointOutcome::kNotRunning, "no socket: not running");
  Write(socket_path, "x");
  Check(read().outcome == EndpointOutcome::kRefused && Has(read().why, "not a socket"), "a file where the socket should be");
  unlink(socket_path.c_str());
  rename((socket_path + ".away").c_str(), socket_path.c_str());

  // A process id that went to another data folder's browser after a crash: its socket has the name the old file gives, and what it says about itself beside the
  // socket is what tells them apart. The answer is "not running", so the tool sends nothing.
  {
    const auto with_beside = [&](const std::string& what) {
      const EndpointResult result = read();
      Check(result.outcome == EndpointOutcome::kNotRunning && result.endpoint.token.empty(), what + ": " + result.why);
    };
    beside(run, getpid(), root.path + "/another-data");
    with_beside("<pid>.json names another data folder that is not there");
    MakeFolder(root.path + "/another-data");
    with_beside("<pid>.json names another data folder");
    Write(instance_path, SerializeInstance({getpid() + 1, root.path + "/data", "", ""}));
    with_beside("<pid>.json names another process");
    Write(instance_path, SerializeInstance({getpid(), "data", "", ""}));
    with_beside("<pid>.json names a folder that is no full path");
    unlink(instance_path.c_str());
    with_beside("no <pid>.json");
    // One folder, however it is written.
    Check(symlink((root.path + "/data").c_str(), (root.path + "/data-link").c_str()) == 0, "linked");
    beside(run, getpid(), root.path + "/data-link");
    Check(read().outcome == EndpointOutcome::kFound, "<pid>.json names the data folder through a link: " + read().why);
    beside(run, getpid(), root.path + "/data/");
    Check(read().outcome == EndpointOutcome::kFound, "and with a slash at its end: " + read().why);
    {
      const EndpointResult doubled = ReadEndpoint(control + "//endpoint.json", me);
      Check(doubled.outcome == EndpointOutcome::kFound, "the endpoint named with a doubled slash: " + doubled.why);
    }
    Check(SameFolder("/no/such", "/no/such") && !SameFolder("/no/such", "/no/such-other") && !SameFolder("data", "data") &&
              SameFolder(root.path + "/data", root.path + "/data-link"),
          "one folder or two");
    beside(run, getpid(), root.path + "/data");
    chmod(instance_path.c_str(), 0644);
    Check(read().outcome == EndpointOutcome::kRefused && Has(read().why, "0600"), "a <pid>.json others can read: " + read().why);
    chmod(instance_path.c_str(), 0600);
    Write(instance_path, "not json");
    Check(read().outcome == EndpointOutcome::kRefused && Has(read().why, "cannot be read"), "a <pid>.json that cannot be read: " + read().why);
    beside(run, getpid(), root.path + "/data");
  }

  // The files are read from the folder that was checked: one swapped into its place after the check changes nothing.
  {
    const std::string other = root.path + "/swapped";
    MakeFolder(other);
    Endpoint theirs = endpoint;
    theirs.token = "another-token";
    Write(other + "/endpoint.json", SerializeEndpoint(theirs));
    Write(path, SerializeEndpoint(endpoint));
    bool swapped = false;
    const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
      if (op == "open" && at == path && !swapped) {
        swapped = rename(control.c_str(), (control + ".real").c_str()) == 0 && rename(other.c_str(), control.c_str()) == 0;
      }
      return 0;
    };
    EndpointResult during;
    {
      const crescent::fs::ScopedFaults faults(&hook);
      during = read();
    }
    Check(swapped, "the folder was swapped between its check and the file's open");
    Check(during.outcome == EndpointOutcome::kFound && during.endpoint.token == endpoint.token, "the checked folder's file was read: " + during.why);
    rename(control.c_str(), other.c_str());
    rename((control + ".real").c_str(), control.c_str());
  }

  // A pipe in the file's place is refused at once: an open that waited for a writer would never return (and the alarm would end the test).
  unlink(path.c_str());
  Check(mkfifo(path.c_str(), 0600) == 0, "a pipe");
  alarm(10);
  Check(read().outcome == EndpointOutcome::kRefused && Has(read().why, "not a file"), "a pipe as endpoint.json: " + read().why);
  alarm(0);
  unlink(path.c_str());

  // Who is listening.
  {
    int error = 0;
    const int fd = ConnectUnix(socket_path, &error);
    const std::optional<Peer> peer = PeerOf(fd);
    Check(fd >= 0 && peer && peer->uid == me, "the peer of a socket of one's own");
#if defined(__APPLE__) || defined(__linux__)
    Check(peer && peer->pid == getpid(), "and its process");
#else
    Check(peer && peer->pid == 0, "no process id here");
#endif
    Check(PeerAccepted(peer, me, getpid(), &why), "is accepted: " + why);
    if (fd >= 0) close(fd);
    Check(!PeerOf(-1), "no answer for what is not a socket");
  }
#if defined(__APPLE__) || defined(__linux__)
  // The process is the one that listens, not the one that asks: another process listens here until the pipe to it closes.
  {
    const std::string theirs = root.path + "/child.sock";
    int ready[2] = {-1, -1};
    int done[2] = {-1, -1};
    Check(pipe(ready) == 0 && pipe(done) == 0, "pipes");
    const pid_t child = fork();
    if (child == 0) {
      close(done[1]);
      close(ready[0]);
      const char said = Listen(theirs) >= 0 ? 'y' : 'n';
      char byte = 0;
      if (write(ready[1], &said, 1) == 1) static_cast<void>(ReadByte(done[0], &byte));
      _exit(0);
    }
    // The parent's copy of the write end is closed first, so a child that dies before it answers ends the read instead of hanging the test.
    close(ready[1]);
    ready[1] = -1;
    char said = 0;
    Check(child > 0 && ReadByte(ready[0], &said) == 1 && said == 'y', "another process listens");
    int error = 0;
    const int fd = ConnectUnix(theirs, &error);
    const std::optional<Peer> peer = PeerOf(fd);
    Check(fd >= 0 && peer && peer->pid == child, "the listening process");
    Check(PeerAccepted(peer, me, child, &why), "is the one an endpoint of its own names: " + why);
    Check(!PeerAccepted(peer, me, getpid(), &why) && Has(why, "another process"), "and not the one another process's endpoint names");
    if (fd >= 0) close(fd);
    close(done[1]);
    int status = 0;
    if (child > 0) waitpid(child, &status, 0);  // never waitpid(-1): a failed fork has no child to wait for
    close(done[0]);
    close(ready[0]);
  }
#endif
  Check(!PeerAccepted(std::nullopt, me, 7, &why) && Has(why, "does not say"), "an unknown peer");
  Check(!PeerAccepted(Peer{me + 1, 7}, me, 7, &why) && Has(why, "another user"), "another user's program");
  Check(!PeerAccepted(Peer{me + 1, 0}, me, 7, &why), "another user's, without a process id");
  Check(!PeerAccepted(Peer{me, 8}, me, 7, &why) && Has(why, "another process"), "another process than the endpoint's");
  Check(PeerAccepted(Peer{me, 7}, me, 7, &why) && PeerAccepted(Peer{me, 0}, me, 7, &why) && PeerAccepted(Peer{me, 8}, me, 0, &why),
        "the same, or nothing to compare");

  Check(SocketAccepts(socket_path), "a listening socket accepts");
  close(listener);
  Check(!SocketAccepts(socket_path), "a socket nothing listens on refuses");
  Check(!SocketAccepts(run + "/gone.sock"), "a socket that is not there");
  int error = 0;
  Check(ConnectUnix("/" + std::string(200, 'a'), &error) < 0 && error != 0, "a path too long for a socket");
}

void Running() {
  g_section = "instances";
  Folder root;
  const unsigned long me = geteuid();
  const std::string run = root.path + "/run";
  Instances none = ListInstances(run, me);
  Check(none.alive.empty() && none.skipped.empty() && none.error.empty(), "no run folder: nothing, and no error");
  MakeFolder(run);

  const long mine = getpid();
  const long parent = getppid();
  const long dead = DeadPid();
  const auto entry = [&run](long pid, const std::string& data, mode_t mode = 0600) {
    Instance instance{pid, data, "com.crescentbrowser.macos.dev", "dev"};
    Write(run + "/" + std::to_string(pid) + ".json", SerializeInstance(instance), mode);
  };
  entry(mine, "/tmp/live");
  const int listener = Listen(run + "/" + std::to_string(mine) + ".sock");
  Check(listener >= 0, "listening");
  entry(dead, "/tmp/dead");
  const int dead_listener = Listen(run + "/" + std::to_string(dead) + ".sock");
  entry(parent, "/tmp/refusing");  // its process is there, its socket is not listening
  close(Listen(run + "/" + std::to_string(parent) + ".sock"));
  Write(run + "/notes.json", "{}");
  Write(run + "/12x.json", "{}");

  Instances found = ListInstances(run, me);
  Check(found.error.empty() && found.alive.size() == 1 && found.alive[0].pid == mine && found.alive[0].user_data_dir == "/tmp/live" &&
            found.alive[0].bundle_id == "com.crescentbrowser.macos.dev" && found.alive[0].channel == "dev",
        "only the live one is listed: " + std::to_string(found.alive.size()));
  Check(found.skipped.empty(), "a stale entry is not a complaint");

  entry(mine, "/tmp/live", 0644);
  found = ListInstances(run, me);
  Check(found.alive.empty() && found.skipped.size() == 1, "a file others can read is not believed");
  chmod((run + "/" + std::to_string(mine) + ".json").c_str(), 0600);
  Write(run + "/" + std::to_string(mine) + ".json", SerializeInstance({parent, "/tmp/other", "", ""}));
  found = ListInstances(run, me);
  Check(found.alive.empty() && found.skipped.size() == 1, "a file that names another process is not believed");
  entry(mine, "/tmp/live");
  chmod((run + "/" + std::to_string(mine) + ".sock").c_str(), 0666);
  found = ListInstances(run, me);
  Check(found.alive.empty() && found.skipped.size() == 1, "a socket others can use is not believed");
  chmod((run + "/" + std::to_string(mine) + ".sock").c_str(), 0600);

  unlink((run + "/" + std::to_string(mine) + ".json").c_str());
  Check(mkfifo((run + "/" + std::to_string(mine) + ".json").c_str(), 0600) == 0, "a pipe");
  alarm(10);
  found = ListInstances(run, me);
  alarm(0);
  Check(found.alive.empty() && found.skipped.size() == 1 && Has(found.skipped[0].why, "not a file"), "a pipe as <pid>.json is refused at once");
  unlink((run + "/" + std::to_string(mine) + ".json").c_str());
  entry(mine, "/tmp/live");

  // An entry is read from the run folder that was checked, whatever takes its place afterwards.
  {
    const std::string other = root.path + "/other-run";
    MakeFolder(other);
    Write(other + "/" + std::to_string(mine) + ".json", SerializeInstance({mine, "/tmp/swapped", "", ""}));
    bool swapped = false;
    const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
      if (op == "open" && at == run + "/" + std::to_string(mine) + ".json" && !swapped) {
        swapped = rename(run.c_str(), (run + ".real").c_str()) == 0 && rename(other.c_str(), run.c_str()) == 0;
      }
      return 0;
    };
    Instances during;
    {
      const crescent::fs::ScopedFaults faults(&hook);
      during = ListInstances(run, me);
    }
    Check(swapped, "the run folder was swapped");
    for (const Instance& instance : during.alive) Check(instance.user_data_dir != "/tmp/swapped", "nothing of the folder that was not checked");
    Check(during.skipped.empty(), "and no complaint about it");
    rename(run.c_str(), other.c_str());
    rename((run + ".real").c_str(), run.c_str());
  }

  Check(!ListInstances(run, me + 1).error.empty() && ListInstances(run, me + 1).alive.empty(), "another owner's run folder");
  chmod(run.c_str(), 0755);
  found = ListInstances(run, me);
  Check(!found.error.empty() && found.alive.empty(), "a run folder others can use");
  chmod(run.c_str(), 0700);
  Check(symlink(run.c_str(), (root.path + "/run-link").c_str()) == 0, "linked");
  Check(!ListInstances(root.path + "/run-link", me).error.empty(), "a link to a run folder");
  close(listener);
  close(dead_listener);
}

void Targets() {
  g_section = "targets";
  TargetInputs all;
  all.option_user_data_dir = "/data/option";
  all.env_user_data_dir = "/data/env";
  all.env_endpoint = "/data/named/Crescent Control/endpoint.json";
  all.home = "/h";
  all.bundle_product_dir = "Crescent Dev";

  Target target = ChooseTarget(all);
  Check(target.source == TargetSource::kOption && target.endpoint_path == "/data/option/Crescent Control/endpoint.json", "--user-data-dir comes first");
  all.option_user_data_dir.reset();
  target = ChooseTarget(all);
  Check(target.source == TargetSource::kEnvDataDir && target.user_data_dir == "/data/env", "then CRESCENT_USER_DATA_DIR");
  all.env_user_data_dir.reset();
  target = ChooseTarget(all);
  Check(target.source == TargetSource::kEnvEndpoint && target.endpoint_path == "/data/named/Crescent Control/endpoint.json", "then CRESCENT_CONTROL_ENDPOINT");
  all.env_endpoint.reset();
  target = ChooseTarget(all);
  Check(target.source == TargetSource::kBundle && target.user_data_dir == "/h/Library/Application Support/Crescent Dev", "then the app's data folder");
  all.bundle_product_dir.clear();
  target = ChooseTarget(all);
  Check(target.source == TargetSource::kNone && target.endpoint_path.empty() && target.error.empty(), "and no guess after that");

  // A value that is set and cannot be used stops there: the next rule would reach a browser the caller did not mean.
  for (const char* value : {"", "relative/folder", "~/data"}) {
    const std::string bad = value;
    TargetInputs inputs;
    inputs.home = "/h";
    inputs.bundle_product_dir = "Crescent";
    inputs.option_user_data_dir = bad;
    Target stopped = ChooseTarget(inputs);
    Check(!stopped.error.empty() && stopped.endpoint_path.empty(), "--user-data-dir \"" + bad + "\" is an error");
    inputs.option_user_data_dir.reset();
    inputs.env_user_data_dir = bad;
    stopped = ChooseTarget(inputs);
    Check(!stopped.error.empty() && stopped.endpoint_path.empty(), "CRESCENT_USER_DATA_DIR \"" + bad + "\" is an error");
    inputs.env_user_data_dir.reset();
    inputs.env_endpoint = bad;
    stopped = ChooseTarget(inputs);
    Check(!stopped.error.empty() && stopped.endpoint_path.empty(), "CRESCENT_CONTROL_ENDPOINT \"" + bad + "\" is an error");
  }

  // The release's folder belongs to the release alone.
  {
    TargetInputs inputs;
    inputs.home = "/h";
    inputs.bundle_product_dir = "Crescent";
    inputs.bundle_id = "com.crescentbrowser.macos";
    Target chosen = ChooseTarget(inputs);
    Check(chosen.unusable.empty() && chosen.user_data_dir == "/h/Library/Application Support/Crescent", "the release's own folder");
    for (const char* id : {"com.crescentbrowser.macos.dev", "com.crescentbrowser.macos.qa", "org.chromium.Chromium", "com.crescentbrowser.macos2", ""}) {
      inputs.bundle_id = id;
      chosen = ChooseTarget(inputs);
      Check(chosen.source == TargetSource::kBundle && chosen.endpoint_path.empty() && chosen.user_data_dir.empty() && chosen.error.empty() &&
                Has(chosen.unusable, "not a Crescent release"),
            std::string("not for another app: ") + id);
    }
    inputs.option_user_data_dir = "/data/mine";
    chosen = ChooseTarget(inputs);
    Check(chosen.unusable.empty() && chosen.user_data_dir == "/data/mine", "a folder that is named is still used");
    inputs.option_user_data_dir.reset();
    inputs.bundle_product_dir = "Crescent Dev";
    inputs.bundle_id = "com.crescentbrowser.macos.dev";
    Check(ChooseTarget(inputs).unusable.empty(), "another folder's name is not held to it");
  }

  CheckEq(BundleDataDir("/h/", "Crescent QA two"), "/h/Library/Application Support/Crescent QA two", "a QA copy");
  CheckEq(BundleDataDir("", "Crescent"), "", "no home");
  CheckEq(BundleDataDir("relative", "Crescent"), "", "a relative home");
  for (const char* bad : {"", "/abs", "..", "a/../b", "a//b", "."}) CheckEq(BundleDataDir("/h", bad), "", std::string("not a folder name: ") + bad);
}

// ---- The browser's side: its rules (server.h) ----

void ServerLines() {
  g_section = "server lines";
  std::string line;
  LineBuffer buffer;
  Check(buffer.Next(&line) == LineBuffer::Take::kNone, "nothing yet");
  buffer.Append("ab");
  Check(buffer.Next(&line) == LineBuffer::Take::kNone, "a line without its newline is not handed out");
  buffer.Append("c\nde\nf");
  Check(buffer.Next(&line) == LineBuffer::Take::kLine && line == "abc", "the first line, joined");
  Check(buffer.Next(&line) == LineBuffer::Take::kLine && line == "de", "the second");
  Check(buffer.Next(&line) == LineBuffer::Take::kNone, "what follows the last newline waits");

  LineBuffer small(8);
  small.Append("12345678\n");
  Check(small.Next(&line) == LineBuffer::Take::kLine && line == "12345678", "a line at the limit");
  small.Append("123456789\n");
  Check(small.Next(&line) == LineBuffer::Take::kTooLong, "a line over it, newline and all");
  small.Append("x\n");
  Check(small.Next(&line) == LineBuffer::Take::kTooLong, "and nothing is read after it");
  LineBuffer unending(8);
  unending.Append("123456789");
  Check(unending.Next(&line) == LineBuffer::Take::kTooLong, "over the limit before any newline");

  LineBuffer whole;
  whole.Append(std::string(kMaxRequestLine, 'a') + "\n");
  Check(whole.Next(&line) == LineBuffer::Take::kLine && line.size() == kMaxRequestLine, "1 MiB is a line");
  LineBuffer over;
  over.Append(std::string(kMaxRequestLine + 1, 'a'));
  Check(over.Next(&line) == LineBuffer::Take::kTooLong, "one byte more is not");
}

void WrongTokens() {
  g_section = "wrong tokens";
  Check(kWrongTokenLimit == 5 && kWrongTokenClosedMs == 30000 && kMaxConnections == 8, "the design's numbers");
  TokenThrottle throttle;
  int64_t now = 1000;
  for (int i = 0; i < 4; ++i) Check(!throttle.Wrong(7, now), "four wrong tokens close nothing");
  Check(throttle.ClosedFor(now) == 0, "open");
  Check(throttle.Wrong(7, now), "the fifth closes");
  Check(throttle.ClosedFor(now) == 30000 && throttle.ClosedFor(now + 29999) == 1 && throttle.ClosedFor(now + 30000) == 0, "for 30 seconds");
  now += 30000;
  for (int i = 0; i < 4; ++i) Check(!throttle.Wrong(7, now), "the count starts again after it");

  TokenThrottle right;
  for (int i = 0; i < 4; ++i) right.Wrong(7, now);
  right.Right(7);
  Check(!right.Wrong(7, now), "the right token starts the count again");

  TokenThrottle many;
  for (int i = 0; i < 4; ++i) Check(!many.Wrong(1, now) && !many.Wrong(2, now), "two processes are counted apart");
  Check(many.Wrong(2, now), "each on its own");
}

void Hellos() {
  g_section = "server hello";
  const std::string token = "Tok-en_0123456789";
  const auto hello = [](const std::string& given) {
    Hello out;
    out.token = given;
    out.client_name = "crescent";
    out.client_version = "0.2.0";
    std::string line;
    Serialize(out, &line);
    return line;
  };
  HelloVerdict good = ReadHello(hello(token), token);
  Check(good.kind == HelloVerdict::Kind::kAccept && good.hello.client_name == "crescent", "the right token");
  Check(ReadHello(hello(token + "x"), token).kind == HelloVerdict::Kind::kWrongToken, "a longer token");
  Check(ReadHello(hello("tok-en_0123456789"), token).kind == HelloVerdict::Kind::kWrongToken, "one letter off");
  Check(ReadHello(hello(""), token).kind == HelloVerdict::Kind::kWrongToken, "an empty token");
  Check(ReadHello(hello(""), "").kind == HelloVerdict::Kind::kWrongToken, "no token at all matches nothing");
  const auto refused = [&token](const std::string& line, const char* code) {
    const HelloVerdict verdict = ReadHello(line, token);
    Check(verdict.kind == HelloVerdict::Kind::kRefuse && verdict.error.code == code, "refused with " + std::string(code) + ": " + line);
  };
  refused("hello", "bad_request");
  refused(R"({"v":1,"hello":{}})", "bad_request");
  refused(R"({"v":1,"id":"1","verb":"status"})", "bad_request");
  refused(R"({"v":2,"hello":{"token":"Tok-en_0123456789"}})", "version_mismatch");
}

void RequestLines() {
  g_section = "server request";
  const RequestLine good = ReadRequest(R"({"v":1,"id":"9","verb":"status"})");
  Check(good.request && good.request->verb == "status" && good.id == "9", "a request");
  const RequestLine bad = ReadRequest(R"({"v":1,"id":"9","verb":5})");
  Check(!bad.request && bad.id == "9" && bad.error.code == "bad_request", "a refusal carries the id");
  const RequestLine version = ReadRequest(R"({"v":2,"id":"9","verb":"status"})");
  Check(!version.request && version.id == "9" && version.error.code == "version_mismatch", "another version too");
  Check(ReadRequest("{").id.empty() && ReadRequest("{").error.code == "bad_request", "not JSON: there is no id");
  Check(ReadRequest(R"({"v":1,"id":")" + std::string(65, 'a') + R"(","verb":"status"})").id.empty(), "an id that is too long is not echoed");

  Reply reply;
  reply.id = "3";
  reply.ok = true;
  reply.data = Object({{"a", 1}});
  std::string code = "x";
  CheckEq(ReplyLine(reply, &code), R"({"v":1,"id":"3","ok":true,"data":{"a":1}})", "a reply");
  Check(code.empty(), "with no error code");
  reply.data = Json(std::string(kMaxReplyLine, 'a'));
  const std::string huge = ReplyLine(reply, &code);
  Check(code == "too_large" && huge.size() < 200 && Has(huge, "\"id\":\"3\",\"ok\":false") && Has(huge, "too_large"), "over 32 MiB: a refusal with the id");
}

void Targeting() {
  g_section = "server profile";
  const std::vector<ProfileFacts> profiles = {
      {"Default", "Personal", true, false}, {"Profile 1", "Work", true, true}, {"Profile 2", "Twin", false, false},
      {"Profile 3", "Twin", true, false},   {"Profile 4", "Default", true, false}, {"Profile 5", "Shut", false, false},
  };
  Check(ChooseProfile(std::nullopt, profiles).dir == "Profile 1", "none named: the active one");
  Check(ChooseProfile("Default", profiles).dir == "Default", "a directory wins over a name");
  Check(ChooseProfile("Work", profiles).dir == "Profile 1", "by name");
  Check(ChooseProfile("Profile 3", profiles).dir == "Profile 3", "by directory");
  const ProfileChoice twin = ChooseProfile("Twin", profiles);
  Check(twin.error && twin.error->code == "ambiguous" && twin.error->candidates.items().size() == 2 && twin.dir.empty(), "a name of two");
  const ProfileChoice none = ChooseProfile("work", profiles);
  Check(none.error && none.error->code == "not_found", "a name is matched as written");
  Check(ChooseProfile("", profiles).error.has_value(), "an empty name is no Profile");
  const ProfileChoice shut = ChooseProfile("Shut", profiles);
  Check(shut.error && shut.error->code == "profile_not_open" && shut.dir.empty(), "a Profile that is not loaded");
  const std::vector<ProfileFacts> idle = {{"Default", "Personal", true, false}, {"Profile 1", "Work", false, true}};
  Check(ChooseProfile(std::nullopt, idle).dir.empty() && !ChooseProfile(std::nullopt, idle).error, "no window: no target and no error");

  const std::vector<WindowFacts> windows = {{"Profile 9", true, true, "1"}, {"Profile 8", false, false, "2"}, {"Profile 1", true, false, "3"}, {"Default", true, false, "4"}};
  CheckEq(FrontProfile(windows), "Profile 1", "the first normal window that is not private");
  const std::vector<WindowFacts> hidden = {{"Default", true, true, "5"}};
  Check(FrontProfile(hidden).empty(), "never a private window");

  g_section = "server window";
  const std::vector<WindowFacts> open = {{"Default", true, true, "7"},    {"Default", false, false, "8"}, {"Profile 1", true, false, "9"},
                                         {"Default", true, false, "10"}, {"Default", true, false, "11"}};
  const auto window = [&open](std::optional<std::string> wanted, bool named, const std::string& dir) { return ChooseWindow(wanted, named, dir, open); };
  CheckEq(window(std::nullopt, false, "Default").id, "10", "none named: the Profile's front normal window, never a private one");
  CheckEq(window("11", false, "Default").id, "11", "by its number");
  Check(window("9", false, "Default").id == "9" && window("9", false, "Default").profile_dir == "Profile 1", "the number says the Profile when none is named");
  Check(window("9", true, "Default").error && window("9", true, "Default").error->code == "not_found", "not a window of the Profile that is named");
  Check(window("7", false, "Default").error && window("7", false, "Default").error->code == "private_window", "a private window, by number");
  Check(window("8", false, "Default").error && window("8", false, "Default").error->code == "no_window", "not a browser window");
  Check(window("12", false, "Default").error && window("12", false, "Default").error->code == "no_window", "no such window");
  Check(window(std::nullopt, true, "Profile 2").error && window(std::nullopt, true, "Profile 2").error->code == "no_window", "a Profile without a window");
  Check(window(std::nullopt, false, "").error && window(std::nullopt, false, "").error->code == "no_window", "no Profile at all");
}

void Dispatch() {
  g_section = "server dispatch";
  const std::vector<ProfileFacts> profiles = {{"Default", "Personal", true, true}};
  struct Checked {
    std::optional<Error> error;
    std::string capability;
  };
  const auto check = [&profiles](const std::string& verb, const Json& args, std::optional<std::string> profile = std::nullopt) {
    Request request;
    request.id = "1";
    request.verb = verb;
    request.args = args;
    request.profile = std::move(profile);
    std::string dir = "x";
    Checked checked;
    checked.capability = "x";
    checked.error = CheckRequest(request, profiles, &dir, &checked.capability);
    if (!checked.error) Check(dir == "Default", "the target of " + verb);
    if (checked.error) Check(checked.capability.empty(), "no capability for a refusal of " + verb);
    return checked;
  };
  const auto code = [](const Checked& checked) { return checked.error ? checked.error->code : std::string(); };
  CheckEq(check("status", Json::MakeObject()).capability, "status", "status needs status");
  CheckEq(check("commands.list", Json::MakeObject()).capability, "status", "commands list");
  CheckEq(check("config.reload", Json::MakeObject()).capability, "config.reload", "config reload");
  CheckEq(code(check("no.such", Json::MakeObject())), "unknown_verb", "a word that is no verb");
  CheckEq(code(check("status", Object({{"extra", true}}))), "bad_args", "an argument it does not take");
  CheckEq(code(check("tabs.close", Object({{"extra", true}}))), "bad_args", "the arguments before the grant");
  CheckEq(code(check("status", Json::MakeObject(), "Nobody")), "not_found", "a Profile that is not there");
  const Checked moves = check("back", Json::MakeObject());
  Check(code(moves) == "unsupported" && moves.capability.empty(), "nobody is asked to allow what has no handler");
  const Checked later = check("open", Object({{"url", "https://example.com"}}));
  Check(code(later) == "unsupported" && Has(later.error->message, "PR 4.7"), "a granted verb with no handler yet");

  // commands run: the command's class decides.
  const Checked safe = check("commands.run", Object({{"id", "tab.new"}}));
  Check(ClassOf("tab.new") == CommandClass::kSafe && !safe.error && safe.capability == "commands.safe", "a safe command needs commands.safe");
  const Checked asks = check("commands.run", Object({{"id", "window.close"}}));
  Check(ClassOf("window.close") == CommandClass::kAsk && !asks.error && asks.capability == "commands.all", "an ask command needs commands.all");
  const Checked never = check("commands.run", Object({{"id", "app.quit"}}));
  Check(ClassOf("app.quit") == CommandClass::kNever && code(never) == "never_allowed" && Has(never.error->message, "app.quit"), "a never command");
  CheckEq(code(check("commands.run", Object({{"id", "no.such.command"}}))), "unknown_command", "no such command");
  CheckEq(code(check("commands.run", Json::MakeObject())), "bad_args", "without an id");
  CheckEq(code(check("commands.run", Object({{"id", 3}}))), "bad_args", "an id that is no string");
  for (const CommandClassEntry& entry : CommandClasses()) {
    const Checked one = check("commands.run", Object({{"id", std::string(entry.id).c_str()}}));
    const std::string want = entry.command_class == CommandClass::kSafe ? "commands.safe" : entry.command_class == CommandClass::kAsk ? "commands.all" : "";
    Check(one.capability == want && code(one) == (want.empty() ? "never_allowed" : ""), std::string(entry.id) + ": run by its class");
  }

  // Every verb of the table: a capability, and either a handler or the PR that brings one.
  for (const Verb& verb : Verbs()) {
    const std::string name(verb.name);
    Check(FindCapability(verb.capability) != nullptr, name + " has a capability");
    const bool answered = BrowserAnswers(name);
    const std::set<std::string> built = {"status",    "log",         "config.reload", "commands.list", "commands.run", "tabs.list",
                                         "spaces.list", "pins.list", "folders.list",  "tabs.open",     "tabs.close",   "tabs.archive",
                                         "tabs.mute", "spaces.new",  "spaces.switch", "tabs.move",    "pins.add",     "pin",
                                         "pins.move", "folders.new", "folders.move"};
    Check(answered == built.contains(name), name + ": answered");
    if (name == "instances") {
      Check(NotBuiltYet(verb).code == "unsupported" && !ArrivesInPr(name), "instances is the tool's");
    } else {
      Check(answered != ArrivesInPr(name).has_value(), name + " is answered or has its PR");
    }
  }

  const Verb& run = *FindVerb("commands.run");
  const auto refusal = [&run](GrantRefusal why, const std::string& prompt, const std::string& says) {
    const Error error = GrantError(run, "commands.all", why);
    Check(error.code == "grant_required" && error.grant == "commands.all" && error.prompt == prompt && Has(error.message, says) &&
              Has(error.message, "commands run") && Has(error.message, "commands.all"),
          "grant_required, " + prompt + ": " + error.message);
  };
  refusal(GrantRefusal::kShown, "shown", "asking you now");
  refusal(GrantRefusal::kQueued, "queued", "waits behind");
  refusal(GrantRefusal::kTimedOut, "timed_out", "nobody answered");
  refusal(GrantRefusal::kNotRead, "timed_out", "could not read in time");
  refusal(GrantRefusal::kDenied, "denied", "Not now");
  refusal(GrantRefusal::kResting, "denied", "ten minutes");
  refusal(GrantRefusal::kFull, "blocked", "three more");
  refusal(GrantRefusal::kNoWindow, "blocked", "no normal window");

  Check(!RunError(RunOutcome::kRan, "tab.new"), "a command that ran");
  CheckEq(RunError(RunOutcome::kNoWindow, "tab.new")->code, "no_window", "the window went");
  CheckEq(RunError(RunOutcome::kNotRunnable, "tab.new")->code, "command_not_runnable", "no way to run it");
  CheckEq(RunError(RunOutcome::kDisabled, "tab.new")->code, "command_disabled", "not available now");
  std::string ran;
  Check(WriteJson(CommandRunData("tab.new", "7", "Default"), &ran), "the answer is written");
  CheckEq(ran, R"({"id":"tab.new","window":"7","profile":"Default"})", "what commands run answers");

  Check(VerdictFor("") == "ok" && VerdictFor("grant_required") == "denied" && VerdictFor("never_allowed") == "denied" && VerdictFor("bad_args") == "error",
        "the log's verdicts");
}

void Answers() {
  g_section = "server answers";
  const Json data = CommandsListData();
  const Json* commands = data.Get("commands");
  Check(commands && commands->items().size() == crescent::config::Commands().size(), "every command");
  std::set<std::string> classes;
  for (const Json& item : commands->items()) {
    const std::string id = item.Get("id")->as_string();
    const std::string command_class = item.Get("class")->as_string();
    classes.insert(command_class);
    const std::optional<CommandClass> want = ClassOf(id);
    Check(command_class == (want == CommandClass::kSafe ? "safe" : want == CommandClass::kAsk ? "ask" : "never"), "the class of " + id);
    Check(!item.Get("name")->as_string().empty(), "the name of " + id);
  }
  Check(classes.size() == 3, "all three classes are there");

  const std::vector<ProfileFacts> profiles = {{"Default", "Personal", true, true}, {"Profile 1", "Work", false, false}};
  std::string status;
  Check(WriteJson(StatusData("0.2.0", profiles), &status), "status is written");
  CheckEq(status,
          R"({"browser":"0.2.0","protocol":{"min":1,"max":1},"profiles":[{"dir":"Default","name":"Personal","active":true,"loaded":true},)"
          R"({"dir":"Profile 1","name":"Work","active":false,"loaded":false}]})",
          "status");

  crescent::config::FileStatus loaded;
  loaded.name = "settings.toml";
  loaded.state = crescent::config::FileState::kOk;
  crescent::config::FileStatus broken;
  broken.name = "links.toml";
  broken.state = crescent::config::FileState::kError;
  broken.error.line = 3;
  broken.error.column = 4;
  broken.error.message = "expected a value";
  broken.warnings = {"a warning"};
  broken.more_warnings = 2;
  std::vector<crescent::config::FileStatus> files = {loaded};
  std::string out;
  Check(WriteJson(ReloadData("/tmp/x", "", files, crescent::config::SummarizeStatus(files)), &out), "a reload is written");
  Check(Has(out, "\"folder\":\"/tmp/x\",\"ok\":true") && Has(out, "\"name\":\"settings.toml\",\"state\":\"ok\""), "all loaded: " + out);
  Check(WriteJson(ReloadData("/tmp/x", "it cannot be read", files, crescent::config::SummarizeStatus(files)), &out), "a folder error");
  Check(Has(out, "\"ok\":false") && Has(out, "it cannot be read"), "a folder error is not ok, whatever its files: " + out);
  files.push_back(broken);
  Check(WriteJson(ReloadData("/tmp/x", "", files, crescent::config::SummarizeStatus(files)), &out), "with a problem");
  Check(Has(out, "\"ok\":false") && Has(out, "line 3, column 4: expected a value") && Has(out, "a warning") && Has(out, "\"moreWarnings\":2"), "it says what: " + out);
  Check(WriteJson(ReloadData("", "there is no home folder", {}, {}), &out), "no folder");
  Check(Has(out, "\"ok\":false") && Has(out, "there is no home folder"), "it says why: " + out);

  CheckEq(ChannelFor("com.crescentbrowser.macos"), "release", "the release");
  CheckEq(ChannelFor("com.crescentbrowser.macos.dev"), "dev", "a development build");
  CheckEq(ChannelFor("com.crescentbrowser.macos.qa"), "qa", "QA");
  CheckEq(ChannelFor("com.crescentbrowser.macos.qa.run7"), "qa", "a QA run");
  CheckEq(ChannelFor("com.crescentbrowser.macos.qax"), "", "not QA");
  CheckEq(ChannelFor("org.chromium.Chromium"), "", "another app");
}

// ---- The browser's side: its files (server_files.h) ----

mode_t ModeOf(const std::string& path) {
  struct stat info {};
  return lstat(path.c_str(), &info) == 0 ? info.st_mode & 07777 : 0;
}
bool Exists(const std::string& path) {
  struct stat info {};
  return lstat(path.c_str(), &info) == 0;
}

void ServerFiles() {
  g_section = "server files";
  Folder root;
  const unsigned long me = geteuid();
  std::string why;
  const std::string data = root.path + "/data";
  MakeFolder(data);
  ControlPaths paths;
  paths.run_dir = root.path + "/run";
  paths.user_data_dir = data;
  paths.pid = getpid();
  CheckEq(paths.SocketPath(), paths.run_dir + "/" + std::to_string(getpid()) + ".sock", "the socket");
  CheckEq(paths.InstancePath(), paths.run_dir + "/" + std::to_string(getpid()) + ".json", "the instance file");
  CheckEq(paths.EndpointPath(), data + "/Crescent Control/endpoint.json", "the endpoint");

  // The folders are made 0700 whatever the umask, and a link or a wider mode is refused.
  const mode_t before = umask(0277);
  Check(PrepareControlFiles(paths, me, &why), "prepared: " + why);
  umask(before);
  Check(ModeOf(paths.run_dir) == 0700 && ModeOf(paths.ControlFolder()) == 0700, "both folders 0700");
  Check(!PrepareControlFiles(paths, me + 1, &why) && Has(why, "another user"), "another user's folder: " + why);
  chmod(paths.run_dir.c_str(), 0755);
  Check(!PrepareControlFiles(paths, me, &why), "a run folder others can read");
  chmod(paths.run_dir.c_str(), 0700);
  chmod(paths.ControlFolder().c_str(), 0750);
  Check(!PrepareControlFiles(paths, me, &why), "a control folder others can read");
  chmod(paths.ControlFolder().c_str(), 0700);

  const std::string elsewhere = root.path + "/elsewhere";
  MakeFolder(elsewhere);
  ControlPaths linked = paths;
  linked.run_dir = root.path + "/run-link";
  Check(symlink(elsewhere.c_str(), linked.run_dir.c_str()) == 0, "a link was made");
  Check(!PrepareControlFiles(linked, me, &why) && Has(why, "link"), "a run folder that is a link: " + why);
  linked = paths;
  linked.user_data_dir = root.path + "/data2";
  MakeFolder(linked.user_data_dir);
  Check(symlink(elsewhere.c_str(), linked.ControlFolder().c_str()) == 0, "a link was made");
  Check(!PrepareControlFiles(linked, me, &why) && Has(why, "link"), "a control folder that is a link: " + why);

  ControlPaths deep = paths;
  deep.run_dir = root.path + "/" + std::string(100, 'r');
  Check(!PrepareControlFiles(deep, me, &why) && Has(why, "too long"), "a socket path no Unix socket can have: " + why);
  ControlPaths deep_data = paths;
  deep_data.user_data_dir = root.path + "/" + std::string(150, 'd');
  MakeFolder(deep_data.user_data_dir);
  Check(PrepareControlFiles(deep_data, me, &why), "a long data folder does not matter, the socket is not in it: " + why);

  // Writing: whole, 0600, over a link and not through it.
  const std::string target = root.path + "/target";
  Write(target, "keep");
  Check(symlink(target.c_str(), (root.path + "/over").c_str()) == 0, "a link was made");
  const mode_t open_umask = umask(0277);
  Check(WritePrivateFile(root.path + "/over", "new", &why), "written: " + why);
  umask(open_umask);
  Check(ReadFile(root.path + "/over") == "new" && ReadFile(target) == "keep" && ModeOf(root.path + "/over") == 0600, "the link was replaced, mode 0600");
  Write(root.path + "/over.tmp-" + std::to_string(getpid()), "left");
  Check(WritePrivateFile(root.path + "/over", "newer", &why) && ReadFile(root.path + "/over") == "newer", "a temporary file left behind is no obstacle: " + why);
  Check(!Exists(root.path + "/over.tmp-" + std::to_string(getpid())), "and none stays");
  MakeFolder(root.path + "/in-the-way");
  Check(!WritePrivateFile(root.path + "/in-the-way", "x", &why) && !Exists(root.path + "/in-the-way.tmp-" + std::to_string(getpid())), "a write that fails leaves nothing");

  // Publishing: what is written is what the tool reads.
  const int listener = Listen(paths.SocketPath());
  Check(listener >= 0, "listening");
  const Instance instance{paths.pid, paths.user_data_dir, "com.crescentbrowser.macos.dev", "dev"};
  const Endpoint endpoint{1, paths.pid, paths.SocketPath(), "the-token", {1, 1}, "0.2.0", "2026-12-13T09:14:02Z"};
  Check(PublishControlFiles(paths, instance, endpoint, &why), "published: " + why);
  Check(ModeOf(paths.InstancePath()) == 0600 && ModeOf(paths.EndpointPath()) == 0600, "both 0600");
  const EndpointResult read = ReadEndpoint(paths.EndpointPath(), me);
  Check(read.outcome == EndpointOutcome::kFound && read.endpoint.token == "the-token" && read.endpoint.pid == paths.pid, "the tool finds it: " + read.why);
  const Instances found = ListInstances(paths.run_dir, me);
  Check(found.alive.size() == 1 && found.alive[0].user_data_dir == data && found.alive[0].channel == "dev", "and lists it");
  Check(!Has(ReadFile(paths.InstancePath()), "the-token"), "the instance file has no token");

  // Removing takes what is this process's own and nothing else.
  RemoveControlFiles(paths, me, "another-token");
  Check(!Exists(paths.SocketPath()) && !Exists(paths.InstancePath()) && Exists(paths.EndpointPath()), "an endpoint with another token stays");
  RemoveControlFiles(paths, me, "the-token");
  Check(!Exists(paths.EndpointPath()), "its own goes");
  close(listener);

  const auto endpoint_of = [&](long pid) {
    Endpoint other = endpoint;
    other.pid = pid;
    Write(paths.EndpointPath(), SerializeEndpoint(other));
  };
  const long dead = DeadPid();
  endpoint_of(dead);
  Check(PrepareControlFiles(paths, me, &why), "a dead process's endpoint.json is no obstacle: " + why);
  RemoveControlFiles(paths, me, "");
  Check(Exists(paths.EndpointPath()), "it is not this process's to remove");
  Check(PublishControlFiles(paths, instance, endpoint, &why) && Has(ReadFile(paths.EndpointPath()), "\"pid\":" + std::to_string(paths.pid) + ","), "and is replaced");
  RemoveControlFiles(paths, me, "");
  Check(!Exists(paths.EndpointPath()), "without a token the pid is enough");

  // A process id that was used again, as after a restart of the computer: the old file names a process that is there and listens nowhere.
  const long parent = getppid();
  endpoint_of(parent);
  Check(PrepareControlFiles(paths, me, &why), "a live process's endpoint.json is no obstacle either: " + why);
  RemoveControlFiles(paths, me, "the-token");
  Check(Exists(paths.EndpointPath()), "it is not this process's to remove");
  Check(PublishControlFiles(paths, instance, endpoint, &why) && Has(ReadFile(paths.EndpointPath()), "\"pid\":" + std::to_string(paths.pid) + ","), "and is replaced");
  Write(paths.EndpointPath(), "garbage");
  Check(PrepareControlFiles(paths, me, &why), "a file that names nobody is no obstacle: " + why);

  // A file left under this process's id is removed before the socket is made.
  Write(paths.SocketPath(), "stale");
  Write(paths.InstancePath(), "stale");
  Check(PrepareControlFiles(paths, me, &why) && !Exists(paths.SocketPath()) && !Exists(paths.InstancePath()), "stale files of this id go: " + why);
}

// What a browser that did not quit cleanly left behind, looked at by the next one of the same data folder.
void StaleFiles() {
  g_section = "stale files";
  Folder root;
  const unsigned long me = geteuid();
  const std::string data = root.path + "/data";
  const std::string other_data = root.path + "/other-data";
  MakeFolder(data);
  MakeFolder(other_data);
  ControlPaths paths;
  paths.run_dir = root.path + "/run";
  paths.user_data_dir = data;
  paths.pid = getpid();

  RemoveStaleControlFiles(paths, me);
  Check(!Exists(paths.run_dir) && !Exists(paths.ControlFolder()), "nothing there: nothing is made");
  MakeFolder(paths.run_dir);
  MakeFolder(paths.ControlFolder());

  const long dead = DeadPid();
  const long parent = getppid();  // there, and listening nowhere
  const auto socket_of = [&paths](long pid) { return paths.run_dir + "/" + std::to_string(pid) + ".sock"; };
  const auto json_of = [&paths](long pid) { return paths.run_dir + "/" + std::to_string(pid) + ".json"; };
  // endpoint.json of `pid`, its socket that nothing listens on, and <pid>.json naming `owner` (none when empty).
  const auto left = [&](long pid, const std::string& owner) {
    Write(paths.EndpointPath(), SerializeEndpoint({1, pid, socket_of(pid), "old", {1, 1}, "0.1.0", "2026-01-01T00:00:00Z"}));
    const int fd = Listen(socket_of(pid));
    Check(fd >= 0, "a socket was made");
    close(fd);
    unlink(json_of(pid).c_str());
    if (!owner.empty()) Write(json_of(pid), SerializeInstance({pid, owner, "", "dev"}));
  };
  const auto all_gone = [&](long pid) { return !Exists(paths.EndpointPath()) && !Exists(socket_of(pid)) && !Exists(json_of(pid)); };

  left(dead, data);
  RemoveStaleControlFiles(paths, me);
  Check(all_gone(dead), "a dead process's three files go");
  left(parent, data);
  RemoveStaleControlFiles(paths, me);
  Check(all_gone(parent), "and those of a live one that listens nowhere");
  left(dead, "");
  RemoveStaleControlFiles(paths, me);
  Check(!Exists(paths.EndpointPath()) && Exists(socket_of(dead)) && !Exists(json_of(dead)), "without <pid>.json only endpoint.json goes: the socket may be another's, just bound");
  Check(symlink(data.c_str(), (root.path + "/data-link").c_str()) == 0, "linked");
  left(dead, root.path + "/data-link");
  RemoveStaleControlFiles(paths, me);
  Check(all_gone(dead), "<pid>.json naming this data folder through a link");

  // Another data folder's files stay, listening or not; this one's endpoint.json goes.
  left(dead, other_data);
  RemoveStaleControlFiles(paths, me);
  Check(!Exists(paths.EndpointPath()) && Exists(socket_of(dead)) && Exists(json_of(dead)), "another data folder's socket and <pid>.json stay");
  left(parent, other_data);
  int listener = Listen(socket_of(parent));
  RemoveStaleControlFiles(paths, me);
  Check(!Exists(paths.EndpointPath()) && Exists(json_of(parent)) && SocketAccepts(socket_of(parent)), "another browser that has the id now is left alone");
  close(listener);

  // Something answers, and its <pid>.json names this data folder: all of it stays.
  left(parent, data);
  listener = Listen(socket_of(parent));
  RemoveStaleControlFiles(paths, me);
  Check(Exists(paths.EndpointPath()) && SocketAccepts(socket_of(parent)) && Exists(json_of(parent)), "a socket that answers");
  close(listener);
  // Something answers with no <pid>.json: a browser of another data folder between bind and publish. Its socket stays; this folder's endpoint.json goes.
  left(parent, "");
  listener = Listen(socket_of(parent));
  RemoveStaleControlFiles(paths, me);
  Check(!Exists(paths.EndpointPath()) && SocketAccepts(socket_of(parent)), "a socket that answers with no <pid>.json is left alone");
  close(listener);

  // What cannot be told to be this folder's stays.
  left(dead, data);
  chmod(json_of(dead).c_str(), 0644);
  RemoveStaleControlFiles(paths, me);
  Check(!Exists(paths.EndpointPath()) && Exists(socket_of(dead)) && Exists(json_of(dead)), "a <pid>.json that is not safe keeps the run folder's files");
  left(dead, data);
  Write(json_of(dead), "garbage");
  RemoveStaleControlFiles(paths, me);
  Check(!Exists(paths.EndpointPath()) && Exists(socket_of(dead)) && Exists(json_of(dead)), "and one that cannot be read");
  left(dead, data);
  chmod(paths.run_dir.c_str(), 0755);
  RemoveStaleControlFiles(paths, me);
  Check(!Exists(paths.EndpointPath()) && Exists(socket_of(dead)) && Exists(json_of(dead)), "nothing is removed from a run folder others can use");
  chmod(paths.run_dir.c_str(), 0700);
  left(dead, data);
  RemoveStaleControlFiles(paths, me + 1);
  Check(Exists(paths.EndpointPath()) && Exists(socket_of(dead)), "nor from another user's folders");

  // Files that name this process are an earlier launch's that had the same id: they go, whoever's folder its <pid>.json names. A file that names nobody stays.
  for (const std::string& owner : {data, other_data, std::string()}) {
    left(paths.pid, owner);
    RemoveStaleControlFiles(paths, me);
    Check(all_gone(paths.pid), "an earlier launch with this process's id: " + owner);
  }
  Write(paths.EndpointPath(), "garbage");
  RemoveStaleControlFiles(paths, me);
  Check(Exists(paths.EndpointPath()), "a file that names no process stays");
}

void ScriptLog() {
  g_section = "script log";
  Folder root;
  const unsigned long me = geteuid();
  std::string why;
  const std::string folder = root.path + "/Crescent Control";
  const std::string current = folder + "/script-log.jsonl";
  const std::string older = folder + "/script-log.1.jsonl";
  const std::string oldest = folder + "/script-log.2.jsonl";
  LogContext context;
  context.at = "2026-12-13T09:20:14.118Z";
  context.actor = "script:cli";
  context.verdict = "ok";
  Request request;
  request.id = "1";
  request.verb = "status";

  const mode_t before = umask(0277);
  ScriptLogFile log(folder, me);
  Check(log.Append(context, request, &why), "the first line: " + why);
  umask(before);
  Check(ModeOf(folder) == 0700 && ModeOf(current) == 0600, "the folder 0700 and the file 0600");
  Check(log.Append(context, request, &why), "the second: " + why);
  std::string text = ReadFile(current);
  Check(Has(text, "{\"seq\":1,") && Has(text, "\n{\"seq\":2,") && text.back() == '\n', "one line each, numbered: " + text);
  chmod(current.c_str(), 0644);
  ScriptLogFile again(folder, me);
  Check(again.Append(context, request, &why) && ModeOf(current) == 0600, "the mode is put back: " + why);
  Check(Has(ReadFile(current), "\n{\"seq\":3,"), "the numbers go on after a restart");

  // A line a crash cut short gets its end and spoils nothing.
  Write(current, "{\"seq\":7,\"verb\":\"status\"}\n{\"seq\":8,\"ve");
  ScriptLogFile torn(folder, me);
  Check(torn.Append(context, request, &why), "after a torn line: " + why);
  text = ReadFile(current);
  Check(Has(text, "\"ve\n{\"seq\":8,\"at\""), "its own line, numbered from the last whole one: " + text);

  // Three files of 1 MiB at most.
  Check(kMaxLogFile == size_t{1} << 20, "1 MiB");
  const auto filled = [](int seq, size_t size) {
    std::string out = "{\"seq\":" + std::to_string(seq) + ",\"pad\":\"";
    out += std::string(size - out.size() - 3, 'x');
    return out + "\"}\n";
  };
  std::filesystem::remove(current);
  Write(current, filled(100, kMaxLogFile - 10));
  ScriptLogFile full(folder, me);
  Check(full.Append(context, request, &why), "a line that does not fit: " + why);
  Check(ReadFile(older).size() == kMaxLogFile - 10 && ReadFile(current).size() < 1000 && !Exists(oldest), "the file moved aside");
  Check(Has(ReadFile(current), "{\"seq\":101,"), "and the numbers go on");
  Write(older, "one\n");
  Write(current, filled(200, kMaxLogFile));
  ScriptLogFile fuller(folder, me);
  Check(fuller.Append(context, request, &why), "again: " + why);
  Check(ReadFile(oldest) == "one\n" && ReadFile(older).size() == kMaxLogFile, "each moves one on");
  Write(current, filled(300, kMaxLogFile));
  Check(fuller.Append(context, request, &why), "and again: " + why);
  Check(ReadFile(oldest).size() == kMaxLogFile && !Exists(folder + "/script-log.3.jsonl"), "the oldest is dropped: three files");

  // Numbers go on from the older file when the current one is gone.
  std::filesystem::remove(current);
  ScriptLogFile rotated(folder, me);
  Write(older, "{\"seq\":41}\n");
  Check(rotated.Append(context, request, &why) && Has(ReadFile(current), "{\"seq\":42,"), "from script-log.1.jsonl: " + why);

  // A link is not written through, and a file that cannot be written says why.
  const std::string target = root.path + "/target";
  Write(target, "keep");
  std::filesystem::remove(current);
  Check(symlink(target.c_str(), current.c_str()) == 0, "a link was made");
  ScriptLogFile through(folder, me);
  Check(!through.Append(context, request, &why) && !why.empty() && ReadFile(target) == "keep", "a link is refused");

  // A file with a second name could be written for somebody else.
  std::filesystem::remove(current);
  Check(::link(target.c_str(), current.c_str()) == 0, "a hard link was made");
  ScriptLogFile second_name(folder, me);
  why.clear();
  Check(!second_name.Append(context, request, &why) && !why.empty() && ReadFile(target) == "keep", "a file with two names is refused");
}


}  // namespace

void StarterInTheLog() {
  g_section = "starter in the log";
  LogContext context;
  Request request;
  request.verb = "status";
  Check(!Has(LogLine(context, request), "\"from"), "nothing told, nothing logged");
  context.from = "/Applications/Cursor.app/Contents/Frameworks/Code Helper (Plugin).app/Contents/MacOS/Code Helper (Plugin)";
  context.from_pid = 12;
  const std::string line = LogLine(context, request);
  Check(Has(line, "\"from\":\"" + context.from + "\"") && Has(line, "\"from_pid\":12"), "the whole path of what started it: " + line);
  context.from = "/opt/\n\xe2\x80\xae\xff/tool";
  const std::string odd = LogLine(context, request);
  Check(Has(odd, "\"from\":\"/opt/") && Has(odd, "tool\"") && !Has(odd, "\xe2\x80\xae") && !Has(odd, "\n") && !Has(odd, "\xff"),
        "cleaned, and still a line: " + odd);
  context.from = StarterByName("sshd");
  Check(Has(LogLine(context, request), "known only by the name it gives, \\\"sshd\\\""), "a name alone says so there too");
  context.verdict = kNotLoadedVerdict;
  context.code = "grant_required";
  const std::string unread = LogLine(context, request);
  Check(Has(unread, "\"verdict\":\"not_loaded\",\"code\":\"grant_required\""), "refused before the grants were read has its own verdict: " + unread);
  LogRow row;
  row.verdict = kNotLoadedVerdict;
  row.code = "grant_required";
  CheckEq(LogRowOutcome(row), "not run: Crescent had not yet read what you allowed", "and Settings says so");
  row.verdict = "asked";
  row.code = "denied";
  CheckEq(LogRowOutcome(row), "asked (denied)", "any other with its code");
  row.verdict = "ok";
  row.code.clear();
  CheckEq(LogRowOutcome(row), "ok", "or alone");
  Check(LastsLabel(GrantScope::kAlways, true) == "Always", "a saved grant");
  Check(LastsLabel(GrantScope::kAlways, false) == "Until you quit", "nothing is saved: always ends at quit");
  Check(LastsLabel(GrantScope::kUntilQuit, true) == "Until you quit", "until quit");
}

// ---- The sealed grants file ----

void GrantsFiles() {
  g_section = "grants file";
  GrantsKey key;
  for (size_t i = 0; i < key.key.size(); ++i) key.key[i] = static_cast<uint8_t>(i);
  key.generation = 0x0102030405060708ULL;
  const std::optional<GrantsKey> parsed = ParseGrantsKey(SerializeGrantsKey(key));
  Check(parsed && parsed->key == key.key && parsed->generation == key.generation && SerializeGrantsKey(key).size() == 41, "the kept value reads back");
  for (std::string bad : {std::string(), std::string(32, 'k'), SerializeGrantsKey(key) + "x", SerializeGrantsKey(key).substr(1)}) {
    Check(!ParseGrantsKey(bad), "not a kept value: " + std::to_string(bad.size()));
  }
  std::string other_version = SerializeGrantsKey(key);
  other_version[0] = 2;
  Check(!ParseGrantsKey(other_version), "another version of it");

#ifdef CRESCENT_CONTROL_TEST_CRYPTO
  crescent::sync::providers::OpenSslCrypto provider;
  const crescent_crypto& crypto = *provider.table();
  key.generation = 5;
  const std::string folder = "/data/one";
  const std::string table = R"({"v":1,"grants":[{"actor":"script:cli","cap":"commands.all","since":""}]})";
  const std::optional<std::string> file = SealGrantsFile(crypto, key, folder, table);
  Check(file && !Has(*file, "commands.all") && !Has(*file, "script:cli"), "sealed: nothing of the table can be read");
  if (!file) return;
  const std::optional<std::string> twice = SealGrantsFile(crypto, key, folder, table);
  Check(twice && *twice != *file, "a new nonce each time");
  using State = OpenedGrantsFile::State;
  const auto opens = [&crypto](const GrantsKey& with, const std::string& of, const std::string& bytes) { return OpenGrantsFile(crypto, with, of, bytes); };
  OpenedGrantsFile opened = opens(key, folder, *file);
  Check(opened.state == State::kRead && opened.table == table && opened.generation == 5, "it opens with its key, for its folder");
  Check(opens(key, "/data/two", *file).state == State::kBad, "a file of another data folder");
  Check(opens(key, "/data/one/", *file).state == State::kBad, "the folder is compared as it is written");
  GrantsKey other = key;
  other.key[31] ^= 1;
  Check(opens(other, folder, *file).state == State::kBad, "a file made with another key");
  // Every part of the file: the magic, the number, the nonce, the table and the tag.
  for (const size_t at : {size_t{0}, size_t{8}, size_t{15}, size_t{16}, size_t{28}, file->size() - 17, file->size() - 1}) {
    std::string edited = *file;
    edited[at] = static_cast<char>(edited[at] ^ 1);
    opened = opens(key, folder, edited);
    Check(opened.state == State::kBad && opened.table.empty(), "one byte edited at " + std::to_string(at));
  }
  Check(opens(key, folder, file->substr(0, file->size() - 1)).state == State::kBad && opens(key, folder, *file + "x").state == State::kBad, "cut or grown");
  Check(opens(key, folder, "").state == State::kBad && opens(key, folder, table).state == State::kBad && opens(key, folder, "SQLite format 3").state == State::kBad,
        "not such a file");
  // What a program of the person's can make: a whole file under a key of its own, a known value, or what it got the system to seal for it.
  GrantsKey forged;
  forged.key.fill('a');
  forged.generation = 5;
  const std::optional<std::string> made = SealGrantsFile(crypto, forged, folder, table);
  Check(made && opens(key, folder, *made).state == State::kBad, "a forged file");

  // A copy from before the newest write.
  GrantsKey newer = key;
  newer.generation = 6;
  opened = opens(newer, folder, *file);
  Check(opened.state == State::kOld && opened.table.empty() && opened.generation == 5, "an earlier copy that was put back");
  newer.generation = 4;
  opened = opens(newer, folder, *file);
  Check(opened.state == State::kBad && opened.table.empty(), "a number above the system's: the system has each number before the file does");

  const std::optional<std::string> empty = SealGrantsFile(crypto, key, folder, "");
  Check(empty && opens(key, folder, *empty).state == State::kRead && opens(key, folder, *empty).table.empty(), "an empty table");
  Check(!SealGrantsFile(crypto, key, folder, std::string(kMaxGrantsFile, 'x')), "far too large");
#else
  std::printf("the sealed grants file is not tested here: OpenSSL 3 was not found\n");
#endif
}

// ---- The system's item ----

ItemOwner Us() { return {"teamid:ABCDE12345", "identifier \"test.crescent\" and anchor apple generic"}; }

ItemAccess OurAccess() {
  ItemAccess access;
  access.partitions = std::vector<std::string>{Us().partition};
  access.entries = {{{"ACLAuthorizationEncrypt"}, std::nullopt},
                    {{"ACLAuthorizationDecrypt", "ACLAuthorizationDerive", "ACLAuthorizationExportClear"}, std::vector<std::string>{Us().requirement}},
                    {{"ACLAuthorizationIntegrity"}, std::nullopt},
                    {{"ACLAuthorizationChangeACL"}, std::vector<std::string>()}};
  return access;
}

// What a system that keeps one item would do, with what is done to it written down.
struct FakeItem : GrantsItem {
  std::optional<std::string> value;
  ItemAccess access;
  std::string done;
  bool answers = true;
  Done outcome = Done::kDone;      // of Add, Change and Delete
  bool silent_after_write = false;  // the look that follows a write gets no answer
  bool foreign_after_add = false;   // the system made it, and it is not as expected
  std::optional<ItemAccess> then;  // what the next look after the value shows: another program got in between

  Look LookAt() override {
    done += "look ";
    Look look;
    if (!answers) return look;
    look.seen = value ? Seen::kItem : Seen::kNothing;
    if (value) look.access = access;
    return look;
  }
  std::optional<std::string> Value() override {
    done += "value ";
    const std::optional<std::string> given = value;
    if (then) access = *then;
    return given;
  }
  bool Unlocked() override { return answers; }
  Done Add(std::string_view given) override {
    done += "add ";
    if (outcome != Done::kDone || value) return outcome == Done::kDone ? Done::kFailed : outcome;
    value = std::string(given);
    access = OurAccess();
    if (foreign_after_add) access.partitions.reset();
    answers = !silent_after_write;
    return Done::kDone;
  }
  Done Change(std::string_view given) override {
    done += "change ";
    if (outcome != Done::kDone || !value) return outcome == Done::kDone ? Done::kFailed : outcome;
    value = std::string(given);
    answers = !silent_after_write;
    return Done::kDone;
  }
  Done Delete() override {
    done += "delete ";
    if (outcome != Done::kDone || !value) return outcome == Done::kDone ? Done::kFailed : outcome;
    value.reset();
    return Done::kDone;
  }
};

void SystemItem() {
  g_section = "system item";
  const std::array<uint8_t, 4> hash = {0x00, 0x9a, 0xf1, 0x0f};
  CheckEq(PartitionOf("RKS6P2346W", hash), "teamid:RKS6P2346W", "a signed copy by its team");
  CheckEq(PartitionOf("", hash), "cdhash:009af10f", "any other by its code hash");
  CheckEq(PartitionOf("", {}), "", "nothing known");

  Check(IsOwnItem(OurAccess(), Us()), "an item of this copy's");
  const auto refused = [](const std::string& what, const std::function<void(ItemAccess&)>& change) {
    ItemAccess access = OurAccess();
    change(access);
    Check(!IsOwnItem(access, Us()), what);
  };
  refused("another program's partition: its value was replaced", [](ItemAccess& a) { a.partitions = std::vector<std::string>{"cdhash:00"}; });
  refused("a tool of Apple's made it", [](ItemAccess& a) { a.partitions = std::vector<std::string>{"apple-tool:"}; });
  refused("a second partition", [](ItemAccess& a) { a.partitions->push_back("apple:"); });
  refused("an empty partition list", [](ItemAccess& a) { a.partitions->clear(); });
  refused("no partition list", [](ItemAccess& a) { a.partitions.reset(); });
  refused("every program may read it", [](ItemAccess& a) { a.entries[1].programs.reset(); });
  refused("a second program may read it", [](ItemAccess& a) { a.entries[1].programs->push_back("/usr/bin/security"); });
  refused("another program in its place", [](ItemAccess& a) { a.entries[1].programs = std::vector<std::string>{"cdhash H\"00\""}; });
  refused("a second entry that names the partition list", [](ItemAccess& a) { a.entries.push_back({{"ACLAuthorizationPartitionID"}, std::nullopt}); });
  refused("an entry that names it among others", [](ItemAccess& a) { a.entries[1].authorizations.push_back("ACLAuthorizationPartitionID"); });
  refused("nobody may read it", [](ItemAccess& a) { a.entries[1].programs->clear(); });
  refused("no entry to read by", [](ItemAccess& a) { a.entries.erase(a.entries.begin() + 1); });
  refused("every program may change who may", [](ItemAccess& a) { a.entries[3].programs.reset(); });
  refused("another program may change who may", [](ItemAccess& a) { a.entries[3].programs->push_back("/tmp/x"); });
  refused("an entry for everything", [](ItemAccess& a) { a.entries.push_back({{"ACLAuthorizationAny"}, std::nullopt}); });
  refused("writing and more", [](ItemAccess& a) { a.entries[0].authorizations.push_back("ACLAuthorizationDecrypt"); });
  refused("an entry that names no authorization", [](ItemAccess& a) { a.entries.push_back({{}, std::nullopt}); });
  Check(!IsOwnItem(OurAccess(), {"", Us().requirement}) && !IsOwnItem(OurAccess(), {Us().partition, ""}), "a copy that cannot name itself owns nothing");

  // As the system's list is filed: the partition list is an entry of its own.
  const auto filed = [](const std::vector<AccessEntry>& partition_entries) {
    ItemAccess access;
    for (const AccessEntry& entry : OurAccess().entries) AddEntry(access, entry, std::nullopt);
    for (const AccessEntry& entry : partition_entries) AddEntry(access, entry, std::vector<std::string>{Us().partition});
    return access;
  };
  const AccessEntry list{{"ACLAuthorizationPartitionID"}, std::nullopt};
  const AccessEntry wider{{"ACLAuthorizationPartitionID", "ACLAuthorizationDecrypt"}, std::nullopt};
  Check(IsOwnItem(filed({list}), Us()) && filed({list}).partitions == OurAccess().partitions, "the list is taken from its entry");
  Check(!IsOwnItem(filed({wider}), Us()) && !filed({wider}).partitions && filed({wider}).entries.size() == 5, "an entry that does more is not passed over");
  Check(!IsOwnItem(filed({list, wider}), Us()) && !IsOwnItem(filed({wider, list}), Us()), "nor beside the list's own");
  Check(!IsOwnItem(filed({list, list}), Us()), "two lists");
  Check(!IsOwnItem(filed({}), Us()), "none");

  // The statuses that are no answer, and those that are the item's own fault.
  for (const int32_t status : {-128, -25291, -25293, -25294, -25308, -25315}) Check(IsNoAnswer(status), "no answer: " + std::to_string(status));
  for (const int32_t status : {0, -25240, -25244, -25299, -25300, -50}) Check(!IsNoAnswer(status), "an answer: " + std::to_string(status));

  GrantsKey key;
  key.key.fill('k');
  key.generation = 9;
  using State = GrantsKeyRead::State;
  {
    FakeItem item;
    Check(ReadGrantsKey(item, Us()).state == State::kAbsent && item.done == "look ", "none kept");
    item.done.clear();
    Check(WriteGrantsKey(item, Us(), key) == GrantsKeyWrite::kKept && item.done == "look add look ", "a new item: " + item.done);
    item.done.clear();
    const GrantsKeyRead read = ReadGrantsKey(item, Us());
    Check(read.state == State::kFound && read.key.key == key.key && read.key.generation == 9, "read back");
    CheckEq(item.done, "look value look ", "looked at, read, and looked at again");
    item.done.clear();
    ++key.generation;
    Check(WriteGrantsKey(item, Us(), key) == GrantsKeyWrite::kKept && item.done == "look change look ", "its own item is changed where it is: " + item.done);
    item.value = "not a key";
    Check(ReadGrantsKey(item, Us()).state == State::kAbsent, "its own item that holds none");
  }
  {
    FakeItem item;
    item.value = SerializeGrantsKey(key);
    item.access = OurAccess();
    item.access.partitions = std::vector<std::string>{"cdhash:00"};
    Check(ReadGrantsKey(item, Us()).state == State::kForeign, "another program's");
    CheckEq(item.done, "look ", "and its value is never asked for");
    item.done.clear();
    Check(WriteGrantsKey(item, Us(), key) == GrantsKeyWrite::kKept && item.done == "look delete add look ", "deleted and made anew: " + item.done);
  }
  {
    // Replaced between the look and the read.
    FakeItem item;
    item.value = SerializeGrantsKey(key);
    item.access = OurAccess();
    item.then = OurAccess();
    item.then->partitions = std::vector<std::string>{"cdhash:00"};
    Check(ReadGrantsKey(item, Us()).state == State::kForeign && item.done == "look value look ", "what was read is not used: " + item.done);
  }
  using Write = GrantsKeyWrite;
  using Done = GrantsItem::Done;
  {
    FakeItem item;
    item.answers = false;
    Check(ReadGrantsKey(item, Us()).state == State::kLocked && WriteGrantsKey(item, Us(), key) == Write::kNoAnswer, "no answer: nothing read or written");
    CheckEq(item.done, "look look ", "and nothing else tried");
  }
  {
    // A locked keychain that still says what the item is: the change gets no answer, and nothing is deleted after it.
    FakeItem item;
    item.value = "ours";
    item.access = OurAccess();
    item.outcome = Done::kNoAnswer;
    Check(WriteGrantsKey(item, Us(), key) == Write::kNoAnswer && item.done == "look change ", "nothing more is asked of it: " + item.done);
    item.access.partitions.reset();
    item.done.clear();
    Check(WriteGrantsKey(item, Us(), key) == Write::kNoAnswer && item.done == "look delete ", "nor after a delete: " + item.done);
    item.value.reset();
    item.done.clear();
    Check(WriteGrantsKey(item, Us(), key) == Write::kNoAnswer && item.done == "look add ", "nor after an add: " + item.done);
  }
  {
    FakeItem item;
    item.value = "ours";
    item.access = OurAccess();
    item.silent_after_write = true;
    Check(WriteGrantsKey(item, Us(), key) == Write::kNoAnswer, "no answer to the last look: not known to be kept");
  }
  {
    FakeItem item;
    item.value = "theirs";
    item.access = OurAccess();
    item.access.partitions.reset();
    item.outcome = Done::kFailed;
    Check(WriteGrantsKey(item, Us(), key) == Write::kFailed && item.done == "look delete ", "theirs cannot be dropped: nothing is written into it: " + item.done);
    CheckEq(*item.value, "theirs", "and it holds no key of ours");
    item.access = OurAccess();
    item.done.clear();
    Check(WriteGrantsKey(item, Us(), key) == Write::kFailed, "a change that does not work is not kept");
  }
  {
    FakeItem item;
    item.foreign_after_add = true;
    Check(WriteGrantsKey(item, Us(), key) == Write::kFailed, "an item the system did not make ours is not one to seal with");
  }
}

void PromptWindows() {
  g_section = "prompt window";
  const auto window = [](const char* id, const char* profile, bool minimized = false, bool busy = false, bool normal = true, bool hidden = false) {
    WindowFacts facts{profile, normal, hidden, id};
    facts.minimized = minimized;
    facts.busy = busy;
    return facts;
  };
  const auto chosen = [](const std::string& wanted, const std::string& profile, const std::vector<WindowFacts>& windows) {
    const WindowFacts* found = ChoosePromptWindow(wanted, profile, windows);
    return found ? found->id : std::string("none");
  };
  CheckEq(chosen("", "Work", {window("1", "Default"), window("2", "Work", true)}), "2", "the target Profile comes first, minimized or not");
  CheckEq(chosen("", "Work", {window("1", "Default"), window("2", "Work", true, true)}), "2", "busy or not");
  CheckEq(chosen("", "Work", {window("1", "Work", true), window("2", "Work")}), "2", "then one on screen");
  CheckEq(chosen("", "Work", {window("1", "Work", false, true), window("2", "Work")}), "2", "then one with no dialog of its own");
  CheckEq(chosen("", "Work", {window("1", "Work", true), window("2", "Work", false, true)}), "2", "on screen before free");
  CheckEq(chosen("", "Work", {window("1", "Work"), window("2", "Work")}), "1", "the most recently used of equals");
  CheckEq(chosen("", "Work", {window("1", "Default", true), window("2", "Other")}), "2", "no window of the Profile: any on screen");
  CheckEq(chosen("", "Work", {window("1", "Default", true, true)}), "1", "any at all");
  CheckEq(chosen("", "Work", {window("1", "Work", false, false, false), window("2", "Work", false, false, true, true)}), "none", "never a popup or a private one");
  CheckEq(chosen("2", "Work", {window("1", "Work"), window("2", "Work", true, true)}), "2", "the window a command runs in, whatever its state");
  CheckEq(chosen("9", "Work", {window("1", "Work")}), "none", "it is gone: no other is asked");
  CheckEq(chosen("2", "Work", {window("2", "Work", false, false, true, true)}), "none", "nor a private one");

  Check(ParentInProcessStat("12 (bash) S 7 12 12 0") == std::optional<int64_t>(7), "the parent in /proc's text");
  Check(ParentInProcessStat("12 (a) b) (c) R 4194304 1 1") == std::optional<int64_t>(4194304), "a name with parentheses");
  for (const char* bad : {"", "12 (bash)", "12 (bash) S ", "12 (bash) S x 1", "12 (bash) S 7", "bash S 7 1", "12 (bash)S 7 1"}) {
    Check(!ParentInProcessStat(bad), std::string("not that text: ") + bad);
  }
}

void PrivateReads() {
  g_section = "private read";
  Folder root;
  const unsigned long me = geteuid();
  const std::string folder = root.path + "/Crescent Control";
  const std::string file = folder + "/grants";
  std::string text = "old";
  Check(ReadPrivateFile(folder, "grants", me, 100, &text) == PrivateRead::kAbsent && text.empty(), "no folder");
  MakeFolder(folder);
  Check(ReadPrivateFile(folder, "grants", me, 100, &text) == PrivateRead::kAbsent, "no file");
  Write(file, "abc");
  Check(ReadPrivateFile(folder, "grants", me, 100, &text) == PrivateRead::kOk && text == "abc", "the person's own file");
  Check(ReadPrivateFile(folder, "grants", me + 1, 100, &text) == PrivateRead::kRefused && text.empty(), "a folder of another user's");
  Check(ReadPrivateFile(folder, "grants", me, 2, &text) == PrivateRead::kRefused, "too large");
  Check(::link(file.c_str(), (folder + "/second").c_str()) == 0, "a second name");
  Check(ReadPrivateFile(folder, "grants", me, 100, &text) == PrivateRead::kRefused && text.empty(), "a file with two names");
  std::filesystem::remove(folder + "/second");
  std::filesystem::rename(file, folder + "/elsewhere");
  Check(symlink((folder + "/elsewhere").c_str(), file.c_str()) == 0, "a link");
  Check(ReadPrivateFile(folder, "grants", me, 100, &text) == PrivateRead::kRefused, "a link is not followed");
  std::filesystem::remove(file);
  Check(mkfifo(file.c_str(), 0600) == 0, "a pipe");
  Check(ReadPrivateFile(folder, "grants", me, 100, &text) == PrivateRead::kRefused, "a pipe is refused without waiting on it");
  std::filesystem::remove(file);
  MakeFolder(file);
  Check(ReadPrivateFile(folder, "grants", me, 100, &text) == PrivateRead::kRefused, "a folder");
  chmod(folder.c_str(), 0755);
  Check(ReadPrivateFile(folder, "grants", me, 100, &text) == PrivateRead::kRefused, "a folder others can look into");
}

void RecentLog() {
  g_section = "recent log";
  Folder root;
  const unsigned long me = geteuid();
  std::string why;
  const std::string folder = root.path + "/log";
  // Small files, so that the lines are in all three.
  ScriptLogFile log(folder, me, 1024);
  Check(log.Recent(10).empty(), "no log yet");
  const auto line = [&log, &why](const std::string& verb, const std::string& cause, int64_t pid, const std::string& verdict, const Json& args) {
    LogContext context;
    context.at = "2026-12-19T10:00:00.000Z";
    context.client = "crescent 0.2.0";
    context.pid = pid;
    context.from = "Terminal";
    context.from_pid = pid + 1000;
    context.verdict = verdict;
    Request request;
    request.verb = verb;
    request.cause = cause;
    request.args = args;
    Check(log.Append(context, request, &why), "appended: " + why);
  };
  for (int i = 0; i < 4; ++i) line("status", "r-old", 1, "ok", Json::MakeObject());
  line("commands.run", "r-1", 2, "asked", Object({{"id", "window.close"}}));
  line("status", "", 3, "ok", Json::MakeObject());
  line("status", "r-1", 4, "ok", Json::MakeObject());
  line("status", "", 3, "ok", Json::MakeObject());
  line("status", "", 5, "denied", Json::MakeObject());
  line("commands.run", "", 5, "error", Object({{"id", "not a command of ours"}}));
  Check(Exists(folder + "/script-log.1.jsonl"), "the log was rotated");
  const std::vector<std::string> recent = log.Recent(6);
  Check(recent.size() == 6 && Has(recent.front(), "window.close") && Has(recent.back(), "\"seq\":10,"), "the last lines, the oldest first, across the files");
  Check(log.Recent(100).size() >= 8, "older files are read too");
  Check(!Has(recent.back(), "not a command") && !Has(recent.back(), "\"command\""), "only an id of Crescent's own is logged");

  std::vector<std::string> lines = recent;
  lines.push_back("{\"verb\":\"sta");  // cut short by a crash
  lines.push_back("[1]");
  const std::vector<LogGroup> groups = GroupLog(lines);
  Check(groups.size() == 3, "one group for each run: " + std::to_string(groups.size()));
  if (groups.size() == 3) {
    Check(groups[0].cause.empty() && groups[0].pid == 5 && groups[0].rows.size() == 2 && groups[0].rows[0].verb == "commands.run", "the newest first, by process");
    Check(groups[1].cause.empty() && groups[1].pid == 3 && groups[1].rows.size() == 2, "lines of one process without a cause");
    Check(groups[2].cause == "r-1" && groups[2].rows.size() == 2 && groups[2].rows[1].command == "window.close" && groups[2].rows[1].verdict == "asked",
          "lines of one cause, whatever the process");
    // Two programs under one cause: each line says who sent it, and the heading claims neither.
    CheckEq(LogGroupTitle(groups[2]), "Run r-1", "a run's heading");
    CheckEq(LogGroupTitle(groups[1]), "Process 3", "a process's heading");
    CheckEq(LogRowCaller(groups[2].rows[0]), "\"crescent 0.2.0\" (its own name for itself), process 4, started from Terminal (pid 1004)", "the newer line");
    CheckEq(LogRowCaller(groups[2].rows[1]), "\"crescent 0.2.0\" (its own name for itself), process 2, started from Terminal (pid 1002)", "the other program");
    LogRow bare;
    CheckEq(LogRowCaller(bare), "a program with no name, process 0", "nothing known");
  }
  const std::vector<std::string> forged = {"{\"verb\":\"a\\u202eb\",\"at\":\"x\\ny\"}"};
  const std::vector<LogGroup> odd = GroupLog(forged);
  Check(odd.size() == 1 && !Has(odd[0].rows[0].verb, "\xe2\x80\xae") && !Has(odd[0].rows[0].at, "\n"), "a written line cannot reorder or break the words");
  Check(kRecentLogLines == 200, "200 lines");
}

// ---- The read verbs' lists (listing.h) ----

constexpr int64_t kNow = 1797000000000;  // in milliseconds since 1970
constexpr int64_t kDay = int64_t{24} * 60 * 60 * 1000;

// A tab whose address, title and name say which it is, so that a reply can be searched for them.
TabFacts Tab(const std::string& id, const std::string& space, std::optional<int64_t> viewed_ms = kNow) {
  TabFacts tab;
  tab.id = id;
  tab.space = space;
  tab.url = "https://secret-" + id + ".example/path";
  tab.title = "Secret title " + id;
  tab.name = "Secret name " + id;
  tab.viewed_ms = viewed_ms;
  return tab;
}

PinFacts Pin(const std::string& id, const std::string& space, const std::string& folder, bool favorite = false) {
  PinFacts pin;
  pin.id = id;
  pin.space = space;
  pin.folder = folder;
  pin.favorite = favorite;
  pin.url = "https://secret-" + id + ".example/saved";
  pin.title = "Secret title " + id;
  pin.name = "Secret name " + id;
  return pin;
}

// Two normal windows of Default, then what is never listed: a private window, a pop-up and another Profile's window.
BrowsingFacts Browsing() {
  BrowsingFacts facts;
  facts.spaces = {{"s-work", "Work", "💼", "#112233", "#445566"}, {"s-home", "Home", "", "", ""}, {"s-home2", "home", "", "", ""}};
  facts.folders = {{"f-code", "Code", "s-work", "", false},        {"f-docs", "Docs", "s-work", "", false},      {"f-reviews", "Reviews", "s-work", "f-code", false},
                   {"f-deep", "Old", "s-work", "f-reviews", false}, {"f-code-home", "Code", "s-home", "", false}, {"f-lost", "Lost", "s-home", "f-gone", false},
                   {"f-ring-a", "A", "s-home2", "f-ring-b", false}, {"f-ring-b", "B", "s-home2", "f-ring-a", false}, {"f-twin-1", "Twin", "s-home2", "", false},
                   {"f-twin-2", "Twin", "s-home2", "", false}};
  const auto window = [](const std::string& id, const std::string& dir, const std::string& space, bool normal, bool private_or_guest, std::vector<TabFacts> tabs) {
    WindowTabs out;
    out.id = id;
    out.profile_dir = dir;
    out.active_space = space;
    out.normal = normal;
    out.private_or_guest = private_or_guest;
    out.tabs = std::move(tabs);
    return out;
  };
  TabFacts favorite = Tab("fav", "");
  favorite.pinned = favorite.favorite = favorite.loaded = true;
  TabFacts pinned = Tab("pinned", "s-work", kNow - 8 * kDay);
  pinned.pinned = true;
  pinned.folder = "f-reviews";
  pinned.split = "split-1";
  TabFacts muted = Tab("muted", "s-home", kNow - 7 * kDay);  // exactly seven days: not older than seven days
  muted.muted = true;
  TabFacts shown = Tab("shown", "s-work", kNow - 30 * kDay);
  shown.on_screen = true;
  facts.windows = {window("3", "Default", "s-work", true, false,
                          {favorite, pinned, Tab("old", "s-work", kNow - 7 * kDay - 1), muted, Tab("never", "s-work", 0), Tab("unknown", "s-work", std::nullopt), shown}),
                   window("7", "Default", "s-home", true, false, {Tab("second", "s-home", kNow - 3 * 60 * 60 * 1000)}),
                   window("9", "Default", "s-work", true, true, {Tab("private", "s-work", kNow - 30 * kDay)}),
                   window("11", "Default", "s-work", false, false, {Tab("popup", "s-work", kNow - 30 * kDay)}),
                   window("13", "Profile 1", "s-work", true, false, {Tab("other", "s-work", kNow - 30 * kDay)})};
  facts.pins = {Pin("p-code", "s-work", "f-code"), Pin("p-fav", "", "", true), Pin("p-deep", "s-work", "f-deep"), Pin("p-docs", "s-work", "f-docs"),
                Pin("p-home", "s-home", "")};
  return facts;
}

Request ListOf(const std::string& verb, Json args = Json::MakeObject()) {
  Request request;
  request.id = "1";
  request.verb = verb;
  request.args = std::move(args);
  return request;
}

ListContext Context(bool may_read = false) {
  ListContext context;
  context.profile_dir = "Default";
  context.may_read = may_read;
  context.now_ms = kNow;
  return context;
}

std::string LineOf(const Reply& reply) {
  std::string line;
  Check(Serialize(reply, &line), "the reply is written");
  return line;
}

// The `key` of the items of a list, with commas: "3,7".
std::string Keys(const Reply& reply, const char* list, const char* key) {
  std::string out;
  const Json* items = reply.ok ? reply.data.Get(list) : nullptr;
  if (!items) return "refused: " + reply.error.code;
  for (const Json& item : items->items()) {
    const Json* value = item.Get(key);
    out += (out.empty() ? "" : ",") + (!value ? std::string("-") : value->is_string() ? value->as_string() : std::to_string(value->as_int()));
  }
  return out;
}

std::string Candidates(const Reply& reply) {
  std::string out;
  for (const Json& item : reply.error.candidates.items()) out += (out.empty() ? "" : ",") + item.Get("id")->as_string();
  return out;
}

void Listing() {
  g_section = "lists: arguments";
  Check(ParseAge("7d") == 7 * kDay && ParseAge("12h") == int64_t{12} * 60 * 60 * 1000 && ParseAge("30m") == int64_t{30} * 60 * 1000 && ParseAge("1m") == 60000,
        "days, hours and minutes");
  Check(ParseAge("999999999d") == 999999999 * kDay, "nine digits");
  for (const char* bad : {"", "d", "7", "0d", "00h", "-1d", "+1d", "7s", "7w", "7D", " 7d", "7d ", "1.5h", "1h30m", "1234567890d", "seven", "d7"}) {
    Check(!ParseAge(bad), std::string("not an age: \"") + bad + "\"");
  }
  const std::vector<ProfileFacts> profiles = {{"Default", "Personal", true, true}};
  const auto checked = [&profiles](const std::string& verb, const Json& args, std::string* capability) {
    std::string dir;
    const std::optional<Error> error = CheckRequest(ListOf(verb, args), profiles, &dir, capability);
    return error ? error->code : std::string();
  };
  std::string capability;
  CheckEq(checked("tabs.list", Object({{"older-than", "soon"}}), &capability), "bad_args", "a bad age is refused before any grant");
  CheckEq(checked("tabs.list", Object({{"older-than", "0d"}, {"urls", true}}), &capability), "bad_args", "and before the prompt for the addresses");
  CheckEq(checked("tabs.list", Object({{"today", true}, {"pinned", true}}), &capability), "bad_args", "no tab is both");
  CheckEq(checked("tabs.list", Object({{"today", true}, {"pinned", false}}), &capability), "", "one of the two");
  CheckEq(checked("spaces.list", Object({{"urls", true}}), &capability), "bad_args", "only tabs and pins have addresses");
  CheckEq(checked("tabs.list", Object({{"urls", "yes"}}), &capability), "bad_args", "--urls is a switch");
  for (const char* verb : {"tabs.list", "pins.list"}) {
    CheckEq(checked(verb, Json::MakeObject(), &capability), "", std::string(verb) + " is answered");
    CheckEq(capability, "structure.read", std::string(verb) + " asks for nothing");
    checked(verb, Object({{"urls", false}}), &capability);
    CheckEq(capability, "structure.read", std::string(verb) + " without the addresses");
    checked(verb, Object({{"urls", true}}), &capability);
    CheckEq(capability, "tabs.read", std::string(verb) + " with its addresses needs tabs.read");
  }
  checked("log", Json::MakeObject(), &capability);
  CheckEq(capability, "status", "log");

  g_section = "lists: tabs";
  const BrowsingFacts facts = Browsing();
  Reply reply = AnswerList(ListOf("tabs.list"), Context(), facts);
  CheckEq(Keys(reply, "tabs", "id"), "fav,pinned,old,muted,never,unknown,shown,second", "the tabs of Default's normal windows, and no others");
  CheckEq(Keys(reply, "tabs", "window"), "3,3,3,3,3,3,3,7", "each with its window's number");
  std::string line = LineOf(reply);
  Check(Has(line, R"("redacted":["url","title"])"), "it says what is left out: " + line);
  // Nothing that comes from a page, wherever it might sit.
  Check(!Has(line, "secret") && !Has(line, "Secret") && !Has(line, "http") && !Has(line, "\"url\":") && !Has(line, "\"title\":"), "no address, title or name: " + line);
  Check(!Has(line, "truncated") && !Has(line, "omitted"), "nothing is cut");
  Check(Has(line, R"({"id":"pinned","window":"3","space":"s-work","spaceName":"Work","folder":"f-reviews","folderPath":"Code/Reviews","split":"split-1",)"
                  R"("pinned":true,"favorite":false,"loaded":false,"muted":false,"lastViewed":"2026-12-03T14:40:00Z"})"),
        "one tab's members: " + line);
  Check(Has(line, R"({"id":"fav","window":"3","pinned":true,"favorite":true,"loaded":true,"muted":false,"lastViewed":"2026-12-11T14:40:00Z"})"),
        "a Favorite has no Space: " + line);
  Check(Has(line, R"({"id":"never","window":"3","space":"s-work","spaceName":"Work","pinned":false,"favorite":false,"loaded":false,"muted":false})"),
        "no time for a tab that was never in front: " + line);
  reply = AnswerList(ListOf("tabs.list"), Context(true), facts);
  line = LineOf(reply);
  Check(Has(line, R"("url":"https://secret-old.example/path","title":"Secret title old","name":"Secret name old")") && !Has(line, "redacted"), "with tabs.read: " + line);
  Check(!Has(line, "secret-private") && !Has(line, "secret-popup") && !Has(line, "secret-other"), "and still only these windows");
  BrowsingFacts unnamed = facts;
  unnamed.windows[1].tabs[0].name.clear();
  Check(!Has(LineOf(AnswerList(ListOf("tabs.list"), Context(true), unnamed)), "\"name\":\"\""), "no name member for a tab without one");

  ListContext other = Context();
  other.profile_dir = "Profile 1";
  CheckEq(Keys(AnswerList(ListOf("tabs.list"), other, facts), "tabs", "id"), "other", "the other Profile's, and only its own");
  other.profile_dir = "Profile 2";
  CheckEq(Keys(AnswerList(ListOf("tabs.list"), other, facts), "tabs", "id"), "", "a Profile without a window");
  other.profile_dir.clear();
  CheckEq(Keys(AnswerList(ListOf("tabs.list"), other, facts), "tabs", "id"), "refused: no_window", "no window and no --profile");

  const auto tabs = [&facts](Json args) { return Keys(AnswerList(ListOf("tabs.list", std::move(args)), Context(), facts), "tabs", "id"); };
  CheckEq(tabs(Object({{"today", true}})), "old,muted,never,unknown,shown,second", "--today");
  CheckEq(tabs(Object({{"pinned", true}})), "fav,pinned", "--pinned, Favorites with it");
  CheckEq(tabs(Object({{"older-than", "7d"}})), "pinned,old", "older than seven days: not exactly seven, not on screen, not without a time");
  CheckEq(tabs(Object({{"older-than", "7d"}, {"today", true}})), "old", "two filters together");
  CheckEq(tabs(Object({{"older-than", "2h"}})), "pinned,old,muted,second", "hours");
  CheckEq(tabs(Object({{"space", "s-home"}})), "fav,muted,second", "--space by id, with the Favorites");
  CheckEq(tabs(Object({{"space", "work"}})), "fav,pinned,old,never,unknown,shown", "a name without case, when that is unique");
  CheckEq(tabs(Object({{"space", "home"}})), "fav", "an exact name before one that differs in case");
  CheckEq(tabs(Object({{"space", "Home"}})), "fav,muted,second", "the other exact name");
  CheckEq(tabs(Object({{"space", "active"}})), "fav,pinned,old,never,unknown,shown", "the front window's Space");
  reply = AnswerList(ListOf("tabs.list", Object({{"space", "HOME"}})), Context(), facts);
  Check(!reply.ok && reply.error.code == "ambiguous", "two Spaces match without case");
  CheckEq(Candidates(reply), "s-home,s-home2", "with their ids");
  Check(Has(LineOf(reply), R"("candidates":[{"id":"s-home","name":"Home"},{"id":"s-home2","name":"home"}])"), "and their names: " + LineOf(reply));
  CheckEq(tabs(Object({{"space", "Elsewhere"}})), "refused: not_found", "no such Space");
  CheckEq(tabs(Object({{"space", ""}})), "refused: not_found", "an empty name");
  ListContext windowless = Context();
  windowless.profile_dir = "Profile 2";
  CheckEq(Keys(AnswerList(ListOf("tabs.list", Object({{"space", "active"}})), windowless, facts), "tabs", "id"), "refused: no_window", "active needs a window");

  g_section = "lists: spaces";
  reply = AnswerList(ListOf("spaces.list"), Context(), facts);
  line = LineOf(reply);
  CheckEq(Keys(reply, "spaces", "id"), "s-work,s-home,s-home2", "in the sidebar's order");
  Check(Has(line, R"({"id":"s-work","name":"Work","icon":"💼","color":"#112233","color2":"#445566","activeIn":["3"]})") &&
            Has(line, R"({"id":"s-home","name":"Home","activeIn":["7"]})") && Has(line, R"({"id":"s-home2","name":"home","activeIn":[]})"),
        "the active Space of each listed window, and of no other: " + line);
  Check(!Has(line, "redacted") && !Has(line, "secret"), "nothing of a page: " + line);

  g_section = "lists: pins";
  reply = AnswerList(ListOf("pins.list"), Context(), facts);
  line = LineOf(reply);
  CheckEq(Keys(reply, "pins", "id"), "p-fav,p-code,p-deep,p-docs,p-home", "Favorites first, then the sidebar's order");
  CheckEq(Keys(reply, "pins", "folderPath"), "-,Code,Code/Reviews/Old,Docs,-", "their folders");
  Check(Has(line, R"("redacted":["url","title"])") && !Has(line, "secret") && !Has(line, "Secret") && !Has(line, "http"), "no address, title or name: " + line);
  line = LineOf(AnswerList(ListOf("pins.list"), Context(true), facts));
  Check(Has(line, R"("url":"https://secret-p-code.example/saved","title":"Secret title p-code","name":"Secret name p-code")") && !Has(line, "redacted"),
        "with tabs.read: " + line);
  const auto pins = [&facts](Json args) { return Keys(AnswerList(ListOf("pins.list", std::move(args)), Context(), facts), "pins", "id"); };
  CheckEq(pins(Object({{"folder", "Code"}, {"space", "Work"}})), "p-code,p-deep", "a folder with what its folders hold, and no Favorite");
  CheckEq(pins(Object({{"folder", "code/reviews"}})), "p-deep", "a path without case");
  CheckEq(pins(Object({{"folder", "f-docs"}})), "p-docs", "by id");
  CheckEq(pins(Object({{"space", "Home"}})), "p-fav,p-home", "a Space's pins and the Favorites");
  CheckEq(pins(Object({{"folder", "Reviews"}})), "refused: not_found", "a folder inside another is named by its path");
  CheckEq(pins(Object({{"folder", "f-docs"}, {"space", "Home"}})), "refused: not_found", "another Space's folder");
  reply = AnswerList(ListOf("pins.list", Object({{"folder", "Code"}})), Context(), facts);
  Check(reply.error.code == "ambiguous", "two Spaces have a Code");
  CheckEq(Candidates(reply), "f-code,f-code-home", "both");
  Check(Has(LineOf(reply), R"({"id":"f-code","name":"Code","space":"Work"})"), "with the Space: " + LineOf(reply));
  CheckEq(pins(Object({{"folder", "Code"}, {"space", "s-home"}})), "", "--space settles it");
  CheckEq(Candidates(AnswerList(ListOf("pins.list", Object({{"folder", "Twin"}})), Context(), facts)), "f-twin-1,f-twin-2", "two folders of one name");

  g_section = "lists: folders";
  reply = AnswerList(ListOf("folders.list"), Context(), facts);
  CheckEq(Keys(reply, "folders", "id"), "f-code,f-reviews,f-deep,f-docs,f-code-home,f-lost,f-twin-1,f-twin-2,f-ring-a,f-ring-b",
          "a tree: each folder before what it holds, a lost or ringed one still listed");
  CheckEq(Keys(reply, "folders", "depth"), "0,1,2,0,0,0,0,0,0,1", "how deep");
  CheckEq(Keys(reply, "folders", "parent"), "-,f-code,f-reviews,-,-,-,-,-,-,f-ring-a", "in which folder");
  CheckEq(Keys(reply, "folders", "path"), "Code,Code/Reviews,Code/Reviews/Old,Docs,Code,Lost,Twin,Twin,A,A/B", "their paths");
  Check(Has(LineOf(reply), R"({"id":"f-reviews","name":"Reviews","space":"s-work","spaceName":"Work","parent":"f-code","depth":1,"path":"Code/Reviews"})"),
        "one folder's members: " + LineOf(reply));
  CheckEq(Keys(AnswerList(ListOf("folders.list", Object({{"space", "Home"}})), Context(), facts), "folders", "id"), "f-code-home,f-lost", "--space");
  // A folder whose parent is gone keeps what it holds, whichever is listed first.
  BrowsingFacts orphaned = facts;
  orphaned.folders = {{"f-inner", "Inner", "s-home", "f-lost", false}, {"f-lost", "Lost", "s-home", "f-gone", false}};
  reply = AnswerList(ListOf("folders.list"), Context(), orphaned);
  CheckEq(Keys(reply, "folders", "path"), "Lost,Lost/Inner", "a lost folder and the one inside it");
  // The tree is a flat list: however deep the folders go, the reply can be read back.
  BrowsingFacts deep = facts;
  deep.folders.clear();
  for (int i = 0; i < 300; ++i) deep.folders.push_back({"d" + std::to_string(i), "n", "s-work", i ? "d" + std::to_string(i - 1) : std::string(), false});
  line = LineOf(AnswerList(ListOf("folders.list"), Context(), deep));
  Check(ParseServerLine(line).value.has_value(), "three hundred folders deep is read back");

  // A folder's parent in another Space holds nothing of this one's.
  BrowsingFacts apart = facts;
  apart.folders = {{"f-away", "Away", "s-work", "", false}, {"f-in", "Inner", "s-home", "f-away", false}, {"f-next", "Next", "s-home", "", false}};
  reply = AnswerList(ListOf("folders.list"), Context(), apart);
  CheckEq(Keys(reply, "folders", "path"), "Away,Inner,Next", "each at the top of its own Space, in the Space's order");
  CheckEq(Keys(reply, "folders", "parent"), "-,-,-", "none inside another");

  g_section = "lists: a name from a feed";
  BrowsingFacts feed = facts;
  const auto name_from_page = [&feed](const std::string& id, const std::string& name) {
    for (FolderFacts& folder : feed.folders) {
      if (folder.id != id) continue;
      folder.name = name;
      folder.name_from_page = true;
    }
  };
  name_from_page("f-code", "Secret feed");
  const auto answer = [&feed](const std::string& verb, Json args, bool may_read) { return AnswerList(ListOf(verb, std::move(args)), Context(may_read), feed); };
  reply = answer("folders.list", Json::MakeObject(), false);
  line = LineOf(reply);
  CheckEq(Keys(reply, "folders", "path"), "Live Folder,Live Folder/Reviews,Live Folder/Reviews/Old,Docs,Code,Lost,Twin,Twin,A,A/B", "no feed title in a path");
  Check(Has(line, R"("id":"f-code","name":"Live Folder")") && Has(line, R"("redacted":["folderName"])") && !Has(line, "Secret"), "nor in a name, and it is said: " + line);
  reply = answer("pins.list", Json::MakeObject(), false);
  line = LineOf(reply);
  CheckEq(Keys(reply, "pins", "folderPath"), "-,Live Folder,Live Folder/Reviews/Old,Docs,-", "nor in a pin's folder");
  Check(Has(line, R"("redacted":["url","title","folderName"])") && !Has(line, "Secret"), "pins list: " + line);
  line = LineOf(answer("tabs.list", Json::MakeObject(), false));
  Check(Has(line, R"("folderPath":"Live Folder/Reviews")") && Has(line, R"("redacted":["url","title","folderName"])") && !Has(line, "Secret"), "nor in a tab's: " + line);
  line = LineOf(answer("folders.list", Json::MakeObject(), true));
  Check(Has(line, R"("name":"Secret feed")") && Has(line, R"("path":"Secret feed/Reviews")") && !Has(line, "redacted"), "with tabs.read it is told: " + line);
  CheckEq(Keys(answer("pins.list", Object({{"folder", "Secret feed"}}), false), "pins", "id"), "refused: not_found", "not found by the hidden name");
  CheckEq(Keys(answer("pins.list", Object({{"folder", "secret feed/reviews"}}), false), "pins", "id"), "refused: not_found", "nor by a path through it");
  CheckEq(Keys(answer("pins.list", Object({{"folder", "Secret feed"}}), true), "pins", "id"), "p-code,p-deep", "found with tabs.read");
  CheckEq(Keys(answer("pins.list", Object({{"folder", "Live Folder"}}), false), "pins", "id"), "p-code,p-deep", "found by what is shown");
  line = LineOf(answer("pins.list", Object({{"folder", "Docs"}}), false));
  Check(Has(line, R"("redacted":["url","title"])"), "a reply without the folder says nothing of a name: " + line);
  line = LineOf(answer("folders.list", Object({{"space", "Home"}}), false));
  Check(!Has(line, "redacted"), "nor a Space without it: " + line);
  line = LineOf(answer("pins.list", Object({{"folder", "f-deep"}}), false));
  Check(Has(line, R"("redacted":["url","title","folderName"])"), "a folder inside it has the name in its path: " + line);
  // A feed's title that is another folder's name is not given away by two matches, and two hidden folders are told apart by their ids alone.
  name_from_page("f-code", "Docs");
  CheckEq(Keys(answer("pins.list", Object({{"folder", "Docs"}}), false), "pins", "id"), "p-docs", "the person's folder alone");
  Check(answer("pins.list", Object({{"folder", "Docs"}}), true).error.code == "ambiguous", "two with tabs.read");
  name_from_page("f-twin-1", "Secret one");
  name_from_page("f-twin-2", "Secret two");
  reply = answer("pins.list", Object({{"folder", "Live Folder"}, {"space", "s-home2"}}), false);
  Check(reply.error.code == "ambiguous" && !Has(LineOf(reply), "Secret"), "two hidden folders: " + LineOf(reply));
  CheckEq(Candidates(reply), "f-twin-1,f-twin-2", "their ids");

  g_section = "lists: size";
  BrowsingFacts many = facts;
  many.windows.resize(1);
  many.windows[0].tabs.clear();
  for (int i = 0; i < 200; ++i) many.windows[0].tabs.push_back(Tab("tab-" + std::to_string(i), "s-work"));
  ListContext context = Context(true);
  const size_t whole = LineOf(AnswerList(ListOf("tabs.list"), context, many)).size();
  context.limit = whole;
  Check(!Has(LineOf(AnswerList(ListOf("tabs.list"), context, many)), "truncated"), "a reply that fits exactly is whole");
  int wrong = 0;
  for (size_t limit = 300; limit < whole; limit += 97) {
    context.limit = limit;
    reply = AnswerList(ListOf("tabs.list"), context, many);
    line = LineOf(reply);
    const size_t kept = reply.data.Get("tabs")->items().size();
    const Json* omitted = reply.data.Get("omitted");
    // It fits, it can be read, it says what is missing, it keeps the first ones, and one more would not have fitted.
    if (line.size() > limit || !ParseServerLine(line).value || !reply.data.Get("truncated") || !omitted ||
        static_cast<size_t>(omitted->as_int()) + kept != 200 || (kept && reply.data.Get("tabs")->items().back().Get("id")->as_string() != "tab-" + std::to_string(kept - 1)) ||
        line.size() + 400 < limit) {
      ++wrong;
    }
  }
  Check(wrong == 0, "every cut is right: " + std::to_string(wrong));
  context.limit = whole - 1;
  reply = AnswerList(ListOf("tabs.list"), context, many);
  Check(LineOf(reply).size() <= whole - 1 && Has(LineOf(reply), R"("truncated":true,"omitted":1})"), "one byte short drops one tab: " + LineOf(reply).substr(0, 200));
  context.limit = 100;
  reply = AnswerList(ListOf("tabs.list"), context, many);
  Check(reply.ok && reply.data.Get("tabs")->items().empty() && reply.data.Get("omitted")->as_int() == 200, "no room for any");

  g_section = "lists: log";
  std::vector<std::string> lines;
  const auto logged = [&lines](int64_t seq, const std::string& profile, const std::string& address) {
    LogContext log;
    log.seq = seq;
    log.at = "2026-12-20T10:00:00.000Z";
    log.actor = "script:cli";
    log.client = "crescent 0.2.0";
    log.pid = 42;
    log.profile = profile;
    log.page_address = address;
    log.verdict = "ok";
    Request request = ListOf("status");
    lines.push_back(LogLine(log, request));
  };
  logged(1, "Default", "https://secret-site.example/a");
  logged(2, "Profile 1", "");
  logged(3, "Default", "");
  // What another program wrote into the file.
  lines.push_back(R"({"seq":4,"verb":"status","profile":"Default","url":"https://secret-forged.example","title":"Secret","seq_":1,"pid":"secret-pid","chat":null})");
  lines.push_back("{\"verb\":\"sta");
  lines.push_back("[1]");
  lines.push_back(R"({"seq":5})");
  const std::vector<std::string> acted = {R"({"seq":6,"verb":"tabs.close","profile":"Default","ids":["aaaa1111","bbbb2222"],"moreIds":3})",
                                          R"({"seq":7,"verb":"tabs.close","profile":"Default","ids":[{"title":"Secret"}],"moreIds":"secret"})"};
  line = LineOf(AnswerLog(ListOf("log"), Context(), acted));
  Check(Has(line, R"("ids":["aaaa1111","bbbb2222"],"moreIds":3})") && !Has(line, "Secret") && !Has(line, "secret"),
        "the ids of an action, and nothing else in their place: " + line);
  reply = AnswerLog(ListOf("log"), Context(), lines);
  line = LineOf(reply);
  CheckEq(Keys(reply, "lines", "seq"), "1,2,3,4", "the oldest first; what is no line of the log is left out");
  Check(Has(line, R"("redacted":["site"])") && !Has(line, "secret") && !Has(line, "Secret") && !Has(line, "\"site\":"), "no site without tabs.read: " + line);
  Check(Has(line, R"({"seq":4,"chat":null,"verb":"status","profile":"Default"})"), "only the log's own fields, of their own types: " + line);
  line = LineOf(AnswerLog(ListOf("log"), Context(true), lines));
  Check(Has(line, R"("site":"https://secret-site.example")") && !Has(line, "redacted") && !Has(line, "secret-forged"), "with tabs.read: " + line);
  Check(Has(line, R"({"seq":1,"at":"2026-12-20T10:00:00.000Z","actor":"script:cli","client":"crescent 0.2.0","pid":42,"exe":"","chat":null,"cause":"",)"),
        "a line as it was written: " + line);
  Request named = ListOf("log");
  named.profile = "Work";
  ListContext work = Context();
  work.profile_dir = "Profile 1";
  CheckEq(Keys(AnswerLog(named, work, lines), "lines", "seq"), "2", "a Profile named: its lines only");
  work.profile_dir.clear();
  CheckEq(Keys(AnswerLog(ListOf("log"), work, lines), "lines", "seq"), "1,2,3,4", "no Profile named and no window: every line");
  ListContext small = Context();
  small.limit = LineOf(AnswerLog(ListOf("log"), Context(), lines)).size() - 1;
  reply = AnswerLog(ListOf("log"), small, lines);
  CheckEq(Keys(reply, "lines", "seq"), "2,3,4", "a cut keeps the newest");
  Check(LineOf(reply).size() <= small.limit && reply.data.Get("omitted")->as_int() == 1, "and says so");
}

// ---- The tab and Space actions (actions.h) ----

constexpr const char* kToday = "aaaa1111-0000-4000-8000-000000000001";
constexpr const char* kTwin = "aaaa1111-0000-4000-8000-000000000002";  // begins as kToday does
constexpr const char* kPin = "bbbb2222-0000-4000-8000-000000000003";
constexpr const char* kFavorite = "cccc3333-0000-4000-8000-000000000004";
constexpr const char* kPane = "dddd4444-0000-4000-8000-000000000005";
constexpr const char* kSecond = "eeee5555-0000-4000-8000-000000000006";
constexpr const char* kPrivate = "ffff6666-0000-4000-8000-000000000007";
constexpr const char* kElsewhere = "99997777-0000-4000-8000-000000000008";

// What the browser is told to do, and what it says came of it.
struct FakeActions : ActionHost {
  OpenedTab OpenTab(const std::string& profile_dir, const std::string& window, const std::string& space, const std::string& url, bool background) override {
    calls.push_back("open " + profile_dir + " [" + window + "] [" + space + "] " + url + (background ? " behind" : ""));
    if (opens != OpenResult::kOpened) return {opens, "", "", ""};
    return {OpenResult::kOpened, "abcd0000-new", window.empty() ? "21" : window, url};
  }
  CloseOutcome CloseTab(const std::string& window, const std::string& id) override {
    calls.push_back("close " + window + " " + id.substr(0, 4));
    const auto found = closes.find(window + " " + id);
    return found == closes.end() ? CloseOutcome::kClosed : found->second;
  }
  bool MuteTab(const std::string& window, const std::string& id, bool muted) override {
    calls.push_back(std::string(muted ? "mute " : "unmute ") + window + " " + id.substr(0, 4));
    return !gone.contains(window);
  }
  SpaceMade CreateSpace(const std::string& profile_dir, const std::string& name) override {
    calls.push_back("new " + profile_dir + " " + name);
    return made;
  }
  bool SwitchSpace(const std::string& window, const std::string& space) override {
    calls.push_back("switch " + window + " " + space);
    return switches;
  }
  std::vector<std::string> MoveTabs(const std::string& window, const std::vector<std::string>& ids, const std::string& space, const std::string& folder,
                                    bool pin) override {
    std::string call = "move " + window + " ";
    std::vector<std::string> done;
    for (const std::string& id : ids) {
      call += (id == ids.front() ? "" : ",") + id.substr(0, 4);
      if (!stays.contains(id)) done.push_back(id);
    }
    calls.push_back(call + " " + space + " [" + folder + "] " + (pin ? "pin" : "as-is"));
    return done;
  }
  PinMade AddPin(const std::string& profile_dir, const NewPin& pin) override {
    calls.push_back("add " + profile_dir + " [" + pin.space + "] [" + pin.folder + "] [" + pin.name + "] " + pin.url + (pin.favorite ? " favorite" : ""));
    if (adds != PinResult::kMade) return {adds, "", ""};
    return {PinResult::kMade, "abcd0000-pin", pin.url};
  }
  FolderMade CreateFolder(const std::string& profile_dir, const std::string& space, const std::string& parent, const std::string& name) override {
    calls.push_back("folder " + profile_dir + " " + space + " [" + parent + "] " + name);
    if (folder_made != FolderResult::kMade) return {folder_made, ""};
    return {FolderResult::kMade, "abcd0000-folder"};
  }
  bool MoveFolder(const std::string& profile_dir, const std::string& folder, const std::string& parent) override {
    calls.push_back("into " + profile_dir + " " + folder + " [" + parent + "]");
    return folder_moves;
  }
  // The calls, and forgets them.
  std::string Calls() {
    std::string out;
    for (const std::string& call : calls) out += (out.empty() ? "" : "; ") + call;
    calls.clear();
    return out;
  }

  std::vector<std::string> calls;
  std::map<std::string, CloseOutcome> closes;  // "<window> <id>"
  std::set<std::string> gone;                  // windows whose tab is not there any more
  SpaceMade made{SpaceResult::kMade, "s-new"};
  OpenResult opens = OpenResult::kOpened;
  bool switches = true;
  std::set<std::string> stays;  // tabs the browser does not move
  PinResult adds = PinResult::kMade;
  FolderResult folder_made = FolderResult::kMade;
  bool folder_moves = true;
};

TabFacts Held(const std::string& id, const std::string& space) {
  TabFacts tab = Tab(id, space);
  tab.id = id;
  return tab;
}

// Window 3 is in front, then 7; a private window holds its own tab, and another Profile its own. The pin and the Favorite have a copy in 3 and in 7.
BrowsingFacts Actable() {
  BrowsingFacts facts;
  facts.spaces = {{"s-work", "Work", "", "", ""}, {"s-home", "Home", "", "", ""}, {"s-home2", "home", "", "", ""}};
  TabFacts today = Held(kToday, "s-work");
  today.active = today.on_screen = true;
  TabFacts pin = Held(kPin, "s-work");
  pin.pinned = true;
  TabFacts favorite = Held(kFavorite, "");
  favorite.pinned = favorite.favorite = true;
  TabFacts pane = Held(kPane, "s-work");
  pane.split = "split-1";
  TabFacts second = Held(kSecond, "s-home");
  second.active = true;
  const auto window = [](const std::string& id, const std::string& dir, const std::string& space, bool private_or_guest, std::vector<TabFacts> tabs) {
    WindowTabs out;
    out.id = id;
    out.profile_dir = dir;
    out.active_space = space;
    out.normal = true;
    out.private_or_guest = private_or_guest;
    out.tabs = std::move(tabs);
    return out;
  };
  facts.windows = {window("3", "Default", "s-work", false, {favorite, pin, today, Held(kTwin, "s-work"), pane}),
                   window("7", "Default", "s-home", false, {favorite, pin, second}),
                   window("9", "Default", "s-work", true, {Held(kPrivate, "s-work")}),
                   window("13", "Profile 1", "s-work", false, {Held(kElsewhere, "s-work")})};
  return facts;
}

std::vector<WindowFacts> ActionWindows() {
  return {{"Default", true, true, "9"}, {"Default", true, false, "3"}, {"Default", true, false, "7"}, {"Profile 1", true, false, "13"}};
}

struct Acted {
  Reply reply;
  ActionLog log;
  std::string line;
};

Acted Act(FakeActions& host, const std::string& verb, const Json& args, const std::string& window = std::string(), bool may_read = false,
          const BrowsingFacts& facts = Actable(), const std::string& profile_dir = "Default") {
  ListContext context = Context(may_read);
  context.profile_dir = profile_dir;
  Acted acted;
  acted.reply = RunAction(ListOf(verb, args), context, window, facts, host, &acted.log);
  acted.line = LineOf(acted.reply);
  return acted;
}

Json Ids(std::initializer_list<Json> ids) { return Object({{"ids", List(ids)}}); }

std::string Joined(const std::vector<std::string>& words) {
  std::string out;
  for (const std::string& word : words) out += (out.empty() ? "" : ",") + word;
  return out;
}

void Actions() {
  g_section = "actions: addresses";
  for (const char* good : {"https://example.com", "http://example.com/a?b=c#d", "HTTPS://Example.com/", "https://user@host:80/x", "http://[::1]:8080/",
                           "http://localhost", "https://example.com/javascript:x"}) {
    Check(IsOpenableAddress(good), std::string("opens: ") + good);
  }
  for (const char* bad : {"", "example.com", "//example.com", "javascript:alert(1)", "JavaScript:alert(1)", "file:///etc/passwd", "data:text/html,x",
                          "chrome://settings", "chrome-extension://abc/x.html", "about:blank", "view-source:https://example.com",
                          "blob:https://example.com/1", "ftp://example.com", "ws://example.com", "https:example.com", "http:/example.com", "http://",
                          "https:///path", "http://:80", "http://@", "http://user@/x", "http://?q", "http://#f", "https://exa mple.com",
                          "https://example.com\n", " https://example.com", "https://example.com/\t", "http://\\"}) {
    Check(!IsOpenableAddress(bad), std::string("does not open: ") + bad);
  }
  Check(!IsOpenableAddress(std::string_view("https://a\0b", 11)), "nor one with a zero byte");

  g_section = "actions: before any grant";
  const std::vector<ProfileFacts> profiles = {{"Default", "Personal", true, true}};
  const auto checked = [&profiles](const std::string& verb, const Json& args, std::string* capability) {
    std::string dir;
    const std::optional<Error> error = CheckRequest(ListOf(verb, args), profiles, &dir, capability);
    return error ? error->code : std::string();
  };
  std::string capability;
  CheckEq(checked("tabs.open", Object({{"url", "javascript:alert(1)"}}), &capability), "bad_args", "an address a script may not open");
  Check(capability.empty(), "and no grant is looked at");
  CheckEq(checked("tabs.open", Object({{"url", "https://example.com/"}}), &capability), "", "an address it may");
  CheckEq(capability, "open", "tabs open");
  CheckEq(checked("tabs.close", Ids({kToday}), &capability) + capability, "tabs.close", "tabs close");
  CheckEq(checked("tabs.archive", Ids({kToday}), &capability) + capability, "tabs.close", "tabs archive needs what close needs");
  CheckEq(checked("tabs.mute", Ids({kToday}), &capability) + capability, "organize", "tabs mute");
  CheckEq(checked("spaces.new", Object({{"name", "Trips"}}), &capability) + capability, "spaces.write", "spaces new");
  CheckEq(checked("spaces.switch", Object({{"space", "Work"}}), &capability) + capability, "spaces.write", "spaces switch");

  g_section = "actions: the window";
  const auto chosen = [](const std::string& verb, const Json& args, const std::string& dir = "Default", std::optional<std::string> profile = std::nullopt) {
    Request request = ListOf(verb, args);
    request.profile = std::move(profile);
    const std::optional<WindowChoice> choice = ChooseRequestWindow(request, dir, ActionWindows());
    if (!choice) return std::string("none");
    return choice->error ? choice->error->code : choice->id + " " + choice->profile_dir;
  };
  const Json address = Object({{"url", "https://example.com/"}});
  CheckEq(chosen("tabs.open", address), "3 Default", "the front normal window of the Profile, never the private one");
  CheckEq(chosen("tabs.open", Object({{"url", "https://example.com/"}, {"window", "7"}})), "7 Default", "the one asked for");
  CheckEq(chosen("tabs.open", Object({{"url", "https://example.com/"}, {"window", "9"}})), "private_window", "a private window is never a script's");
  CheckEq(chosen("tabs.open", Object({{"url", "https://example.com/"}, {"window", "13"}}), "Default", "Personal"), "not_found", "another Profile's window");
  CheckEq(chosen("tabs.open", Object({{"url", "https://example.com/"}, {"window", "new"}})), "none", "a new window is chosen by nobody");
  CheckEq(chosen("tabs.open", Object({{"url", "https://example.com/"}, {"window", "13"}})), "13 Profile 1", "with no Profile named, the window says it");
  CheckEq(chosen("spaces.switch", Object({{"space", "Work"}, {"window", "13"}})), "13 Profile 1", "for spaces switch too");
  CheckEq(chosen("spaces.switch", Object({{"space", "Work"}})), "3 Default", "spaces switch");
  CheckEq(chosen("spaces.switch", Object({{"space", "Work"}, {"window", "new"}})), "no_window", "which takes no new window");
  CheckEq(chosen("commands.run", Object({{"id", "tab.new"}})), "3 Default", "commands run");
  CheckEq(chosen("tabs.close", Ids({kToday})), "none", "an id says where its tab is");
  CheckEq(chosen("spaces.new", Object({{"name", "Trips"}})), "none", "spaces new");
  {
    const std::optional<WindowChoice> none = ChooseRequestWindow(ListOf("tabs.open", address), "Profile 2", ActionWindows());
    Check(none && none->error && Has(none->error->message, "--window new"), "with no window, tabs open says how to make one");
  }

  g_section = "actions: ids";
  const BrowsingFacts facts = Actable();
  const std::vector<const WindowTabs*> windows = ScriptWindows(facts, "Default");
  Check(windows.size() == 2 && windows[0]->id == "3" && windows[1]->id == "7", "the normal windows of the Profile");
  const auto found = [&windows](const std::vector<std::string>& wanted) {
    const NamedTabs named = FindTabs(wanted, windows);
    if (named.error) return named.error->code;
    std::string out;
    for (const NamedTab& tab : named.tabs) {
      out += (out.empty() ? "" : " ") + tab.id.substr(0, 4) + ":";
      for (const TabCopy& copy : tab.copies) out += copy.window + std::string(copy.pinned ? "p" : "") + (copy.favorite ? "f" : "") + (copy.split ? "s" : "");
    }
    return out;
  };
  CheckEq(found({kSecond}), "eeee:7", "the whole id");
  CheckEq(found({"EEEE5555"}), "eeee:7", "eight characters, without case");
  CheckEq(found({"eeee555"}), "not_found", "seven are too few");
  Check(Has(FindTabs({"eeee555"}, windows).error->message, "at least 8"), "and it says so");
  CheckEq(found({"active"}), "aaaa:3", "active: the front window's active tab");
  CheckEq(found({kPin, kFavorite}), "bbbb:3p7p cccc:3pf7pf", "a pin and a Favorite: a copy in each window, the front one first");
  CheckEq(found({kPane}), "dddd:3s", "a pane");
  CheckEq(found({kSecond, "eeee5555", kPin}), "eeee:7 bbbb:3p7p", "a tab named twice is acted on once");
  CheckEq(found({"aaaa1111"}), "ambiguous", "two ids begin so");
  CheckEq(found({kToday}), "aaaa:3", "the whole id is no beginning");
  {
    const NamedTabs both = FindTabs({"aaaa1111"}, windows);
    Check(both.error && both.error->candidates.items().size() == 2 && both.error->candidates.items()[0].Get("id")->as_string() == kToday &&
              !both.error->candidates.items()[0].Get("title"),
          "the candidates are the ids, and no more");
  }
  CheckEq(found({kPrivate}), "not_found", "a private window's tab is not there");
  CheckEq(found({kElsewhere}), "not_found", "nor another Profile's");
  CheckEq(found({kSecond, "12345678"}), "not_found", "one unknown id among good ones");
  Check(FindTabs({kSecond, "12345678"}, windows).tabs.empty() && Has(FindTabs({kSecond, "12345678"}, windows).error->message, "\"12345678\""),
        "no tab is named then, and the unknown one is");
  Check(FindTabs({"active"}, {}).error->code == "not_found", "no window, no active tab");
  Check(FindTabs({"active"}, ScriptWindows(Browsing(), "Default")).error->code == "not_found", "a window with no active tab");

  Check(IsIdShaped("active") && IsIdShaped("0f3a9c2e") && IsIdShaped("0F3A9C2E-11D4") && !IsIdShaped("0f3a9c2") && !IsIdShaped("0f3a9c2g") &&
            !IsIdShaped(std::string(37, 'a')) && IsIdShaped(std::string(36, 'a')) && !IsIdShaped(""),
        "what has the form of an id");

  CheckEq(found({kSecond, kPin, kSecond, kPin, kSecond}), "eeee:7 bbbb:3p7p", "a repeated id changes nothing, the first mention gives the order");

  g_section = "actions: the last tab of a group";
  {
    // Window 3 holds a group of two Today tabs, window 7 a group of one.
    BrowsingFacts grouped = Actable();
    for (const size_t at : {2u, 3u}) {
      grouped.windows[0].tabs[at].group = "g-both";
      grouped.windows[0].tabs[at].group_tabs = 2;
    }
    grouped.windows[1].tabs[2].group = "g-one";
    grouped.windows[1].tabs[2].group_tabs = 1;
    FakeActions fake;
    for (const char* verb : {"tabs.close", "tabs.archive"}) {
      Acted refused = Act(fake, verb, Ids({kSecond}), "", false, grouped);
      Check(refused.reply.error.code == "not_archivable" && Has(refused.reply.error.message, kSecond) && Has(refused.reply.error.message, "tab group"),
            std::string(verb) + " refuses the only tab of a group: " + refused.line);
      CheckEq(fake.Calls(), "", "and does nothing");
      refused = Act(fake, verb, Ids({kToday, kTwin}), "", false, grouped);
      Check(refused.reply.error.code == "not_archivable" && fake.Calls().empty(), std::string(verb) + " refuses a whole group: " + refused.line);
      refused = Act(fake, verb, Ids({kToday, kSecond}), "", false, grouped);
      Check(refused.reply.error.code == "not_archivable" && fake.Calls().empty(), "and then does nothing to the other tabs: " + refused.line);
      const Acted allowed = Act(fake, verb, Ids({kToday}), "", false, grouped);
      Check(allowed.reply.ok && fake.Calls() == "close 3 aaaa", std::string(verb) + " takes one of two tabs of a group: " + allowed.line);
      const Acted repeated = Act(fake, verb, Ids({kToday, kToday, "aaaa1111-0000-4000-8000-000000000001"}), "", false, grouped);
      Check(repeated.reply.ok && fake.Calls() == "close 3 aaaa", "a tab named three times counts once: " + repeated.line);
    }
    const Acted muted = Act(fake, "tabs.mute", Ids({kSecond}), "", false, grouped);
    Check(muted.reply.ok && fake.Calls() == "mute 7 eeee", "muting deletes no group: " + muted.line);
  }

  g_section = "actions: close and archive";
  FakeActions host;
  Acted acted = Act(host, "tabs.close", Ids({kSecond, kPin}));
  CheckEq(host.Calls(), "close 7 eeee; close 3 bbbb; close 7 bbbb", "each tab, and each copy of a pin, in order");
  host.closes = {{std::string("3 ") + kPin, CloseOutcome::kUnloaded}, {std::string("7 ") + kPin, CloseOutcome::kUnloaded}};
  acted = Act(host, "tabs.close", Ids({kSecond, kPin}));
  CheckEq(Keys(acted.reply, "tabs", "result"), "closed,unloaded", "a Today tab is closed and a pin unloaded: " + acted.line);
  CheckHas(acted.line, std::string(R"({"id":")") + kPin + R"(","result":"unloaded","windows":["3","7"]})", "with the windows of its copies");
  CheckEq(Joined(acted.log.ids), std::string(kSecond) + "," + kPin, "the log gets the whole ids");
  Check(!Has(acted.line, "secret") && !Has(acted.line, "Secret"), "a reply holds no address and no title: " + acted.line);
  host.Calls();

  acted = Act(host, "tabs.close", Ids({kSecond, "12345678"}));
  Check(!acted.reply.ok && acted.reply.error.code == "not_found" && host.Calls().empty() && acted.log.ids.empty(), "an unknown id: nothing is done");
  acted = Act(host, "tabs.close", Ids({kSecond, kPrivate}));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "a private window is never touched");
  acted = Act(host, "tabs.close", Ids({kElsewhere}));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "nor another Profile");
  acted = Act(host, "tabs.close", Ids({kElsewhere}), "", false, Actable(), "Profile 1");
  Check(acted.reply.ok && host.Calls() == "close 13 9999", "which is acted on when it is the target: " + acted.line);
  CheckHas(acted.line, "\"profile\":\"Profile 1\"", "and named");

  host.closes = {{std::string("7 ") + kSecond, CloseOutcome::kWaiting},
                 {std::string("3 ") + kPin, CloseOutcome::kKeptLoaded},
                 {std::string("7 ") + kPin, CloseOutcome::kKeptLoaded},
                 {std::string("3 ") + kToday, CloseOutcome::kGone}};
  acted = Act(host, "tabs.close", Ids({kSecond, kPin, kToday}));
  CheckEq(Keys(acted.reply, "tabs", "result"), "waiting,kept_loaded,refused", "what came of each: " + acted.line);
  Check(Has(acted.line, "is being asked before it is left") && Has(acted.line, "split view") && Has(acted.line, "keep loaded") && Has(acted.line, "closed before"), "and why: " + acted.line);
  host.closes = {{std::string("3 ") + kPin, CloseOutcome::kWaiting}, {std::string("7 ") + kPin, CloseOutcome::kUnloaded}};
  acted = Act(host, "tabs.close", Ids({kPin}));
  CheckEq(Keys(acted.reply, "tabs", "result"), "waiting", "one copy that waits is the tab's answer");
  host.closes = {{std::string("3 ") + kPin, CloseOutcome::kWaiting}};
  acted = Act(host, "tabs.close", Ids({kPin}));
  CheckEq(Keys(acted.reply, "tabs", "result"), "waiting", "also beside a copy that closed");
  host.closes = {{std::string("3 ") + kPin, CloseOutcome::kGone}, {std::string("7 ") + kPin, CloseOutcome::kUnloaded}};
  acted = Act(host, "tabs.close", Ids({kPin}));
  CheckHas(acted.line, R"("result":"unloaded","windows":["7"])", "a copy that went is not counted");
  host.closes.clear();
  host.Calls();

  acted = Act(host, "tabs.archive", Ids({kSecond, kToday}));
  CheckEq(Keys(acted.reply, "tabs", "result"), "archived,archived", "Today tabs are archived: " + acted.line);
  CheckEq(host.Calls(), "close 7 eeee; close 3 aaaa", "by the same close");
  for (const auto& [id, what] : {std::pair<const char*, const char*>{kPin, "is a pin"}, {kFavorite, "is a Favorite"}, {kPane, "a pane of a split view"}}) {
    acted = Act(host, "tabs.archive", Ids({kSecond, id}));
    Check(!acted.reply.ok && acted.reply.error.code == "not_archivable" && Has(acted.reply.error.message, id) && Has(acted.reply.error.message, what),
          std::string("tabs archive refuses what ") + what + ": " + acted.line);
    CheckEq(host.Calls(), "", "and does nothing, to the Today tab before it too");
    CheckEq(Joined(acted.log.ids), std::string(kSecond) + "," + id, "the log says what was asked");
  }
  host.closes = {{std::string("3 ") + kPane, CloseOutcome::kClosed}};
  acted = Act(host, "tabs.close", Ids({kPane}));
  CheckEq(Keys(acted.reply, "tabs", "result"), "closed", "tabs close takes a pane, as Cmd+W does");
  host.Calls();

  g_section = "actions: mute";
  acted = Act(host, "tabs.mute", Ids({kPin, kSecond}));
  CheckEq(host.Calls(), "mute 3 bbbb; mute 7 bbbb; mute 7 eeee", "every copy is muted");
  CheckEq(Keys(acted.reply, "tabs", "result"), "muted,muted", acted.line);
  acted = Act(host, "tabs.mute", Object({{"ids", List({kPin})}, {"off", true}}));
  CheckEq(host.Calls(), "unmute 3 bbbb; unmute 7 bbbb", "--off unmutes each");
  CheckEq(Keys(acted.reply, "tabs", "result"), "unmuted", acted.line);
  host.gone = {"3"};
  acted = Act(host, "tabs.mute", Ids({kPin, kToday}));
  Check(Has(acted.line, R"("result":"muted","windows":["7"])") && Keys(acted.reply, "tabs", "result") == "muted,refused", "what was not there: " + acted.line);
  host.gone.clear();
  host.Calls();
  acted = Act(host, "tabs.mute", Ids({kSecond, "12345678"}));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "nothing is muted when an id is unknown");

  g_section = "actions: tabs open";
  const auto open = [](std::initializer_list<std::pair<const char*, Json>> more) {
    Json args = Object({{"url", "https://secret-new.example/page"}});
    for (const auto& [key, value] : more) args.Set(key, value);
    return args;
  };
  acted = Act(host, "tabs.open", open({}), "3");
  CheckEq(host.Calls(), "open Default [3] [] https://secret-new.example/page", "in the window chosen, in its own Space");
  CheckEq(acted.line, R"({"v":1,"id":"1","ok":true,"data":{"id":"abcd0000-new","window":"3","profile":"Default","redacted":["url"]}})",
          "without tabs.read the reply holds no address");
  CheckEq(acted.log.tab, "abcd0000-new", "the log gets the new tab");
  CheckEq(Joined(acted.log.ids), "abcd0000-new", "and its id");
  acted = Act(host, "tabs.open", open({}), "3", true);
  CheckHas(acted.line, "\"url\":\"https://secret-new.example/page\"", "with tabs.read it does");
  Check(!Has(acted.line, "redacted"), "and says nothing is left out");
  host.Calls();
  acted = Act(host, "tabs.open", open({{"space", "Work"}, {"background", true}}), "7");
  CheckEq(host.Calls(), "open Default [7] [s-work] https://secret-new.example/page behind", "in the Space asked for, behind");
  acted = Act(host, "tabs.open", open({{"space", "active"}}), "7");
  CheckEq(host.Calls(), "open Default [7] [s-work] https://secret-new.example/page", "active: the front window's Space");
  acted = Act(host, "tabs.open", open({{"window", "new"}}));
  CheckEq(host.Calls(), "open Default [] [s-work] https://secret-new.example/page", "a new window shows the front one's Space");
  CheckHas(acted.line, "\"window\":\"21\"", "and is named");
  acted = Act(host, "tabs.open", open({{"window", "new"}, {"space", "s-home"}}));
  CheckEq(host.Calls(), "open Default [] [s-home] https://secret-new.example/page", "or the one asked for");
  acted = Act(host, "tabs.open", open({{"space", "Home"}}), "3");
  CheckEq(host.Calls(), "open Default [3] [s-home] https://secret-new.example/page", "a name matched exactly");
  acted = Act(host, "tabs.open", open({{"space", "HOME"}}), "3");
  Check(acted.reply.error.code == "ambiguous" && Candidates(acted.reply) == "s-home,s-home2" && host.Calls().empty(), "two Spaces: " + acted.line);
  acted = Act(host, "tabs.open", open({{"space", "Trips"}}), "3");
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "no such Space: " + acted.line);
  for (const char* window : {"", "9", "13", "404"}) {
    acted = Act(host, "tabs.open", open({}), window);
    Check(acted.reply.error.code == "no_window" && host.Calls().empty(), std::string("no tab is opened in window \"") + window + "\": " + acted.line);
  }
  acted = Act(host, "tabs.open", Object({{"url", "file:///etc/passwd"}}), "3");
  Check(acted.reply.error.code == "bad_args" && host.Calls().empty() && !Has(acted.line, "passwd"), "no other scheme reaches the browser: " + acted.line);
  host.opens = OpenResult::kNoWindow;
  acted = Act(host, "tabs.open", open({}), "3");
  Check(acted.reply.error.code == "no_window" && acted.log.tab.empty(), "a tab that could not be opened: " + acted.line);
  host.opens = OpenResult::kNotLoaded;
  acted = Act(host, "tabs.open", open({}), "3");
  Check(acted.reply.error.code == "navigation_failed" && acted.log.tab.empty() && acted.log.ids.empty() && !Has(acted.line, "secret"),
        "an address the browser does not start to load is no success: " + acted.line);
  host.opens = OpenResult::kOpened;
  host.Calls();

  g_section = "actions: spaces new";
  const Json named = Object({{"name", "Trips"}});
  const Json shown = Object({{"name", "Trips"}, {"switch", true}});
  acted = Act(host, "spaces.new", named);
  CheckEq(host.Calls(), "new Default Trips", "made, and no window switched");
  CheckEq(acted.line, R"({"v":1,"id":"1","ok":true,"data":{"id":"s-new","profile":"Default","switched":false}})", "the reply");
  CheckEq(Joined(acted.log.ids), "s-new", "the log gets the Space's id");
  acted = Act(host, "spaces.new", shown);
  CheckEq(host.Calls(), "new Default Trips; switch 3 s-new", "--switch switches the front window");
  CheckHas(acted.line, R"("switched":true,"window":"3")", "and says which");
  host.switches = false;
  acted = Act(host, "spaces.new", shown);
  Check(acted.reply.ok && Has(acted.line, "\"switched\":false") && Has(acted.line, "\"why\":"), "made, and not switched: " + acted.line);
  host.switches = true;
  host.Calls();
  BrowsingFacts empty = Actable();
  empty.windows.clear();
  acted = Act(host, "spaces.new", shown, "", false, empty);
  Check(acted.reply.error.code == "no_window" && host.Calls().empty(), "with no window to switch nothing is made: " + acted.line);
  acted = Act(host, "spaces.new", named, "", false, empty);
  Check(acted.reply.ok && host.Calls() == "new Default Trips", "without --switch a Profile with no window takes a Space");
  for (const auto& [result, code] : {std::pair<SpaceResult, const char*>{SpaceResult::kBadName, "invalid_name"},
                                     {SpaceResult::kLimit, "limit_reached"},
                                     {SpaceResult::kNotWritable, "internal"}}) {
    host.made = {result, ""};
    acted = Act(host, "spaces.new", shown);
    CheckEq(acted.reply.error.code, code, "what was not made: " + acted.line);
    CheckEq(host.Calls(), "new Default Trips", "and nothing is switched");
  }
  host.made = {SpaceResult::kMade, "s-new"};

  g_section = "actions: spaces switch";
  const auto to = [](const char* space) { return Object({{"space", space}}); };
  acted = Act(host, "spaces.switch", to("Work"), "7");
  CheckEq(host.Calls(), "switch 7 s-work", "by name, in the window chosen");
  CheckEq(acted.line, R"({"v":1,"id":"1","ok":true,"data":{"id":"s-work","name":"Work","window":"7","profile":"Default"}})", "the reply");
  CheckEq(Joined(acted.log.ids), "s-work", "the log gets the Space's id");
  Act(host, "spaces.switch", to("s-home2"), "3");
  CheckEq(host.Calls(), "switch 3 s-home2", "by id");
  Act(host, "spaces.switch", to("work"), "3");
  CheckEq(host.Calls(), "switch 3 s-work", "without case");
  Act(host, "spaces.switch", to("active"), "7");
  CheckEq(host.Calls(), "switch 7 s-work", "active: the front window's Space");
  acted = Act(host, "spaces.switch", to("HOME"), "3");
  Check(acted.reply.error.code == "ambiguous" && host.Calls().empty(), "two Spaces of one name: " + acted.line);
  acted = Act(host, "spaces.switch", to("Trips"), "3");
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "no such Space: " + acted.line);
  for (const char* window : {"", "9", "13"}) {
    acted = Act(host, "spaces.switch", to("Work"), window);
    Check(acted.reply.error.code == "no_window" && host.Calls().empty(), std::string("window \"") + window + "\" is not switched");
  }
  host.switches = false;
  acted = Act(host, "spaces.switch", to("Work"), "3");
  CheckEq(acted.reply.error.code, "command_disabled", "a window that cannot change Spaces");
  host.switches = true;
  host.Calls();

  g_section = "actions: no Profile";
  for (const char* verb : {"tabs.close", "spaces.new"}) {
    acted = Act(host, verb, std::string(verb) == "tabs.close" ? Ids({kToday}) : Object({{"name", "Trips"}}), "", false, Actable(), "");
    Check(acted.reply.error.code == "no_window" && host.Calls().empty(), std::string(verb) + " with no Profile to act in: " + acted.line);
  }
  acted = Act(host, "tabs.close", Ids({kToday}), "", false, empty);
  Check(acted.reply.error.code == "no_window" && host.Calls().empty(), "a Profile with no window has no tab: " + acted.line);
  Check(IsAction("tabs.open") && IsAction("spaces.switch") && !IsAction("tabs.list") && !IsAction("commands.run"), "the actions");
  for (const char* verb : {"tabs.move", "pins.add", "pin", "pins.move", "folders.new", "folders.move"}) {
    // An action is what the browser reads before it sets the change origin.
    Check(IsAction(verb), std::string("an action: ") + verb);
  }
}

constexpr const char* kLive = "abab1212-0000-4000-8000-000000000009";
constexpr const char* kGrouped = "cdcd3434-0000-4000-8000-000000000010";

// Actable(), with folders: the pin is in Docs, window 3 also holds a Live Folder's item and a tab of a tab group.
BrowsingFacts Organizable() {
  BrowsingFacts facts = Actable();
  facts.folders = {{"f-code", "Code", "s-work", "", false},       {"f-reviews", "Reviews", "s-work", "f-code", false},
                   {"f-old", "Old", "s-work", "f-reviews", false}, {"f-docs", "Docs", "s-work", "", false},
                   {"f-feed", "Secret feed", "s-work", "", true},  {"f-home", "Code", "s-home", "", false},
                   {"f-home-only", "Garden", "s-home", "", false}, {"f-twin-1", "Twin", "s-home2", "", false},
                   {"f-twin-2", "Twin", "s-home2", "", false}};
  facts.windows[0].tabs[1].folder = "f-docs";  // the pin, as window 3 holds it
  facts.windows[1].tabs[1].folder = "f-docs";
  TabFacts live = Held(kLive, "s-work");
  live.pinned = live.live_row = true;
  live.folder = "f-feed";
  TabFacts grouped = Held(kGrouped, "s-work");
  grouped.group = "g";
  grouped.group_tabs = 3;
  facts.windows[0].tabs.push_back(live);
  facts.windows[0].tabs.push_back(grouped);
  return facts;
}

Acted Organise(FakeActions& host, const std::string& verb, const Json& args, bool may_read = false, const BrowsingFacts& facts = Organizable()) {
  return Act(host, verb, args, std::string(), may_read, facts);
}

// The ids of an ambiguous refusal's candidates, and their names.
std::string Named(const Reply& reply) {
  std::string out;
  for (const Json& item : reply.error.candidates.items()) {
    out += (out.empty() ? "" : ",") + item.Get("id")->as_string() + "=" + item.Get("name")->as_string();
  }
  return out;
}

void Organising() {
  g_section = "organise: before any grant";
  const std::vector<ProfileFacts> profiles = {{"Default", "Personal", true, true}};
  const auto checked = [&profiles](const std::string& verb, const Json& args) {
    std::string dir, capability;
    const std::optional<Error> error = CheckRequest(ListOf(verb, args), profiles, &dir, &capability);
    return error ? error->code : capability;
  };
  const Json address = Json("https://example.com/");
  CheckEq(checked("tabs.move", Object({{"ids", List({kToday})}, {"space", "Work"}})), "organize", "tabs move");
  CheckEq(checked("pins.add", Object({{"url", address}})), "pins.add", "pins add");
  CheckEq(checked("pin", Object({{"tab", "active"}})), "organize", "pin");
  CheckEq(checked("pins.move", Object({{"id", kPin}, {"space", "Work"}})), "organize", "pins move to a Space");
  CheckEq(checked("pins.move", Object({{"id", kPin}, {"folder", ""}})), "organize", "pins move out of a folder");
  CheckEq(checked("folders.new", Object({{"name", "Trips"}})), "pins.add", "folders new");
  CheckEq(checked("folders.move", Object({{"folder", "Code"}, {"parent", ""}})), "organize", "folders move");
  for (const char* bad : {"javascript:alert(1)", "file:///etc/hosts", "example.com", "chrome://settings"}) {
    CheckEq(checked("pins.add", Object({{"url", bad}})), "bad_args", std::string("pins add does not take ") + bad);
  }
  Check(Has(BadAddress("pins add").message, "pins add takes"), "and says which verb");
  CheckEq(checked("pins.add", Object({{"url", address}, {"favorite", true}, {"space", "Work"}})), "bad_args", "a Favorite has no Space to be given");
  CheckEq(checked("pins.add", Object({{"url", address}, {"favorite", true}, {"folder", "Code"}})), "bad_args", "nor a folder");
  CheckEq(checked("pins.add", Object({{"url", address}, {"favorite", false}, {"space", "Work"}})), "pins.add", "unless it is not one");
  CheckEq(checked("pin", Json::MakeObject()), "bad_args", "pin names its tab");
  CheckEq(checked("pins.move", Object({{"id", kPin}})), "bad_args", "pins move says where");

  FakeActions host;
  g_section = "organise: tabs move";
  const auto move = [](std::initializer_list<Json> ids, const char* space, std::optional<const char*> folder = std::nullopt, bool pin = false) {
    Json args = Object({{"ids", List(ids)}, {"space", space}});
    if (folder) args.Set("folder", *folder);
    if (pin) args.Set("pin", true);
    return args;
  };
  Acted acted = Organise(host, "tabs.move", move({kToday}, "Home"));
  CheckEq(host.Calls(), "move 3 aaaa s-home [] as-is", "a Today tab stays one in another Space");
  CheckEq(acted.line, std::string(R"({"v":1,"id":"1","ok":true,"data":{"profile":"Default","space":"s-home","tabs":[{"id":")") + kToday +
                          R"(","result":"moved","window":"3"}]}})", "the reply");
  CheckEq(Joined(acted.log.ids), kToday, "the log gets the tab");
  acted = Organise(host, "tabs.move", move({kToday}, "Work"));
  CheckEq(Keys(acted.reply, "tabs", "result") + " " + host.Calls(), "unchanged ", "a Today tab already in that Space");
  acted = Organise(host, "tabs.move", move({kToday}, "Work", std::nullopt, true));
  CheckEq(host.Calls(), "move 3 aaaa s-work [] pin", "--pin");
  CheckEq(Keys(acted.reply, "tabs", "result"), "pinned", "a Today tab that becomes a pin");
  Organise(host, "tabs.move", move({kToday}, "Work", "Code/Reviews"));
  CheckEq(host.Calls(), "move 3 aaaa s-work [f-reviews] pin", "a folder holds pins");
  Organise(host, "tabs.move", move({kToday}, "Work", "code/REVIEWS"));
  CheckEq(host.Calls(), "move 3 aaaa s-work [f-reviews] pin", "a path without case");
  Organise(host, "tabs.move", move({kToday}, "Work", "f-old"));
  CheckEq(host.Calls(), "move 3 aaaa s-work [f-old] pin", "by id");
  Organise(host, "tabs.move", move({kToday}, "Work", ""));
  CheckEq(host.Calls(), "move 3 aaaa s-work [] pin", "an empty folder is the top of the Space, as a pin");
  Organise(host, "tabs.move", move({kToday}, "Home", "Code"));
  CheckEq(host.Calls(), "move 3 aaaa s-home [f-home] pin", "the folder of the Space asked for");
  for (const char* gone : {"Reviews", "Garden", "f-home-only", "Nope"}) {
    acted = Organise(host, "tabs.move", move({kToday}, "Work", gone));
    Check(acted.reply.error.code == "not_found" && host.Calls().empty(), std::string("no such folder in Work: ") + gone + " " + acted.line);
  }
  acted = Organise(host, "tabs.move", move({kToday}, "s-home2", "Twin"));
  Check(acted.reply.error.code == "ambiguous" && host.Calls().empty(), "two folders of one path: " + acted.line);
  CheckEq(Named(acted.reply), "f-twin-1=Twin,f-twin-2=Twin", "with the candidates");
  acted = Organise(host, "tabs.move", move({kToday}, "HOME"));
  Check(acted.reply.error.code == "ambiguous" && host.Calls().empty(), "two Spaces of one name: " + acted.line);
  acted = Organise(host, "tabs.move", move({kToday}, "Trips"));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "no such Space: " + acted.line);

  acted = Organise(host, "tabs.move", move({kPin}, "Work", "Docs"));
  CheckEq(Keys(acted.reply, "tabs", "result") + " " + host.Calls(), "unchanged ", "a pin already in that place");
  acted = Organise(host, "tabs.move", move({kPin}, "Work"));
  CheckEq(host.Calls(), "move 3 bbbb s-work [] as-is", "without a folder a pin goes to the top, once, in the window used last");
  CheckEq(Keys(acted.reply, "tabs", "result"), "moved", "moved");
  Organise(host, "tabs.move", move({kPin}, "Home"));
  CheckEq(host.Calls(), "move 3 bbbb s-home [] as-is", "a pin stays a pin in another Space");
  // What the browser is asked does not depend on the order of the ids: one call a window, the window used last first, its tabs as its strip holds them.
  acted = Organise(host, "tabs.move", move({kToday, kSecond, kPin}, "Home", std::nullopt, true));
  CheckEq(host.Calls(), "move 3 bbbb,aaaa s-home [] pin; move 7 eeee s-home [] pin", "one call a window");
  CheckEq(Keys(acted.reply, "tabs", "result"), "pinned,pinned,moved", "each by what it was, in the order asked");
  CheckEq(Keys(acted.reply, "tabs", "id"), std::string(kToday) + "," + kSecond + "," + kPin, "and the reply is in that order");
  acted = Organise(host, "tabs.move", move({kPin, kSecond, kToday}, "Home", std::nullopt, true));
  CheckEq(host.Calls(), "move 3 bbbb,aaaa s-home [] pin; move 7 eeee s-home [] pin", "and the same in another order");
  CheckEq(Keys(acted.reply, "tabs", "result"), "moved,pinned,pinned", "answered in the order asked");
  Organise(host, "tabs.move", move({kSecond, kTwin}, "Home", std::nullopt, true));
  CheckEq(host.Calls(), "move 3 aaaa s-home [] pin; move 7 eeee s-home [] pin", "the window used last is asked first, wherever its tab sits in the strip");
  for (const bool pin_first : {true, false}) {
    Organise(host, "tabs.move", pin_first ? move({kPin, kToday}, "Home") : move({kToday, kPin}, "Home"));
    CheckEq(host.Calls(), "move 3 bbbb,aaaa s-home [] as-is", "a pin and a Today tab move together, whichever is named first");
  }
  acted = Organise(host, "tabs.move", move({kSecond, kToday}, "Home"));
  CheckEq(Keys(acted.reply, "tabs", "result") + " " + host.Calls(), "unchanged,moved move 3 aaaa s-home [] as-is", "one is there already");
  host.stays = {kToday};
  acted = Organise(host, "tabs.move", move({kToday, kTwin}, "Home"));
  CheckEq(Keys(acted.reply, "tabs", "result"), "refused,moved", "what the browser did not move is said");
  host.stays.clear();
  host.Calls();

  for (const auto& [id, what] : std::initializer_list<std::pair<const char*, const char*>>{
           {kFavorite, "a Favorite"}, {kPane, "a split view"}, {kGrouped, "a tab group"}, {kLive, "a Live Folder"}}) {
    acted = Organise(host, "tabs.move", move({kToday, id}, "Home"));
    Check(acted.reply.error.code == "bad_args" && Has(acted.reply.error.message, id) && Has(acted.reply.error.message, what) && host.Calls().empty(),
          std::string("not moved, and nothing else is either: ") + what + " " + acted.line);
  }
  for (const char* unknown : {"99999999", kPrivate, kElsewhere}) {
    acted = Organise(host, "tabs.move", move({kToday, unknown}, "Home"));
    Check(acted.reply.error.code == "not_found" && host.Calls().empty(), std::string("no such tab, so nothing is done: ") + unknown + " " + acted.line);
  }
  acted = Organise(host, "tabs.move", move({kToday}, "Home"), false, BrowsingFacts());
  Check(acted.reply.error.code == "no_window" && host.Calls().empty(), "no window: " + acted.line);

  g_section = "organise: pin";
  const auto pin = [](const char* tab, std::optional<const char*> folder = std::nullopt) {
    Json args = Object({{"tab", tab}});
    if (folder) args.Set("folder", *folder);
    return args;
  };
  acted = Organise(host, "pin", pin(kToday));
  CheckEq(host.Calls(), "move 3 aaaa s-work [] pin", "a Today tab is pinned in its Space");
  CheckEq(acted.line, std::string(R"({"v":1,"id":"1","ok":true,"data":{"profile":"Default","space":"s-work","tabs":[{"id":")") + kToday +
                          R"(","result":"pinned","window":"3"}]}})", "the reply");
  Organise(host, "pin", pin("active", "Code"));
  CheckEq(host.Calls(), "move 3 aaaa s-work [f-code] pin", "into a folder of its Space");
  Organise(host, "pin", pin(kSecond, "Code"));
  CheckEq(host.Calls(), "move 7 eeee s-home [f-home] pin", "of the tab's own Space, whatever the front window shows");
  acted = Organise(host, "pin", pin(kSecond, "Docs"));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "no folder of another Space: " + acted.line);
  for (const std::optional<const char*> folder : {std::optional<const char*>(), std::optional<const char*>("Docs"), std::optional<const char*>("")}) {
    acted = Organise(host, "pin", pin(kPin, folder));
    CheckEq(Keys(acted.reply, "tabs", "result") + " " + host.Calls(), "unchanged ", "a pin already, and nothing unpins it: " + acted.line);
  }
  acted = Organise(host, "pin", pin(kPin, "Code"));
  Check(acted.reply.error.code == "bad_args" && Has(acted.reply.error.message, "pins move") && host.Calls().empty(), "another folder is a move: " + acted.line);
  acted = Organise(host, "pin", pin(kFavorite));
  CheckEq(Keys(acted.reply, "tabs", "result") + " " + host.Calls(), "unchanged ", "a Favorite is pinned: " + acted.line);
  acted = Organise(host, "pin", pin(kFavorite, "Code"));
  Check(acted.reply.error.code == "bad_args" && host.Calls().empty(), "and is in no folder: " + acted.line);
  for (const char* id : {kPane, kGrouped}) {
    acted = Organise(host, "pin", pin(id));
    Check(acted.reply.error.code == "bad_args" && host.Calls().empty(), std::string("not pinned: ") + id + " " + acted.line);
  }
  acted = Organise(host, "pin", pin(kPrivate));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "never a private window's tab");

  g_section = "organise: pins move";
  const auto repin = [](const char* id, std::optional<const char*> space, std::optional<const char*> folder) {
    Json args = Object({{"id", id}});
    if (space) args.Set("space", *space);
    if (folder) args.Set("folder", *folder);
    return args;
  };
  acted = Organise(host, "pins.move", repin(kPin, std::nullopt, "Code"));
  CheckEq(host.Calls(), "move 3 bbbb s-work [f-code] pin", "into a folder of its Space");
  CheckEq(Keys(acted.reply, "pins", "result"), "moved", "the reply names pins");
  Organise(host, "pins.move", repin(kPin, "Home", std::nullopt));
  CheckEq(host.Calls(), "move 3 bbbb s-home [] pin", "to another Space");
  Organise(host, "pins.move", repin(kPin, "Home", "Code"));
  CheckEq(host.Calls(), "move 3 bbbb s-home [f-home] pin", "into a folder of that Space");
  Organise(host, "pins.move", repin(kPin, std::nullopt, ""));
  CheckEq(host.Calls(), "move 3 bbbb s-work [] pin", "out of its folder");
  Organise(host, "pins.move", repin(kPin, "Work", std::nullopt));
  CheckEq(host.Calls(), "move 3 bbbb s-work [] pin", "the top of its own Space");
  acted = Organise(host, "pins.move", repin(kPin, std::nullopt, "Garden"));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "a folder elsewhere needs --space: " + acted.line);
  for (const char* id : {kToday, kFavorite, kLive}) {
    acted = Organise(host, "pins.move", repin(id, "Home", std::nullopt));
    Check(acted.reply.error.code == "bad_args" && host.Calls().empty(), std::string("not a pin to move: ") + id + " " + acted.line);
  }
  acted = Organise(host, "pins.move", repin(kElsewhere, "Home", std::nullopt));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "never another Profile's");

  g_section = "organise: a pin no window holds";
  const char* const kUnopened = "12345678-0000-4000-8000-00000000000a";
  BrowsingFacts kept = Organizable();
  kept.pins = {{kPin, "s-work", "f-docs", "", "", "", "", false, false}, {kUnopened, "s-home", "f-home", "", "", "", "", false, false}};
  for (const char* named : {kUnopened, "12345678"}) {
    acted = Organise(host, "pins.move", repin(named, "Work", "Code"), false, kept);
    Check(acted.reply.ok && host.Calls().empty() && Keys(acted.reply, "pins", "result") == "refused" && Has(acted.line, "not open in any window"),
          "it is answered for, not moved: " + acted.line);
    CheckEq(Joined(acted.log.ids), kUnopened, "and logged");
  }
  acted = Organise(host, "pins.move", repin(kUnopened, "Home", "Code"), false, kept);
  CheckEq(Keys(acted.reply, "pins", "result") + " " + host.Calls(), "unchanged ", "where it is already");
  acted = Organise(host, "pins.move", repin(kUnopened, "Trips", std::nullopt), false, kept);
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "what is asked is still checked: " + acted.line);
  Organise(host, "pins.move", repin(kPin, "Home", std::nullopt), false, kept);
  CheckEq(host.Calls(), "move 3 bbbb s-home [] pin", "a pin a window holds is taken from the window");

  g_section = "organise: the longest address";
  CheckEq(std::to_string(kMaxPinAddressBytes), "64489", "what the session writer keeps of a saved address");
  const Error longer = LongPinAddress();
  Check(longer.code == "bad_args" && Has(longer.message, "pins add takes") && Has(longer.message, "64489"), longer.message);

  g_section = "organise: pins add";
  const auto add = [](std::initializer_list<std::pair<const char*, Json>> members) {
    Json args = Object({{"url", "https://example.com/a"}});
    for (const auto& member : members) args.Set(member.first, member.second);
    return args;
  };
  acted = Organise(host, "pins.add", add({}));
  CheckEq(host.Calls(), "add Default [s-work] [] [] https://example.com/a", "in the Space the front window shows");
  CheckEq(acted.line, R"({"v":1,"id":"1","ok":true,"data":{"id":"abcd0000-pin","profile":"Default","space":"s-work","favorite":false,"redacted":["url"]}})",
          "without tabs.read the reply holds no address");
  CheckEq(Joined(acted.log.ids), "abcd0000-pin", "the log gets the new pin");
  acted = Organise(host, "pins.add", add({}), true);
  Check(Has(acted.line, R"("url":"https://example.com/a")") && !Has(acted.line, "redacted"), "with it, it does: " + acted.line);
  host.Calls();
  acted = Organise(host, "pins.add", add({{"space", "Home"}, {"folder", "Code"}, {"name", "Mine"}}));
  CheckEq(host.Calls(), "add Default [s-home] [f-home] [Mine] https://example.com/a", "Space, folder and name");
  Check(Has(acted.line, R"("folder":"f-home")"), "the reply names the folder's id: " + acted.line);
  Organise(host, "pins.add", add({{"folder", "Garden"}}));
  CheckEq(host.Calls(), "add Default [s-home] [f-home-only] [] https://example.com/a", "with no --space the folder says the Space");
  acted = Organise(host, "pins.add", add({{"folder", "Code"}}));
  Check(acted.reply.error.code == "ambiguous" && host.Calls().empty(), "a path two Spaces have: " + acted.line);
  CheckEq(Named(acted.reply), "f-code=Code,f-home=Code", "both, with their ids");
  acted = Organise(host, "pins.add", add({{"favorite", true}}));
  CheckEq(host.Calls(), "add Default [s-work] [] [] https://example.com/a favorite", "a Favorite");
  Check(!Has(acted.line, "\"space\"") && Has(acted.line, R"("favorite":true)"), "which is in every Space: " + acted.line);
  for (const auto& [result, code] : std::initializer_list<std::pair<PinResult, const char*>>{
           {PinResult::kNoWindow, "no_window"}, {PinResult::kBadName, "invalid_name"}, {PinResult::kNotWritable, "internal"}}) {
    host.adds = result;
    acted = Organise(host, "pins.add", add({}));
    Check(acted.reply.error.code == code && acted.log.ids.empty(), std::string("no pin: ") + code + " " + acted.line);
  }
  host.adds = PinResult::kMade;
  host.Calls();
  acted = Organise(host, "pins.add", add({}), false, BrowsingFacts());
  Check(acted.reply.error.code == "no_window" && host.Calls().empty(), "no window to hold it: " + acted.line);

  g_section = "organise: folders new";
  const auto folder = [](std::initializer_list<std::pair<const char*, Json>> members) {
    Json args = Object({{"name", "Reading"}});
    for (const auto& member : members) args.Set(member.first, member.second);
    return args;
  };
  acted = Organise(host, "folders.new", folder({}));
  CheckEq(host.Calls(), "folder Default s-work [] Reading", "at the top of the Space the front window shows");
  CheckEq(acted.line, R"({"v":1,"id":"1","ok":true,"data":{"id":"abcd0000-folder","profile":"Default","space":"s-work"}})", "the reply, with the new id");
  CheckEq(Joined(acted.log.ids), "abcd0000-folder", "the log gets it");
  acted = Organise(host, "folders.new", folder({{"parent", "Code/Reviews"}}));
  CheckEq(host.Calls(), "folder Default s-work [f-reviews] Reading", "inside another");
  CheckEq(Joined(acted.log.ids), "abcd0000-folder,f-reviews", "both are logged");
  Organise(host, "folders.new", folder({{"parent", "Garden"}}));
  CheckEq(host.Calls(), "folder Default s-home [f-home-only] Reading", "the parent says the Space");
  Organise(host, "folders.new", folder({{"space", "Home"}, {"parent", "Code"}}));
  CheckEq(host.Calls(), "folder Default s-home [f-home] Reading", "within --space");
  Organise(host, "folders.new", folder({{"parent", ""}}));
  CheckEq(host.Calls(), "folder Default s-work [] Reading", "an empty parent is the top");
  acted = Organise(host, "folders.new", folder({{"parent", "Code"}}));
  Check(acted.reply.error.code == "ambiguous" && host.Calls().empty(), "two parents of one path: " + acted.line);
  acted = Organise(host, "folders.new", folder({{"space", "Home"}, {"parent", "Docs"}}));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "a parent of another Space than asked: " + acted.line);
  BrowsingFacts closed = Organizable();
  closed.windows.clear();
  Organise(host, "folders.new", folder({{"space", "Home"}}), false, closed);
  CheckEq(host.Calls(), "folder Default s-home [] Reading", "a folder needs no window");
  acted = Organise(host, "folders.new", folder({}), false, closed);
  Check(acted.reply.error.code == "no_window" && Has(acted.reply.error.message, "--space") && host.Calls().empty(), "but a Space: " + acted.line);
  for (const auto& [result, code] : std::initializer_list<std::pair<FolderResult, const char*>>{
           {FolderResult::kBadName, "invalid_name"}, {FolderResult::kLimit, "limit_reached"}, {FolderResult::kNotWritable, "internal"}}) {
    host.folder_made = result;
    acted = Organise(host, "folders.new", folder({}));
    Check(acted.reply.error.code == code && acted.log.ids.empty(), std::string("no folder: ") + code + " " + acted.line);
  }
  host.folder_made = FolderResult::kMade;
  host.Calls();

  g_section = "organise: folders move";
  const auto into = [](const char* moving, const char* parent) { return Object({{"folder", moving}, {"parent", parent}}); };
  acted = Organise(host, "folders.move", into("Code", "Docs"));
  Check(acted.reply.error.code == "ambiguous" && host.Calls().empty(),
        "the folder moved is looked for in every Space, so a path two have is ambiguous: " + acted.line);
  acted = Organise(host, "folders.move", into("Docs", "f-code"));
  CheckEq(host.Calls(), "into Default f-docs [f-code]", "into another");
  CheckEq(acted.line, R"({"v":1,"id":"1","ok":true,"data":{"id":"f-docs","result":"moved","profile":"Default","space":"s-work","parent":"f-code"}})", "the reply");
  CheckEq(Joined(acted.log.ids), "f-docs,f-code", "both are logged");
  Organise(host, "folders.move", into("Code/Reviews", ""));
  CheckEq(host.Calls(), "into Default f-reviews []", "to the top of its Space");
  Organise(host, "folders.move", into("Docs", "code/reviews"));
  CheckEq(host.Calls(), "into Default f-docs [f-reviews]", "the parent by path, in the folder's Space");
  acted = Organise(host, "folders.move", into("Docs", ""));
  Check(Has(acted.line, R"("result":"unchanged")") && host.Calls().empty(), "at the top already: " + acted.line);
  acted = Organise(host, "folders.move", into("Code/Reviews", "f-code"));
  Check(Has(acted.line, R"("result":"unchanged")") && host.Calls().empty(), "there already: " + acted.line);
  for (const auto& [moving, parent] : std::initializer_list<std::pair<const char*, const char*>>{
           {"f-code", "f-code"}, {"f-code", "f-reviews"}, {"f-code", "Code/Reviews/Old"}, {"f-reviews", "f-old"}}) {
    acted = Organise(host, "folders.move", into(moving, parent));
    Check(acted.reply.error.code == "bad_args" && Has(acted.reply.error.message, "inside itself") && host.Calls().empty(),
          std::string("a ring: ") + moving + " into " + parent + " " + acted.line);
  }
  for (const char* elsewhere : {"f-home", "Garden", "Twin"}) {
    acted = Organise(host, "folders.move", into("Docs", elsewhere));
    Check(acted.reply.error.code == "bad_args" && Has(acted.reply.error.message, "another Space") && host.Calls().empty(),
          std::string("not into another Space: ") + elsewhere + " " + acted.line);
  }
  acted = Organise(host, "folders.move", into("Docs", "Nope"));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "no such parent: " + acted.line);
  acted = Organise(host, "folders.move", into("Nope", ""));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty(), "no such folder: " + acted.line);
  host.folder_moves = false;
  acted = Organise(host, "folders.move", into("Docs", "f-code"));
  CheckEq(acted.reply.error.code, "internal", "the browser would not");
  host.folder_moves = true;
  host.Calls();

  g_section = "organise: depth";
  {
    // A chain of folders, d0 at the top to d32 at the limit, and e0 with e1 inside it.
    BrowsingFacts deep = Organizable();
    deep.folders.clear();
    for (int i = 0; i <= kMaxFolderDepth; ++i) {
      deep.folders.push_back({"d" + std::to_string(i), "d", "s-work", i ? "d" + std::to_string(i - 1) : std::string(), false});
    }
    deep.folders.push_back({"e0", "e", "s-work", "", false});
    deep.folders.push_back({"e1", "e", "s-work", "e0", false});
    deep.folders.push_back({"after", "after", "s-work", "", false});
    acted = Organise(host, "folders.new", folder({{"parent", "d32"}}), false, deep);
    Check(acted.reply.error.code == "limit_reached" && host.Calls().empty(), "nothing is made under the deepest: " + acted.line);
    Organise(host, "folders.new", folder({{"parent", "d31"}}), false, deep);
    CheckEq(host.Calls(), "folder Default s-work [d31] Reading", "the last level");
    acted = Organise(host, "folders.move", into("e0", "d31"), false, deep);
    Check(acted.reply.error.code == "limit_reached" && host.Calls().empty(), "a folder takes what it holds with it: " + acted.line);
    Organise(host, "folders.move", into("e0", "d30"), false, deep);
    CheckEq(host.Calls(), "into Default e0 [d30]", "which fits one level up");
    Organise(host, "folders.move", into("e1", "d31"), false, deep);
    CheckEq(host.Calls(), "into Default e1 [d31]", "a folder that holds none");
  }

  g_section = "organise: a Live Folder's name";
  acted = Organise(host, "tabs.move", move({kToday}, "Work", "Secret feed"));
  Check(acted.reply.error.code == "not_found" && host.Calls().empty() && !Has(acted.line, "Secret"), "not found by its feed's title: " + acted.line);
  Organise(host, "tabs.move", move({kToday}, "Work", "Secret feed"), true);
  CheckEq(host.Calls(), "move 3 aaaa s-work [f-feed] pin", "unless the caller may read it");
  Organise(host, "tabs.move", move({kToday}, "Work", "Live Folder"));
  CheckEq(host.Calls(), "move 3 aaaa s-work [f-feed] pin", "it is named Live Folder, and takes a pin as the sidebar lets it");
  Organise(host, "folders.move", into("f-docs", "Live Folder"));
  CheckEq(host.Calls(), "into Default f-docs [f-feed]", "and a folder");
  {
    BrowsingFacts two = Organizable();
    two.folders.push_back({"f-feed-2", "Other secret", "s-work", "", true});
    acted = Organise(host, "pins.add", add({{"folder", "Live Folder"}}), false, two);
    Check(acted.reply.error.code == "ambiguous" && !Has(acted.line, "Secret") && !Has(acted.line, "secret"), "candidates say no feed title: " + acted.line);
    CheckEq(Named(acted.reply), "f-feed=Live Folder,f-feed-2=Live Folder", "both as Live Folder");
    host.Calls();
  }

  g_section = "organise: the log";
  LogContext context;
  context.ids = {};
  for (const auto& [verb, args] : std::initializer_list<std::pair<const char*, Json>>{
           {"pin", Object({{"tab", kToday}})}, {"pins.move", Object({{"id", kToday}, {"space", "Work"}})}, {"folders.move", Object({{"folder", kToday}, {"parent", ""}})}}) {
    Check(Has(LogLine(context, ListOf(verb, args)), std::string("\"ids\":[\"") + kToday + "\"]"), std::string(verb) + " refused before it ran says what it named");
  }
  Check(!Has(LogLine(context, ListOf("folders.move", Object({{"folder", "Secret feed"}, {"parent", ""}}))), "Secret"), "and no other words of the caller's");
  Check(!Has(LogLine(context, ListOf("commands.run", Object({{"id", "deadbeef"}}))), "\"ids\""), "a command's id is no tab's");
}

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: control_test <command_ids.lock> <verbs.lock>\n");
    return 2;
  }
  Shapes();
  BadInputs();
  Versions();
  Errors();
  Token();
  VerbTable(argv[2]);
  Arguments();
  CapabilityRules();
  Grants();
  Gate();
  Prompts();
  Classes(argv[1]);
  LogLines();
  RunFolder();
  EndpointFiles();
  Running();
  Targets();
  ServerLines();
  WrongTokens();
  Hellos();
  RequestLines();
  Targeting();
  Dispatch();
  Listing();
  Actions();
  Organising();
  Answers();
  ServerFiles();
  StaleFiles();
  ScriptLog();
  RecentLog();
  StarterInTheLog();
  SystemItem();
  GrantsFiles();
  PromptWindows();
  PrivateReads();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
