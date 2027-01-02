// Copyright 2026 Crescent Authors. MIT License.
// The commands that talk about the running browser: `status`, `instances`, `commands run` and `list`, `config reload`, `mode list`, `set` and `off`, the lists (`tabs list`, `spaces list`, `pins list`, `folders list`),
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
#include <set>
#include <string_view>
#include <utility>

#include "native/core/cli/commands.h"
#include "native/core/cli/control_client.h"
#include "native/core/config/mode_ids.h"
#include "native/core/config/theme_files.h"
#include "native/core/control/actions.h"
#include "native/core/control/listing.h"
#include "native/core/control/page_act.h"
#include "native/core/control/page_read.h"
#include "native/core/control/page_verbs.h"
#include "native/core/control/record.h"
#include "native/core/control/script_log.h"
#include "native/core/control/server.h"
#include "native/core/fs/fs.h"
#include "native/core/fs/publish.h"

#include <cerrno>
#include <cstdlib>

#include <fcntl.h>
#include <sys/stat.h>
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

// The four bytes at `at` as one number, the highest first.
int64_t BigEndian32(std::string_view bytes, size_t at) {
  int64_t value = 0;
  for (const char c : bytes.substr(at, 4)) value = value << 8 | static_cast<unsigned char>(c);
  return value;
}

// The size a PNG says it has, or nothing when these bytes do not start as one.
std::optional<PictureSize> PngSize(std::string_view bytes) {
  using std::string_view_literals::operator""sv;
  constexpr std::string_view kStart = "\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR"sv;
  if (!bytes.starts_with(kStart) || bytes.size() < kStart.size() + 8) return std::nullopt;
  return PictureSize{BigEndian32(bytes, kStart.size()), BigEndian32(bytes, kStart.size() + 4)};
}

// The folder and the name a picture goes to.
struct PicturePlace {
  fs::Folder folder;
  std::string path;  // the folder's, in full
  std::string name;
};

// Opens the folder a person named, once: a link to it is followed then, and whatever is written goes in the folder that was opened. Says what is wrong otherwise.
std::optional<std::string> OpenChosen(const std::string& folder, PicturePlace* place) {
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  place->folder = fs::Folder::Open(folder, &opened, &error, /*follow_link=*/true);
  if (!place->folder.ok()) return "The folder " + fs::ShownName(folder) + " cannot be used: " + (opened == fs::OpenResult::kMissing ? "it is not there" : fs::ErrnoText(error)) + ".";
  place->path = place->folder.PathNow();
  if (place->path.empty()) place->path = folder;
  return std::nullopt;
}

// Whether nothing has this name in the folder; `shown` is what the person is told of. Says what is wrong otherwise.
std::optional<std::string> NameTaken(const fs::Folder& folder, const std::string& name, const std::string& shown, const std::string& what = "picture") {
  int error = 0;
  const fs::PathKind there = folder.Kind(name, &error);
  if (there == fs::PathKind::kInaccessible) return fs::ShownName(shown) + " cannot be looked at: " + fs::ErrnoText(error) + ".";
  if (there != fs::PathKind::kAbsent) return "There is something at " + fs::ShownName(shown) + " already. A " + what + " is written to a new file only.";
  return std::nullopt;
}

// The place a person named: an entry that is not there, of a folder that is. Says what is wrong otherwise.
std::optional<std::string> PlaceFor(const std::string& word, PicturePlace* place, const std::string& what = "picture") {
  if (word.empty() || word.find('\0') != std::string::npos || !fs::ValidUtf8(word)) return "That is no path for a " + what + ".";
  const size_t slash = word.rfind('/');
  const std::string folder = slash == std::string::npos ? "." : slash == 0 ? "/" : word.substr(0, slash);
  place->name = slash == std::string::npos ? word : word.substr(slash + 1);
  if (place->name.empty() || place->name == "." || place->name == "..") return "Name a file for the " + what + ", not a folder.";
  if (std::optional<std::string> wrong = OpenChosen(folder, place)) return wrong;
  return NameTaken(place->folder, place->name, word, what);
}

// A new folder of this picture's own in the user's temporary folder, which only the user may look in. `folder` is the start of its name.
std::optional<std::string> TemporaryPlace(const Context& context, const std::string& folder, const std::string& name, PicturePlace* place) {
  const std::string temp = !context.env.darwin_temp_dir.empty() ? context.env.darwin_temp_dir : context.env.Var("TMPDIR").value_or("/tmp");
  std::string made = fs::Join(temp.empty() || temp[0] != '/' ? "/tmp" : temp, folder + "-XXXXXX");
  if (!mkdtemp(made.data())) return "A folder for the picture could not be made: " + fs::ErrnoText(errno) + ".";
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  place->folder = fs::Folder::Open(made, &opened, &error);
  place->path = made;
  place->name = name;
  if (!place->folder.ok()) return "The folder made for the picture could not be opened: " + fs::ErrnoText(error) + ".";
  return std::nullopt;
}

