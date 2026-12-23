// Copyright 2026 Crescent Authors. MIT License.
// Tests for the edits of a whole table (toml.h: RemoveTable, SetTable): byte-for-byte cases for each rule, every refusal with its reason, the real readers of rules.toml,
// menus.toml, layout.toml and a mode, a seeded random test whose expected text comes from the lines the test itself wrote (never from the parser), broken text, and
// large files with a time limit.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/layout_map.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/modes_map.h"
#include "native/core/config/rules_map.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures < 40) std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}
void CheckText(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + "\n--- got\n" + got + "\n--- want\n" + want + "\n---");
}

constexpr TablesInside kFields = TablesInside::kFields;
constexpr TablesInside kEntries = TablesInside::kEntries;

// The table a TOML text holds.
Value T(const std::string& text) {
  const ParseResult r = Parse(text);
  Check(r.ok, "test value parses: " + text);
  return r.value;
}

void Removes(const char* name, const std::string& before, const Path& path, const std::string& after, TablesInside inside = kFields) {
  const EditResult r = RemoveTable(before, path, inside);
  Check(r.status == EditStatus::kOk && r.changed && r.reason == EditReason::kNone, std::string(name) + ": removed (" + r.message + ")");
  CheckText(r.text, after, name);
  const ParseResult p = Parse(r.text);
  const Value* left = p.value.Get(path);
  Check(p.ok && (!left || inside == kEntries), std::string(name) + ": it is gone");
}

void Sets(const char* name, const std::string& before, const Path& path, const std::string& values, const std::string& after, TablesInside inside = kFields) {
  const Value wanted = T(values);
  const EditResult r = SetTable(before, path, wanted, inside);
  Check(r.status == EditStatus::kOk && r.reason == EditReason::kNone, std::string(name) + ": set (" + r.message + ")");
  CheckText(r.text, after, name);
  Check(r.changed == (before != after), std::string(name) + ": changed flag");
  const EditResult again = SetTable(r.text, path, wanted, inside);
  Check(again.status == EditStatus::kOk && !again.changed && again.text == r.text, std::string(name) + ": setting twice changes nothing");
}

void Refuses(const char* name, const EditResult& r, EditReason reason, EditStatus status = EditStatus::kUnsupported) {
  Check(r.status == status && r.reason == reason && r.text.empty() && !r.changed && !r.message.empty(),
        std::string(name) + ": refused, got status " + std::to_string(static_cast<int>(r.status)) + " reason " + std::to_string(static_cast<int>(r.reason)) + " (" + r.message + ")");
}

const Path kA{"rule", "a"}, kB{"rule", "b"}, kC{"rule", "c"};

void TestRemove() {
  g_section = "remove";
  Removes("middle", "[rule.a]\nx = 1\n\n[rule.b]\ny = 2\nz = 3 # why\n\n[rule.c]\nw = 4\n", kB, "[rule.a]\nx = 1\n\n\n[rule.c]\nw = 4\n");
  Removes("only one", "[rule.a]\nx = 1\n", kA, "");
  Removes("no key", "[rule.a]\n[rule.b]\n", kA, "[rule.b]\n");
  Removes("no last newline", "[rule.a]\nx = 1\n[rule.b]\ny = 2", kB, "[rule.a]\nx = 1\n");
  Removes("header is all, no newline", "[rule.a]", kA, "");
  Removes("byte order mark", "\xEF\xBB\xBF[rule.a]\nx = 1\n[rule.b]\n", kA, "\xEF\xBB\xBF[rule.b]\n");
  Removes("CRLF and LF", "[rule.a]\r\nx = 1\n\r\n[rule.b]\ny = 2\r\n[rule.c]\r\n", kB, "[rule.a]\r\nx = 1\n\r\n[rule.c]\r\n");
  Removes("odd spelling", "  [ rule . \"a\" ] # one\n\t'x'  =  1\n[rule.b]\n", kA, "[rule.b]\n");
  Removes("name with a dot", "[rule.\"a.b\"]\nx = 1\n[rule.a]\n", {"rule", "a.b"}, "[rule.a]\n");
  Removes("dotted keys and an inline table in the body", "[rule.a]\npin_to.space = \"W\"\nq = { z = 1 }\n[rule.b]\n", kA, "[rule.b]\n");
  Removes("the header above stays", "[rule]\n[rule.a]\nx = 1\n", kA, "[rule]\n");
  Removes("the table around it is dotted", "rule.b.x = 1\n[rule.a]\ny = 1\n", kA, "rule.b.x = 1\n");
  Removes("a multi-line value", "[rule.a]\ns = \"\"\"\n[rule.b]\n# no\n\"\"\"\nl = [\n  1, # one\n]\n[rule.c]\n", kA, "[rule.c]\n");

  // Comments.
  Removes("the block above goes", "[rule.a]\nx = 1\n\n# keep\n\n# about b\n  # more\n[rule.b]\ny = 2\n", kB, "[rule.a]\nx = 1\n\n# keep\n\n");
  Removes("a block after a key, on the header", "[rule.a]\nx = 1\n# about b\n[rule.b]\ny = 2\n", kB, "[rule.a]\nx = 1\n");
  Removes("the first lines of the file stay", "# My rules\n[rule.a]\nx = 1\n[rule.b]\n", kA, "# My rules\n[rule.b]\n");
  Removes("the first lines stay, with a mark", "\xEF\xBB\xBF# My rules\r\n# two\r\n[rule.a]\r\n", kA, "\xEF\xBB\xBF# My rules\r\n# two\r\n");
  Removes("a blank line before them", "\n# about a\n[rule.a]\nx = 1\n", kA, "\n");
  Removes("a line with only spaces is blank", "[rule.b]\n# keep\n \t\n[rule.a]\nx = 1\n", kA, "[rule.b]\n# keep\n \t\n");
  Removes("between its keys", "[rule.a]\n# one\nx = 1\n\n# two\n\ny = 2\n[rule.b]\n", kA, "[rule.b]\n");
  Removes("after its last key", "[rule.a]\nx = 1\n# z = 3\n\n[rule.b]\n", kA, "# z = 3\n\n[rule.b]\n");
  Removes("under a header with no key", "[rule.a]\n# x = 1\n\n[rule.b]\n", kA, "# x = 1\n\n[rule.b]\n");
  Removes("the next one's comment", "[rule.a]\nx = 1\n# about b\n[rule.b]\n", kA, "# about b\n[rule.b]\n");
  Removes("a string that looks like one", "s = \"\"\"\n# not a comment\"\"\"\n[rule.a]\nx = 1\n", kA, "s = \"\"\"\n# not a comment\"\"\"\n");

  // Menus: a table inside is an entry of its own.
  const std::string menus = "[menu.work]\ntitle = \"W\"\n\n[menu.work.ci]\ntitle = \"C\"\n\n[menu.work.ci.rerun]\ncommand = \"tab.new\"\n";
  Removes("a group keeps its children", menus, {"menu", "work"}, "\n[menu.work.ci]\ntitle = \"C\"\n\n[menu.work.ci.rerun]\ncommand = \"tab.new\"\n", kEntries);
  Removes("a group in the middle", menus, {"menu", "work", "ci"}, "[menu.work]\ntitle = \"W\"\n\n\n[menu.work.ci.rerun]\ncommand = \"tab.new\"\n", kEntries);
  Removes("a leaf", menus, {"menu", "work", "ci", "rerun"}, "[menu.work]\ntitle = \"W\"\n\n[menu.work.ci]\ntitle = \"C\"\n\n", kEntries);
  Removes("a table that moves only past a field", "[menu.a.x]\n[menu.a]\ntitle = \"A\"\n[menu.a.x.y]\n", {"menu", "a", "x"}, "[menu.a]\ntitle = \"A\"\n[menu.a.x.y]\n", kEntries);
  Removes("sections of a mode may move at the top", "[settings.a]\nx = 1\n[rule.r]\n[settings.b]\ny = 1\n", {"settings", "a"}, "[rule.r]\n[settings.b]\ny = 1\n");
  Removes("also one with a field", "[settings.a]\nx = 1\n[rule.r]\n[settings]\ny = 1\n", {"settings", "a"}, "[rule.r]\n[settings]\ny = 1\n");

  // Not there.
  for (const char* text : {"", "# only this\n", "[rule.b]\nx = 1\n", "rule = 5\n", "[rule.b.a]\n", "rule = { b = {} }\n"}) {
    const EditResult r = RemoveTable(text, kA, kFields);
    Check(r.status == EditStatus::kOk && !r.changed && r.text == text && r.reason == EditReason::kNotThere, std::string("not there: ") + text + r.message);
  }
}

