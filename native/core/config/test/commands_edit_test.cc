// Copyright 2026 Crescent Authors. MIT License.
// Tests for the edits of one entry of commands.jsonc (commands_edit.h): byte-for-byte cases for commas, comments and layouts, every refusal with its reason, the real reader
// of the file, two seeded random tests (one that knows the exact text to expect, one with entries, commas and comments anywhere, read back by a reader of its own),
// broken text, and large files with a time limit.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_edit.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"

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

Value J(const std::string& text) {
  const ParseResult r = ParseJsonc(text);
  Check(r.ok, "test value parses: " + text);
  return r.value;
}

// An entry that reads cleanly, as the editor writes it.
std::string Entry(const std::string& name, const std::string& path = "") {
  return "{ \"id\": \"user." + name + "\", \"title\": \"" + name + "\", \"url\": \"https://x.com/" + path + "\" }";
}

void Removes(const char* name, const std::string& before, const std::string& id, const std::string& after) {
  const EditResult r = RemoveCommandEntry(before, id);
  Check(r.status == EditStatus::kOk && r.changed && r.reason == EditReason::kNone, std::string(name) + ": removed (" + r.message + ")");
  CheckText(r.text, after, name);
  const EditResult again = RemoveCommandEntry(r.text, id);
  Check(again.status == EditStatus::kOk && !again.changed && again.text == r.text && again.reason == EditReason::kNotThere, std::string(name) + ": then it is not there");
}

// Several at once are what one after the other gives, wherever the list stands and however it is written.
void AddsLikeOneByOne(const char* name, const std::string& before, const std::string& entry) {
  const std::vector<Value> entries = {J(entry), J(Entry("more1")), J(Entry("more2"))};
  if (RemoveCommandEntry(before, entries[0].Find("id")->string_value()).changed) {
    const EditResult taken = AddCommandEntries(before, {entries[1], entries[0]});
    Check(taken.status == EditStatus::kUnsupported && taken.reason == EditReason::kNameTaken && taken.text.empty(), std::string(name) + ": an id that is there is not added");
    return;
  }
  std::string text = before;
  for (const Value& one : entries) text = SetCommandEntry(text, one).text;
  const EditResult all = AddCommandEntries(before, entries);
  Check(all.status == EditStatus::kOk && all.changed, std::string(name) + ": several added (" + all.message + ")");
  CheckText(all.text, text, std::string(name) + ": several at once");
}

void Sets(const char* name, const std::string& before, const std::string& entry, const std::string& after) {
  if (entry.find("user.later") == std::string::npos) AddsLikeOneByOne(name, before, entry);
  const EditResult r = SetCommandEntry(before, J(entry));
  Check(r.status == EditStatus::kOk && r.reason == EditReason::kNone, std::string(name) + ": set (" + r.message + ")");
  CheckText(r.text, after, name);
  Check(r.changed == (before != after), std::string(name) + ": changed flag");
  const EditResult again = SetCommandEntry(r.text, J(entry));
  Check(again.status == EditStatus::kOk && !again.changed && again.text == r.text, std::string(name) + ": setting twice changes nothing");
}

void Refuses(const std::string& name, const EditResult& r, EditReason reason, EditStatus status = EditStatus::kUnsupported) {
  Check(r.status == status && r.reason == reason && r.text.empty() && !r.changed && !r.message.empty(),
        name + ": refused, got status " + std::to_string(static_cast<int>(r.status)) + " reason " + std::to_string(static_cast<int>(r.reason)) + " (" + r.message + ")");
}

const std::string kA = Entry("a"), kB = Entry("b"), kC = Entry("c"), kNew = Entry("new");

