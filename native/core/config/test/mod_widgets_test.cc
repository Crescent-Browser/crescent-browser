// Copyright 2026 Crescent Authors. MIT License.
// The sidebar's lines of mods (mod_widgets.h) and layout.toml's `source` (layout_map.h): what a line may hold, which widgets a mod may set, how often, which rows the
// sidebar draws and in what order, a click of each kind, and a mod that goes.
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/layout_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/mod_widgets.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
  }
}

Value Toml(const std::string& text) {
  const ParseResult parsed = Parse(text);
  Check(parsed.ok, "the test's TOML parses: " + text);
  return parsed.ok ? parsed.value : Value();
}

LayoutResolved Layout(const std::string& text) { return ResolveLayout(Toml(text), {}); }

ModWidgetOwner Owner(const std::string& extension, const std::string& mod) {
  ModWidgetOwner owner;
  owner.extension_id = extension;
  owner.mod_id = mod;
  for (const auto& [id, click, open] : {std::tuple{"timer", ModWidgetClick::kPanel, ""}, std::tuple{"docs", ModWidgetClick::kOpen, "https://example.com/docs"},
                                       std::tuple{"ping", ModWidgetClick::kEvent, ""}}) {
    ModWidgetEntry entry;
    entry.id = id;
    entry.title = std::string("Title of ") + id;
    entry.click = click;
    entry.open = open;
    owner.declared.push_back(std::move(entry));
  }
  return owner;
}

ModWidgetContent Text(const std::string& text) {
  ModWidgetContent content;
  content.text = text;
  return content;
}

std::string Set(ModWidgetSource& source, const ModWidgetOwner& owner, const std::string& id, ModWidgetContent content, int64_t now = 0, bool* changed = nullptr) {
  bool moved = false;
  std::string error = source.Set(owner, id, std::move(content), now, &moved);
  if (changed) *changed = moved;
  return error;
}

std::string Repeat(const std::string& piece, size_t times) {
  std::string out;
  for (size_t i = 0; i < times; ++i) out += piece;
  return out;
}

void TestLayoutSource() {
  const LayoutResolved good = Layout("[widget.t]\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/timer\"\ntitle = \"Focus\"\norder = 3\n");
  Check(good.warnings.empty() && good.widgets.size() == 1, "a source reads");
  Check(!good.widgets.empty() && good.widgets[0].mod_id == "alex.pomodoro" && good.widgets[0].mod_widget == "timer" && good.widgets[0].argv.empty() && good.widgets[0].order == 3,
        "the mod and the widget of a source");
  Check(LayoutProgramEntries(good).empty(), "a mod's line is no program");
  const std::pair<const char*, const char*> bad[] = {
      {"source = \"mod:alex.pomodoro/timer\"\nexec = [\"scripts/x\"]", "takes no exec"},
      {"source = \"mod:alex.pomodoro/timer\"\ninterval = \"5m\"", "takes no interval"},
      {"source = \"mod:alex.pomodoro/timer\"\non_click = \"https://example.com\"", "takes no on_click"},
      {"source = \"alex.pomodoro/timer\"", "source must be"},
      {"source = \"mod:alex.pomodoro\"", "source must be"},
      {"source = \"mod:pomodoro/timer\"", "source must be"},
      {"source = \"mod:alex.pomodoro/Timer\"", "source must be"},
      {"source = \"mod:alex.pomodoro/a/b\"", "source must be"},
      {"source = \"mod:alex.pomodoro/\"", "source must be"},
      {"source = 3", "source must be"},
  };
  for (const auto& [body, expected] : bad) {
    const LayoutResolved read = Layout(std::string("[widget.t]\nslot = \"sidebar.top\"\n") + body + "\n");
    Check(read.widgets.empty() && read.warnings.size() == 1 && read.warnings[0].find(expected) != std::string::npos, std::string("refused: ") + body);
  }
}