void TestSet() {
  g_section = "set";
  // A new table.
  Sets("empty file", "", kA, "x = 1\ny = \"z\"\n", "[rule.a]\nx = 1\ny = \"z\"\n");
  Sets("only a mark", "\xEF\xBB\xBF", kA, "x = 1\n", "\xEF\xBB\xBF[rule.a]\nx = 1\n");
  Sets("after others", "[rule.b]\ny = 1\n", kA, "x = 1\n", "[rule.b]\ny = 1\n\n[rule.a]\nx = 1\n");
  Sets("after a blank line", "[rule.b]\ny = 1\n\n", kA, "x = 1\n", "[rule.b]\ny = 1\n\n[rule.a]\nx = 1\n");
  Sets("CRLF", "[rule.b]\r\ny = 1\r\n", kA, "x = 1\n", "[rule.b]\r\ny = 1\r\n\r\n[rule.a]\r\nx = 1\r\n");
  Sets("no last newline stays so", "[rule.b]\ny = 1", kA, "x = 1\n", "[rule.b]\ny = 1\n\n[rule.a]\nx = 1");
  Sets("after a comment", "# last words", kA, "", "# last words\n\n[rule.a]");
  Sets("a name that needs quotes", "", {"rule", "a b"}, "\"q r\" = 1\n", "[rule.\"a b\"]\n\"q r\" = 1\n");
  Sets("beside dotted ones", "rule.b.x = 1\n", kA, "x = 1\n", "rule.b.x = 1\n\n[rule.a]\nx = 1\n");
  Sets("a table as a field", "", kA, "pin_to = { space = \"W\", folder = [\"R\"] }\n", "[rule.a]\npin_to = { space = \"W\", folder = [\"R\"] }\n");
  Sets("a group that is only implied", "[menu.work.ci]\ntitle = \"C\"\n", {"menu", "work"}, "title = \"W\"\n", "[menu.work.ci]\ntitle = \"C\"\n\n[menu.work]\ntitle = \"W\"\n", kEntries);

  // One that is there.
  const std::string file = "# top\n\n# about a\n[rule.a] # one\n  site = 'x.com'   # which\n  # between\n  order = 5\n# after\n\n[rule.b]\ny = 1\n";
  Sets("same values", file, kA, "order = 5\nsite = \"x.com\"\n", file);
  Sets("one value", file, kA, "order = 6\nsite = \"x.com\"\n", "# top\n\n# about a\n[rule.a] # one\n  site = 'x.com'   # which\n  # between\n  order = 6\n# after\n\n[rule.b]\ny = 1\n");
  Sets("a key goes", file, kA, "order = 5\n", "# top\n\n# about a\n[rule.a] # one\n  # between\n  order = 5\n# after\n\n[rule.b]\ny = 1\n");
  Sets("keys come", file, kA, "order = 5\nsite = \"x.com\"\npeek = true\ntags = [\"t\"]\n",
       "# top\n\n# about a\n[rule.a] # one\n  site = 'x.com'   # which\n  # between\n  order = 5\n  peek = true\n  tags = [\"t\"]\n# after\n\n[rule.b]\ny = 1\n");
  Sets("the last key goes and one comes", file, kA, "site = \"y.com\"\npeek = true\n",
       "# top\n\n# about a\n[rule.a] # one\n  site = \"y.com\"   # which\n  # between\n  peek = true\n# after\n\n[rule.b]\ny = 1\n");
  Sets("nothing left", file, kA, "", "# top\n\n# about a\n[rule.a] # one\n  # between\n# after\n\n[rule.b]\ny = 1\n");
  Sets("into an empty one", "[rule.a]\n[rule.b]\n", kA, "x = 1\n", "[rule.a]\nx = 1\n[rule.b]\n");
  Sets("no last newline: add", "[rule.a]\nx = 1", kA, "x = 1\ny = 2\nz = 3\n", "[rule.a]\nx = 1\ny = 2\nz = 3");
  Sets("no last newline: swap", "[rule.a]\nx = 1", kA, "y = 2\n", "[rule.a]\ny = 2");
  Sets("no last newline: header", "[rule.a]", kA, "y = 2\n", "[rule.a]\ny = 2");
  Sets("mixed line ends stay", "[rule.a]\r\nx = 1\ny = 2\r\n", kA, "x = 3\ny = 2\n", "[rule.a]\r\nx = 3\ny = 2\r\n");
  Sets("another type", "[rule.a]\nx = 1\n", kA, "x = 1.0\n", "[rule.a]\nx = 1.0\n");
  Sets("a list over lines", "[rule.a]\nx = [\n  1,\n] # n\ny = 1\n", kA, "x = [2]\ny = 1\n", "[rule.a]\nx = [2] # n\ny = 1\n");
  Sets("other spelling of the key", "[rule.a]\n\"x\"=0x10\n'y' = 1\n", kA, "x = 16\ny = 2\n", "[rule.a]\n\"x\"=0x10\n'y' = 2\n");
  Sets("dotted field that stays", "[rule.a]\npin_to.space = \"W\"\nx = 1\n", kA, "pin_to = { space = \"W\" }\nx = 2\n", "[rule.a]\npin_to.space = \"W\"\nx = 2\n");
  Sets("a menu group with children", "[menu.work]\ntitle = \"W\"\nci = { title = \"C\" }\n[menu.work.x]\ntitle = \"X\"\n", {"menu", "work"}, "title = \"Z\"\norder = 1\n",
       "[menu.work]\ntitle = \"Z\"\nci = { title = \"C\" }\norder = 1\n[menu.work.x]\ntitle = \"X\"\n", kEntries);

  // Written in a way that is not edited, but already right.
  for (const char* text : {"rule = { a = { x = 1 } }\n", "rule.a.x = 1\n", "[rule]\na = { x = 1 }\n", "[rule]\na.x = 1\n"}) Sets("already right", text, kA, "x = 1\n", text);
  Sets("already right, in two places", "[rule.a]\n[rule.a.x]\ny = 1\n", kA, "x = { y = 1 }\n", "[rule.a]\n[rule.a.x]\ny = 1\n");
}