void TestRemove() {
  g_section = "remove";
  const std::string head = "// mine\n{\n  \"commands\": [\n", tail = "  ]\n}\n";
  const auto file = [&](const std::string& body) { return head + body + tail; };
  Removes("the first", file("    " + kA + ",\n    " + kB + "\n"), "user.a", file("    " + kB + "\n"));
  Removes("in the middle", file("    " + kA + ",\n    " + kB + ",\n    " + kC + "\n"), "user.b", file("    " + kA + ",\n    " + kC + "\n"));
  Removes("the last, no comma behind it", file("    " + kA + ",\n    " + kB + "\n"), "user.b", file("    " + kA + "\n"));
  Removes("the last, with a comma", file("    " + kA + ",\n    " + kB + ",\n"), "user.b", file("    " + kA + ",\n"));
  Removes("the only one", file("    " + kA + "\n"), "user.a", file(""));
  Removes("the only one, with a comma", file("    " + kA + ",\n"), "user.a", file(""));
  Removes("one over lines", file("    " + kA + ",\n    {\n      // in it\n      \"id\": \"user.b\",\n      \"title\": \"B\"\n    },\n    " + kC + "\n"), "user.b", file("    " + kA + ",\n    " + kC + "\n"));

  // Comments.
  Removes("above it", file("    " + kA + ",\n\n    // keep\n\n    // about b\n    /* and\n more */ // so\n    " + kB + ", // behind b\n    // about c\n    " + kC + "\n"), "user.b",
          file("    " + kA + ",\n\n    // keep\n\n    // about c\n    " + kC + "\n"));
  Removes("behind the one before", file("    " + kA + ", // about a\n    // about b\n    " + kB + "\n"), "user.b", file("    " + kA + " // about a\n"));
  Removes("the first lines of the list stay", file("    // my list\n    " + kA + ",\n    " + kB + "\n"), "user.a", file("    // my list\n    " + kB + "\n"));
  Removes("the first lines, with a blank line above", file("\n    // about a\n    " + kA + ",\n    " + kB + "\n"), "user.a", file("\n    " + kB + "\n"));
  Removes("behind the bracket", "{\"commands\": [ // list\n  // about a\n  " + kA + "\n]}", "user.a", "{\"commands\": [ // list\n  // about a\n]}");
  Removes("below it", file("    " + kA + ",\n    // off: " + kB + "\n\n    " + kC + "\n"), "user.a", file("    // off: " + kB + "\n\n    " + kC + "\n"));
  Removes("one that goes on below stays", file("    " + kA + ", /* a\n    b */\n    " + kB + "\n"), "user.a", file("    /* a\n    b */\n    " + kB + "\n"));
  Removes("beside it on its line", file("    /* a */ " + kA + ",\n    " + kB + "\n"), "user.a", file("    /* a */\n    " + kB + "\n"));
  Removes("behind two on a line", file("    " + kA + ", " + kB + ", // both\n    " + kC + "\n"), "user.b", file("    " + kA + ", // both\n    " + kC + "\n"));

  // On one line.
  const auto line = [](const std::string& body) { return "{\"commands\": [" + body + "]}"; };
  Removes("one line, first", line(kA + ", " + kB + ", " + kC), "user.a", line(kB + ", " + kC));
  Removes("one line, middle", line(kA + ", " + kB + ", " + kC), "user.b", line(kA + ", " + kC));
  Removes("one line, last", line(kA + ", " + kB), "user.b", line(kA));
  Removes("one line, last with a comma", line(kA + "," + kB + ","), "user.b", line(kA + ","));
  Removes("one line, last with a space behind it", line(kA + ", " + kB + " "), "user.b", line(kA + " "));
  Removes("one line, alone", line(" " + kA + " "), "user.a", line(" "));
  Removes("a comment before the comma", line(kA + " /*x*/ , " + kB), "user.a", line("/*x*/  " + kB));
  Removes("a comment before the last", line(kA + ", /*x*/ " + kB), "user.b", line(kA + " /*x*/"));
  Removes("a comment on the comma's line", "{\"commands\":[\n{\"id\":\"user.a\"}\n, /* keep */\n{\"id\":\"user.b\"}\n]}", "user.b", "{\"commands\":[\n{\"id\":\"user.a\"}\n /* keep */\n]}");
  Removes("a comment before the comma on its line", "{\"commands\":[\n{\"id\":\"user.a\"}\n/* keep */ ,\n// b\n{\"id\":\"user.b\"}\n]}", "user.b", "{\"commands\":[\n{\"id\":\"user.a\"}\n/* keep */ \n]}");
  Removes("bracket, brace", "{\"commands\": [{\n  \"id\": \"user.a\"\n}, {\n  \"id\": \"user.b\"\n}]}", "user.b", "{\"commands\": [{\n  \"id\": \"user.a\"\n}]}");
  Removes("bracket, brace, first", "{\"commands\": [{\n  \"id\": \"user.a\"\n}, {\n  \"id\": \"user.b\"\n}]}", "user.a", "{\"commands\": [{\n  \"id\": \"user.b\"\n}]}");

  // Commas at the start of a line.
  const std::string first = "[\n    " + kA, second = "\n  , " + kB, third = "\n  , " + kC;
  Removes("comma first, last", "{\"commands\": " + first + second + "\n]}", "user.b", "{\"commands\": " + first + "\n]}");
  Removes("comma first, middle", "{\"commands\": " + first + second + third + "\n]}", "user.b", "{\"commands\": " + first + third + "\n]}");
  Removes("comma first, first", "{\"commands\": " + first + second + "\n]}", "user.a", "{\"commands\": [\n   " + kB + "\n]}");

  // Line ends and marks.
  Removes("CRLF", "\xEF\xBB\xBF{\r\n\"commands\": [\r\n" + kA + ",\r\n\r\n// b\r\n" + kB + "\r\n]\r\n}", "user.b", "\xEF\xBB\xBF{\r\n\"commands\": [\r\n" + kA + "\r\n\r\n]\r\n}");
  Removes("CR", "{\"commands\": [\r" + kA + ",\r// b\r" + kB + ",\r]}", "user.b", "{\"commands\": [\r" + kA + ",\r]}");
  Removes("mixed", "{\"commands\": [\r\n" + kA + ",\n" + kB + ",\r\n" + kC + "\n]}", "user.b", "{\"commands\": [\r\n" + kA + ",\n" + kC + "\n]}");
  Removes("an id written with escapes, beside things that are no entries", "{\"commands\": [null, 5, {\"id\": 5}, {\"id\": \"user\\u002ea\"}, []], \"x\": null}", "user.a",
          "{\"commands\": [null, 5, {\"id\": 5}, []], \"x\": null}");

  for (const char* text : {"", "// nothing", "{}", "{\"commands\": []}", "{\"commands\": [{\"id\": \"user.ab\"}, {\"id\": [\"user.a\"]}]}", "{\"other\": [{\"id\": \"user.a\"}]}"}) {
    const EditResult r = RemoveCommandEntry(text, "user.a");
    Check(r.status == EditStatus::kOk && !r.changed && r.text == text && r.reason == EditReason::kNotThere, std::string("not there: ") + text + r.message);
  }
}

