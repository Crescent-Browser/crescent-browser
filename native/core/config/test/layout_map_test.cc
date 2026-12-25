// Copyright 2026 Crescent Authors. MIT License.
// Tests for layout.toml and a widget's output (layout_map.h): the entry's keys and limits (each table is checked on its own while the others apply), the two slots, anything
// that is not a widget, the order, `hidden`, local/layout.toml laid over the shared file, the `programs` items, both forms a program may print and hostile output, the places
// layout.toml is registered, and that the shipped default parses, declares nothing and shows good examples.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/entry_id.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/migrations.h"
#include "native/core/config/places.h"
#include "native/core/config/program_rules.h"
#include "native/core/config/program_status.h"
#include "native/core/config/reset.h"
#include "native/core/config/safe_mode.h"
#include "native/core/config/templates.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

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

Value ParseOrDie(const std::string& text) {
  ParseResult result = Parse(text);
  if (!result.ok) {
    std::fprintf(stderr, "test document does not parse: %s\n", result.error.message.c_str());
    ++g_failures;
  }
  return result.value;
}

const std::vector<std::string> kRuns = {"user.board", "crescent.web_search"};
const std::vector<std::string> kWaits = {"user.jira"};

LayoutResolved Resolve(const std::string& text, const CommandContext* context = nullptr) { return ResolveLayout(ParseOrDie(text), kRuns, kWaits, context); }

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += (out.empty() ? "" : " | ") + line;
  return out;
}

std::string Ids(const LayoutResolved& r) {
  std::string out;
  for (const WidgetEntry& widget : r.widgets) out += (out.empty() ? "" : " ") + widget.id;
  return out;
}

// The table [widget.x] with these lines.
std::string Table(const std::string& lines) { return "[widget.x]\n" + lines; }
const std::string kSlot = "slot = \"sidebar.top\"\n";
const std::string kExec = "exec = [\"scripts/prs\"]\n";
const std::string kGood = kSlot + kExec;

std::string Widget(const std::string& id, const std::string& slot = "sidebar.top", const std::string& more = "") {
  return "[widget." + id + "]\nslot = \"" + slot + "\"\nexec = [\"scripts/prs\"]\n" + more;
}

// One table, which must be refused with exactly this one warning and leave no widget.
void Refused(const std::string& lines, const std::string& warning, const std::string& what) {
  const LayoutResolved r = Resolve(Table(lines));
  Check(r.widgets.empty() && r.hides.empty(), what + ": nothing is kept (" + Ids(r) + ")");
  Check(r.warnings.size() == 1 && r.warnings[0] == "widget.x: " + warning, what + ": warning is \"" + Joined(r.warnings) + "\", want \"widget.x: " + warning + "\"");
}

// A table that reads cleanly with no warning.
WidgetEntry Clean(const std::string& lines, const std::string& what) {
  const LayoutResolved r = Resolve(Table(lines));
  Check(r.warnings.empty(), what + ": no warning, got \"" + Joined(r.warnings) + "\"");
  Check(r.widgets.size() == 1, what + ": one widget, got " + std::to_string(r.widgets.size()));
  return r.widgets.empty() ? WidgetEntry() : r.widgets[0];
}

void Entry() {
  g_section = "entry";
  const WidgetEntry full = Clean("slot = \"sidebar.bottom\"\ntitle = \"  Pull requests  \"\nexec = [\" scripts/open-prs \", \" two words \"]\ninterval = \"10m\"\n"
                                 "on_click = \" https://github.com/pulls \"\norder = -3\nhidden = false\n",
                                 "every key");
  CheckEq(full.id, "x", "the id is the table's name");
  Check(full.slot == WidgetSlot::kSidebarBottom, "the slot");
  CheckEq(full.title, "Pull requests", "the title, trimmed");
  Check(full.argv == std::vector<std::string>{"scripts/open-prs", " two words "}, "the program is trimmed and an argument is as written");
  Check(full.interval_seconds == 600, "10m");
  Check(full.click == WidgetClick::kAddress && full.on_click == "https://github.com/pulls", "an address, trimmed");
  Check(full.order == -3 && !full.hidden && !full.inert && !full.local_only, "order, and not hidden");

  const WidgetEntry least = Clean(kGood, "only what is needed");
  Check(least.title.empty() && least.click == WidgetClick::kNone && least.on_click.empty() && least.order == 0 && !least.hidden, "the rest is left out");
  Check(least.interval_seconds == 300 && kDefaultWidgetIntervalSeconds == 300, "the default interval is 5m");

  Check(Resolve("").widgets.empty() && Resolve("").warnings.empty(), "an empty file declares nothing");
  Check(Resolve("[widget]\n").widgets.empty() && Resolve("[widget]\n").warnings.empty(), "an empty widget table too");
  Check(ResolveLayout(Value::MakeArray(), kRuns).widgets.empty(), "a value that is no table is nothing");

  // Without the providers' ids, and without any entry.
  const LayoutResolved alone = ResolveLayout(ParseOrDie(Table(kGood + "on_click = \"user.board\"\n")), {});
  Check(alone.widgets.empty() && alone.warnings.size() == 1, "an entry that commands.jsonc does not have is not a command");
}

void Slots() {
  g_section = "slots";
  Check(Clean("slot = \"sidebar.top\"\n" + kExec, "top").slot == WidgetSlot::kSidebarTop, "sidebar.top");
  Check(Clean("slot = \"sidebar.bottom\"\n" + kExec, "bottom").slot == WidgetSlot::kSidebarBottom, "sidebar.bottom");
  CheckEq(WidgetSlotName(WidgetSlot::kSidebarTop), "sidebar.top", "the name of the top slot");
  CheckEq(WidgetSlotName(WidgetSlot::kSidebarBottom), "sidebar.bottom", "the name of the bottom slot");
  Refused(kExec, "needs a slot: slot = \"sidebar.top\" or \"sidebar.bottom\"", "no slot");
  for (const char* wrong : {"\"sidebar\"", "\"sidebar.left\"", "\"Sidebar.top\"", "\" sidebar.top\"", "\"\"", "1", "true", "[\"sidebar.top\"]"}) {
    Refused("slot = " + std::string(wrong) + "\n" + kExec, "slot must be \"sidebar.top\" or \"sidebar.bottom\"", std::string("slot = ") + wrong);
  }
}

void OnlyWidgets() {
  g_section = "only widgets";
  const std::string only = ": layout.toml only declares widgets and panels";
  CheckEq(kLayoutOnlyWidgets, "layout.toml only declares widgets and panels", "the sentence");
  const LayoutResolved r = Resolve("title = \"x\"\n[sidebar]\nwidth = 3\n" + Widget("a") + "[[rule]]\nx = 1\n");
  CheckEq(Ids(r), "a", "the widget still applies");
  CheckEq(Joined(r.warnings), "title" + only + " | sidebar" + only + " | rule" + only, "each other thing at the top is refused");
  // The other shape of the brief: [[sidebar.widget]] is not read.
  const LayoutResolved arrays = Resolve("[[sidebar.widget]]\nexec = [\"scripts/a\"]\n");
  Check(arrays.widgets.empty() && arrays.warnings.size() == 1 && arrays.warnings[0] == "sidebar" + only, "[[sidebar.widget]] is refused");
  for (const char* wrong : {"widget = 1\n", "widget = \"prs\"\n", "[[widget]]\nslot = \"sidebar.top\"\n"}) {
    const LayoutResolved not_table = Resolve(wrong);
    Check(not_table.widgets.empty(), std::string(wrong) + ": nothing");
    CheckEq(Joined(not_table.warnings), "widget must be a table of widgets, such as [widget.prs]", wrong);
  }
  CheckEq(Joined(Resolve("[widget]\nslot = \"sidebar.top\"\n").warnings), "widget.slot: must be a table, such as [widget.slot]", "a key straight under [widget]");
  CheckEq(Joined(Resolve("\"a\\u001bb\" = 1\n").warnings), "a b" + only, "a key with a control character is shown without it");
}