void TestContent() {
  struct Case {
    ModWidgetContent content;
    bool ok;
    const char* what;
  };
  const auto with = [](const std::string& text, const std::string& badge, const std::string& tooltip) {
    ModWidgetContent content;
    content.text = text;
    content.badge = badge;
    content.tooltip = tooltip;
    return content;
  };
  const Case cases[] = {
      {with(Repeat("a", 80), Repeat("b", 4), Repeat("c", 200)), true, "at the limits"},
      {with(Repeat("\xC3\xA9", 80), "\xF0\x9F\x98\x80", ""), true, "characters, not bytes"},
      {with(Repeat("a", 81), "", ""), false, "81 characters of text"},
      {with("a", Repeat("b", 5), ""), false, "5 characters of badge"},
      {with("a", "", Repeat("c", 201)), false, "201 characters of tooltip"},
      {with("a\nb", "", ""), false, "a line break"},
      {with("a\tb", "", ""), false, "a tab"},
      {with("a\x7f", "", ""), false, "DEL"},
      {with("a\xE2\x80\xAE", "", ""), false, "a right-to-left override"},
      {with("a\xE2\x80\x8B", "", ""), false, "a zero width space"},
      {with("a\xC2\xAD", "", ""), false, "a soft hyphen"},
      {with("a\xF3\xA0\x81\x81", "", ""), false, "a tag character"},
      {with("\xC3", "", ""), false, "not UTF-8"},
      {with("a", "\xE2\x80\xAE", ""), false, "an override in the badge"},
      {with("a", "", "\n"), false, "a line break in the tooltip"},
  };
  for (const Case& test : cases) {
    ModWidgetContent content = test.content;
    Check(CheckModWidgetContent(&content).empty() == test.ok, test.what);
  }
  ModWidgetContent spaced = with("  hi  ", " 3 ", "  t ");
  Check(CheckModWidgetContent(&spaced).empty() && spaced.text == "hi" && spaced.badge == "3" && spaced.tooltip == "t", "spaces at the ends are dropped");
  Check(WidgetToneFromName("accent") == WidgetTone::kAccent && WidgetToneFromName("warn") == WidgetTone::kWarn && WidgetToneFromName("normal") == WidgetTone::kNormal &&
            !WidgetToneFromName("red") && !WidgetToneFromName(""),
        "tones");
}

void TestSetting() {
  ModWidgetSource source;
  const ModWidgetOwner owner = Owner("ext", "alex.pomodoro");
  bool changed = false;
  Check(Set(source, owner, "timer", Text("25:00"), 0, &changed).empty() && changed, "a declared widget is set");
  Check(Set(source, owner, "timer", Text("25:00"), 0, &changed).empty() && !changed, "the same line again changes nothing");
  Check(Set(source, owner, "other", Text("x")).starts_with("BAD_ARGUMENTS: "), "a widget the manifest does not declare");
  Check(Set(source, owner, "", Text("x")).starts_with("BAD_ARGUMENTS: "), "no id");
  Check(Set(source, ModWidgetOwner(), "timer", Text("x")).starts_with("BAD_ARGUMENTS: "), "no owner");
  Check(Set(source, owner, "timer", Text("a\nb"), 0, &changed).starts_with("BAD_ARGUMENTS: text ") && !changed, "a bad text is refused");
  Check(source.Lines("alex.pomodoro").size() == 1 && source.Lines("alex.pomodoro")[0].second.text == "25:00", "and the last text stays");
  Check(Set(source, owner, "timer", Text(""), 0, &changed).empty() && changed && source.Lines("alex.pomodoro").empty(), "an empty text and badge clear the line");
  ModWidgetContent badge_only;
  badge_only.badge = "3";
  Check(Set(source, owner, "ping", badge_only).empty() && source.Lines("alex.pomodoro").size() == 1, "a badge alone is something to show");
}