void TestRefusals() {
  g_section = "refusals";
  const Value one = T("x = 2\n");
  struct Written {
    const char* text;
    EditReason reason;
    TablesInside inside = kFields;
    bool remove = true;  // else only Set refuses: for Remove it is not there
  };
  const Written cases[] = {
      {"rule = { a = { x = 1 } }\n", EditReason::kInlineTable},
      {"[rule]\na = { x = 1 }\n", EditReason::kInlineTable},
      {"rule = { b = { x = 1 } }\n", EditReason::kInlineTable, kFields, false},
      {"rule.a.x = 1\n", EditReason::kDottedKeys},
      {"[rule]\na.x = 1\na.y = 2\n", EditReason::kDottedKeys},
      {"[rule]\na.x = 1\n[rule.a.z]\n", EditReason::kDottedKeys, kEntries},
      {"[[rule]]\nx = 1\n", EditReason::kArrayOfTables},
      {"[[rule.a]]\nx = 1\n", EditReason::kArrayOfTables},
      {"[[rule]]\n[rule.a]\nx = 1\n", EditReason::kArrayOfTables},
      {"[rule.a]\n[[rule.a.x]]\ny = 1\n", EditReason::kArrayOfTables},
      {"[rule.a]\n[[rule.a.x]]\ny = 1\n", EditReason::kArrayOfTables, kEntries},
      {"[rule.a]\nz = 1\n[rule.a.x]\ny = 1\n", EditReason::kSeveralPlaces},
      {"[rule.a.x]\ny = 1\n", EditReason::kSeveralPlaces},
      {"[rule]\na = 5\n", EditReason::kNameTaken},
      {"[rule]\na = [1]\n", EditReason::kNameTaken},
      {"rule = 5\n", EditReason::kNameTaken, kFields, false},
  };
  for (const Written& c : cases) {
    Refuses(c.text, SetTable(c.text, kA, one, c.inside), c.reason);
    if (c.remove) Refuses(c.text, RemoveTable(c.text, kA, c.inside), c.reason);
  }
  Refuses("implied", RemoveTable("[menu.work.ci]\ntitle = \"C\"\n", {"menu", "work"}, kEntries), EditReason::kImplied);
  Refuses("an inline child would go", RemoveTable("[menu.work]\ntitle = \"W\"\nci = { title = \"C\" }\n", {"menu", "work"}, kEntries), EditReason::kInlineTable);
  Refuses("a dotted child would go", RemoveTable("[menu.work]\ntitle = \"W\"\nci.title = \"C\"\n", {"menu", "work"}, kEntries), EditReason::kDottedKeys);
  Refuses("a field with a child's name", SetTable("[menu.work]\n[menu.work.title]\n", {"menu", "work"}, T("title = \"W\"\n"), kEntries), EditReason::kNameTaken);
  Refuses("a changed dotted field", SetTable("[rule.a]\npin_to.space = \"W\"\n", kA, T("pin_to = { space = \"V\" }\n"), kFields), EditReason::kDottedKeys);
  Refuses("a dotted field that goes", SetTable("[rule.a]\npin_to.space = \"W\"\n", kA, one, kFields), EditReason::kDottedKeys);
  // menu.x runs before menu.b only because of the row in it, which is written first.
  Refuses("the order of others", RemoveTable("[menu.x.row]\ncommand = \"tab.new\"\n[menu.b]\ntitle = \"B\"\n[menu.x]\ntitle = \"X\"\n", {"menu", "x", "row"}, kEntries), EditReason::kOrder);

  Refuses("a table inside it moves behind another", RemoveTable("[menu.user.jira]\n[menu.user.other]\n[menu.user.jira.board]\n", {"menu", "user", "jira"}, kEntries), EditReason::kOrder);
  Refuses("one beside it moves behind another", RemoveTable("[menu.tab.archive]\n[menu.site.x]\n[menu.tab.close]\n", {"menu", "tab", "archive"}, kEntries), EditReason::kOrder);

  // The file.
  const EditResult broken = SetTable("[rule.a]\nx = \n", kA, one, kFields);
  Refuses("does not parse", broken, EditReason::kDoesNotParse, EditStatus::kParseError);
  Check(broken.parse_error.line == 2, "the line of the mistake");
  Refuses("there twice", RemoveTable("[rule.a]\n[rule.a]\n", kA, kFields), EditReason::kDoesNotParse, EditStatus::kParseError);
  Refuses("too large already", RemoveTable(std::string((1u << 20) + 1, '\n'), kA, kFields), EditReason::kTooLarge, EditStatus::kParseError);
  const std::string full((1u << 20) - 8, '\n');
  Refuses("too large afterwards", SetTable(full, kA, one, kFields), EditReason::kTooLarge);
  std::string many = "l = [";
  for (int i = 0; i < 99997; ++i) many += "1,";
  many += "]\n";
  Check(SetTable(many, kA, T(""), kFields).status == EditStatus::kOk, "as many values as fit");
  Refuses("too many values", SetTable(many, kA, T("x = [1, 2]\n"), kFields), EditReason::kTooMany);
  Value lists = Value::MakeArray();
  for (int i = 0; i < 200000; ++i) lists.Append(Value::MakeArray());
  Value field = Value::MakeTable();
  field.Set("x", std::move(lists));
  Refuses("very many values", SetTable("", kA, field, kFields), EditReason::kTooMany);
  Refuses("too many values already", RemoveTable(many + "l2 = [1, 2, 3]\n", kA, kFields), EditReason::kTooMany, EditStatus::kParseError);

  // The arguments.
  Refuses("no path", RemoveTable("", {}, kFields), EditReason::kBadPath, EditStatus::kInvalidArgument);
  Refuses("no path", SetTable("", {}, one, kFields), EditReason::kBadPath, EditStatus::kInvalidArgument);
  Refuses("a name that is not UTF-8", SetTable("", {"rule", "\xFF"}, one, kFields), EditReason::kBadPath, EditStatus::kInvalidArgument);
  Refuses("too many parts", SetTable("", Path(65, "a"), one, kFields), EditReason::kTooDeep, EditStatus::kInvalidArgument);
  Refuses("too many parts", RemoveTable("", Path(65, "a"), kFields), EditReason::kTooDeep, EditStatus::kInvalidArgument);
  Check(RemoveTable("", Path(64, "a"), kFields).reason == EditReason::kNotThere, "as many parts as a file may have");
  const auto bad = [&](const char* name, Value value, EditReason reason = EditReason::kBadValue) {
    Value table = Value::MakeTable();
    table.Set("k", std::move(value));
    Refuses(name, SetTable("", kA, table, kFields), reason, EditStatus::kInvalidArgument);
  };
  Refuses("not a table", SetTable("", kA, Value::MakeInteger(1), kFields), EditReason::kBadValue, EditStatus::kInvalidArgument);
  Refuses("null", SetTable("", kA, Value::MakeNull(), kFields), EditReason::kBadValue, EditStatus::kInvalidArgument);
  bad("a null inside", Value::MakeNull());
  Value list = Value::MakeArray();
  list.Append(Value::MakeNull());
  bad("a null in a list", list);
  bad("text that is not UTF-8", Value::MakeString("\xC3"));
  Refuses("a table in a menu node", SetTable("", {"menu", "a"}, T("b = { title = \"B\" }\n"), kEntries), EditReason::kBadValue, EditStatus::kInvalidArgument);
  for (int depth = 58; depth < 68; ++depth) {
    Value nested = Value::MakeInteger(1);
    for (int i = 0; i < depth; ++i) {
      Value outer = Value::MakeArray();
      outer.Append(std::move(nested));
      nested = std::move(outer);
    }
    Value table = Value::MakeTable();
    table.Set("k", nested);
    const EditResult r = SetTable("", kA, table, kFields);
    // rule, a and k are three levels.
    if (depth + 3 <= 64) Check(r.status == EditStatus::kOk && r.changed, "deep, but it fits: " + std::to_string(depth) + " " + r.message);
    else Refuses("too deep", r, EditReason::kTooDeep, EditStatus::kInvalidArgument);
  }
}