void Keys() {
  g_section = "keys";
  const std::string use = "; use slot, title, exec, source, interval, secrets, on_click, order and hidden";
  Refused(kGood + "colour = 1\n", "unknown key \"colour\"" + use, "an unknown key");
  Refused(kGood + "every = \"5m\"\n", "unknown key \"every\"" + use, "a Live Folder's word");
  Refused(kGood + "run = [\"scripts/a\"]\n", "unknown key \"run\"" + use, "run is not exec");
  Check(Clean(kGood + "secrets = [\"A\", \"B\", \"A\"]\n", "secrets").secrets == std::vector<std::string>({"A", "B"}), "the names a widget's program gets, each once");
  Refused(kGood + "secrets = \"A\"\n", "secrets must be a list of 1 to 16 names in quotes, such as [\"API_TOKEN\"]", "a name that is no list");
  Refused("slot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/timer\"\nsecrets = [\"A\"]\n", "a widget with source takes no secrets; the mod fills it and its manifest says what a click does", "a mod gets no secret");
  for (const char* wrong : {"Bad = 1", "name = \"x\""}) Check(Resolve(Table(kGood + wrong + "\n")).widgets.empty(), std::string("the whole table is ignored: ") + wrong);

  g_section = "ids";
  const std::string longest(48, 'a');
  CheckEq(Ids(Resolve(Widget(longest) + Widget("9-_"))), longest + " 9-_", "48 bytes, and a digit first");
  const std::string rule = "an id has a-z, 0-9, _ and - only, starts with a letter or a digit, and is at most 48 bytes";
  for (const std::string& wrong : {std::string(49, 'a'), std::string("A"), std::string("_a"), std::string("-a")}) {
    const LayoutResolved r = Resolve(Widget(wrong) + Widget("ok"));
    CheckEq(Ids(r), "ok", wrong + " is ignored alone");
    Check(r.warnings.size() == 1 && r.warnings[0].ends_with(": " + rule), wrong + ": " + Joined(r.warnings));
  }
  CheckEq(Joined(Resolve("widget.x = 1\n").warnings), "widget.x: must be a table, such as [widget.x]", "not a table");

  g_section = "title";
  Refused(kGood + "title = 1\n", "title must be text in quotes", "a number");
  Refused(kGood + "title = \"  \"\n", "title is empty", "blank");
  const std::string at_limit(200, 't');
  CheckEq(Clean(kGood + "title = \"" + at_limit + "\"\n", "200 bytes").title, at_limit, "200 bytes is kept");
  Check(Clean(kGood + "title = \" " + at_limit + " \"\n", "200 bytes and spaces").title == at_limit, "the limit is on the trimmed text");
  Refused(kGood + "title = \"" + at_limit + "t\"\n", "title is longer than 200 bytes", "201 bytes");
  for (const char* control : {"a\\nb", "a\\tb", "a\\u0000b", "a\\u0085b", "a\\u2028b", "a\\u202eb"}) {
    Refused(kGood + "title = \"" + control + "\"\n", "title has a line break or another control character", control);
  }

  g_section = "order";
  Refused(kGood + "order = \"1\"\n", "order must be a whole number, without quotes", "text");
  Refused(kGood + "order = 1.5\n", "order must be a whole number, without quotes", "a fraction");

  g_section = "hidden";
  Refused(kGood + "hidden = \"yes\"\n", "hidden must be true or false, without quotes", "text");
  Refused(kGood + "hidden = 1\n", "hidden must be true or false, without quotes", "a number");
  Refused("hidden = \"yes\"\n", "hidden must be true or false, without quotes", "text alone");
}

void Exec() {
  g_section = "exec";
  Refused(kSlot, "needs exec, the program to run: exec = [\"scripts/open-prs\"]", "no exec");
  Refused(kSlot + "exec = \"scripts/a\"\n", "exec must be a list of arguments in quotes, such as [\"scripts/open-prs\"]", "not a list");
  Refused(kSlot + "exec = []\n", "exec needs a program", "empty");
  Refused(kSlot + "exec = [\"scripts/a\", 1]\n", "exec must be a list of arguments in quotes", "a number in it");
  Refused(kSlot + "exec = [\"gh\"]\n", kBareProgramMessage, "a bare name is never looked up");
  Refused(kSlot + "exec = [\"/a/../b\"]\n", "a path cannot contain ..", "..");
  for (const char* placeholder : {"{url}", "{query}", "{title}", "{date}", "{path:tools}", "{home}"}) {
    Refused(kSlot + "exec = [\"scripts/a\", \"" + placeholder + "\"]\n", std::string(placeholder) + " is not a placeholder here; the arguments of exec are plain text", placeholder);
  }
  Refused(kSlot + "exec = [\"scripts/a\", \"{nope}\"]\n", "{nope} is not a placeholder", "a name that is none");
  Refused(kSlot + "exec = [\"{home}/a\"]\n", kArgv0PlaceholderMessage, "a folder word for the program");
  Refused(kSlot + "exec = [\"/opt/{path:tools}\"]\n", kArgv0PlaceholderMessage, "a place after the start");

  Check(Clean(kSlot + "exec = [\"/usr/local/bin/df\", \"-h\"]\n", "a full path").local_only, "a full path works on this computer only");
  Check(!Clean(kSlot + "exec = [\"~/bin/df\"]\n", "~/").local_only && !Clean(kGood, "scripts/").local_only, "~/ and scripts/ do not");

  const WidgetEntry place = Clean(kSlot + "exec = [\"{path:tools}/run\"]\n", "a place this file check does not know");
  Check(place.inert && place.inert_code == kInertNoPath, "inert until this computer has it");
  CheckEq(place.status, "choose a folder for `tools` on this computer", "and says so");
  CommandContext context;
  context.check_places = true;
  const LayoutResolved checked = Resolve(Table(kSlot + "exec = [\"{path:tools}/run\"]\n"), &context);
  CheckEq(Joined(checked.warnings), "widget.x: choose a folder for `tools` on this computer", "crescent config check says it");
  Check(checked.widgets.size() == 1, "and the widget is kept");
  context.paths = {{"tools", "/opt/tools"}};
  const LayoutResolved known = Resolve(Table(kSlot + "exec = [\"{path:tools}/run\"]\n"), &context);
  Check(known.warnings.empty() && known.widgets.size() == 1 && !known.widgets[0].inert, "a known place");

  std::string args = "\"scripts/a\"";
  for (int i = 1; i < 32; ++i) args += ", \"x\"";
  Check(Clean(kSlot + "exec = [" + args + "]\n", "32 arguments").argv.size() == 32, "32 arguments");
  Refused(kSlot + "exec = [" + args + ", \"x\"]\n", "has 33 arguments; at most 32 are allowed", "33");
  Check(Clean(kSlot + "exec = [\"scripts/a\", \"" + std::string(4096, 'x') + "\"]\n", "4096 bytes").argv.size() == 2, "4096 bytes");
  Refused(kSlot + "exec = [\"scripts/a\", \"" + std::string(4097, 'x') + "\"]\n", "an argument is longer than 4096 bytes", "4097");

  // No program can be handed a NUL: the declaration is refused rather than every run.
  const std::string nul = "exec has a NUL character, which no program can be given";
  Refused(kSlot + "exec = [\"scripts/a\", \"x\\u0000y\"]\n", nul, "a NUL in an argument");
  Refused(kSlot + "exec = [\"scripts/a\\u0000b\"]\n", nul, "a NUL in the program");
}