void TestRate() {
  ModWidgetSource source;
  const ModWidgetOwner owner = Owner("ext", "alex.pomodoro");
  const ModWidgetOwner other = Owner("two", "alex.other");
  for (size_t i = 0; i < kModWidgetSetsPerWindow; ++i) {
    if (!Set(source, owner, "timer", Text(std::to_string(i)), 100).empty()) Check(false, "a call inside the limit");
  }
  Check(Set(source, owner, "timer", Text("over"), 100).starts_with("LIMIT: "), "one over the limit");
  Check(source.Lines("alex.pomodoro")[0].second.text == std::to_string(kModWidgetSetsPerWindow - 1), "the refused call changed nothing");
  Check(Set(source, other, "timer", Text("fine"), 100).empty(), "another mod has its own");
  Check(Set(source, owner, "timer", Text("still"), 100 + kModWidgetWindowMs - 1).starts_with("LIMIT: "), "not before the window is over");
  Check(Set(source, owner, "timer", Text("again"), 100 + kModWidgetWindowMs).empty(), "and again after it");
}

void TestRows() {
  const LayoutResolved layout = Layout(
      "[widget.later]\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/ping\"\norder = 5\n"
      "[widget.first]\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/timer\"\ntitle = \"My focus\"\norder = 1\n"
      "[widget.low]\nslot = \"sidebar.bottom\"\nsource = \"mod:alex.pomodoro/docs\"\n"
      "[widget.gone]\nslot = \"sidebar.top\"\nsource = \"mod:alex.missing/timer\"\n"
      "[widget.off]\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/timer\"\nhidden = true\n"
      "[widget.program]\nslot = \"sidebar.top\"\nexec = [\"scripts/x\"]\n");
  ModWidgetSource source;
  Check(BuildWidgetRows(layout, WidgetSlot::kSidebarTop, source).empty(), "nothing set takes no room");
  const ModWidgetOwner owner = Owner("ext", "alex.pomodoro");
  ModWidgetContent timer = Text("25:00");
  timer.badge = "2";
  timer.tooltip = "Break soon";
  timer.tone = WidgetTone::kWarn;
  Set(source, owner, "timer", timer);
  Set(source, owner, "ping", Text("Ping"));
  Set(source, owner, "docs", Text("<b>Docs</b>"));
  const std::vector<WidgetRow> top = BuildWidgetRows(layout, WidgetSlot::kSidebarTop, source);
  Check(top.size() == 2 && top[0].layout_id == "first" && top[1].layout_id == "later", "layout.toml's order; hidden, missing and program widgets take no row");
  if (top.size() == 2) {
    Check(top[0].text == "25:00" && top[0].badge == "2" && top[0].tone == WidgetTone::kWarn, "the line");
    Check(top[0].tooltip == "My focus: 25:00, 2, from alex.pomodoro\nBreak soon" && top[0].accessible_name == "My focus: 25:00, 2, from alex.pomodoro",
          "the file's title leads the tooltip and the name, and both say the mod");
    Check(top[1].tooltip == "Title of ping: Ping, from alex.pomodoro" && top[1].accessible_name == top[1].tooltip, "the mod's title when the file has none");
    Check(top[0].click == ModWidgetClick::kPanel && top[0].mod_id == "alex.pomodoro" && ModPanelCommandId(top[0].mod_id) == "mods.panel.alex.pomodoro", "a click for a panel");
    Check(top[1].click == ModWidgetClick::kEvent && top[1].widget_id == "ping" && top[1].extension_id == "ext", "a click that sends an event");
  }
  const std::vector<WidgetRow> bottom = BuildWidgetRows(layout, WidgetSlot::kSidebarBottom, source);
  Check(bottom.size() == 1 && bottom[0].click == ModWidgetClick::kOpen && bottom[0].open == "https://example.com/docs" && bottom[0].text == "<b>Docs</b>",
        "a click that opens a page; markup is just text");
  Check(source.Forget("ext") && !source.Forget("ext"), "a mod that goes");
  Check(BuildWidgetRows(layout, WidgetSlot::kSidebarTop, source).empty() && BuildWidgetRows(layout, WidgetSlot::kSidebarBottom, source).empty(), "takes its rows");
}