// What the editor writes is what the reader of each file reads.
void TestReaders() {
  g_section = "readers";
  const std::string rules = "# mine\n\n[rule.first]\nsite = \"a.com\"\nspace = \"Work\"\n\n# prs\n[rule.prs]\nsite = [\"github.com\"]\ncontains = \"/pull/\"\npin_to = \"Work/Reviews\"\n";
  const Value wanted = T("contains = \"/pull/\"\nkeep_loaded = true\norder = -3\npin_to = { folder = [\"R/D\"], space = \"Lab\" }\nsite = \"github.com\"\ntag = [\"+pr\"]\n");
  EditResult r = SetTable(rules, {"rule", "prs"}, wanted, kFields);
  RulesResolved read = ResolveRules(Parse(r.text).value);
  Check(r.changed && read.warnings.empty() && read.rules.size() == 2 && read.rules[0].id == "prs" && read.rules[0].order == -3 && read.rules[0].keep_loaded == true &&
            read.rules[0].pin_to && read.rules[0].pin_to->space == "Lab" && read.rules[0].pin_to->folder == std::vector<std::string>{"R/D"} && read.rules[0].tags.size() == 1 &&
            read.rules[1] == ResolveRules(Parse(rules).value).rules[0],
        "rules.toml: a rule is changed\n" + r.text + (read.warnings.empty() ? "" : read.warnings[0]));
  r = SetTable(r.text, {"rule", "new-one"}, T("peek = true\nsite = \"b.com\"\n"), kFields);
  read = ResolveRules(Parse(r.text).value);
  Check(read.warnings.empty() && read.rules.size() == 3 && read.rules[2].id == "new-one" && read.rules[2].peek == true, "rules.toml: a rule is added last");
  r = RemoveTable(r.text, {"rule", "first"}, kFields);
  read = ResolveRules(Parse(r.text).value);
  Check(read.warnings.empty() && read.rules.size() == 2 && read.rules[0].id == "prs" && read.rules[1].id == "new-one", "rules.toml: a rule is removed");

  const std::string menus = "[menu.work]\ntitle = \"Work\"\n\n[menu.work.new]\ncommand = \"tab.new\"\n\n[menu.tab.archive]\ntitle = \"Done\"\n";
  const auto nodes = [](const std::string& text) {
    const MenusResolved m = ResolveMenus(Parse(text).value, {});
    std::string out;
    for (const MenuNode& n : m.nodes) out += n.id + "=" + n.title + (n.hidden ? "!" : "") + ";";
    return out + std::to_string(m.warnings.size());
  };
  Check(nodes(menus) == "work=Work;work.new=;tab.archive=Done;0", "menus.toml as it is: " + nodes(menus));
  r = SetTable(menus, {"menu", "work"}, T("aliases = [\"w\"]\ntitle = \"Job\"\n"), kEntries);
  Check(nodes(r.text) == "work=Job;work.new=;tab.archive=Done;0", "menus.toml: a group is changed: " + nodes(r.text));
  r = SetTable(r.text, {"menu", "tab", "archive"}, T("hidden = true\n"), kEntries);
  Check(nodes(r.text) == "work=Job;work.new=;tab.archive=!;0", "menus.toml: an override is changed: " + nodes(r.text));
  r = SetTable(r.text, {"menu", "work", "ci"}, T("title = \"CI\"\n"), kEntries);
  Check(nodes(r.text) == "work=Job;work.new=;work.ci=CI;tab.archive=!;0", "menus.toml: a group is added: " + nodes(r.text));
  r = RemoveTable(r.text, {"menu", "work", "new"}, kEntries);
  Check(nodes(r.text) == "work=Job;work.ci=CI;tab.archive=!;0", "menus.toml: a row is removed: " + nodes(r.text));

  const std::string layout = "[widget.timer]\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/timer\"\n\n[panel.notes]\nmod = \"sam.notes\"\n";
  r = SetTable(layout, {"widget", "timer"}, T("order = 2\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/short\"\n"), kFields);
  LayoutResolved shown = ResolveLayout(Parse(r.text).value, {});
  Check(shown.warnings.empty() && shown.widgets.size() == 1 && shown.widgets[0].mod_widget == "short" && shown.widgets[0].order == 2 && shown.panels.size() == 1, "layout.toml: a widget is changed\n" + r.text);
  r = SetTable(r.text, {"panel", "notes"}, T("mod = \"sam.notes\"\nside = \"left\"\nwidth = 400\n"), kFields);
  shown = ResolveLayout(Parse(r.text).value, {});
  Check(shown.warnings.empty() && shown.panels.size() == 1 && shown.panels[0].width == 400 && shown.panels[0].side == PanelSide::kLeft, "layout.toml: a panel is changed");
  r = RemoveTable(r.text, {"widget", "timer"}, kFields);
  shown = ResolveLayout(Parse(r.text).value, {});
  Check(shown.warnings.empty() && shown.widgets.empty() && shown.panels.size() == 1, "layout.toml: a widget is removed");

  const std::string mode = "title = \"Focus\"\n\n[settings.sidebar]\nside = \"right\"\n\n[rule.x]\nsite = \"x.com\"\nkeep_loaded = false\n";
  r = SetTable(mode, {"rule", "prs"}, T("disabled = true\n"), kFields);
  r = SetTable(r.text, {"settings", "sidebar"}, T("side = \"left\"\n"), kFields);
  r = SetTable(r.text, {"widget", "timer"}, T("hidden = true\n"), kFields);
  Mode on = ResolveMode("focus", Parse(r.text).value);
  Check(on.warnings.empty() && on.title == "Focus" && on.settings.size() == 1 && on.rules.size() == 1 && on.disabled_rules == std::vector<std::string>{"prs"} && on.hides.size() == 1,
        "a mode: its tables are set\n" + r.text + (on.warnings.empty() ? "" : on.warnings[0]));
  r = RemoveTable(r.text, {"rule", "x"}, kFields);
  r = RemoveTable(r.text, {"settings", "sidebar"}, kFields);
  on = ResolveMode("focus", Parse(r.text).value);
  Check(on.warnings.empty() && on.settings.empty() && on.rules.empty() && on.disabled_rules.size() == 1, "a mode: its tables are removed");
}