void Interval() {
  g_section = "interval";
  const auto seconds = [](const std::string& text) { return Clean(kGood + "interval = \"" + text + "\"\n", text).interval_seconds; };
  Check(seconds("30s") == 30, "30s is the shortest");
  Check(seconds("24h") == 86400, "24h is the longest");
  Check(seconds("1d") == 86400 && seconds("5m") == 300 && seconds(" 1h ") == 3600, "other units");
  for (const char* wrong : {"29s", "0s", "86401s", "25h", "2d", "1w"}) Refused(kGood + "interval = \"" + wrong + "\"\n", "interval must be from 30s to 24h", wrong);
  const std::string form = "interval must be a length of time in quotes, such as \"30s\" or \"5m\" (s, m, h, d or w after a whole number)";
  for (const char* wrong : {"\"5\"", "\"m\"", "\"1.5h\"", "\"-5m\"", "\"5 min\"", "\"\"", "300", "true"}) {
    Refused(kGood + "interval = " + wrong + "\n", form, wrong);
  }
}

void OnClick() {
  g_section = "on_click";
  const auto click = [](const std::string& text) { return Clean(kGood + "on_click = \"" + text + "\"\n", text); };
  for (const char* address : {"https://github.com/pulls", "http://localhost:8080/a?b=c#d", "HTTPS://Example.com"}) {
    const WidgetEntry entry = click(address);
    Check(entry.click == WidgetClick::kAddress && entry.on_click == address, address);
  }
  for (const char* command : {"downloads.open", "tab.new"}) {
    const WidgetEntry entry = click(command);
    Check(entry.click == WidgetClick::kCommand && entry.on_click == command, std::string("a command of the registry: ") + command);
  }
  for (const char* entry_id : {"user.board", "crescent.web_search"}) {
    const WidgetEntry entry = click(entry_id);
    Check(entry.click == WidgetClick::kCommand && entry.on_click == entry_id, std::string("an entry of commands.jsonc: ") + entry_id);
  }
  CheckEq(click(" user.board ").on_click, "user.board", "trimmed");

  const std::string address = "on_click must be an http or https address with a host, a port up to 65535 if any, at most 2048 bytes, and no space, user name or password";
  const std::string longest = "https://a.com/" + std::string(2048 - 14, 'x');
  CheckEq(click(longest).on_click, longest, "2048 bytes");
  for (const std::string& wrong : {longest + "x", std::string("file:///etc/passwd"), std::string("javascript:alert(1)"), std::string("mailto:a@b.com"), std::string("chrome://settings"),
                                   std::string("https://"), std::string("https://me:pw@a.com/"), std::string("https://a.com/a b"), std::string("https://a.com/\\u202e")}) {
    Refused(kGood + "on_click = \"" + wrong + "\"\n", address, wrong.substr(0, 40));
  }
  for (const char* wrong : {"https://:443/", "http://:80", "https://a.com:65536/", "https://a.com:x/", "https://[::1/", "https://[]/", "https://a]b.com/"}) {
    Refused(kGood + "on_click = \"" + wrong + "\"\n", address, wrong);
  }
  for (const char* good : {"https://a.com:65535/", "https://[::1]:8080/a", "https://a.com:/"}) CheckEq(click(good).on_click, good, "a host and a port");
  // The site is a real one: an IPv6 address that reads as one, a name in ASCII, or an IPv4 address. Each of these passes the check provider rows make.
  const std::string host =
      "on_click's host must be a name in ASCII letters, digits, -, _ and . (another script is written in its xn-- form) that does not end in a number, "
      "an IPv4 address, or an IPv6 address in brackets";
  for (const char* wrong : {"https://[:::]/", "https://[:]/", "https://[1::2::3]/", "https://[1:2:3:4:5:6:7]/", "https://[1:2:3:4:5:6:7:8:9]/",
                            "https://[1:2:3:4::5:6:7:8]/", "https://[12345::]/", "https://[1:2:3:4:5:6:7:]/", "https://[::1.2.3]/", "https://[::1.2.3.256]/",
                            "https://[::01.2.3.4]/", "https://[1.2.3.4::]/", "https://a..com/", "https://.a.com/", "https://./", "https://a%41.com/",
                            "https://a,b.com/",
                            // A name beyond ASCII, and a fullwidth solidus, which a browser reads as the / that ends the site.
                            "https://m\xC3\xBCnchen.de/", "https://exa\xEF\xBC\x8Fmple.test/",
                            // Ending in a number, and no IPv4 address.
                            "https://a.1/", "https://a.0x1/", "https://a.0x/", "https://a.0XfF./", "https://1.2.3.09/", "https://example.123/",
                            "https://999.1.1.1/", "https://1.2.3.4.5/", "https://256.1/", "https://1.2.65536/", "https://4294967296/", "https://0x100000000/",
                            "https://1.256.1.1/", "https://1.2.3.4.0/",
                            "https://18446744073709551616/"}) {
    Refused(kGood + "on_click = \"" + wrong + "\"\n", host, wrong);
  }
  for (const char* good : {"https://[::]/", "https://[::ffff:192.0.2.1]/", "https://[2001:db8::1]:443/", "https://[1:2:3:4:5:6:7:8]/", "https://[1:2:3:4:5:6:7::]/",
                           "https://[1:2:3:4:5:6:192.0.2.1]/", "https://a.com./", "https://xn--mnchen-3ya.de/", "https://A-1.Example/", "https://127.0.0.1:8080/",
                           "https://127.1/", "https://0x7f.1/", "https://017700000001/", "https://4294967295/", "https://1.2.65535/",
                           // Not ending in a number: a name.
                           "https://example.0xray/", "https://1.example/", "https://example.1a/", "https://a_b.internal/", "https://_srv.example/", "https://1a.example/", "https://cafe.de/", "http://localhost"}) {
    CheckEq(click(good).on_click, good, "a real site");
  }
  for (const char* braces : {"https://a.com/?q={query}", "https://a.com/}", "https://a.com/{x"}) {
    Refused(kGood + "on_click = \"" + braces + "\"\n", "on_click takes no placeholders; write a brace in an address as %7B or %7D", braces);
  }
  Refused(kGood + "on_click = \"user.nothing\"\n", "on_click names \"user.nothing\", which is not a command or an entry of commands.jsonc", "an entry that is not there");
  Refused(kGood + "on_click = \"github.com\"\n", "on_click names \"github.com\", which is not a command or an entry of commands.jsonc", "an address with no scheme");
  Refused(kGood + "on_click = \"  \"\n", "on_click is empty", "blank");
  Refused(kGood + "on_click = 1\n", "on_click must be text in quotes: a web address, or the id of a command or of an entry of commands.jsonc", "a number");

  // A provider runs only after its alias: the widget stays, with no click.
  const LayoutResolved provider = Resolve(Table(kGood + "on_click = \"user.jira\"\n"));
  Check(provider.widgets.size() == 1 && provider.widgets[0].click == WidgetClick::kNone && provider.widgets[0].on_click.empty(), "kept with no click");
  CheckEq(Joined(provider.warnings), "widget.x: on_click names user.jira, which is a provider; it runs only after its alias in the command bar, so a click does nothing",
          "and says so");
}