void TestSet() {
  g_section = "set";
  const std::string made = "{\n  \"commands\": [\n    " + kNew + "\n  ]\n}";
  Sets("an empty file", "", kNew, made + "\n");
  Sets("only a mark", "\xEF\xBB\xBF", kNew, "\xEF\xBB\xBF" + made + "\n");
  Sets("only a comment", "// mine\n", kNew, "// mine\n" + made + "\n");
  Sets("only a comment, no line end", "// mine", kNew, "// mine\n" + made);
  Sets("only a comment, CRLF", "// mine\r\n", kNew, "// mine\r\n{\r\n  \"commands\": [\r\n    " + kNew + "\r\n  ]\r\n}\r\n");
  Sets("an empty object", "{}", kNew, "{\n  \"commands\": [\n    " + kNew + "\n  ]\n}");
  Sets("an empty object over lines", "{\n}\n", kNew, made + "\n");
  Sets("beside another key", "{\n  \"$schema\": \"x\" // s\n}\n", kNew, "{\n  \"$schema\": \"x\", // s\n  \"commands\": [\n    " + kNew + "\n  ]\n}\n");
  Sets("beside another key, with a comma", "{\n\t\"a\": 1,\n}\n", kNew, "{\n\t\"a\": 1,\n\t\"commands\": [\n\t\t" + kNew + "\n\t],\n}\n");
  Sets("beside another key on one line", "{\"a\": 1}", kNew, "{\"a\": 1, \"commands\": [\n  " + kNew + "\n]}");
  Sets("an empty list", "{\"commands\": []}", kNew, "{\"commands\": [\n  " + kNew + "\n]}");
  Sets("an empty list over lines", "{\n  \"commands\": [\n    // none yet\n  ]\n}\n", kNew, "{\n  \"commands\": [\n    // none yet\n    " + kNew + "\n  ]\n}\n");

  Sets("null in the place of the list", "// mine\n{\n  // none yet\n  \"commands\" : /* a */ null, // b\n  \"x\": null\n}\n", kNew, "// mine\n{\n  // none yet\n  \"commands\" : /* a */ [\n    " + kNew + "\n  ], // b\n  \"x\": null\n}\n");
  Sets("null, and the key in escapes", "{\"comm\\u0061nds\": null}", kNew, "{\"comm\\u0061nds\": [\n  " + kNew + "\n]}");
  Check(RemoveCommandEntry("{\"commands\": null}", "user.a").status == EditStatus::kOk && !RemoveCommandEntry("{\"commands\": null}", "user.a").changed, "and nothing is in it");

  const std::string head = "{\n  \"commands\": [\n", tail = "  ]\n}\n";
  const auto file = [&](const std::string& body) { return head + body + tail; };
  Sets("behind the last", file("    " + kA + "\n"), kNew, file("    " + kA + ",\n    " + kNew + "\n"));
  Sets("behind the last, with a comma", file("\t" + kA + ",\n"), kNew, file("\t" + kA + ",\n\t" + kNew + ",\n"));
  Sets("behind the last and its comment", file("    " + kA + " // a, b\n    // off\n"), kNew, file("    " + kA + ", // a, b\n    " + kNew + "\n    // off\n"));
  Sets("behind the last, comma after a comment", file("    " + kA + " /* a */ , // b\n"), kNew, file("    " + kA + " /* a */ , // b\n    " + kNew + ",\n"));
  Sets("on one line", "{\"commands\": [" + kA + "]}", kNew, "{\"commands\": [" + kA + ", " + kNew + "]}");
  Sets("on one line, with a comma", "{\"commands\": [ " + kA + ", ]}", kNew, "{\"commands\": [ " + kA + ", " + kNew + ", ]}");
  Sets("bracket, brace", "{\"commands\": [{\n  \"id\": \"user.a\"\n}]}", kNew, "{\"commands\": [{\n  \"id\": \"user.a\"\n}, " + kNew + "]}");
  Sets("commas first", "{\"commands\": [\n    " + kA + "\n  , " + kB + "\n]}", kNew, "{\"commands\": [\n    " + kA + "\n  , " + kB + ", " + kNew + "\n]}");

  Sets("behind the last one's comment", "{\"commands\":[{\"id\":\"user.a\"} /* about a */]}", kNew, "{\"commands\":[{\"id\":\"user.a\"}, /* about a */ " + kNew + "]}");
  Sets("behind a comment behind the comma", "{\"commands\": [" + kA + ", /* a */ /* a\n too */ ]}", kNew, "{\"commands\": [" + kA + ", /* a */ /* a\n too */ " + kNew + ", ]}");
  Sets("behind a line comment", "{\"commands\": [" + kA + " // about a\n]}", kNew, "{\"commands\": [" + kA + ", // about a\n" + kNew + "\n]}");
  Sets("behind a comment that goes on below", file("    " + kA + " /* about\n a */\n"), kNew, file("    " + kA + ", /* about\n a */\n    " + kNew + "\n"));

  // One that is there.
  const std::string there = file("    // a\n    " + kA + ", // one\n    {\n      \"title\" : \"\\u0062\", // in it\n      \"id\":\"user.b\", \"url\": \"https:\\/\\/x.com/\", \"sites\": null,\n    } /* two */,\n");
  Sets("already right, written otherwise", there, kB, there);
  Sets("replaced in its place", there, Entry("b", "new"), file("    // a\n    " + kA + ", // one\n    " + Entry("b", "new") + " /* two */,\n"));
  Sets("the first replaced", file("    // a\n    " + kA + ", // one\n"), "{ \"id\": \"user.a\", \"title\": \"\\\"\\\\\\u00e9/\", \"url\": \"https://x.com/\" }",
       file("    // a\n    { \"id\": \"user.a\", \"title\": \"\\\"\\\\\xC3\xA9/\", \"url\": \"https://x.com/\" }, // one\n"));
  Sets("every kind of value", "", "{ \"id\": \"user.p\", \"title\": \"P\", \"steps\": [\"tab.new\", { \"wait_ms\": 50 }, { \"command\": \"user.later\", \"optional\": true }], \"notify\": \"never\", \"aliases\": [\"p\"] }",
       "{\n  \"commands\": [\n    { \"id\": \"user.p\", \"title\": \"P\", \"steps\": [\"tab.new\", { \"wait_ms\": 50 }, { \"command\": \"user.later\", \"optional\": true }], \"notify\": \"never\", \"aliases\": [\"p\"] }\n  ]\n}\n");

  Check(!AddCommandEntries(there, {}).changed && AddCommandEntries(there, {}).text == there, "none added");
}