// ---- the random test ----

// One statement of a file the test writes: the test knows what it is, so the expected text needs no parser.
struct Line {
  enum Kind { kBlank, kComment, kHeader, kKey, kOther } kind = kBlank;
  std::string text;      // with its line end
  std::string id;        // kHeader, kKey: the entry
  std::string key;       // kKey
  std::string before, value, after;  // kKey: text == before + value + after
};

struct Rng {
  std::mt19937 engine;
  explicit Rng(uint32_t seed) : engine(seed) {}
  size_t Below(size_t n) { return engine() % n; }
  bool Chance(size_t percent) { return Below(100) < percent; }
  template <typename L>
  const auto& Pick(const L& list) { return list[Below(std::size(list))]; }
};

const char* const kRuleKeys[] = {"site", "order", "space", "keep_loaded", "tag", "title", "pin_to"};
const char* const kMenuKeys[] = {"title", "order", "hidden", "aliases"};

// Some ways to write a good value of a field; the parser is only asked what a value alone means.
std::string RandomValue(Rng& rng, const std::string& key) {
  static const char* const texts[] = {"\"a.com\"", "'b.com'", "\"\\u0063.com\"", "\"\"\"\nd.com\"\"\"", "'''e.com'''"};
  if (key == "order") return std::vector<std::string>{"0", "-7", "0x10", "1_000", "+3"}[rng.Below(5)];
  if (key == "keep_loaded" || key == "hidden") return rng.Chance(50) ? "true" : "false";
  if (key == "tag") return std::vector<std::string>{"[\"+a\"]", "[ '+a', # one\n  \"+b\",\n  # [rule.b]\n]", "[\n\n'-c']"}[rng.Below(3)];
  if (key == "aliases") return std::vector<std::string>{"[\"a\"]", "[ 'a', # one\n  \"b\",\n  # [menu.b]\n]", "[]"}[rng.Below(3)];
  if (key == "pin_to") return std::vector<std::string>{"\"Work/A\"", "{space=\"W\"}", "{ space = 'W', folder = [ 'x', \"y\" ] }"}[rng.Below(3)];
  if (key == "title") return std::vector<std::string>{"\"T # no\"", "'[rule.a]'", "\"\"\"\\\n   x = 1\"\"\""}[rng.Below(3)];
  return rng.Pick(texts);
}

Value Meaning(const std::string& literal) {
  const ParseResult r = Parse("v = " + literal + "\n");
  Check(r.ok, "test literal " + literal);
  return r.ok ? r.value.item(0) : Value();
}

std::string Text(const std::vector<Line>& lines) {
  std::string out;
  for (const Line& line : lines) out += line.text;
  return out;
}

Path PathOf(const std::string& table, const std::string& id) {
  Path path{table};
  size_t at = 0;
  for (size_t dot; (dot = id.find('.', at)) != std::string::npos; at = dot + 1) path.push_back(id.substr(at, dot - at));
  path.push_back(id.substr(at));
  return path;
}

// The ids as a reader comes by them: a table stands where the file first names it, with everything in it. `at` is where the part looked at begins in each id.
std::vector<std::string> AsRead(const std::vector<std::string>& order, size_t at = 0) {
  std::vector<std::string> out, parts;
  for (const std::string& id : order) {
    const std::string part = id.substr(at, id.find('.', at) - at);
    if (std::find(parts.begin(), parts.end(), part) == parts.end()) parts.push_back(part);
  }
  for (const std::string& part : parts) {
    std::vector<std::string> inside;
    for (const std::string& id : order) {
      if (id.substr(at) == part) out.push_back(id);
      else if (id.compare(at, part.size() + 1, part + ".") == 0) inside.push_back(id);
    }
    const std::vector<std::string> below = inside.empty() ? inside : AsRead(inside, at + part.size() + 1);
    out.insert(out.end(), below.begin(), below.end());
  }
  return out;
}

