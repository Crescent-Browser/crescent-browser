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

#include <algorithm>
#include <array>
#include <cctype>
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
#include "native/core/control/page_act.h"
#include "native/core/control/page_rules.h"
#include "native/core/control/page_session.h"
#include "native/core/control/page_verbs.h"
#include "native/core/control/protocol.h"
#include "native/core/control/record.h"
#include "native/core/control/run_dir.h"
#include "native/core/control/script_log.h"
#include "native/core/control/script_runs.h"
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
      {"bad_args", 2},          {"bad_selector", 2},    {"too_large", 1},       {"grant_required", 4},      {"never_allowed", 4},    {"profile_not_open", 1}, {"no_window", 1},
      {"private_window", 1},    {"not_found", 1},       {"ambiguous", 1},           {"not_archivable", 1},   {"last_space", 1},       {"invalid_name", 1},
      {"limit_reached", 1},     {"unknown_command", 1}, {"command_not_runnable", 4}, {"command_disabled", 1}, {"unknown_ref", 1},     {"tab_gone", 1},
      {"tab_locked", 1},        {"tab_in_split", 1},      {"tab_pinned", 1},      {"tab_would_ask", 1},      {"not_for_scripts", 4},      {"busy", 1},      {"site_not_allowed", 4}, {"not_editable", 1},       {"read_only", 1},        {"disabled", 1},         {"not_checkable", 1},
      {"option_not_found", 1},  {"not_multiple", 1},    {"element_covered", 1},      {"element_hidden", 1},      {"malformed_value", 1},     {"timeout", 1},          {"navigation_failed", 1}, {"secret_field", 1},
      {"eval_not_allowed", 4},  {"eval_failed", 1},     {"unsupported", 1},     {"internal", 1},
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
      {"theme.check", "status"},     {"theme.render", "config.reload"}, {"theme.look", "status"}, {"mode.list", "status"}, {"mode.set", "commands.safe"},
      {"commands.run", "commands.safe"}, {"tabs.list", "structure.read"}, {"tabs.open", "open"},   {"tabs.close", "tabs.close"},    {"tabs.archive", "tabs.close"},
      {"tabs.move", "organize"},     {"tabs.mute", "organize"},   {"spaces.list", "structure.read"}, {"spaces.new", "spaces.write"}, {"spaces.switch", "spaces.write"},
      {"pins.list", "structure.read"}, {"pins.add", "pins.add"},  {"pin", "organize"},            {"pins.move", "organize"},       {"folders.list", "structure.read"},
      {"folders.new", "pins.add"},   {"folders.move", "organize"}, {"snapshot", "page.read"},     {"get.value", "page.read"},      {"is.checked", "page.read"},
      {"wait", "page.read"},         {"screenshot", "page.read"}, {"click", "page.act"},          {"fill", "page.act"},            {"type", "page.act"},
      {"press", "page.act"},         {"open", "open"},            {"tab.new", "open"},            {"eval", "page.isolated"},
      {"close", "open"},             {"tab.close", "tabs.close"},   {"mods.list", "status"},       {"mods.add", "mods.add"},      {"mods.update", "mods.add"},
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
      {"page.act", {kPrompt, true}},       {"page.isolated", {kGranted, false}},    {"tabs.adopt", {kPrompt, false}},
      {"mods.add", {kPrompt, false}},
      {"page.record", {kPrompt, false}},   {"record.control", {kGranted, false}},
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

  const Capability plain{"tabs.read", "", ""};
  const Capability site{"page.act", "https://github.com", ""};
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
    return Ask{actor, connection, capability, profile, std::string(), std::string()};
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
  CheckEq(labels({"tabs.close", "", ""}), "Always allow;Allow all scripts until I quit;Allow once;Not now;", "the buttons left to right, the default last");
  CheckEq(labels({"page.act", "https://github.com", ""}), "Allow all scripts until I quit;Allow once;Not now;", "a site has no Always");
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
  CheckEq(DescribePrompt(FactsFor("page.read:https://github.com")).title, "A script wants to use pages on https://github.com", "a site's title");
  for (const CapabilityInfo& info : Capabilities()) {
    if (info.fallback == CapabilityDefault::kGranted) continue;
    const std::string name = std::string(info.name) + (info.per_site ? ":https://github.com" : info.name == kAdoptCapability ? ":tab-1" : "");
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
  // Every command that closes tabs says so, and a script may not run it. The table makes each row choose; this walks every command by what it is called, so
  // a close command that was marked as keeping tabs is found too. What is left out is named, with why.
  {
    const std::set<std::string> keeps = {
        "tab.reopen_closed",   // brings a closed tab back
        "archive.show",        // shows the Archive
        "tab.toggle_favorite", // removes a tab from the Favorites, where it stays open
        "browsing_data.clear"  // clears history and site data, and closes no tab
    };
    // tab.toggle_pin: unpinning a pin whose copy in another window is a pane of a split view closes that copy.
    const std::set<std::string> closes = {"tab.archive", "today.clear", "tab_group.close", "split.close_pane", "window.close", "app.quit", "tab.toggle_pin"};
    const std::set<std::string> splits = {"split.create",        "split.add_right",     "split.add_left",      "split.next_pane",     "split.previous_pane",
                                          "split.focus_pane_1",  "split.focus_pane_2",  "split.focus_pane_3",  "split.focus_pane_4",  "split.separate"};
    for (const crescent::config::CommandInfo& info : crescent::config::Commands()) {
      std::string words = std::string(info.id) + " " + std::string(info.description);
      for (char& c : words) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      const bool sounds = std::ranges::any_of(std::array<const char*, 9>{"close", "archive", "clear", "quit", "exit", "discard", "unload", "delete", "remove"},
                                              [&words](const char* word) { return words.find(word) != std::string::npos; });
      if (sounds && !keeps.contains(std::string(info.id))) Check(ClosesTabs(info.id), std::string(info.id) + ": its name says it closes something, so the table says it closes tabs");
      Check(ClosesTabs(info.id) == closes.contains(std::string(info.id)), std::string(info.id) + ": the commands that close tabs");
      // Every split.* command works on split views, and none but split.close_pane (which closes) is anything else.
      const bool split_id = std::string_view(info.id).starts_with("split.");
      Check(ChangesSplits(info.id) == splits.contains(std::string(info.id)) && (!split_id || ChangesSplits(info.id) || ClosesTabs(info.id)),
            std::string(info.id) + ": the commands that work on split views");
    }
    for (const std::string& id : keeps) Check(!ClosesTabs(id) && !ChangesSplits(id), id + ": keeps tabs");
    Check(!ClosesTabs("app.explode"), "an id that is not there closes nothing");
  }

  for (const char* never : {"app.quit", "browsing_data.clear", "profile.show_menu", "devtools.open", "devtools.toggle", "devtools.open_console", "devtools.inspect",
                            "page.view_source", "page.save_as", "page.print", "page.print_system_dialog", "file.open", "window.new_private", "history.open",
                            "site.toggle_blocking", "welcome.open", "app.show_menu"}) {
    Check(ClassOf(never) == CommandClass::kNever && !CapabilityForCommand(never), std::string(never) + " is never run");
  }
  for (const char* ask : {"tab.archive", "today.clear", "window.close", "tab_group.close", "url.copy_clean", "url.copy_markdown", "url.copy_quote", "superboost.toggle_site"}) {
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
  request.verb = "find.label";
  request.args = Object({{"query", "Email " + secret}, {"action", "fill"}, {"value", secret}});
  Check(Has(LogLine(context, request), "\"length\":14") && !Has(LogLine(context, request), secret), "find records the length of what it writes, and neither that nor what it looked for");
  request.verb = "press";
  request.args = Object({{"key", "q"}});
  Check(!Has(LogLine(context, request), "\"q\""), "no key");
  request.verb = "select";
  request.args = Object({{"selector", "#a"}, {"value", secret}});
  Check(!Has(LogLine(context, request), secret), "no chosen value");

  request.verb = "eval";
  request.args = Object({{"script", "abc"}});
  Check(!Has(LogLine(context, request), "\"script\""), "and not the script");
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

  // What a read looks for is not logged: not the selector or the reference, the attribute, the text waited for, nor the address pattern.
  for (const char* verb : {"get.text", "get.attr", "get.count", "is.visible", "wait", "snapshot"}) {
    request.verb = verb;
    request.args = Object({{"selector", "#" + secret}, {"name", secret}, {"text", secret}, {"url", "https://" + secret + ".example/**"}});
    const std::string line = LogLine(context, request);
    Check(!Has(line, "SECRET") && Has(line, std::string("\"verb\":\"") + verb + "\""), std::string(verb) + ": the verb is logged, and what it looks for is not");
  }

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
  Check(StateOfProcess(getpid()) == ProcessState::kThere && StateOfProcess(stale.pid) == ProcessState::kGone && StateOfProcess(0) == ProcessState::kGone, "what is known of a process");
  if (geteuid() != 0) Check(StateOfProcess(1) == ProcessState::kNotKnown && !ProcessAlive(1), "a process of another user is not gone, and is not one of ours");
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
  // Mods: a source that cannot be used is refused before anyone is asked.
  CheckEq(check("mods.add", Object({{"source", "/home/x/mods/a.b"}})).capability, "mods.add", "mods add of a folder");
  CheckEq(check("mods.add", Object({{"source", "https://example.org/a/b"}})).capability, "mods.add", "mods add of an address");
  for (const char* bad : {"git@example.org:a/b", "http://example.org/a/b", "file:///tmp/a", "ssh://example.org/a", "relative/folder", "https://user@example.org/a", ""}) {
    CheckEq(code(check("mods.add", Object({{"source", bad}}))), "bad_args", std::string("mods add refuses \"") + bad + "\"");
  }
  CheckEq(check("mods.update", Object({{"id", "alex.pomodoro"}})).capability, "mods.add", "mods update");
  CheckEq(code(check("mods.update", Object({{"id", "../x"}}))), "bad_args", "mods update takes a mod id");
  CheckEq(check("mods.list", Json::MakeObject()).capability, "status", "mods list is read by anyone");
  // Recording: starting is asked for, the rest is of a film that was allowed, and what makes no sense is refused before anyone is asked.
  CheckEq(check("record.start", Json::MakeObject()).capability, "page.record", "record start is asked for");
  CheckEq(check("record.start", Object({{"window", true}, {"longest", 3600}})).capability, "page.record", "of the window, for an hour");
  for (const int longest : {0, -1, 3601}) CheckEq(code(check("record.start", Object({{"longest", longest}}))), "bad_args", "record start takes 1 to 3600 seconds");
  for (const char* verb : {"record.pause", "record.resume", "record.stop", "record.cancel", "record.restart", "record.status", "record.list", "record.finish"}) {
    CheckEq(check(verb, Json::MakeObject()).capability, "record.control", std::string(verb) + " asks nobody");
  }
  CheckEq(check("record.mark", Object({{"name", "Add a customer"}})).capability, "record.control", "record mark");
  CheckEq(code(check("record.mark", Object({{"name", " \n"}}))), "bad_args", "a moment has a name");
  CheckEq(code(check("record.mark", Object({{"name", std::string(201, 'a').c_str()}}))), "bad_args", "of at most 200 bytes");
  for (const char* id : {"", "r1", "../../etc/passwd", "r0123456789ABCDEF", "x0123456789abcdef"}) CheckEq(code(check("record.finish", Object({{"id", id}}))), "bad_args", "no id of a recording");
  CheckEq(code(check("record.finish", Object({{"id", "r0123456789abcdef"}, {"background", "dusk"}, {"title", "My app"}}))), "", "record finish in a look");
  CheckEq(code(check("record.stop", Object({{"background", "/tmp/a.png"}}))), "bad_args", "a background is one of Crescent's");
  CheckEq(code(check("record.stop", Object({{"title", "My app"}}))), "bad_args", "no title without a frame");
  CheckEq(code(check("record.stop", Object({{"background", "none"}, {"no-bar", true}}))), "bad_args", "nor a bar to leave out");
  CheckEq(code(check("record.stop", Object({{"background", "dusk"}, {"margin", "wide"}}))), "", "a margin");
  CheckEq(code(check("record.stop", Object({{"background", "dusk"}, {"margin", "64"}}))), "bad_args", "a margin is one of three");
  CheckEq(code(check("record.stop", Object({{"margin", "wide"}}))), "bad_args", "and none without a background");
  CheckEq(code(check("record.stop", Object({{"raw", true}, {"background", "dusk"}}))), "bad_args", "nothing is drawn in the plain film");
  {
    Request request;
    request.verb = "record.stop";
    request.args = Object({{"background", "night"}, {"margin", "wide"}, {"no-zoom", true}, {"title", "T"}});
    const RecordAsk ask = ReadRecordAsk(request);
    Check(ask.what == RecordAsk::What::kStop && ask.background == "night" && ask.margin == "wide" && !ask.zoom && ask.captions && ask.bar && ask.title == "T" && !ask.raw, "what is asked for is read");
    request.args = Json::MakeObject();
    Check(ReadRecordAsk(request).background == "none" && ReadRecordAsk(request).margin == "medium" && ReadRecordAsk(request).zoom, "and what is not asked for is the usual");
    Check(kRecordFinishLimitMs >= 600000, "a long film may take its time at the end");
    for (const char* why : {"already_recording", "already_finishing", "no_recording", "no_window", "disk_low", "no_picture", "too_many_marks", "cancelled", "unsupported", "finish_failed"}) {
      const Error error = RecordError(why, "");
      Check(!error.code.empty() && !error.message.empty() && !Has(error.message, "_"), std::string(why) + " is said in words");
    }
    Check(Has(RecordError("finish_failed", "the film is empty").message, "the film is empty"), "with what the recorder says");
  }
  {
    const Capability film = *ParseCapability("page.record");
    Check(!ScopeOffered(film, GrantScope::kAlways) && ScopeOffered(film, GrantScope::kUntilQuit) && ScopeOffered(film, GrantScope::kThisTime), "filming is never allowed for always");
  }
  {
    const std::vector<ModFacts> mods = {{"a.b", "changed", false, false}};
    std::string text;
    Check(WriteJson(ModsListData("/c", mods), &text), "mods list is written");
    CheckEq(text, R"({"folder":"/c","mods":[{"id":"a.b","state":"changed","on":false,"running":false}]})", "what mods list answers");
    ModAdded added{"a.b", "B", std::string(64, 'a'), "From the folder /x", true};
    Check(WriteJson(ModsAddData(added), &text), "mods add is written");
    CheckHas(text, "\"alreadyWaiting\":true", "mods add says the version was there");
    CheckHas(text, "Nothing runs until you approve it there", "mods add says who approves");
  }
  // Modes: what a mode's file can be called, or "off"; nobody is asked, as for `commands run mode.off`.
  CheckEq(check("mode.list", Json::MakeObject()).capability, "status", "mode list");
  for (const char* good : {"focus", "deep-work", "off"}) CheckEq(check("mode.set", Object({{"mode", good}})).capability, "commands.safe", std::string("mode set ") + good);
  for (const char* bad : {"", "Focus", "../focus", "-x", "focus.toml", "a b"}) CheckEq(code(check("mode.set", Object({{"mode", bad}}))), "bad_args", std::string("no mode's name: ") + bad);
  CheckEq(code(check("mode.set", Json::MakeObject())), "bad_args", "mode set needs a mode");
  {
    std::vector<crescent::config::Mode> modes(2);
    modes[0].id = modes[0].title = "deep";
    modes[1].id = "focus";
    modes[1].title = "Focus";
    std::string text;
    Check(WriteJson(ModesData(modes, "focus", false), &text), "mode list is written");
    CheckEq(text, R"({"modes":[{"id":"deep","title":"deep","on":false},{"id":"focus","title":"Focus","on":true}],"active":"focus","safeMode":false})", "one is on");
    text.clear();
    Check(WriteJson(ModesData(modes, "gone", false), &text) && Has(text, "\"notRead\":\"gone\"") && !Has(text, "active"), "one that was chosen and does not read is not on: " + text);
    text.clear();
    Check(WriteJson(ModesData({}, "", true), &text), "nothing");
    CheckEq(text, R"({"modes":[],"safeMode":true})", "safe mode");
    const Json listed = CommandsListData();
    std::map<std::string, std::string> said;
    for (const Json& item : listed.Get("commands")->items()) {
      said[item.Get("id")->as_string()] = item.Get("class")->as_string() + (item.Get("forScripts")->as_bool() ? " yes" : " no");
    }
    CheckEq(said["tab.new"] + "," + said["url.copy_clean"] + "," + said["app.quit"] + "," + said["tab.archive"] + "," + said["split.create"], "safe yes,ask yes,never no,ask no,safe no",
            "commands list says what a script may run");
    for (const auto& [id, line] : said) Check(line.ends_with(" yes") == code(check("commands.run", Object({{"id", id.c_str()}}))).empty(), id + ": as commands run has it");
  }
  CheckEq(code(check("no.such", Json::MakeObject())), "unknown_verb", "a word that is no verb");
  CheckEq(code(check("status", Object({{"extra", true}}))), "bad_args", "an argument it does not take");
  CheckEq(code(check("tabs.close", Object({{"extra", true}}))), "bad_args", "the arguments before the grant");
  CheckEq(code(check("status", Json::MakeObject(), "Nobody")), "not_found", "a Profile that is not there");
  const Checked moves = check("instances", Json::MakeObject());
  Check(code(moves) == "unsupported" && moves.capability.empty(), "nobody is asked to allow what has no handler");
  const Checked runs = check("eval", Object({{"script", "1"}}));
  Check(code(runs).empty() && runs.capability == "page.isolated", "eval needs the grant of a throwaway session, whichever session it names");

  // commands run: the command's class decides.
  const Checked safe = check("commands.run", Object({{"id", "tab.new"}}));
  Check(ClassOf("tab.new") == CommandClass::kSafe && !safe.error && safe.capability == "commands.safe", "a safe command needs commands.safe");
  const Checked asks = check("commands.run", Object({{"id", "url.copy_clean"}}));
  Check(ClassOf("url.copy_clean") == CommandClass::kAsk && !asks.error && asks.capability == "commands.all", "an ask command needs commands.all");
  // A command that closes tabs is refused, whatever its class, before anyone is asked.
  for (const char* closes : {"window.close", "tab.archive", "today.clear", "tab_group.close", "split.close_pane"}) {
    const Checked refused = check("commands.run", Object({{"id", closes}}));
    Check(ClassOf(closes) == CommandClass::kAsk && code(refused) == "not_for_scripts" && refused.capability.empty() &&
              refused.error->message == "This command closes tabs. Scripts close tabs with tab close or tabs close.",
          std::string(closes) + ": not for scripts: " + code(refused));
  }
  // A command that works on split views is refused the same way, with its own words.
  for (const char* splitting : {"split.create", "split.add_right", "split.add_left", "split.next_pane", "split.previous_pane", "split.focus_pane_1", "split.focus_pane_4", "split.separate"}) {
    const Checked refused = check("commands.run", Object({{"id", splitting}}));
    Check(code(refused) == "not_for_scripts" && refused.capability.empty() && refused.error->message == "This command works on split views. Scripts do not run it.",
          std::string(splitting) + ": not for scripts: " + code(refused));
  }
  CheckEq(code(check("commands.run", Object({{"id", "tab.toggle_pin"}}))), "not_for_scripts", "unpinning can close a copy, so a pin is not toggled by a script");
  Check(code(check("commands.run", Object({{"id", "app.quit"}}))) == "never_allowed", "a never command that closes is never_allowed first");
  const Checked never = check("commands.run", Object({{"id", "app.quit"}}));
  Check(ClassOf("app.quit") == CommandClass::kNever && code(never) == "never_allowed" && Has(never.error->message, "app.quit"), "a never command");
  CheckEq(code(check("commands.run", Object({{"id", "no.such.command"}}))), "unknown_command", "no such command");
  CheckEq(code(check("commands.run", Json::MakeObject())), "bad_args", "without an id");
  CheckEq(code(check("commands.run", Object({{"id", 3}}))), "bad_args", "an id that is no string");
  // `theme look` takes a folder's name in themes/, and nothing that is none.
  CheckEq(code(check("theme.look", Object({{"theme", "harbor"}}))), "", "a folder's name");
  CheckEq(code(check("theme.look", Object({{"theme", "afterglow"}}))), "", "a theme that comes with Crescent");
  CheckEq(code(check("theme.look", Object({}))), "bad_args", "no theme");
  CheckEq(code(check("theme.look", Object({{"theme", "harbor"}, {"out", "/tmp"}}))), "bad_args", "a path is not taken");
  for (const char* odd : {"", ".", "..", "../harbor", "harbor/..", "/harbor", "Harbor", "har bor", "harbor\n", "h\u00e4fen", "-harbor", "harbor.png", "abcdefghijklmnopqrstuvwxyz0123456"}) {
    const Checked one = check("theme.look", Object({{"theme", odd}}));
    CheckEq(code(one), "bad_args", std::string("no folder name of a theme: ") + odd);
    Check(one.error && (std::string(odd).size() < 3 || !Has(one.error->message, odd)), "and it is not repeated");
  }
  for (const CommandClassEntry& entry : CommandClasses()) {
    const Checked one = check("commands.run", Object({{"id", std::string(entry.id).c_str()}}));
    const std::string want = entry.command_class == CommandClass::kSafe ? "commands.safe" : entry.command_class == CommandClass::kAsk ? "commands.all" : "";
    const std::string refused = want.empty() ? "never_allowed" : entry.tabs != TabEffect::kKeeps ? "not_for_scripts" : "";
    Check(one.capability == (refused.empty() ? want : std::string()) && code(one) == refused, std::string(entry.id) + ": run by its class");
  }

  // Every verb of the table: a capability, and either a handler or the PR that brings one.
  for (const Verb& verb : Verbs()) {
    const std::string name(verb.name);
    Check(FindCapability(verb.capability) != nullptr, name + " has a capability");
    const bool answered = BrowserAnswers(name);
    const std::set<std::string> built = {"status",    "log",         "config.reload", "theme.check",   "theme.render", "theme.look", "mode.list", "mode.set", "commands.list", "commands.run", "tabs.list",
                                         "spaces.list", "pins.list", "folders.list",  "tabs.open",     "tabs.close",   "tabs.archive",
                                         "tabs.mute", "spaces.new",  "spaces.switch", "tabs.move",    "pins.add",     "pin",
                                         "pins.move", "folders.new", "folders.move", "open",          "back",         "forward",
                                         "reload",    "close",       "tab.list",      "tab.new",       "tab.select",   "tab.close",
                                         "tab.adopt",   "snapshot",   "wait",          "get.text",      "get.html",    "get.value",
                                         "get.attr",  "get.title",   "get.url",       "get.count",     "get.box",     "is.visible",
                                         "is.enabled", "is.checked", "mods.list",   "mods.add",    "mods.update",
                                         "click",     "dblclick",      "fill",        "type",          "press",       "hover",        "focus",
                                         "select",    "check",         "uncheck",     "scroll",        "scrollintoview", "find.role", "find.text",
                                         "find.label", "find.placeholder", "find.testid", "eval", "screenshot", "record.start", "record.pause", "record.resume", "record.mark", "record.stop", "record.cancel",
                                         "record.restart", "record.status", "record.list", "record.finish"};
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
  CheckEq(RunError(RunOutcome::kBusy, "tab.new")->code, "busy", "a split picker is open in that window");
  CheckEq(SplitPickerBusy("tabs open").code, "busy", "what changes anything is busy while a picker shows");
  Check(Has(SplitPickerBusy("tabs open").message, "one of the windows") && Has(SplitPickerBusy("tabs open").message, "tabs open"), "and says which, and what to do");
  {
    const std::array<RunChoice, 2> both{{{"dark.example", "Dark"}, {"wide.example", "Wide"}}};
    const Error several = RunAmbiguous("superboost.toggle_site", both);
    CheckEq(several.code, "ambiguous", "several things for one page");
    Check(Has(several.message, "dark.example, wide.example") && Has(several.message, "superboost.toggle_site"), "says which, and of what command");
    std::string listed;
    Check(WriteJson(several.candidates, &listed), "the choices are written");
    CheckEq(listed, R"([{"id":"dark.example","name":"Dark"},{"id":"wide.example","name":"Wide"}])", "with their ids and names");
    const Error stuck = RunBlocked("superboost.toggle_site", "The file is read-only.");
    CheckEq(stuck.code, "command_disabled", "a switch that cannot be moved");
    Check(Has(stuck.message, "The file is read-only."), "and why");
  }
  std::string ran;
  Check(WriteJson(CommandRunData("tab.new", "7", "Default"), &ran), "the answer is written");
  CheckEq(ran, R"({"id":"tab.new","window":"7","profile":"Default"})", "what commands run answers");

  Check(VerdictFor("") == "ok" && VerdictFor("grant_required") == "denied" && VerdictFor("never_allowed") == "denied" && VerdictFor("not_for_scripts") == "denied" && VerdictFor("bad_args") == "error",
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
  Check(WriteJson(ReloadData("/tmp/x", "", true, files, crescent::config::SummarizeStatus(files)), &out), "a reload is written");
  Check(Has(out, "\"folder\":\"/tmp/x\",\"folderExists\":true,\"ok\":true") && Has(out, "\"name\":\"settings.toml\",\"state\":\"ok\""), "all loaded: " + out);
  Check(WriteJson(ReloadData("/tmp/x", "it cannot be read", true, files, crescent::config::SummarizeStatus(files)), &out), "a folder error");
  Check(Has(out, "\"ok\":false") && Has(out, "it cannot be read"), "a folder error is not ok, whatever its files: " + out);
  files.push_back(broken);
  Check(WriteJson(ReloadData("/tmp/x", "", true, files, crescent::config::SummarizeStatus(files)), &out), "with a problem");
  Check(Has(out, "\"ok\":false") && Has(out, "line 3, column 4: expected a value") && Has(out, "a warning") && Has(out, "\"moreWarnings\":2"), "it says what: " + out);
  Check(WriteJson(ReloadData("", "there is no home folder", false, {}, {}), &out), "no folder");
  Check(Has(out, "\"ok\":false") && Has(out, "there is no home folder"), "it says why: " + out);
  // WriteJson adds to what is there, so each of these has a text of its own.
  std::string empty, gone;
  Check(WriteJson(ReloadData("/tmp/x", "", true, {}, {}), &empty) && Has(empty, "\"folderExists\":true,\"ok\":true"), "an empty folder is no mistake: " + empty);
  Check(WriteJson(ReloadData("/tmp/x", "", false, {}, {}), &gone), "a folder that is not there");
  Check(Has(gone, "\"folderExists\":false,\"ok\":false") && Has(gone, "There is no config folder /tmp/x"), "is one, and it says so: " + gone);

  // What `theme render` answers: each template and target, its state and why, and ok only when none is in error.
  {
    crescent::config::ThemedStatus themed;
    crescent::config::ThemedTemplateStatus good;
    good.name = "colors.css.tpl";
    good.output = "colors.css";
    good.source = "shipped";
    good.ok = true;
    good.state = crescent::config::ThemedState::kWritten;
    good.path = "/tmp/x/themed/out/colors.css";
    themed.templates.push_back(good);
    crescent::config::ThemedTargetStatus left;
    left.name = "notes";
    left.template_name = "colors.css";
    left.path = "~/Notes/crescent.css";
    left.resolved = "/home/a/Notes/crescent.css";
    left.state = crescent::config::ThemedState::kLeft;
    left.reason = crescent::config::ThemedReason::kTargetChanged;
    left.message = "it was changed";
    themed.targets.push_back(left);
    themed.files_written = 1;
    themed.warnings = {"a warning"};
    Check(WriteJson(ThemedData(themed), &out), "a theme status is written");
    Check(Has(out, "\"ok\":true") && Has(out, "\"filesWritten\":1") && Has(out, "\"state\":\"written\"") && Has(out, "\"follow\":\"profile\""), "a left target is no problem: " + out);
    Check(Has(out, "\"reason\":\"TARGET_CHANGED\"") && Has(out, "\"resolved\":\"/home/a/Notes/crescent.css\"") && Has(out, "a warning"), "it says why and where: " + out);
    crescent::config::ThemedTemplateStatus bad;
    bad.name = "bad.tpl";
    bad.output = "bad";
    bad.source = "user";
    bad.line = 2;
    bad.column = 7;
    bad.error = "no such colour";
    bad.reason = crescent::config::ThemedReason::kTemplateError;
    themed.templates.push_back(bad);
    Check(WriteJson(ThemedData(themed), &out), "with a template in error");
    Check(Has(out, "\"ok\":false") && Has(out, "\"line\":2") && Has(out, "\"column\":7") && Has(out, "no such colour"), "is not ok, and says where: " + out);
    themed.checked = true;
    Check(WriteJson(ThemedData(themed), &out) && Has(out, "\"checked\":true"), "a check says so");
    // A local/themed.toml that does not read, a record that was not saved and a paused hook each make the answer not ok, and are said.
    crescent::config::ThemedStatus broken;
    Check(WriteJson(ThemedData(broken), &out) && Has(out, "\"ok\":true") && !Has(out, "targetsError"), "a pass with nothing wrong is ok");
    broken.targets_error = "line 3: expected a value";
    Check(WriteJson(ThemedData(broken), &out) && Has(out, "\"ok\":false") && Has(out, "\"targetsError\":\"line 3: expected a value\""), "a local/themed.toml that does not read: not ok, and says why: " + out);
    broken.targets_error.clear();
    broken.record_failed = true;
    Check(WriteJson(ThemedData(broken), &out) && Has(out, "\"ok\":false") && Has(out, "\"recordFailed\":true"), "a record that was not saved: not ok");
    broken.record_failed = false;
    broken.hook_paused = true;
    Check(WriteJson(ThemedData(broken), &out) && Has(out, "\"ok\":false") && Has(out, "\"hookPaused\":true"), "a paused hook: not ok");
  }

  // The grant of the theme verbs, and what they can carry. `theme render` runs the pass that a reload or a theme change runs, for the files the person named in
  // local/themed.toml: the capability of `config reload`, which nobody is asked for. `theme check` writes nothing: a read. Neither has an argument that could
  // overwrite a file the person changed; that is the person's click in Settings, and no verb carries it.
  {
    const crescent::control::Verb* render = crescent::control::FindVerb("theme.render");
    const crescent::control::Verb* check = crescent::control::FindVerb("theme.check");
    Check(render && check, "both theme verbs are in the table");
    if (render && check) {
      Check(render->capability == "config.reload" && render->kind == crescent::control::VerbKind::kWrite, "theme render needs config.reload, as a write");
      Check(check->capability == "status" && check->kind == crescent::control::VerbKind::kRead, "theme check is a read");
      const crescent::control::CapabilityInfo* reload = crescent::control::FindCapability("config.reload");
      Check(reload && reload->fallback == crescent::control::CapabilityDefault::kGranted, "and config.reload is granted, nobody is asked");
      Check(render->args().size() == 1 && render->args()[0].key == "template" && check->args().size() == 1 && check->args()[0].key == "template", "each has one argument, the template");
    }
    bool replace_verb = false;
    for (const crescent::control::Verb& verb : crescent::control::Verbs()) {
      if (verb.name.find("replace") != std::string_view::npos || verb.name.find("theme.leave") != std::string_view::npos) replace_verb = true;
      for (const crescent::control::VerbArg& arg : verb.args()) {
        if (verb.name.starts_with("theme.") && verb.name != "theme.look" && arg.key != "template") replace_verb = true;
      }
    }
    Check(!replace_verb, "there is no verb or argument that replaces or leaves a changed target");
    Json asks_replace = Json::MakeObject();
    asks_replace.Set("replace", std::string("notes"));
    const std::optional<crescent::control::Error> refused = crescent::control::CheckArgs("theme.render", asks_replace);
    Check(refused && refused->code == "bad_args", "an argument that asks for a Replace is refused as bad_args");
  }

  // `theme look`: a read that anybody the channel lets in may ask for, with the theme's name and nothing else: no path is ever sent.
  {
    const crescent::control::Verb* look = crescent::control::FindVerb("theme.look");
    Check(look && look->capability == "status" && look->kind == crescent::control::VerbKind::kRead, "theme look is a read that needs no grant");
    Check(look && look->args().size() == 1 && look->args()[0].key == "theme" && look->args()[0].required, "its one argument is the theme");
    crescent::control::ThemeLook drawn;
    drawn.id = "harbor";
    drawn.name = "Harbor";
    drawn.pictures = {{"light", 960, 600, 3, "AAAA"}, {"dark", 960, 600, 3, "BBBB"}};
    drawn.checks = {{"light", "tab text on sidebar top", 7.129, 4.5}, {"dark", "dim text on sidebar", 2.6, 3.0}};
    drawn.warnings = {"nonsense is not a token"};
    std::string text;
    Check(WriteJson(ThemeLookData(drawn), &text), "a look is written");
    CheckEq(text,
            R"({"id":"harbor","name":"Harbor","passed":false,"pictures":[{"mode":"light","width":960,"height":600,"png":"AAAA"},{"mode":"dark","width":960,"height":600,"png":"BBBB"}],)"
            R"("checks":[{"mode":"light","name":"tab text on sidebar top","ratio":"7.12","needed":"4.5","passed":true},{"mode":"dark","name":"dim text on sidebar","ratio":"2.6","needed":"3.0","passed":false}],)"
            R"("warnings":["nonsense is not a token"]})",
            "as the tool reads it");
    drawn.checks.pop_back();
    drawn.more_warnings = 3;
    Check(WriteJson(ThemeLookData(drawn), &text) && Has(text, "\"passed\":true") && Has(text, "\"moreWarnings\":3"), "every check passed, and warnings that are not listed are counted");
    Check(!LookRefused(drawn), "small pictures go");
    const size_t most = crescent::control::kMaxThemeLookPictureBytes;
    drawn.pictures[1].bytes = most;
    drawn.pictures[1].png.assign((most + 2) / 3 * 4, 'A');
    Check(!LookRefused(drawn), "2 MiB still goes");
    // 2 MiB is 2 more than a multiple of 3: its base64 has room for one byte more, so the length of the base64 would not tell.
    drawn.pictures[1].bytes = most + 1;
    Check(LookRefused(drawn) && LookRefused(drawn)->code == "too_large" && Has(LookRefused(drawn)->message, "dark"), "one byte more does not");
    drawn.pictures[1].png.clear();
    Check(LookRefused(drawn) && LookRefused(drawn)->code == "too_large", "and is told as too large when it was not even written in base64");
    drawn.pictures[1].bytes = 0;
    Check(LookRefused(drawn) && LookRefused(drawn)->code == "internal", "nor does a picture with nothing in it");
    drawn.pictures[1].bytes = 3;
    Check(LookRefused(drawn) && LookRefused(drawn)->code == "internal", "nor one whose bytes are not there");
    drawn.pictures[1].png = "BBBB";
    Check(!LookRefused(drawn), "(a whole one goes)");
    drawn.checks.clear();
    Check(LookRefused(drawn) && LookRefused(drawn)->code == "internal", "nor do pictures with no checks, which would read as a pass");
    Check(LookRefused(crescent::control::ThemeLook()) && LookRefused(crescent::control::ThemeLook())->code == "internal", "nor a look with nothing in it");

    // Rounded down: what fails never reads as what was needed.
    const std::pair<double, const char*> ratios[] = {{2.6, "2.6"}, {3.0, "3.0"}, {2.99999, "2.99"}, {1.08, "1.08"}, {1.03, "1.03"}, {4.5, "4.5"}, {21, "21.0"}, {0, "0.0"}, {-1, "0.0"}, {1e300, "100.0"}};
    for (const auto& [ratio, shown] : ratios) CheckEq(ContrastText(ratio), shown, std::string("a ratio: ") + shown);
    // What passed is told by the ratios as they are written, so that the tool can hold the one to the other.
    drawn.checks = {{"light", "a", 4.4999999999, 4.5}, {"light", "b", 1.0799, 1.08}};
    CheckEq(ContrastText(4.4999999999), "4.5", "(a ratio that is written as what it needs)");
    Check(WriteJson(ThemeLookData(drawn), &text) && Has(text, R"("ratio":"4.5","needed":"4.5","passed":true)") && Has(text, R"("ratio":"1.07","needed":"1.08","passed":false)"),
          "has passed, and one that is written as less has not: " + text);
    using crescent::control::ContrastHundredths;
    Check(ContrastHundredths("4.5") == 450 && ContrastHundredths("4.52") == 452 && ContrastHundredths("21.0") == 2100 && ContrastHundredths("0.05") == 5, "a ratio is read back");
    for (const char* odd : {"", ".", "4", "4.", ".5", "4.523", "1000.0", "-1.0", "4,5", "4.5 ", "4..", "4.5.", "4..5", "x.y"}) Check(!ContrastHundredths(odd), std::string("no ratio: ") + odd);
  }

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

// The folder a throwaway session's downloads go to, and what removes it.
void SessionFolders() {
  g_section = "session folders";
  Folder root;
  const unsigned long me = geteuid();
  const std::string control = root.path + "/control";
  const std::string sessions = control + "/" + kSessionsFolderName;
  const std::string record = control + "/" + kSessionsRecordName;
  const std::string one(32, 'a');
  const std::string two(32, 'b');
  const std::string stranger(32, 'c');
  std::string downloads;
  std::string why;
  Check(!MakeSessionDownloads(control, me, one, &downloads, &why) && !Exists(control), "no control folder: nothing is made");
  MakeFolder(control);
  for (const std::string& bad : {std::string(), std::string("../x"), std::string(31, 'a'), std::string(32, 'A'), std::string(32, '/')}) {
    Check(!MakeSessionDownloads(control, me, bad, &downloads, &why) && !RemoveSessionFolder(control, me, bad), "not an id: " + bad);
  }
  Check(!Exists(sessions) && !Exists(record), "and nothing was made for it");

  Check(MakeSessionDownloads(control, me, one, &downloads, &why) && downloads == sessions + "/" + one + "/downloads", "made: " + why);
  struct stat info;
  Check(stat(downloads.c_str(), &info) == 0 && (info.st_mode & 0777) == 0700, "nobody else may look in");
  Check(ReadFile(record) == one + "\n", "and recorded");
  Check(MakeSessionDownloads(control, me, two, &downloads, &why) && ReadFile(record) == one + "\n" + two + "\n", "a second one: " + why);

  // What a page saved, and a link out of the folder.
  Write(sessions + "/" + one + "/downloads/page.html", "x");
  MakeFolder(sessions + "/" + one + "/downloads/page_files");
  Write(sessions + "/" + one + "/downloads/page_files/a.css", "x");
  MakeFolder(root.path + "/mine");
  Write(root.path + "/mine/file", "mine");
  Check(symlink((root.path + "/mine").c_str(), (sessions + "/" + one + "/downloads/link").c_str()) == 0, "linked");
  Check(RemoveSessionFolder(control, me, one) && !Exists(sessions + "/" + one), "it goes with all that is in it");
  Check(ReadFile(root.path + "/mine/file") == "mine", "and a link in it is not followed");
  Check(ReadFile(record) == two + "\n", "the record has the other one still");
  Check(RemoveSessionFolder(control, me, one), "one that is gone is gone");

  // After a crash: what the record names, and nothing for its looks.
  MakeFolder(sessions + "/" + stranger);
  RemoveLeftSessionFolders(control, me);
  Check(!Exists(sessions + "/" + two) && Exists(sessions + "/" + stranger), "the next start removes what the record names, and no other folder");
  Check(ReadFile(record).empty(), "and the record is empty");

  // A link where the folder of the sessions should be, or where a session's was.
  Check(MakeSessionDownloads(control, me, two, &downloads, &why), "made again: " + why);
  std::filesystem::rename(sessions, root.path + "/moved");
  Check(symlink((root.path + "/moved").c_str(), sessions.c_str()) == 0, "linked");
  RemoveLeftSessionFolders(control, me);
  Check(Exists(root.path + "/moved/" + two) && !RemoveSessionFolder(control, me, two), "nothing is removed through a link");
  Check(ReadFile(record) == two + "\n", "and the record keeps it");
  Check(!MakeSessionDownloads(control, me, one, &downloads, &why), "nor made through one");
  unlink(sessions.c_str());
  std::filesystem::rename(root.path + "/moved", sessions);
  RemoveLeftSessionFolders(control, me);
  Check(!Exists(sessions + "/" + two) && !Exists(sessions + "/" + one), "until the folder is there again");

  // A record that cannot be believed: nothing is made, and nothing is removed.
  Check(MakeSessionDownloads(control, me, one, &downloads, &why), "made: " + why);
  std::filesystem::rename(record, root.path + "/record");
  Check(symlink((root.path + "/record").c_str(), record.c_str()) == 0, "linked");
  RemoveLeftSessionFolders(control, me);
  Check(Exists(sessions + "/" + one) && !MakeSessionDownloads(control, me, two, &downloads, &why), "a record that is a link");
  Check(!Exists(sessions + "/" + two), "no folder without a record of it");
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
  {
    // A private or Guest window of any Profile that is on screen, in front or not.
    WindowFacts hidden = window("5", "Work");
    hidden.private_or_guest = true;
    Check(PrivateWindowOpen(std::vector<WindowFacts>{hidden, window("1", "Default")}), "another Profile's private or Guest window in front");
    Check(PrivateWindowOpen(std::vector<WindowFacts>{window("1", "Default"), hidden}), "one behind: a Guest window can be raised without being activated");
    WindowFacts away = hidden;
    away.minimized = true;
    Check(!PrivateWindowOpen(std::vector<WindowFacts>{window("1", "Default"), away}), "a minimized one is not on screen");
    Check(PrivateWindowOpen(std::vector<WindowFacts>{away, window("1", "Default"), hidden}), "another one is");
    Check(!PrivateWindowOpen(std::vector<WindowFacts>{window("1", "Default", /*minimized=*/true)}), "a minimized normal window is no private one");
    Check(!PrivateWindowOpen(std::vector<WindowFacts>()), "no window");
  }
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

// "Stop this script": which connections and page sessions are of one group of the log.
void RunsOfAScript() {
  g_section = "runs of a script";
  const auto request = [](const std::string& cause) {
    Request made;
    made.verb = "status";
    made.cause = cause;
    return made;
  };
  LogContext sent;
  sent.pid = 9;
  Check(RunOf(request("r-1"), 7) == ScriptRun{"r-1", 0} && RunOf(request("r-1"), 7) == RunOf(request("r-1"), 8), "a cause is one run, whatever the process");
  Check(RunOf(request(""), 7) == ScriptRun{"", 7} && !(RunOf(request(""), 7) == RunOf(request(""), 8)), "without one, a process is");
  // What the log leaves out of a line, and so out of a group, is no name for a run either.
  for (const std::string& odd : {std::string("two words"), std::string(65, 'a'), std::string("a\nb")}) {
    const std::vector<std::string> line = {LogLine(sent, request(odd))};
    const std::vector<LogGroup> groups = GroupLog(line);
    Check(groups.size() == 1 && RunOf(groups[0]) == ScriptRun{"", 9} && RunOf(groups[0]) == RunOf(request(odd), 9), "a cause the log does not keep: the group and the request are one run");
  }
  const std::vector<std::string> named = {LogLine(sent, request("r-1"))};
  Check(RunOf(GroupLog(named).at(0)) == RunOf(request("r-1"), 4), "a group of a cause");

  using Names = std::vector<std::string>;
  const ScriptRun one{"r-1", 0}, two{"r-2", 0}, process{"", 7};
  ScriptRuns runs;
  Check(runs.ConnectionsOf(one).empty() && runs.SessionsOf(one).empty(), "nothing yet");
  runs.Called("c-a", one);
  runs.Called("c-b", one);
  runs.Called("c-b", two);
  runs.Called("c-c", process);
  runs.Used("session:1", one);
  runs.Used("session:2", two);
  Check(runs.ConnectionsOf(one) == Names{"c-a", "c-b"} && runs.ConnectionsOf(two) == Names{"c-b"} && runs.ConnectionsOf(process) == Names{"c-c"}, "each run's connections");
  Check(runs.SessionsOf(one) == Names{"session:1"} && runs.SessionsOf(two) == Names{"session:2"} && runs.SessionsOf(process).empty(), "and sessions");
  Check(runs.ConnectionsOf({"", 0}).empty(), "a run with neither is none of them");
  runs.ConnectionClosed("c-a");
  runs.ConnectionClosed("c-a");
  runs.SessionEnded("session:1");
  Check(runs.ConnectionsOf(one) == Names{"c-b"} && runs.SessionsOf(one).empty() && runs.SessionsOf(two).size() == 1, "what closed or ended is forgotten, alone");
  // A connection that changes its cause for each request is remembered for the newest.
  for (size_t i = 0; i < kMaxRunsKept; ++i) runs.Called("c-b", {"n-" + std::to_string(i), 0});
  Check(runs.ConnectionsOf(one).empty() && runs.ConnectionsOf({"n-0", 0}) == Names{"c-b"}, "at most that many runs of one connection, the newest");
  runs.Called("c-b", {"n-0", 0});
  runs.Called("c-b", {"last", 0});
  Check(runs.ConnectionsOf({"n-0", 0}).size() == 1 && runs.ConnectionsOf({"n-1", 0}).empty(), "one that comes back counts as new");
  runs.Clear();
  Check(runs.ConnectionsOf(process).empty() && runs.SessionsOf(two).empty(), "the channel closed");

  Check(Has(ScriptStoppedText(1, 0), "Stopped: Crescent closed 1 connection, and took back"), "one connection: " + ScriptStoppedText(1, 0));
  Check(Has(ScriptStoppedText(2, 1), "closed 2 connections and ended 1 script session, and"), "both: " + ScriptStoppedText(2, 1));
  Check(Has(ScriptStoppedText(0, 2), "Stopped: Crescent ended 2 script sessions, and"), "sessions alone: " + ScriptStoppedText(0, 2));
  Check(Has(ScriptStoppedText(0, 0, true), "Stopped: Crescent ended its recording, and") && Has(ScriptStoppedText(1, 0, true), "closed 1 connection and ended its recording, and"), "a film");
  CheckEq(ScriptStoppedText(0, 0), "This script was not connected any more. Nothing had to be stopped.", "neither");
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
  CloseOutcome CloseTab(const std::string& window, const TabRef& tab) override {
    calls.push_back("close " + window + " " + tab.id.substr(0, 4));
    lives.push_back(tab.live);
    const auto found = closes.find(window + " " + tab.id);
    return found == closes.end() ? CloseOutcome::kClosed : found->second;
  }
  bool MuteTab(const std::string& window, const TabRef& tab, bool muted) override {
    calls.push_back(std::string(muted ? "mute " : "unmute ") + window + " " + tab.id.substr(0, 4));
    lives.push_back(tab.live);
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
  std::vector<std::string> MoveTabs(const std::string& window, const std::vector<TabRef>& tabs, const std::string& space, const std::string& folder,
                                    bool pin) override {
    std::string call = "move " + window + " ";
    std::vector<std::string> done;
    for (const TabRef& tab : tabs) {
      call += (tab.id == tabs.front().id ? "" : ",") + tab.id.substr(0, 4);
      lives.push_back(tab.live);
      if (!stays.contains(tab.id)) done.push_back(tab.id);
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
  std::vector<std::string> lives;  // the live id of each tab asked for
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
      for (const TabCopy& copy : tab.copies) out += copy.window + std::string(copy.pinned ? "p" : "") + (copy.favorite ? "f" : "") + (copy.split.empty() ? "" : "s");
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
  // The browser leaves a pin open, in every window: the Today tab is closed, and the pin is named under tabsLeft.
  host.closes = {{std::string("3 ") + kPin, CloseOutcome::kPinned}, {std::string("7 ") + kPin, CloseOutcome::kPinned}};
  acted = Act(host, "tabs.close", Ids({kSecond, kPin}));
  CheckEq(Keys(acted.reply, "tabs", "result"), "closed", "a Today tab is closed, and the pin is not among the tabs: " + acted.line);
  CheckHas(acted.line, std::string(R"("tabsLeft":[{"id":")") + kPin + R"(","reason":"pinned"}])", "it is named, once, with why: " + acted.line);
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

  host.closes = {{std::string("7 ") + kSecond, CloseOutcome::kWouldAsk},
                 {std::string("3 ") + kPin, CloseOutcome::kPinned},
                 {std::string("7 ") + kPin, CloseOutcome::kPinned},
                 {std::string("3 ") + kToday, CloseOutcome::kGone}};
  acted = Act(host, "tabs.close", Ids({kSecond, kPin, kToday}));
  CheckEq(Keys(acted.reply, "tabs", "result"), "refused", "what came of each: " + acted.line);
  Check(Has(acted.line, "closed before") && !Has(acted.line, "waiting"), "and why: " + acted.line);
  CheckHas(acted.line, std::string(R"({"id":")") + kSecond + R"(","reason":"would_ask"})", "a page that would ask is left open, and named with why: " + acted.line);
  CheckHas(acted.line, std::string(R"({"id":")") + kPin + R"(","reason":"pinned"})", "and so is the pin: " + acted.line);
  // One copy whose page would ask, and one that is pinned: the tab is left, and named.
  host.closes = {{std::string("3 ") + kPin, CloseOutcome::kWouldAsk}, {std::string("7 ") + kPin, CloseOutcome::kPinned}};
  acted = Act(host, "tabs.close", Ids({kPin}));
  Check(acted.reply.ok && Keys(acted.reply, "tabs", "result").empty(), "no copy closed: " + acted.line);
  CheckHas(acted.line, R"("reason":"would_ask")", "and it is named: " + acted.line);
  host.closes = {{std::string("3 ") + kPin, CloseOutcome::kWouldAsk}, {std::string("7 ") + kPin, CloseOutcome::kWouldAsk}};
  acted = Act(host, "tabs.close", Ids({kPin}));
  Check(acted.reply.ok && Keys(acted.reply, "tabs", "result").empty() && Has(acted.line, R"("reason":"would_ask")"), "with nothing closed, only tabsLeft says so: " + acted.line);
  host.closes = {{std::string("7 ") + kSecond, CloseOutcome::kWouldAsk}};
  acted = Act(host, "tabs.archive", Ids({kSecond}));
  Check(acted.reply.ok && Keys(acted.reply, "tabs", "result").empty() && Has(acted.line, R"("reason":"would_ask")"), "tabs archive is the same: " + acted.line);
  host.closes = {{std::string("3 ") + kPin, CloseOutcome::kGone}, {std::string("7 ") + kPin, CloseOutcome::kPinned}};
  acted = Act(host, "tabs.close", Ids({kPin}));
  CheckHas(acted.line, R"("reason":"pinned")", "a copy that went is not counted, and the other is named: " + acted.line);
  Check(!Has(acted.line, "refused"), "it is not said to be refused: " + acted.line);
  // A tab that joined a split view since it was looked at is not closed. It is not among the tabs closed, and `tabsLeft` says why.
  host.closes = {{std::string("3 ") + kToday, CloseOutcome::kInSplit}};
  acted = Act(host, "tabs.close", Ids({kSecond, kToday}));
  Check(acted.reply.ok && Keys(acted.reply, "tabs", "result") == "closed", "the other tab is closed: " + acted.line);
  CheckHas(acted.line, std::string(R"("tabsLeft":[{"id":")") + kToday + R"(","reason":"split_view"}])", "and the one in a split view is named, with why: " + acted.line);
  Check(!Has(acted.line, "refused"), "it is not said to be refused: " + acted.line);
  host.closes = {{std::string("3 ") + kPin, CloseOutcome::kInSplit}, {std::string("7 ") + kPin, CloseOutcome::kPinned}};
  acted = Act(host, "tabs.close", Ids({kPin}));
  CheckHas(acted.line, R"("reason":"split_view")", "a pin with a copy in a split view is named once, with the first reason: " + acted.line);
  host.closes.clear();
  host.Calls();

  acted = Act(host, "tabs.archive", Ids({kSecond, kToday}));
  CheckEq(Keys(acted.reply, "tabs", "result"), "archived,archived", "Today tabs are archived: " + acted.line);
  CheckEq(host.Calls(), "close 7 eeee; close 3 aaaa", "by the same close");
  for (const auto& [id, what] : {std::pair<const char*, const char*>{kPin, "is a pin"}, {kFavorite, "is a Favorite"}}) {
    acted = Act(host, "tabs.archive", Ids({kSecond, id}));
    Check(!acted.reply.ok && acted.reply.error.code == "not_archivable" && Has(acted.reply.error.message, id) && Has(acted.reply.error.message, what),
          std::string("tabs archive refuses what ") + what + ": " + acted.line);
    CheckEq(host.Calls(), "", "and does nothing, to the Today tab before it too");
    CheckEq(Joined(acted.log.ids), std::string(kSecond) + "," + id, "the log says what was asked");
  }
  for (const char* verb : {"tabs.close", "tabs.archive"}) {
    acted = Act(host, verb, Ids({kSecond, kPane}));
    Check(!acted.reply.ok && acted.reply.error.code == "tab_in_split" && host.Calls().empty(), std::string(verb) + " refuses a pane of a split view: " + acted.line);
  }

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
  host.opens = OpenResult::kBusy;
  acted = Act(host, "tabs.open", open({}), "3");
  Check(acted.reply.error.code == "busy" && acted.log.tab.empty() && acted.log.ids.empty(), "a picker that opened as the tab was to open: " + acted.line);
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
  CheckEq(checked("pin", Json::MakeObject()), "organize", "pin without a tab is the session's: looked for when it runs");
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

namespace {

// ---- Page sessions ----

void PageRuleTables() {
  g_section = "page rules";
  // The one list of protocol methods, spelled out again here: what the read verbs and the verbs that act send, and nothing else.
  const std::vector<std::string_view> allowed = {"Accessibility.getFullAXTree", "DOM.focus",                 "DOM.getNodeForLocation", "DOM.resolveNode",     "DOM.scrollIntoViewIfNeeded",
                                                 "Input.dispatchKeyEvent",      "Input.dispatchMouseEvent",  "Input.insertText",    "Page.captureScreenshot", "Page.createIsolatedWorld",
                                                 "Page.getLayoutMetrics",
                                                 "Runtime.callFunctionOn",      "Runtime.evaluate",          "Runtime.releaseObjectGroup"};
  const std::span<const std::string_view> methods = PageCdpMethods();
  Check(std::vector<std::string_view>(methods.begin(), methods.end()) == allowed, "the protocol methods are exactly the allowed ones");
  for (const char* method : {"Page.navigate", "Runtime.enable", "Network.getAllCookies", "Target.attachToTarget", "Page.enable", "Page.getFrameTree", "Page.setLifecycleEventsEnabled", "Page.printToPDF", "Page.captureSnapshot", "Page.startScreencast", "Page.handleJavaScriptDialog", "DOM.setFileInputFiles", "DOM.getDocument", "Input.dispatchDragEvent", "Input.synthesizeTapGesture", ""}) {
    Check(!IsAllowedPageCdpMethod(method), std::string("not sent: ") + method);
  }

  const std::vector<std::string> origins = {"https://accounts.example.com"};
  const PageRefusals refused{origins, 8787};
  struct Row {
    const char* address;
    bool webui;
    bool may;
  };
  const Row rows[] = {
      {"https://example.com/a?b#c", false, true},
      {"http://example.com:8787/", false, true},  // the Hub's port on a site far away is just a port
      {"http://localhost:3000/", false, true},
      {"http://127.0.0.1:3000/", false, true},
      {"http://[::1]:3000/", false, true},
      {"https://example.com/", true, false},  // the browser's own page, whatever it says
      {"chrome://settings/passwords", false, false},
      {"chrome-untrusted://anything", false, false},
      {"chrome-extension://abcdefgh/popup.html", false, false},
      {"devtools://devtools/bundled/inspector.html", false, false},
      {"file:///etc/hosts", false, false},
      {"data:text/html,hello", false, false},
      {"blob:https://example.com/1234", false, false},
      {"filesystem:https://example.com/t/a", false, false},
      {"view-source:https://example.com/", false, false},
      {"about:blank", false, false},
      {"ftp://example.com/", false, false},
      {"javascript:alert(1)", false, false},
      {"", false, false},
      {"https://accounts.example.com/sign-in", false, false},
      {"http://accounts.example.com/", false, false},
      {"https://accounts.example.com:8443/", false, false},
      {"https://accounts.example.com./", false, false},
      {"https://user@ACCOUNTS.example.com/", false, false},
      {"https://accounts.example.com.other.net/", false, true},
      {"http://localhost:8787/v2/vault", false, false},
      {"http://127.0.0.1:8787/", false, false},
      {"http://[::1]:8787/", false, false},
      {"http://10.0.0.1:8787/", false, false},
      {"http://172.16.0.1:8787/", false, false},
      {"http://172.32.0.1:8787/", false, true},
      {"http://192.168.0.1:8787/", false, false},
      {"http://169.254.0.1:8787/", false, false},
      {"http://100.64.0.1:8787/", false, false},
      {"http://100.128.0.1:8787/", false, true},
      {"http://computer.local:8787/", false, false},
      {"http://app.localhost:8787/", false, false},
  };
  for (const Row& row : rows) Check(MayAttachToPage(row.address, row.webui, refused) == row.may, std::string("may attach: ") + row.address);
  Check(MayAttachToPage("http://localhost:8787/", false, PageRefusals{origins, 0}), "with no Hub the port is any other");

  for (const char* good : {"default", "a.b-c_1", "1"}) Check(IsSessionName(good), std::string("a session name: ") + good);
  for (const std::string& bad : {std::string(), std::string("a b"), std::string("a/b"), std::string(65, 'a')}) Check(!IsSessionName(bad), "not a session name: " + bad);
  for (const char* good : {"docs", "A-1_b", "t", "tab", "t1x"}) Check(IsTabLabel(good), std::string("a label: ") + good);
  for (const std::string& bad : {std::string(), std::string("1a"), std::string("-a"), std::string("_a"), std::string("a b"), std::string("a.b"), std::string("t1"),
                                 std::string("t0"), std::string("t007"), std::string(65, 'a')}) {
    Check(!IsTabLabel(bad), "not a label: " + bad);
  }
  Check(ParseTabNumber("t1") == 1u && ParseTabNumber("t42") == 42u, "a tab's number");
  for (const char* bad : {"t", "t0", "t01", "1", "T1", "t1 ", "tx", "t99999999999999999999"}) Check(!ParseTabNumber(bad), std::string("no tab id: ") + bad);
  CheckEq(TabIdOf(7), "t7", "a tab's id");
}

void SessionState() {
  g_section = "page sessions";
  PageSessions sessions;
  PageSession* session = sessions.Start("Default", "default", "key-1", 1000);
  Check(session && sessions.Start("Default", "default", "key-2", 2000) == session && session->key == "key-1", "one session of a name, with its first key");
  Check(sessions.Add(*session, "a", "A", "", true) == 1 && sessions.Add(*session, "b", "B", "docs", true) == 2, "t1, t2");
  Check(session->active == "a", "the first tab is the active one");
  Check(sessions.Add(*session, "a", "A", "", true) == 0 && sessions.Add(*session, "", "A", "", true) == 0, "a tab is held once, and only a live one");
  Check(sessions.Activate(*session, "b") && !sessions.Activate(*session, "zz") && session->active == "b", "only its own tab is made active");
  Check(session->Find("t2") && session->Find("docs") == session->Find("t2") && !session->Find("t3") && !session->Find(""), "by id or label");
  Check(sessions.Remove("b") && !sessions.Remove("b") && session->active == "a", "removing the active tab leaves another active");
  Check(sessions.Add(*session, "c", "C", "", false) == 3, "a number is never given again");
  Check(sessions.Remove("a") && sessions.Remove("c") && session->active.empty() && sessions.Add(*session, "d", "D", "", true) == 4, "nor after every tab went");

  PageSession* other = sessions.Start("Default", "two", "key-2", 1000);
  Check(other && sessions.Add(*other, "d", "D", "", false) == 0, "a tab of one session is not another's");
  Check(sessions.HolderOf("d") == session && !sessions.HolderOf("zz"), "who holds a tab");
  Check(sessions.ByHolder(other->holder()) == other && !sessions.ByHolder("") && !sessions.ByHolder("session:99"), "the session of a grant");
  Check(sessions.Start("Default", "three", "k", 1000) && sessions.Start("Default", "four", "k", 1000), "four sessions");
  Check(!sessions.Start("Default", "five", "k", 1000), "and no fifth");
  Check(sessions.Start("Profile 1", "five", "k", 1000) && sessions.CountOf("Default") == kMaxSessionsPerProfile && sessions.size() == 5, "counted by Profile");

  const std::string first = session->holder();
  CheckEq(sessions.End("Default", "default"), first, "the holder of an ended session");
  CheckEq(sessions.End("Default", "default"), "", "ended once");
  PageSession* again = sessions.Start("Default", "default", "key-3", 2000);
  Check(again && again->holder() != first && again->key == "key-3" && again->tabs.empty(), "a new session is another holder");

  sessions.Add(*again, "e", "E", "", true);
  sessions.Add(*again, "f", "F", "", true);
  sessions.Activate(*again, "f");
  sessions.Prune("Default", {{"e", "E2"}});
  Check(again->tabs.size() == 1 && again->active == "e", "a tab the person closed is dropped");
  Check(again->ByLive("e") && again->ByIdentity("E2") && !again->ByIdentity("E"), "the archive id is the one the tab has now");
  sessions.Prune("Profile 1", {});
  Check(again->tabs.size() == 1, "another Profile's windows say nothing of it");

  Check(sessions.Expire(1000 + kSessionIdleMs - 1).empty(), "not before the hour");
  Check(sessions.Expire(1000 + kSessionIdleMs).size() == 4 && sessions.size() == 1, "an hour without a call ends a session");
  Check(sessions.Controlled().size() == 1 && sessions.Controlled()[0].live == "e" && sessions.Controlled()[0].profile_dir == "Default", "the tabs in use, by Profile");
  Check(sessions.EndAll().size() == 1 && sessions.size() == 0, "all end");
}

// A page that a script's act opened joins the session of the tab it came from.
void OpenedPages() {
  g_section = "pages that a script opened";
  PageSessions sessions;
  PageSession* const session = sessions.Start("Default", "default", "key-1", 1000);
  PageSession* const other = sessions.Start("Default", "other", "key-2", 1000);
  Check(session && other, "two sessions");
  if (!session || !other) return;
  sessions.Add(*session, "a", "A", "", false);
  sessions.Add(*other, "o", "O", "", true);
  Check(!sessions.MayAddOpened("nobody") && !sessions.MayAddOpened("") && sessions.AddOpened("nobody", "x", "X") == 0, "from a tab no session holds");
  Check(sessions.MayAddOpened("a") && sessions.AddOpened("a", "b", "B") == 2, "it has the next number");
  Check(session->ByLive("b") && session->ByLive("b")->opened && session->ByLive("b")->label.empty() && !session->ByLive("a")->opened, "as a tab the session opened, also from one that was handed over");
  Check(session->active == "a" && other->tabs.size() == 1, "the active tab stays, and so does the other session");
  Check(sessions.AddOpened("a", "o", "O") == 0 && sessions.HolderOf("o") == other, "never a tab another session holds");
  Check(sessions.AddOpened("b", "c", "C") == 3, "also from a tab that was opened so");

  session->ending = true;
  Check(!sessions.MayAddOpened("a") && sessions.AddOpened("a", "d", "D") == 0 && session->ending, "not while the session is ending");
  session->ending = false;
  sessions.Remove("c", LetGo::kTakenBack);
  Check(!sessions.MayAddOpened("c") && sessions.MayAddOpened("a"), "nor from a tab the person took back");

  while (session->tabs.size() < kMaxTabsToJoin) {
    const std::string live = "more-" + std::to_string(session->next);
    const bool joined = sessions.AddOpened("a", live, live) != 0;
    Check(joined, "up to the bound");
    if (!joined) return;
  }
  Check(!sessions.MayAddOpened("a") && sessions.AddOpened("a", "past", "past") == 0 && !sessions.HolderOf("past"), "and none past it");
  Check(sessions.MayAddOpened("o"), "which is each session's own");
  Check(sessions.Add(*session, "own", "own", "", true) != 0, "what the script opens itself is not counted against it");
  sessions.Remove("own");
  sessions.Remove("b");
  Check(sessions.MayAddOpened("a"), "a tab that closed makes room");

  const std::string place = sessions.NextIsolatedPlace("Default");
  PageSession* const throwaway = sessions.Start(place, "away", "key-3", 1000);
  Check(throwaway && sessions.Add(*throwaway, "i", "I", "", true) == 1, "a throwaway session");
  Check(!sessions.MayAddOpened("i") && sessions.AddOpened("i", "j", "J") == 0, "which finds its tabs by its place");
  sessions.End("Default", "default");
  Check(!sessions.MayAddOpened("a") && sessions.AddOpened("a", "k", "K") == 0, "a session that has ended takes none");
}

void SessionGrants() {
  g_section = "session grants";
  using Entry = GrantGate::Entry;
  const command::Actor person{command::ActorType::kUser, "prompt"};
  const std::string read = "page.read:https://github.com";
  const std::string act = "page.act:https://github.com";
  const std::string adopt_one = "tabs.adopt:4f2a-tab";
  const auto ask = [](const std::string& connection, const std::string& capability, const std::string& session = "session:1") {
    return Ask{"script:cli", connection, capability, "Default", session, session};
  };
  uint64_t ticket = 0;
  const auto answer = [&](GrantGate& gate, const Ask& asked, PromptChoice choice, int64_t now, SiteAccess access = SiteAccess::kAsAsked) {
    Check(gate.Enter(++ticket, asked, now) == Entry::kHeld, "held: " + asked.capability);
    return Settled(gate.Answer(person, ticket, choice, now, "then", access));
  };

  const Capability site{"page.act", "https://github.com", ""};
  CheckEq(std::string(ChoiceLabel(PromptChoice::kOnce, site, true)), "Allow for this script session", "with the session's secret");
  CheckEq(std::string(ChoiceLabel(PromptChoice::kOnce, site, false)), "Allow once", "without it");
  CheckEq(std::string(ChoiceLabel(PromptChoice::kUntilQuit, site, true)), "Allow until I quit", "a site's until-quit button");
  CheckEq(std::string(ChoiceLabel(PromptChoice::kNotNow, site, true)), "Not now", "Not now");
  CheckEq(std::string(ChoiceLabel(PromptChoice::kUntilQuit, {"tabs.close", "", ""}, false)), "Allow all scripts until I quit", "any other keeps its words");
  CheckEq(std::string(ChoiceLabel(PromptChoice::kOnce, {"tabs.adopt", "", "abc"}, false)), "Let it use this tab", "a tab's button");

  {
    GrantGate gate;
    // Read after the answer: which of two arguments is worked out first is up to the compiler.
    const std::string for_session = answer(gate, ask("c1", read), PromptChoice::kOnce, 0, SiteAccess::kRead);
    CheckEq(for_session, std::to_string(ticket) + "+", "allowed for the session");
    Check(gate.Holds(ask("c2", read)), "a later run of the same session holds it");
    Check(!gate.Holds(ask("c2", read, "session:2")) && !gate.Holds(ask("c1", read, "")), "another session, or a caller without the secret, does not");
    Check(!gate.Holds(ask("c2", act)), "reading is not control");
    Check(!gate.Holds({"script:cli", "c2", read, "Profile 1", "session:1"}), "nor another Profile");
    Check(!gate.Holds(ask("c2", "page.read:https://example.com")), "nor another site");
    const std::vector<GrantGate::Held> listed = gate.Granted();
    Check(listed.size() == 1 && listed[0].scope == GrantScope::kThisTime && listed[0].capability == read, "Settings lists it");
    CheckEq(std::string(LastsLabel(GrantScope::kThisTime, true)), "For one script session", "and says how long");
    Check(gate.Remove(person, "script:cli", read, "Default") && !gate.Holds(ask("c2", read)), "and removes it");
  }
  {
    GrantGate gate;
    answer(gate, ask("c1", read), PromptChoice::kOnce, 0, SiteAccess::kAct);
    Check(gate.Holds(ask("c2", act)) && gate.Holds(ask("c2", read)), "control covers reading");
  }
  {
    // Reading only, when control was asked for.
    GrantGate gate;
    Check(gate.Enter(100, ask("c1", act), 0) == Entry::kHeld && gate.Enter(101, ask("c2", read), 0) == Entry::kHeld, "two asks wait");
    CheckEq(Settled(gate.Answer(person, 100, PromptChoice::kUntilQuit, 0, "then", SiteAccess::kRead)), "101+ 100-", "reading is given and control refused");
    Check(gate.Holds(ask("c9", read, "")) && !gate.Holds(ask("c9", act, "")), "for every script until quit");
    Check(gate.Enter(102, ask("c3", act), 1000) == Entry::kResting, "and control is not asked again for a while");
  }
  {
    GrantGate gate;
    answer(gate, ask("c1", act, ""), PromptChoice::kOnce, 0, SiteAccess::kAct);
    Check(gate.Holds(ask("c1", act, "")) && !gate.Holds(ask("c2", act, "")), "without the secret, one connection");
    Check(gate.Granted().empty(), "which is not listed");
  }
  {
    GrantGate gate;
    answer(gate, ask("c1", act), PromptChoice::kOnce, 0, SiteAccess::kAct);
    Check(gate.Enter(200, ask("c2", act), kSessionGrantIdleMs - 1) == Entry::kAllowed, "used within 15 minutes");
    Check(gate.Enter(201, ask("c3", act), 2 * kSessionGrantIdleMs - 2) == Entry::kAllowed, "and again, 15 minutes from the last use");
    gate.Expire(3 * kSessionGrantIdleMs - 2);
    Check(!gate.Holds(ask("c4", act)), "15 minutes unused ends it");
  }
  {
    GrantGate gate;
    answer(gate, ask("c1", act), PromptChoice::kOnce, 0, SiteAccess::kAct);
    for (int64_t now = 0; now < kSessionGrantMaxMs; now += kSessionGrantIdleMs / 2) Check(gate.Enter(++ticket, ask("c2", act), now) == Entry::kAllowed, "in use");
    gate.Expire(kSessionGrantMaxMs);
    Check(!gate.Holds(ask("c2", act)), "four hours at most");
  }
  {
    GrantGate gate;
    answer(gate, ask("c1", act), PromptChoice::kOnce, 0, SiteAccess::kAct);
    answer(gate, ask("c1", "page.act:https://example.com"), PromptChoice::kOnce, 0, SiteAccess::kAct);
    answer(gate, ask("c1", act, "session:2"), PromptChoice::kOnce, 0, SiteAccess::kAct);
    gate.EndSessionSite("session:1", "https://github.com");
    Check(!gate.Holds(ask("c2", act)) && gate.Holds(ask("c2", "page.act:https://example.com")) && gate.Holds(ask("c2", act, "session:2")),
          "Stop ends that session's grant of that site");
    Check(gate.Enter(300, ask("c5", "page.read:https://other.com"), 0) == Entry::kHeld, "one waits");
    Check(gate.EndSession("session:1") == std::vector<uint64_t>{300}, "its asks go with the session");
    Check(!gate.Holds(ask("c2", "page.act:https://example.com")) && gate.Holds(ask("c2", act, "session:2")), "and its grants, no other's");
    Check(gate.EndSession("").empty() && gate.Holds(ask("c2", act, "session:2")), "no holder is no session");
    gate.CloseAll();
    Check(!gate.Holds(ask("c2", act, "session:2")), "the channel closing ends every one");
  }
  {
    // A site's "once" is for the session that was asked about, and ends with it: the same connection driving another holds nothing.
    GrantGate gate;
    const auto of = [&](const std::string& capability, const std::string& about) {
      return Ask{"script:cli", "c1", capability, "Default", std::string(), about};
    };
    answer(gate, of(act, "session:1"), PromptChoice::kOnce, 0, SiteAccess::kAct);
    answer(gate, of("tabs.read", "session:1"), PromptChoice::kOnce, 0);
    Check(gate.Holds(of(act, "session:1")) && !gate.Holds(of(act, "session:2")) && !gate.Holds(of(act, "")), "another session on the same connection does not hold it");
    gate.EndSession("session:1");
    Check(!gate.Holds(of(act, "session:1")), "and it ends with its session");
    Check(gate.Holds(of("tabs.read", "session:2")), "a grant that names no site is the connection's");
  }
  {
    // Asked about a site for a session whose secret was not shown, and the session ends while the question waits: the question goes, and nobody rests for it.
    GrantGate gate;
    const auto keyless = [&](const std::string& connection, const std::string& about) {
      return Ask{"script:cli", connection, act, "Default", std::string(), about};
    };
    Check(gate.Enter(500, keyless("c1", "session:1"), 0) == Entry::kHeld && gate.Enter(501, keyless("c2", "session:2"), 0) == Entry::kHeld, "two wait");
    Check(gate.EndSession("session:1") == std::vector<uint64_t>{500}, "the ended session's question goes with it");
    Check(gate.Front() && gate.Front()->ticket == 501, "and the next one is asked");
    Check(gate.Answer(person, 500, PromptChoice::kNotNow, 1, "t").empty(), "a late Not now to the one that went does nothing");
    Check(gate.Enter(502, keyless("c3", "session:3"), 2) == Entry::kHeld, "so no other session rests for it");
  }
  {
    // Stop takes back the site's "once" grants that were asked for that session, and no other's.
    GrantGate gate;
    const auto once = [&](const std::string& connection, const std::string& capability, const std::string& about, const std::string& profile = "Default") {
      return Ask{"script:cli", connection, capability, profile, std::string(), about};
    };
    answer(gate, once("c1", act, "session:1"), PromptChoice::kOnce, 0, SiteAccess::kAct);
    answer(gate, once("c2", "page.act:https://example.com", "session:1"), PromptChoice::kOnce, 0, SiteAccess::kAct);
    answer(gate, once("c3", act, "session:2", "Profile 1"), PromptChoice::kOnce, 0, SiteAccess::kAct);
    answer(gate, once("c4", act, "session:3"), PromptChoice::kOnce, 0, SiteAccess::kAct);
    gate.EndSessionSite("session:1", "https://github.com");
    Check(!gate.Holds(once("c1", act, "session:1")) && gate.Holds(once("c2", "page.act:https://example.com", "session:1")), "Stop ends the one-run grants of that site");
    Check(gate.Holds(once("c3", act, "session:2", "Profile 1")), "not another Profile's");
    Check(gate.Holds(once("c4", act, "session:3")), "nor another session's");
  }
  {
    // Stop all ends what lasts one run or one session at once, with no connection closing.
    GrantGate gate;
    answer(gate, ask("c1", act, ""), PromptChoice::kOnce, 0, SiteAccess::kAct);
    answer(gate, ask("c2", "page.act:https://example.com"), PromptChoice::kOnce, 0, SiteAccess::kAct);
    answer(gate, ask("c3", "page.act:https://other.example", ""), PromptChoice::kUntilQuit, 0, SiteAccess::kAct);
    gate.StopAll();
    Check(!gate.Holds(ask("c1", act, "")), "the one-run grant is gone");
    Check(!gate.Holds(ask("c2", "page.act:https://example.com")), "and the session's");
    Check(gate.Holds(ask("c4", "page.act:https://other.example", "")), "what the person allowed until quit stays");
  }
  {
    GrantGate gate;
    answer(gate, ask("c1", adopt_one), PromptChoice::kOnce, 0);
    answer(gate, ask("c2", adopt_one), PromptChoice::kOnce, 0);
    gate.Spend(ask("c1", "tabs.adopt:other"));
    Check(gate.Holds(ask("c1", adopt_one)), "spending another allowance takes nothing");
    gate.Spend(ask("c1", adopt_one));
    Check(!gate.Holds(ask("c1", adopt_one)) && gate.Holds(ask("c2", adopt_one)), "spent: that run's alone is gone");
    Check(gate.Enter(350, ask("c1", adopt_one), 1) == Entry::kHeld, "so it is asked again");
  }

  // A tab handed over: asked each time, never kept beyond the request.
  const std::string adopt = "tabs.adopt:4f2a-tab";
  const std::optional<Capability> parsed = ParseCapability(adopt);
  Check(parsed && parsed->name == "tabs.adopt" && parsed->tab == "4f2a-tab" && parsed->site.empty(), "a tab's capability");
  for (const char* bad : {"tabs.adopt", "tabs.adopt:", "tabs.adopt:a b", "tabs.adopt:https://x.com"}) Check(!ParseCapability(bad), std::string("no capability: ") + bad);
  Check(PromptChoices(*parsed) == std::vector<PromptChoice>{PromptChoice::kOnce, PromptChoice::kNotNow}, "Let it use this tab, or Not now");
  GrantTable table;
  Check(!table.Add(person, {"script:cli", adopt, "", ""}), "never stored");
  {
    GrantGate gate;
    answer(gate, ask("c1", adopt), PromptChoice::kOnce, 0);
    Check(gate.Holds(ask("c1", adopt)) && !gate.Holds(ask("c2", adopt)), "for that run alone, session or not");
    Check(!gate.Holds(ask("c1", "tabs.adopt:other")), "and that tab alone");
  }
  {
    GrantGate gate;
    answer(gate, ask("c1", adopt), PromptChoice::kNotNow, 0);
    Check(gate.Enter(400, ask("c2", adopt), 1) == Entry::kResting, "not asked again for a while");
    Check(gate.AllowRefused(person, "script:cli", adopt, "", "then").has_value() && gate.Granted().empty() && !gate.Holds(ask("c2", adopt)),
          "Settings' Allow forgets the refusal and grants nothing");
    Check(gate.Enter(401, ask("c2", adopt), 2) == Entry::kHeld, "so it is asked again");
  }

  PromptFacts facts;
  facts.capability = act;
  facts.client = "crescent";
  facts.tab_title = "Pull\nrequests";
  facts.session = true;
  PromptText text = DescribePrompt(facts);
  Check(text.access.size() == 2 && text.access[0].starts_with("Read only") && text.access[1].starts_with("Read and control"), "the two choices");
  Check(text.buttons == std::vector<std::string>{"Allow until I quit", "Allow for this script session", "Not now"}, "a site's buttons");
  Check(Has(text.lines.back(), "after 15 minutes without use or after 4 hours"), "and when the session's ends");
  Check(std::any_of(text.lines.begin(), text.lines.end(), [](const std::string& line) { return line.starts_with("Tab: \"Pull") && !Has(line, "\n"); }), "the tab, shown safely");
  facts.session = false;
  text = DescribePrompt(facts);
  Check(text.buttons[1] == "Allow once" && Has(text.lines.back(), "\"Allow once\" is for this one run"), "without the secret");
  facts.capability = adopt;
  text = DescribePrompt(facts);
  CheckEq(text.title, "Let a script use this tab?", "the adopt question");
  Check(text.access.empty() && text.buttons == std::vector<std::string>{"Let it use this tab", "Not now"}, "with no choice of access");

  const Error refused = GrantError(*FindVerb("reload"), act, GrantRefusal::kDenied);
  Check(refused.code == "site_not_allowed" && refused.site == "https://github.com" && refused.grant == act && refused.prompt == "denied", "a site's refusal");
  Check(VerdictFor("site_not_allowed") == "denied" && ExitCodeForName("site_not_allowed") == kExitRefused, "is a refusal");
}

// The browser of the page verbs: its tabs are those of `facts`, which opening and closing change.
struct FakePages : FakeActions, PageHost {
  BrowsingFacts facts = Actable();
  std::map<std::string, std::string> urls;
  std::set<std::string> unattachable;
  std::set<std::string> unloaded;  // live ids without their page
  std::map<std::string, TabFacts> away;     // tabs being dragged, by live id
  std::vector<std::string> shown;
  int made = 0;
  int keys = 0;

  // A live id of its own for each copy in each window: "3/<id>".
  FakePages() {
    for (WindowTabs& window : facts.windows) {
      for (TabFacts& tab : window.tabs) {
        tab.live = window.id + "/" + tab.id;
        urls[tab.id] = "https://github.com/pulls";
      }
    }
  }
  static std::string Live(const std::string& id) { return "3/" + id; }
  TabFacts* Find(const std::string& live, std::string* window = nullptr) {
    for (WindowTabs& each : facts.windows) {
      for (TabFacts& tab : each.tabs) {
        if (tab.live != live) continue;
        if (window) *window = each.id;
        return &tab;
      }
    }
    return nullptr;
  }
  OpenedTab OpenTab(const std::string& profile_dir, const std::string& window, const std::string& space, const std::string& url, bool background) override {
    calls.push_back("open " + profile_dir + " [" + window + "] [" + space + "] " + url + (background ? " behind" : ""));
    if (opens != OpenResult::kOpened) return {opens, "", "", ""};
    const std::string id = "new-" + std::to_string(++made);
    for (WindowTabs& each : facts.windows) {
      if (each.id != window) continue;
      TabFacts tab;
      tab.id = id;
      tab.live = window + "/" + id;
      tab.loaded = true;
      each.tabs.push_back(tab);
    }
    urls[id] = url;
    return {OpenResult::kOpened, id, window, url, window + "/" + id};
  }
  CloseOutcome ClosePageTab(const std::string& live) override {
    std::string window;
    const TabFacts* const tab = Find(live, &window);
    if (!tab) return CloseOutcome::kGone;
    const std::string id = tab->id;
    const CloseOutcome outcome = FakeActions::CloseTab(window, {id, live});
    if (outcome == CloseOutcome::kClosed) Take(live);
    return outcome;
  }
  // The tab goes, as when the person closes it.
  void Take(const std::string& live) {
    for (WindowTabs& each : facts.windows) std::erase_if(each.tabs, [&live](const TabFacts& tab) { return tab.live == live; });
  }
  // The person takes the tab out of its window to drag it, and lets it go in `window`.
  void Drag(const std::string& live) {
    away.emplace(live, *Find(live));
    Take(live);
  }
  void Drop(const std::string& live, const std::string& window) {
    for (WindowTabs& each : facts.windows) {
      if (each.id == window) each.tabs.push_back(away.at(live));
    }
    away.erase(live);
  }
  bool TabAway(const std::string& profile_dir, const std::string& live) override { return profile_dir == "Default" && away.contains(live); }
  std::optional<PageTabFacts> PageTab(const std::string& profile_dir, const std::string& live) override {
    std::string window;
    const TabFacts* const tab = Find(live, &window);
    if (!tab || std::ranges::none_of(facts.windows, [&](const WindowTabs& each) { return each.id == window && each.profile_dir == profile_dir; })) {
      return std::nullopt;
    }
    PageTabFacts out;
    out.url = urls[tab->id];
    out.title = "Title of " + tab->id;
    const std::optional<std::string> site = NormalizeSite(out.url);
    out.site = site.value_or(std::string());
    out.attachable = site && !unattachable.contains(tab->id);
    out.loaded = !unloaded.contains(live);
    return out;
  }
  std::string NewSessionKey() override { return "secret-" + std::to_string(++keys); }
  void ShowTab(const std::string& live) override { shown.push_back(live); }
};

struct Paged {
  PagePlan plan;
  PageResult result;
  ActionLog log;
  std::string code() const { return plan.error ? plan.error->code : result.reply.ok ? std::string() : result.reply.error.code; }
  std::string data() const { return LineOf(result.reply); }
};

// What a call of the default session would need, without running it.
PagePlan Planned(FakePages& host, const PageSessions& sessions, const std::string& verb, const Json& args) {
  Request request = ListOf(verb, args);
  return PlanPageVerb(request, "Default", host.facts, sessions, host);
}

// Plans and, when nothing refuses it, runs: as the dispatcher does once the plan's capability is held.
Paged Page(FakePages& host, PageSessions& sessions, const std::string& verb, const Json& args, const std::string& key = std::string(), bool may_read = false,
           const std::string& session = "default", int64_t now = 1000) {
  Request request;
  request.id = "1";
  request.verb = verb;
  request.args = args;
  request.session = session;
  request.session_key = key;
  Paged paged;
  SweepSessions(sessions, "Default", host.facts, host, now);
  paged.plan = PlanPageVerb(request, "Default", host.facts, sessions, host);
  if (paged.plan.error) return paged;
  PageReads reads;
  reads.tabs = may_read;
  paged.result = RunPageVerb(request, paged.plan, "Default", host.facts, sessions, host, host, reads, now, &paged.log);
  return paged;
}

void PageVerbs() {
  g_section = "page verbs";
  for (const Verb& verb : Verbs()) {
    const std::set<std::string_view> page = {"open",       "back",     "forward",  "reload",    "close",     "tab.list",   "tab.new",    "tab.select",
                                             "tab.close",  "tab.adopt", "snapshot", "wait",      "get.text",  "get.html",   "get.value",  "get.attr",
                                             "get.title",  "get.url",   "get.count", "get.box",  "is.visible", "is.enabled", "is.checked",
                                             "click",      "dblclick",  "fill",     "type",      "press",      "hover",      "focus",       "select",     "check",
                                             "uncheck",    "scroll",    "scrollintoview",        "find.role",  "find.text",  "find.label",  "find.placeholder",
                                             "find.testid", "eval",     "screenshot"};
    Check(IsPageVerb(verb.name) == page.contains(verb.name), std::string(verb.name) + ": whether it is a page verb");
  }
  Check(FindVerb("tab.adopt")->capability == "tabs.adopt", "handing a tab over is asked for by its own capability");
  const auto args_code = [](const std::string& verb, const Json& args, const std::string& session = "default") {
    Request request = ListOf(verb, args);
    request.session = session;
    const std::optional<Error> error = CheckPageArgs(request);
    return error ? error->code : std::string();
  };
  CheckEq(args_code("open", Object({{"url", "https://example.com"}})), "", "an address");
  CheckEq(args_code("open", Object({{"url", "about:blank"}})), "", "the blank page");
  for (const char* bad : {"chrome://settings", "file:///etc/hosts", "javascript:alert(1)", "example.com"}) {
    CheckEq(args_code("open", Object({{"url", bad}})), "bad_args", std::string("open does not take ") + bad);
    CheckEq(args_code("tab.new", Object({{"url", bad}})), "bad_args", std::string("nor tab new ") + bad);
  }
  CheckEq(args_code("tab.new", Object({{"label", "t3"}})), "bad_args", "a label like an id");
  CheckEq(args_code("tab.list", Json::MakeObject(), "a b"), "bad_args", "a session's name");
  CheckEq(args_code("status", Json::MakeObject(), "a b"), "", "which other verbs do not use");

  {
    FakePages host;
    PageSessions sessions;
    Check(Page(host, sessions, "tab.list", Json::MakeObject()).data().find("\"tabs\":[]") != std::string::npos && sessions.size() == 0, "listing starts no session");
    Paged first = Page(host, sessions, "open", Object({{"url", "https://example.com/a?q=secret"}}));
    Check(first.plan.capability == "open" && first.code().empty(), "open with no tab needs only open");
    CheckHas(first.data(), "\"tab\":\"t1\"", "the first tab is t1");
    CheckHas(first.data(), "\"sessionKey\":\"secret-1\"", "the reply that starts a session gives its secret");
    CheckEq(Joined(host.calls), "open Default [3] [] https://example.com/a?q=secret behind", "behind, in the window used last");
    Check(first.result.navigate && first.result.navigate->kind == PageNavigation::Kind::kWait, "and waits for the load");
    CheckEq(first.log.tab, "t1", "the log's tab");
    CheckEq(first.log.page_address, "https://example.com/a?q=secret", "and address, of which it keeps the site");

    Paged second = Page(host, sessions, "open", Object({{"url", "https://example.org/"}, {"focus", true}}));
    CheckHas(second.data(), "\"tab\":\"t1\"", "open goes to the active tab");
    Check(!Has(second.data(), "sessionKey"), "the secret is given once");
    Check(second.result.navigate && second.result.navigate->kind == PageNavigation::Kind::kLoad && second.result.navigate->url == "https://example.org/" &&
              second.result.navigate->live == "3/new-1",
          "by loading it there");
    CheckEq(Joined(host.shown), "3/new-1", "--focus shows the tab");

    Paged added = Page(host, sessions, "tab.new", Object({{"url", "https://docs.example.com/"}, {"label", "docs"}}));
    CheckHas(added.data(), "\"tab\":\"t2\"", "tab new");
    CheckHas(added.data(), "\"total\":2", "two tabs");
    CheckEq(Page(host, sessions, "tab.new", Object({{"label", "docs"}})).code(), "bad_args", "a label once");
    host.opens = OpenResult::kBusy;
    CheckEq(Page(host, sessions, "tab.new", Object({{"url", "https://docs.example.com/"}, {"focus", true}})).code(), "busy", "tab new --focus while a picker shows");
    host.opens = OpenResult::kOpened;
    Paged blank = Page(host, sessions, "tab.new", Json::MakeObject());
    Check(blank.code().empty() && !blank.result.navigate, "a tab with no address loads nothing to wait for");
    CheckHas(host.calls.back(), "about:blank", "the blank page");

    const std::string listed = Page(host, sessions, "tab.list", Json::MakeObject()).data();
    CheckHas(listed, "\"label\":\"docs\"", "labels are listed");
    Check(!Has(listed, "url") && !Has(listed, "Title of"), "no address or title without the grant");
    CheckHas(Page(host, sessions, "tab.list", Json::MakeObject(), "", true).data(), "\"title\":\"Title of new-2\"", "with tabs.read, both");

    {
      // A page that a script's click opened, on a site nobody was asked about: listed as any other tab, and read or acted on under its own site's grant.
      FakePages pages;
      PageSessions held;
      Page(pages, held, "open", Object({{"url", "https://example.com/"}}));
      const OpenedTab made = pages.OpenTab("Default", "3", "", "https://other.example/private?q=1", true);
      Check(held.AddOpened("3/new-1", made.live, made.id) == 2, "it joins");
      const std::string after = Page(pages, held, "tab.list", Json::MakeObject()).data();
      Check(Has(after, "\"t2\"") && !Has(after, "other.example") && !Has(after, "Title of"), "with its number, and neither its address nor its title");
      CheckEq(Planned(pages, held, "click", Object({{"selector", "a"}})).capability, "page.act:https://example.com", "acts go to the active tab, as before");
      Page(pages, held, "tab.select", Object({{"tab", "t2"}}));
      CheckEq(Planned(pages, held, "snapshot", Json::MakeObject()).capability, "page.read:https://other.example", "a read of it needs its site");
      CheckEq(Planned(pages, held, "click", Object({{"selector", "a"}})).capability, "page.act:https://other.example", "and so does an act");
      const Paged ended = Page(pages, held, "close", Object({{"tabs", true}}));
      Check(ended.code().empty() && !pages.Find("3/new-1") && !pages.Find("3/new-2") && held.size() == 0, "close --tabs closes it too");
    }

    CheckHas(Page(host, sessions, "tab.select", Object({{"tab", "docs"}})).data(), "\"tab\":\"t2\"", "by label");
    CheckEq(sessions.Find("Default", "default")->active, "3/new-2", "is made active");
    Paged closed = Page(host, sessions, "tab.close", Object({{"tab", "t2"}}));
    Check(closed.plan.capability == "open" && closed.code().empty(), "closing a tab the session opened needs only open");
    CheckEq(Page(host, sessions, "tab.select", Object({{"tab", "t2"}})).code(), "tab_gone", "a closed tab's id is gone");
    CheckEq(Page(host, sessions, "tab.select", Object({{"tab", "t9"}})).code(), "not_found", "one never given is not found");
    CheckHas(Page(host, sessions, "tab.new", Json::MakeObject()).data(), "\"tab\":\"t4\"", "and is never given again");

    host.Take("3/new-1");  // the person closes it
    CheckEq(Page(host, sessions, "tab.select", Object({{"tab", "t1"}})).code(), "tab_gone", "a tab the person closed");

    const PageSession* session = sessions.Find("Default", "default");
    Check(Page(host, sessions, "tab.list", Json::MakeObject(), session->key).plan.holder == session->holder(), "the secret names the session");
    Check(Page(host, sessions, "tab.list", Json::MakeObject(), "secret-9").plan.holder.empty() && Page(host, sessions, "tab.list", Json::MakeObject()).plan.holder.empty(),
          "a wrong one, or none, does not");
  }

  {
    FakePages host;
    PageSessions sessions;
    CheckEq(Page(host, sessions, "back", Json::MakeObject()).code(), "not_found", "back with no tab");
    CheckEq(Page(host, sessions, "tab.close", Json::MakeObject()).code(), "not_found", "tab close with no tab");
    CheckEq(Page(host, sessions, "close", Json::MakeObject()).code(), "", "close with no session");

    // Only a tab the person hands over, of a window a script may use.
    CheckEq(Page(host, sessions, "tab.adopt", Object({{"tab", kPrivate}})).code(), "not_found", "a private window's tab is not there");
    CheckEq(Page(host, sessions, "tab.adopt", Object({{"tab", kElsewhere}})).code(), "not_found", "nor another Profile's");
    Paged asked = Page(host, sessions, "tab.adopt", Object({{"tab", "active"}}));
    CheckEq(asked.plan.capability, "tabs.adopt:" + FakePages::Live(kToday), "adopting is asked for, tab by tab");
    CheckHas(asked.data(), "\"tab\":\"t1\"", "and gives the next number");
    CheckEq(Page(host, sessions, "tab.adopt", Object({{"tab", kToday}})).plan.capability, "open", "a tab the session has is not asked for again");
    CheckEq(Page(host, sessions, "tab.adopt", Object({{"tab", kToday}}), "", false, "two").code(), "tab_locked", "another session's tab");
    host.unattachable.insert(kPin);
    CheckEq(Page(host, sessions, "tab.adopt", Object({{"tab", kPin}})).code(), "never_allowed", "a page no script may use");

    CheckEq(Planned(host, sessions, "tab.close", Json::MakeObject()).capability, "tabs.close", "closing an adopted tab needs tabs.close");
    CheckEq(Planned(host, sessions, "open", Object({{"url", "https://example.com"}})).capability, "page.act:https://github.com",
            "going elsewhere in an adopted tab needs control of its site");
    for (const char* verb : {"back", "forward", "reload"}) {
      const Paged moved = Page(host, sessions, verb, Json::MakeObject());
      CheckEq(moved.plan.capability, "page.act:https://github.com", std::string(verb) + " needs control of the site");
      Check(moved.result.navigate && moved.result.navigate->live == FakePages::Live(kToday), std::string(verb) + " moves the active tab");
    }
    host.urls[kToday] = "https://elsewhere.example/";
    CheckEq(Page(host, sessions, "reload", Json::MakeObject()).plan.capability, "page.act:https://elsewhere.example", "the site the tab is on now");
    host.urls[kToday] = "about:blank";
    CheckEq(Page(host, sessions, "reload", Json::MakeObject()).code(), "unsupported", "no web page to control");
    host.urls[kToday] = "https://github.com/";

    Page(host, sessions, "tab.new", Object({{"url", "https://example.com"}}));
    host.calls.clear();
    const Paged ended = Page(host, sessions, "close", Object({{"tabs", true}}));
    CheckHas(ended.data(), "\"tabsClosed\":1", "close --tabs closes what the session opened");
    CheckEq(Joined(host.calls), "close 3 new-", "and leaves the tab the person handed over");
    Check(ended.result.ended.size() == 1 && sessions.size() == 0, "and the session ends");
  }

  {
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.new", Json::MakeObject());
    host.calls.clear();
    Page(host, sessions, "close", Json::MakeObject());
    Check(host.calls.empty(), "close leaves the tabs without --tabs");

    for (const char* name : {"a", "b", "c", "d"}) CheckEq(Page(host, sessions, "tab.new", Json::MakeObject(), "", false, name).code(), "", "a session");
    host.calls.clear();
    CheckEq(Page(host, sessions, "tab.new", Json::MakeObject(), "", false, "e").code(), "limit_reached", "no fifth session");
    CheckEq(Page(host, sessions, "tab.adopt", Object({{"tab", "active"}}), "", false, "e").code(), "limit_reached", "nor by adopting");
    Check(host.calls.empty(), "and nothing is opened for it");
    CheckEq(Page(host, sessions, "tab.new", Json::MakeObject(), "", false, "e", 1000 + kSessionIdleMs).code(), "", "until the others ran out");

    host.facts.windows.clear();
    CheckEq(Page(host, sessions, "tab.new", Json::MakeObject(), "", false, "f").code(), "no_window", "no window to open it in");
  }

  {
    // The load's end.
    Reply opened;
    opened.id = "1";
    opened.ok = true;
    opened.data = Object({{"tab", "t1"}, {"sessionKey", "secret-1"}});
    PageTabFacts now{"https://example.com/done", "Done", "https://example.com", true, true, "MAIN"};
    ActionLog log;
    PageReads none;
    Reply done = FinishNavigation(opened, {NavigationOutcome::kLoaded, "", now}, none, &log);
    Check(done.ok && Has(LineOf(done), "\"loaded\":true") && !Has(LineOf(done), "Done"), "loaded, and nothing of the page without a grant");
    CheckEq(log.page_address, "https://example.com/done", "the log has where it went");
    PageReads site;
    site.site = [](const std::string& of) { return of == "https://example.com"; };
    Check(Has(LineOf(FinishNavigation(opened, {NavigationOutcome::kStillLoading, "", now}, site, &log)), "\"title\":\"Done\""), "page.read of the site shows it");
    CheckHas(LineOf(FinishNavigation(opened, {NavigationOutcome::kStillLoading, "", now}, site, &log)), "\"loaded\":false", "still loading");
    const Reply failed = FinishNavigation(opened, {NavigationOutcome::kFailed, "ERR_NAME_NOT_RESOLVED", now}, none, &log);
    Check(!failed.ok && failed.error.code == "navigation_failed" && Has(failed.error.message, "ERR_NAME_NOT_RESOLVED"), "a page that did not load");
    CheckHas(LineOf(failed), "\"sessionKey\":\"secret-1\"", "the new session's secret is not lost with it");
    CheckEq(FinishNavigation(opened, {NavigationOutcome::kNoHistory, "", now}, none, &log).error.code, "navigation_failed", "nowhere to go back to");
    CheckEq(FinishNavigation(opened, {NavigationOutcome::kGone, ""}, none, &log).error.code, "tab_gone", "closed while loading");
  }

  {
    // The actions that take a session's tab.
    PageSessions sessions;
    PageSession* session = sessions.Start("Default", "default", "k", 0);
    sessions.Add(*session, FakePages::Live(kToday), kToday, "", true);
    sessions.Add(*session, FakePages::Live(kPin), kPin, "", false);
    std::vector<SessionWord> taken;
    const auto use = [&](const std::string& verb, const Json& args, bool* opened, const std::string& name = "default") {
      Request request = ListOf(verb, args);
      request.session = name;
      const std::optional<Error> error = UseSessionTabs(request, "Default", sessions, opened, &taken);
      return error ? error->code : LineOf(Reply{1, "", true, request.args, {}});
    };
    const auto words = [&taken] {
      std::string out;
      for (const SessionWord& word : taken) out += (out.empty() ? "" : " ") + word.word + "=" + word.live;
      return out;
    };
    bool opened = false;
    CheckHas(use("pin", Json::MakeObject(), &opened), "\"tab\":\"t1\"", "pin takes the active tab");
    CheckEq(words(), "t1=" + FakePages::Live(kToday), "as that live tab");
    Check(opened, "which the session opened");
    use("pin", Object({{"tab", "t2"}}), &opened);
    CheckEq(words(), "t2=" + FakePages::Live(kPin), "or the tab named");
    Check(!opened, "which the person handed over");
    CheckHas(use("pin", Object({{"tab", kTwin}}), &opened), kTwin, "an id of Crescent's is left as it is");
    Check(!opened && taken.empty(), "and is not the session's");
    CheckEq(use("pin", Json::MakeObject(), &opened, "none"), "bad_args", "pin with no tab anywhere");
    CheckEq(use("pin", Object({{"tab", "t9"}}), &opened), "not_found", "a number the session has not given");
    const std::string closing = use("tabs.close", Object({{"ids", List({"t1", "active"})}}), &opened);
    CheckHas(closing, "[\"t1\",\"active\"]", "the words stay as they are");
    CheckEq(words(), "t1=" + FakePages::Live(kToday), "and t1 is that live tab");
    CheckEq(use("tabs.mute", Object({{"ids", List({"t1"})}}), &opened, "none"), "not_found", "another session's number means nothing");
    CheckHas(use("tabs.open", Object({{"url", "https://example.com"}}), &opened), "example.com", "other verbs are left alone");
    CheckEq(use("pins.move", Object({{"id", "t2"}, {"space", "Home"}}), &opened), "bad_args", "pins move takes a pin's id, not a session's tab");
    CheckHas(use("pins.move", Object({{"id", kPin}, {"space", "Home"}}), &opened), kPin, "a pin's id as before");

    // The words are looked at again when the person has answered.
    use("tabs.close", Object({{"ids", List({"t1", "t2"})}}), &opened);
    const std::vector<SessionWord> asked = taken;
    const auto check = [&sessions, &asked] {
      const std::optional<Error> error = CheckSessionTabs(asked, "Default", "default", sessions);
      return error ? error->code : std::string();
    };
    CheckEq(check(), "", "the same tabs");
    sessions.Remove(FakePages::Live(kPin));
    CheckEq(check(), "tab_gone", "one the session let go of");
    sessions.Add(*sessions.Find("Default", "default"), FakePages::Live(kPin), kPin, "", false);
    CheckEq(check(), "tab_gone", "and took again: another number");
    sessions.End("Default", "default");
    PageSession* other = sessions.Start("Default", "default", "k2", 0);
    sessions.Add(*other, FakePages::Live(kToday), kToday, "", true);
    sessions.Add(*other, FakePages::Live(kPin), kPin, "", false);
    CheckEq(check(), "tab_gone", "another session of the name");
  }
}

// A session holds a live tab: not its archive id, which a restored tab and every copy of a pin share.
// What the verbs that read a page need, and what they hand back to be asked of the page (4.8). The page itself is read_test.cc's.
void ReadVerbs() {
  g_section = "read verbs";
  const std::string site = "https://example.com";
  const auto open_tab = [](FakePages& host, PageSessions& sessions) {
    Page(host, sessions, "open", Object({{"url", "https://example.com/a"}}));
    return std::string("3/new-1");
  };
  FakePages host;
  PageSessions sessions;
  CheckEq(Planned(host, sessions, "snapshot", Json::MakeObject()).error ? Planned(host, sessions, "snapshot", Json::MakeObject()).error->code : "", "not_found", "no tab to read");
  CheckEq(Page(host, sessions, "get.url", Json::MakeObject()).code(), "not_found", "nor to ask the address of");
  const std::string live = open_tab(host, sessions);
  host.urls["new-1"] = "https://example.com/a";

  for (const char* verb : {"snapshot", "get.title", "get.url", "wait"}) {
    const PagePlan plan = Planned(host, sessions, verb, std::string(verb) == "wait" ? Object({{"text", "x"}}) : Json::MakeObject());
    CheckEq(plan.capability, "page.read:" + site, std::string(verb) + " needs the site's read grant");
    CheckEq(plan.target.live, live, "of the session's tab");
    CheckEq(plan.target.site, site, "and says whose site");
  }
  for (const char* verb : {"get.text", "get.value", "get.count", "get.box", "is.visible", "is.enabled", "is.checked"}) {
    CheckEq(Planned(host, sessions, verb, Object({{"selector", "h1"}})).capability, "page.read:" + site, std::string(verb) + " needs the site's read grant");
  }
  {  // get html is not in this version: said before anyone is asked
    const PagePlan html = Planned(host, sessions, "get.html", Object({{"selector", "h1"}}));
    Check(html.error && html.error->code == "unsupported" && html.capability == "open", "get html is refused before anything is asked");
    Check(html.error && html.error->message.find("not in this version") != std::string::npos, "and says it is not in this version");
  }
  CheckEq(Planned(host, sessions, "get.attr", Object({{"selector", "a"}, {"name", "href"}})).capability, "page.read:" + site, "get attr");

  // The table says the same: every read verb needs the page's read grant, none the person's whole-browser ones.
  for (const char* verb : {"snapshot", "wait", "get.text", "get.html", "get.value", "get.attr", "get.title", "get.url", "get.count", "get.box", "is.visible", "is.enabled", "is.checked"}) {
    const Verb* const found = FindVerb(verb);
    Check(found != nullptr && found->kind == VerbKind::kRead && found->capability == "page.read", std::string(verb) + ": the table's capability is page.read");
  }

  // The job that a run hands back.
  Paged snap = Page(host, sessions, "snapshot", Object({{"interactive", true}}));
  Check(snap.code().empty() && snap.result.read && !snap.result.navigate, "a snapshot is a job for the reader");
  const ReadJob& job = *snap.result.read;
  Check(job.verb == "snapshot" && job.interactive && job.live == live && job.profile_dir == "Default" && job.session == sessions.Find("Default", "default")->serial &&
            job.document == sessions.TabOf(live)->document,
        "that names the call, the tab, the session and the document");
  Check(snap.result.reply.ok, "its reply starts ok: the data comes when the page has answered");
  CheckEq(snap.log.tab, "t1", "the log has the tab");
  CheckEq(snap.log.page_address, "https://example.com/a", "and the page's address, of which the log keeps the site");
  Check(!Page(host, sessions, "snapshot", Json::MakeObject()).result.read->interactive, "-i is off unless asked");

  // The verbs that act need the page's act grant, and hand back a job too.
  Paged click = Page(host, sessions, "click", Object({{"selector", "#a"}}));
  CheckEq(click.plan.capability, "page.act:https://example.com", "click asks to act on the site");
  Check(click.result.read && click.result.read->verb == "click" && click.result.read->live == live && click.result.read->selector.css == "#a" &&
            click.result.read->site == "https://example.com" && !click.result.navigate,
        "and is a job for the reader");
  CheckEq(click.result.reply.data.Get("tab")->as_string(), "t1", "whose reply names the tab");
  Paged filled = Page(host, sessions, "fill", Object({{"selector", "#a"}, {"text", "x y"}}));
  CheckEq(filled.result.read->value, "x y", "fill's text");
  Paged chosen = Page(host, sessions, "select", Object({{"selector", "#a"}, {"value", "de"}}));
  CheckEq(chosen.result.read->value, "de", "select's value");
  Paged pressed = Page(host, sessions, "press", Object({{"key", "Enter"}}));
  CheckEq(pressed.result.read->key, "Enter", "press's key");
  Paged scrolled = Page(host, sessions, "scroll", Object({{"direction", "up"}}));
  Check(scrolled.result.read->direction == "up" && scrolled.result.read->px == kScrollDefaultPx, "scroll, with its usual distance");
  CheckEq(std::to_string(Page(host, sessions, "scroll", Object({{"direction", "up"}, {"px", 40}})).result.read->px), "40", "or the given one");
  Paged found = Page(host, sessions, "find.role", Object({{"query", "button"}, {"action", "fill"}, {"value", "v"}, {"name", "Save"}, {"exact", true}}));
  Check(found.result.read->query == "button" && found.result.read->action == "fill" && found.result.read->value == "v" && found.result.read->name == "Save" &&
            found.result.read->exact,
        "find's words");
  CheckEq(Page(host, sessions, "click", Object({{"selector", "@e9"}})).code(), "unknown_ref", "a ref of no snapshot, before anyone is asked");
  CheckEq(Page(host, sessions, "click", Object({{"selector", "#a"}}), "", false, "other").code(), "not_found", "a session with no tab acts on nothing");

  Paged text = Page(host, sessions, "get.text", Object({{"selector", "#a b"}}));
  Check(text.result.read && text.result.read->selector.kind == Selector::Kind::kCss && text.result.read->selector.css == "#a b" && !text.result.read->ref, "a CSS selector");
  Paged attr = Page(host, sessions, "get.attr", Object({{"selector", "a"}, {"name", "href"}}));
  CheckEq(attr.result.read->name, "href", "an attribute's name");
  Paged waits = Page(host, sessions, "wait", Object({{"text", "Done"}, {"timeout", 5000}}));
  Check(waits.result.read->text == "Done" && waits.result.read->timeout_ms == 5000 && waits.result.read->ms == -1, "wait for text, with a time limit");
  Check(Page(host, sessions, "wait", Object({{"url", "**/x"}})).result.read->timeout_ms == kWaitDefaultMs, "which has a default");
  Check(Page(host, sessions, "wait", Object({{"load", "load"}})).result.read->load == "load", "a load state");

  // A pause needs no page, no tab, and no grant but the first one.
  {
    FakePages bare;
    PageSessions none;
    const PagePlan plan = Planned(bare, none, "wait", Object({{"ms", 500}}));
    Check(!plan.error && plan.capability == "open" && plan.target.live.empty(), "wait for a time needs no tab and only `open`");
    Paged run = Page(bare, none, "wait", Object({{"ms", 500}}));
    Check(run.result.read && run.result.read->ms == 500 && run.result.read->live.empty(), "and is a job with no tab");
    CheckEq(Page(bare, none, "wait", Object({{"text", "x"}})).code(), "not_found", "any other wait needs the tab");
  }

  // Refs: of this tab's last snapshot only. A ref that is not there is said before anyone is asked.
  SessionTab* const tab = sessions.TabOf(live);
  tab->refs = {SnapshotRef{3, 40, "link"}, SnapshotRef{4, 41, "button"}};
  sessions.SkipRefs(4);
  const PagePlan by_ref = Planned(host, sessions, "get.text", Object({{"selector", "@e4"}}));
  Check(!by_ref.error && by_ref.ref && by_ref.ref->backend == 41 && by_ref.document == tab->document && by_ref.capability == "page.read:" + site, "a ref of the last snapshot");
  Paged ref_run = Page(host, sessions, "get.text", Object({{"selector", "@e4"}}));
  Check(ref_run.result.read && ref_run.result.read->ref && ref_run.result.read->ref->number == 4 && ref_run.result.read->selector.kind == Selector::Kind::kRef, "is in the job");
  const PagePlan old = Planned(host, sessions, "get.text", Object({{"selector", "@e1"}}));
  Check(old.error && old.error->code == "unknown_ref" && old.capability == "open", "one of an earlier snapshot is unknown, and nothing is asked");
  CheckEq(Planned(host, sessions, "is.visible", Object({{"selector", "@e9"}})).error->code, "unknown_ref", "so is one that never was");
  Check(sessions.DropRefs(live), "the page has a new document");
  CheckEq(Planned(host, sessions, "get.text", Object({{"selector", "@e4"}})).error->code, "unknown_ref", "its refs are gone");
  CheckEq(Page(host, sessions, "get.text", Object({{"selector", "h1"}})).code(), "", "a selector is not");

  // Another session's tab is not this one's, and its refs are not either.
  CheckEq(Page(host, sessions, "snapshot", Json::MakeObject(), "", false, "other").code(), "not_found", "a session with no tab has nothing to read");
  tab->refs = {SnapshotRef{9, 1, "link"}};
  CheckEq(Page(host, sessions, "get.text", Object({{"selector", "@e9"}}), "", false, "other").code(), "not_found", "and no ref of another's");

  // What may not be read.
  host.unattachable.insert("new-1");
  CheckEq(Planned(host, sessions, "snapshot", Json::MakeObject()).error->code, "unsupported", "a page no script may use");
  host.unattachable.clear();
  host.unloaded.insert(live);
  CheckEq(Planned(host, sessions, "snapshot", Json::MakeObject()).error->code, "navigation_failed", "a tab that has no page");
  CheckEq(Planned(host, sessions, "get.url", Json::MakeObject()).error ? "error" : "", "", "but its address can be asked for");
  host.unloaded.clear();
  host.urls["new-1"] = "chrome://settings";
  CheckEq(Planned(host, sessions, "get.text", Object({{"selector", "h1"}})).error->code, "unsupported", "the browser's own page");
  host.urls["new-1"] = "https://example.com/a";
  host.Take(live);
  CheckEq(Planned(host, sessions, "snapshot", Json::MakeObject()).error->code, "tab_gone", "a tab that was closed");

  // A tab in a private window is never read, whoever holds it.
  {
    FakePages hosted;
    PageSessions held;
    PageSession* session = held.Start("Default", "default", "k", 0);
    held.Add(*session, "9/" + std::string(kPrivate), kPrivate, "", false);
    held.Activate(*session, "9/" + std::string(kPrivate));
    CheckEq(Planned(hosted, held, "snapshot", Json::MakeObject()).error->code, "tab_gone", "a private window's tab is gone to a script");
    CheckEq(Planned(hosted, held, "get.title", Json::MakeObject()).error->code, "tab_gone", "whatever the read");
  }

  // Arguments.
  const auto args_code = [](const std::string& verb, const Json& args) {
    Request request = ListOf(verb, args);
    const std::optional<Error> error = CheckPageArgs(request);
    return error ? error->code : std::string();
  };
  CheckEq(args_code("get.text", Object({{"selector", ""}})), "bad_args", "an empty selector");
  CheckEq(args_code("wait", Json::MakeObject()), "bad_args", "wait for nothing");
  CheckEq(args_code("wait", Object({{"ms", 10}})), "", "wait for a time");
  CheckEq(args_code("wait", Object({{"url", "**/done"}})), "", "wait for an address: a pattern is no address to open");
  CheckEq(args_code("wait", Object({{"url", "javascript:alert(1)"}})), "", "which is only matched, never opened");
  CheckEq(args_code("get.count", Object({{"selector", "input:valid"}})), "bad_selector", "a selector that could show what was typed is refused");
}

// A ref is of one session, one tab and one document, and a number is never given twice in a browser run.
void RefsAreOwned() {
  g_section = "refs";
  FakePages host;
  PageSessions sessions;
  Page(host, sessions, "open", Object({{"url", "https://example.com/a"}}));
  Page(host, sessions, "open", Object({{"url", "https://example.com/b"}}), "", false, "other");
  const PageSession* mine = sessions.Find("Default", "default");
  const PageSession* theirs = sessions.Find("Default", "other");
  Check(mine && theirs && !mine->tabs.empty() && !theirs->tabs.empty(), "two sessions, a tab each");
  if (!mine || !theirs || mine->tabs.empty() || theirs->tabs.empty()) return;
  const std::string first = mine->tabs[0].live, second = theirs->tabs[0].live;
  Check(first != second, "two tabs");
  SessionTab* const one = sessions.TabOf(first);
  SessionTab* const two = sessions.TabOf(second);
  // Each snapshot takes the next numbers of the one counter.
  const uint64_t a = sessions.next_ref();
  one->refs = {SnapshotRef{a, 10, "link"}, SnapshotRef{a + 1, 11, "button"}};
  sessions.SkipRefs(2);
  const uint64_t b = sessions.next_ref();
  two->refs = {SnapshotRef{b, 10, "link"}};
  sessions.SkipRefs(1);
  Check(a == 1 && b == 3, "the first snapshots of two tabs have different numbers");
  const std::string ref_a = "@e" + std::to_string(a), ref_b = "@e" + std::to_string(b);
  Check(!Planned(host, sessions, "get.text", Object({{"selector", ref_a}})).error, "a tab's own ref");
  CheckEq(Planned(host, sessions, "get.text", Object({{"selector", ref_b}})).error->code, "unknown_ref", "one of another session's tab is none");
  CheckEq(Page(host, sessions, "get.text", Object({{"selector", ref_a}}), "", false, "other").code(), "unknown_ref", "nor is the other way");
  sessions.DropRefs(first);
  CheckEq(Planned(host, sessions, "get.text", Object({{"selector", ref_a}})).error->code, "unknown_ref", "one of a document that was left is none");
  Check(sessions.next_ref() == 4, "and the numbers it had are not given again");
}

void LiveTabs() {
  g_section = "live tabs";
  {
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    const PageSession* session = sessions.Find("Default", "default");
    Check(session && sessions.HolderOf("3/" + std::string(kPin)) == session && !sessions.HolderOf("7/" + std::string(kPin)), "one copy of a pin is held, no other");
    Check(sessions.Controlled().size() == 1 && sessions.Controlled()[0].live == "3/" + std::string(kPin), "and only that one is marked");
    CheckEq(Page(host, sessions, "tab.adopt", Object({{"tab", kPin}})).plan.capability, "open", "the session's copy is not asked for again");
    Paged other = Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}), "", false, "two");
    CheckEq(other.code(), "tab_locked", "the copy asked for by id is the loaded one, which is held");
  }
  {
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.new", Object({{"url", "https://example.com"}}));
    // The tab moves to the other window: the same tab.
    TabFacts moved = *host.Find("3/new-1");
    host.Take("3/new-1");
    for (WindowTabs& window : host.facts.windows) {
      if (window.id == "7") window.tabs.push_back(moved);
    }
    const Paged shown = Page(host, sessions, "tab.select", Object({{"tab", "t1"}}), "", true);
    Check(shown.code().empty() && shown.plan.window == "7", "a tab that moved is found where it is");
    CheckHas(shown.data(), "Title of new-1", "and described from there");
    // It closes, and is restored: the same archive id, another tab.
    host.Take("3/new-1");
    TabFacts restored = moved;
    restored.live = "99";
    host.facts.windows.front().tabs.push_back(restored);
    CheckEq(Page(host, sessions, "tab.select", Object({{"tab", "t1"}})).code(), "tab_gone", "a closed tab that is restored has no number");
    Check(sessions.Find("Default", "default")->tabs.empty() && sessions.Controlled().empty(), "and nothing holds it");
  }
  {
    // Which copy of a pin is taken: a loaded one, then the one the session has; "active" is the one in front of the person.
    FakePages host;
    PageSessions sessions;
    const std::string front = "3/" + std::string(kPin), behind = "7/" + std::string(kPin);
    host.Find(front)->loaded = false;
    host.Find(behind)->loaded = true;
    Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    Check(sessions.HolderOf(behind) && !sessions.HolderOf(front), "a loaded copy comes before one that is not");
    host.Find(front)->loaded = true;
    const PagePlan again = Planned(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    Check(again.capability == "open" && again.target.live == behind, "the session's own copy comes first");
    for (TabFacts& tab : host.facts.windows.front().tabs) tab.active = tab.id == kPin;
    CheckEq(Planned(host, sessions, "tab.adopt", Object({{"tab", "active"}})).capability, "tabs.adopt:" + front, "active is the copy in front, which is asked for");
  }
  {
    // A number that is held no more: what the call that names it is told depends on how the session let go of it.
    FakePages host;
    PageSessions sessions;
    const auto said = [&](const std::string& tab) {
      const PagePlan plan = Planned(host, sessions, "tab.select", Object({{"tab", tab}}));
      return plan.error ? plan.error->code + " " + plan.error->message : std::string();
    };
    for (int i = 0; i < 5; ++i) Page(host, sessions, "tab.new", Json::MakeObject());
    // The person takes t1 back.
    sessions.Remove("3/new-1", LetGo::kTakenBack);
    CheckEq(said("t1"), "tab_gone You took t1 back from this session.", "taken back with Stop, and still open");
    // The person closes t2.
    host.Take("3/new-2");
    SweepSessions(sessions, "Default", host.facts, host, 1000);
    CheckEq(said("t2"), "tab_gone t2 was closed.", "closed by the person");
    // The script closes t3, which goes.
    Page(host, sessions, "tab.close", Object({{"tab", "t3"}}));
    CheckEq(said("t3"), "tab_gone t3 was closed.", "closed by the script");
    // t5's page would ask before it is left: nothing is done, and the session holds the tab still.
    host.closes["3 new-5"] = CloseOutcome::kWouldAsk;
    CheckEq(Page(host, sessions, "tab.close", Object({{"tab", "t5"}})).code(), "tab_would_ask", "a page that would ask is not closed");
    CheckEq(said("t5"), "", "and the session holds its tab still");
    CheckEq(said("t9").substr(0, 9), "not_found", "a number never given");
  }
  {
    // A tab that closes is closed.
    FakePages host;
    PageSessions sessions;
    const auto said = [&](const std::string& tab) {
      const PagePlan plan = Planned(host, sessions, "tab.select", Object({{"tab", tab}}));
      return plan.error ? plan.error->message : std::string();
    };
    Page(host, sessions, "tab.new", Json::MakeObject());
    Page(host, sessions, "tab.new", Json::MakeObject());
    Page(host, sessions, "tab.new", Json::MakeObject());
    Page(host, sessions, "tab.close", Object({{"tab", "t1"}}));
    CheckEq(said("t1"), "t1 was closed.", "gone at once");
  }
  {
    // While a private or Guest window is on screen nothing is adopted, whichever way the tab is named, and whether the session holds it or not.
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    host.facts.private_window_open = true;
    const char* const message = "A private or Guest window is open, so a script cannot adopt a tab now. Close it or minimize it, then try again.";
    const PagePlan active = Planned(host, sessions, "tab.adopt", Object({{"tab", "active"}}));
    Check(active.error && active.error->code == "private_window", "active: nothing to hand over");
    CheckEq(active.error ? active.error->message : std::string(), message, "and why");
    const PagePlan other = Planned(host, sessions, "tab.adopt", Object({{"tab", kFavorite}}));
    Check(other.error && other.error->code == "private_window", "a tab named by its id too");
    const PagePlan held = Planned(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    Check(held.error && held.error->code == "private_window", "and one the session holds already");
    const PagePlan nowhere = Planned(host, sessions, "tab.adopt", Object({{"tab", "no-such-tab"}}));
    Check(nowhere.error && nowhere.error->code == "private_window", "before the tab is looked for");
    host.facts.private_window_open = false;
    Check(!Planned(host, sessions, "tab.adopt", Object({{"tab", kFavorite}})).error, "with none open it is asked for");
  }
  {
    // One tab whose page would ask before it is left: nothing is done, and the session keeps it.
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.new", Json::MakeObject());
    host.closes["3 new-1"] = CloseOutcome::kWouldAsk;
    const Paged closing = Page(host, sessions, "tab.close", Json::MakeObject());
    CheckEq(closing.code(), "tab_would_ask", "tab close says the person must close it");
    CheckHas(closing.result.reply.error.message, "Close the tab in Crescent yourself", "and what to do");
    const PageSession* session = sessions.Find("Default", "default");
    Check(session && session->tabs.size() == 1 && session->tabs[0].live == "3/new-1" && closing.result.ended.empty(), "the session holds the tab still");
  }
  {
    // `close --tabs` leaves a page that would ask, names it with the reason, and the session ends with it let go.
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.new", Json::MakeObject());
    Page(host, sessions, "tab.new", Json::MakeObject());
    Page(host, sessions, "tab.adopt", Object({{"tab", "active"}}));
    host.closes["3 new-1"] = CloseOutcome::kWouldAsk;
    const Paged closing = Page(host, sessions, "close", Object({{"tabs", true}}));
    CheckHas(closing.data(), "\"closed\":true", "the session is over");
    CheckHas(closing.data(), "\"tabsClosed\":1", "one closed");
    CheckHas(closing.data(), "{\"tab\":\"t1\",\"reason\":\"would_ask\"}", "and the one that would ask is named with why");
    Check(!Has(closing.data(), "tabsWaiting") && sessions.size() == 0 && closing.result.ended.size() == 1, "the session ends, and nothing waits");
  }
}

// What is compared between asking the person and doing it.
void AskedTargets() {
  g_section = "asked targets";
  const auto code = [](const PageTarget& asked, const PageTarget& now) {
    const std::optional<Error> error = CheckSameTarget(asked, now);
    return error ? error->code : std::string();
  };
  CheckEq(code({1, "a"}, {1, "a"}), "", "the same");
  CheckEq(code({1, "a"}, {1, "b"}), "tab_gone", "another tab");
  CheckEq(code({1, "a"}, {1, ""}), "tab_gone", "no tab any more");
  CheckEq(code({1, "a"}, {2, "a"}), "tab_gone", "another session of the name");
  CheckEq(code({1, "a"}, {0, "a"}), "tab_gone", "the session ended");
  CheckEq(code({0, "a"}, {2, "a"}), "tab_gone", "a session of the name was started since");
  CheckEq(code({0, "a"}, {0, "a"}), "", "still no session");
  CheckEq(code({1, ""}, {1, "c"}), "tab_gone", "the session got a tab since");
  CheckEq(code({1, "a", "https://a.example"}, {1, "a", "https://b.example"}), "tab_gone", "the tab shows another site");
  CheckEq(code({1, "a", ""}, {1, "a", "https://b.example"}), "tab_gone", "or a site where it showed none");

  FakePages host;
  PageSessions sessions;
  Page(host, sessions, "tab.new", Object({{"url", "https://example.com"}}));
  const PagePlan asked = Planned(host, sessions, "reload", Json::MakeObject());
  Page(host, sessions, "tab.new", Object({{"url", "https://example.com/other"}}));
  Page(host, sessions, "tab.select", Object({{"tab", "t2"}}));
  const PagePlan now = Planned(host, sessions, "reload", Json::MakeObject());
  CheckEq(now.capability, asked.capability, "the same site, so the same grant");
  CheckEq(code(asked.target, now.target), "tab_gone", "and yet another tab");

  // A tab to hand over is named in words: its grant's number stays in the field a program reads.
  const Error adopt = GrantError(*FindVerb("tab.adopt"), "tabs.adopt:2", GrantRefusal::kDenied);
  CheckEq(adopt.message, "\"tab adopt\" needs your permission to use that tab: you chose Not now.", "no tab number in what is said");
  CheckEq(adopt.grant, "tabs.adopt:2", "which the program still gets");
  Check(GrantError(*FindVerb("tab.adopt"), "tabs.adopt:2", GrantRefusal::kResting).message.find("Settings") == std::string::npos,
        "Settings cannot allow a tab, and is not offered");
  const Error stopped = GrantError(*FindVerb("reload"), "page.act:https://github.com", GrantRefusal::kStopped);
  Check(stopped.code == "site_not_allowed" && stopped.prompt == "denied" && Has(stopped.message, "Stop"), "refused by Stop");
  const Error changed = GrantError(*FindVerb("reload"), "page.act:https://github.com", GrantRefusal::kChanged);
  Check(changed.code == "site_not_allowed" && changed.prompt == "blocked" && Has(changed.message, "changed"), "refused since what was asked changed");
}

// The one navigation a page verb follows.
void LoadWatching() {
  g_section = "load watching";
  using O = NavigationOutcome;
  const auto is = [](std::optional<O> got, O want) { return got && *got == want; };
  {
    LoadWatch watch;
    Check(!watch.Expect(2, true), "asked");
    Check(!watch.Stopped(), "the end of another load is not its end");
    Check(!watch.Finished(1, true, false, false, true) && !watch.Finished(1, false, false, false, false), "nor is another navigation's");
    Check(!watch.Stopped(), "still");
    Check(!watch.Finished(2, true, false, false, true), "committed, still loading");
    Check(is(watch.Stopped(), O::kLoaded), "loaded");
  }
  {
    LoadWatch watch;
    watch.Expect(2, true);
    watch.Finished(2, true, false, false, true);
    Check(!watch.Started(3, false, false) && is(watch.Stopped(), O::kLoaded), "a navigation that only begins, once ours is there, ends nothing");
  }
  {
    LoadWatch watch;
    watch.Expect(2, true);
    watch.Finished(2, true, false, false, true);
    Check(!watch.Started(3, true, false) && is(watch.Stopped(), O::kLoaded), "nor does one of the page's");
  }
  {
    LoadWatch watch;
    Check(!watch.Started(2, false, false), "started before its id was known");
    watch.Expect(2, false);
    Check(!watch.Started(3, false, false), "so another beside it does not end it");
  }
  {
    LoadWatch watch;
    watch.Expect(2, false);
    Check(is(watch.Started(3, false, false), O::kReplaced), "another before ours started");
    LoadWatch running;
    running.Expect(2, true);
    Check(!running.Started(3, false, false), "another beside ours, which may still arrive");
    Check(is(running.Finished(2, false, false, true, false), O::kReplaced), "and was given up");
  }
  {
    LoadWatch watch;
    watch.Expect(2, true);
    Check(is(watch.Finished(2, false, false, false, false), O::kFailed), "refused by the network");
    LoadWatch at_once;
    at_once.Expect(4, true);
    Check(is(at_once.Finished(4, true, true, false, true), O::kLoaded), "the same document");
    LoadWatch early;
    Check(!early.Finished(5, false, false, false, false), "ended before its id was known");
    Check(is(early.Expect(5, false), O::kFailed), "and told then");
  }
  {
    LoadWatch watch;
    watch.ExpectReload();
    Check(!watch.Started(7, false, false) && !watch.Finished(7, true, true, false, true), "another navigation is not the reload");
    Check(!watch.Started(8, true, true) && !watch.Started(9, false, true), "the browser's reload is");
    Check(!watch.Finished(8, false, false, false, false) && !watch.Finished(9, true, false, false, true), "followed by its id");
    Check(is(watch.Stopped(), O::kLoaded), "loaded");
  }
  {
    LoadWatch watch;
    watch.Expect(0, false);
    Check(!watch.Started(3, false, false) && is(watch.Stopped(), O::kLoaded), "with nothing to follow, the end of the load");
  }
  Reply opened;
  opened.id = "1";
  opened.ok = true;
  opened.data = Object({{"tab", "t1"}});
  ActionLog log;
  const Reply replaced = FinishNavigation(opened, {O::kReplaced, ""}, PageReads(), &log);
  Check(!replaced.ok && replaced.error.code == "navigation_failed" && Has(replaced.error.message, "took its place"), "what a replaced load says");
  opened.data = Object({{"tab", "t1"}, {"sessionKey", "secret-1"}});
  const Reply stopped = FinishNavigation(opened, {O::kStopped, ""}, PageReads(), &log);
  Check(!stopped.ok && stopped.error.code == "tab_gone" && Has(stopped.error.message, "Stop") && stopped.error.session_key == "secret-1",
        "what a load says when Stop was pressed, with the key of a session it started");
}

// A grant in use stays, and the log says which session.
void SessionUse() {
  g_section = "session grants in use";
  const command::Actor person{command::ActorType::kUser, "prompt"};
  const Ask act{"script:cli", "c1", "page.act:https://github.com", "Default", "session:1", "session:1"};
  const Ask read{"script:cli", "c2", "page.read:https://github.com", "Default", "session:1", "session:1"};
  GrantGate gate;
  gate.Enter(1, act, 0);
  gate.Answer(person, 1, PromptChoice::kOnce, 0, "then", SiteAccess::kAct);
  Check(gate.Use(read, kSessionGrantIdleMs - 1), "a read, 14 minutes on");
  Check(gate.Use(read, 2 * kSessionGrantIdleMs - 2), "starts the idle time again");
  Check(gate.Holds(act), "for what carries it");
  Check(!gate.Use(act, 3 * kSessionGrantIdleMs - 2) && !gate.Holds(act), "15 minutes unused ends it, at the next use");

  gate.Enter(2, act, 0);
  gate.Answer(person, 2, PromptChoice::kUntilQuit, 0, "then", SiteAccess::kAct);
  gate.Enter(3, {"script:cli", "c3", "page.act:https://example.com", "Default", "", ""}, 0);
  gate.Enter(4, {"script:cli", "c4", "tabs.adopt:7", "Default", "", ""}, 0);
  Check(gate.StopAll() == std::vector<uint64_t>{3, 4} && !gate.Front(), "Stop all drops every ask");
  Check(gate.Holds(act), "and no grant that lasts until quit");

  LogContext context;
  context.at = "2026-12-20T00:00:00.000Z";
  context.tab = "t1";
  context.session = "work";
  context.verdict = "ok";
  Request request;
  request.verb = "reload";
  request.session = "work";
  request.session_key = "0123456789abcdef";
  CheckHas(LogLine(context, request), "\"session\":\"work\"", "the log names the session");
  context.session = request.session_key;
  Check(!Has(LogLine(context, request), request.session_key), "never its secret");
  context.session = "not a name";
  Check(!Has(LogLine(context, request), "\"session\""), "nor what is no name");
  context.session.clear();
  Check(!Has(LogLine(context, request), "\"session\""), "and none without one");
}

// An action that names a session's tabs, run as the dispatcher runs it.
Acted ActHeld(FakePages& host, PageSessions& sessions, const std::string& verb, const Json& args) {
  Request request = ListOf(verb, args);
  ListContext context = Context(false);
  context.profile_dir = "Default";
  Acted acted;
  bool opened = false;
  std::vector<SessionWord> taken;
  if (std::optional<Error> error = UseSessionTabs(request, "Default", sessions, &opened, &taken)) {
    acted.reply.error = std::move(*error);
  } else {
    acted.reply = RunAction(request, context, "", host.facts, host, &acted.log, HeldWords(taken));
    NoteCloses(sessions, acted.log);
  }
  acted.line = LineOf(acted.reply);
  return acted;
}

// A session's "t1" in an action is that live tab, and no other copy.
void HeldWordsInActions() {
  g_section = "a session's tab in an action";
  const std::string front = FakePages::Live(kPin), behind = "7/" + std::string(kPin);
  {
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    host.Calls();
    ActHeld(host, sessions, "tabs.mute", Object({{"ids", List({"t1"})}}));
    CheckEq(host.Calls(), "mute 3 bbbb", "one copy is muted");
    CheckEq(Joined(host.lives), front, "the live tab held");
    ActHeld(host, sessions, "tabs.mute", Object({{"ids", List({kPin})}}));
    CheckEq(host.Calls(), "mute 3 bbbb; mute 7 bbbb", "a pin's own id is every copy, as before");
    ActHeld(host, sessions, "tabs.mute", Object({{"ids", List({"t1", kPin})}}));
    CheckEq(host.Calls(), "mute 3 bbbb; mute 7 bbbb", "with t1 before it, every copy");
    ActHeld(host, sessions, "tabs.mute", Object({{"ids", List({kPin, "t1"})}}));
    CheckEq(host.Calls(), "mute 3 bbbb; mute 7 bbbb", "with t1 after it too");
    sessions.Add(*sessions.Find("Default", "default"), behind, kPin, "", false);
    ActHeld(host, sessions, "tabs.mute", Object({{"ids", List({"t2", "t1"})}}));
    CheckEq(host.Calls(), "mute 3 bbbb; mute 7 bbbb", "two copies the session holds are both, the front one first");
    Check(Has(ActHeld(host, sessions, "pins.move", Object({{"id", "t1"}, {"space", "Home"}})).reply.error.message, "pin's id") && host.calls.empty(),
          "pins move says it takes a pin's id");
    // Nor does tabs move take it: the pin is open in both windows, and moving one copy would move both.
    const Acted moved = ActHeld(host, sessions, "tabs.move", Object({{"ids", List({"t1"})}, {"space", "Home"}}));
    Check(moved.reply.error.code == "bad_args" && Has(moved.reply.error.message, kPin) && host.calls.empty(), "tabs move says to use the pin's id: " + moved.line);
    CheckEq(ActHeld(host, sessions, "tabs.move", Object({{"ids", List({kPin, "t1"})}, {"space", "Home"}})).reply.error.code, "bad_args",
            "named beside the id too");
    Check(host.calls.empty() && ActHeld(host, sessions, "tabs.move", Object({{"ids", List({kPin})}, {"space", "Home"}})).reply.ok,
          "the pin's own id moves it");
    CheckHas(host.Calls(), "move 3 bbbb", "as the person's move does");
    sessions.Remove(behind);
    host.calls.clear();
    host.lives.clear();
    // A script does not close a pin its session holds, by the session's word for it: nothing is done, and the other copy is not touched either.
    const Acted refused_pin = ActHeld(host, sessions, "tabs.close", Object({{"ids", List({"t1"})}}));
    CheckEq(refused_pin.reply.error.code, "tab_pinned", "tabs close t1 of a pin is refused");
    CheckEq(host.Calls(), "", "and nothing is closed");
    ActHeld(host, sessions, "tabs.close", Object({{"ids", List({kPin})}}));
    CheckEq(host.Calls(), "close 3 bbbb; close 7 bbbb", "the pin's own id still closes every copy, as before");
  }
  {
    // The tab closes and is restored while the person is asked: the same archive id, another tab.
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    host.Calls();
    host.Find(front)->live = "99";
    CheckEq(ActHeld(host, sessions, "tabs.close", Object({{"ids", List({"t1"})}})).reply.error.code, "tab_gone", "the restored tab is not t1");
    CheckEq(host.Calls(), "", "and nothing is done to it");
  }
  {
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.new", Object({{"url", "https://example.com"}}));
    host.Calls();
    host.lives.clear();
    ActHeld(host, sessions, "pin", Object({{"tab", "t1"}}));
    Check(Has(host.Calls(), "move 3 new-") && Joined(host.lives) == "3/new-1", "pin pins that live tab: " + Joined(host.lives));
  }
}

// What consent was given about includes the site the tab showed.
void AskedSites() {
  g_section = "asked sites";
  FakePages host;
  PageSessions sessions;
  Page(host, sessions, "tab.adopt", Object({{"tab", kToday}}));
  for (const char* verb : {"tab.close", "open"}) {
    const Json args = std::string(verb) == "open" ? Object({{"url", "https://example.com"}}) : Json::MakeObject();
    host.urls[kToday] = "https://github.com/pulls";
    const PagePlan asked = Planned(host, sessions, verb, args);
    host.urls[kToday] = "https://other.example/";
    const PagePlan now = Planned(host, sessions, verb, args);
    const std::optional<Error> error = CheckSameTarget(asked.target, now.target);
    Check(error && Has(error->message, "another site"), std::string(verb) + ": the tab went to another site while the person was asked");
  }
  {
    // A reload asked about on a web page, and the tab has left the web: that what was asked about is gone comes before what else is wrong with the call.
    host.urls[kToday] = "https://github.com/pulls";
    const PagePlan asked = Planned(host, sessions, "reload", Json::MakeObject());
    host.urls[kToday] = "about:blank";
    const PagePlan now = Planned(host, sessions, "reload", Json::MakeObject());
    const std::optional<Error> error = CheckAsked(asked.target, now);
    Check(now.error && now.error->code == "unsupported" && error && error->code == "tab_gone", "a tab that left the web while the person was asked");
    Check(!CheckAsked(asked.target, asked), "the same tab on the same site goes on");
    PagePlan locked = asked;
    locked.error = MakeError(ErrorCode::kTabLocked, "locked");
    Check(CheckAsked(asked.target, locked) && CheckAsked(asked.target, locked)->code == "tab_locked", "with what else is wrong said");
    PagePlan none;
    none.error = MakeError(ErrorCode::kTabGone, "being moved");
    Check(CheckAsked(asked.target, none) && CheckAsked(asked.target, none)->message == "being moved", "a plan that found no tab says why itself");
    host.urls[kToday] = "https://other.example/";
  }
  {
    // A call that waited only for what is stored to be read acts on the session and the tab it was sent for.
    const PagePlan asked = Planned(host, sessions, "open", Object({{"url", "https://example.com"}}));
    Check(!CheckWaited(asked.target, asked), "nothing changed");
    PagePlan now = asked;
    now.target.live = "3/elsewhere";
    CheckEq(CheckWaited(asked.target, now) ? CheckWaited(asked.target, now)->message : "", "The session's tab changed while the call waited. Nothing was done.",
            "another tab of the session");
    now.target.session = 0;
    CheckEq(CheckWaited(asked.target, now) ? CheckWaited(asked.target, now)->message : "", "The session this was asked for has ended. Nothing was done.",
            "no session any more");
    Check(!CheckWaited(PageTarget(), asked), "a call sent with no session takes the one there is");
    PagePlan none = asked;
    none.target.live.clear();
    none.error = MakeError(ErrorCode::kTabGone, "being moved");
    Check(CheckWaited(asked.target, none) && CheckWaited(asked.target, none)->message == "being moved", "a plan that found no tab says why itself");
  }
  {
    // `tab adopt` of an id is waiting for the person and the tab is closed: it is gone, not unknown.
    FakePages closed;
    PageSessions none;
    const PagePlan asked = Planned(closed, none, "tab.adopt", Object({{"tab", kPin}}));
    closed.Take(asked.target.live);
    closed.Take("7/" + std::string(kPin));
    const PagePlan now = Planned(closed, none, "tab.adopt", Object({{"tab", kPin}}));
    CheckEq(now.error ? now.error->code : "", "not_found", "nothing by that id");
    CheckEq(CheckAsked(asked.target, now) ? CheckAsked(asked.target, now)->code : "", "tab_gone", "the one asked about is gone");
    CheckEq(CheckAsked(PageTarget(), now) ? CheckAsked(PageTarget(), now)->code : "", "not_found", "with no tab asked about, it is just not there");
  }
  const PagePlan bare = Planned(host, sessions, "tab.close", Json::MakeObject());
  Check(bare.holder.empty() && bare.about == sessions.Find("Default", "default")->holder(), "which session it is about, its secret shown or not");
  {
    // `tab adopt active` is waiting, and the tab in front is now one another session holds: what was asked about is another tab.
    FakePages front;
    PageSessions held;
    Page(front, held, "tab.adopt", Object({{"tab", kPin}}), "", false, "two");
    const auto show = [&front](const std::string& id) {
      for (TabFacts& tab : front.facts.windows.front().tabs) tab.active = tab.id == id;
    };
    show(kToday);
    const PagePlan asked = Planned(front, held, "tab.adopt", Object({{"tab", "active"}}));
    show(kPin);
    const PagePlan now = Planned(front, held, "tab.adopt", Object({{"tab", "active"}}));
    const std::optional<Error> error = CheckAsked(asked.target, now);
    Check(now.error && now.error->code == "tab_locked" && error && error->code == "tab_gone", "a stale approval says the tab asked about is not the one");
    // The very tab asked about, taken meanwhile by the other session, is said to be that session's.
    show(kToday);
    Page(front, held, "tab.adopt", Object({{"tab", kToday}}), "", false, "two");
    const PagePlan taken = Planned(front, held, "tab.adopt", Object({{"tab", "active"}}));
    Check(CheckAsked(asked.target, taken) && CheckAsked(asked.target, taken)->code == "tab_locked", "the tab asked about was taken");
  }
}

// Closes: once for a split view, told and released by what came of them, and never a tab group's last tab.
void ClosingTabs() {
  g_section = "closes";
  const auto two = [](FakePages& host, PageSessions& sessions) {
    Page(host, sessions, "tab.new", Json::MakeObject());
    Page(host, sessions, "tab.new", Json::MakeObject());
    host.Calls();
  };
  const auto split = [](FakePages& host, const std::set<std::string>& ids) {
    for (TabFacts& tab : host.facts.windows.front().tabs) {
      if (!ids.contains(tab.id)) continue;
      tab.pinned = true;
      tab.split = "split-pinned";
    }
  };
  const Json with_tabs = Object({{"tabs", true}});
  Request closing = ListOf("close", with_tabs);
  {
    // Pages that would ask before they are left: `close --tabs` closes none, names both, and the session ends with them let go.
    FakePages host;
    PageSessions sessions;
    two(host, sessions);
    host.closes["3 new-1"] = host.closes["3 new-2"] = CloseOutcome::kWouldAsk;
    const Paged closed = Page(host, sessions, "close", with_tabs);
    CheckHas(closed.data(), "{\"tab\":\"t1\",\"reason\":\"would_ask\"}", "the first is named");
    CheckHas(closed.data(), "{\"tab\":\"t2\",\"reason\":\"would_ask\"}", "and the second");
    Check(sessions.Controlled().empty() && sessions.size() == 0 && closed.result.ended.size() == 1, "the session lets both go and ends");
    // `tabs close` of a held tab that would ask: the tab is not closed, and the session still holds it.
    FakePages again;
    PageSessions held;
    Page(again, held, "tab.new", Object({{"url", "https://github.com/pulls"}}));
    again.closes["3 new-1"] = CloseOutcome::kWouldAsk;
    const Acted by_id = ActHeld(again, held, "tabs.close", Object({{"ids", List({"t1"})}}));
    Check(by_id.reply.ok && Has(by_id.line, "\"reason\":\"would_ask\"") && !Has(by_id.line, "\"result\"") && held.Controlled().size() == 1,
          "tabs close names it with the reason, and the session holds it still: " + by_id.line);
  }
  // A tab of a session on a web page, which may be handed to another.
  const auto web_tabs = [](FakePages& host, PageSessions& sessions, int count) {
    for (int i = 0; i < count; ++i) Page(host, sessions, "tab.new", Object({{"url", "https://github.com/pulls"}}));
  };
  {
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    host.closes["3 " + std::string(kPin)] = CloseOutcome::kPinned;
    CheckEq(ActHeld(host, sessions, "tabs.close", Object({{"ids", List({"t1"})}})).reply.error.code, "tab_pinned", "a held pin is not closed by the session's word for it");
    Check(sessions.Controlled().size() == 1, "and the session still holds it");
    ActHeld(host, sessions, "tabs.close", Object({{"ids", List({kPin})}}));
    Check(sessions.Controlled().size() == 1, "tabs close of the pin by its id leaves it open, and the session still holds it");
  }
  const std::string in_split = "This tab is in a split view. Take it out of the split view, or close the split view yourself.";
  {
    // A script never closes a tab of a split view, pinned or not, one it opened or one it was handed.
    for (const bool pinned : {true, false}) {
      FakePages host;
      PageSessions sessions;
      web_tabs(host, sessions, 2);
      for (TabFacts& tab : host.facts.windows.front().tabs) {
        if (tab.id != "new-1") continue;
        tab.pinned = pinned;
        tab.split = "split-a";
      }
      host.Calls();
      const PagePlan plan = Planned(host, sessions, "tab.close", Object({{"tab", "t1"}}));
      CheckEq(plan.error ? plan.error->code + " " + plan.error->message : std::string("none"), "tab_in_split " + in_split, "tab close of a pane, planned");
      Paged closed = Page(host, sessions, "tab.close", Object({{"tab", "t1"}}));
      CheckEq(closed.code(), "tab_in_split", "and refused when it runs");
      CheckEq(host.Calls(), "", "nothing is closed");
      Check(sessions.Controlled().size() == 2, "and the session is as it was");
      CheckEq(Planned(host, sessions, "tab.close", Object({{"tab", "t2"}})).error ? "refused" : "planned", "planned", "the tab beside it, outside the split view, closes");
    }
  }
  {
    // A tab handed over is the same.
    FakePages host;
    PageSessions sessions;
    split(host, {kPin, kFavorite});
    Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    host.Calls();
    const PagePlan plan = Planned(host, sessions, "tab.close", Object({{"tab", "t1"}}));
    Check(plan.error && plan.error->code == "tab_in_split", "a handed-over pane: tab close is refused before anyone is asked");
    CheckEq(host.Calls(), "", "and nothing is closed");
  }
  {
    // `tabs close` and `tabs archive` of a pane, by its id or by a session's t1: nothing is done, also to the tabs named with it.
    FakePages host;
    PageSessions sessions;
    split(host, {kPin, kFavorite});
    Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    host.Calls();
    for (const char* verb : {"tabs.close", "tabs.archive"}) {
      const Acted named = ActHeld(host, sessions, verb, Object({{"ids", List({"t1"})}}));
      CheckEq(named.reply.error.code + " " + named.reply.error.message, "tab_in_split " + in_split, std::string(verb) + " of a session's pane");
      const Acted by_id = ActHeld(host, sessions, verb, Object({{"ids", List({kToday, kFavorite})}}));
      CheckEq(by_id.reply.error.code, "tab_in_split", std::string(verb) + " of a pane by its id, with a tab beside it that is no pane's");
      CheckEq(host.Calls(), "", "nothing is closed, the tab outside the split view neither");
    }
    const Acted muted = ActHeld(host, sessions, "tabs.mute", Object({{"ids", List({"t1"})}}));
    Check(muted.reply.ok, "tabs mute still takes a pane");
    // Not a pane: the other refusal stays.
    const Acted pin = ActHeld(host, sessions, "tabs.archive", Object({{"ids", List({kToday, "t1"})}}));
    CheckEq(pin.reply.error.code, "tab_in_split", "a pane is refused before it is asked whether the tab is archivable");
  }
  {
    // A tab that joined a split view after the call looked at it: `tab close` says so, closes nothing and the session keeps the tab.
    FakePages host;
    PageSessions sessions;
    web_tabs(host, sessions, 2);
    host.closes["3 new-1"] = CloseOutcome::kInSplit;
    host.Calls();
    const Paged late = Page(host, sessions, "tab.close", Object({{"tab", "t1"}}));
    CheckEq(late.code(), "tab_in_split", "tab close of a tab that joined a split view meanwhile");
    Check(sessions.Controlled().size() == 2 && late.result.ended.empty(), "the session still holds it, and none is closing");
    CheckEq(sessions.HolderOf(FakePages::Live("new-1")) ? "held" : "free", "held", "the tab is the session's still");
  }
  {
    // `tabs close A B`, and B joins a split view as it runs: A is closed, B stays held and is named under tabsLeft.
    FakePages host;
    PageSessions sessions;
    web_tabs(host, sessions, 2);
    host.closes["3 new-2"] = CloseOutcome::kInSplit;
    host.Calls();
    const Acted both = ActHeld(host, sessions, "tabs.close", Object({{"ids", List({"t1", "t2"})}}));
    Check(both.reply.ok, "tabs close is done: " + both.line);
    CheckEq(Keys(both.reply, "tabs", "result"), "closed", "A is closed, and only A is among the tabs");
    CheckHas(both.line, "\"tabsLeft\":[{\"id\":\"", "B is named under tabsLeft");
    CheckHas(both.line, "\"reason\":\"split_view\"", "with the reason");
    CheckEq(sessions.HolderOf(FakePages::Live("new-1")) ? "held" : "free", "free", "A is let go of");
    CheckEq(sessions.HolderOf(FakePages::Live("new-2")) ? "held" : "free", "held", "B is still the session's");
  }
  {
    // `close --tabs`, and one tab joins a split view as it runs: it is left like the ones that were in one, and released.
    FakePages host;
    PageSessions sessions;
    web_tabs(host, sessions, 2);
    host.closes["3 new-2"] = CloseOutcome::kInSplit;
    host.Calls();
    const Paged all = Page(host, sessions, "close", with_tabs);
    CheckEq(all.code(), "", "close --tabs is done");
    CheckHas(all.data(), "\"tabsClosed\":1", "one tab is closed");
    CheckHas(all.data(), "\"tabsLeft\":[{\"tab\":\"t2\",\"reason\":\"split_view\"}]", "the other is left, and why");
    Check(sessions.size() == 0 && all.result.ended.size() == 1, "the session ends");
    CheckEq(sessions.HolderOf(FakePages::Live("new-2")) ? "held" : "free", "free", "and the tab is let go");
  }
  {
    // A tab the session was handed that is a pane is named too, as one it opened is.
    FakePages host;
    PageSessions sessions;
    split(host, {kPin, kFavorite});
    Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    host.Calls();
    const Paged all = Page(host, sessions, "close", with_tabs);
    CheckEq(all.code(), "", "close --tabs is done");
    CheckEq(host.Calls(), "", "nothing is closed");
    CheckHas(all.data(), "\"tabsLeft\":[{\"tab\":\"t1\",\"reason\":\"split_view\"}]", "a handed-over pane is named under tabsLeft");
    CheckEq(sessions.HolderOf(FakePages::Live(kPin)) ? "held" : "free", "free", "and let go");
    // The session held nothing else: it ends with its last tab, and the reply says so.
    Check(Has(all.data(), "\"closed\":true") && sessions.size() == 0 && all.result.ended.size() == 1, "the session ends with the last tab it held");
  }
  {
    // A script does not close a pin its session holds: `tab close` says so, and `close --tabs` leaves it, as it does a pane.
    FakePages host;
    PageSessions sessions;
    web_tabs(host, sessions, 3);
    for (TabFacts& tab : host.facts.windows.front().tabs) {
      if (tab.id == "new-1") tab.pinned = true;
    }
    host.Calls();
    const PagePlan plan = Planned(host, sessions, "tab.close", Object({{"tab", "t1"}}));
    CheckEq(plan.error ? plan.error->code : std::string("none"), "tab_pinned", "tab close of a pin is refused before anyone is asked");
    CheckEq(Page(host, sessions, "tab.close", Object({{"tab", "t1"}})).code(), "tab_pinned", "and when it runs");
    CheckEq(host.Calls(), "", "nothing is closed");
    Check(sessions.Controlled().size() == 3, "and the session is as it was");
    CheckEq(Planned(host, sessions, "tab.close", Object({{"tab", "t2"}})).error ? "refused" : "planned", "planned", "the tab beside it closes");
    const Paged all = Page(host, sessions, "close", with_tabs);
    CheckEq(all.code(), "", "close --tabs is done");
    CheckHas(all.data(), "\"tabsClosed\":2", "the two that are no pin are closed");
    CheckHas(all.data(), "\"tabsLeft\":[{\"tab\":\"t1\",\"reason\":\"pinned\"}]", "the pin is named, with why");
    Check(sessions.size() == 0 && all.result.ended.size() == 1, "and the session lets it go and ends");
    CheckEq(sessions.HolderOf(FakePages::Live("new-1")) ? "held" : "free", "free", "the pin is the session's no more");
  }
  {
    // Pinned after the call looked at it: `tab close` says so and the session keeps it; `close --tabs` leaves it with the reason.
    FakePages host;
    PageSessions sessions;
    web_tabs(host, sessions, 2);
    host.closes["3 new-1"] = CloseOutcome::kPinned;
    const Paged late = Page(host, sessions, "tab.close", Object({{"tab", "t1"}}));
    CheckEq(late.code(), "tab_pinned", "tab close of a tab pinned meanwhile");
    Check(sessions.Controlled().size() == 2 && late.result.ended.empty(), "the session keeps it, and none is closing");
    const Paged all = Page(host, sessions, "close", with_tabs);
    CheckHas(all.data(), "\"tabsLeft\":[{\"tab\":\"t1\",\"reason\":\"pinned\"}]", "close --tabs names it, with the reason");
    CheckHas(all.data(), "\"tabsClosed\":1", "and closes the other");
    Check(sessions.size() == 0, "the session ends");
  }
  {
    // `tabs close active`: the browser looks at the tab it finds, and a pin is left open and named, whatever the call named.
    FakeActions host;
    host.closes = {{std::string("3 ") + kToday, CloseOutcome::kPinned}};
    const Acted acted = Act(host, "tabs.close", Ids({"active"}));
    CheckHas(acted.line, std::string(R"("tabsLeft":[{"id":")") + kToday + R"(","reason":"pinned"}])", "the active tab, a pin, is left open and named: " + acted.line);
  }
  {
    // `tabs close` of two tabs where one was pinned meanwhile: closed, and named under tabsLeft with the reason.
    FakeActions host;
    host.closes = {{std::string("3 ") + kToday, CloseOutcome::kPinned}};
    const Acted acted = Act(host, "tabs.close", Ids({kSecond, kToday}));
    CheckEq(Keys(acted.reply, "tabs", "result"), "closed", "the other tab is closed: " + acted.line);
    CheckHas(acted.line, std::string(R"("tabsLeft":[{"id":")") + kToday + R"(","reason":"pinned"}])", "and the pin is named: " + acted.line);
  }
  {
    // `close --tabs` closes what is outside a split view and leaves the rest open, released like a pin that stays loaded.
    FakePages host;
    PageSessions sessions;
    Page(host, sessions, "tab.adopt", Object({{"tab", kPin}}));
    web_tabs(host, sessions, 3);
    for (TabFacts& tab : host.facts.windows.front().tabs) {
      if (tab.id != "new-1" && tab.id != "new-2") continue;
      tab.pinned = tab.id == "new-1";
      tab.split = "split-a";
    }
    host.Calls();
    Paged all = Page(host, sessions, "close", with_tabs);
    CheckEq(all.code(), "", "close --tabs is done");
    CheckEq(host.Calls(), "close 3 new-", "it closes the one tab outside the split view");
    CheckHas(all.data(), "\"tabsClosed\":1", "and counts it");
    CheckHas(all.data(), "\"tabsLeft\":[{\"tab\":\"t1\",\"reason\":\"pinned\"},{\"tab\":\"t2\",\"reason\":\"split_view\"},{\"tab\":\"t3\",\"reason\":\"split_view\"}]", "and says which it left, and why");
    Check(Has(all.data(), "\"closed\":true") && sessions.size() == 0 && all.result.ended.size() == 1, "the session ends, and holds none of them");
    CheckEq(sessions.HolderOf(FakePages::Live("new-1")) ? "held" : "free", "free", "a tab it left is the session's no more");
    CheckEq(sessions.HolderOf(FakePages::Live(kPin)) ? "held" : "free", "free", "nor is the one it was handed");
  }
  {
    // Only tabs in a split view: nothing is closed, and the session still ends.
    FakePages host;
    PageSessions sessions;
    web_tabs(host, sessions, 2);
    for (TabFacts& tab : host.facts.windows.front().tabs) {
      if (tab.id == "new-1" || tab.id == "new-2") tab.split = "split-a";
    }
    host.Calls();
    Paged all = Page(host, sessions, "close", with_tabs);
    CheckEq(all.code(), "", "done");
    CheckEq(host.Calls(), "", "nothing is closed");
    Check(Has(all.data(), "\"tabsClosed\":0") && Has(all.data(), "\"tabsLeft\"") && sessions.size() == 0, "the session ends and says what it left");
    // The same call again finds no session.
    CheckEq(Page(host, sessions, "close", with_tabs).code(), "", "and a second close is as for none");
  }
  {
    // A tab group goes with its last tab.
    FakePages host;
    PageSessions sessions;
    two(host, sessions);
    for (TabFacts& tab : host.facts.windows.front().tabs) {
      if (tab.id == "new-1" || tab.id == "new-2") {
        tab.group = "g";
        tab.group_tabs = 2;
      }
    }
    CheckEq(Page(host, sessions, "close", with_tabs).code(), "not_archivable", "close --tabs does not delete a tab group");
    CheckEq(host.Calls(), "", "and closes nothing");
    CheckEq(Planned(host, sessions, "tab.close", Object({{"tab", "t1"}})).capability, "open", "one tab of the two may close");
    for (TabFacts& tab : host.facts.windows.front().tabs) tab.group_tabs = 1;
    const PagePlan last = Planned(host, sessions, "tab.close", Object({{"tab", "t1"}}));
    Check(last.error && last.error->code == "not_archivable", "tab close does not take a group's last tab");
  }
}

// A tab is its session's through a drag, when it is in no window.
void DraggedTabs() {
  g_section = "a tab being dragged";
  FakePages host;
  PageSessions sessions;
  const Paged made = Page(host, sessions, "tab.new", Object({{"url", "https://example.com"}}));
  Check(made.result.navigate && made.result.navigate->profile_dir == "Default", "a load names its Profile");
  host.Drag("3/new-1");
  Page(host, sessions, "tab.list", Json::MakeObject());
  Check(sessions.Controlled().size() == 1, "it is still held, and marked");
  const PagePlan select = Planned(host, sessions, "tab.select", Object({{"tab", "t1"}}));
  Check(select.error && Has(select.error->message, "being moved"), "a call about it says why not");
  CheckEq(Page(host, sessions, "close", Object({{"tabs", true}})).code(), "tab_locked", "close --tabs does not leave it behind");
  host.Drop("3/new-1", "7");
  const Paged shown = Page(host, sessions, "tab.select", Object({{"tab", "t1"}}));
  Check(shown.code().empty() && shown.plan.window == "7", "and it is found where it was dropped");
  const Paged reloaded = Page(host, sessions, "reload", Json::MakeObject());
  Check(reloaded.result.navigate && reloaded.result.navigate->profile_dir == "Default", "as is a reload");
}

// The one navigation followed, and what else ends the wait for it.
// ---- Throwaway sessions ----

// A browser with a throwaway context for each place a tab is opened in, beside the person's windows: all are in one list, so what is not told apart shows.
struct FakeContexts : FakePages {
  int windows = 0;
  OpenedTab OpenTab(const std::string& profile_dir, const std::string& window, const std::string& space, const std::string& url, bool background) override {
    if (!IsIsolatedPlace(profile_dir) || !window.empty()) return FakePages::OpenTab(profile_dir, window, space, url, background);
    WindowTabs made_window;
    made_window.id = "T" + std::to_string(++windows);
    made_window.profile_dir = profile_dir;
    made_window.normal = true;
    facts.windows.push_back(made_window);
    return FakePages::OpenTab(profile_dir, made_window.id, space, url, background);
  }
  // A tab the page or the person opens in that window.
  std::string PopUp(const std::string& window, const std::string& id, const std::string& url) {
    for (WindowTabs& each : facts.windows) {
      if (each.id != window) continue;
      TabFacts tab;
      tab.id = id;
      tab.live = window + "/" + id;
      tab.loaded = true;
      each.tabs.push_back(tab);
    }
    urls[id] = url;
    return window + "/" + id;
  }
  void CloseWindow(const std::string& window) {
    std::erase_if(facts.windows, [&window](const WindowTabs& each) { return each.id == window; });
  }
};

// As the dispatcher does: the place, a look at it, the place again (the look may have ended the session), then the plan and what it does.
Paged InPlace(FakeContexts& host, PageSessions& sessions, const std::string& verb, const Json& args, const std::string& name = "default", int64_t now = 1000,
              std::string* at = nullptr) {
  Request request;
  request.id = "1";
  request.verb = verb;
  request.args = args;
  request.session = name;
  Paged paged;
  PagePlace place = ChoosePlace(request, "Default", sessions);
  if (!place.error) {
    SweepSessions(sessions, place.dir, host.facts, host, now);
    place = ChoosePlace(request, "Default", sessions);
  }
  if (at) *at = place.dir;
  if (place.error) {
    paged.plan.error = place.error;
    return paged;
  }
  paged.plan = PlanPageVerb(request, place.dir, host.facts, sessions, host);
  if (paged.plan.error) return paged;
  PageReads reads;
  reads.tabs = IsIsolatedPlace(place.dir);
  paged.result = RunPageVerb(request, paged.plan, place.dir, host.facts, sessions, host, host, reads, now, &paged.log);
  return paged;
}

void Throwaways() {
  g_section = "throwaway sessions";
  const Json flag = Object({{"url", "https://example.com/"}, {"isolated", true}});
  const Json here = Object({{"url", "https://example.com/"}});
  const Json script = Object({{"script", "1+1"}});
  Check(!IsIsolatedPlace("Default") && !IsIsolatedPlace("Profile 1") && !IsIsolatedPlace("isolated-1") && IsIsolatedPlace("Default/isolated-1"), "a place is not a directory");
  CheckEq(OwnerOf("Profile 1/isolated-12"), "Profile 1", "whose it is");
  CheckEq(OwnerOf("Profile 1"), "Profile 1", "a directory is its own");

  {  // eval in the person's Profile: refused whatever there is, and before anything is asked or looked at.
    FakeContexts host;
    PageSessions sessions;
    CheckEq(InPlace(host, sessions, "eval", script).code(), "eval_not_allowed", "eval with no session");
    Page(host, sessions, "open", here);
    const Paged refused = InPlace(host, sessions, "eval", script);
    CheckEq(refused.code(), "eval_not_allowed", "eval in the person's Profile");
    Check(refused.plan.capability != "page.act:https://example.com" && refused.plan.target.live.empty(), "with no tab looked at");
    CheckEq(Planned(host, sessions, "eval", script).error->code, "eval_not_allowed", "the plan refuses it too, whoever chose the place");
    Request twice = ListOf("eval", script);
    host.facts.private_window_open = true;
    CheckEq(ChoosePlace(twice, "Default", sessions).error->code, "eval_not_allowed", "a private window of the person's changes nothing");
    CheckEq(InPlace(host, sessions, "open", flag).code(), "bad_args", "--isolated does not turn a session of the Profile into another kind");
    Check(host.windows == 0 && sessions.size() == 1, "and nothing was made");
  }
  {
    FakeContexts host;
    PageSessions sessions;
    std::string place;
    const Paged first = InPlace(host, sessions, "open", flag, "default", 1000, &place);
    CheckEq(place, "Default/isolated-1", "the place of the first");
    CheckEq(first.plan.capability, "page.isolated", "the one grant it needs");
    Check(first.plan.window.empty() && host.windows == 1, "in a window made for it, and not in one of the person's");
    CheckEq(Joined(host.calls), "open Default/isolated-1 [T1] [] https://example.com/ behind", "behind");
    CheckHas(first.data(), "\"isolated\":true", "the reply says so");
    Check(first.result.navigate && first.result.navigate->profile_dir == place, "the load is looked for in that context");
    CheckHas(first.data(), "\"sessionKey\":\"secret-1\"", "with a key of its own");
    // The name alone finds it from now on.
    const Paged moved = InPlace(host, sessions, "open", Object({{"url", "https://example.org/"}}), "default", 1000, &place);
    Check(moved.code().empty() && place == "Default/isolated-1" && moved.result.navigate->kind == PageNavigation::Kind::kLoad, "a later call finds it by its name");
    for (const char* verb : {"snapshot", "get.text", "click", "reload", "back", "eval", "tab.list", "wait", "screenshot"}) {
      Json args = Json::MakeObject();
      if (std::string_view(verb) == "get.text" || std::string_view(verb) == "click" || std::string_view(verb) == "wait") args.Set("selector", "p");
      if (std::string_view(verb) == "eval") args = script;
      const Paged done = InPlace(host, sessions, verb, args);
      Check(done.code().empty() && done.plan.capability == "page.isolated", std::string(verb) + " needs page.isolated and no site: " + done.code() + " " + done.plan.capability);
      if (done.result.read) Check(done.result.read->site.empty() && done.result.read->profile_dir == place, std::string(verb) + " is held to no site");
      if (std::string_view(verb) == "eval") CheckEq(done.result.read->script, "1+1", "the script goes with it");
    }
    CheckHas(InPlace(host, sessions, "tab.list", Json::MakeObject()).data(), "\"url\"", "its addresses are the script's own");
    CheckEq(InPlace(host, sessions, "tab.adopt", Object({{"tab", "active"}})).code(), "bad_args", "it takes no tab of the person's");
    {
      Request adopt = ListOf("tab.adopt", Object({{"tab", "active"}}));
      CheckEq(PlanPageVerb(adopt, place, host.facts, sessions, host).error->code, "bad_args", "nor by the plan");
      const PagePlace chosen = ChoosePlace(adopt, "Default", sessions);
      Check(chosen.error && chosen.error->code == "bad_args", "and it is refused before the plan");
    }
    // A tab of the person's is nowhere in it, and one of its tabs is nowhere in theirs.
    const PageSession* const held = sessions.Find(place, "default");
    Check(held && held->tabs.size() == 1 && held->tabs[0].live == "T1/new-1", "it holds its own tab and none of the person's");
    CheckEq(InPlace(host, sessions, "tab.adopt", Object({{"tab", "new-1"}}), "other").code(), "not_found", "a session of the Profile cannot be handed its tab");
    // A second name in the Profile sees nothing of it.
    Page(host, sessions, "open", here, "", false, "mine");
    Check(sessions.Find("Default", "mine") && sessions.Find("Default", "mine")->tabs.size() == 1 && sessions.CountOf("Default") == 2, "both kinds count");
    // A pop-up, and a tab the person opens in that window, are the session's.
    host.PopUp("T1", "pop", "https://popup.example/");
    CheckHas(InPlace(host, sessions, "tab.list", Json::MakeObject()).data(), "\"tab\":\"t2\"", "a pop-up is a tab of the session");
    Check(sessions.Find(place, "default")->Active()->number == 1, "and not the active one");
    CheckEq(InPlace(host, sessions, "tab.close", Object({{"tab", "t2"}})).code(), "", "which it may close");
    // `close` ends all of it, and gives the name back.
    host.PopUp("T1", "pop2", "https://popup.example/");
    const Paged closed = InPlace(host, sessions, "close", Json::MakeObject());
    CheckHas(closed.data(), "\"closed\":true,\"tabsClosed\":2", "close takes every tab, asked to or not");
    Check(closed.result.ended.size() == 1 && sessions.IsolatedPlaces().empty(), "and the place is let go of");
    host.CloseWindow("T1");
    InPlace(host, sessions, "open", here, "default", 1000, &place);
    CheckEq(place, "Default", "the name is free for a session in the Profile");
    InPlace(host, sessions, "close", Json::MakeObject());
    InPlace(host, sessions, "open", flag, "default", 1000, &place);
    CheckEq(place, "Default/isolated-2", "and a place is never used twice");
  }
  // However it ends but by `close`, its script does not go on in the person's Profile without knowing.
  for (const char* way : {"window", "tab", "idle", "stop all", "stop", "end"}) {
    FakeContexts host;
    PageSessions sessions;
    std::string place;
    InPlace(host, sessions, "open", flag, "default", 1000, &place);
    int64_t now = 2000;
    const std::string_view how = way;
    if (how == "window") host.CloseWindow("T1");
    if (how == "tab") CheckEq(InPlace(host, sessions, "tab.close", Json::MakeObject()).code(), "", "the last tab closes");
    if (how == "idle") now = 1000 + kSessionIdleMs;
    if (how == "stop all") sessions.EndAll();
    if (how == "stop") CheckEq(sessions.Release("T1/new-1", LetGo::kTakenBack).substr(0, 8), "session:", "its last tab taken back ends it");
    if (how == "end") sessions.End(place, "default");
    for (const char* verb : {"open", "snapshot", "click", "eval", "tab.list", "tab.new", "screenshot"}) {
      Json args = Json::MakeObject();
      if (std::string_view(verb) == "open") args = here;
      if (std::string_view(verb) == "click") args.Set("selector", "p");
      if (std::string_view(verb) == "eval") args = script;
      CheckEq(InPlace(host, sessions, verb, args, "default", now).code(), "tab_gone", std::string(verb) + " after it ended by " + way);
    }
    Check(sessions.size() == 0 && sessions.IsolatedPlaces().empty(), std::string("nothing of it is left: ") + way);
    std::string next;
    CheckEq(InPlace(host, sessions, "open", flag, "default", now, &next).code(), "", "--isolated starts another");
    CheckEq(next, "Default/isolated-2", "in a new place");
    CheckEq(InPlace(host, sessions, "eval", script, "default", now).code(), "", "where eval runs");
    InPlace(host, sessions, "close", Json::MakeObject(), "default", now);
  }
  {
    FakeContexts host;
    PageSessions sessions;
    InPlace(host, sessions, "open", flag);
    host.CloseWindow("T1");
    CheckEq(InPlace(host, sessions, "snapshot", Json::MakeObject()).code(), "tab_gone", "gone");
    CheckHas(InPlace(host, sessions, "close", Json::MakeObject()).data(), "\"closed\":false", "close after it ended");
    std::string place;
    CheckEq(InPlace(host, sessions, "open", here, "default", 1000, &place).code(), "", "frees the name");
    CheckEq(place, "Default", "for the Profile");
  }
  {  // Whose name it is, for the log's line of a call that was refused before its place was looked for.
    FakeContexts host;
    PageSessions sessions;
    InPlace(host, sessions, "open", here, "mine");
    Check(!sessions.IsThrowaway("Default", "default"), "no session yet");
    InPlace(host, sessions, "open", flag);
    Check(sessions.IsThrowaway("Default", "default") && sessions.IsThrowaway("", "default"), "one that goes on, also when the call's Profile is not known");
    Check(!sessions.IsThrowaway("Default", "mine") && !sessions.IsThrowaway("", "mine"), "not one in the Profile");
    Check(!sessions.IsThrowaway("Profile 1", "default"), "nor the same name in another Profile");
    host.CloseWindow("T1");
    CheckEq(InPlace(host, sessions, "snapshot", Json::MakeObject()).code(), "tab_gone", "it ends");
    Check(sessions.IsThrowaway("Default", "default") && sessions.IsThrowaway("", "default") && !sessions.IsThrowaway("Profile 1", "default"), "one that ended");
    InPlace(host, sessions, "close", Json::MakeObject());
    Check(!sessions.IsThrowaway("Default", "default") && !sessions.IsThrowaway("", "default"), "until close");
  }
  {  // Two calls that both wait to start one: the second finds the first's.
    FakeContexts host;
    PageSessions sessions;
    Request request = ListOf("open", flag);
    const std::string one = ChoosePlace(request, "Default", sessions).dir;
    CheckEq(ChoosePlace(request, "Default", sessions).dir, one, "asked twice before anything started, the same place");
    InPlace(host, sessions, "open", flag);
    CheckEq(ChoosePlace(request, "Default", sessions).dir, one, "and it is that session's");
    request.session = "two";
    CheckEq(ChoosePlace(request, "Default", sessions).dir, "Default/isolated-2", "another name has another");
    Check(!sessions.Start("Default/isolated-1", "two", "k", 0) && !sessions.Start("Default/isolated-9", "two", "k", 0), "no session starts in a place that is taken, or was not given");
    CheckEq(ChoosePlace(request, "", sessions).error->code, "no_window", "no Profile, no context");
  }
  {  // Four sessions of a Profile, of either kind.
    FakeContexts host;
    PageSessions sessions;
    for (const char* name : {"a", "b"}) CheckEq(InPlace(host, sessions, "open", flag, name).code(), "", "a throwaway one");
    for (const char* name : {"c", "d"}) CheckEq(InPlace(host, sessions, "open", here, name).code(), "", "one in the Profile");
    CheckEq(InPlace(host, sessions, "open", flag, "e").code(), "limit_reached", "no fifth of one kind");
    CheckEq(InPlace(host, sessions, "open", here, "e").code(), "limit_reached", "nor of the other");
    Check(host.windows == 2, "nothing was made for it");
  }
  {  // The log keeps no address of it.
    LogContext context;
    context.throwaway = true;
    context.page_address = "https://secret-site.example/a";
    context.profile = "Default";
    Request request = ListOf("open", Object({{"url", "https://other-secret.example/"}, {"isolated", true}}));
    const std::string line = LogLine(context, request);
    Check(!Has(line, "secret") && Has(line, "\"site\":\"\"") && Has(line, "\"throwaway\":true"), "no address, and which kind it was: " + line);
    const std::string later = LogLine(context, ListOf("open", Object({{"url", "https://other-secret.example/"}})));
    Check(!Has(later, "secret") && Has(later, "\"site\":\"\""), "nor of a later call, which says --isolated no more: " + later);
    context.throwaway = false;
    Check(!Has(LogLine(context, request), "throwaway"), "said of nothing else");
    // One that was refused, by whatever: it is no throwaway session's, and has a page of the Profile's before it.
    context.verdict = "refused";
    for (const char* code : {"bad_args", "no_window", "tab_gone", "limit_reached", "not_allowed"}) {
      context.code = code;
      for (const char* verb : {"open", "tab.new"}) {
        request.verb = verb;
        const std::string refused = LogLine(context, request);
        Check(!Has(refused, "secret") && Has(refused, "\"site\":\"\""), "no address of one that was refused: " + refused);
      }
    }
    request.args = Object({{"url", "https://other-secret.example/"}, {"isolated", 1}});
    Check(!Has(LogLine(context, request), "secret"), "nor when the flag itself was wrong");
    request.args = Object({{"url", "https://other-secret.example/"}, {"isolated", false}});
    Check(Has(LogLine(context, request), "\"site\":\"https://other-secret.example\""), "and a call that did not ask for one says its site");
  }
  {  // Its windows are no private window of the person's, and no target of anything else.
    WindowFacts window;
    window.profile_dir = "Default/isolated-1";
    window.normal = true;
    window.private_or_guest = true;
    window.throwaway = true;
    window.id = "9";
    const std::vector<WindowFacts> windows = {window};
    Check(!PrivateWindowOpen(windows), "it does not stand in the way of handing a tab over");
    CheckEq(FrontProfile(windows), "", "it makes no Profile the active one");
    CheckEq(ChooseWindow(std::string("9"), false, "Default", windows).error->code, "private_window", "no command runs in it");
    Check(!ChoosePromptWindow("", "Default", windows) && !ChoosePromptWindow("9", "Default", windows), "nothing is asked in it");
    WindowFacts person = window;
    person.throwaway = false;
    Check(PrivateWindowOpen(std::vector<WindowFacts>{window, person}), "a private window of the person's still counts beside it");
  }
}

void LoadEnds() {
  g_section = "load ends";
  using O = NavigationOutcome;
  const auto is = [](std::optional<O> got, O want) { return got && *got == want; };
  const auto committed = [](LoadWatch& watch) {
    watch.Expect(2, true);
    watch.Finished(2, true, false, false, true);
  };
  // A click while the page asked for still loads: the next page decides nothing, whether it loads or not.
  for (const bool ok : {true, false}) {
    LoadWatch watch;
    committed(watch);
    Check(!watch.Started(3, true, false) && is(watch.Finished(3, ok, false, false, true), O::kStillLoading) && !watch.Shows(),
          "another page took its place before it loaded: the call ends with the one asked for, not loaded");
  }
  {
    // A step in history that is given up without committing may be one the browser starts again: the call is not about what follows, and says no more than a
    // frame's step does. It is never an error.
    LoadWatch watch;
    watch.ExpectHistory();
    Check(!watch.Expect(7, false), "the step begins");
    Check(!watch.Finished(7, false, false, true, false) && !watch.Shows(), "it is given up: nothing is said of it, and not of a page");
    Check(!watch.Finished(8, true, true, false, false), "a step in the same document that follows ends nothing");
    Check(is(watch.Finished(9, true, false, false, true), O::kStillLoading) && !watch.Shows(), "the document that takes its place ends the call, not loaded");
  }
  {
    LoadWatch watch;
    watch.ExpectHistory();
    watch.Expect(7, false);
    watch.Finished(7, false, false, true, false);
    Check(is(watch.Stopped(), O::kStillLoading), "or the tab stops loading: not loaded either");
  }
  {
    // The same given up before it was followed.
    LoadWatch watch;
    watch.ExpectHistory();
    watch.Finished(7, false, false, true, false);
    Check(!watch.Expect(7, false) && !watch.Shows(), "ended before the call knew its id: the same");
    Check(is(watch.Stopped(), O::kStillLoading), "and the call ends not loaded");
  }
  {
    // A page's own step that fails for a network reason is still a failure, and a step that commits in the same document is still loaded.
    LoadWatch failed;
    failed.ExpectHistory();
    failed.Expect(7, false);
    Check(is(failed.Finished(7, false, false, false, false), O::kFailed), "a page the network refused, committed as an error page: failed");
    LoadWatch same;
    same.ExpectHistory();
    same.Expect(7, false);
    Check(is(same.Finished(7, true, true, false, false), O::kLoaded) && same.Shows(), "a step in the same document that commits: loaded");
    // What the browser counts as given up: a step in history that did not commit, whatever the network said of it (net::OK too), never one that committed.
    Check(failed.GivenUp(false, false) && failed.GivenUp(false, true) && !failed.GivenUp(true, false) && !failed.GivenUp(true, true),
          "a step in history that did not commit is given up, whatever its error");
    const LoadWatch plain;
    Check(!plain.GivenUp(false, false) && plain.GivenUp(false, true) && !plain.GivenUp(true, false), "another kind is given up only when it was aborted");
    // A step that is not in history is replaced as it was.
    LoadWatch other;
    other.Expect(7, false);
    Check(is(other.Finished(7, false, false, true, false), O::kReplaced), "another kind of navigation given up is replaced, as before");
  }
  {
    // A step in a frame's history has no navigation of the tab's to follow: the document it was asked in is the one it is about.
    LoadWatch watch;
    watch.ExpectFrame();
    Check(!watch.Shows(), "what the tab shows is not told of");
    Check(!watch.Finished(5, true, true, false, false), "a change within that document ends nothing");
    Check(is(watch.Finished(6, true, false, false, true), O::kStillLoading) && !watch.Shows(), "another document taking its place ends the call, not loaded");
  }
  {
    // Whether the frame moved, failed or was given up, the tab stopping says nothing of it.
    LoadWatch watch;
    watch.ExpectFrame();
    Check(!watch.DocumentLoaded(), "the document's own load is not the step's");
    Check(is(watch.Stopped(), O::kStillLoading) && !watch.Shows(), "the step ends, not loaded, and of no page");
  }
  {
    // A load the browser gave no id for is not ended by its own page arriving.
    LoadWatch watch;
    watch.Expect(0, true);
    Check(!watch.Finished(6, true, false, false, true), "its page arrives");
    Check(is(watch.Stopped(), O::kLoaded), "and loads");
  }
  {
    LoadWatch watch;
    committed(watch);
    watch.Started(3, true, false);
    Check(!watch.Finished(3, false, false, true, false) && watch.Shows() && is(watch.Stopped(), O::kLoaded), "one given up leaves the page that was there");
  }
  {
    // A step within the document, then its load event, with another navigation still on its way.
    LoadWatch watch;
    Check(!watch.DocumentLoaded(), "the document before ours is not ours");
    committed(watch);
    Check(!watch.Finished(3, true, true, false, false), "a step within the page is not its load");
    watch.Started(4, true, false);
    Check(is(watch.DocumentLoaded(), O::kLoaded), "its load event is");
  }
  {
    LoadWatch watch;
    committed(watch);
    Check(!watch.AsksFirst(), "a later reload that asks is not this call's");
  }
  {
    LoadWatch watch;
    watch.Expect(2, true);
    Check(!watch.Finished(3, true, false, false, true) && !watch.Shows(), "a document that commits before ours is there ends nothing");
  }
  {
    // What may be told of the tab: nothing until the page asked for is there.
    LoadWatch watch;
    watch.Expect(2, false);
    Check(!watch.Shows(), "the tab still shows the page it is leaving");
    watch.Started(2, false, false);
    Check(!watch.Shows(), "also while the new one is on its way, however long that takes");
    watch.Finished(2, true, false, false, true);
    Check(watch.Shows(), "once it is there, it is what the tab shows");
    LoadWatch at_once;
    at_once.Expect(2, true);
    at_once.Finished(2, true, true, false, false);
    Check(at_once.Shows(), "a step within the page is there at once");
    LoadWatch failed;
    failed.Expect(2, true);
    failed.Finished(2, false, false, false, true);
    Check(!failed.Shows(), "an error page is not the page asked for");
    LoadWatch frame;
    frame.Expect(0, false);
    Check(frame.Shows(), "a step in a frame's history leaves the page asked about");
    LoadWatch made;
    made.Loaded();
    Check(made.Shows(), "a new tab that had loaded already shows its page");
  }
  {
    LoadWatch watch;
    watch.Expect(2, true);
    watch.Started(3, true, false);
    Check(!watch.Finished(3, false, false, false, false), "one begun before ours committed is not part of it");
  }
  {
    LoadWatch watch;
    watch.ExpectReload();
    Check(is(watch.AsksFirst(), O::kAsked), "a form that would be sent again ends the wait");
    LoadWatch stayed;
    stayed.ExpectReload();
    Check(is(stayed.Stayed(), O::kReplaced), "as does staying on a page that asks");
    LoadWatch started;
    started.Expect(2, true);
    Check(!started.Stayed(), "which is nothing to a load that has started");
  }
  Reply opened;
  opened.id = "1";
  opened.ok = true;
  opened.data = Object({{"tab", "t1"}});
  ActionLog log;
  CheckHas(FinishNavigation(opened, {O::kAsked, ""}, PageReads(), &log).error.message, "form", "what that says");
  CheckEq(FinishNavigation(opened, {O::kReleased, ""}, PageReads(), &log).error.code, "tab_gone", "the session let the tab go");
}

}  // namespace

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
  SessionFolders();
  StaleFiles();
  ScriptLog();
  RecentLog();
  RunsOfAScript();
  StarterInTheLog();
  SystemItem();
  GrantsFiles();
  PromptWindows();
  PrivateReads();
  PageRuleTables();
  SessionState();
  OpenedPages();
  SessionGrants();
  PageVerbs();
  ReadVerbs();
  RefsAreOwned();
  LiveTabs();
  AskedTargets();
  LoadWatching();
  SessionUse();
  HeldWordsInActions();
  AskedSites();
  ClosingTabs();
  DraggedTabs();
  LoadEnds();
  Throwaways();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