// What to say of a picture that PublishFile did not write.
std::string NotWritten(const std::string& path, const fs::PublishResult& result) {
  if (result.verdict == fs::PublishVerdict::kFailed) return "The picture could not be written to " + fs::ShownName(path) + ": " + fs::ErrnoText(result.error) + ".";
  // Refused and changed are both a thing that came to the name since it was looked at.
  return "Something came to " + fs::ShownName(path) + " meanwhile. It was left as it is, and the picture was not written.";
}

fs::PublishRequest NewPicture(const std::string& name, std::string bytes) {
  fs::PublishRequest file;
  file.text = std::move(bytes);
  file.name = name;
  file.new_mode = 0600;
  file.expect_absent = true;
  return file;
}

// Writes the picture as a new file for the user alone, never over one that is there. Says what went wrong otherwise.
std::optional<std::string> WritePicture(const PicturePlace& place, std::string bytes, Context& context) {
  const std::string path = fs::Join(place.path, place.name);
  if (context.before_change) context.before_change(path);
  const fs::PublishResult written = fs::PublishFile(place.folder, NewPicture(place.name, std::move(bytes)));
  if (written.verdict == fs::PublishVerdict::kWritten) return std::nullopt;
  return NotWritten(path, written);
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
  std::optional<std::string> bytes;
  if (png && png->is_string()) bytes = DecodeBase64(png->as_string());
  const std::optional<PictureSize> size = bytes ? PngSize(*bytes) : std::nullopt;
  if (!size) return fail(ErrorCode::kInternal, "The browser's reply holds no picture.");
  if (!named) {
    if (const std::optional<std::string> wrong = TemporaryPlace(context, "crescent-screenshot", "screenshot.png", &place)) return fail(ErrorCode::kInternal, *wrong);
  }
  const std::string path = fs::Join(place.path, place.name);
  if (const std::optional<std::string> wrong = WritePicture(place, std::move(*bytes), context)) {
    if (!named) rmdir(place.path.c_str());
    return fail(ErrorCode::kInternal, *wrong);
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

// ---- Recording ----

namespace {

// Copies the video the browser named into the place, as a new file for the user alone. Nothing has the public name until all of it is there, and nothing is written over.
std::optional<std::string> CopyVideo(const std::string& from, const PicturePlace& place, Context& context) {
  const std::string path = fs::Join(place.path, place.name);
  const auto not_written = [&path](int error) { return "The video could not be written to " + fs::ShownName(path) + ": " + fs::ErrnoText(error) + "."; };
  const int source = open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  struct stat there{};
  if (source < 0 || fstat(source, &there) != 0 || !S_ISREG(there.st_mode) || there.st_uid != geteuid()) {
    const int error = errno;
    if (source >= 0) close(source);
    return "The video Crescent made could not be read: " + fs::ErrnoText(error) + ".";
  }
  // In a folder of its own beside the place: a name there is nobody else's.
  std::string own = fs::Join(place.path, ".crescent-video-XXXXXX");
  if (!mkdtemp(own.data())) {
    const int error = errno;
    close(source);
    return not_written(error);
  }
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  const std::string part = fs::Join(own, "video.mp4");
  const int copy = open(part.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (copy < 0) error = errno;
  std::vector<char> held(size_t{1} << 20);
  while (error == 0) {
    const ssize_t got = read(source, held.data(), held.size());
    if (got == 0) break;
    if (got < 0) {
      if (errno != EINTR) error = errno;
      continue;
    }
    for (ssize_t done = 0; done < got && error == 0;) {
      const ssize_t put = write(copy, held.data() + done, static_cast<size_t>(got - done));
      if (put >= 0) done += put;
      else if (errno != EINTR) error = errno;
    }
  }
  close(source);
  if (copy >= 0 && close(copy) != 0 && error == 0) error = errno;
  if (error == 0) {
    if (context.before_change) context.before_change(path);
    const fs::Folder folder = fs::Folder::Open(own, &opened, &error);
    if (folder.ok()) error = folder.MoveEntryTo("video.mp4", place.folder, place.name);
    // A disk from another system may not know how to rename without replacing. The name is taken first then, as an empty file of our own.
    if (error == ENOTSUP || error == EINVAL || error == ENOSYS) {
      const int held_name = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
      error = held_name < 0 ? errno : 0;
      if (held_name >= 0) close(held_name);
      if (error == 0 && rename(part.c_str(), path.c_str()) != 0) {
        error = errno;
        unlink(path.c_str());
      }
    }
  }
  unlink(part.c_str());
  rmdir(own.c_str());
  if (error == EEXIST) return "Something came to " + fs::ShownName(path) + " meanwhile. It was left as it is, and the video was not written.";
  if (error != 0) return not_written(error);
  return std::nullopt;
}

std::optional<int> AskRecord(const std::string& route, control::Request& request, const Invocation& invocation, Context& context, CallResult& call) {
  // Said here, before any browser is looked for: the browser would refuse the same.
  if (const std::optional<control::Error> wrong = control::CheckRecordArgs(request)) return Fail(route, *wrong, nullptr, invocation, context);
  // The video of a long recording takes longer than a reply does otherwise.
  const bool video = request.verb == "record.stop" || request.verb == "record.finish";
  const bool start = request.verb == "record.start" || request.verb == "record.restart";
  const int saved = context.control_timeouts.reply_ms;
  context.control_timeouts.reply_ms = saved + static_cast<int>(video ? control::kRecordFinishLimitMs : start ? control::kRecordStartLimitMs : 0);
  Browser browser;
  const std::optional<int> failed = Ask(route, request, invocation, context, browser, call);
  context.control_timeouts.reply_ms = saved;
  return failed;
}

// A number as a person types it: digits alone, and no more than a small number has.
std::optional<int64_t> WholeNumber(const std::string& text) {
  if (text.empty() || text.size() > 9 || !std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; })) return std::nullopt;
  return std::stoll(text);
}

// "1:05.2" of milliseconds.
std::string Length(const Json& data, const char* key) {
  const Json* value = data.is_object() ? data.Get(key) : nullptr;
  if (!value || !value->is_int()) return "?";
  const int64_t tenths = std::max<int64_t>(0, value->as_int()) / 100;
  const int64_t seconds = tenths / 10;
  return std::to_string(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") + std::to_string(seconds % 60) + "." + std::to_string(tenths % 10);
}

void PrintRecording(const Json& data, Context& context) {
  const std::string state = Member(data, "state");
  if (state == "idle") {
    context.out << "Nothing is being recorded.\n";
    return;
  }
  context.out << (state == "paused" ? "Paused" : state == "recording" ? "Recording" : fs::ShownName(state)) << ", " << Length(data, "durationMs") << " so far";
  if (const std::string id = Member(data, "id"); !id.empty()) context.out << " (" << fs::ShownName(id) << ")";
  context.out << ".\n";
}

// start, pause, resume, mark, restart and status: what is recorded now.
int RunRecordNow(const char* route, const char* verb, Json args, const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = verb;
  request.args = std::move(args);
  CallResult call;
  if (const std::optional<int> failed = AskRecord(route, request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  PrintRecording(call.data, context);
  return kExitOk;
}

// stop and finish: a video, copied to where the person wants it.
int RunRecordVideo(const char* route, const char* verb, Json args, const std::optional<std::string>& path, const Invocation& invocation, Context& context) {
  const auto fail = [&](ErrorCode code, const std::string& message) { return Fail(route, control::MakeError(code, message), nullptr, invocation, context); };
  // Looked at before the browser is asked, so that a recording is not ended for a video that has nowhere to go. The path is not sent.
  PicturePlace place;
  if (path) {
    if (const std::optional<std::string> wrong = PlaceFor(*path, &place, "video")) return fail(ErrorCode::kBadArgs, *wrong);
  }
  for (const char* flag : {"raw", "no-bar", "no-zoom", "no-captions"}) {
    if (invocation.Flag(flag)) args.Set(flag, true);
  }
  for (const char* option : {"background", "margin", "title"}) {
    if (const std::optional<std::string> value = invocation.Option(option)) args.Set(option, *value);
  }
  control::Request request;
  request.verb = verb;
  request.args = std::move(args);
  if (!invocation.Flag("json") && !invocation.Flag("raw")) context.err << "Making the video…\n";
  CallResult call;
  if (const std::optional<int> failed = AskRecord(route, request, invocation, context, call)) return *failed;
  std::string file = Member(call.data, "file");
  if (file.empty() || file[0] != '/') return fail(ErrorCode::kInternal, "The browser's reply names no video.");
  if (path) {
    const std::string to = fs::Join(place.path, place.name);
    if (const std::optional<std::string> wrong = CopyVideo(file, place, context)) {
      return fail(ErrorCode::kInternal, *wrong + " It is kept for seven days: " + fs::ShownName(file));
    }
    file = to;
    call.data.Set("file", fs::DisplayName(file));
  }
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  context.out << fs::ShownName(file) << "\n";
  context.err << Length(call.data, "durationMs") << " long.";
  if (!path) context.err << " Crescent keeps it for seven days: copy it, or name a file next time.";
  context.err << "\n";
  return kExitOk;
}

}  // namespace

int RunRecordStart(const Invocation& invocation, Context& context) {
  Json args = Json::MakeObject();
  if (invocation.Flag("window")) args.Set("window", true);
  if (invocation.Flag("sound")) args.Set("sound", true);
  if (const std::optional<std::string> longest = invocation.Option("longest")) {
    const std::optional<int64_t> seconds = WholeNumber(*longest);
    if (!seconds) return Fail("record start", control::MakeError(ErrorCode::kBadArgs, "--longest is a number of seconds, 1 to 3600."), nullptr, invocation, context);
    args.Set("longest", *seconds);
  }
  return RunRecordNow("record start", "record.start", std::move(args), invocation, context);
}
int RunRecordPause(const Invocation& invocation, Context& context) { return RunRecordNow("record pause", "record.pause", Json::MakeObject(), invocation, context); }
int RunRecordResume(const Invocation& invocation, Context& context) { return RunRecordNow("record resume", "record.resume", Json::MakeObject(), invocation, context); }
int RunRecordRestart(const Invocation& invocation, Context& context) { return RunRecordNow("record restart", "record.restart", Json::MakeObject(), invocation, context); }
int RunRecordStatus(const Invocation& invocation, Context& context) { return RunRecordNow("record status", "record.status", Json::MakeObject(), invocation, context); }
int RunRecordMark(const Invocation& invocation, Context& context) {
  Json args = Json::MakeObject();
  args.Set("name", invocation.positionals.front());
  return RunRecordNow("record mark", "record.mark", std::move(args), invocation, context);
}
int RunRecordStop(const Invocation& invocation, Context& context) {
  return RunRecordVideo("record stop", "record.stop", Json::MakeObject(), invocation.positionals.empty() ? std::nullopt : std::optional(invocation.positionals.front()), invocation, context);
}
int RunRecordFinish(const Invocation& invocation, Context& context) {
  Json args = Json::MakeObject();
  if (!invocation.positionals.empty()) args.Set("id", invocation.positionals.front());
  return RunRecordVideo("record finish", "record.finish", std::move(args), invocation.Option("out"), invocation, context);
}
int RunRecordCancel(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "record.cancel";
  request.args = Json::MakeObject();
  CallResult call;
  if (const std::optional<int> failed = AskRecord("record cancel", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  context.out << "The recording was ended and deleted.\n";
  return kExitOk;
}
int RunRecordList(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "record.list";
  request.args = Json::MakeObject();
  CallResult call;
  if (const std::optional<int> failed = AskRecord("record list", request, invocation, context, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  const Json* items = call.data.is_object() ? call.data.Get("recordings") : nullptr;
  if (!items || !items->is_array()) return Fail("record list", control::MakeError(ErrorCode::kInternal, "The browser's reply holds no list."), nullptr, invocation, context);
  if (items->items().empty()) {
    context.out << "No script made a recording in the last seven days.\n";
    return kExitOk;
  }
  std::vector<std::vector<std::string>> rows = {{"ID", "STARTED", "STATE", "LENGTH", "FILE"}};
  for (const Json& item : items->items()) {
    rows.push_back({Cell(Member(item, "id")), Cell(Member(item, "startedAt")), Cell(Member(item, "state")), Length(item, "durationMs"), Cell(Member(item, "file"), 200)});
  }
  PrintTable(rows, context);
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
  if (Set(data, "newTab")) context.out << "The page opened a new tab or window. `crescent tab` lists it if it is the session's.\n";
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

// ---- The commands, the config folder and the modes ----

namespace {

std::vector<std::string> CommandRow(const Json& item) {
  return {Cell(Member(item, "id")), Set(item, "forScripts") ? Cell(Member(item, "class")) : "never", Cell(Member(item, "name"))};
}

// `mode list`, `mode set` and `mode off`: sends the request and says what is on.
int RunModes(const char* route, control::Request& request, const Invocation& invocation, Context& context) {
  // Said here, before any browser is looked for: the browser would refuse the same.
  if (const std::optional<control::Error> wrong = control::CheckModeArgs(request)) return Fail(route, *wrong, nullptr, invocation, context);
  Browser browser;
  CallResult call;
  if (const std::optional<int> failed = Ask(route, request, invocation, context, browser, call)) return *failed;
  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  const Json* modes = call.data.is_object() ? call.data.Get("modes") : nullptr;
  if (!modes || !modes->is_array()) {
    return Fail(route, control::MakeError(ErrorCode::kInternal, "The browser's reply holds no list."), nullptr, invocation, context);
  }
  if (request.verb == "mode.set") {
    const auto on = std::ranges::find_if(modes->items(), [](const Json& mode) { return Set(mode, "on"); });
    const char* const already = Set(call.data, "changed") ? "" : " already";
    if (on == modes->items().end()) {
      context.out << "No mode is on" << already << ".\n";
    } else {
      context.out << "The mode " << fs::ShownName(Member(*on, "id")) << " (" << fs::ShownName(Member(*on, "title")) << ") is on" << already << ".\n";
    }
    return kExitOk;
  }
  if (modes->items().empty()) {
    context.out << (Set(call.data, "safeMode") ? "No modes: Crescent is in safe mode.\n" : "No modes. A mode is a file in the modes folder of your config folder.\n");
  } else {
    std::vector<std::vector<std::string>> rows = {{"MODE", "ON", "TITLE"}};
    for (const Json& mode : modes->items()) rows.push_back({Cell(Member(mode, "id")), Set(mode, "on") ? "on" : "", Cell(Member(mode, "title"))});
    PrintTable(rows, context);
  }
  if (const std::string waiting = Member(call.data, "notRead"); !waiting.empty()) {
    context.err << "The mode " << fs::ShownName(waiting) << " was chosen, and its file does not read, so nothing of it applies: crescent config check says why.\n";
  }
  return kExitOk;
}

int SetMode(const char* route, const std::string& mode, const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "mode.set";
  request.args = Json::MakeObject();
  request.args.Set("mode", mode);
  return RunModes(route, request, invocation, context);
}

}  // namespace

int RunCommandsList(const Invocation& invocation, Context& context) {
  return RunList({"commands list", "commands.list", "commands", "No commands.", {"ID", "FOR SCRIPTS", "NAME"}, &CommandRow}, invocation, context);
}

int RunModeList(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "mode.list";
  request.args = Json::MakeObject();
  return RunModes("mode list", request, invocation, context);
}
int RunModeSet(const Invocation& invocation, Context& context) { return SetMode("mode set", invocation.positionals.front(), invocation, context); }
int RunModeOff(const Invocation& invocation, Context& context) { return SetMode("mode off", config::kModeOff, invocation, context); }

int RunConfigReload(const Invocation& invocation, Context& context) {
  const std::string route = "config reload";
  control::Request request;
  request.verb = "config.reload";
  request.args = Json::MakeObject();
  Browser browser;
  CallResult call;
  if (const std::optional<int> failed = Ask(route, request, invocation, context, browser, call)) return *failed;
  const int code = Set(call.data, "ok") ? kExitOk : kExitProblem;
  if (invocation.Flag("json")) {
    Succeed(std::move(call.data), context);
    return code;
  }
  const Json* files = call.data.is_object() ? call.data.Get("files") : nullptr;
  if (!files || !files->is_array()) {
    return Fail(route, control::MakeError(ErrorCode::kInternal, "The browser's reply does not say what it read."), nullptr, invocation, context);
  }
  const Json* const exists = call.data.Get("folderExists");
  const bool none = exists && exists->is_bool() && !exists->as_bool();
  if (const std::string folder = Member(call.data, "folder"); !folder.empty() && !none) context.out << "Crescent read " << fs::ShownName(folder) << " again.\n";
  for (const Json& file : files->items()) {
    const std::string state = Member(file, "state"), name = fs::ShownName(Member(file, "name"));
    const std::string problem = Member(file, "problem");
    if (state != "missing") context.out << "  " << name << "  " << fs::ShownName(state) << (problem.empty() ? "" : ": " + fs::ShownName(problem)) << "\n";
    const Json* warnings = file.is_object() ? file.Get("warnings") : nullptr;
    if (!warnings || !warnings->is_array()) continue;
    for (const Json& warning : warnings->items()) {
      if (warning.is_string()) context.out << "    warning: " << fs::ShownName(warning.as_string()) << "\n";
    }
    if (const std::string more = Member(file, "moreWarnings"); !more.empty()) context.out << "    and " << more << " more warnings\n";
  }
  context.out << fs::ShownName(Member(call.data, "summary")) << "\n";
  return code;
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

// ---- A theme that need not be in use, drawn ----

namespace {

// The names of the two pictures, in the order they are written.
constexpr auto kLookModes = std::to_array<const char*>({"light", "dark"});
std::string LookFile(const std::string& theme, const std::string& mode) { return theme + "-" + mode + ".png"; }

// The folder a person named for the pictures: one that is there, with neither name in it.
std::optional<std::string> LookFolder(const std::string& word, const std::string& theme, PicturePlace* place) {
  if (word.empty() || word.find('\0') != std::string::npos || !fs::ValidUtf8(word)) return "--out needs a folder.";
  if (std::optional<std::string> wrong = OpenChosen(word, place)) return wrong;
  for (const char* mode : kLookModes) {
    const std::string name = LookFile(theme, mode);
    if (std::optional<std::string> wrong = NameTaken(place->folder, name, fs::Join(place->path, name))) return wrong;
  }
  return std::nullopt;
}

struct LookPicture {
  std::string mode;
  std::string bytes;
  PictureSize size;
};

// The CRC-32 of a PNG's chunk, over its type and its bytes.
uint32_t PngChecksum(std::string_view bytes) {
  static constexpr auto kTable = [] {
    std::array<uint32_t, 256> table = {};
    for (uint32_t at = 0; at < table.size(); ++at) {
      uint32_t value = at;
      for (int bit = 0; bit < 8; ++bit) value = value & 1 ? 0xEDB88320u ^ value >> 1 : value >> 1;
      table[at] = value;
    }
    return table;
  }();
  uint32_t sum = 0xFFFFFFFFu;
  for (const char c : bytes) sum = kTable[(sum ^ static_cast<unsigned char>(c)) & 0xFF] ^ sum >> 8;
  return sum ^ 0xFFFFFFFFu;
}

// The size of a PNG that is whole, by its chunks: the signature, IHDR first and once, at least one IDAT with bytes in it, IEND last, nothing after it,
// and each with its own checksum. What the chunks hold is not decoded.
std::optional<PictureSize> WholePng(std::string_view bytes) {
  using std::string_view_literals::operator""sv;
  constexpr std::string_view kSignature = "\x89PNG\r\n\x1a\n"sv;
  constexpr size_t kAround = 12;  // of each chunk: its length, its type and its checksum
  if (!bytes.starts_with(kSignature)) return std::nullopt;
  std::optional<PictureSize> size;
  bool drawn = false;
  for (size_t at = kSignature.size(); bytes.size() - at >= kAround;) {
    const size_t length = static_cast<size_t>(BigEndian32(bytes, at));
    if (length > bytes.size() - at - kAround) return std::nullopt;
    if (BigEndian32(bytes, at + 8 + length) != PngChecksum(bytes.substr(at + 4, 4 + length))) return std::nullopt;
    const std::string_view type = bytes.substr(at + 4, 4);
    if (!size.has_value()) {
      if (type != "IHDR" || length != 13) return std::nullopt;
      size = PictureSize{BigEndian32(bytes, at + 8), BigEndian32(bytes, at + 12)};
      if (size->width == 0 || size->height == 0) return std::nullopt;
    } else if (type == "IHDR") {
      return std::nullopt;
    } else if (type == "IDAT") {
      drawn = drawn || length > 0;
    }
    at += kAround + length;
    if (type == "IEND") return length == 0 && drawn && at == bytes.size() ? size : std::nullopt;
  }
  return std::nullopt;
}

// Whether `item` has a whole number `key` that is `value`.
bool Counts(const Json& item, const char* key, int64_t value) {
  const Json* number = item.is_object() ? item.Get(key) : nullptr;
  return number && number->is_int() && number->as_int() == value;
}

// The pictures of the reply, in its order; nothing when it is no look at `theme`: another theme's, anything but one or two whole PNGs of different modes and of the
// size it names, checks that are not whole or not for those modes, or a verdict that its own numbers do not bear out. Asked before any file is made.
std::optional<std::vector<LookPicture>> LookPictures(const Json& data, const std::string& theme) {
  if (Member(data, "id") != theme) return std::nullopt;
  const Json* list = data.is_object() ? data.Get("pictures") : nullptr;
  if (!list || !list->is_array() || list->items().empty() || list->items().size() > kLookModes.size()) return std::nullopt;
  std::vector<LookPicture> pictures;
  for (const Json& item : list->items()) {
    LookPicture picture;
    picture.mode = Member(item, "mode");
    // The mode becomes a part of a file's name.
    if (std::ranges::find(kLookModes, picture.mode) == kLookModes.end()) return std::nullopt;
    if (std::ranges::any_of(pictures, [&](const LookPicture& other) { return other.mode == picture.mode; })) return std::nullopt;
    const Json* png = item.is_object() ? item.Get("png") : nullptr;
    // Not decoded when it is too long to be a picture of this size.
    if (!png || !png->is_string() || png->as_string().size() > (control::kMaxThemeLookPictureBytes + 2) / 3 * 4) return std::nullopt;
    std::optional<std::string> bytes = DecodeBase64(png->as_string());
    if (!bytes || bytes->size() > control::kMaxThemeLookPictureBytes) return std::nullopt;
    const std::optional<PictureSize> size = WholePng(*bytes);
    if (!size || !Counts(item, "width", size->width) || !Counts(item, "height", size->height)) return std::nullopt;
    picture.bytes = std::move(*bytes);
    picture.size = *size;
    pictures.push_back(std::move(picture));
  }

  const Json* passed = data.Get("passed");
  const Json* checks = data.Get("checks");
  if (!passed || !passed->is_bool() || !checks || !checks->is_array()) return std::nullopt;
  std::set<std::pair<std::string, std::string>> seen;  // mode and name
  std::set<std::string> checked;                       // the modes
  bool all = true;
  for (const Json& check : checks->items()) {
    const Json* one = check.is_object() ? check.Get("passed") : nullptr;
    const std::string mode = Member(check, "mode"), name = Member(check, "name");
    const std::optional<int64_t> ratio = control::ContrastHundredths(Member(check, "ratio")), needed = control::ContrastHundredths(Member(check, "needed"));
    if (!one || !one->is_bool() || name.empty() || !ratio || !needed || one->as_bool() != (*ratio >= *needed)) return std::nullopt;
    all = all && one->as_bool();
    if (std::ranges::none_of(pictures, [&mode](const LookPicture& picture) { return picture.mode == mode; }) || !seen.emplace(mode, name).second) return std::nullopt;
    checked.insert(mode);
  }
  if (checked.size() != pictures.size() || passed->as_bool() != all) return std::nullopt;
  return pictures;
}

// What became of the pictures of one look.
struct LookFiles {
  std::vector<std::string> written;  // the names that have their picture, in order
  std::vector<std::string> left;     // private names that could not be removed
};

// Writes the first `count` pictures as new files for the user alone, never over one that is there. All of them are whole under private names before the first gets its own: the last is
// written, and before it is published those ahead of it are written and published in the same way. So nearly all that can go wrong does before anything is there to see. A
// picture that has its name stays, whatever comes after: by then the name could be somebody else's. Says what went wrong otherwise.
std::optional<std::string> WriteLook(const PicturePlace& place, const std::string& theme, std::vector<LookPicture>& pictures, size_t count, Context& context, LookFiles* files) {
  if (count == 0) {
    // All are written, and none has its name yet: the last look at the names before the first is taken.
    if (context.before_change) context.before_change(place.path);
    for (const LookPicture& picture : pictures) {
      const std::string name = LookFile(theme, picture.mode);
      if (std::optional<std::string> wrong = NameTaken(place.folder, name, fs::Join(place.path, name))) return wrong;
    }
    return std::nullopt;
  }
  LookPicture& last = pictures[count - 1];
  const std::string name = LookFile(theme, last.mode);
  const std::string path = fs::Join(place.path, name);
  std::optional<std::string> wrong;
  fs::PublishRequest file = NewPicture(name, std::move(last.bytes));
  file.before_rename = [&](const std::string&) {
    wrong = WriteLook(place, theme, pictures, count - 1, context, files);
    if (wrong) return false;
    if (context.before_change) context.before_change(path);
    return true;
  };
  const fs::PublishResult result = fs::PublishFile(place.folder, file);
  const bool there = result.verdict == fs::PublishVerdict::kWritten;
  if (!result.leftover.empty() && !(there && fs::DropSecondName(place.folder, name, result.leftover))) files->left.push_back(result.leftover);
  if (wrong) return wrong;
  if (!there) return NotWritten(path, result);
  files->written.push_back(name);
  return std::nullopt;
}

}  // namespace

int RunThemeLook(const Invocation& invocation, Context& context) {
  const std::string route = "theme look";
  const auto fail = [&](ErrorCode code, const std::string& message) { return Fail(route, control::MakeError(code, message), nullptr, invocation, context); };
  const std::string& theme = invocation.positionals.front();
  // Looked at before the browser is asked: the name becomes a part of two file names, and the folder is never sent.
  if (!config::IsThemeId(theme)) return fail(ErrorCode::kBadArgs, "A theme is named by its folder in themes/: lowercase letters, digits and hyphens.");
  const std::optional<std::string> out = invocation.Option("out");
  PicturePlace place;
  if (out) {
    if (const std::optional<std::string> wrong = LookFolder(*out, theme, &place)) return fail(ErrorCode::kBadArgs, *wrong);
  }
  control::Request request;
  request.verb = "theme.look";
  request.args = Json::MakeObject();
  request.args.Set("theme", theme);
  Browser browser;
  CallResult call;
  if (const std::optional<int> failed = Ask(route, request, invocation, context, browser, call)) return *failed;

  std::optional<std::vector<LookPicture>> pictures = LookPictures(call.data, theme);
  if (!pictures) return fail(ErrorCode::kInternal, "The browser's reply holds no look at the theme.");
  const Json* checks = call.data.Get("checks");
  if (!out) {
    if (const std::optional<std::string> wrong = TemporaryPlace(context, "crescent-theme-look", std::string(), &place)) return fail(ErrorCode::kInternal, *wrong);
  }
  LookFiles files;
  std::optional<std::string> wrong = WriteLook(place, theme, *pictures, pictures->size(), context, &files);
  // The folder that was opened, where it is by now.
  if (const std::string now = out ? place.folder.PathNow() : std::string(); !now.empty()) place.path = now;
  std::string left;
  for (const std::string& name : files.left) left += " " + fs::ShownName(fs::Join(place.path, name)) + " could not be removed.";
  if (wrong) {
    if (files.written.empty()) {
      *wrong += " No picture was written.";
      if (!out) rmdir(place.path.c_str());  // only when it is empty
    }
    for (const std::string& name : files.written) *wrong += " The other one was written: " + fs::ShownName(fs::Join(place.path, name)) + ".";
    return fail(ErrorCode::kInternal, *wrong + left);
  }
  if (!left.empty()) context.err << "warning:" << left << "\n";
  std::vector<std::string> written;
  for (const std::string& name : files.written) written.push_back(fs::Join(place.path, name));

  const auto failing = [](const Json& check) { return !Set(check, "passed"); };
  const auto bad = std::ranges::count_if(checks->items(), failing);
  const bool passed = Set(call.data, "passed");  // as its checks have it (LookPictures)
  const Json* warnings = call.data.Get("warnings");
  if (invocation.Flag("json")) {
    Json data = Json::MakeObject();
    data.Set("id", theme);
    if (const std::string name = Member(call.data, "name"); !name.empty()) data.Set("name", name);
    data.Set("passed", passed);
    Json shown = Json::MakeArray();
    for (size_t at = 0; at < pictures->size(); ++at) {
      Json file = Json::MakeObject();
      file.Set("mode", (*pictures)[at].mode);
      file.Set("path", fs::DisplayName(written[at]));
      file.Set("width", (*pictures)[at].size.width);
      file.Set("height", (*pictures)[at].size.height);
      shown.Push(std::move(file));
    }
    data.Set("pictures", std::move(shown));
    data.Set("checks", *checks);
    data.Set("warnings", warnings ? *warnings : Json::MakeArray());
    if (const Json* more = call.data.Get("moreWarnings")) data.Set("moreWarnings", *more);
    Succeed(std::move(data), context);
    return passed ? kExitOk : kExitProblem;
  }
  for (const std::string& path : written) context.out << fs::ShownName(path) << "\n";
  context.out << (written.size() == 1 ? "A drawing with sample words, not your window. This theme has one mode only.\n" : "Drawings with sample words, not your window.\n");
  // What failed comes first.
  for (const bool failed : {true, false}) {
    for (const Json& check : checks->items()) {
      if (failing(check) != failed) continue;
      context.out << (failed ? "failed  " : "passed  ") << Cell(Member(check, "name")) << " " << Cell(Member(check, "ratio")) << ", needs " << Cell(Member(check, "needed")) << " ("
                  << Cell(Member(check, "mode")) << ")\n";
    }
  }
  if (passed) {
    context.out << "Every contrast check passed.\n";
  } else {
    context.out << bad << " of " << checks->items().size() << " contrast checks failed. The theme can be chosen all the same.\n";
  }
  if (warnings && warnings->is_array()) {
    for (const Json& warning : warnings->items()) {
      if (warning.is_string()) context.err << "warning: " << fs::ShownName(warning.as_string()) << "\n";
    }
  }
  if (const std::string more = Member(call.data, "moreWarnings"); !more.empty()) context.err << more << " more warnings are not shown.\n";
  return passed ? kExitOk : kExitProblem;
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