void TestRefusals() {
  g_section = "several refused";
  const auto refused = [](const std::string& text, const std::vector<std::string>& entries, EditReason reason, const char* what) {
    std::vector<Value> values;
    for (const std::string& entry : entries) values.push_back(J(entry));
    const EditResult r = AddCommandEntries(text, values);
    Check(r.status != EditStatus::kOk && r.reason == reason && r.text.empty() && !r.message.empty(), std::string(what) + ": " + r.message);
  };
  refused("", {kNew, kNew}, EditReason::kTwice, "one id twice");
  refused("", {kNew, "{ \"title\": \"x\" }"}, EditReason::kBadValue, "no id");
  refused("", {kNew, "{ \"id\": \"user.x\" }"}, EditReason::kBadValue, "an entry the reader refuses");
  refused("", {kNew, "{ \"id\": \"user.x\", \"title\": \"x\", \"steps\": [\"user.later\"] }"}, EditReason::kBadValue, "a step to nothing");
  refused("{", {kNew}, EditReason::kDoesNotParse, "a mistake");
  refused("{\"commands\": 1}", {kNew}, EditReason::kNotAList, "no list");
  {
    std::string many = "{\"commands\": [";
    for (size_t i = 0; i < kMaxCommandEntries - 1; ++i) many += (i ? "," : "") + Entry("m" + std::to_string(i));
    Check(AddCommandEntries(many + "]}", {J(kNew)}).status == EditStatus::kOk, "the last that is read");
    refused(many + "]}", {kNew, Entry("more1")}, EditReason::kTooMany, "one too many");
  }
  g_section = "refusals";
  const Value entry = J(kA);
  const EditResult broken = SetCommandEntry("{\n  \"commands\": [\n", entry);
  Refuses("does not parse", broken, EditReason::kDoesNotParse, EditStatus::kParseError);
  Check(broken.parse_error.line > 0, "the line of the mistake");
  Refuses("does not parse", RemoveCommandEntry("{\"commands\": [], \"commands\": []}", "user.a"), EditReason::kDoesNotParse, EditStatus::kParseError);
  for (const char* text : {"{\"commands\": {}}", "{\"commands\": \"user.a\"}", "{\"commands\": {\"id\": \"user.a\"}}"}) {
    Refuses(text, SetCommandEntry(text, entry), EditReason::kNotAList);
    Refuses(text, RemoveCommandEntry(text, "user.a"), EditReason::kNotAList);
  }
  const std::string twice = "{\"commands\": [" + kA + ", " + kB + ", " + kA + "]}";
  Refuses("twice", SetCommandEntry(twice, entry), EditReason::kTwice);
  Refuses("twice", RemoveCommandEntry(twice, "user.a"), EditReason::kTwice);
  Check(RemoveCommandEntry(twice, "user.b").changed, "another entry of such a file is edited");

  Refuses("too large already", RemoveCommandEntry(std::string((1u << 20) + 1, ' '), "user.a"), EditReason::kTooLarge, EditStatus::kParseError);
  Refuses("too large afterwards", SetCommandEntry(std::string((1u << 20) - 8, ' '), entry), EditReason::kTooLarge);
  std::string many = "{\"x\": [";
  for (int i = 0; i < 99996; ++i) many += "1,";
  many += "]}";
  Refuses("too many values", SetCommandEntry(many, entry), EditReason::kTooMany);
  std::string full = "{\"commands\": [";
  for (size_t i = 0; i < kMaxCommandEntries; ++i) full += Entry("e" + std::to_string(i)) + ",\n";
  full += "]}";
  Refuses("too many entries", SetCommandEntry(full, entry), EditReason::kTooMany);
  Refuses("too many entries, with a step that is not there", SetCommandEntry(full, J("{\"id\": \"user.a\", \"title\": \"A\", \"steps\": [\"user.later\"]}")), EditReason::kTooMany);
  const std::string over = full.substr(0, full.size() - 2) + kB + "]}";
  Refuses("one past those that are read", SetCommandEntry(over, J(Entry("b", "new"))), EditReason::kTooMany);
  Refuses("a step that names one past them", SetCommandEntry(over, J("{\"id\": \"user.e7\", \"title\": \"A\", \"steps\": [\"user.b\"]}")), EditReason::kTooMany);
  Check(SetCommandEntry(full, J(Entry("e7", "new"))).changed, "one of them is replaced");

  // What the reader of the file refuses.
  for (const char* text : {"{}", "{\"id\": \"user.a\"}", "{\"id\": \"user.a\", \"title\": \"A\"}", "{\"id\": \"a\", \"title\": \"A\", \"url\": \"https://x.com/\"}",
                           "{\"id\": \"crescent.a\", \"title\": \"A\", \"url\": \"https://x.com/\"}", "{\"id\": \"mine.a\", \"title\": \"A\", \"url\": \"https://x.com/\"}",
                           "{\"id\": \"user.a\", \"title\": \"A\", \"url\": \"file:///x\"}", "{\"id\": \"user.a\", \"title\": \"A\", \"url\": \"https://x.com/\", \"colour\": 1}",
                           "{\"id\": \"user.a\", \"title\": \"A\", \"url\": \"https://x.com/\", \"open\": \"https://x.com/\"}", "{\"id\": \"user.a\", \"title\": \"A\", \"steps\": []}",
                           "{\"id\": 1, \"title\": \"A\", \"url\": \"https://x.com/\"}", "{\"id\": \"user.a\", \"title\": \"A\", \"run\": [\"x\"], \"timeout\": 1.5}"}) {
    Refuses(text, SetCommandEntry("", J(text)), EditReason::kBadValue, EditStatus::kInvalidArgument);
  }
  // Steps. One may name an entry that is not there yet, and nothing else that the reader would refuse.
  const auto steps = [](const std::string& list) { return J("{\"id\": \"user.a\", \"title\": \"A\", \"steps\": [" + list + "]}"); };
  for (const char* list : {"\"user.a\"", "\" user.a \"", "\"user.later\", {\"command\": \"user.a\"}", "\"split.creat\"", "\"user.Bad\"", "\"mine.x\""}) {
    Refuses(list, SetCommandEntry("", steps(list)), EditReason::kBadValue, EditStatus::kInvalidArgument);
  }
  Check(SetCommandEntry("", steps("\"user.a\"")).message.find("step 1 names user.a, which is a steps entry") != std::string::npos, "it says which step is wrong");
  Refuses("a provider that names itself",
          SetCommandEntry("", J("{\"id\": \"user.a\", \"title\": \"A\", \"aliases\": [\"a\"], \"provider\": {\"run\": [\"scripts/x\"]}, \"steps\": [\"user.a\"]}")), EditReason::kBadValue, EditStatus::kInvalidArgument);
  for (const char* list : {"\"user.later\"", "\"tab.new\", {\"command\": \"user.later\", \"optional\": true}, \"user.later\"", "\"crescent.later\""}) {
    Check(SetCommandEntry("", steps(list)).changed, std::string("may be written: ") + list);
  }
  const std::string chains = "{\"commands\": [" + kB + ", {\"id\": \"user.chain\", \"title\": \"C\", \"steps\": [\"tab.new\"]}, {\"id\": \"user.live\", \"title\": \"L\", \"aliases\": [\"l\"], \"provider\": {\"run\": [\"scripts/x\"]}}]}";
  Refuses("a step that names steps", SetCommandEntry(chains, steps("\"user.later\", \"user.chain\"")), EditReason::kBadValue);
  Refuses("a step that names a provider", SetCommandEntry(chains, steps("\"user.live\"")), EditReason::kBadValue);
  Check(SetCommandEntry(chains, steps("\"user.b\"")).changed && SetCommandEntry(chains, steps("\"user.b\", \"user.later\"")).changed, "a step that names a page");

  Value bad = entry;
  bad.Set("title", Value::MakeString("\xC3"));
  Refuses("not UTF-8", SetCommandEntry("", bad), EditReason::kBadValue, EditStatus::kInvalidArgument);
  bad.Set("title", Value::MakeNull());
  Refuses("null", SetCommandEntry("", bad), EditReason::kBadValue, EditStatus::kInvalidArgument);
  Refuses("no object", SetCommandEntry("", Value::MakeInteger(1)), EditReason::kBadValue, EditStatus::kInvalidArgument);
  Refuses("null for an entry", SetCommandEntry("", Value::MakeNull()), EditReason::kBadValue, EditStatus::kInvalidArgument);
  Value nested = Value::MakeArray();
  for (int i = 0; i < 1000; ++i) {
    Value outer = Value::MakeArray();
    outer.Append(std::move(nested));
    nested = std::move(outer);
  }
  bad = entry;
  bad.Set("sites", nested);
  Refuses("too deep", SetCommandEntry("", bad), EditReason::kTooDeep, EditStatus::kInvalidArgument);
}