void TestRandom(uint32_t seed, int rounds, const char* table, TablesInside inside) {
  Rng rng(seed);
  const bool menus = inside == kEntries;
  const std::vector<std::string> ids = menus ? std::vector<std::string>{"work", "work.ci", "work.ci.rerun", "home", "home.x", "tab.archive", "tab.close"}
                                             : std::vector<std::string>{"a", "b", "c-1", "d_2", "e"};
  const std::vector<std::string> keys = menus ? std::vector<std::string>(std::begin(kMenuKeys), std::end(kMenuKeys)) : std::vector<std::string>(std::begin(kRuleKeys), std::end(kRuleKeys));
  size_t changed = 0, order_refused = 0;
  for (int round = 0; round < rounds; ++round) {
    // A file.
    const size_t ends = rng.Below(4);  // LF, CRLF, mixed, LF without the last
    const auto eol = [&] { return std::string(ends == 1 || (ends == 2 && rng.Chance(50)) ? "\r\n" : "\n"); };
    const auto indent = [&] { return std::vector<std::string>{"", "", "", "  ", "\t"}[rng.Below(5)]; };
    std::vector<Line> lines;
    const auto filler = [&](size_t percent) {
      while (rng.Chance(percent)) {
        Line line;
        line.kind = rng.Chance(50) ? Line::kBlank : Line::kComment;
        line.text = indent() + (line.kind == Line::kBlank ? "" : std::vector<std::string>{"# note", "#[rule.a]", "# \"\"\" x = 1", "#"}[rng.Below(4)]) + eol();
        lines.push_back(line);
      }
    };
    filler(40);
    if (rng.Chance(20)) lines.push_back({Line::kOther, "other = [ 1,\n# 2\n]" + eol(), "", "", "", "", ""});
    std::vector<std::string> order = ids;
    std::shuffle(order.begin(), order.end(), rng.engine);
    order.resize(rng.Below(order.size() + 1));
    std::map<std::string, std::map<std::string, Value>> model;
    for (const std::string& id : order) {
      filler(45);
      Line header;
      header.kind = Line::kHeader;
      header.id = id;
      const bool quote = rng.Chance(20);
      std::string name;
      for (const std::string& part : PathOf(table, id)) name += (name.empty() ? "" : quote ? " . " : ".") + (quote ? "\"" + part + "\"" : part);
      header.text = indent() + "[" + (quote ? " " : "") + name + "]" + (rng.Chance(20) ? " # [x]" : "") + eol();
      lines.push_back(header);
      model[id];
      std::vector<std::string> fields = keys;
      std::shuffle(fields.begin(), fields.end(), rng.engine);
      fields.resize(rng.Below(fields.size() + 1));
      for (const std::string& key : fields) {
        filler(25);
        Line line;
        line.kind = Line::kKey;
        line.id = id;
        line.key = key;
        line.before = indent() + (rng.Chance(20) ? "'" + key + "'" : key) + (rng.Chance(20) ? "=" : " = ");
        line.value = RandomValue(rng, key);
        line.after = (rng.Chance(25) ? "  # why ' \"" : "") + eol();
        line.text = line.before + line.value + line.after;
        lines.push_back(line);
        model[id].emplace(key, Meaning(line.value));
      }
    }
    filler(40);
    if (ends == 3 && !lines.empty()) {
      Line& last = lines.back();
      last.text.pop_back();
      if (last.kind == Line::kKey) last.after.pop_back();
      if (last.text.empty()) lines.pop_back();
    }
    const std::string mark = rng.Chance(15) ? "\xEF\xBB\xBF" : "";
    const std::string text = mark + Text(lines);
    const std::string where = "seed " + std::to_string(seed) + " round " + std::to_string(round) + "\n" + text + "\n---";

    const std::string& id = rng.Pick(ids);
    const Path path = PathOf(table, id);
    const bool there = model.contains(id);
    const bool implied = !there && std::any_of(order.begin(), order.end(), [&](const std::string& other) { return other.starts_with(id + "."); });
    EditResult r;
    std::string want;
    auto after = model;
    if (rng.Chance(40)) {
      r = RemoveTable(text, path, inside);
      if (!there) {
        Check(implied ? r.reason == EditReason::kImplied : r.status == EditStatus::kOk && !r.changed && r.text == text && r.reason == EditReason::kNotThere, "remove what is not there: " + where);
        continue;
      }
      std::vector<std::string> stay = AsRead(order), left = order;
      std::erase(stay, id);
      std::erase(left, id);
      Check((r.reason == EditReason::kOrder) == (stay != AsRead(left)), "refused exactly when what stays would be read in another order: " + where);
      if (r.reason == EditReason::kOrder) {
        ++order_refused;
        continue;
      }
      after.erase(id);
      size_t header = 0, last = 0;
      for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].id != id) continue;
        if (lines[i].kind == Line::kHeader) header = i;
        last = i;
      }
      size_t first = header;
      while (first > 0 && lines[first - 1].kind == Line::kComment) --first;
      if (first == 0) first = header;
      std::vector<Line> kept = lines;
      kept.erase(kept.begin() + static_cast<std::ptrdiff_t>(first), kept.begin() + static_cast<std::ptrdiff_t>(last) + 1);
      want = mark + Text(kept);
    } else {
      // Some of the fields it has, changed or not, and some others.
      std::map<std::string, std::string> literals;
      Value wanted = Value::MakeTable();
      std::vector<std::string> fields = keys;
      std::shuffle(fields.begin(), fields.end(), rng.engine);
      const bool all_same = there && rng.Chance(15);
      after[id].clear();
      for (const std::string& key : fields) {
        const auto old = there ? model[id].find(key) : model[id].end();
        const bool has = there && old != model[id].end();
        if (all_same ? !has : rng.Chance(40)) continue;
        const Value value = has && (all_same || rng.Chance(50)) ? old->second : Meaning(RandomValue(rng, key));
        wanted.Set(key, value);
        after[id].emplace(key, value);
        std::string literal;
        Serialize(value, &literal);
        literals[key] = literal;
      }
      r = SetTable(text, path, wanted, inside);
      const size_t line_end = text.find('\n');
      const std::string end = line_end != std::string::npos && line_end > 0 && text[line_end - 1] == '\r' ? "\r\n" : "\n";
      const bool open = !lines.empty() && lines.back().text.back() != '\n';
      if (!there && implied && wanted.size() == 0) {
        want = text;
        after = model;
      } else if (!there) {
        want = text + (open ? end : "");
        if (!lines.empty() && (lines.back().kind != Line::kBlank)) want += end;
        std::string name;
        for (const std::string& part : path) name += (name.empty() ? "" : ".") + part;
        want += "[" + name + "]" + end;
        for (size_t i = 0; i < wanted.size(); ++i) want += wanted.key(i) + " = " + literals[wanted.key(i)] + end;
        if (open) want.resize(want.size() - end.size());
      } else {
        size_t last = 0;
        std::string lead;
        for (size_t i = 0; i < lines.size(); ++i) {
          if (lines[i].id != id) continue;
          last = i;
          if (lines[i].kind == Line::kKey) lead = lines[i].before.substr(0, lines[i].before.find_first_not_of(" \t"));
        }
        std::string add;
        for (size_t i = 0; i < wanted.size(); ++i) {
          if (!model[id].contains(wanted.key(i))) add += lead + wanted.key(i) + " = " + literals[wanted.key(i)] + end;
        }
        want = mark;
        for (size_t i = 0; i < lines.size(); ++i) {
          const Line& line = lines[i];
          bool gone = false;
          if (line.kind == Line::kKey && line.id == id) {
            const Value* value = wanted.Find(line.key);
            gone = !value;
            if (value) want += line.before + (Equivalent(*value, model[id][line.key]) ? line.value : literals[line.key]) + line.after;
          } else {
            want += line.text;
          }
          if (i == last && !add.empty()) {
            const bool at_open_end = open && i + 1 == lines.size();
            if (at_open_end && !gone) want += end;
            want += add;
            if (at_open_end) want.resize(want.size() - end.size());
          }
        }
      }
    }
    Check(r.status == EditStatus::kOk && r.changed == (want != text), "edited (" + r.message + "): " + where);
    CheckText(r.text, want, where);
    changed += r.changed;

    // What the file now says, field by field, against the test's own record of it.
    const ParseResult parsed = Parse(r.text);
    size_t fields = 0, expected_fields = 0;
    for (const auto& [name, values] : after) {
      const Value* now = parsed.value.Get(PathOf(table, name));
      Check(now && now->IsTable(), name + " is there: " + where);
      if (!now) continue;
      for (const auto& [key, value] : values) {
        ++expected_fields;
        const Value* field = now->Find(key);
        Check(field && Equivalent(*field, value), name + "." + key + ": " + where);
      }
    }
    std::vector<const Value*> stack;
    if (const Value* all = parsed.value.Find(table)) stack.push_back(all);
    while (!stack.empty()) {
      const Value* node = stack.back();
      stack.pop_back();
      for (size_t i = 0; i < node->size(); ++i) {
        if (node->item(i).IsTable() && node->key(i) != "pin_to") stack.push_back(&node->item(i));
        else ++fields;
      }
    }
    Check(parsed.ok && fields == expected_fields, "no field more: " + where);

    // The real reader: what it says of every other entry is what it said before.
    if (!menus) {
      const auto others = [&](const std::string& toml) {
        std::vector<Rule> rules = ResolveRules(Parse(toml).value).rules;
        std::erase_if(rules, [&](const Rule& rule) { return rule.id == id; });
        return rules;
      };
      Check(others(text) == others(r.text), "the other rules read as before: " + where);
    }
  }
  Check(changed > static_cast<size_t>(rounds) / 3, "the random test changes files: " + std::to_string(changed));
  Check(!menus || order_refused > 0, "the random test meets the order rule");
}