void Order() {
  g_section = "order";
  const LayoutResolved r = Resolve(Widget("c", "sidebar.top", "order = 5\n") + Widget("a") + Widget("d", "sidebar.bottom", "order = 5\n") +
                                   Widget("b", "sidebar.bottom", "order = -1\n") + Widget("e"));
  CheckEq(Ids(r), "b a e c d", "lower first, then the file's order, both slots together");
  Check(r.Find("c") != nullptr && r.Find("c")->order == 5 && r.Find("z") == nullptr, "Find");
}

void Hidden() {
  g_section = "hidden";
  const WidgetEntry hidden = Clean(kGood + "hidden = true\n", "a whole widget that is hidden");
  Check(hidden.hidden, "it is kept, hidden");
  const LayoutResolved alone = Resolve("[widget.a]\nhidden = true\n" + Widget("b") + "[widget.c]\nhidden = true\n");
  Check(alone.warnings.empty(), "a table with only hidden = true is no mistake: " + Joined(alone.warnings));
  CheckEq(Ids(alone), "b", "and is no widget");
  Check(alone.hides == std::vector<std::string>{"a", "c"}, "it hides that id");
  Refused("hidden = false\n", "needs a slot: slot = \"sidebar.top\" or \"sidebar.bottom\"", "hidden = false alone is a widget with nothing in it");
  Refused("hidden = true\ntitle = \"x\"\n", "needs a slot: slot = \"sidebar.top\" or \"sidebar.bottom\"", "with another key it is a widget");
}

void Limits() {
  g_section = "limits";
  Check(kMaxWidgets == 12 && kMaxWidgetsPerSlot == 6, "12 widgets, 6 per slot");
  std::string six;
  for (int i = 0; i < 6; ++i) six += Widget("t" + std::to_string(i));
  const LayoutResolved full_top = Resolve(six);
  Check(full_top.widgets.size() == 6 && full_top.warnings.empty(), "six in a slot");
  const LayoutResolved seventh = Resolve(six + Widget("t6") + Widget("b0", "sidebar.bottom"));
  CheckEq(Ids(seventh), "t0 t1 t2 t3 t4 t5 b0", "the seventh of a slot is left out, and the other slot still takes one");
  CheckEq(Joined(seventh.warnings), "widget.t6: sidebar.top takes at most 6 widgets; this one is ignored", "and says so");
  std::string bottom;
  for (int i = 0; i < 7; ++i) bottom += Widget("b" + std::to_string(i), "sidebar.bottom");
  CheckEq(Joined(Resolve(bottom).warnings), "widget.b6: sidebar.bottom takes at most 6 widgets; this one is ignored", "the bottom slot too");

  std::string twelve = six;
  for (int i = 0; i < 6; ++i) twelve += Widget("b" + std::to_string(i), "sidebar.bottom");
  const LayoutResolved full = Resolve(twelve);
  Check(full.widgets.size() == 12 && full.warnings.empty(), "twelve");
  const LayoutResolved thirteenth = Resolve(twelve + Widget("z", "sidebar.bottom"));
  Check(thirteenth.widgets.size() == 12 && thirteenth.Find("z") == nullptr, "the thirteenth is left out");
  CheckEq(Joined(thirteenth.warnings), "widget.z: at most 12 widgets are used; this one is ignored", "and says so");

  // The limit counts tables that read cleanly, in the file's order, whatever their `order`.
  const LayoutResolved counted = Resolve(Widget("bad", "nowhere") + "[widget.gone]\nhidden = true\n" + six + Widget("first", "sidebar.top", "order = -100\n"));
  Check(counted.widgets.size() == 6 && counted.Find("first") == nullptr, "a refused table and a hide take no place, and `order` does not move a widget in");
  // A hidden widget is still a declared one.
  std::string hidden_six;
  for (int i = 0; i < 6; ++i) hidden_six += Widget("h" + std::to_string(i), "sidebar.top", "hidden = true\n");
  Check(Resolve(hidden_six + Widget("z")).Find("z") == nullptr, "a hidden widget counts");

  std::string many;
  for (int i = 0; i < 20; ++i) many += "[widget.w" + std::to_string(i) + "]\n";
  const LayoutResolved twenty = Resolve(many);
  Check(twenty.warnings.size() == 20 && twenty.more_warnings == 0, "20 warnings are listed");
  const LayoutResolved more = Resolve(many + "[widget.w20]\n[widget.w21]\n");
  Check(more.warnings.size() == 20 && more.more_warnings == 2, "and the rest counted");
}