std::vector<CommandEntry> ReadBy(const std::string& text) {
  const CommandsOverlay overlay = OverlayCommandsChecked(Value::MakeTable(), ParseJsonc(text).value);
  std::vector<CommandEntry> entries = ResolveCommands(overlay.merged, SiteNormalizer(), &overlay.origins).entries;
  for (CommandEntry& entry : entries) entry.number = 0;  // its place, which an edit of another entry may change
  return entries;
}

// What the editor writes is what the reader of commands.jsonc reads, for every kind of entry.
void TestReader() {
  g_section = "reader";
  const char* const entries[] = {
      "{ \"id\": \"user.page\", \"title\": \"Page \\u00e9 \\\"q\\\"\", \"url\": \"https://x.com/?q={query}\", \"aliases\": [\"p\"], \"sites\": [\"x.com\"] }",
      "{ \"id\": \"user.open\", \"title\": \"Open\", \"open\": { \"url\": \"https://x.com/{title}\", \"in\": \"split\", \"space\": \"Work\" } }",
      "{ \"id\": \"user.steps\", \"title\": \"Steps\", \"steps\": [\"tab.new\", { \"wait_ms\": 100 }, { \"mode\": \"off\" }, { \"command\": \"user.page\", \"optional\": true }], \"notify\": \"always\" }",
      "{ \"id\": \"user.run\", \"title\": \"Run\", \"run\": [\"scripts/x\", \"{url}\"], \"timeout\": 9 }",
      "{ \"id\": \"user.live\", \"title\": \"Live\", \"aliases\": [\"l\"], \"provider\": { \"run\": [\"scripts/l\", \"{query}\"], \"max_rows\": 3 } }",
  };
  std::string text = "// mine\n";
  size_t count = 0;
  for (const char* entry : entries) {
    const EditResult r = SetCommandEntry(text, J(entry));
    Check(r.changed, std::string("written: ") + entry + " " + r.message);
    text = r.text;
    const CommandsResolved read = ResolveCommands(ParseJsonc(text).value);
    Check(read.warnings.empty() && read.entries.size() == ++count && "user." + read.entries.back().id.substr(5) == J(entry).GetString({"id"}), "read back: " + text);
  }
  const std::vector<CommandEntry> all = ReadBy(text);
  Check(all.size() == 5 && all[0].uses_query && all[0].sites.size() == 1 && all[1].open.space == "Work" && all[2].steps.size() == 4 && all[3].timeout_s == 9 && all[4].provider.max_rows == 3, "every field is read");
  const EditResult removed = RemoveCommandEntry(text, "user.run");
  std::vector<CommandEntry> left = all;
  left.erase(left.begin() + 3);
  Check(ReadBy(removed.text) == left, "the others read as before");
  const EditResult replaced = SetCommandEntry(text, J("{ \"id\": \"user.run\", \"title\": \"Ran\", \"url\": \"https://y.com/\" }"));
  const std::vector<CommandEntry> now = ReadBy(replaced.text);
  Check(now.size() == 5 && now[3].title == "Ran" && now[3].kind == CommandKind::kUrl && now[2] == all[2] && now[4] == all[4], "one is replaced in its place");
}

// ---- the random tests ----

struct Rng {
  std::mt19937 engine;
  explicit Rng(uint32_t seed) : engine(seed) {}
  size_t Below(size_t n) { return engine() % n; }
  bool Chance(size_t percent) { return Below(100) < percent; }
  template <typename L>
  const auto& Pick(const L& list) { return list[Below(std::size(list))]; }
};

const std::vector<std::string> kNames = {"a", "b", "c", "d", "e"};

// Ways to write one entry; `path` tells its versions apart.
std::string Written(Rng& rng, const std::string& name, const std::string& path, const std::string& eol) {
  switch (rng.Below(4)) {
    case 0: return "{\"url\":\"https://x.com/" + path + "\",\"title\":\"" + name + "\",\"id\":\"user." + name + "\"}";
    case 1:
      return "{" + eol + "  // ] } , \" in it" + eol + "  \"id\": \"user." + name + "\", /* , */" + eol + "  \"title\": \"" + name + "\"," + eol + eol + "  \"url\": \"https:\\/\\/x.com/" + path + "\"," + eol + "    }";
    case 2: return "{ \"id\": \"user.\\u006" + std::to_string(name[0] - 'a' + 1) + "\", \"title\": \"" + name + "\", \"sites\": null, \"url\": \"https://x.com/" + path + "\" }";
    default: return Entry(name, path);
  }
}

struct Line {
  enum Kind { kBlank, kComment, kEntry } kind = kBlank;
  std::string name;    // kEntry
  std::string path;
  std::string object;
  bool comma = false;
  std::string before, after, eol;
  std::string text() const { return before + object + (comma ? "," : "") + after + eol; }
};

std::string Text(const std::vector<Line>& lines) {
  std::string out;
  for (const Line& line : lines) out += line.text();
  return out;
}

