// Copyright 2026 Crescent Authors. MIT License.
// Tests for modes/<id>.toml (modes_map.h): which files are modes, what one may hold and every refusal, and its rules and widgets laid over the resolved ones.
#include <cstdio>
#include <string>
#include <vector>

#include "native/core/config/modes_map.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

Value ParseOrDie(const std::string& text) {
  ParseResult result = Parse(text);
  Check(result.ok, "parses: " + text);
  return result.value;
}

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += (out.empty() ? "" : " | ") + line;
  return out;
}

Mode Read(const std::string& text) { return ResolveMode("focus", ParseOrDie(text)); }

bool Said(const std::vector<std::string>& warnings, const std::string& part) { return Joined(warnings).find(part) != std::string::npos; }

std::string RuleIds(const RulesResolved& rules) {
  std::string out;
  for (const Rule& rule : rules.rules) out += (out.empty() ? "" : " ") + rule.id;
  return out;
}

std::string WidgetIds(const LayoutResolved& layout) {
  std::string out;
  for (const WidgetEntry& widget : layout.widgets) out += (out.empty() ? "" : " ") + widget.id + (widget.hidden ? "(hidden)" : "");
  return out;
}

std::string Line(const std::string& id, const std::string& slot = "sidebar.top", const std::string& more = "") {
  return "[widget." + id + "]\nslot = \"" + slot + "\"\nsource = \"mod:alex.pomodoro/timer\"\n" + more;
}

std::string Rule1(const std::string& id, const std::string& site, const std::string& more = "") {
  return "[rule." + id + "]\nsite = \"" + site + "\"\nkeep_loaded = true\n" + more;
}

void Names() {
  for (const char* id : {"focus", "a", "2", "deep-work", "a2345678901234567890123456789012"}) Check(IsModeId(id), std::string("a mode's id: ") + id);
  for (const char* id : {"", "off", "-a", "Focus", "a_b", "a.b", "a b", "a23456789012345678901234567890123", "a/b"}) Check(!IsModeId(id), std::string("not a mode's id: ") + id);
  CheckEq(ModeFileName("focus"), "modes/focus.toml", "the file's name");
  const std::vector<std::string> names = {"writing.toml", "README", ".hidden.toml", "Focus.toml", "off.toml", "focus.toml", "notes.txt"};
  const ModeFiles files = SelectModeFiles(names);
  CheckEq(Joined(files.ids), "focus | writing", "the modes, sorted");
  Check(files.warnings.size() == 2 && Said(files.warnings, "Focus.toml: a mode") && Said(files.warnings, "off.toml: a mode"), "the bad names are said: " + Joined(files.warnings));
  std::vector<std::string> many;
  for (int i = 0; i < 40; ++i) many.push_back("m" + std::to_string(100 + i) + ".toml");
  const ModeFiles capped = SelectModeFiles(many);
  Check(capped.ids.size() == kMaxModes && capped.ids.back() == "m131" && Said(capped.warnings, "8 more are ignored"), "at most 32 modes: " + Joined(capped.warnings));
}

void Settings() {
  const Mode mode = Read("title = \"Deep work\"\n[settings.appearance]\ntab_size = \"compact\"\ntab_spacing = \"huge\"\n[settings.sidebar]\nside = \"right\"\n");
  CheckEq(mode.title, "Deep work", "the title");
  Check(mode.settings.size() == 2 && std::string(mode.settings[0].spec->key) == "tab_size" && std::string(mode.settings[1].spec->key) == "side", "the good keys are kept");
  Check(Said(mode.warnings, "settings.appearance.tab_spacing can't be"), "the bad value is said: " + Joined(mode.warnings));
  CheckEq(Read("").title, "focus", "the id is the title when none is written");
  const Mode bad_title = Read("title = 3\n");
  Check(bad_title.title == "focus" && !bad_title.warnings.empty(), "a title that is no text is said");
  const Mode refused = Read("[settings.sync]\nthemes = true\n[settings.scripts]\ncontrol = true\n[settings.peek]\n");
  Check(refused.settings.empty() && Said(refused.warnings, "settings.sync: a mode cannot set this") && Said(refused.warnings, "settings.scripts: a mode cannot set this"),
        "sync and the control channel are not a mode's: " + Joined(refused.warnings));
  Check(Said(Read("settings = 3\n").warnings, "settings must be tables"), "settings that is no table");
  // What a key would write outside the browser's memory is not a mode's, one by one; the keys beside it stay.
  const Mode out = Read(
      "[settings.appearance]\nmode = \"mono\"\ntab_size = \"compact\"\n[settings.content_blocking]\nads_and_trackers = false\ncookie_banners = true\n"
      "[settings.little_crescent]\nhotkey = \"option-space\"\nopen_links = true\n");
  Check(out.settings.size() == 2 && std::string(out.settings[0].spec->key) == "tab_size" && std::string(out.settings[1].spec->key) == "open_links",
        "only the keys beside them are kept: " + Joined(out.warnings));
  for (const char* key : {"appearance.mode", "content_blocking.ads_and_trackers", "content_blocking.cookie_banners", "little_crescent.hotkey"}) {
    Check(Said(out.warnings, std::string("settings.") + key + ": a mode cannot set this, because "), std::string("refused: ") + key);
  }
  std::vector<Mode> named = {Read("title = \"Deep\"\n"), Read("title = \"deep\"\n"), Read("title = \"Turn mode off\"\n"), Read("title = \"OFF\"\n"), Read("title = \"Writing\"\n")};
  const char* ids[] = {"a", "b", "c", "d", "e"};
  for (size_t i = 0; i < named.size(); ++i) named[i].id = ids[i];
  NameModesApart(&named);
  CheckEq(named[0].title + "|" + named[1].title + "|" + named[2].title + "|" + named[3].title + "|" + named[4].title,
          "Deep (a.toml)|deep (b.toml)|Turn mode off (c.toml)|OFF (d.toml)|Writing", "titles that read like another's, a command's or Off get the file name");
}