void Local() {
  g_section = "local";
  const Value shared = ParseOrDie(Widget("a", "sidebar.top", "title = \"A\"\n") + Widget("b") + Widget("c"));
  const Value local = ParseOrDie(Widget("a", "sidebar.bottom") + "[widget.b]\nhidden = true\n" + Widget("d", "sidebar.top", "order = -1\n"));
  const CombinedLayout two = CombineLayoutFiles(shared, local, kRuns, kWaits);
  CheckEq(Ids(two.resolved), "d c a", "a local table replaces the shared one as a whole, and local ones come after");
  Check(two.resolved.Find("a")->title.empty() && two.resolved.Find("a")->slot == WidgetSlot::kSidebarBottom, "not merged field by field");
  Check(two.resolved.hides == std::vector<std::string>{"b"}, "a local hide takes a shared widget away");
  Check(two.shared.warnings.empty() && two.local.warnings.empty(), "no warnings: " + Joined(two.shared.warnings) + Joined(two.local.warnings));
  Check(two.resolved.warnings.empty(), "nor in the effective layout");
  CheckEq(two.resolved.Find("d")->file, "local/layout.toml", "a widget of the local file says so");
  CheckEq(two.resolved.Find("a")->file, "local/layout.toml", "one it replaces too");
  CheckEq(two.resolved.Find("c")->file, "layout.toml", "and a shared one its own");
  CheckEq(Resolve(Widget("a")).widgets[0].file, "layout.toml", "one file alone is layout.toml");
  CheckEq(kLocalLayoutFileName, LocalFileName(kLayoutFileName), "the local file's name");

  // A local hide makes room for a widget the shared file alone leaves out: what is wrong with its click is still said.
  std::string crowded;
  for (int i = 0; i < 6; ++i) crowded += Widget("s" + std::to_string(i));
  crowded += Widget("s6", "sidebar.top", "on_click = \"user.jira\"\n");
  const CombinedLayout room = CombineLayoutFiles(ParseOrDie(crowded), ParseOrDie("[widget.s0]\nhidden = true\n"), kRuns, kWaits);
  Check(room.resolved.Find("s6") != nullptr, "the seventh fits");
  CheckEq(Joined(room.shared.warnings), "widget.s6: on_click names user.jira, which is a provider; it runs only after its alias in the command bar, so a click does nothing",
          "and its file says what its click does");

  // Each file says what is wrong with itself; a shared table that is replaced still says its own.
  const CombinedLayout wrong = CombineLayoutFiles(ParseOrDie("x = 1\n[widget.a]\nslot = 1\n" + Widget("c", "sidebar.top", "on_click = \"user.jira\"\n")),
                                                  ParseOrDie("y = 1\n" + Widget("a") + "[widget.z]\n"), kRuns, kWaits);
  CheckEq(Joined(wrong.shared.warnings),
          "x: layout.toml only declares widgets and panels | widget.a: slot must be \"sidebar.top\" or \"sidebar.bottom\" | widget.c: on_click names user.jira, which is a provider; it runs "
          "only after its alias in the command bar, so a click does nothing",
          "the shared file's");
  CheckEq(Joined(wrong.local.warnings), "y: layout.toml only declares widgets and panels | widget.z: needs a slot: slot = \"sidebar.top\" or \"sidebar.bottom\"", "the local file's");

  // The limits are judged on the two together, and said by the file that holds the widget that is left out.
  std::string five;
  for (int i = 0; i < 5; ++i) five += Widget("s" + std::to_string(i));
  const CombinedLayout over = CombineLayoutFiles(ParseOrDie(five), ParseOrDie(Widget("l0") + Widget("l1")), kRuns);
  CheckEq(Ids(over.resolved), "s0 s1 s2 s3 s4 l0", "the seventh of the two files");
  Check(over.shared.warnings.empty(), "the shared file is told nothing");
  CheckEq(Joined(over.local.warnings), "widget.l1: sidebar.top takes at most 6 widgets; this one is ignored", "the local file is");
  // A shared widget that is past the limit of its own file and replaced or hidden by the local file is not said to be left out.
  const std::string seven = five + Widget("s5") + Widget("s6");
  const CombinedLayout undone = CombineLayoutFiles(ParseOrDie(seven), ParseOrDie("[widget.s0]\nhidden = true\n"), kRuns);
  Check(undone.shared.warnings.empty() && undone.resolved.widgets.size() == 6, "the limit is the effective layout's: " + Joined(undone.shared.warnings));
  const CombinedLayout still = CombineLayoutFiles(ParseOrDie(seven), ParseOrDie(""), kRuns);
  CheckEq(Joined(still.shared.warnings), "widget.s6: sidebar.top takes at most 6 widgets; this one is ignored", "and the shared file is told its own");
}

void Programs() {
  g_section = "programs";
  const LayoutResolved r = Resolve(Widget("b", "sidebar.bottom") + "[widget.a]\nslot = \"sidebar.top\"\nexec = [\"{path:tools}/run\", \"-h\"]\norder = -1\nhidden = true\n"
                                   "[widget.none]\nhidden = true\n");
  const std::vector<ProgramEntry> programs = LayoutProgramEntries(r, "", {{"b", "/config/scripts/prs"}, {"gone", "/x"}});
  Check(programs.size() == 2, "one for each widget, none for a hide");
  if (programs.size() != 2) return;
  Check(programs[0].kind == "widget" && programs[0].id == "a" && programs[0].file == "layout.toml" && programs[0].program == "{path:tools}/run", "the first, a hidden one");
  Check(programs[1].id == "b" && programs[1].program == "scripts/prs", "the second");
  CheckEq(programs[0].skipped, "the widget is hidden", "a hidden widget runs nothing");
  CheckEq(programs[1].skipped, "", "the other runs");
  Check(programs[0].resolved.empty() && programs[1].resolved == "/config/scripts/prs" && !programs[1].last_run, "with the path the runner found");
  const std::vector<ProgramEntry> off = LayoutProgramEntries(r, "Turn on Run my programs in Settings > Advanced", {});
  CheckEq(off.at(1).skipped, "Turn on Run my programs in Settings > Advanced", "with the switch off each says so");
  CheckEq(off.at(0).skipped, "the widget is hidden", "but a hidden one says that it is hidden");
  // One that waits for a place of this computer says which.
  const LayoutResolved waits = Resolve("[widget.a]\nslot = \"sidebar.top\"\nexec = [\"{path:tools}/run\"]\n");
  Check(waits.widgets.size() == 1 && waits.widgets[0].inert && !waits.widgets[0].status.empty(), "the place is not known");
  const std::vector<ProgramEntry> waiting = LayoutProgramEntries(waits, "off", {});
  Check(waiting.size() == 1 && waiting[0].skipped == waits.widgets[0].status, "and that is the reason, also with the switch off");
  const CombinedLayout mine = CombineLayoutFiles(ParseOrDie(Widget("a")), ParseOrDie(Widget("z")), kRuns);
  const std::vector<ProgramEntry> both = LayoutProgramEntries(mine.resolved, "", {});
  Check(both.size() == 2 && both[0].file == "layout.toml" && both[1].file == "local/layout.toml", "each widget is listed with the file that declared it");
  CheckEq(BuildProgramsJson({programs[1]}), "[\n    {\"kind\": \"widget\", \"id\": \"b\", \"file\": \"layout.toml\", \"program\": \"scripts/prs\"}\n  ]",
          "as config-status.json writes it");
}

std::string Panels(const LayoutResolved& r) {
  std::string out;
  for (const PanelEntry& panel : r.panels) {
    out += (out.empty() ? "" : " ") + panel.id + "=" + panel.mod + "," + (panel.side == PanelSide::kLeft ? "l" : panel.side == PanelSide::kRight ? "r" : "-") + "," +
           std::to_string(panel.width) + (panel.open_at_start ? ",open" : "");
  }
  return out;
}

// The table [panel.p] with these lines, which must be refused with exactly this warning.
void NoPanel(const std::string& lines, const std::string& warning) {
  const LayoutResolved r = Resolve("[panel.p]\n" + lines);
  Check(r.panels.empty(), "nothing is kept: " + lines);
  CheckEq(Joined(r.warnings), "panel.p: " + warning, lines);
}

const std::string kMod = "mod = \"alex.timer\"\n";