// One entry on its own lines, comment lines and blank lines between: here the test knows every byte of the answer.
void TestRandomLines(uint32_t seed, int rounds) {
  Rng rng(seed);
  size_t changed = 0;
  for (int round = 0; round < rounds; ++round) {
    const size_t ends = rng.Below(4);  // LF, CRLF, mixed, CR
    const auto eol = [&] { return std::string(ends == 3 ? "\r" : ends == 1 || (ends == 2 && rng.Chance(50)) ? "\r\n" : "\n"); };
    const std::string first_eol = eol();
    const std::string head = std::string(rng.Chance(15) ? "\xEF\xBB\xBF" : "") + "// mine [ {" + first_eol + "{ \"x\": [1, null,], \"commands\": [" + (rng.Chance(20) ? " // list" : "") + eol();
    const std::string tail = "  ]" + std::string(rng.Chance(30) ? ", // }" + eol() : eol()) + "}" + (rng.Chance(50) ? eol() : "");
    std::vector<Line> lines;
    const auto filler = [&] {
      while (rng.Chance(45)) {
        Line line;
        line.kind = rng.Chance(40) ? Line::kBlank : Line::kComment;
        line.before = std::vector<std::string>{"", "  ", "\t"}[rng.Below(3)];
        if (line.kind == Line::kComment) line.object = std::vector<std::string>{"// note", "/* , */", "// {\"id\": \"user.a\"},", "/* one */ // two", "//"}[rng.Below(5)];
        line.eol = eol();
        lines.push_back(line);
      }
    };
    std::vector<std::string> names = kNames;
    std::shuffle(names.begin(), names.end(), rng.engine);
    names.resize(rng.Below(names.size() + 1));
    for (size_t i = 0; i < names.size(); ++i) {
      filler();
      Line line;
      line.kind = Line::kEntry;
      line.name = names[i];
      line.path = std::to_string(rng.Below(3));
      line.before = std::vector<std::string>{"", "    ", "\t"}[rng.Below(3)];
      line.eol = eol();
      line.object = Written(rng, line.name, line.path, line.eol);
      line.comma = i + 1 < names.size() || rng.Chance(40);
      line.after = rng.Chance(30) ? " // about, " + line.name : rng.Chance(20) ? " " : "";
      lines.push_back(line);
    }
    filler();
    const std::string text = head + Text(lines) + tail;
    const std::string where = "seed " + std::to_string(seed) + " round " + std::to_string(round) + "\n" + text + "\n---";
    const std::string name = rng.Pick(kNames);
    const auto is_it = [&](const Line& line) { return line.kind == Line::kEntry && line.name == name; };
    const auto found = std::find_if(lines.begin(), lines.end(), is_it);
    std::vector<Line> after = lines;
    EditResult r;
    if (rng.Chance(50)) {
      r = RemoveCommandEntry(text, "user." + name);
      if (found == lines.end()) {
        Check(r.status == EditStatus::kOk && !r.changed && r.text == text && r.reason == EditReason::kNotThere, "not there: " + where);
        continue;
      }
      const size_t at = static_cast<size_t>(found - lines.begin());
      size_t first = at;
      while (first > 0 && lines[first - 1].kind == Line::kComment) --first;
      if (first == 0) first = at;
      after.erase(after.begin() + static_cast<std::ptrdiff_t>(first), after.begin() + static_cast<std::ptrdiff_t>(at) + 1);
      if (!found->comma) {
        for (size_t i = first; i > 0; --i) {
          if (after[i - 1].kind != Line::kEntry) continue;
          after[i - 1].comma = false;
          break;
        }
      }
    } else {
      const std::string path = std::to_string(rng.Below(3));
      r = SetCommandEntry(text, J(Entry(name, path)));
      if (found != lines.end()) {
        if (found->path != path) after[static_cast<size_t>(found - lines.begin())].object = Entry(name, path);
      } else {
        Line line;
        line.kind = Line::kEntry;
        line.object = Entry(name, path);
        line.eol = first_eol;
        size_t last = lines.size();
        while (last > 0 && lines[last - 1].kind != Line::kEntry) --last;
        if (last == 0) {
          line.before = "    ";
          after.push_back(line);
        } else {
          line.before = after[last - 1].before;
          line.comma = after[last - 1].comma;
          after[last - 1].comma = true;
          // The new line's end goes before the text of the line, so the ends of the two are the other way round.
          std::swap(line.eol, after[last - 1].eol);
          after.insert(after.begin() + static_cast<std::ptrdiff_t>(last), line);
        }
      }
    }
    const std::string want = head + Text(after) + tail;
    Check(r.status == EditStatus::kOk && r.changed == (want != text), "edited (" + r.message + "): " + where);
    CheckText(r.text, want, where);
    changed += r.changed;
  }
  Check(changed > static_cast<size_t>(rounds) / 3, "the random test changes files");
}

// The file without white space, comments and commas before a closing bracket. Written for this test: it knows strings and comments and nothing else.
std::string Squeezed(const std::string& text, std::vector<std::string>* comments) {
  std::string out;
  for (size_t i = text.starts_with("\xEF\xBB\xBF") ? 3 : 0; i < text.size();) {
    const char c = text[i];
    const size_t start = i;
    if (c == '"') {
      for (++i; text[i] != '"'; ++i) i += text[i] == '\\';
      out += text.substr(start, ++i - start);
    } else if (c == '/') {
      if (text[i + 1] == '/') i = std::min(text.find_first_of("\r\n", i), text.size());
      else i = text.find("*/", i + 2) + 2;
      if (comments) comments->push_back(text.substr(start, i - start));
    } else {
      if (!std::isspace(static_cast<unsigned char>(c))) {
        if ((c == ']' || c == '}') && !out.empty() && out.back() == ',') out.pop_back();
        out += c;
      }
      ++i;
    }
  }
  return out;
}

// The list as the test writes it, piece by piece.
struct Piece {
  enum Kind { kSpace, kEol, kComment, kComma, kEntry, kBracket } kind = kSpace;
  std::string text;
  std::string name;  // kEntry
};

// The comments that go with the entry at `it`, by the rule of the README: read from rows, a row being what stands between two line ends that are not inside a comment or an
// entry. The first piece is the list's bracket.
std::vector<std::string> CommentsOf(const std::vector<Piece>& pieces, size_t it) {
  std::vector<std::vector<size_t>> rows(1);
  size_t row = 0;
  for (size_t i = 0; i < pieces.size(); ++i) {
    if (i == it) row = rows.size() - 1;
    if (pieces[i].kind == Piece::kEol) rows.emplace_back();
    else if (pieces[i].kind != Piece::kSpace) rows.back().push_back(i);
  }
  // The comma that goes: behind the entry with no line end between, else the one before it, else the one behind it.
  size_t behind = pieces.size(), before = pieces.size();
  bool near = false, line_end = false;
  for (size_t i = it + 1; i < pieces.size() && pieces[i].kind != Piece::kEntry && behind == pieces.size(); ++i) {
    line_end = line_end || pieces[i].text.find_first_of("\r\n") != std::string::npos;
    if (pieces[i].kind == Piece::kComma) {
      behind = i;
      near = !line_end;
    }
  }
  bool first = true;
  for (size_t i = 0; i < it; ++i) {
    if (pieces[i].kind == Piece::kComma) before = i;
    first = first && pieces[i].kind != Piece::kEntry;
  }
  const size_t comma = near || before == pieces.size() ? behind : before;

  std::vector<std::string> gone;
  bool passed = false;
  for (const size_t i : rows[row]) {
    if (i == it) passed = true;
    else if (i == comma) continue;
    else if (passed && pieces[i].kind == Piece::kComment && pieces[i].text.find_first_of("\r\n") == std::string::npos) gone.push_back(pieces[i].text);
    else return {};  // the entry shares its lines with something else
  }
  if (row + 1 == rows.size()) return {};  // with the closing bracket
  std::vector<std::string> above;
  size_t top = row;
  for (; top > 0; --top) {
    const std::vector<size_t>& pieces_of = rows[top - 1];
    if (pieces_of.empty() || !std::all_of(pieces_of.begin(), pieces_of.end(), [&](size_t i) { return pieces[i].kind == Piece::kComment; })) break;
    for (const size_t i : pieces_of) above.push_back(pieces[i].text);
  }
  if (!(first && top == 1)) gone.insert(gone.end(), above.begin(), above.end());  // right under the bracket's line they may be about the list
  return gone;
}