// A press acts only on the row that was pressed, as it is now; who the row is from; what the status lists.
void TestAction() {
  const auto placed = [](const std::string& body) { return Layout("[widget.a]\nslot = \"sidebar.top\"\n" + body); };
  const LayoutResolved layout = placed("source = \"mod:alex.pomodoro/ping\"\n");
  ModWidgetSource source;
  ModWidgetOwner owner = Owner("ext", "alex.pomodoro");
  owner.mod_name = "Pomodoro";
  const ModWidgetOwner other = Owner("two", "alex.other");
  Set(source, owner, "ping", Text("Ping"));
  Set(source, other, "ping", Text("Ping"));
  const std::vector<WidgetRow> rows = BuildWidgetRows(layout, WidgetSlot::kSidebarTop, source);
  if (rows.size() != 1) {
    Check(false, "one row to press");
    return;
  }
  const WidgetRow was = rows[0];
  Check(was.accessible_name == "Title of ping: Ping, from Pomodoro", "the mod's name");
  Set(source, owner, "ping", Text("Pong"));
  const std::optional<WidgetRow> now = CurrentRow(layout, source, was);
  Check(now && now->text == "Pong" && now->SameAction(was), "another text is the same row");
  Check(!CurrentRow(placed("source = \"mod:alex.other/ping\"\n"), source, was), "the same entry for another mod is another row");
  // A second widget that does the same on a click is still another one.
  ModWidgetOwner two_events = owner;
  two_events.declared[0].click = ModWidgetClick::kEvent;
  Set(source, two_events, "timer", Text("Ping"));
  Check(!CurrentRow(placed("source = \"mod:alex.pomodoro/timer\"\n"), source, was), "and for another widget");
  Check(!CurrentRow(placed("source = \"mod:alex.pomodoro/ping\"\nhidden = true\n"), source, was), "a hidden widget takes no click");
  Check(!CurrentRow(Layout(""), source, was), "a widget that is no longer placed takes none");
  Set(source, owner, "ping", Text(""));
  Check(!CurrentRow(layout, source, was), "a cleared widget takes none");
  source.Forget("ext");
  Check(!CurrentRow(layout, source, was), "a mod that went takes none");
  Set(source, owner, "ping", Text("Ping"));
  Check(!CurrentRow(layout, source, was), "nor after it came back: another generation");
  ModWidgetOwner changed = owner;
  changed.declared[2].click = ModWidgetClick::kPanel;
  const WidgetRow before = *CurrentRow(layout, source, BuildWidgetRows(layout, WidgetSlot::kSidebarTop, source)[0]);
  Set(source, changed, "ping", Text("Ping"));
  Check(!CurrentRow(layout, source, before), "a click that does something else is another row");
  ModWidgetOwner hidden_name = Owner("three", "alex.third");
  hidden_name.mod_name = "Crescent\xE2\x80\xAE";
  Set(source, hidden_name, "ping", Text("Hi"));
  const std::vector<WidgetRow> named = BuildWidgetRows(placed("source = \"mod:alex.third/ping\"\n"), WidgetSlot::kSidebarTop, source);
  Check(named.size() == 1 && named[0].accessible_name == "Title of ping: Hi, from alex.third", "a name that hides characters is not said");

  const LayoutResolved twice = Layout(
      "[widget.a]\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/ping\"\n"
      "[widget.b]\nslot = \"sidebar.bottom\"\nsource = \"mod:alex.pomodoro/ping\"\n"
      "[widget.c]\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/docs\"\nhidden = true\n");
  Set(source, owner, "docs", Text("Docs"));
  Set(source, owner, "timer", Text("Not placed"));
  const std::vector<WidgetRow> listed = PlacedWidgetRows(twice, source, "alex.pomodoro");
  Check(listed.size() == 1 && listed[0].widget_id == "ping", "placed and shown, each once");
}

