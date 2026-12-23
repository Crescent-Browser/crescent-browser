// Copyright 2026 Crescent Authors. MIT License.
// The commands that talk about the running browser: `status`, `instances`, `commands run`, the lists (`tabs list`, `spaces list`, `pins list`, `folders list`),
// `log` and the actions (`tabs open`, `close`, `archive`, `mute` and `move`, `spaces new` and `switch`, `pins add` and `move`, `pin`, `folders new` and
// `move`), and the page session verbs in agent-browser's words (`open`, `back`, `forward`, `reload`, `close` and `tab …`). With --json each prints one line in agent-browser's shape,
// {"success":true,"data":…} or {"success":false,"error":"…","code":"…"}; the commands of step 1 keep their own shape (cli/README.md).
#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <ostream>
#include <random>
#include <string_view>

#include "native/core/cli/commands.h"
#include "native/core/cli/control_client.h"
#include "native/core/control/actions.h"
#include "native/core/control/listing.h"
#include "native/core/control/page_act.h"
#include "native/core/control/page_read.h"
#include "native/core/control/page_verbs.h"
#include "native/core/control/script_log.h"
#include "native/core/fs/fs.h"
#include "native/core/fs/publish.h"

#include <cerrno>
#include <cstdlib>

#include <unistd.h>