void PanelTables() {
  g_section = "panels";
  const LayoutResolved plain = Resolve("[panel.alex-timer]\n" + kMod);
  Check(plain.warnings.empty() && plain.widgets.empty(), "only the mod is needed: " + Joined(plain.warnings));
  CheckEq(Panels(plain), "alex-timer=alex.timer,-,0", "and the rest is unset");
  const LayoutResolved all = Resolve("[panel.a]\n" + kMod + "side = \"left\"\nwidth = 360\nopen_at_start = true\n[panel.b]\nmod = \"alex.notes\"\nside = \"right\"\nwidth = 1200\n");
  Check(all.warnings.empty(), Joined(all.warnings));
  CheckEq(Panels(all), "a=alex.timer,l,360,open b=alex.notes,r,1200", "every key, at both limits");
  Check(all.FindPanelOfMod("alex.notes") == &all.panels[1] && all.FindPanelOfMod("alex.other") == nullptr, "found by the mod");

  NoPanel("side = \"left\"\n", "needs mod, the id of the mod whose panel this is: mod = \"alex.pomodoro\"");
  NoPanel("mod = \"timer\"\n", "needs mod, the id of the mod whose panel this is: mod = \"alex.pomodoro\"");
  NoPanel("mod = 3\n", "needs mod, the id of the mod whose panel this is: mod = \"alex.pomodoro\"");
  NoPanel(kMod + "side = \"top\"\n", "side must be \"left\" or \"right\"");
  NoPanel(kMod + "width = 359\n", "width must be a whole number from 360 to 1200, without quotes");
  NoPanel(kMod + "width = 1201\n", "width must be a whole number from 360 to 1200, without quotes");
  NoPanel(kMod + "width = \"400\"\n", "width must be a whole number from 360 to 1200, without quotes");
  NoPanel(kMod + "open_at_start = \"yes\"\n", "open_at_start must be true or false, without quotes");
  NoPanel(kMod + "widht = 400\n", "unknown key \"widht\"; use mod, side, width, open_at_start and key");

  const LayoutResolved key = Resolve("[panel.p]\n" + kMod + "key = \"Mod+Shift+P\"\n");
  CheckEq(Panels(key), "p=alex.timer,-,0", "a key is taken");
  CheckEq(Joined(key.warnings), "panel.p: key is not used; bind mods.panel.alex.timer in keybindings.toml", "and said not to act");

  const LayoutResolved twice = Resolve("[panel.a]\n" + kMod + "[panel.b]\n" + kMod + "width = 500\n");
  CheckEq(Panels(twice), "a=alex.timer,-,0", "one table a mod: the first");
  CheckEq(Joined(twice.warnings), "panel.b: another table already places the panel of alex.timer; this one is ignored", "");
  std::string many;
  for (int i = 0; i <= 12; ++i) many += "[panel.p" + std::to_string(i) + "]\nmod = \"alex.m" + std::to_string(i) + "\"\n";
  const LayoutResolved full = Resolve(many);
  Check(full.panels.size() == 12, "at most twelve");
  CheckEq(Joined(full.warnings), "panel.p12: at most 12 panels are used; this one is ignored", "");
  CheckEq(Joined(Resolve("panel = 1\n").warnings), "panel must be a table of panels, such as [panel.notes]", "");

  // local/layout.toml replaces a table by its name, and each file says what is wrong with itself.
  const CombinedLayout both = CombineLayoutFiles(ParseOrDie("[panel.a]\n" + kMod + "width = 500\n[panel.c]\nmod = \"alex.c\"\n" + Widget("w")),
                                                 ParseOrDie("[panel.a]\n" + kMod + "side = \"left\"\n[panel.d]\nmod = \"alex.c\"\n"), kRuns);
  CheckEq(Panels(both.resolved), "c=alex.c,-,0 a=alex.timer,l,0", "the local table as a whole, after the shared ones that remain");
  CheckEq(Ids(both.resolved), "w", "the widgets are as before");
  Check(both.resolved.panels.size() == 2 && both.resolved.panels[0].file == "layout.toml" && both.resolved.panels[1].file == "local/layout.toml", "the file of each");
  Check(both.shared.warnings.empty(), "the shared file is told nothing: " + Joined(both.shared.warnings));
  CheckEq(Joined(both.local.warnings), "panel.d: another table already places the panel of alex.c; this one is ignored", "the local one is");

  const std::vector<std::string> running = {"alex.timer"};
  CheckEq(Joined(LayoutPanelNotes(both.resolved, "layout.toml", running)), "panel.c: the mod alex.c is not on with a panel, so this does nothing", "a panel of a mod that is off");
  Check(LayoutPanelNotes(both.resolved, "local/layout.toml", running).empty(), "nothing of one that is on");

  // on_click may name a mod's panel: any, while nothing is known of mods, and after that one that is on.
  const std::string click = Widget("w", "sidebar.top", "on_click = \"mods.panel.alex.timer\"\n");
  Check(Resolve(click).warnings.empty() && Resolve(click).widgets.size() == 1, "nothing known: taken");
  const std::vector<std::string> none = {"mods.panel:known"};
  const std::vector<std::string> on = {"mods.panel:known", "mods.panel.alex.timer"};
  const LayoutResolved off = ResolveLayout(ParseOrDie(click), none);
  Check(off.widgets.empty(), "a panel that is not on");
  CheckEq(Joined(off.warnings), "widget.w: the mod alex.timer is not on with a panel, so on_click cannot name \"mods.panel.alex.timer\"", "");
  Check(ResolveLayout(ParseOrDie(click), on).widgets.size() == 1, "one that is on");
  Check(ResolveLayout(ParseOrDie(Widget("w", "sidebar.top", "on_click = \"mods.panel:known\"\n")), on).widgets.empty(), "the marker is no id");
  // Its own page, in the same way.
  const std::string page = Widget("w", "sidebar.top", "on_click = \"mods.page.alex.timer\"\n");
  Check(Resolve(page).warnings.empty() && Resolve(page).widgets.size() == 1, "a page, nothing known: taken");
  CheckEq(Joined(ResolveLayout(ParseOrDie(page), on).warnings), "widget.w: the mod alex.timer is not on with a page, so on_click cannot name \"mods.page.alex.timer\"", "on with a panel only");
}

WidgetOutput Read(const std::string& output) { return ReadWidgetOutput(output); }

void Printed(const std::string& output, const std::string& text, const std::string& what) {
  const WidgetOutput read = Read(output);
  Check(read.ok && read.problem.empty(), what + ": read, got \"" + read.problem + "\"");
  CheckEq(read.text, text, what);
}

void Fails(const std::string& output, const std::string& problem, const std::string& what) {
  const WidgetOutput read = Read(output);
  Check(!read.ok, what + ": not read, got \"" + read.text.substr(0, 60) + "\"");
  CheckEq(read.problem, problem, what);
  Check(read.text.empty() && read.tooltip.empty() && read.mark == WidgetClass::kNone, what + ": nothing of it is kept");
}

void PlainOutput() {
  g_section = "plain output";
  Printed("3 open\n", "3 open", "one line");
  Printed("\n\n  3 open  \r\nand more\n", "3 open", "after trimming, the first line");
  Printed("first\rsecond", "first", "a lone carriage return ends a line");
  Printed("\xEF\xBB\xBF" "3 open", "3 open", "a byte order mark");
  Printed("text {not json}", "text {not json}", "a brace later in the line");
  Printed("[1]", "[1]", "a list is text");
  Printed("ok\n\xFF\x01\x02", "ok", "only the first line is read");
  Check(Read("x").tooltip.empty() && Read("x").mark == WidgetClass::kNone, "no tooltip and no class");
  for (const char* blank : {"", "\n", "   \r\n\t  ", "\xC2\xA0"}) Fails(blank, "printed nothing", "blank");

  // Only spaces that are UTF-8 as they stand are trimmed. "\xC2 " is not a no-break space, and "\xE0\x82\xA0" is one written longer than it may be.
  const std::string utf8 = "printed a text that is not UTF-8";
  Fails("\xC2 ok", utf8, "a lead byte and a space at the start");
  Fails("\xC2\x20\x6F\x6B\n", utf8, "the same with a line end");
  Fails("ok\xC2 ", utf8, "a lead byte and a space at the end");
  Fails("\xE0\x82\xA0ok", utf8, "an overlong space at the start");
  Fails("ok\xE0\x82\xA0", utf8, "an overlong space at the end");
  Fails("\xC2 {\"text\": \"a\"}", utf8, "before what would be JSON");
  Printed("\xE3\x80\x80" "ok" "\xC2\xA0", "ok", "real spaces of two and three bytes are trimmed");
  Printed("ok\n\xC2 ", "ok", "after a good first line, any bytes");
  Printed("ok\n\xE0\x82\xA0", "ok", "any bytes, again");

  Printed(std::string(200, 'a') + "\n", std::string(200, 'a'), "200 bytes");
  Printed("  " + std::string(200, 'a') + "   ", std::string(200, 'a'), "200 bytes after trimming");
  Fails(std::string(201, 'a'), "printed a text longer than 200 bytes", "201 bytes");
  std::string accents;
  for (int i = 0; i < 100; ++i) accents += "é";
  Printed(accents, accents, "bytes, not characters: 100 two-byte characters");
  Fails(accents + "a", "printed a text longer than 200 bytes", "201 bytes of 101 characters");
}