// Entries, commas and numbered comments anywhere a file may have them. Every comment stays, in its order, but for those the rule gives to the entry.
void TestRandomAnywhere(uint32_t seed, int rounds) {
  Rng rng(seed);
  size_t lost = 0;
  for (int round = 0; round < rounds; ++round) {
    int number = 0;
    std::vector<Piece> pieces;
    const auto add = [&](Piece::Kind kind, const std::string& text, const std::string& name = "") {
      // A CR and the LF behind it are one line end.
      if (kind == Piece::kEol && text[0] == '\n' && pieces.back().kind == Piece::kEol && pieces.back().text == "\r") pieces.back().text += text;
      else pieces.push_back({kind, text, name});
    };
    const auto gap = [&] {
      while (rng.Chance(60)) {
        const size_t what = rng.Below(7);
        if (what < 2) add(Piece::kSpace, std::string(1 + rng.Below(2), ' '));
        else if (what < 4) add(Piece::kEol, rng.Chance(70) ? "\n" : "\r\n");
        else if (what == 4) add(Piece::kSpace, "\t");
        else if (what == 5) {
          add(Piece::kComment, "//" + std::to_string(++number) + ";");
          add(Piece::kEol, rng.Chance(70) ? "\n" : "\r");
        } else {
          add(Piece::kComment, "/*" + std::to_string(++number) + ";" + (rng.Chance(20) ? "\n" : "") + "*/");
        }
      }
    };
    std::vector<std::string> names = kNames;
    std::shuffle(names.begin(), names.end(), rng.engine);
    names.resize(rng.Below(names.size() + 1));
    const std::string name = rng.Pick(kNames), path = std::to_string(rng.Below(3));
    add(Piece::kBracket, "[");
    gap();
    std::vector<std::string> objects;
    size_t it = 0;
    for (size_t i = 0; i < names.size(); ++i) {
      if (names[i] == name) it = pieces.size();
      objects.push_back(Written(rng, names[i], std::to_string(rng.Below(3)), "\n"));
      add(Piece::kEntry, objects.back(), names[i]);
      gap();
      if (i + 1 < names.size() || rng.Chance(40)) {
        add(Piece::kComma, ",");
        gap();
      }
    }
    const std::string head = std::string(rng.Chance(30) ? "//0;\n" : "") + "{" + (rng.Chance(30) ? "\"x\":{\"commands\":[1]}," : "") + "\"commands\"/*0;*/:";
    const std::string tail = std::string("]") + (rng.Chance(30) ? " //0;\n" : "") + (rng.Chance(20) ? "," : "") + "}" + (rng.Chance(30) ? "/*0;*/" : "");
    std::string text = head;
    for (const Piece& piece : pieces) text += piece.text;
    text += tail;
    const std::string where = "seed " + std::to_string(seed) + " round " + std::to_string(round) + "\n" + text + "\n---";

    const bool remove = rng.Chance(60);
    const EditResult r = remove ? RemoveCommandEntry(text, "user." + name) : SetCommandEntry(text, J(Entry(name, path)));
    Check(r.status == EditStatus::kOk, "edited (" + r.message + "): " + where);
    if (r.status != EditStatus::kOk) continue;

    const size_t at = static_cast<size_t>(std::find(names.begin(), names.end(), name) - names.begin());
    std::vector<std::string> want = objects;
    if (remove && at < names.size()) want.erase(want.begin() + static_cast<std::ptrdiff_t>(at));
    if (!remove && r.changed) {
      if (at < names.size()) want[at] = Entry(name, path);
      else want.push_back(Entry(name, path));
    }
    if (!remove && !r.changed) Check(at < names.size() && Equivalent(J(objects[at]), J(Entry(name, path))) && r.text == text, "nothing to change: " + where);
    std::string list;
    for (const std::string& object : want) list += (list.empty() ? "" : ",") + Squeezed(object, nullptr);
    std::vector<std::string> comments, after_comments, own;
    std::string expected = Squeezed(text, &comments);
    const size_t open = expected.rfind("\"commands\":[") + 12;
    expected = expected.substr(0, open) + list + "]}";
    CheckText(Squeezed(r.text, &after_comments), expected, "read by the test's own reader: " + where + r.text);

    // The comments: those inside the entry when it goes or is replaced, and those the rule gives to it when it goes.
    if (at < names.size() && r.changed) Squeezed(objects[at], &own);
    std::vector<std::string> gone = remove && at < names.size() ? CommentsOf(pieces, it) : std::vector<std::string>();
    lost += gone.size();
    std::vector<std::string> kept;
    size_t inside = std::string::npos;  // the entry's own comments follow the last numbered one before it
    size_t numbered = 0;
    for (size_t i = 0; i < it; ++i) numbered += pieces[i].kind == Piece::kComment;
    size_t others = 0;
    for (size_t i = 0; i < at && at < names.size(); ++i) {
      std::vector<std::string> theirs;
      Squeezed(objects[i], &theirs);
      others += theirs.size();
    }
    if (!own.empty()) inside = (head.starts_with("//") ? 2 : 1) + numbered + others;
    for (size_t i = 0; i < comments.size(); ++i) {
      if (inside != std::string::npos && i >= inside && i < inside + own.size()) continue;
      if (std::find(gone.begin(), gone.end(), comments[i]) == gone.end()) kept.push_back(comments[i]);
    }
    std::string got_comments, want_comments;
    for (const std::string& comment : after_comments) got_comments += comment + "|";
    for (const std::string& comment : kept) want_comments += comment + "|";
    CheckText(got_comments, want_comments, "every other comment stays: " + where + r.text);

    // A new entry stands behind the comments that start on the last one's line.
    if (!remove && at == names.size() && !names.empty()) {
      size_t last = pieces.size();
      while (pieces[last - 1].kind != Piece::kEntry) --last;
      const size_t new_at = r.text.rfind(Entry(name, path));
      for (size_t i = last; i < pieces.size() && pieces[i].kind != Piece::kEol; ++i) {
        if (pieces[i].kind == Piece::kComment) Check(r.text.find(pieces[i].text) < new_at, "the new entry is behind " + pieces[i].text + ": " + where + r.text);
      }
    }
  }
  Check(lost > static_cast<size_t>(rounds) / 50, "the random test removes entries with comments of their own: " + std::to_string(lost));
}