void TestBounds() {
  Check(ModWidgetFieldBytes("text") == 320 && ModWidgetFieldBytes("badge") == 16 && ModWidgetFieldBytes("tooltip") == 800 && ModWidgetFieldBytes("tone") == 6 &&
            ModWidgetFieldBytes("html") == 0,
        "the bytes of a field");
  // Too long is said before anything is read: the bytes here are not UTF-8 either.
  ModWidgetContent huge = Text(std::string(100000, '\xC3'));
  Check(CheckModWidgetContent(&huge) == "text must be at most 80 characters", "the size is asked first");
  ModWidgetSource source;
  const ModWidgetOwner owner = Owner("ext", "alex.pomodoro");
  Set(source, owner, "timer", Text("kept"));
  for (size_t i = 0; i + 1 < kModWidgetSetsPerWindow; ++i) Set(source, owner, i % 2 ? "other" : "timer", Text("a\nb"));
  Check(Set(source, owner, "timer", Text("late")).starts_with("LIMIT: ") && source.Lines("alex.pomodoro")[0].second.text == "kept",
        "refused calls count, and the last value stays");
  ModWidgetSource counted;
  for (size_t i = 0; i < kModWidgetSetsPerWindow; ++i) counted.Count("ext", 5);
  Check(counted.Count("ext", 5).starts_with("LIMIT: ") && Set(counted, owner, "timer", Text("x"), 5).starts_with("LIMIT: "), "a call counted outside Set");
}

void TestTitles() {
  const std::string head = "{\"manifest_version\":3,\"name\":\"a\",\"version\":\"1\",\"permissions\":[\"crescent\"],\"background\":{\"service_worker\":\"w.js\"},"
                           "\"crescent\":{\"v\":1,\"id\":\"alex.a\",\"kinds\":[\"sidebar_widget\"],\"permissions\":[\"widgets\"],\"entries\":{\"sidebar_widget\":[{\"id\":\"m\",\"on_click\":\"event\",\"title\":\"";
  const std::string tail = "\"}]}}}";
  for (const auto& [title, ok] : {std::pair{"Timer", true}, std::pair{"Ti\xC2\xADmer", false}, std::pair{"Timer\xF3\xA0\x81\x81", false}, std::pair{"Ti\xE2\x80\xAEmer", false}}) {
    Check(ParseModManifest(head + title + tail, "alex.a").ok == ok, std::string("a widget's title: ") + title);
  }
}

void TestStatus() {
  StatusDocument document;
  ModStatusEntry mod;
  mod.id = "alex.pomodoro";
  document.mods.push_back(mod);
  Check(BuildStatusJson(document).find("\"widgets\"") == std::string::npos, "a mod with no line lists none");
  document.mods[0].widgets.push_back({"timer", "a \"quoted\" line", "2"});
  Check(BuildStatusJson(document).find("\"widgets\": [{\"id\": \"timer\", \"text\": \"a \\\"quoted\\\" line\", \"badge\": \"2\"}]") != std::string::npos, "the lines in config-status.json");
}

void TestHttpsOnly() {
  const std::string head = "{\"manifest_version\":3,\"name\":\"a\",\"version\":\"1\",\"permissions\":[\"crescent\"],\"background\":{\"service_worker\":\"w.js\"},"
                           "\"crescent\":{\"v\":1,\"id\":\"alex.a\",\"kinds\":[\"sidebar_widget\"],\"permissions\":[\"widgets\"],\"entries\":{\"sidebar_widget\":[{\"id\":\"m\",\"title\":\"M\",\"on_click\":{\"open\":\"";
  const std::string tail = "\"}}]}}}";
  for (const auto& [address, ok] : {std::pair{"https://example.com", true}, std::pair{"HTTPS://example.com", true}, std::pair{"http://example.com", false},
                                   std::pair{"chrome://settings", false}, std::pair{"javascript:alert(1)", false},
                                   // The core reads no host's shape: the browser asks GURL (mod_manifest_handler.cc).
                                   std::pair{"https://[:::]/", true}}) {
    const ModParse parsed = ParseModManifest(head + address + tail, "alex.a");
    Check(parsed.ok == ok, std::string("a widget opens https only: ") + address);
    for (const ModProblem& problem : parsed.problems) {
      if (ok && !problem.warning) std::fprintf(stderr, "%s\n", problem.message.c_str());
    }
  }
}

}  // namespace

int main() {
  TestLayoutSource();
  TestContent();
  TestSetting();
  TestRate();
  TestRows();
  TestAction();
  TestBounds();
  TestTitles();
  TestStatus();
  TestHttpsOnly();
  std::printf("mod_widgets: %d checks, %d failed\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