void Refusals() {
  for (const char* key : {"keys", "keybindings", "command", "commands", "menu", "download", "panel", "approvals", "mods", "exec", "run", "include"}) {
    const Mode mode = Read(std::string("[") + key + "]\nx = 1\n");
    Check(mode.settings.empty() && mode.rules.empty() && mode.widgets.empty() && Said(mode.warnings, std::string(key) + ": a mode holds title, settings, rule and widget only"),
          std::string("refused: ") + key);
  }
  const Mode exec = Read("[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/prs\"]\n");
  Check(exec.widgets.empty() && Said(exec.warnings, "a mode runs no program"), "a widget's program is refused: " + Joined(exec.warnings));
  const Mode both = Read(Line("x", "sidebar.top", "exec = [\"scripts/prs\"]\n"));
  Check(both.widgets.empty() && Said(both.warnings, "takes no exec"), "a program beside a source is refused: " + Joined(both.warnings));
  const Mode click = Read(Line("x", "sidebar.top", "on_click = \"https://example.com\"\n"));
  Check(click.widgets.empty() && !click.warnings.empty(), "a click beside a source is refused");
  const Mode hidden_exec = Read("[widget.x]\nhidden = true\nexec = [\"scripts/prs\"]\n");
  Check(hidden_exec.widgets.empty() && hidden_exec.hides.empty() && !hidden_exec.warnings.empty(), "a program in a hidden table is refused");
  std::string many;
  for (int i = 0; i < 30; ++i) many += "k" + std::to_string(i) + " = 1\n";
  const Mode capped = Read(many);
  Check(capped.warnings.size() == kMaxModeWarnings && capped.more_warnings == 10, "the warnings are capped and counted");
}

void Rules() {
  const RulesResolved base = ResolveRules(ParseOrDie(Rule1("one", "a.com") + Rule1("two", "b.com") + Rule1("three", "c.com")));
  const Mode mode = Read(Rule1("zed", "z.com", "order = 5\n") + Rule1("two", "other.com") + "[rule.three]\ndisabled = true\n" + Rule1("first", "f.com") +
                         Rule1("kept", "k.com", "disabled = false\n"));
  CheckEq(Joined(mode.disabled_rules), "three", "disabled");
  const RulesResolved on = OverlayModeRules(base, mode);
  // The mode's own rules in their order (first and kept have order 0, zed 5) and then the base's, with two replaced in its place and three gone.
  CheckEq(RuleIds(on), "first kept zed one two", "the order");
  Check(on.rules.back().sites == std::vector<std::string>{"other.com"}, "the mode's rule takes the base rule's place");
  CheckEq(RuleIds(base), "one two three", "the base is as it was");
  CheckEq(RuleIds(OverlayModeRules(base, Read(""))), "one two three", "a mode with no rules changes none");
  const Mode wrong = Read("[rule.a]\ndisabled = true\nsite = \"a.com\"\n[rule.b]\ndisabled = 1\n[rule.c]\nrun = \"x\"\nsite = \"c.com\"\n");
  Check(wrong.rules.empty() && wrong.disabled_rules.empty() && wrong.warnings.size() == 3, "wrong rules are each left out: " + Joined(wrong.warnings));
}

LayoutResolved Base(const std::string& text) { return ResolveLayout(ParseOrDie(text), {}); }

void Widgets() {
  const LayoutResolved base = Base(Line("a") + Line("b", "sidebar.bottom") + Line("c"));
  const Mode mode = Read("[widget.a]\nhidden = true\n" + Line("b", "sidebar.top", "title = \"Mine\"\n") + Line("d", "sidebar.top", "order = -1\n") + "[widget.nothing]\nhidden = true\n");
  Check(mode.widgets.size() == 2 && mode.widgets[0].file == "modes/focus.toml", "the mode's lines say their file");
  const OverlaidLayout on = OverlayModeLayout(base, mode);
  CheckEq(WidgetIds(on.layout), "d a(hidden) b c", "hidden, replaced in place, added and ordered");
  Check(on.layout.Find("b")->slot == WidgetSlot::kSidebarTop && on.layout.Find("b")->title == "Mine" && on.warnings.empty(), "replaced as a whole");
  CheckEq(WidgetIds(base), "a b c", "the base is as it was");

  std::string six;
  for (int i = 0; i < 6; ++i) six += Line("t" + std::to_string(i));
  const LayoutResolved full = Base(six + Line("low", "sidebar.bottom"));
  const OverlaidLayout over = OverlayModeLayout(full, Read(Line("extra") + Line("low") + Line("t0", "sidebar.top", "title = \"Still\"\n")));
  CheckEq(WidgetIds(over.layout), "t0 t1 t2 t3 t4 t5 low", "six in a slot");
  Check(over.warnings.size() == 2 && over.layout.Find("low")->slot == WidgetSlot::kSidebarBottom && over.layout.Find("t0")->title == "Still",
        "what is over is the mode's, and a line stays where it was: " + Joined(over.warnings));
  std::string twelve = six;
  for (int i = 0; i < 6; ++i) twelve += Line("u" + std::to_string(i), "sidebar.bottom");
  const OverlaidLayout none = OverlayModeLayout(Base(twelve), Read(Line("extra")));
  Check(none.layout.widgets.size() == kMaxWidgets && Said(none.warnings, "at most 12 widgets"), "twelve in all: " + Joined(none.warnings));
}

}  // namespace

int main() {
  Names();
  Settings();
  Refusals();
  Rules();
  Widgets();
  std::fprintf(stderr, "%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