void TestBroken(uint32_t seed, int rounds) {
  Rng rng(seed);
  const std::string base = "// top\n{\n  \"x\": 1,\n  \"commands\": [\n    // a\n    " + kA + ",\n    { \"id\": \"user.b\", \"title\": \"b\" }, // b\n    " + kC + "\n  ]\n}\n";
  const std::string pieces[] = {"[", "]", "{", "}", "\"", ",", ":", "//", "/*", "*/", "\n", "\r", "null", "1", "\\", "\xEF\xBB\xBF", std::string(1, '\0'), "\xC3", kA, "\"commands\": [],", " "};
  size_t ok = 0;
  for (int round = 0; round < rounds; ++round) {
    std::string text = base;
    for (size_t n = 1 + rng.Below(3); n > 0; --n) {
      const size_t at = rng.Below(text.size() + 1);
      if (rng.Chance(40)) text.erase(at, 1 + rng.Below(12));
      else text.insert(at, rng.Pick(pieces));
    }
    const std::string name = rng.Pick(kNames);
    const bool remove = rng.Chance(50);
    const EditResult r = remove ? RemoveCommandEntry(text, "user." + name) : SetCommandEntry(text, J(Entry(name, "z")));
    const std::string where = "seed " + std::to_string(seed) + " round " + std::to_string(round) + "\n" + text + "\n--- got\n" + r.text;
    const ParseResult before = ParseJsonc(text);
    Check(r.status != EditStatus::kSelfCheckFailed, "never fails its own check (" + r.message + "): " + where);
    if (r.status != EditStatus::kOk) {
      Check(r.text.empty() && r.reason != EditReason::kNone && !r.message.empty() && before.ok == (r.reason != EditReason::kDoesNotParse), "a refusal: " + where);
      continue;
    }
    ++ok;
    const ParseResult after = ParseJsonc(r.text);
    Check(before.ok && after.ok, "parses: " + where);
    Value a = before.value, b = after.value;
    std::vector<Value> others[2];
    for (int side = 0; side < 2; ++side) {
      Value& root = side == 0 ? a : b;
      if (const Value* list = root.Find("commands")) {
        for (size_t i = 0; i < list->size(); ++i) {
          if (list->item(i).GetString({"id"}) != "user." + name) others[side].push_back(list->item(i));
          else Check(side == 0 || (!remove && Equivalent(list->item(i), J(Entry(name, "z")))), "it holds what was asked for: " + where);
        }
        root.Erase("commands");
      }
    }
    Check(Equivalent(a, b) && std::equal(others[0].begin(), others[0].end(), others[1].begin(), others[1].end(), Equivalent), "everything else is as before: " + where);
  }
  Check(ok > static_cast<size_t>(rounds) / 20, "some of the broken texts still parse: " + std::to_string(ok));
}

void TestLarge() {
  g_section = "large";
  const auto start = std::chrono::steady_clock::now();
  std::string comments;
  while (comments.size() < 1000000) comments += "//\n";
  Check(RemoveCommandEntry("{\"commands\": [" + kB + ",\n\n" + comments + kA + "\n]}", "user.a").text == "{\"commands\": [" + kB + "\n\n]}", "a megabyte of comments above it");
  Check(SetCommandEntry(comments, J(kA)).changed && SetCommandEntry("{\"commands\": [" + comments + "]}", J(kA)).changed, "a megabyte of comments and no entry");
  std::string many = "{\"commands\": [";
  for (int i = 0; i < 30000; ++i) many += "{\"id\":\"user.e" + std::to_string(i) + "\"},\n";
  Check(RemoveCommandEntry(many + "]}", "user.e29999").changed, "one of very many entries");
  std::string spaces = "{\"commands\": [" + kA + std::string(500000, ' ') + "," + std::string(400000, ' ') + kB + "]}";
  Check(RemoveCommandEntry(spaces, "user.a").changed && RemoveCommandEntry(spaces, "user.b").changed, "very many spaces");
  std::string small;
  while (small.size() < 900000) small += "/**/";
  Check(RemoveCommandEntry("{\"commands\": [" + kB + ", " + small + kA + small.substr(0, 1000) + "]}", "user.a").changed, "very many comments on a line");
  for (const char* open : {"[", "{\"a\":", "/*", "{\"commands\":["}) {
    std::string nested;
    while (nested.size() < 1000000) nested += open;
    const bool one_comment = std::string(open) == "/*", bracket = std::string(open) == "[";  // the file starts with neither
    Refuses("nested without an end", RemoveCommandEntry(nested, "user.a"), one_comment || bracket ? EditReason::kDoesNotParse : EditReason::kTooDeep, EditStatus::kParseError);
  }
  const auto took = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
  Check(took < 60, "large files take " + std::to_string(took) + " s");
}

}  // namespace

int main() {
  TestRemove();
  TestSet();
  TestRefusals();
  TestReader();
  g_section = "random lines";
  for (uint32_t seed = 1; seed <= 4; ++seed) TestRandomLines(seed, 4000);
  g_section = "random anywhere";
  for (uint32_t seed = 1; seed <= 4; ++seed) TestRandomAnywhere(seed, 6000);
  g_section = "broken";
  for (uint32_t seed = 1; seed <= 4; ++seed) TestBroken(seed, 5000);
  TestLarge();
  std::printf("commands_edit_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