void JsonOutput() {
  g_section = "json output";
  const WidgetOutput full = Read(" \n {\"text\": \" 3 open \", \"tooltip\": \" Fix login \", \"class\": \"warning\", \"more\": [1]} \n ");
  Check(full.ok, "every key: " + full.problem);
  CheckEq(full.text, "3 open", "text, trimmed");
  CheckEq(full.tooltip, "Fix login", "tooltip, trimmed");
  Check(full.mark == WidgetClass::kWarning, "class");
  Printed("{\"text\": \"a\"}", "a", "only text");
  for (const char* loose : {"{\n  // a comment\n  \"text\": \"a\"}", "{\"text\": \"a\" /* x */}", "{\"text\": \"a\",}", "{\"text\": \"a\", \"l\": [1,]}", "{\"text\": \"a\"} // x",
                            "{\"text\": \"a\"}\xC2 "}) {
    const WidgetOutput read = Read(loose);
    Check(!read.ok && read.problem.starts_with("printed text that is not JSON (line "), std::string("JSON and nothing more: ") + loose + ": " + read.problem);
  }
  Printed("\xEF\xBB\xBF{\"text\": \"a\"}", "a", "a byte order mark");
  Check(Read("{\"text\": \"a\", \"tooltip\": \"\"}").ok, "an empty tooltip is none");
  Check(Read("{\"text\": \"a\", \"more\": null, \"l\": [null]}").ok, "a null under another key is ignored");

  const auto mark = [](const std::string& word) {
    const WidgetOutput read = Read("{\"text\": \"a\", \"class\": \"" + word + "\"}");
    Check(read.ok, "class " + word + ": " + read.problem);
    return read.mark;
  };
  Check(mark("ok") == WidgetClass::kOk && mark("warning") == WidgetClass::kWarning && mark("critical") == WidgetClass::kCritical && mark("muted") == WidgetClass::kMuted,
        "the four classes Crescent knows");
  Check(mark("info") == WidgetClass::kNone && mark("a-1") == WidgetClass::kNone && mark(std::string(32, 'a')) == WidgetClass::kNone, "another word is ignored");
  const std::string word = "printed a class that is not one word of a-z, 0-9 and - (at most 32 bytes)";
  for (const std::string& wrong : {std::string(33, 'a'), std::string(""), std::string("OK"), std::string("ok warning"), std::string("a_b"), std::string(" ok")}) {
    Fails("{\"text\": \"a\", \"class\": \"" + wrong + "\"}", word, "class \"" + wrong + "\"");
  }
  Fails("{\"text\": \"a\", \"class\": 1}", word, "class is a number");
  Fails("{\"text\": \"a\", \"class\": null}", word, "class is null");
  Fails("{\"text\": \"a\", \"tooltip\": null}", "printed a tooltip that is not a string", "tooltip is null");
  Fails("{\"text\": \"a\", \"class\": [\"ok\"]}", word, "class is a list");

  Fails("{}", "printed JSON with no text", "no text");
  Fails("{\"Text\": \"a\"}", "printed JSON with no text", "keys are exact");
  Fails("{\"text\": null}", "printed a text that is not a string", "null");
  Fails("{\"text\": 3}", "printed a text that is not a string", "a number");
  Fails("{\"text\": [\"a\"]}", "printed a text that is not a string", "a list");
  Fails("{\"text\": {\"a\": 1}}", "printed a text that is not a string", "an object");
  Fails("{\"text\": \"a\", \"tooltip\": 1}", "printed a tooltip that is not a string", "tooltip is a number");
  Fails("{\"text\": \"  \"}", "printed an empty text", "blank text");

  Check(Read("{\"text\": \"" + std::string(200, 'a') + "\"}").ok, "200 bytes of text");
  Fails("{\"text\": \"" + std::string(201, 'a') + "\"}", "printed a text longer than 200 bytes", "201 bytes of text");
  Check(Read("{\"text\": \"a\", \"tooltip\": \"" + std::string(1000, 'b') + "\"}").tooltip.size() == 1000, "1000 bytes of tooltip");
  Fails("{\"text\": \"a\", \"tooltip\": \"" + std::string(1001, 'b') + "\"}", "printed a tooltip longer than 1000 bytes", "1001");
}