// Texts with a byte or a piece broken: an edit either refuses or does exactly one thing.
void Flatten(const Value& value, const std::string& at, std::map<std::string, std::string>* out) {
  if (value.IsTable()) {
    out->emplace(at, "table");
    for (size_t i = 0; i < value.size(); ++i) Flatten(value.item(i), at + "/" + value.key(i), out);
    return;
  }
  std::string text;
  Serialize(value, &text);
  (*out)[at] = text;
}

void TestBroken(uint32_t seed, int rounds) {
  Rng rng(seed);
  const std::string base =
      "# top\n[rule.a]\nsite = \"a.com\" # s\n\n# about b\n[rule.b]\nl = [ 1, 2 ]\nq = { z = 1 }\n[rule.b.c]\nx = 1\n[[list]]\ny = 1\n[rule]\nd.e = 1\n[rule.f]\ns = '''\n[rule.a]\n'''\n";
  const std::string pieces[] = {"[", "]", "[[", "]]", "\"", "'", "\"\"\"", "'''", "#", "\n", "\r\n", "\r", "=", ".", ",", "{", "}", "rule.a", "[rule.b]\n", "[rule.a.x]\n", "a.b = 1\n", "\xEF\xBB\xBF", std::string(1, '\0'), "\xC3", "\\"};
  const Value wanted = T("n = 1\nsite = \"z\"\n");
  size_t ok = 0;
  for (int round = 0; round < rounds; ++round) {
    std::string text = base;
    for (size_t n = 1 + rng.Below(3); n > 0; --n) {
      const size_t at = rng.Below(text.size() + 1);
      if (rng.Chance(40)) text.erase(at, 1 + rng.Below(12));
      else text.insert(at, rng.Pick(pieces));
    }
    const Path path = std::vector<Path>{kA, kB, {"rule", "f"}, {"rule"}, {"rule", "b", "c"}, {"new", "one"}}[rng.Below(6)];
    const TablesInside inside = rng.Chance(50) ? kFields : kEntries;
    const bool remove = rng.Chance(50);
    const EditResult r = remove ? RemoveTable(text, path, inside) : SetTable(text, path, wanted, inside);
    const std::string where = "seed " + std::to_string(seed) + " round " + std::to_string(round) + "\n" + text + "\n--- got\n" + r.text;
    const ParseResult before = Parse(text);
    Check(r.status != EditStatus::kSelfCheckFailed, "never fails its own check (" + r.message + "): " + where);
    if (r.status != EditStatus::kOk) {
      Check(r.text.empty() && r.reason != EditReason::kNone && !r.message.empty() && before.ok == (r.reason != EditReason::kDoesNotParse), "a refusal: " + where);
      continue;
    }
    ++ok;
    const ParseResult after = Parse(r.text);
    Check(before.ok && after.ok, "parses: " + where);
    // Everything that is not the entry's is there as before. A table above it that held nothing else may go or come.
    std::map<std::string, std::string> a, b;
    Flatten(before.value, "", &a);
    Flatten(after.value, "", &b);
    std::string name;
    for (const std::string& part : path) {
      name += "/" + part;
      a.erase(name);
      b.erase(name);
    }
    const auto drop_own = [&](std::map<std::string, std::string>* all, const Value& root) {
      const Value* node = root.Get(path);
      if (!node || !node->IsTable()) return;
      for (size_t i = 0; i < node->size(); ++i) {
        if (inside == kEntries && node->item(i).IsTable()) continue;
        const std::string own = name + "/" + node->key(i);
        std::erase_if(*all, [&](const auto& item) { return item.first == own || item.first.starts_with(own + "/"); });
      }
    };
    drop_own(&a, before.value);
    drop_own(&b, after.value);
    Check(a == b, "everything else is as before: " + where);
    if (!remove) {
      const Value* now = after.value.Get(path);
      Check(now && now->Find("n") && now->Find("site") && now->Find("site")->IsString() && now->Find("site")->string_value() == "z", "it holds what was asked for: " + where);
    } else if (r.changed) {
      // One run of bytes was taken out.
      size_t head = 0;
      while (head < r.text.size() && r.text[head] == text[head]) ++head;
      const size_t tail = r.text.size() - head;
      Check(r.text.size() < text.size() && text.compare(text.size() - tail, tail, r.text, head, tail) == 0, "one piece less: " + where);
    }
  }
  Check(ok > static_cast<size_t>(rounds) / 20, "some of the broken texts still parse: " + std::to_string(ok));
}