namespace crescent::cli {

namespace {

namespace fs = crescent::fs;
using control::ErrorCode;
using control::Json;

// Where the secret of a page session is kept between runs: never an argument, which other programs can read.
constexpr const char* kSessionKeyVariable = "CRESCENT_SESSION_KEY";
// Longer than any key the browser makes: anything else in the variable is not one.
constexpr size_t kMaxSessionKey = 128;

// The line a shell takes to keep the key, when it is of the form the browser makes (so that nothing else gets into a line that may be run).
std::string ExportLine(const std::string& key) {
  const bool plain = !key.empty() && key.size() <= kMaxSessionKey && std::ranges::all_of(key, [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
  });
  return plain ? "export " + std::string(kSessionKeyVariable) + "=" + key : std::string();
}

void PrintLine(const Json& value, Context& context) {
  std::string out;
  if (!control::WriteJson(value, &out)) out = "{\"success\":false,\"error\":\"The result holds text that is not UTF-8.\",\"code\":\"internal\"}";
  context.out << fs::EscapeJsonFormatChars(out) << "\n";
}

int Succeed(Json data, Context& context) {
  Json envelope = Json::MakeObject();
  envelope.Set("success", true);
  envelope.Set("data", std::move(data));
  PrintLine(envelope, context);
  return kExitOk;
}

Json InstancesJson(const std::vector<control::Instance>& instances) {
  Json list = Json::MakeArray();
  for (const control::Instance& instance : instances) {
    Json item = Json::MakeObject();
    item.Set("pid", static_cast<int64_t>(instance.pid));
    item.Set("userDataDir", instance.user_data_dir);
    item.Set("bundleId", instance.bundle_id);
    item.Set("channel", instance.channel);
    list.Push(std::move(item));
  }
  return list;
}

std::string InstanceLine(const control::Instance& instance) {
  return "  " + std::to_string(instance.pid) + "  " + (instance.channel.empty() ? std::string("-") : fs::ShownName(instance.channel)) + "  " +
         fs::ShownName(instance.user_data_dir) + "\n";
}

// The refusal of a command: the envelope with --json, else a sentence on the error output. `running`, when given, is what `instances` finds.
int Fail(const std::string& route, const control::Error& error, const control::Instances* running, const Invocation& invocation, Context& context) {
  if (invocation.Flag("json")) {
    Json envelope = Json::MakeObject();
    envelope.Set("success", false);
    envelope.Set("error", error.message);
    envelope.Set("code", error.code);
    const Json fields = control::ErrorJson(error);
    for (const char* key : {"grant", "prompt", "site", "candidates", "sessionKey"}) {
      if (const Json* value = fields.Get(key)) envelope.Set(key, *value);
    }
    if (running) envelope.Set("instances", InstancesJson(running->alive));
    PrintLine(envelope, context);
  } else {
    context.err << "crescent " << route << ": " << fs::ShownName(error.message) << " (" << fs::ShownName(error.code) << ")\n";
    // Which ones a name matched, so that one can be named by its id.
    for (const Json& candidate : error.candidates.items()) {
      const auto member = [&candidate](const char* key) {
        const Json* value = candidate.is_object() ? candidate.Get(key) : nullptr;
        return value && value->is_string() ? fs::ShownName(value->as_string()) : std::string();
      };
      const std::string space = member("space");
      context.err << "  " << member("id") << "  " << member("name") << (space.empty() ? "" : "  (Space " + space + ")") << "\n";
    }
    if (const std::string line = ExportLine(error.session_key); !line.empty()) context.err << "The session was started all the same:\n" << line << "\n";
    if (running) {
      if (!running->error.empty()) context.err << fs::ShownName(running->error) << "\n";
      context.err << (running->alive.empty() ? "No running Crescent was found.\n" : "Running:\n");
      for (const control::Instance& instance : running->alive) context.err << InstanceLine(instance);
    }
  }
  return control::ExitCodeForName(error.code);
}

control::Instances FindInstances(const Context& context) {
  return control::ListInstances(RunDirFor(context.env), static_cast<unsigned long>(geteuid()));
}

// One id for this run of the tool, or the one a wrapper gives to group several runs.
std::optional<std::string> Cause(const Environment& env) {
  const std::string given = env.Var("CRESCENT_CAUSE").value_or(std::string());
  if (!given.empty()) {
    if (given.size() > 64) return std::nullopt;
    for (const char c : given) {
      const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == ':' || c == '-' || c == '_';
      if (!plain) return std::nullopt;
    }
    return given;
  }
  std::random_device random;
  std::array<char, 16> text{};
  std::snprintf(text.data(), text.size(), "r-%08x", static_cast<unsigned>(random()));
  return std::string(text.data());
}

}  // namespace

namespace {

// What every verb's command shares: the cause and --profile are checked, the browser is found and asked, and a refusal is said. Fills `browser` and `call`;
// returns the exit code when there is no answer to print.
std::optional<int> Ask(const std::string& route, control::Request& request, const Invocation& invocation, Context& context, Browser& browser, CallResult& call) {
  const std::optional<std::string> cause = Cause(context.env);
  if (!cause) {
    return Fail(route, control::MakeError(ErrorCode::kBadArgs, "CRESCENT_CAUSE must be at most 64 letters, digits, dots, colons, hyphens or underscores."), nullptr,
                invocation, context);
  }
  const std::optional<std::string> profile = invocation.Option("profile");
  if (profile && profile->empty()) {
    return Fail(route, control::MakeError(ErrorCode::kBadArgs, "--profile needs a Profile's name or directory."), nullptr, invocation, context);
  }
  browser = FindBrowser(invocation.Option("user-data-dir"), context.env);

  request.id = "1";
  request.profile = profile;
  request.cause = *cause;
  request.session = invocation.Option("session").value_or("default");
  if (const std::optional<std::string> key = context.env.Var(kSessionKeyVariable); key && key->size() <= kMaxSessionKey) request.session_key = *key;

  call.error = browser.error;
  if (browser.endpoint) {
    bool said = false;
    call = CallBrowser(*browser.endpoint, request, context.control_timeouts, [&context, &said](const control::Event& event) {
      if (event.event != "prompt_shown" || said) return;
      said = true;
      context.err << "Waiting for you to allow this in Crescent…\n";
    }, context.control_peer);
  }
  if (!call.error) return std::nullopt;
  if (call.error->code != control::ErrorCodeName(ErrorCode::kNotRunning)) return Fail(route, *call.error, nullptr, invocation, context);
  const control::Instances running = FindInstances(context);
  return Fail(route, *call.error, &running, invocation, context);
}

// ---- Tables ----

// The longest a title or an address is in a table; --json has the whole of it.
constexpr size_t kCell = 60;

// The characters of a cell: its bytes that do not continue another's.
size_t Width(const std::string& text) {
  return static_cast<size_t>(std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

// A cell: what the browser sent, safe for a terminal and no longer than `limit` characters.
std::string Cell(const std::string& text, size_t limit = kCell) {
  const std::string shown = fs::ShownName(text);
  if (Width(shown) <= limit) return shown;
  size_t end = 0;
  for (size_t characters = 0; end < shown.size(); ++end) {
    if ((static_cast<unsigned char>(shown[end]) & 0xC0) != 0x80 && ++characters == limit) break;
  }
  return shown.substr(0, end) + "…";
}

std::string Member(const Json& item, const char* key) {
  const Json* value = item.is_object() ? item.Get(key) : nullptr;
  if (value && value->is_string()) return value->as_string();
  return value && value->is_int() ? std::to_string(value->as_int()) : std::string();
}

bool Set(const Json& item, const char* key) {
  const Json* value = item.is_object() ? item.Get(key) : nullptr;
  return value && value->is_bool() && value->as_bool();
}

// The flags of a tab or a pin, in words.
std::string Flags(const Json& item) {
  std::string out;
  const auto add = [&out](const char* word) { out += (out.empty() ? "" : ",") + std::string(word); };
  if (Set(item, "favorite")) {
    add("favorite");
  } else if (Set(item, "pinned")) {
    add("pinned");
  }
  if (Set(item, "loaded")) add("loaded");
  if (Set(item, "muted")) add("muted");
  if (!Member(item, "split").empty()) add("split");
  return out;
}

// "2026-12-13T09:20:14.118Z" as "2026-12-13 09:20".
std::string Minute(const std::string& time) {
  if (time.size() < 16) return time;
  std::string out = time.substr(0, 16);
  out[10] = ' ';
  return out;
}

// Rows under their headings, each column as wide as its widest cell. A column empty in every row is left out.
void PrintTable(const std::vector<std::vector<std::string>>& rows, Context& context) {
  std::vector<size_t> widths(rows.front().size(), 0);
  std::vector<bool> used(rows.front().size(), false);
  for (size_t row = 0; row < rows.size(); ++row) {
    for (size_t column = 0; column < rows[row].size(); ++column) {
      widths[column] = std::max(widths[column], Width(rows[row][column]));
      used[column] = used[column] || (row > 0 && !rows[row][column].empty());
    }
  }
  for (const std::vector<std::string>& row : rows) {
    std::string line;
    size_t gap = 0;
    for (size_t column = 0; column < row.size(); ++column) {
      if (!used[column]) continue;
      line += std::string(gap, ' ') + row[column];
      gap = widths[column] - Width(row[column]) + 2;
    }
    context.out << line << "\n";
  }
}

// What a table says under itself, on the error output so that the table can be piped.
void PrintNotes(const Json& data, Context& context) {
  if (const Json* redacted = data.Get("redacted"); redacted && redacted->is_array()) {
    const auto left_out = [redacted](std::string_view field) {
      return std::ranges::any_of(redacted->items(), [field](const Json& one) { return one.is_string() && one.as_string() == field; });
    };
    if (left_out("site")) context.err << "Sites are left out: showing them needs the grant to read addresses (crescent tabs list --urls asks for it).\n";
    if (left_out("url")) context.err << "Addresses and titles are left out. Add --urls to ask Crescent for them.\n";
    if (left_out("folderName")) {
      context.err << "A Live Folder named by its feed is shown as \"Live Folder\": its name needs the grant to read addresses (crescent pins list --urls asks for it).\n";
    }
  }
  if (const Json* omitted = data.Get("omitted"); omitted && omitted->is_int()) {
    context.err << omitted->as_int() << " more not shown: the reply was cut at its size limit.\n";
  }
}

// ---- The lists ----

std::vector<std::string> TabRow(const Json& item) {
  return {Cell(Member(item, "window")),
          Cell(Member(item, "id")),
          Cell(Member(item, "spaceName")),
          Cell(Member(item, "folderPath")),
          Flags(item),
          Cell(Minute(Member(item, "lastViewed"))),
          Cell(Member(item, "title")),
          Cell(Member(item, "url"))};
}
std::vector<std::string> SpaceRow(const Json& item) {
  std::string windows;
  if (const Json* active = item.Get("activeIn"); active && active->is_array()) {
    for (const Json& window : active->items()) {
      if (window.is_string()) windows += (windows.empty() ? "" : ",") + window.as_string();
    }
  }
  std::string colour = Member(item, "color");
  if (const std::string second = Member(item, "color2"); !second.empty()) colour += (colour.empty() ? "" : "/") + second;
  return {Cell(Member(item, "id")), Cell(Member(item, "name")), Cell(Member(item, "icon")), Cell(colour), Cell(windows)};
}
std::vector<std::string> PinRow(const Json& item) {
  const std::string name = Member(item, "name");
  return {Cell(Member(item, "id")),
          Cell(Member(item, "spaceName")),
          Cell(Member(item, "folderPath")),
          Flags(item),
          Cell(name.empty() ? Member(item, "title") : name),
          Cell(Member(item, "url"))};
}
std::vector<std::string> FolderRow(const Json& item) {
  // The tree, by indentation: the folders come each before what it holds.
  const Json* depth = item.Get("depth");
  const int64_t levels = depth && depth->is_int() ? std::clamp<int64_t>(depth->as_int(), 0, 32) : 0;
  return {Cell(Member(item, "spaceName")), std::string(static_cast<size_t>(levels) * 2, ' ') + Cell(Member(item, "name")), Cell(Member(item, "id"))};
}
std::vector<std::string> LogLineRow(const Json& item) {
  std::string request = Member(item, "verb");
  for (const char* key : {"command", "site"}) {
    if (const std::string more = Member(item, key); !more.empty()) request += " " + more;
  }
  control::LogRow row;
  row.verdict = Member(item, "verdict");
  row.code = Member(item, "code");
  std::string caller = Member(item, "client");
  if (const std::string pid = Member(item, "pid"); !pid.empty()) caller += (caller.empty() ? "" : " ") + std::string("(") + pid + ")";
  return {Cell(Minute(Member(item, "at"))), Cell(request), Cell(control::LogRowOutcome(row)), Cell(Member(item, "profile")), Cell(caller)};
}

// One of the read verbs: what the person typed becomes the request's arguments, and the reply a table.
struct List {
  const char* route;
  const char* verb;
  const char* member;  // of the reply's data
  const char* none;    // said when the list is empty
  std::vector<std::string> headings;
  std::vector<std::string> (*row)(const Json& item);
};

int RunList(const List& list, const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = list.verb;
  request.args = Json::MakeObject();
  for (const char* key : {"space", "folder", "older-than"}) {
    if (const std::optional<std::string> value = invocation.Option(key)) request.args.Set(key, *value);
  }
  for (const char* key : {"today", "pinned", "urls"}) {
    if (invocation.Flag(key)) request.args.Set(key, true);
  }
  // Said here, before any browser is looked for: the browser would refuse the same.
  if (const std::optional<control::Error> wrong = control::CheckListArgs(request)) return Fail(list.route, *wrong, nullptr, invocation, context);

  Browser browser;
  CallResult call;
  if (const std::optional<int> failed = Ask(list.route, request, invocation, context, browser, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);

  const Json* items = call.data.is_object() ? call.data.Get(list.member) : nullptr;
  if (!items || !items->is_array()) {
    return Fail(list.route, control::MakeError(ErrorCode::kInternal, "The browser's reply holds no list."), nullptr, invocation, context);
  }
  if (items->items().empty()) {
    context.out << list.none << "\n";
  } else {
    std::vector<std::vector<std::string>> rows = {list.headings};
    for (const Json& item : items->items()) rows.push_back(list.row(item));
    PrintTable(rows, context);
  }
  PrintNotes(call.data, context);
  return kExitOk;
}

// ---- The actions ----

// Sends one action. Returns the exit code when there is no answer to print.
std::optional<int> Act(const std::string& route, control::Request& request, const Invocation& invocation, Context& context, CallResult& call) {
  // Said here, before any browser is looked for: the browser would refuse the same.
  if (const std::optional<control::Error> wrong = control::CheckActionArgs(request)) return Fail(route, *wrong, nullptr, invocation, context);
  Browser browser;
  return Ask(route, request, invocation, context, browser, call);
}

// A member of the reply, safe for a terminal; "?" when the browser sent none.
std::string Said(const CallResult& call, const char* key) {
  const std::string value = Member(call.data, key);
  return value.empty() ? std::string("?") : fs::ShownName(value);
}

// A verb that says what became of each tab, under `key`. 1 when any was refused.
int RunPerTab(const char* route, control::Request& request, const char* key, const Invocation& invocation, Context& context) {
  CallResult call;
  if (const std::optional<int> failed = Act(route, request, invocation, context, call)) return *failed;
  const Json* tabs = call.data.is_object() ? call.data.Get(key) : nullptr;
  if (!tabs || !tabs->is_array()) {
    return Fail(route, control::MakeError(ErrorCode::kInternal, "The browser's reply does not say what was done."), nullptr, invocation, context);
  }
  const bool refused = std::ranges::any_of(tabs->items(), [](const Json& tab) { return Member(tab, "result") == "refused"; });
  std::vector<std::vector<std::string>> rows = {{"ID", "RESULT", "WHY"}};
  for (const Json& tab : tabs->items()) rows.push_back({Cell(Member(tab, "id")), Cell(Member(tab, "result")), Cell(Member(tab, "why"), 100)});
  // A tab that was not closed because it is in a split view: a script never closes one. It is no failure.
  const Json* left = call.data.Get("tabsLeft");
  if (left && left->is_array()) {
    for (const Json& tab : left->items()) {
      const std::string reason = Member(tab, "reason");
      if (reason == "split_view") rows.push_back({Cell(Member(tab, "id")), "left_open", "It is in a split view, so it was left open."});
      if (reason == "pinned") rows.push_back({Cell(Member(tab, "id")), "left_open", "It is a pin, so it was left open."});
      if (reason == "would_ask") rows.push_back({Cell(Member(tab, "id")), "left_open", "Its page asks before it is left, so it was left open: close it in Crescent."});
    }
  }
  if (invocation.Flag("json")) {
    Succeed(std::move(call.data), context);
  } else {
    PrintTable(rows, context);
  }
  return refused ? kExitProblem : kExitOk;
}

// The words typed after the options of a request, when they were given.
void TakeOptions(std::initializer_list<const char*> keys, const Invocation& invocation, control::Request& request) {
  for (const char* key : keys) {
    if (const std::optional<std::string> value = invocation.Option(key)) request.args.Set(key, *value);
  }
}

Json TabIds(const Invocation& invocation) {
  Json ids = Json::MakeArray();
  for (const std::string& id : invocation.positionals) ids.Push(id);
  return ids;
}

// `tabs close`, `tabs archive` and `tabs mute`.
int RunOnTabs(const char* route, const char* verb, const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = verb;
  request.args = Json::MakeObject();
  request.args.Set("ids", TabIds(invocation));
  if (invocation.Flag("off")) request.args.Set("off", true);
  return RunPerTab(route, request, "tabs", invocation, context);
}

}  // namespace

int RunTabsOpen(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "tabs.open";
  request.args = Json::MakeObject();
  request.args.Set("url", invocation.positionals.front());
  for (const char* key : {"space", "window"}) {
    if (const std::optional<std::string> value = invocation.Option(key)) request.args.Set(key, *value);
  }
  if (invocation.Flag("background")) request.args.Set("background", true);

  CallResult call;
  if (const std::optional<int> failed = Act("tabs open", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  context.out << "Opened tab " << Said(call, "id") << " in window " << Said(call, "window") << " (Profile " << Said(call, "profile") << ").\n";
  if (const std::string url = Member(call.data, "url"); !url.empty()) {
    context.out << "  " << fs::ShownName(url) << "\n";
  } else {
    context.err << "The address is left out: showing it needs the grant to read addresses (crescent tabs list --urls asks for it).\n";
  }
  return kExitOk;
}

int RunTabsClose(const Invocation& invocation, Context& context) { return RunOnTabs("tabs close", "tabs.close", invocation, context); }
int RunTabsArchive(const Invocation& invocation, Context& context) { return RunOnTabs("tabs archive", "tabs.archive", invocation, context); }
int RunTabsMute(const Invocation& invocation, Context& context) { return RunOnTabs("tabs mute", "tabs.mute", invocation, context); }

int RunSpacesNew(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "spaces.new";
  request.args = Json::MakeObject();
  request.args.Set("name", invocation.positionals.front());
  if (invocation.Flag("switch")) request.args.Set("switch", true);

  CallResult call;
  if (const std::optional<int> failed = Act("spaces new", request, invocation, context, call)) return *failed;
  // Made, but the window that was asked to show it did not.
  const std::string why = Member(call.data, "why");
  if (invocation.Flag("json")) {
    Succeed(std::move(call.data), context);
  } else {
    context.out << "Made the Space " << Said(call, "id") << " (Profile " << Said(call, "profile") << ")";
    if (Set(call.data, "switched")) context.out << ", and window " << Said(call, "window") << " shows it";
    context.out << ".\n";
    if (!why.empty()) context.err << fs::ShownName(why) << "\n";
  }
  return why.empty() ? kExitOk : kExitProblem;
}

int RunSpacesSwitch(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "spaces.switch";
  request.args = Json::MakeObject();
  request.args.Set("space", invocation.positionals.front());
  if (const std::optional<std::string> window = invocation.Option("window")) request.args.Set("window", *window);

  CallResult call;
  if (const std::optional<int> failed = Act("spaces switch", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  context.out << "Window " << Said(call, "window") << " shows the Space " << Said(call, "name") << " (" << Said(call, "id") << ").\n";
  return kExitOk;
}

int RunTabsMove(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "tabs.move";
  request.args = Json::MakeObject();
  request.args.Set("ids", TabIds(invocation));
  TakeOptions({"space", "folder"}, invocation, request);
  if (invocation.Flag("pin")) request.args.Set("pin", true);
  return RunPerTab("tabs move", request, "tabs", invocation, context);
}

int RunPinsMove(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "pins.move";
  request.args = Json::MakeObject();
  request.args.Set("id", invocation.positionals.front());
  TakeOptions({"space", "folder"}, invocation, request);
  return RunPerTab("pins move", request, "pins", invocation, context);
}

int RunPin(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "pin";
  request.args = Json::MakeObject();
  if (!invocation.positionals.empty()) request.args.Set("tab", invocation.positionals.front());
  TakeOptions({"folder"}, invocation, request);
  return RunPerTab("pin", request, "tabs", invocation, context);
}

int RunPinsAdd(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "pins.add";
  request.args = Json::MakeObject();
  request.args.Set("url", invocation.positionals.front());
  TakeOptions({"space", "folder", "name"}, invocation, request);
  if (invocation.Flag("favorite")) request.args.Set("favorite", true);

  CallResult call;
  if (const std::optional<int> failed = Act("pins add", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  context.out << "Added the " << (Set(call.data, "favorite") ? "Favorite " : "pin ") << Said(call, "id") << " (Profile " << Said(call, "profile") << ").\n";
  if (const std::string url = Member(call.data, "url"); !url.empty()) {
    context.out << "  " << fs::ShownName(url) << "\n";
  } else {
    context.err << "The address is left out: showing it needs the grant to read addresses (crescent pins list --urls asks for it).\n";
  }
  return kExitOk;
}

int RunFoldersNew(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "folders.new";
  request.args = Json::MakeObject();
  request.args.Set("name", invocation.positionals.front());
  TakeOptions({"space", "parent"}, invocation, request);

  CallResult call;
  if (const std::optional<int> failed = Act("folders new", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  context.out << "Made the folder " << Said(call, "id") << " (Profile " << Said(call, "profile") << ").\n";
  return kExitOk;
}

int RunFoldersMove(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "folders.move";
  request.args = Json::MakeObject();
  request.args.Set("folder", invocation.positionals.front());
  TakeOptions({"parent"}, invocation, request);

  CallResult call;
  if (const std::optional<int> failed = Act("folders move", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  const bool unchanged = Member(call.data, "result") == "unchanged";
  context.out << (unchanged ? "The folder " : "Moved the folder ") << Said(call, "id") << (unchanged ? " is there already" : "") << " (Profile "
              << Said(call, "profile") << ").\n";
  return kExitOk;
}

// ---- Page sessions ----

namespace {

// An address as agent-browser takes it: "example.com" and "localhost:3000" are https. A word with a scheme of its own is left as written, for the browser to
// refuse when it is not one a script may open.
std::string WholeAddress(const std::string& typed) {
  if (typed.find("://") != std::string::npos || typed.starts_with("about:")) return typed;
  const size_t colon = typed.find(':');
  const bool port = colon != std::string::npos && colon + 1 < typed.size() && typed[colon + 1] >= '0' && typed[colon + 1] <= '9';
  if (colon != std::string::npos && colon < typed.find_first_of("/?#") && !port) return typed;
  return "https://" + typed;
}

// Sends one page verb. Returns the exit code when there is no answer to print.
std::optional<int> Page(const std::string& route, control::Request& request, const Invocation& invocation, Context& context, CallResult& call) {
  if (request.args.is_null()) request.args = Json::MakeObject();
  request.session = invocation.Option("session").value_or("default");
  // Said here, before any browser is looked for: the browser would refuse the same.
  if (const std::optional<control::Error> wrong = control::CheckPageArgs(request)) return Fail(route, *wrong, nullptr, invocation, context);
  Browser browser;
  return Ask(route, request, invocation, context, browser, call);
}

// The address and title, when the reply holds them: it does for a caller who may read them.
void PrintPage(const CallResult& call, Context& context) {
  if (const std::string title = Member(call.data, "title"); !title.empty()) context.out << "  " << fs::ShownName(title) << "\n";
  if (const std::string url = Member(call.data, "url"); !url.empty()) context.out << "  " << fs::ShownName(url) << "\n";
}

// The secret of a session this call started, as a line the caller's shell can run.
void PrintKey(const CallResult& call, Context& context) {
  const std::string line = ExportLine(Member(call.data, "sessionKey"));
  if (line.empty()) return;
  if (Set(call.data, "isolated")) {
    context.err << "A throwaway session was started, in a window of its own. Nothing of it is kept, and `crescent close` ends it.\n";
    context.out << line << "\n";
    return;
  }
  context.err << "A session was started. Run this line, so that a site you allow for the session stays allowed for your next commands:\n";
  context.out << line << "\n";
}

// `open`, `back`, `forward` and `reload`: a tab that loaded.
int RunLoad(const char* route, control::Request& request, const Invocation& invocation, Context& context) {
  CallResult call;
  if (const std::optional<int> failed = Page(route, request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  const Json* loaded = call.data.is_object() ? call.data.Get("loaded") : nullptr;
  const bool still = loaded && loaded->is_bool() && !loaded->as_bool();
  context.out << "Tab " << Said(call, "tab") << (still ? " is still loading." : " loaded.") << "\n";
  PrintPage(call, context);
  PrintKey(call, context);
  return kExitOk;
}

int RunMove(const char* route, const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = route;
  request.args = Json::MakeObject();
  return RunLoad(route, request, invocation, context);
}

}  // namespace

int RunOpen(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "open";
  request.args = Json::MakeObject();
  request.args.Set("url", WholeAddress(invocation.positionals.front()));
  if (invocation.Flag("focus")) request.args.Set("focus", true);
  if (invocation.Flag("isolated")) request.args.Set("isolated", true);
  return RunLoad("open", request, invocation, context);
}
int RunBack(const Invocation& invocation, Context& context) { return RunMove("back", invocation, context); }
int RunForward(const Invocation& invocation, Context& context) { return RunMove("forward", invocation, context); }
int RunReload(const Invocation& invocation, Context& context) { return RunMove("reload", invocation, context); }

// The tabs `close --tabs` left open for one reason ("split_view", "pinned" or "would_ask"), as "t2, t3"; empty when none.
std::string LeftFor(const Json& data, std::string_view reason) {
  const Json* tabs = data.is_object() ? data.Get("tabsLeft") : nullptr;
  std::string names;
  if (!tabs || !tabs->is_array()) return names;
  for (const Json& tab : tabs->items()) {
    const std::string name = Member(tab, "tab");
    if (!name.empty() && Member(tab, "reason") == reason) names += (names.empty() ? "" : ", ") + fs::ShownName(name);
  }
  return names;
}

int RunClose(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "close";
  request.args = Json::MakeObject();
  if (invocation.Flag("tabs")) request.args.Set("tabs", true);
  CallResult call;
  if (const std::optional<int> failed = Page("close", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  if (!Set(call.data, "closed")) {
    context.out << "There was no session.\n";
    return kExitOk;
  }
  context.out << "Closed the session. Tabs closed: " << Said(call, "tabsClosed") << ".";
  if (const std::string left = LeftFor(call.data, "split_view"); !left.empty()) context.out << " Left open, in a split view: " << left << ".";
  if (const std::string left = LeftFor(call.data, "pinned"); !left.empty()) context.out << " Left open, pinned: " << left << ".";
  if (const std::string left = LeftFor(call.data, "would_ask"); !left.empty()) context.out << " Left open, the page asks before it is left: " << left << ".";
  context.out << "\n";
  return kExitOk;
}

// `crescent tab`: the list, or with a word the tab to make active.
int RunTab(const Invocation& invocation, Context& context) {
  control::Request request;
  request.args = Json::MakeObject();
  CallResult call;
  if (!invocation.positionals.empty()) {
    request.verb = "tab.select";
    request.args.Set("tab", invocation.positionals.front());
    if (const std::optional<int> failed = Page("tab", request, invocation, context, call)) return *failed;
    if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
    context.out << "Tab " << Said(call, "tab") << " is active.\n";
    PrintPage(call, context);
    return kExitOk;
  }
  request.verb = "tab.list";
  if (const std::optional<int> failed = Page("tab", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  const Json* tabs = call.data.is_object() ? call.data.Get("tabs") : nullptr;
  if (!tabs || !tabs->is_array()) {
    return Fail("tab", control::MakeError(ErrorCode::kInternal, "The browser's reply holds no list."), nullptr, invocation, context);
  }
  if (tabs->items().empty()) {
    context.out << "The session has no tab.\n";
    return kExitOk;
  }
  std::vector<std::vector<std::string>> rows = {{"TAB", "LABEL", "ACTIVE", "FROM", "TITLE", "URL"}};
  for (const Json& tab : tabs->items()) {
    rows.push_back({Cell(Member(tab, "tab")), Cell(Member(tab, "label")), Set(tab, "active") ? "active" : "", Set(tab, "opened") ? "opened" : "adopted",
                    Cell(Member(tab, "title")), Cell(Member(tab, "url"))});
  }
  PrintTable(rows, context);
  return kExitOk;
}

int RunTabNew(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "tab.new";
  request.args = Json::MakeObject();
  if (!invocation.positionals.empty()) request.args.Set("url", WholeAddress(invocation.positionals.front()));
  TakeOptions({"label"}, invocation, request);
  if (invocation.Flag("focus")) request.args.Set("focus", true);
  if (invocation.Flag("isolated")) request.args.Set("isolated", true);
  CallResult call;
  if (const std::optional<int> failed = Page("tab new", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  context.out << "Opened tab " << Said(call, "tab") << ".\n";
  PrintPage(call, context);
  PrintKey(call, context);
  return kExitOk;
}

int RunTabClose(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "tab.close";
  request.args = Json::MakeObject();
  if (!invocation.positionals.empty()) request.args.Set("tab", invocation.positionals.front());
  CallResult call;
  if (const std::optional<int> failed = Page("tab close", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  context.out << "Closed tab " << Said(call, "closed") << ".\n";
  return kExitOk;
}

int RunTabAdopt(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "tab.adopt";
  request.args = Json::MakeObject();
  request.args.Set("tab", invocation.positionals.front());
  CallResult call;
  if (const std::optional<int> failed = Page("tab adopt", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  context.out << "The session has that tab as " << Said(call, "tab") << ".\n";
  PrintPage(call, context);
  PrintKey(call, context);
  return kExitOk;
}

// ---- Reading a page ----

namespace {

// What a page gave, made safe for a terminal. Line breaks and tabs stay. Every other control character, the C1 controls and the marks that turn text around are
// written out, so that a page cannot write to the terminal or make a line read as another.
std::string ForTerminal(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  char hex[8];
  for (size_t i = 0; i < text.size(); ++i) {
    const unsigned char byte = static_cast<unsigned char>(text[i]);
    const unsigned char next = i + 1 < text.size() ? static_cast<unsigned char>(text[i + 1]) : 0;
    const unsigned char after = i + 2 < text.size() ? static_cast<unsigned char>(text[i + 2]) : 0;
    const bool c1 = byte == 0xC2 && next >= 0x80 && next <= 0x9F;
    const bool turns = byte == 0xE2 && ((next == 0x80 && ((after >= 0xAA && after <= 0xAE) || after == 0x8E || after == 0x8F)) || (next == 0x81 && after >= 0xA6 && after <= 0xA9));
    if ((byte < 0x20 && byte != '\n' && byte != '\t') || byte == 0x7F) {
      std::snprintf(hex, sizeof(hex), "\\x%02x", byte);
      out += hex;
    } else if (c1 || turns) {
      std::snprintf(hex, sizeof(hex), "\\x%02x", byte);
      out += hex;
      std::snprintf(hex, sizeof(hex), "\\x%02x", next);
      out += hex;
      if (turns) {
        std::snprintf(hex, sizeof(hex), "\\x%02x", after);
        out += hex;
        ++i;
      }
      ++i;
    } else {
      out += text[i];
    }
  }
  return out;
}

// Sends one read verb and prints what came back: the envelope with --json, else `print`.
int RunRead(const char* route, control::Request& request, const Invocation& invocation, Context& context, const std::function<void(const Json&, Context&)>& print) {
  CallResult call;
  if (const std::optional<int> failed = Page(route, request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  print(call.data, context);
  return kExitOk;
}

control::Request ReadRequest(const char* verb, const Invocation& invocation) {
  control::Request request;
  request.verb = verb;
  request.args = Json::MakeObject();
  if (!invocation.positionals.empty()) request.args.Set("selector", invocation.positionals.front());
  return request;
}

// A text of the page, then a line to say when it was cut.
void PrintText(const Json& data, const char* key, Context& context) {
  const Json* value = data.is_object() ? data.Get(key) : nullptr;
  if (value && value->is_string()) context.out << ForTerminal(value->as_string()) << "\n";
  if (Set(data, "truncated")) context.err << "The page had more than this: it was cut.\n";
}

int RunText(const char* route, const char* verb, const char* key, const Invocation& invocation, Context& context) {
  control::Request request = ReadRequest(verb, invocation);
  return RunRead(route, request, invocation, context, [key](const Json& data, Context& to) { PrintText(data, key, to); });
}

int RunTruth(const char* route, const char* verb, const char* key, const Invocation& invocation, Context& context) {
  control::Request request = ReadRequest(verb, invocation);
  return RunRead(route, request, invocation, context, [key](const Json& data, Context& to) { to.out << (Set(data, key) ? "true" : "false") << "\n"; });
}

// All digits: a number of milliseconds.
bool IsNumber(const std::string& word) { return !word.empty() && std::ranges::all_of(word, [](char c) { return c >= '0' && c <= '9'; }); }
// At most this many digits are read as a number: a longer one is too large for any limit, and the browser says so.
constexpr size_t kMostDigits = 12;
int64_t Millis(const std::string& word) { return std::stoll(word.size() > kMostDigits ? std::string(kMostDigits, '9') : word); }

}  // namespace

int RunSnapshot(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "snapshot";
  request.args = Json::MakeObject();
  if (invocation.Flag("interactive")) request.args.Set("interactive", true);
  return RunRead("snapshot", request, invocation, context, [](const Json& data, Context& to) {
    const Json* tree = data.is_object() ? data.Get("snapshot") : nullptr;
    const std::string text = tree && tree->is_string() ? ForTerminal(tree->as_string()) : std::string();
    if (text.empty()) {
      to.err << "The page shows nothing a snapshot lists.\n";
    } else {
      to.out << text;
    }
    if (Set(data, "truncated")) to.err << "The page has more than this: the snapshot was cut.\n";
  });
}

int RunGetText(const Invocation& invocation, Context& context) { return RunText("get text", "get.text", "text", invocation, context); }
// Not in this version: said here, and by the browser if it is asked.
int RunGetHtml(const Invocation& invocation, Context& context) {
  return Fail("get html", control::MakeError(control::ErrorCode::kUnsupported, "get html is not in this version of Crescent."), nullptr, invocation, context);
}
int RunGetValue(const Invocation& invocation, Context& context) { return RunText("get value", "get.value", "value", invocation, context); }
int RunGetTitle(const Invocation& invocation, Context& context) { return RunText("get title", "get.title", "title", invocation, context); }
int RunGetUrl(const Invocation& invocation, Context& context) { return RunText("get url", "get.url", "url", invocation, context); }

int RunGetAttr(const Invocation& invocation, Context& context) {
  control::Request request = ReadRequest("get.attr", invocation);
  if (invocation.positionals.size() > 1) request.args.Set("name", invocation.positionals[1]);
  return RunRead("get attr", request, invocation, context, [](const Json& data, Context& to) { PrintText(data, "value", to); });
}

int RunGetCount(const Invocation& invocation, Context& context) {
  control::Request request = ReadRequest("get.count", invocation);
  return RunRead("get count", request, invocation, context, [](const Json& data, Context& to) { to.out << Member(data, "count") << "\n"; });
}

int RunGetBox(const Invocation& invocation, Context& context) {
  control::Request request = ReadRequest("get.box", invocation);
  return RunRead("get box", request, invocation, context, [](const Json& data, Context& to) {
    to.out << "x=" << Member(data, "x") << " y=" << Member(data, "y") << " width=" << Member(data, "width") << " height=" << Member(data, "height") << "\n";
  });
}

int RunIsVisible(const Invocation& invocation, Context& context) { return RunTruth("is visible", "is.visible", "visible", invocation, context); }
int RunIsEnabled(const Invocation& invocation, Context& context) { return RunTruth("is enabled", "is.enabled", "enabled", invocation, context); }
int RunIsChecked(const Invocation& invocation, Context& context) { return RunTruth("is checked", "is.checked", "checked", invocation, context); }

int RunWait(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "wait";
  request.args = Json::MakeObject();
  int64_t extra = control::kWaitDefaultMs;
  if (!invocation.positionals.empty()) {
    const std::string& word = invocation.positionals.front();
    if (IsNumber(word)) {
      request.args.Set("ms", Millis(word));
      extra = Millis(word);
    } else {
      request.args.Set("selector", word);
    }
  }
  TakeOptions({"text", "url", "load"}, invocation, request);
  if (const std::optional<std::string> timeout = invocation.Option("timeout")) {
    if (!IsNumber(*timeout)) {
      return Fail("wait", control::MakeError(ErrorCode::kBadArgs, "--timeout is a number of milliseconds."), nullptr, invocation, context);
    }
    request.args.Set("timeout", Millis(*timeout));
    extra = Millis(*timeout);
  }
  // The browser may take this long to answer, besides the time a person takes to answer a prompt.
  const int saved = context.control_timeouts.reply_ms;
  context.control_timeouts.reply_ms = saved + static_cast<int>(std::min<int64_t>(extra, control::kWaitMaxMs)) + 2000;
  const int code = RunRead("wait", request, invocation, context, [](const Json& data, Context& to) {
    to.out << "Done: " << fs::ShownName(Member(data, "waited")) << " after " << Member(data, "ms") << " ms.\n";
  });
  context.control_timeouts.reply_ms = saved;
  return code;
}

// ---- A script of the caller's, in a throwaway session ----

int RunEval(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "eval";
  request.args = Json::MakeObject();
  request.args.Set("script", invocation.positionals.front());
  const int saved = context.control_timeouts.reply_ms;
  context.control_timeouts.reply_ms = saved + static_cast<int>(control::kEvalLimitMs) + 2000;
  CallResult call;
  const std::optional<int> failed = Page("eval", request, invocation, context, call);
  context.control_timeouts.reply_ms = saved;
  if (failed) return *failed;
  // The browser sends the value as the text of its JSON, on one line: the tool's own JSON has no fractions, and would round one.
  const std::string result = Member(call.data, "resultJson");
  if (result.empty() || result.find_first_of("\r\n") != std::string::npos) {
    return Fail("eval", control::MakeError(ErrorCode::kInternal, "The browser's reply holds no result."), nullptr, invocation, context);
  }
  if (!invocation.Flag("json")) {
    context.out << ForTerminal(result) << "\n";
    if (Set(call.data, "navigated")) context.err << "The tab shows another page now.\n";
    if (Set(call.data, "tabClosed")) context.err << "The tab closed.\n";
    return kExitOk;
  }
  std::string rest;
  for (const char* key : {"navigated", "tabClosed"}) {
    if (Set(call.data, key)) rest += std::string(",\"") + key + "\":true";
  }
  context.out << fs::EscapeJsonFormatChars("{\"success\":true,\"data\":{\"result\":" + result + rest + "}}") << "\n";
  return kExitOk;
}

// ---- A picture of the page ----

namespace {

// The bytes that `text` writes in base64, with its padding; nothing for anything else.
std::optional<std::string> DecodeBase64(std::string_view text) {
  if (text.empty() || text.size() % 4 != 0) return std::nullopt;
  const size_t padding = text.ends_with("==") ? 2 : text.ends_with('=') ? 1 : 0;
  std::string out;
  out.reserve(text.size() / 4 * 3);
  unsigned held = 0;
  int bits = 0;
  for (const char c : text.substr(0, text.size() - padding)) {
    unsigned value = 0;
    if (c >= 'A' && c <= 'Z') value = static_cast<unsigned>(c - 'A');
    else if (c >= 'a' && c <= 'z') value = static_cast<unsigned>(c - 'a') + 26;
    else if (c >= '0' && c <= '9') value = static_cast<unsigned>(c - '0') + 52;
    else if (c == '+') value = 62;
    else if (c == '/') value = 63;
    else return std::nullopt;
    held = held << 6 | value;
    bits += 6;
    if (bits < 8) continue;
    bits -= 8;
    out += static_cast<char>(held >> bits & 0xFF);
    held &= (1u << bits) - 1;
  }
  return held == 0 ? std::optional<std::string>(std::move(out)) : std::nullopt;
}

struct PictureSize {
  int64_t width = 0;
  int64_t height = 0;
};
// The size a PNG says it has, or nothing when these bytes do not start as one.
std::optional<PictureSize> PngSize(std::string_view bytes) {
  using std::string_view_literals::operator""sv;
  constexpr std::string_view kStart = "\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR"sv;
  if (!bytes.starts_with(kStart) || bytes.size() < kStart.size() + 8) return std::nullopt;
  const auto number = [&bytes](size_t at) {
    int64_t value = 0;
    for (const char c : bytes.substr(at, 4)) value = value << 8 | static_cast<unsigned char>(c);
    return value;
  };
  return PictureSize{number(kStart.size()), number(kStart.size() + 4)};
}

// The folder and the name a picture goes to.
struct PicturePlace {
  fs::Folder folder;
  std::string path;  // the folder's, in full
  std::string name;
};

// The place a person named: an entry that is not there, of a folder that is. Says what is wrong otherwise.
std::optional<std::string> PlaceFor(const std::string& word, PicturePlace* place) {
  if (word.empty() || word.find('\0') != std::string::npos || !fs::ValidUtf8(word)) return "That is no path for a picture.";
  const size_t slash = word.rfind('/');
  const std::string folder = slash == std::string::npos ? "." : slash == 0 ? "/" : word.substr(0, slash);
  place->name = slash == std::string::npos ? word : word.substr(slash + 1);
  if (place->name.empty() || place->name == "." || place->name == "..") return "Name a file for the picture, not a folder.";
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  // The folder is the person's choice: a link to it is followed once, and what is written then goes in the folder that was opened.
  place->folder = fs::Folder::Open(folder, &opened, &error, /*follow_link=*/true);
  if (!place->folder.ok()) return "The folder " + fs::ShownName(folder) + " cannot be used: " + (opened == fs::OpenResult::kMissing ? "it is not there" : fs::ErrnoText(error)) + ".";
  place->path = fs::Canonical(folder, &error);
  if (place->path.empty()) place->path = folder;
  const fs::PathKind there = place->folder.Kind(place->name, &error);
  if (there == fs::PathKind::kInaccessible) return fs::ShownName(word) + " cannot be looked at: " + fs::ErrnoText(error) + ".";
  if (there != fs::PathKind::kAbsent) return "There is something at " + fs::ShownName(word) + " already. A picture is written to a new file only.";
  return std::nullopt;
}

// A new folder of this picture's own in the user's temporary folder, which only the user may look in.
std::optional<std::string> TemporaryPlace(const Context& context, PicturePlace* place) {
  const std::string temp = !context.env.darwin_temp_dir.empty() ? context.env.darwin_temp_dir : context.env.Var("TMPDIR").value_or("/tmp");
  std::string made = fs::Join(temp.empty() || temp[0] != '/' ? "/tmp" : temp, "crescent-screenshot-XXXXXX");
  if (!mkdtemp(made.data())) return "A folder for the picture could not be made: " + fs::ErrnoText(errno) + ".";
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  place->folder = fs::Folder::Open(made, &opened, &error);
  place->path = made;
  place->name = "screenshot.png";
  if (!place->folder.ok()) return "The folder made for the picture could not be opened: " + fs::ErrnoText(error) + ".";
  return std::nullopt;
}

}  // namespace

int RunScreenshot(const Invocation& invocation, Context& context) {
  const auto fail = [&](ErrorCode code, const std::string& message) { return Fail("screenshot", control::MakeError(code, message), nullptr, invocation, context); };
  // Looked at before the browser is asked, so that nobody is asked about a site for a picture that has nowhere to go. The path is not sent.
  const bool named = !invocation.positionals.empty();
  PicturePlace place;
  if (named) {
    if (const std::optional<std::string> wrong = PlaceFor(invocation.positionals.front(), &place)) return fail(ErrorCode::kBadArgs, *wrong);
  }
  control::Request request;
  request.verb = "screenshot";
  request.args = Json::MakeObject();
  if (invocation.Flag("full")) request.args.Set("full", true);
  CallResult call;
  if (const std::optional<int> failed = Page("screenshot", request, invocation, context, call)) return *failed;
  const Json* png = call.data.is_object() ? call.data.Get("png") : nullptr;
  fs::PublishRequest file;
  std::optional<PictureSize> size;
  if (png && png->is_string()) {
    if (std::optional<std::string> bytes = DecodeBase64(png->as_string())) {
      size = PngSize(*bytes);
      file.text = std::move(*bytes);
    }
  }
  if (!size) return fail(ErrorCode::kInternal, "The browser's reply holds no picture.");
  if (!named) {
    if (const std::optional<std::string> wrong = TemporaryPlace(context, &place)) return fail(ErrorCode::kInternal, *wrong);
  }
  const std::string path = fs::Join(place.path, place.name);
  if (context.before_change) context.before_change(path);
  file.name = place.name;
  file.new_mode = 0600;
  file.expect_absent = true;
  const fs::PublishResult written = fs::PublishFile(place.folder, file);
  if (written.verdict != fs::PublishVerdict::kWritten) {
    if (!named) rmdir(place.path.c_str());
    // Refused and changed are both a thing that came to the name since it was looked at.
    return fail(ErrorCode::kInternal, written.verdict == fs::PublishVerdict::kFailed ? "The picture could not be written to " + fs::ShownName(path) + ": " + fs::ErrnoText(written.error) + "."
                                                                                    : "Something came to " + fs::ShownName(path) + " meanwhile. It was left as it is, and the picture was not written.");
  }
  const bool cut = Set(call.data, "cut");
  if (invocation.Flag("json")) {
    Json data = Json::MakeObject();
    data.Set("path", fs::DisplayName(path));
    data.Set("width", size->width);
    data.Set("height", size->height);
    if (cut) data.Set("cut", true);
    return Succeed(std::move(data), context);
  }
  context.out << fs::ShownName(path) << "\n";
  if (cut) context.err << "The page is larger than a picture may be: it was cut.\n";
  return kExitOk;
}

// ---- Acting on a page ----

namespace {

// What the act did to the tab, a line each.
bool Unconfirmed(const Json& data) {
  const Json* said = data.is_object() ? data.Get("confirmed") : nullptr;
  return said && said->is_bool() && !said->as_bool();
}

void PrintActed(const Json& data, Context& context) {
  const bool confirmed = !Unconfirmed(data);
  context.out << (confirmed ? "Done" : "Not confirmed");
  if (const std::string tab = Member(data, "tab"); !tab.empty()) context.out << " in tab " << fs::ShownName(tab);
  context.out << ".\n";
  if (const Json* changed = data.is_object() ? data.Get("changed") : nullptr; changed && changed->is_bool() && !changed->as_bool()) {
    context.out << "It was that way already: nothing changed.\n";
  }
  if (const std::string site = Member(data, "site"); !site.empty()) {
    context.out << "The tab went to " << fs::ShownName(site) << ": Crescent asks you about that site before the next command reads or acts.\n";
  } else if (Set(data, "navigated")) {
    context.out << "The tab shows another page now. Take a new snapshot for new refs.\n";
  }
  if (Set(data, "navigating")) context.out << "A page is still loading.\n";
  if (Set(data, "tabClosed")) context.out << "The tab closed.\n";
  if (Set(data, "newTab")) context.out << "The page opened a new tab or window. It is not the script's: `crescent tab adopt` asks for it.\n";
  if (Set(data, "dialog")) context.out << "A dialog is open. It is yours to answer.\n";
  if (const Json* download = data.is_object() ? data.Get("download") : nullptr; download && download->is_object()) {
    context.out << "A download started: " << fs::ShownName(Member(*download, "name")) << "\n";
  }
  if (const Json* up = data.is_object() ? data.Get("keyUpSent") : nullptr; up && up->is_bool() && !up->as_bool()) {
    context.out << "The keyboard went into a frame or a part of the page a script cannot see, so the key was not let go there.\n";
  }
  if (!confirmed) context.err << "Input was sent to the page, and whether it worked is not known. Look at the page before you try again.\n";
}

int RunAct(const char* route, const char* verb, Json args, const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = verb;
  request.args = std::move(args);
  // The browser may take this long to answer, besides the time a person takes to answer a prompt.
  const int saved = context.control_timeouts.reply_ms;
  context.control_timeouts.reply_ms = saved + static_cast<int>(control::kActLimitMs) + 2000;
  CallResult call;
  const std::optional<int> failed = Page(route, request, invocation, context, call);
  context.control_timeouts.reply_ms = saved;
  if (failed) return *failed;
  const int exit = Unconfirmed(call.data) ? control::kExitNotConfirmed : kExitOk;
  if (invocation.Flag("json")) {
    Succeed(std::move(call.data), context);
    return exit;
  }
  PrintActed(call.data, context);
  return exit;
}

// The words of a command, in order, under the names the protocol gives them.
Json Words(const Invocation& invocation, std::initializer_list<const char*> keys) {
  Json args = Json::MakeObject();
  size_t at = 0;
  for (const char* key : keys) {
    if (at < invocation.positionals.size()) args.Set(key, invocation.positionals[at]);
    ++at;
  }
  return args;
}

int RunFind(const char* route, const char* verb, const Invocation& invocation, Context& context) {
  Json args = Words(invocation, {"query", "action", "value"});
  if (const std::optional<std::string> name = invocation.Option("name")) args.Set("name", *name);
  if (invocation.Flag("exact")) args.Set("exact", true);
  return RunAct(route, verb, std::move(args), invocation, context);
}

}  // namespace

int RunClick(const Invocation& invocation, Context& context) { return RunAct("click", "click", Words(invocation, {"selector"}), invocation, context); }
int RunDblclick(const Invocation& invocation, Context& context) { return RunAct("dblclick", "dblclick", Words(invocation, {"selector"}), invocation, context); }
int RunFill(const Invocation& invocation, Context& context) { return RunAct("fill", "fill", Words(invocation, {"selector", "text"}), invocation, context); }
int RunType(const Invocation& invocation, Context& context) { return RunAct("type", "type", Words(invocation, {"selector", "text"}), invocation, context); }
int RunPress(const Invocation& invocation, Context& context) { return RunAct("press", "press", Words(invocation, {"key"}), invocation, context); }
int RunHover(const Invocation& invocation, Context& context) { return RunAct("hover", "hover", Words(invocation, {"selector"}), invocation, context); }
int RunFocus(const Invocation& invocation, Context& context) { return RunAct("focus", "focus", Words(invocation, {"selector"}), invocation, context); }
int RunSelect(const Invocation& invocation, Context& context) { return RunAct("select", "select", Words(invocation, {"selector", "value"}), invocation, context); }
int RunCheck(const Invocation& invocation, Context& context) { return RunAct("check", "check", Words(invocation, {"selector"}), invocation, context); }
int RunUncheck(const Invocation& invocation, Context& context) { return RunAct("uncheck", "uncheck", Words(invocation, {"selector"}), invocation, context); }
int RunScrollIntoView(const Invocation& invocation, Context& context) {
  return RunAct("scrollintoview", "scrollintoview", Words(invocation, {"selector"}), invocation, context);
}
int RunScroll(const Invocation& invocation, Context& context) {
  Json args = Words(invocation, {"direction"});
  if (invocation.positionals.size() > 1) {
    const std::string& word = invocation.positionals[1];
    if (!IsNumber(word)) return Fail("scroll", control::MakeError(ErrorCode::kBadArgs, "How far is a number of pixels."), nullptr, invocation, context);
    args.Set("px", Millis(word));
  }
  return RunAct("scroll", "scroll", std::move(args), invocation, context);
}
int RunFindRole(const Invocation& invocation, Context& context) { return RunFind("find role", "find.role", invocation, context); }
int RunFindText(const Invocation& invocation, Context& context) { return RunFind("find text", "find.text", invocation, context); }
int RunFindLabel(const Invocation& invocation, Context& context) { return RunFind("find label", "find.label", invocation, context); }
int RunFindPlaceholder(const Invocation& invocation, Context& context) { return RunFind("find placeholder", "find.placeholder", invocation, context); }
int RunFindTestid(const Invocation& invocation, Context& context) { return RunFind("find testid", "find.testid", invocation, context); }

int RunCommandsRun(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "commands.run";
  request.args = Json::MakeObject();
  request.args.Set("id", invocation.positionals.front());
  if (const std::optional<std::string> window = invocation.Option("window")) request.args.Set("window", *window);

  Browser browser;
  CallResult call;
  if (const std::optional<int> failed = Ask("commands run", request, invocation, context, browser, call)) return *failed;

  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  const auto said = [&call](const char* key) {
    const Json* value = call.data.is_object() ? call.data.Get(key) : nullptr;
    return value && value->is_string() ? fs::ShownName(value->as_string()) : std::string("?");
  };
  context.out << "Ran " << said("id") << " in window " << said("window") << " (Profile " << said("profile") << ").\n";
  return kExitOk;
}

int RunStatus(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "status";
  Browser browser;
  CallResult call;
  if (const std::optional<int> failed = Ask("status", request, invocation, context, browser, call)) return *failed;

  if (invocation.Flag("json")) {
    Json data = Json::MakeObject();
    data.Set("pid", static_cast<int64_t>(browser.endpoint->pid));
    if (!browser.user_data_dir.empty()) data.Set("userDataDir", fs::DisplayName(browser.user_data_dir));
    // Named one by one: the hello also holds the connection id, which is never printed.
    const Json hello = control::HelloDataJson(call.hello);
    for (const char* key : {"browser", "protocol", "profiles"}) {
      if (const Json* value = hello.Get(key)) data.Set(key, *value);
    }
    data.Set("status", std::move(call.data));
    return Succeed(std::move(data), context);
  }
  context.out << "Crescent " << fs::ShownName(call.hello.browser) << " is running (process " << browser.endpoint->pid << ")\n";
  if (!browser.user_data_dir.empty()) context.out << "  data folder: " << fs::ShownName(browser.user_data_dir) << "\n";
  context.out << "  protocol: " << call.hello.protocol.min << " to " << call.hello.protocol.max << "\n";
  for (const control::Profile& one : call.hello.profiles) {
    context.out << "  Profile: " << fs::ShownName(one.name) << " (" << fs::ShownName(one.dir) << (one.active ? ", active" : "") << ")\n";
  }
  return kExitOk;
}

int RunTabsList(const Invocation& invocation, Context& context) {
  return RunList({"tabs list", "tabs.list", "tabs", "No tabs.", {"WINDOW", "ID", "SPACE", "FOLDER", "FLAGS", "LAST VIEWED (UTC)", "TITLE", "URL"}, &TabRow},
                 invocation, context);
}
int RunSpacesList(const Invocation& invocation, Context& context) {
  return RunList({"spaces list", "spaces.list", "spaces", "No Spaces.", {"ID", "NAME", "ICON", "COLOUR", "ACTIVE IN WINDOW"}, &SpaceRow}, invocation, context);
}
int RunPinsList(const Invocation& invocation, Context& context) {
  return RunList({"pins list", "pins.list", "pins", "No pins.", {"ID", "SPACE", "FOLDER", "FLAGS", "NAME", "URL"}, &PinRow}, invocation, context);
}
int RunFoldersList(const Invocation& invocation, Context& context) {
  return RunList({"folders list", "folders.list", "folders", "No folders.", {"SPACE", "FOLDER", "ID"}, &FolderRow}, invocation, context);
}
int RunLog(const Invocation& invocation, Context& context) {
  return RunList({"log", "log", "lines", "Nothing is logged.", {"AT (UTC)", "REQUEST", "OUTCOME", "PROFILE", "CALLER"}, &LogLineRow}, invocation, context);
}

int RunInstances(const Invocation& invocation, Context& context) {
  const control::Instances running = FindInstances(context);
  if (!running.error.empty()) {
    return Fail("instances", control::MakeError(ErrorCode::kConnectFailed, running.error), nullptr, invocation, context);
  }
  if (invocation.Flag("json")) {
    Json data = Json::MakeObject();
    data.Set("instances", InstancesJson(running.alive));
    if (!running.skipped.empty()) {
      Json skipped = Json::MakeArray();
      for (const control::Skipped& one : running.skipped) {
        Json item = Json::MakeObject();
        item.Set("path", fs::DisplayName(one.path));
        item.Set("reason", one.why);
        skipped.Push(std::move(item));
      }
      data.Set("skipped", std::move(skipped));
    }
    return Succeed(std::move(data), context);
  }
  if (running.alive.empty()) context.out << "No running Crescent.\n";
  for (const control::Instance& instance : running.alive) context.out << InstanceLine(instance);
  for (const control::Skipped& one : running.skipped) context.err << "Not believed: " << fs::ShownName(one.path) << ": " << fs::ShownName(one.why) << "\n";
  return kExitOk;
}

// ---- Theme templates ----

namespace {

// The words a template's or target's state is shown as: its state, and "error" for a template that did not render.
std::string ThemeState(const Json& item) {
  if (item.Get("ok") && !Set(item, "ok")) return "error";
  return Member(item, "state");
}

// What a template or a target says after its state: where it went, or why it did not.
std::string ThemeDetail(const Json& item, bool is_template) {
  if (is_template && !Set(item, "ok")) {
    std::string where;
    if (!Member(item, "line").empty()) where = "line " + Member(item, "line") + ", column " + Member(item, "column") + ": ";
    return where + Member(item, "error");
  }
  if (is_template) return Member(item, "path");
  const std::string message = Member(item, "message");
  if (!message.empty()) return message;
  return Member(item, "resolved");
}

}  // namespace

int RunThemeRender(const Invocation& invocation, Context& context) {
  const std::string route = "theme render";
  const bool check = invocation.Flag("check");
  control::Request request;
  request.verb = check ? "theme.check" : "theme.render";
  request.args = Json::MakeObject();
  if (!invocation.positionals.empty()) request.args.Set("template", invocation.positionals.front());
  Browser browser;
  CallResult call;
  if (const std::optional<int> failed = Ask(route, request, invocation, context, browser, call)) return *failed;
  const bool fine = call.data.is_object() && call.data.Get("ok") && Set(call.data, "ok");
  if (invocation.Flag("json")) {
    Succeed(std::move(call.data), context);
    return fine ? kExitOk : kExitProblem;
  }
  const Json* templates = call.data.is_object() ? call.data.Get("templates") : nullptr;
  const Json* targets = call.data.is_object() ? call.data.Get("targets") : nullptr;
  if (!templates || !templates->is_array() || !targets || !targets->is_array()) {
    return Fail(route, control::MakeError(ErrorCode::kInternal, "The browser's reply does not say what the templates did."), nullptr, invocation, context);
  }
  if (templates->items().empty()) {
    context.out << "There are no templates: put one in the themed folder of your config folder, as <name>.<ending>.tpl.\n";
  } else {
    std::vector<std::vector<std::string>> rows = {{"TEMPLATE", "STATE", "FILE OR PROBLEM"}};
    for (const Json& item : templates->items()) rows.push_back({Cell(Member(item, "output").empty() ? Member(item, "name") : Member(item, "output")), Cell(ThemeState(item)), Cell(ThemeDetail(item, true), 120)});
    PrintTable(rows, context);
  }
  if (!targets->items().empty()) {
    std::vector<std::vector<std::string>> rows = {{"TARGET", "TEMPLATE", "STATE", "FILE OR PROBLEM"}};
    for (const Json& item : targets->items()) rows.push_back({Cell(Member(item, "name")), Cell(Member(item, "template")), Cell(ThemeState(item)), Cell(ThemeDetail(item, false), 120)});
    context.out << "\n";
    PrintTable(rows, context);
  }
  if (const Json* warnings = call.data.Get("warnings"); warnings && warnings->is_array()) {
    for (const Json& warning : warnings->items()) {
      if (warning.is_string()) context.err << "warning: " << fs::ShownName(warning.as_string()) << "\n";
    }
  }
  // What makes the answer not ok although every file above is fine.
  if (const std::string broken = Member(call.data, "targetsError"); !broken.empty()) {
    context.err << "error: local/themed.toml: " << fs::ShownName(broken) << "\n";
  }
  if (Set(call.data, "recordFailed")) context.err << "error: what was written could not be recorded, so a target may be reported as changed by something else.\n";
  if (Set(call.data, "hookPaused")) context.err << "error: the themed-written hook is paused: files it changed started pass after pass. It runs again at the next change that did not follow it.\n";
  const std::string follow = Member(call.data, "follow");
  const std::string written = Member(call.data, "filesWritten");
  if (check) {
    context.out << "Checked: nothing was written.\n";
  } else {
    context.out << written << (written == "1" ? " file written" : " files written") << (follow.empty() ? "" : " (following the " + fs::ShownName(follow) + "'s theme)") << ".\n";
  }
  return fine ? kExitOk : kExitProblem;
}

// ---- Mods ----

namespace {

// A clone may take the browser's whole minute, after a person was asked.
constexpr int kModsReplyMs = 200000;

int ModsAnswer(const std::string& route, control::Request& request, const Invocation& invocation, Context& context) {
  Context longer = context;
  longer.control_timeouts.reply_ms = std::max(longer.control_timeouts.reply_ms, kModsReplyMs);
  Browser browser;
  CallResult call;
  if (const std::optional<int> failed = Ask(route, request, invocation, longer, browser, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  const std::string name = Member(call.data, "name");
  context.out << (Set(call.data, "alreadyWaiting") ? "Already waiting for you: " : "Waiting for you to review: ") << fs::ShownName(name.empty() ? Member(call.data, "id") : name) << " ("
              << fs::ShownName(Member(call.data, "id")) << ")\n"
              << fs::ShownName(Member(call.data, "from")) << "\n"
              << fs::ShownName(Member(call.data, "review")) << "\n";
  return kExitOk;
}

}  // namespace

int RunModsAdd(const Invocation& invocation, Context& context) {
  const std::string route = "mods add";
  std::string source = invocation.positionals.empty() ? std::string() : invocation.positionals.front();
  // A folder is named in full: the browser has another working folder.
  if (source.find("://") == std::string::npos && !source.empty()) {
    const std::string full = fs::Canonical(source);
    if (full.empty()) return Fail(route, control::MakeError(ErrorCode::kBadArgs, "There is no folder at " + source + "."), nullptr, invocation, context);
    source = full;
  }
  control::Request request;
  request.verb = "mods.add";
  request.args = Json::MakeObject();
  request.args.Set("source", source);
  return ModsAnswer(route, request, invocation, context);
}

int RunModsUpdate(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "mods.update";
  request.args = Json::MakeObject();
  request.args.Set("id", invocation.positionals.empty() ? std::string() : invocation.positionals.front());
  return ModsAnswer("mods update", request, invocation, context);
}

std::optional<control::Json> AskModStates(const Invocation& invocation, Context& context) {
  const std::optional<std::string> cause = Cause(context.env);
  const Browser browser = FindBrowser(invocation.Option("user-data-dir"), context.env);
  if (!cause || !browser.endpoint) return std::nullopt;
  control::Request request;
  request.id = "1";
  request.verb = "mods.list";
  request.profile = invocation.Option("profile");
  request.cause = *cause;
  request.session = "default";
  request.args = Json::MakeObject();
  CallResult call = CallBrowser(*browser.endpoint, request, context.control_timeouts, [](const control::Event&) {}, context.control_peer);
  if (call.error) return std::nullopt;
  return std::move(call.data);
}

}  // namespace crescent::cli