void HostileOutput() {
  g_section = "hostile output";
  Fails("a\xFF" "b", "printed a text that is not UTF-8", "a byte that is not UTF-8");
  Fails("\xC3", "printed a text that is not UTF-8", "half a character");
  Fails("\xED\xA0\x80", "printed a text that is not UTF-8", "a surrogate");
  Fails("\xC0\xAF", "printed a text that is not UTF-8", "an overlong form");
  Check(!Read("{\"text\": \"a\xFF\"}").ok && Read("{\"text\": \"a\xFF\"}").problem.starts_with("printed text that is not JSON"), "not UTF-8 in JSON");

  const std::string control = "printed a text with a control character";
  Fails(std::string("a\0b", 3), control, "a NUL");
  Fails(std::string("\0", 1), control, "only a NUL");
  for (const char* wrong : {"a\tb", "a\x1b[31mb", "a\x7f", "a\xC2\x85" "b", "a\xE2\x80\xA8" "b", "a\xE2\x80\xAE" "b", "a\xE2\x81\xA6" "b"}) Fails(wrong, control, "a control character");
  for (const char* escape : {"\\u0000", "\\n", "\\t", "\\u001b", "\\u0085", "\\u2028", "\\u202e"}) {
    Fails("{\"text\": \"a" + std::string(escape) + "b\"}", control, std::string("text with ") + escape);
    const std::string tooltip = std::string(escape) == "\\n" ? "printed a tooltip with a line break" : "printed a tooltip with a control character";
    Fails("{\"text\": \"a\", \"tooltip\": \"a" + std::string(escape) + "b\"}", tooltip, std::string("tooltip with ") + escape);
  }
  // A line break at an end of a tooltip is one too: trimming does not take it away first.
  for (const char* edge : {"details\\n", "\\ndetails", "details\\r\\n", "details\\r", "\\fdetails", "details\\u000b", "\\n"}) {
    Fails("{\"text\": \"a\", \"tooltip\": \"" + std::string(edge) + "\"}", "printed a tooltip with a line break", std::string("tooltip ") + edge);
  }
  const WidgetOutput surrogate = Read("{\"text\": \"a\", \"tooltip\": \"\\ud800\"}");
  Check(!surrogate.ok && surrogate.text.empty() && surrogate.problem.starts_with("printed text that is not JSON (line "), "a lone surrogate escape: " + surrogate.problem);

  // Only the first 8 KiB are looked at.
  Check(kMaxWidgetOutputBytes == 8192, "8 KiB");
  const std::string head = "{\"text\": \"a\", \"pad\": \"";
  const std::string tail = "\"}";
  const std::string exact = head + std::string(8192 - head.size() - tail.size(), 'p') + tail;
  Check(exact.size() == 8192 && Read(exact).ok, "8192 bytes of JSON are read");
  const std::string over = head + std::string(8193 - head.size() - tail.size(), 'p') + tail;
  const WidgetOutput cut = Read(over);
  Check(!cut.ok && cut.problem.starts_with("printed text that is not JSON"), "8193 bytes are cut, and what is left is not JSON: " + cut.problem);
  Printed("a\n" + std::string(1 << 20, 'x'), "a", "a megabyte after the first line");
  Fails(std::string(1 << 20, 'x'), "printed a text longer than 200 bytes", "a megabyte line");
  Fails(std::string(8192, '\n') + "a", "printed nothing", "the text is past the 8 KiB");
  Printed(std::string(8191, '\n') + "a", "a", "the last byte of the 8 KiB");

  std::string deep = "{\"text\": \"a\", \"d\": ";
  for (int i = 0; i < 1000; ++i) deep += "[";
  for (int i = 0; i < 1000; ++i) deep += "]";
  deep += "}";
  const WidgetOutput nested = Read(deep);
  Check(!nested.ok && nested.problem.find("levels deep") != std::string::npos, "deep JSON is refused: " + nested.problem);
  std::string objects;
  for (int i = 0; i < 2000; ++i) objects += "{\"a\":";
  Check(!Read(objects).ok, "thousands of open objects");

  for (const char* broken : {"{", "{\"text\": \"a\"", "{\"text\": \"a\"} more", "{\"text\": \"a\"}{}", "{'text': 'a'}", "{\"text\": \"a\", \"text\": \"b\"}", "{braces} in text"}) {
    const WidgetOutput read = Read(broken);
    Check(!read.ok && read.problem.starts_with("printed text that is not JSON (line "), std::string(broken) + ": " + read.problem);
  }
}

void Registered() {
  g_section = "registered";
  CheckEq(kLayoutFileName, "layout.toml", "the name");
  Check(IsKnownFile(kLayoutFileName), "a file Crescent reads");
  Check(HasExample(kLayoutFileName), "with a shipped example");
  Check(HasLocalOverlay(kLayoutFileName) && OverlayKindKey(kLayoutFileName) == "widget", "and a local/ twin, laid over by id");
  CheckEq(LocalFileName(kLayoutFileName), "local/layout.toml", "local/layout.toml");
  Check(DeclaresPrograms(kLayoutFileName) && DeclaresPrograms("local/layout.toml"), "it declares programs");
  Check(IsSafeModeFirstName(kLayoutFileName), "safe mode always names it");
  const std::string hash(64, 'a');
  Check(ParseMigration("001-x", "file = \"layout.toml\"\nstock = [\"" + hash + "\"]\n").ok, "a stock version may be replaced");
  for (const char* edit : {"[[remove]]\nkey = \"widget.a\"\n", "[[rename]]\nfrom = \"widget.a\"\nto = \"widget.b\"\n",
                           "[[revalue]]\nkey = \"widget.a.slot\"\nfrom = \"sidebar.top\"\nto = \"sidebar.bottom\"\n"}) {
    const ParsedMigration refused = ParseMigration("001-x", std::string("file = \"layout.toml\"\n") + edit);
    Check(!refused.ok && refused.error.find("cannot edit its widgets") != std::string::npos, std::string("a migration cannot edit it: ") + refused.error);
  }
  // The loader reads it as every file: the shipped default under the person's file, and a broken file keeps what was good.
  LayerInput input;
  input.name = kLayoutFileName;
  input.defaults_text = "# nothing\n";
  input.user.kind = UserRead::Kind::kContent;
  input.user.text = Widget("a");
  const LayerOutput loaded = LoadLayer(input);
  Check(loaded.status.state == FileState::kOk && ResolveLayout(loaded.merged, {}).widgets.size() == 1, "loaded");
  input.user.text = "[widget.a\n";
  input.last_good_user = loaded.user_layer ? &*loaded.user_layer : nullptr;
  const LayerOutput broken = LoadLayer(input);
  Check(broken.status.state == FileState::kError && broken.status.error.line == 1 && ResolveLayout(broken.merged, {}).widgets.size() == 1, "a broken file keeps the last good one");
}

void Shipped(const std::string& path) {
  g_section = "shipped default";
  std::ifstream in(path, std::ios::binary);
  Check(static_cast<bool>(in), "the shipped default can be read: " + path);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const ParseResult parsed = Parse(text);
  Check(parsed.ok, "the shipped default parses");
  if (!parsed.ok) return;
  const LayoutResolved r = ResolveLayout(parsed.value, {});
  Check(r.widgets.empty() && r.hides.empty() && r.warnings.empty(), "it declares nothing and has no warnings");
  Check(parsed.value.size() == 0, "every line is a comment");
  const std::string mine = UserExample(kLayoutFileName, text);
  Check(mine.rfind("# Your own layout.toml for Crescent Browser.", 0) == 0, "Copy example gives it the person's header");
  Check(mine.find("Run my programs") != std::string::npos && mine.find("NOT RUN YET") == std::string::npos, "the shipped file and the person's copy say what lets a program run");
  // Uncommented, what the file shows is good: from the first "# [widget." up to the example script, each "# " line is a line of the example.
  const size_t start = text.find("\n# [widget.");
  const size_t stop = text.find("\n# scripts/");
  Check(start != std::string::npos && stop != std::string::npos && start < stop, "it shows the [widget.<id>] form");
  if (start == std::string::npos || stop == std::string::npos || start >= stop) return;
  std::string example;
  for (size_t at = start + 1; at < stop;) {
    const size_t end = text.find('\n', at);
    const std::string line = text.substr(at, end - at);
    at = end + 1;
    example += (line.rfind("# ", 0) == 0 ? line.substr(2) : std::string()) + "\n";
  }
  const LayoutResolved shown = ResolveLayout(ParseOrDie(example), {});
  Check(shown.warnings.empty(), "the example reads without a warning: " + Joined(shown.warnings));
  CheckEq(Ids(shown), "disk prs timer", "its three widgets, in their order");
  if (shown.widgets.size() != 3) return;
  Check(shown.widgets[2].mod_id == "alex.pomodoro" && shown.widgets[2].mod_widget == "main", "a mod's line");
  Check(shown.widgets[1].click == WidgetClick::kAddress && shown.widgets[0].click == WidgetClick::kCommand && shown.widgets[0].on_click == "downloads.open",
        "an address and a command");
}

}  // namespace

int main(int argc, char** argv) {
  Entry();
  Slots();
  OnlyWidgets();
  Keys();
  Exec();
  Interval();
  OnClick();
  Order();
  Hidden();
  Limits();
  Local();
  Programs();
  PanelTables();
  PlainOutput();
  JsonOutput();
  HostileOutput();
  Registered();
  if (argc > 1) Shipped(argv[1]);
  std::printf("config layout: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