void TestLarge() {
  g_section = "large";
  const auto start = std::chrono::steady_clock::now();
  std::string comments = "[rule.b]\n\n";
  while (comments.size() < 1040000) comments += "#\n";
  Removes("a megabyte of comments above it", comments + "[rule.a]\nx = 1\n", kA, "[rule.b]\n\n");

  std::string tables;
  for (int i = 0; tables.size() < 1000000; ++i) tables += "[rule.r" + std::to_string(i) + "]\nx = 1\n\n";
  EditResult r = RemoveTable(tables, {"rule", "r20000"}, kFields);
  Check(r.changed && r.text.size() + 20 == tables.size(), "one of very many tables: " + std::to_string(tables.size() - r.text.size()));
  Check(SetTable(tables, {"rule", "r20000"}, T("x = 2\ny = 3\n"), kFields).changed, "one of very many tables is set");

  // One table with very many keys, all of which go and come.
  std::string wide = "[rule.a]\n";
  Value other = Value::MakeTable(), same = Value::MakeTable();
  for (int i = 0; i < 40000; ++i) {
    wide += "k" + std::to_string(i) + " = 1\n";
    other.Set("n" + std::to_string(i), Value::MakeInteger(1));
    same.Set("k" + std::to_string(i), Value::MakeInteger(2));
  }
  Check(SetTable(wide, kA, other, kFields).changed && SetTable(wide, kA, same, kFields).changed && RemoveTable(wide, kA, kFields).text.empty(), "a table with very many keys");

  // A long name over many keys, and beside many headers.
  const std::string name(300000, 'n');
  std::string named = "[rule." + name + "]\n";
  for (int i = 0; i < 20000; ++i) named += "k" + std::to_string(i) + "=1\n";
  Check(RemoveTable(named, {"rule", name}, kFields).text.empty(), "a long name");
  std::string deep = "[a";
  for (int i = 1; i < 64; ++i) deep += ".a";
  deep += "]\n";
  Check(RemoveTable(deep, Path(64, "a"), kEntries).text.empty(), "as deep as it goes");

  // A field over very many lines that does not change, beside one that does.
  std::string dotted = "[rule.a]\n";
  Value nested_field = Value::MakeTable();
  for (int i = 0; i < 45000; ++i) {
    dotted += "nested.k" + std::to_string(i) + " = 0\n";
    nested_field.Set("k" + std::to_string(i), Value::MakeInteger(0));
  }
  Value both = Value::MakeTable();
  both.Set("nested", nested_field);
  both.Set("x", Value::MakeInteger(2));
  const auto dotted_start = std::chrono::steady_clock::now();
  r = SetTable(dotted + "x = 1\n", kA, both, kFields);
  const auto dotted_took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - dotted_start).count();
  Check(r.text == dotted + "x = 2\n" && dotted_took < 10000, "a field over very many lines: " + r.message + " " + std::to_string(dotted_took) + " ms");

  // The indentation of the last line, on very many new ones: 4 GB, if it were made.
  Value keys = Value::MakeTable();
  keys.Set("x", Value::MakeInteger(1));
  for (int i = 0; i < 10000; ++i) keys.Set("k" + std::to_string(i), Value::MakeInteger(1));
  const auto indent_start = std::chrono::steady_clock::now();
  Refuses("a very long indentation", SetTable("[rule.a]\n" + std::string(400000, ' ') + "x = 1\n", kA, keys, kFields), EditReason::kTooLarge);
  const auto indent_took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - indent_start).count();
  Check(indent_took < 1000, "it is refused before the text is made: " + std::to_string(indent_took) + " ms");
  // The size is known to the byte.
  for (const char* end : {"\n", ""}) {
    const std::string small = "[rule.a]\n" + std::string(1000, ' ') + "y = 1" + end;
    const size_t line = 1000 + 5 + 1;  // the indentation, "x = 1" and a line end
    const std::string room = "#" + std::string((1u << 20) - small.size() - line - 2, 'c') + "\n";
    Check(SetTable(room + small, kA, T("x = 1\ny = 1\n"), kFields).text.size() == 1u << 20, "exactly as large as a file may be");
    Refuses("a byte more", SetTable("#" + room + small, kA, T("x = 1\ny = 1\n"), kFields), EditReason::kTooLarge);
  }
  for (const char* open : {"[", "{a=", "a.", "[["}) {
    std::string nested = "x = ";
    while (nested.size() < 1000000) nested += open;
    // "x = a." is no value; the others go deeper than the parser does.
    const bool no_value = std::string(open) == "a.";
    Refuses("nested without an end", RemoveTable(nested, kA, kFields), no_value ? EditReason::kDoesNotParse : EditReason::kTooDeep, EditStatus::kParseError);
  }
  const auto took = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
  Check(took < 60, "large files take " + std::to_string(took) + " s");
}

}  // namespace

int main() {
  TestRemove();
  TestSet();
  TestRefusals();
  TestReaders();
  g_section = "random";
  for (uint32_t seed = 1; seed <= 4; ++seed) {
    TestRandom(seed, 3000, "rule", kFields);
    TestRandom(seed + 100, 3000, "menu", kEntries);
  }
  g_section = "broken";
  for (uint32_t seed = 1; seed <= 4; ++seed) TestBroken(seed, 5000);
  TestLarge();
  std::printf("table_edit_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
