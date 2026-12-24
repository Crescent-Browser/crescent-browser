// Copyright 2026 Crescent Authors. MIT License.
// Tests for bundle.h: the format and everything that is not it, the names of files, the rules of each kind, what is here, conflicts, a command that becomes a program only
// with the entries here, what is written for what was ticked, what may leave and what never does, a file opened where it was made, and random files.
// The first argument is the folder of the themes that ship with Crescent. The second, if there is one, is how many random files to try.
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/config/base64.h"
#include "native/core/config/boost_files.h"
#include "native/core/config/bundle.h"
#include "native/core/config/code_trust.h"
#include "native/core/config/command_registry.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/internal.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/keybindings_map.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/program_check.h"

using namespace crescent::config;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::cerr << "FAIL " << what << "\n";
  }
}
void Equal(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }
bool Has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }
void CheckHas(const std::string& text, std::string_view part, const std::string& what) { Check(Has(text, part), what + ": \"" + text + "\" has no \"" + std::string(part) + "\""); }

// A plan by the places that the items have in the file. BundlePlan::items() has them in the order of the writes (see Order()).
class Planned {
 public:
  Planned() = default;
  Planned(const Bundle& bundle, const BundleHere& here) : plan_(PlanBundle(bundle, here)), items_(plan_.items().size()), shown_at_(items_.size()) {
    for (size_t i = 0; i < items_.size(); ++i) {
      shown_at_.at(plan_.items()[i].place) = i;
      items_[plan_.items()[i].place] = plan_.items()[i];
    }
  }
  const std::vector<BundlePlanItem>& items() const { return items_; }
  const BundlePlan& plan() const { return plan_; }
  BundleWrites Choose(const std::set<size_t>& ticked, const BundleHere& now) const {
    std::set<size_t> shown;
    for (const size_t i : ticked) shown.insert(i < items_.size() ? shown_at_[i] : i);
    BundleWrites writes = plan_.Choose(shown, now);
    const auto back = [&](size_t* i) { *i = *i < items_.size() ? plan_.items()[*i].place : *i; };
    for (BundleFolderWrite& write : writes.folders) back(&write.item);
    for (BundleReview& review : writes.review) back(&review.item);
    for (std::optional<BundleTextWrite>* write : {&writes.commands, &writes.keybindings}) {
      if (*write) std::for_each((*write)->items.begin(), (*write)->items.end(), [&](size_t& i) { back(&i); });
    }
    for (BundleNotWritten& one : writes.not_written) back(&one.item);
    std::sort(writes.not_written.begin(), writes.not_written.end(), [](const BundleNotWritten& a, const BundleNotWritten& b) { return a.item < b.item; });
    return writes;
  }

 private:
  BundlePlan plan_;
  std::vector<BundlePlanItem> items_;
  std::vector<size_t> shown_at_;
};

using ShippedThemes = std::map<std::string, ThemeFile, std::less<>>;
const ShippedThemes& Shipped(const std::string& folder = std::string()) {
  static ShippedThemes* const shipped = new ShippedThemes();
  if (!folder.empty()) {
    for (const std::string id : {"prism", "afterglow", "lumen", "eclipse", "meridian"}) {
      std::ifstream in(folder + "/" + id + "/" + kThemeFileName, std::ios::binary);
      (*shipped)[id] = ReadThemeFile(std::string(std::istreambuf_iterator<char>(in), {}));
    }
  }
  return *shipped;
}

// ---- building a file by hand ----

std::string Str(std::string_view text) { return JsonString(text); }
std::string TextFile(std::string_view path, std::string_view text) { return Str(path) + ":{\"text\":" + Str(text) + "}"; }
std::string Folder(std::string_view kind, std::string_view id, const std::string& files) {
  return "{\"kind\":" + Str(kind) + ",\"id\":" + Str(id) + ",\"files\":{" + files + "}}";
}
std::string Entry(std::string_view id, const std::string& value) { return "{\"kind\":\"command\",\"id\":" + Str(id) + ",\"value\":" + value + "}"; }
std::string Key(std::string_view id, const std::string& command) { return "{\"kind\":\"key\",\"id\":" + Str(id) + ",\"value\":" + Str(command) + "}"; }
std::string File(const std::vector<std::string>& items) {
  std::string out = "{\"crescentBundle\":1,\"items\":[";
  for (size_t i = 0; i < items.size(); ++i) out += (i ? ",\n" : "") + items[i];
  return out + "]}";
}

const char kTheme[] = "name = \"Harbor\"\nbase = \"prism\"\n";
const char kPage[] = R"({"title":"Standup","url":"https://example.com/standup"})";
const char kBoostToml[] = "name = \"Wide mail\"\nsites = [\"mail.example.com\"]\n";
const char kCss[] = "body { color: red }\n";

std::vector<BundleFile> ModFiles(const std::string& id) {
  std::vector<BundleFile> files;
  for (const ModSkeletonFile& file : ModSkeleton(id, ModKind::kPanel)) files.push_back({file.path, file.text});
  std::sort(files.begin(), files.end(), [](const BundleFile& a, const BundleFile& b) { return a.path < b.path; });
  return files;
}
std::string ModItem(const std::string& id, std::string_view called = std::string_view()) {
  std::string files;
  for (const BundleFile& file : ModFiles(id)) files += (files.empty() ? "" : ",") + TextFile(file.path, file.bytes);
  return Folder("mod", called.empty() ? std::string_view(id) : called, files);
}

// A computer with nothing on it, looked at in full.
BundleHere Empty() {
  BundleHere here;
  for (BundleHereText* file : {&here.commands, &here.local_commands, &here.keybindings, &here.menus, &here.local_menus, &here.layout, &here.local_layout}) file->state = BundleHereText::State::kAbsent;
  here.themes_in_use.emplace();
  here.search_keywords.emplace();
  here.keys_in_use.emplace();
  here.command_context.emplace();
  here.saved_keys.emplace();
  here.boost_sites.emplace();
  here.theme_names.whole = here.boost_names.whole = here.mod_names.whole = true;
  here.shipped_themes = Shipped();
  here.homes = {"/Users/me"};
  return here;
}
constexpr Os kEverySystem[] = {Os::kMac, Os::kLinux, Os::kWindows};
void SetText(BundleHereText* file, std::string text) {
  file->state = BundleHereText::State::kRead;
  file->text = std::move(text);
}
void Put(BundleHere* here, BundleKind kind, const std::string& id, std::vector<BundleFile> files) {
  BundleHereFolder folder;
  folder.kind = kind;
  folder.id = id;
  folder.files = std::move(files);
  here->folders.push_back(std::move(folder));
  (kind == BundleKind::kTheme ? here->theme_names : kind == BundleKind::kBoost ? here->boost_names : here->mod_names).names.push_back(id);
}
std::string Commands(const std::vector<std::string>& entries) {
  std::string out = "{\n  // mine\n  \"commands\": [";
  for (size_t i = 0; i < entries.size(); ++i) out += (i ? ",\n    " : "\n    ") + entries[i];
  return out + "\n  ]\n}\n";
}

Planned Plan(const std::vector<std::string>& items, const BundleHere& here, const std::string& what) {
  const std::string text = File(items);
  BundleRead read = ReadBundle(text);
  Check(read.bundle.has_value(), what + ": the file reads: " + read.problem);
  return Planned(read.bundle ? *read.bundle : Bundle(), here);
}
std::string VerdictText(const BundlePlanItem& item) {
  switch (item.verdict) {
    case BundleVerdict::kWillBeAdded: return "added";
    case BundleVerdict::kGoesToReview: return "review";
    case BundleVerdict::kAlreadyHere: return "here";
    case BundleVerdict::kNotAdded: return "no: " + item.reason;
  }
  return "?";
}
// `want`: "added", "review", "here", or a part of the reason.
void CheckVerdict(const Planned& plan, size_t i, const std::string& want, const std::string& what) {
  if (i >= plan.items().size()) return Check(false, what + ": no such item");
  const std::string got = VerdictText(plan.items()[i]);
  const bool ok = want == "added" || want == "review" || want == "here" ? got == want : got.starts_with("no: ") && Has(got, want);
  Check(ok, what + ": got \"" + got + "\", want \"" + want + "\"");
  Check((plan.items()[i].verdict == BundleVerdict::kNotAdded) == !plan.items()[i].reason.empty(), what + ": a reason if and only if it is not added");
}
void One(const std::string& item, const BundleHere& here, const std::string& want, const std::string& what) { CheckVerdict(Plan({item}, here, what), 0, want, what); }
std::set<size_t> All(const Planned& plan) {
  std::set<size_t> all;
  for (size_t i = 0; i < plan.items().size(); ++i) all.insert(i);
  return all;
}

const BundleShareRow* Row(const BundleShareList& list, BundleKind kind, const std::string& id) {
  for (const BundleShareRow& row : list.rows) {
    if (row.name == BundleName{kind, id}) return &row;
  }
  return nullptr;
}
void CheckRow(const BundleShareList& list, BundleKind kind, const std::string& id, const std::string& left_out) {
  const BundleShareRow* row = Row(list, kind, id);
  if (!row) return Check(false, "there is a row for " + id);
  Check(left_out.empty() ? row->left_out.empty() : Has(row->left_out, left_out), id + ": \"" + row->left_out + "\", want \"" + left_out + "\"");
}

// ---- the format ----

void Format() {
  const std::string theme = Folder("theme", "harbor", TextFile("crescent.toml", kTheme));
  Check(ReadBundle(File({theme})).bundle.has_value(), "a good file");
  Check(ReadBundle("  " + File({theme}) + "\n").bundle.has_value(), "white space around it is JSON");
  struct Case {
    const char* what;
    std::string text;
    const char* why;
  };
  const std::string one = File({theme});
  const auto item = [](const std::string& text) { return File({text}); };
  const std::vector<Case> cases = {
      {"nothing", "", "line 1"},
      {"a list", "[]", "line 1"},
      {"a byte order mark", "\xEF\xBB\xBF" + one, "byte order mark"},
      {"something behind it", one + "x", "after the closing"},
      {"a comment", "/* */" + one, "line 1"},
      {"a comma too many", File({theme + ","}), "line 1"},
      {"bytes that are no text", item("{\"kind\":\"theme\",\"id\":\"\xFF\",\"files\":{}}"), "UTF-8"},
      {"no number", "{\"items\":[" + theme + "]}", "crescentBundle"},
      {"a text for the number", "{\"crescentBundle\":\"1\",\"items\":[" + theme + "]}", "crescentBundle"},
      {"1.0", "{\"crescentBundle\":1.0,\"items\":[" + theme + "]}", "crescentBundle"},
      {"1e0", "{\"crescentBundle\":1e0,\"items\":[" + theme + "]}", "crescentBundle"},
      {"01", "{\"crescentBundle\":01,\"items\":[" + theme + "]}", "line 1"},
      {"+1", "{\"crescentBundle\":+1,\"items\":[" + theme + "]}", "line 1"},
      {"0", "{\"crescentBundle\":0,\"items\":[" + theme + "]}", "crescentBundle"},
      {"-1", "{\"crescentBundle\":-1,\"items\":[" + theme + "]}", "crescentBundle"},
      {"true", "{\"crescentBundle\":true,\"items\":[" + theme + "]}", "crescentBundle"},
      {"a number past 64 bits", "{\"crescentBundle\":18446744073709551617,\"items\":[" + theme + "]}", "crescentBundle"},
      {"2", "{\"crescentBundle\":2,\"items\":[" + theme + "]}", "newer Crescent"},
      {"another member at the top", "{\"crescentBundle\":1,\"name\":\"x\",\"items\":[" + theme + "]}", "exactly"},
      {"the number twice", "{\"crescentBundle\":1,\"crescentBundle\":1,\"items\":[" + theme + "]}", "twice"},
      {"the number twice, once with an escape", "{\"crescentBundle\":1,\"\\u0063rescentBundle\":1,\"items\":[" + theme + "]}", "twice"},
      {"no items", "{\"crescentBundle\":1}", "items"},
      {"items that are null", "{\"crescentBundle\":1,\"items\":null}", "items"},
      {"an empty list", File({}), "nothing in this file"},
      {"an item that is a text", item("\"x\""), "not an object"},
      {"an item that is null", item("null"), "not an object"},
      {"an item with no kind", item("{\"id\":\"harbor\",\"files\":{}}"), "\"kind\""},
      {"a kind with a capital", item("{\"kind\":\"Theme\",\"id\":\"harbor\",\"files\":{}}"), "\"kind\""},
      {"a kind that is long", item("{\"kind\":\"" + std::string(33, 'a') + "\",\"id\":\"x\"}"), "\"kind\""},
      {"an item with no id", item("{\"kind\":\"theme\",\"files\":{}}"), "\"id\""},
      {"an empty id", item(Folder("theme", "", TextFile("crescent.toml", kTheme))), "\"id\""},
      {"a long id", item(Folder("theme", std::string(129, 'a'), TextFile("crescent.toml", kTheme))), "longer than 128"},
      {"an id that is a number", item("{\"kind\":\"theme\",\"id\":1,\"files\":{}}"), "\"id\""},
      {"a member too many", item("{\"kind\":\"theme\",\"id\":\"harbor\",\"switch\":true,\"files\":{" + TextFile("crescent.toml", kTheme) + "}}"), "exactly"},
      {"a value for a theme", item("{\"kind\":\"theme\",\"id\":\"harbor\",\"value\":{}}"), "exactly"},
      {"files for a command", item("{\"kind\":\"command\",\"id\":\"user.a\",\"files\":{" + TextFile("a", "b") + "}}"), "exactly"},
      {"no file", item(Folder("theme", "harbor", "")), "at least one file"},
      {"files that are a list", item("{\"kind\":\"theme\",\"id\":\"harbor\",\"files\":[]}"), "at least one file"},
      {"a file that is a text", item(Folder("theme", "harbor", "\"crescent.toml\":\"x\"")), "one \"text\" or one \"base64\""},
      {"a file with both", item(Folder("theme", "harbor", "\"crescent.toml\":{\"text\":\"\",\"base64\":\"/w==\"}")), "one \"text\" or one \"base64\""},
      {"a file with neither", item(Folder("theme", "harbor", "\"crescent.toml\":{}")), "one \"text\" or one \"base64\""},
      {"a file with a mode", item(Folder("theme", "harbor", "\"crescent.toml\":{\"mode\":\"x\"}")), "one \"text\" or one \"base64\""},
      {"a text that is null", item(Folder("theme", "harbor", "\"crescent.toml\":{\"text\":null}")), "one \"text\" or one \"base64\""},
      {"a file twice", item(Folder("theme", "harbor", TextFile("crescent.toml", kTheme) + "," + TextFile("crescent.toml", kTheme))), "twice"},
      {"an item twice", File({theme, theme}), "same \"kind\" and \"id\""},
      {"half a pair", item("{\"kind\":\"theme\",\"id\":\"\\ud800\",\"files\":{}}"), "half of a pair"},
  };
  for (const Case& c : cases) {
    const BundleRead read = ReadBundle(c.text);
    Check(!read.bundle, std::string(c.what) + " is refused");
    CheckHas(read.problem, c.why, c.what);
  }
  Check(ReadBundle(File({theme, Folder("boost", "harbor", TextFile("style.css", kCss))})).bundle.has_value(), "two kinds may share an id");
}

void Bounds() {
  const std::string theme = Folder("theme", "harbor", TextFile("crescent.toml", kTheme));
  const std::string good = File({theme});
  Check(ReadBundle(good + std::string(kMaxBundleBytes - good.size(), ' ')).bundle.has_value(), "16 MiB");
  CheckHas(ReadBundle(good + std::string(kMaxBundleBytes - good.size() + 1, ' ')).problem, "larger than 16 MB", "one byte more");
  std::vector<std::string> items;
  for (size_t i = 0; i < kMaxBundleItems; ++i) items.push_back(Entry("user.c" + std::to_string(i), kPage));
  Check(ReadBundle(File(items)).bundle && ReadBundle(File(items)).bundle->size() == 200, "200 items");
  items.push_back(theme);
  CheckHas(ReadBundle(File(items)).problem, "more than 200 items", "201 items");
  std::string files;
  for (size_t i = 0; i < kMaxBundleItemFiles; ++i) files += (i ? "," : "") + TextFile("f" + std::to_string(i), "");
  Check(ReadBundle(File({Folder("mod", "a.b", files)})).bundle.has_value(), "500 files");
  CheckHas(ReadBundle(File({Folder("mod", "a.b", files + "," + TextFile("g", ""))})).problem, "more than 500 files", "501 files");
  // The largest file there can be by counts is inside the count of values.
  items.assign(kMaxBundleItems, std::string());
  for (size_t i = 0; i < items.size(); ++i) items[i] = Folder("mod", "a.b" + std::to_string(i), files);
  Check(ReadBundle(File(items)).bundle.has_value(), "200 items of 500 files each");
  const auto deep = [](size_t levels) { return Entry("user.a", "{\"title\":" + std::string(levels, '[') + std::string(levels, ']') + "}"); };
  Check(ReadBundle(File({deep(4)})).bundle.has_value(), "eight levels");
  CheckHas(ReadBundle(File({deep(5)})).problem, "levels deep", "nine levels");
  CheckHas(ReadBundle(File({deep(200000)})).problem, "levels deep", "very many levels");
  std::string many = "[";
  for (size_t i = 0; i < kMaxBundleValues; ++i) many += "0,";
  CheckHas(ReadBundle("{\"crescentBundle\":1,\"items\":" + many + "0]}").problem, "values", "very many values");
  CheckHas(ReadBundle("{\"crescentBundle\":1,\"items\":[{\"kind\":\"later\",\"id\":\"x\",\"value\":" + many + "0]}]}").problem, "values", "very many values in a kind nobody knows");
}

void FileNames() {
  const auto problem = [](const std::string& files) { return ReadBundle(File({Folder("mod", "a.b", files)})).problem; };
  for (const std::string name : {"a.txt", "a/b/c.txt", "\xC3\xA9.txt", "a b.txt", "-x", "a..b"}) Equal(problem(TextFile(name, "x")), "", "the name " + name);
  for (const std::string_view name :
       {std::string_view(""), std::string_view(".."), std::string_view("../x"), std::string_view("a/../x"), std::string_view("a/.."), std::string_view("."), std::string_view("./x"),
        std::string_view("a/./x"), std::string_view("/x"), std::string_view("//x"), std::string_view("a//x"), std::string_view("a/"), std::string_view(".x"), std::string_view("a/.x"),
        std::string_view(".git/config"), std::string_view("a\\b"), std::string_view("..\\x"), std::string_view("C:x"), std::string_view("C:/x"), std::string_view("a:b"),
        std::string_view("a\nb"), std::string_view("a\x7F"), std::string_view("a\0b", 3), std::string_view("\xE2\x80\xAE" "x"), std::string_view("a\xE2\x80\x8B" "b"),
        std::string_view("a\xC2\xAD"), std::string_view("\xEF\xBB\xBF" "a"), std::string_view("con"), std::string_view("CON"), std::string_view("a/nul.txt"),
        std::string_view("COM1"), std::string_view("com\xC2\xB9"), std::string_view("lpt9.css"), std::string_view("a."), std::string_view("a "), std::string_view("a./b"),
        std::string_view("a?"), std::string_view("a*"), std::string_view("a|b"), std::string_view("a<b"), std::string_view("a\"b"), std::string_view("e\xCC\x81.txt")}) {
    CheckHas(problem(TextFile(name, "x")), "the name of its file", "the name " + WholeCodeText(name));
  }
  CheckHas(problem(TextFile(std::string(256, 'a'), "x")), "longer than", "a part of 256 bytes");
  CheckHas(problem(TextFile("a/" + std::string(255, 'a') + "/" + std::string(255, 'a'), "x")), "longer than", "a path of 513 bytes");
  for (const auto& [first, second] : std::vector<std::pair<std::string, std::string>>{{"a", "A"},
                                                                                      {"a/b", "A/b"},
                                                                                      {"a/x", "A/y"},
                                                                                      {"a", "a/b"},
                                                                                      {"A", "a/b"},
                                                                                      {"stra\xC3\x9F" "e", "STRASSE"},
                                                                                      {"\xC3\xA9", "\xC3\x89"},
                                                                                      {"\xCF\x83", "\xCF\x82"},
                                                                                      {"k", "\xE2\x84\xAA"}}) {
    Check(!problem(TextFile(first, "x") + "," + TextFile(second, "x")).empty(), "one file on some systems: " + first + " and " + second);
    Check(!problem(TextFile(second, "x") + "," + TextFile(first, "x")).empty(), "and in the other order: " + second + " and " + first);
  }
}

void Base64() {
  const auto problem = [](const std::string& text) { return ReadBundle(File({Folder("mod", "a.b", "\"i.png\":{\"base64\":" + Str(text) + "}")})).problem; };
  const std::string bytes("\x89PNG\0\xFF\x01", 7);
  Equal(problem(EncodeBase64(bytes)), "", "bytes");
  Equal(problem("/w=="), "", "one byte");
  for (const std::string text : {"", "/", "/w", "/w=", "/w===", "=/w=", "/w==\n", " /w==", "/w ==", "/x==", "//9=", "_w==", "/w==/w==", "\xC3\xBF==", "/w=/"}) {
    CheckHas(problem(text), "is not base64 as it has to be written", "base64 \"" + text + "\"");
  }
  CheckHas(problem(EncodeBase64("a text")), "written as base64", "a text as base64");
  std::string all;
  for (int i = 0; i < 256; ++i) all.push_back(static_cast<char>(i));
  for (size_t n = 1; n < all.size(); ++n) {
    std::string back;
    if (!DecodeBase64(EncodeBase64(all.substr(all.size() - n)), &back) || back != all.substr(all.size() - n)) Check(false, "base64 of " + std::to_string(n) + " bytes");
  }
}

// ---- the kinds ----

void NewerKinds() {
  for (const std::string kind : {"hook", "script", "template", "page", "rule", "menu", "mode", "live_folder", "settings", "local", "widget", "switch", "secret"}) {
    const std::string item = "{\"kind\":" + Str(kind) + ",\"id\":\"x\",\"files\":{\"../x\":{\"text\":\"a\"}},\"more\":[1.5,null]}";
    const Planned plan = Plan({item, Entry("user.a", kPage)}, Empty(), kind);
    CheckVerdict(plan, 0, "needs a newer Crescent", kind);
    CheckVerdict(plan, 1, "added", "and the item behind it");
    const BundleWrites writes = plan.Choose(All(plan), Empty());
    Check(writes.folders.empty() && writes.review.empty() && writes.commands && writes.not_written.size() == 1, kind + ": nothing of it is written");
  }
}

void Themes() {
  const std::string harbor = Folder("theme", "harbor", TextFile("crescent.toml", kTheme));
  One(harbor, Empty(), "added", "a theme");
  for (const std::string id : {"prism", "omarchy"}) One(Folder("theme", id, TextFile("crescent.toml", kTheme)), Empty(), "is the name of a theme that comes with Crescent", "a theme called " + id);
  One(Folder("theme", "sea", TextFile("colors.toml", "background = \"#102030\"\nforeground = \"#ffffff\"\n") + "," + TextFile("light.mode", "")), Empty(), "added", "a palette");
  for (const std::string id : {"Harbor", "..", "a/b", "con", "a b", "-a", "harbor\xE2\x80\xAE", ".harbor", "abcdefghijklmnopqrstuvwxyzabcdefg"}) {
    One(Folder("theme", id, TextFile("crescent.toml", kTheme)), Empty(), "", "a theme called " + id);
  }
  One(Folder("theme", "harbor", TextFile("crescent.toml", kTheme) + "," + TextFile("run.sh", "#!/bin/sh\n")), Empty(), "holds run.sh", "a theme with another file");
  One(Folder("theme", "harbor", TextFile("light.mode", "")), Empty(), "neither", "a theme with nothing in it");
  One(Folder("theme", "harbor", TextFile("crescent.toml", "name = ")), Empty(), "does not load", "a theme with a mistake");
  One(Folder("theme", "harbor", TextFile("crescent.toml", "base = \"prism\"\n")), Empty(), "does not load", "a theme with no name");
  One(Folder("theme", "harbor", TextFile("crescent.toml", std::string(kTheme) + "#" + std::string(kMaxThemeFileBytes, 'x'))), Empty(), "larger than 64 KB", "a large theme");
  One(Folder("theme", "harbor", "\"crescent.toml\":{\"base64\":\"/w==\"}"), Empty(), "not text", "a theme that is no text");

  // Based on another theme.
  const std::string port = Folder("theme", "port", TextFile("crescent.toml", "name = \"Port\"\nbase = \"harbor\"\n"));
  const std::string pier = Folder("theme", "pier", TextFile("crescent.toml", "name = \"Pier\"\nbase = \"port\"\n"));
  Planned plan = Plan({pier, port, harbor}, Empty(), "a theme on a theme");
  for (size_t i = 0; i < 3; ++i) CheckVerdict(plan, i, "added", "a theme on a theme, " + std::to_string(i));
  BundleWrites writes = plan.Choose(All(plan), Empty());
  Check(writes.folders.size() == 3 && writes.folders[0].item == 2 && writes.folders[1].item == 1 && writes.folders[2].item == 0, "a base is written before what is built on it");
  writes = plan.Choose({0, 1}, Empty());
  Check(writes.folders.empty() && writes.not_written.size() == 2, "without the base, neither is written");
  CheckHas(writes.not_written[0].reason, "is built on the theme", "and says so");
  BundleHere here = Empty();
  Put(&here, BundleKind::kTheme, "harbor", {{"crescent.toml", kTheme}});
  One(port, here, "which is not in the file", "a base that is only here");
  plan = Plan({port, harbor}, here, "a base that is here");
  CheckVerdict(plan, 0, "added", "on a base that is the same here");
  CheckVerdict(plan, 1, "here", "the same theme");
  Check(plan.Choose({0}, here).folders.size() == 1, "and nothing comes before it");
  here.folders[0].files[0].bytes += "# mine\n";
  plan = Plan({port, harbor}, here, "another theme of that name");
  CheckVerdict(plan, 0, "is built on the theme harbor, which is not added", "on a base that is another theme here");
  CheckVerdict(plan, 1, "is the name of something else here", "another theme of that name");
  plan = Plan({Folder("theme", "a", TextFile("crescent.toml", "name = \"A\"\nbase = \"b\"\n")), Folder("theme", "b", TextFile("crescent.toml", "name = \"B\"\nbase = \"a\"\n"))}, Empty(), "a circle");
  CheckVerdict(plan, 0, "does not load", "a circle");
  CheckVerdict(plan, 1, "does not load", "a circle");

  // Names.
  here = Empty();
  Put(&here, BundleKind::kTheme, "harbor", {{"crescent.toml", kTheme}, {"notes.txt", "mine"}, {".DS_Store", "x"}});
  One(harbor, here, "here", "other files beside a theme are no part of it");
  here.folders[0].problem = "is a link";
  One(harbor, here, "something else here", "a folder that cannot be read is something else");
  for (const std::string name : {"harbor", "Harbor", "HARBOR"}) {
    here = Empty();
    here.theme_names.names = {name};
    One(harbor, here, "something else here", "the name " + name + " is there");
  }
  here = Empty();
  here.theme_names.whole = false;
  One(harbor, here, "could not be read", "a folder that was not listed");
  here = Empty();
  for (size_t i = 0; i < kMaxUserThemes; ++i) here.theme_names.names.push_back("t" + std::to_string(100 + i));
  One(harbor, here, "one theme too many", "the 65th theme, which would push out the last");
  here.theme_names.names.pop_back();
  One(harbor, here, "added", "the 64th");
  One(Folder("theme", "zz", TextFile("crescent.toml", kTheme)), here, "added", "the 64th at the end");
}

void Boosts() {
  const std::string files = TextFile("boost.toml", std::string(kBoostToml) + "enabled = true # on\n") + "," + TextFile("style.css", kCss);
  const std::string item = Folder("boost", "mail.example.com", files);
  const Planned plan = Plan({item}, Empty(), "a SuperBoost of data");
  CheckVerdict(plan, 0, "added", "a SuperBoost of data");
  const BundleWrites writes = plan.Choose({0}, Empty());
  Check(writes.folders.size() == 1 && writes.review.empty() && writes.folders[0].folder == "superboosts/mail.example.com" && writes.folders[0].files.size() == 2, "is a folder to write");
  if (!writes.folders.empty()) {
    Equal(writes.folders[0].files[0].bytes, std::string(kBoostToml) + "enabled = false # on\n", "switched off");
    Equal(writes.folders[0].files[1].bytes, kCss, "and the rest as it was");
  }
  Check(plan.items()[0].view.sites == std::vector<std::string>{"mail.example.com"}, "its sites are shown");
  CheckHas(plan.items()[0].view.files[0].text, "enabled = false # on", "and the text that is written");
  Equal(plan.items()[0].view.name, "Wide mail", "and its name");
  {
    const Planned bare = Plan({Folder("boost", "mail.example.com", TextFile("style.css", kCss))}, Empty(), "a SuperBoost with no boost.toml");
    CheckVerdict(bare, 0, "added", "a SuperBoost with no boost.toml");
    const BundleWrites made = bare.Choose({0}, Empty());
    Check(made.folders.size() == 1 && made.folders[0].files.size() == 2 && !ReadBoostFile("mail.example.com", std::string_view(made.folders[0].files[0].bytes), Os::kMac, nullptr).enabled,
          "gets one that says off");
    Check(bare.items()[0].view.sites == std::vector<std::string>{"mail.example.com"}, "and its folder's name is its site");
  }
  // Code.
  const auto with = [](const std::string& more) { return Folder("boost", "mail.example.com", TextFile("boost.toml", kBoostToml) + "," + more); };
  One(with(TextFile("script.js", "1;\n")), Empty(), "review", "a script");
  One(with(TextFile("script.js", "")), Empty(), "review", "an empty script");
  One(with(TextFile("style.css", "@import url(https://x.example/a.css);\n")), Empty(), "review", "CSS that loads");
  One(with(TextFile("zap.css", "a { background: u\\72l(//x.example/a) }\n")), Empty(), "review", "CSS that loads, with an escape");
  One(Folder("boost", "mail.example.com", TextFile("boost.toml", std::string(kBoostToml) + "[vars]\npic = \"url(https://x.example/a)\"\n") + "," + TextFile("style.css", kCss)), Empty(), "review", "a variable that loads");
  {
    const Planned code = Plan({with(TextFile("script.js", "alert('\xE2\x80\xAE');\n"))}, Empty(), "code");
    const BundleWrites made = code.Choose({0}, Empty());
    Check(made.folders.empty() && made.review.size() == 1, "code is no folder to write");
    if (!made.review.empty()) {
      std::vector<CodeFileInput> inputs;
      for (const BundleFile& file : made.review[0].files) {
        CodeFileInput input;
        input.path = file.path;
        input.bytes = file.bytes;
        inputs.push_back(input);
      }
      Equal(BuildTrustItem(made.review[0].kind, made.review[0].id, inputs).hash, made.review[0].hash, "its hash is the one of the approval");
      CheckHas(made.review[0].files[0].bytes, "enabled = false", "it is switched off too");
    }
    CheckHas(code.items()[0].view.files[1].text, "\\u{202E}", "what turns the reading order round is written out");
  }
  // Not at all.
  One(with(TextFile("readme.md", "x")), Empty(), "readme.md", "another file");
  One(with(TextFile("sub/style.css", kCss)), Empty(), "sub", "a folder in it");
  One(Folder("boost", "mail.example.com", TextFile("boost.toml", kBoostToml)), Empty(), "has no script.js, style.css or zap.css", "a boost.toml alone");
  One(Folder("boost", "mail.example.com", TextFile("boost.toml", "sites = [") + "," + TextFile("style.css", kCss)), Empty(), "", "a boost.toml with a mistake");
  One(Folder("boost", "mail.example.com", TextFile("boost.toml", "sites = []\n") + "," + TextFile("style.css", kCss)), Empty(), "no page", "for no page");
  One(Folder("boost", "co.uk", TextFile("boost.toml", "sites = [\"*.co.uk\"]\n") + "," + TextFile("style.css", kCss)), Empty(), "", "a whole public suffix");
  One(Folder("boost", "Mail.example.com", TextFile("style.css", kCss)), Empty(), "", "an id with a capital");
  One(Folder("boost", "../x", TextFile("style.css", kCss)), Empty(), "", "an id that goes up");
  One(Folder("boost", "mail.example.com", "\"style.css\":{\"base64\":\"/w==\"}"), Empty(), "", "CSS that is no text");
  // Here.
  BundleHere here = Empty();
  Put(&here, BundleKind::kBoost, "mail.example.com", {{".DS_Store", "x"}, {"style.css", kCss}, {"boost.toml", std::string(kBoostToml) + "enabled = true # on\n"}});
  One(item, here, "here", "the same one, which is on here");
  here.folders[0].files[2].bytes = std::string(kBoostToml) + "enabled = false # on\n";
  One(item, here, "here", "and off");
  here.folders[0].files[1].bytes += " ";
  One(item, here, "something else here", "another one");
  One(with(TextFile("script.js", "1;\n")), here, "something else here", "code for a name that is taken does not go to review");
  here = Empty();
  for (size_t i = 0; i < kMaxSuperBoosts; ++i) here.boost_names.names.push_back("n" + std::to_string(1000 + i));
  One(item, here, "one SuperBoost too many", "the 201st");
}

void Mods() {
  const std::string item = ModItem("example.tidy");
  const Planned plan = Plan({item}, Empty(), "a mod");
  CheckVerdict(plan, 0, "review", "a mod");
  const BundleWrites writes = plan.Choose({0}, Empty());
  Check(writes.folders.empty() && writes.review.size() == 1 && writes.review[0].files == ModFiles("example.tidy") && writes.review[0].hash.size() == 64, "goes to review as it is");
  Check(!plan.items()[0].view.files.empty() && plan.items()[0].view.files.size() == ModFiles("example.tidy").size(), "its files are shown");
  BundleHere here = Empty();
  std::vector<BundleFile> mine = ModFiles("example.tidy");
  mine.push_back({".git/HEAD", "x"});
  Put(&here, BundleKind::kMod, "example.tidy", mine);
  One(item, here, "here", "the same mod");
  here.folders[0].files[0].bytes += "\n";
  One(item, here, "something else here", "another version: a file only adds");
  One(ModItem("example.tidy", "example.other"), Empty(), "", "a mod under another name");
  {
    std::string item_of_ours = ModItem("example.tidy", "crescent.tidy");
    for (size_t at = 0; (at = item_of_ours.find("example.tidy", at)) != std::string::npos;) item_of_ours.replace(at, 12, "crescent.tidy");
    One(item_of_ours, Empty(), "ships with Crescent", "a name of Crescent's");
  }
  One(Folder("mod", "example.tidy", TextFile("a.js", "1")), Empty(), "", "no manifest");
  One(Folder("mod", "example.tidy", TextFile("node_modules/a.js", "1")), Empty(), "", "node_modules");
}

void CommandKinds() {
  const auto value = [](const std::string& more) { return Entry("user.a", "{\"title\":\"A\"," + more + "}"); };
  One(value("\"url\":\"https://example.com/{query}\",\"aliases\":[\"ex\"]"), Empty(), "added", "an address");
  One(value("\"open\":{\"url\":\"https://example.com/\",\"in\":\"split\"}"), Empty(), "added", "an open with an address");
  One(value("\"steps\":[\"tab.new\",{\"wait_ms\":300},{\"open\":{\"url\":\"http://example.com/\"}}]"), Empty(), "added", "steps");
  One(value("\"run\":[\"scripts/x\"]"), Empty(), "runs a program", "a run");
  One(value("\"aliases\":[\"x\"],\"provider\":{\"run\":[\"scripts/x\",\"{query}\"]}"), Empty(), "runs a program", "a provider");
  One(value("\"open\":{\"path\":\"/Applications/X.app\"}"), Empty(), "opens a file or a folder", "an open with a path");
  One(value("\"open\":{\"path\":\"{downloads}\"}"), Empty(), "opens a file or a folder", "an open with a place");
  One(value("\"steps\":[\"tab.new\",{\"run\":[\"scripts/x\"]}]"), Empty(), "runs a program", "a run step");
  One(value("\"steps\":[{\"open\":{\"path\":\"~/x\"}}]"), Empty(), "opens a file or a folder", "a path in a step");
  One(value("\"steps\":[\"superboost.toggle_site\"]"), Empty(), "which can turn on a SuperBoost", "a step that may turn on a script");
  One(value("\"steps\":[\"url.email\"]"), Empty(), "opens the mail app", "the mail app");
  One(value("\"steps\":[\"page.go_home\"]"), Empty(), "opens the Home page", "not known is not a no");
  One(value("\"steps\":[\"mode.off\"]"), Empty(), "mode", "a mode");
  One(value("\"steps\":[\"mods.panel.example.tidy\"]"), Empty(), "", "a mod's panel");
  One(value("\"steps\":[\"user.b\"]"), Empty(), "runs user.b, which is not in the file", "a step to nothing");
  One(value("\"url\":\"javascript:alert(1)\""), Empty(), "https://", "javascript:");
  One(value("\"url\":\"file:///etc/passwd\""), Empty(), "https://", "file:");
  One(value("\"url\":\"https://user:pw@example.com/\""), Empty(), "user name", "a password");
  for (const std::string address : {"https://ex\xD0\xB0mple.com/", "https://evil.example\\\\.good.example/", "https://ex%61mple.com/", "https://a\xE2\x80\xAE" "b.com/"}) {
    One(value("\"url\":\"" + address + "\""), Empty(), "", "a site that does not look like what it is: " + address);
    One(value("\"open\":{\"url\":\"" + address + "\"}"), Empty(), "", "and in an open: " + address);
    One(value("\"steps\":[{\"open\":{\"url\":\"" + address + "\"}}]"), Empty(), "", "and in a step: " + address);
  }
  One(value("\"url\":\"https://example.com/\",\"colour\":1"), Empty(), "colour", "a field nobody knows");
  One(value("\"url\":\"https://example.com/\",\"aliases\":null"), Empty(), "null", "a null");
  One(value("\"url\":\"https://example.com/\",\"id\":\"user.b\""), Empty(), "second id", "an id of its own");
  One(value("\"steps\":[{\"wait_ms\":3e2}]"), Empty(), "", "a number with an exponent");
  One(Entry("user.a", "[]"), Empty(), "not an entry", "a list");
  One(Entry("user.a", "\"x\""), Empty(), "not an entry", "a text");
  for (const std::string id : {"crescent.a", "a", "User.a", "local.a", "tab.new", " user.a"}) One(Entry(id, kPage), Empty(), "does not start with", "the id " + id);
  for (const std::string id : {"user.", "user.A", "user.a b", "user.a/b", "user.\xE2\x80\xAE"}) One(Entry(id, kPage), Empty(), "", "the id " + id);

  Planned plan = Plan({Entry("user.chain", R"({"title":"C","steps":["user.a","tab.new"]})"), Entry("user.a", kPage)}, Empty(), "a chain before what it runs");
  CheckVerdict(plan, 0, "added", "a chain before what it runs");
  CheckVerdict(plan, 1, "added", "and what it runs");
  plan = Plan({Entry("user.chain", R"({"title":"C","steps":["user.a"]})"), Entry("user.a", R"({"title":"A","run":["scripts/x"]})"), Entry("user.b", kPage)}, Empty(), "a chain to a program");
  CheckVerdict(plan, 0, "runs user.a, which runs a program", "a chain to a program");
  CheckVerdict(plan, 1, "runs a program", "the program");
  CheckVerdict(plan, 2, "added", "the one beside them");
  plan = Plan({Entry("user.x", R"({"title":"C","steps":["user.y"]})"), Entry("user.y", R"({"title":"C","steps":["user.x"]})")}, Empty(), "a circle");
  CheckVerdict(plan, 0, "", "a circle");
  CheckVerdict(plan, 1, "", "a circle");
  plan = Plan({Entry("user.x", R"({"title":"C","steps":["user.y"]})"), Entry("user.y", "{\"title\":\"Y\",\"url\":\"https://ex\xD0\xB0mple.com/\"}")}, Empty(), "a chain to a refused page");
  CheckVerdict(plan, 0, "runs user.y, which", "a chain to a refused page");
}

void CommandsHere() {
  const std::string a = Entry("user.a", kPage);
  const std::string chain = Entry("user.chain", R"({"title":"C","steps":["user.a"]})");
  BundleHere here = Empty();
  // What is a page in the file is a program here.
  SetText(&here.commands, Commands({R"({"id":"user.a","title":"Deploy","run":["scripts/deploy"]})"}));
  Planned plan = Plan({chain, a, Key("Mod+Alt+Shift+9", "user.a")}, here, "a program here");
  CheckVerdict(plan, 0, "runs user.a, which runs a program", "a chain that is a program only with the entries here");
  CheckVerdict(plan, 1, "is another command here", "the id is taken");
  CheckVerdict(plan, 2, "runs a program", "a key that starts a program only with the entries here");
  Check(!plan.Choose(All(plan), here).commands && !plan.Choose(All(plan), here).keybindings, "nothing is written");
  // The same from local/, which the browser does not read yet.
  here = Empty();
  SetText(&here.local_commands, Commands({R"({"id":"user.a","title":"Deploy","run":["scripts/deploy"]})"}));
  plan = Plan({chain, a}, here, "a program in local/");
  CheckVerdict(plan, 0, "runs user.a, which runs a program", "a chain to a program of local/");
  CheckVerdict(plan, 1, "is another command here", "an id that local/ has");
  // Of local/ and of commands.jsonc, when they differ.
  SetText(&here.commands, Commands({R"({"id":"user.a","title":"Standup","url":"https://example.com/standup"})"}));
  plan = Plan({chain, a, Key("Mod+Alt+Shift+9", "user.a")}, here, "a page here and a program in local/");
  CheckVerdict(plan, 1, "here", "the page is here");
  CheckVerdict(plan, 0, "runs a program", "and a chain to it is a program");
  CheckVerdict(plan, 2, "runs a program", "and a key to it too");
  // Another page of that name.
  here = Empty();
  SetText(&here.commands, Commands({R"({"id":"user.a","title":"Mine","url":"https://example.com/mine"})"}));
  plan = Plan({chain, a, Key("Mod+Alt+Shift+9", "user.a")}, here, "another page");
  CheckVerdict(plan, 0, "runs user.a, which is not added", "a chain does not run another page than it was made for");
  CheckVerdict(plan, 2, "runs user.a, which is not added", "nor does a key");
  // An entry with a mistake holds its id too.
  SetText(&here.commands, Commands({R"({"id":"user.a","title":"Mine"})"}));
  One(a, here, "is another command here", "an entry with a mistake");
  SetText(&here.commands, Commands({std::string(R"({"url":"https://example.com/standup","id":"user.a","title":"Standup"})")}));
  One(a, here, "here", "the same entry, in another order");
  // An entry here that waits for the id.
  SetText(&here.commands, Commands({R"({"id":"user.mine","title":"Mine","steps":["user.a","tab.close"]})", R"({"id":"user.mine2","title":"Mine","steps":["user.a",{"run":["scripts/x"]}]})"}));
  One(a, here, "would change what another command does", "an entry of the person's would start to work");
  // An entry that only this kind of computer reads: a chain with a path of Windows.
  SetText(&here.commands, Commands({R"({"id":"user.mine","title":"Mine","steps":["user.a",{"open":{"path":"C:\\Work\\x.txt"}}]})"}));
  here.command_context->windows = true;
  One(a, here, "would change what another command does", "a chain with a path of Windows, on Windows");
  SetText(&here.local_commands, here.commands.text);
  here.commands.state = BundleHereText::State::kAbsent;
  One(a, here, "would change what another command does", "the same in local/");
  here.local_commands.state = BundleHereText::State::kAbsent;
  One(Entry("user.p", R"({"title":"P","steps":["tab.new",{"open":{"path":"C:\\Work\\x.txt"}}]})"), here, "", "a path of Windows from a file");
  here.command_context.reset();
  One(a, here, "it is not known how Crescent reads commands", "nobody said how commands are read");
  One(Key("Mod+Alt+Shift+9", "tab.new"), here, "it is not known how Crescent reads commands", "nor for a key");
  here.command_context.emplace();
  // The file.
  SetText(&here.commands, "{\n\"commands\": [\n{]\n}");
  One(a, here, "fix line 3 of commands.jsonc first", "a mistake in the file");
  here = Empty();
  SetText(&here.local_commands, "{\n{");
  One(a, here, "fix line 2 of local/commands.jsonc first", "a mistake in the local file");
  SetText(&here.commands, "{\"commands\": {}}");
  here.local_commands.state = BundleHereText::State::kAbsent;
  One(a, here, "not a list", "no list");
  here.commands.state = BundleHereText::State::kProblem;
  here.commands.problem = "is a link";
  One(a, here, "commands.jsonc is a link", "a file that is a link");
  here = Empty();
  std::vector<std::string> many;
  for (size_t i = 0; i < kMaxCommandEntries; ++i) many.push_back("{\"id\":\"user.n" + std::to_string(i) + "\",\"title\":\"N\",\"url\":\"https://example.com/\"}");
  SetText(&here.commands, Commands(many));
  One(a, here, "200 entries", "the 201st");
  // Comments and everything else stay.
  many.resize(1);
  SetText(&here.commands, Commands(many));
  plan = Plan({a, chain, Folder("theme", "harbor", TextFile("crescent.toml", kTheme))}, here, "beside another");
  const BundleWrites writes = plan.Choose({0, 1}, here);
  Check(writes.commands && writes.folders.empty() && writes.not_written.empty() && writes.commands->items == std::vector<size_t>{0, 1} && writes.commands->expects == here.commands.text, "one text for both");
  if (writes.commands) {
    CheckHas(writes.commands->text, "// mine", "comments stay");
    for (const size_t i : {size_t{0}, size_t{1}}) {
      std::string line = plan.items()[i].view.files.at(0).text;
      line.pop_back();
      CheckHas(writes.commands->text, line, "what was shown is what is written");
    }
  }
}

void Keys() {
  const std::string chord = "Mod+Alt+Shift+9";
  const std::string a = Entry("user.a", kPage);
  Planned plan = Plan({Key(chord, "user.a"), a, Key("Mod+Alt+Shift+8", "tab.new")}, Empty(), "keys");
  for (size_t i = 0; i < 3; ++i) CheckVerdict(plan, i, "added", "a key, " + std::to_string(i));
  BundleWrites writes = plan.Choose(All(plan), Empty());
  Check(writes.keybindings && !writes.keybindings->expects && writes.keybindings->items == std::vector<size_t>{0, 2}, "a new file");
  if (writes.keybindings) {
    const std::vector<std::string> ids = {"user.a"};
    const KeybindingsResolved read = ResolveKeybindings(writes.keybindings->text, Os::kMac, ids);
    Check(read.warnings.empty() && read.keys.size() == 2, "it reads back");
  }
  CheckHas(plan.items()[0].view.facts.at(0), "runs user.a (Standup)", "it says what it runs");
  Equal(plan.items()[0].view.files.at(0).text, "\"Mod+Alt+Shift+9\" = \"user.a\"\n", "and shows its line");
  writes = plan.Choose({0}, Empty());
  Check(!writes.keybindings && writes.not_written.size() == 1 && Has(writes.not_written[0].reason, "runs user.a, which is not added"), "a key without its command");
  writes = plan.Choose({2}, Empty());
  Check(writes.keybindings && !writes.commands, "a key of Crescent's command needs no other");

  One(Key(chord, "user.a"), Empty(), "neither one of Crescent's commands nor a command in the file", "a command that is not in the file");
  One(Key(chord, "url.email"), Empty(), "opens the mail app", "a command that starts an app");
  One(Key(chord, "mode:work"), Empty(), "neither", "a mode");
  One(Key(chord, ""), Empty(), "turns a key off", "a key that is turned off");
  One("{\"kind\":\"key\",\"id\":\"Mod+Alt+Shift+9\",\"value\":{\"command\":\"tab.new\",\"priority\":\"website\"}}", Empty(), "says more", "a priority");
  One("{\"kind\":\"key\",\"id\":\"Mod+Alt+Shift+9\",\"value\":1}", Empty(), "does not name a command", "a number");
  for (const std::string id : {"Mod+G A", "hold:Alt", "mouse:4", "gesture:swipe3_left"}) One(Key(id, "tab.new"), Empty(), "only keys that are pressed together", id);
  for (const std::string id : {"K", "Mod+", "Mod+\xE2\x80\xAEK", "all", "Mod+T\"\n[macos]\n\"Mod+Q"}) One(Key(id, "tab.new"), Empty(), "is not a key", "the keys " + WholeCodeText(id));
  One(Key("Mod+T", "tab.new"), Empty(), "does something here already: command_bar.open", "a key that ships with Crescent");
  One(Key("Mod+C", "tab.new"), Empty(), "", "copy");
  One(Key("Mod+Q", "tab.new"), Empty(), "", "quit");
  plan = Plan({Key(chord, "tab.new"), Key("shift+alt+mod+9", "page.find")}, Empty(), "one key in two spellings");
  CheckVerdict(plan, 0, "added", "the first spelling");
  CheckVerdict(plan, 1, "is the same key as another one of the file", "the second spelling");

  BundleHere here = Empty();
  const auto text = [&](const std::string& lines, const std::string& want, const std::string& what) {
    SetText(&here.keybindings, lines);
    One(Key(chord, "tab.new"), here, want, what);
  };
  text("[all]\n\"Mod+Alt+Shift+9\" = \"tab.new\"\n", "here", "the same line");
  text("[all]\n\"shift+alt+mod+9\" = \"tab.new\"\n", "here", "the same line in another spelling");
  text("[all]\n\"shift+alt+mod+9\" = \"page.find\"\n", "for something else", "another line");
  text("[all]\n\"Mod+Alt+Shift+9\" = \"user.gone\"\n", "for something else", "a line that the reader passes over");
  text("[all]\n\"Mod+Alt+Shift+9\" = \"\"\n", "for something else", "a line that turns it off");
  text("[macos]\n\"Mod+Alt+Shift+9\" = \"tab.new\"\n", "here", "a line of this system: what the key does counts, wherever it is written");
  text("[all]\n\"Mod+Alt+Shift+9\" = \"tab.new\"\n[macos]\n\"Mod+Alt+Shift+9\" = \"page.find\"\n", "for something else", "a line of this system over the same line in [all]");
  text("[all]\n\"Mod+Alt+Shift+9\" = { command = \"tab.new\", priority = \"website\" }\n", "for something else", "the same command, but the page has the key first");
  One(Key("Mod+T", "command_bar.open"), Empty(), "here", "a key that ships with Crescent and does that already");
  text("[linux]\n\"Mod+Alt+Shift+9\" = \"page.find\"\n", "added", "a line of another system");
  text("[macos]\n\"Mod+Alt+Shift+9 A\" = \"page.find\"\n", "starts a sequence", "the start of a sequence");
  text("[macos]\n\"Mod+Alt+Shift+8\" = \"\"\n", "added", "another key that is off");
  text("[all\n", "fix line 1 of keybindings.toml first", "a mistake");
  text("all = 1\n", "cannot be added to keybindings.toml", "no table");
  text("[all]\n\"Mod+Alt+Shift+7\" = \"page.find\" # mine\n", "added", "beside another line");
  plan = Plan({Key(chord, "tab.new")}, here, "beside another line");
  writes = plan.Choose({0}, here);
  Check(writes.keybindings && writes.keybindings->expects == here.keybindings.text && Has(writes.keybindings->text, "\"Mod+Alt+Shift+7\" = \"page.find\" # mine"), "the line and its comment stay");
  here = Empty();
  here.keys_in_use = {{*ParseKeyChord(chord, Os::kMac).chord}};
  One(Key(chord, "tab.new"), here, "does something here already", "a key of a SuperBoost");
  here.keys_in_use.reset();
  One(Key(chord, "tab.new"), here, "it is not known which other keys", "nobody said which keys are taken");
  // A choice that Settings still holds stands above the file.
  here = Empty();
  const KeyChord nine = *ParseKeyChord(chord, Os::kMac).chord;
  here.saved_keys = {{{"page.find", nine}}};
  One(Key(chord, "tab.new"), here, "does something here already: page.find", "a key that Settings gave to another command");
  One(Key(chord, "page.find"), here, "here", "a key that Settings gave to this command");
  SetText(&here.keybindings, "[all]\n\"Mod+Alt+Shift+9\" = \"tab.new\"\n\"Mod+Alt+Shift+8\" = \"page.find\"\n");
  One(Key(chord, "tab.new"), here, "for something else", "a line that a choice in Settings beats is not what the key does");
  One(Key("Mod+Alt+Shift+8", "page.find"), here, "for something else", "nor is a line for a command that has a choice");
  for (const std::optional<KeyChord>& key : {std::optional<KeyChord>(nine), std::optional<KeyChord>()}) {
    here = Empty();
    here.saved_keys = {{{"page.find", key}}};
    One(Key("Mod+Alt+Shift+8", "page.find"), here, "would do nothing here: Settings holds a choice of its own for page.find", "a key for a command that has a choice, or was cleared");
    One(Key("Mod+Alt+Shift+8", "tab.new"), here, "added", "and one that has none");
  }
  here.saved_keys.reset();
  One(Key(chord, "tab.new"), here, "it is not known which keys Settings holds", "nobody looked at what Settings holds");
  here = Empty();
  here.keybindings = BundleHereText();
  One(Key(chord, "tab.new"), here, "was not looked at", "a file nobody looked at");
  here = Empty();
  here.os = Os::kLinux;
  One(Key("Cmd+Shift+Alt+9", "tab.new"), here, "is not a key on this system", "a key of another system");
  // [all] is for every system: what one of them does not have, or keeps for itself, neither arrives nor leaves.
  for (const std::string id : {"Cmd+Alt+Shift+9", "Fn+9", "Mod+Ctrl+9", "Mod+Alt+F1", "Alt+Shift+Tab", "Alt+Escape"}) {
    One(Key(id, "tab.new"), Empty(), "is not a key on every system", "only on this system: " + id);
    here = Empty();
    SetText(&here.keybindings, "[all]\n\"" + id + "\" = \"tab.new\"\n\"Mod+Alt+Shift+8\" = \"tab.new\"\n");
    CheckRow(ListShareable(here), BundleKind::kKey, id, "is not a key on every system");
    CheckRow(ListShareable(here), BundleKind::kKey, "Mod+Alt+Shift+8", "");
  }
  for (const Os os : kEverySystem) {
    here = Empty();
    here.os = os;
    One(Key("Mod+Shift+9", "tab.new"), here, "added", "a key of every system");
    One(Key("Mod+Alt+Shift+9", "tab.new"), here, os == Os::kWindows ? "would come with a warning here: " : "added", "Ctrl and Alt together");
    One(Key("Mod+Alt+Shift+F9", "tab.new"), here, "added", "with a key that types nothing");
  }
  std::string full = "[all]\n";
  for (size_t i = 0; i < kMaxKeybindingLines; ++i) full += "\"x" + std::to_string(i) + "\" = \"page.find\"\n";
  here = Empty();
  SetText(&here.keybindings, full);
  One(Key(chord, "tab.new"), here, "would not be read here", "past the lines that are read");
  // The last line that is read stands in a table of its own below: one more line above it pushes it out.
  full = "[all]\n";
  for (size_t i = 0; i + 1 < kMaxKeybindingLines; ++i) full += "\"x" + std::to_string(i) + "\" = \"page.find\"\n";
  SetText(&here.keybindings, full + "[all.\"Mod+Alt+Shift+1\"]\ncommand = \"page.find\"\n");
  One(Key(chord, "tab.new"), here, "would change what another key does here", "a line that pushes another out");
}

void NotLookedAt() {
  const std::vector<std::string> items = {Folder("theme", "harbor", TextFile("colors.toml", "background = \"#102030\"\nforeground = \"#ffffff\"\n")),
                                          Folder("boost", "mail.example.com", TextFile("style.css", kCss)), Folder("boost", "b.example.com", TextFile("script.js", "1")),
                                          Entry("user.a", kPage), Key("Mod+Alt+Shift+9", "tab.new"), ModItem("example.tidy")};
  const Planned plan = Plan(items, BundleHere(), "nobody looked");
  for (size_t i = 0; i < items.size(); ++i) CheckVerdict(plan, i, "cannot be added", "nobody looked, " + std::to_string(i));
  const Planned good = Plan(items, Empty(), "everything looked at");
  const BundleWrites writes = good.Choose(All(good), BundleHere());
  Check(writes.folders.empty() && writes.review.empty() && !writes.commands && !writes.keybindings && writes.not_written.size() == items.size(), "nothing is written for a computer nobody looked at");
  Check(ReadBundle("x").bundle == std::nullopt && PlanBundle(Bundle(), Empty()).items().empty() && Planned().Choose({0, 7}, Empty()).not_written.size() == 2, "nothing comes of nothing");
  const BundleRead read = ReadBundle(File({items[0], Folder("theme", "../x", TextFile("crescent.toml", kTheme)), items[1], items[3], items[5], Folder("mod", "/etc", TextFile("a", ""))}));
  Check(read.bundle && read.bundle->FoldersToRead() == std::vector<BundleName>{{BundleKind::kTheme, "harbor"}, {BundleKind::kBoost, "mail.example.com"}, {BundleKind::kMod, "example.tidy"}},
        "only good ids are names to look for");
}

// Each refused item taken out: the others are as they were.
void OneDoesNotChangeAnother() {
  const std::vector<std::string> items = {
      Folder("theme", "harbor", TextFile("crescent.toml", kTheme)), Folder("theme", "Bad", TextFile("crescent.toml", kTheme)), Folder("theme", "broken", TextFile("crescent.toml", "x")),
      Folder("boost", "a.example.com", TextFile("style.css", kCss)), Folder("boost", "b.example.com", TextFile("other", "")), ModItem("example.tidy"), Folder("mod", "x.y", TextFile("a", "")),
      Entry("user.a", kPage), Entry("user.run", R"({"title":"R","run":["scripts/x"]})"), Entry("user.bad", "{}"), Entry("user.taken", kPage), Key("Mod+Alt+Shift+9", "user.a"),
      Key("Mod+Alt+Shift+8", "user.run"), Key("nonsense", "tab.new"), "{\"kind\":\"later\",\"id\":\"x\"}"};
  BundleHere here = Empty();
  SetText(&here.commands, Commands({R"({"id":"user.taken","title":"T","run":["scripts/x"]})"}));
  const Planned whole = Plan(items, here, "all of them");
  for (size_t out = 0; out < items.size(); ++out) {
    if (whole.items()[out].verdict != BundleVerdict::kNotAdded) continue;
    std::vector<std::string> rest = items;
    rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(out));
    const Planned plan = Plan(rest, here, "without one");
    for (size_t i = 0; i < items.size(); ++i) {
      if (i == out) continue;
      const BundlePlanItem& was = whole.items()[i];
      const BundlePlanItem& is = plan.items()[i < out ? i : i - 1];
      Check(was.verdict == is.verdict && was.view == is.view, "item " + std::to_string(i) + " is the same without item " + std::to_string(out));
    }
  }
  size_t good = 0;
  for (const BundlePlanItem& item : whole.items()) good += item.verdict != BundleVerdict::kNotAdded;
  Check(good == 5, "and five of them are good");
}

void Choosing() {
  const std::vector<std::string> items = {Folder("theme", "harbor", TextFile("crescent.toml", kTheme)), Entry("user.a", kPage), Entry("user.b", R"({"title":"B","steps":["user.a"]})"),
                                          Key("Mod+Alt+Shift+9", "user.b"), Folder("theme", "Bad", TextFile("crescent.toml", kTheme)), ModItem("example.tidy")};
  const Planned plan = Plan(items, Empty(), "choosing");
  BundleWrites writes = plan.Choose({}, Empty());
  Check(writes.folders.empty() && writes.review.empty() && !writes.commands && !writes.keybindings && writes.not_written.empty(), "nothing ticked, nothing written");
  writes = plan.Choose({4, 99}, Empty());
  Check(writes.not_written.size() == 2 && writes.folders.empty() && Has(writes.not_written[0].reason, "not a name for a theme"), "a refused item cannot be ticked");
  // The id was taken while the dialog was open.
  BundleHere later = Empty();
  SetText(&later.commands, Commands({R"({"id":"user.a","title":"Deploy","run":["scripts/deploy"]})"}));
  later.theme_names.names = {"harbor"};
  writes = plan.Choose(All(plan), later);
  Check(writes.folders.empty() && !writes.commands && !writes.keybindings && writes.review.size() == 1 && writes.not_written.size() == 5, "only the mod is left when the names are taken");
  for (const BundleNotWritten& one : writes.not_written) {
    if (one.item == 1) CheckHas(one.reason, "is another command here", "the command says why");
    if (one.item == 3) CheckHas(one.reason, "runs a program", "the key says why");
  }
  // The same thing arrived in the meantime: nothing to write for it, and what needs it goes on.
  later = Empty();
  SetText(&later.commands, Commands({R"({"id":"user.a","title":"Standup","url":"https://example.com/standup"})"}));
  writes = plan.Choose({1, 2, 3}, later);
  Check(writes.commands && writes.commands->items == std::vector<size_t>{2} && writes.keybindings && writes.not_written.size() == 1 && writes.not_written[0].reason == "is already here",
        "what is here now is not written again");
  // The same answer, and another look: the keys have other names on another system.
  later = Empty();
  later.os = Os::kLinux;
  const Planned control = Plan({Key("Ctrl+Alt+Shift+9", "tab.new")}, Empty(), "a key with Ctrl");
  CheckVerdict(control, 0, "added", "a key with Ctrl");
  CheckVerdict(Plan({Key("Ctrl+Alt+Shift+9", "tab.new")}, later, "a key with Ctrl elsewhere"), 0, "added", "a key with Ctrl elsewhere");
  writes = control.Choose({0}, later);
  Check(!writes.keybindings && writes.not_written.size() == 1 && writes.not_written[0].reason == "is not as it was shown", "what looks different now is not written");
  // What was shown is what is written.
  writes = plan.Choose(All(plan), Empty());
  Check(writes.folders.size() == 1 && writes.folders[0].folder == "themes/harbor" && writes.folders[0].files == std::vector<BundleFile>{{"crescent.toml", kTheme}}, "a theme's bytes");
  // Opening it again once everything is written.
  BundleHere after = Empty();
  Put(&after, BundleKind::kTheme, "harbor", writes.folders.empty() ? std::vector<BundleFile>() : writes.folders[0].files);
  if (writes.commands) SetText(&after.commands, writes.commands->text);
  if (writes.keybindings) SetText(&after.keybindings, writes.keybindings->text);
  const Planned again = Plan(items, after, "again");
  for (size_t i = 0; i < 4; ++i) CheckVerdict(again, i, "here", "opened a second time, " + std::to_string(i));
}

void Shown() {
  const std::string address = "https://example.com/" + std::string(1500, 'a') + "\xE2\x80\xAE" "gpj.exe?u={url}";
  const Planned plan = Plan({Entry("user.a", "{\"title\":\"A\",\"url\":" + Str(address) + "}"),
                                Folder("theme", "harbor", TextFile("crescent.toml", std::string(kTheme) + "# \xE2\x80\xAE x\r# y\xE2\x80\xA8z\n\t#\xE2\x80\x8B\n")),
                                Folder("theme", "h\xE2\x80\xAE" "arbor", TextFile("crescent.toml", kTheme)),
                                Entry("user.t", R"({"title":"T","steps":["tab.new",{"open":{"url":"https://example.com/two"}}]})")},
                               Empty(), "shown");
  Check(plan.items()[0].verdict == BundleVerdict::kWillBeAdded && plan.items()[0].view.addresses.size() == 1, "a long address");
  if (!plan.items()[0].view.addresses.empty()) {
    const std::string& shown = plan.items()[0].view.addresses[0];
    Check(shown.starts_with("https://example.com/aaaa") && shown.ends_with("a\\u{202E}gpj.exe?u={url}") && shown.size() > 1500, "is shown whole, with the mark written out");
  }
  Check(!plan.items()[0].view.facts.empty() && Has(plan.items()[0].view.facts[0], "address of the page you are on"), "and says that it gives the page's address away");
  Check(plan.items()[1].verdict == BundleVerdict::kNotAdded || !Has(plan.items()[1].view.files.at(0).text, "\xE2\x80\xAE"), "no mark in a theme's text");
  Equal(plan.items()[2].id, "h\\u{202E}arbor", "nor in an id");
  Check(plan.items()[3].view.addresses == std::vector<std::string>{"https://example.com/two"}, "the address of a step");
  for (const BundlePlanItem& item : plan.items()) {
    std::string all = item.kind + item.id + item.reason + item.view.name;
    for (const std::string& fact : item.view.facts) all += fact;
    for (const BundleShownFile& file : item.view.files) {
      all += file.path + file.text;
      Check(!file.cut, "nothing that is added is cut");
    }
    Check(!Has(all, "\xE2\x80\xAE") && !Has(all, "\r") && !Has(all, "\xE2\x80\x8B"), "no mark and no lone line end anywhere: " + item.id);
  }
  // A large SuperBoost of data is shown to its end.
  std::string css;
  while (css.size() < 200000) css += "a{color:red}/*\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B*/\n";
  const Planned large = Plan({Folder("boost", "a.example.com", TextFile("style.css", css + "/*end*/"))}, Empty(), "large CSS");
  Check(large.items()[0].verdict == BundleVerdict::kWillBeAdded && !large.items()[0].view.files.at(1).cut && large.items()[0].view.files.at(1).text.ends_with("/*end*/\n"), "large CSS, to its end");
}

// ---- making one ----

BundleHere Setup() {
  BundleHere here = Empty();
  Put(&here, BundleKind::kTheme, "harbor", {{"crescent.toml", kTheme}, {"notes.txt", "mine"}, {".DS_Store", "x"}});
  Put(&here, BundleKind::kTheme, "port", {{"crescent.toml", "name = \"Port\"\nbase = \"harbor\"\n"}});
  Put(&here, BundleKind::kTheme, "sea", {{"colors.toml", "background = \"#102030\"\nforeground = \"#ffffff\"\n"}, {"light.mode", ""}});
  Put(&here, BundleKind::kBoost, "mail.example.com", {{".DS_Store", "x"}, {"boost.toml", std::string(kBoostToml) + "enabled = true\n"}, {"style.css", kCss}});
  Put(&here, BundleKind::kBoost, "b.example.com", {{"script.js", "let a = \"\\u202e\";\r\n\t//\xE2\x80\xAE\n"}});
  std::vector<BundleFile> mod = ModFiles("example.tidy");
  mod.push_back({"icon.png", std::string("\x89PNG\r\n\x1a\n\0\xFF", 10)});
  mod.push_back({"empty.txt", ""});
  mod.push_back({"zero.txt", std::string("a\0b\x7F\x01", 5)});
  Put(&here, BundleKind::kMod, "example.tidy", mod);
  SetText(&here.commands, Commands({R"({ "id": "user.a", "title": "St\u00e4ndup", "url": "https://example.com/standup", "aliases": ["st"], "sites": null })",
                                    R"({ "id": "user.chain", "title": "C", "steps": ["user.a", {"wait_ms": 300}, {"command": "sidebar.toggle", "optional": true}] })",
                                    R"({ "id": "user.deploy", "title": "Deploy", "run": ["scripts/deploy"] })", R"({ "id": "user.dir", "title": "Dir", "open": {"path": "~/x"} })",
                                    R"({ "id": "user.uses", "title": "U", "steps": ["user.deploy"] })", R"({ "title": "none" })"}));
  SetText(&here.keybindings, "[all]\n\"Mod+Alt+Shift+9\" = \"user.chain\"\n\"Mod+Alt+Shift+8\" = \"tab.new\"\n\"Mod+Alt+Shift+7\" = \"user.deploy\"\n\"Mod+Alt+Shift+6\" = \"\"\n\"Mod+G A\" = \"tab.new\"\n"
                             "[macos]\n\"Mod+Alt+Shift+5\" = \"tab.new\"\n[linux]\n\"Mod+Alt+Shift+9\" = \"page.find\"\n");
  return here;
}
std::vector<BundleName> Names(const BundleShareList& list) {
  std::vector<BundleName> names;
  for (const BundleShareRow& row : list.rows) names.push_back(row.name);
  return names;
}
void Making() {
  const BundleHere here = Setup();
  const BundleShareList list = ListShareable(here);
  CheckRow(list, BundleKind::kTheme, "harbor", "");
  CheckRow(list, BundleKind::kTheme, "port", "");
  CheckRow(list, BundleKind::kTheme, "sea", "");
  CheckRow(list, BundleKind::kBoost, "mail.example.com", "");
  CheckRow(list, BundleKind::kBoost, "b.example.com", "");
  CheckRow(list, BundleKind::kMod, "example.tidy", "");
  CheckRow(list, BundleKind::kCommand, "user.a", "");
  CheckRow(list, BundleKind::kCommand, "user.chain", "");
  CheckRow(list, BundleKind::kCommand, "user.deploy", "runs a program");
  CheckRow(list, BundleKind::kCommand, "user.dir", "opens a file or a folder");
  CheckRow(list, BundleKind::kCommand, "user.uses", "runs user.deploy, which runs a program");
  CheckRow(list, BundleKind::kCommand, "entry 6", "has no id");
  CheckRow(list, BundleKind::kKey, "Mod+Alt+Shift+9", "");
  CheckRow(list, BundleKind::kKey, "Mod+Alt+Shift+8", "");
  CheckRow(list, BundleKind::kKey, "Mod+Alt+Shift+7", "runs a program");
  CheckRow(list, BundleKind::kKey, "Mod+Alt+Shift+6", "turns a key off");
  CheckRow(list, BundleKind::kKey, "Mod+G A", "pressed together");
  Check(list.keys_of_one_system == 2 && !Row(list, BundleKind::kKey, "Mod+Alt+Shift+5"), "the keys of one system are only counted");
  Check(Row(list, BundleKind::kKey, "Mod+Alt+Shift+9")->needs == std::vector<BundleName>{{BundleKind::kCommand, "user.chain"}} &&
            Row(list, BundleKind::kCommand, "user.chain")->needs == std::vector<BundleName>{{BundleKind::kCommand, "user.a"}} &&
            Row(list, BundleKind::kTheme, "port")->needs == std::vector<BundleName>{{BundleKind::kTheme, "harbor"}},
        "what goes with an item is named");
  Check(Row(list, BundleKind::kBoost, "mail.example.com")->view.sites == std::vector<std::string>{"mail.example.com"}, "a row names its sites");

  const MadeBundle made = MakeBundle(here, Names(list));
  Check(made.ok && made.items.size() == 10 && made.left_out.size() == 7, "ten leave and seven stay");
  for (const std::string word : {"notes.txt", "DS_Store", "scripts/", "deploy", "macos", "linux", "enabled = true", "// mine", "/Users"}) Check(!Has(made.text, word), "no " + word + " in the file");
  CheckHas(made.text, "enabled = false", "a SuperBoost leaves switched off");
  Check(MakeBundle(here, Names(list)).text == made.text, "the same again");

  // Opened where it was made.
  const BundleRead read = ReadBundle(made.text);
  Check(read.bundle && read.bundle->size() == 10, "it reads: " + read.problem);
  if (!read.bundle) return;
  const Planned same = Planned(*read.bundle, here);
  for (size_t i = 0; i < same.items().size(); ++i) CheckVerdict(same, i, "here", "opened where it was made: " + same.items()[i].kind + " " + same.items()[i].id);
  // And elsewhere.
  const Planned other = Planned(*read.bundle, Empty());
  for (size_t i = 0; i < other.items().size(); ++i) {
    const bool code = other.items()[i].id == "b.example.com" || other.items()[i].id == "example.tidy";
    CheckVerdict(other, i, code ? "review" : "added", "opened elsewhere: " + other.items()[i].id);
  }
  const BundleWrites writes = other.Choose(All(other), Empty());
  Check(writes.not_written.empty() && writes.folders.size() == 4 && writes.review.size() == 2 && writes.commands && writes.keybindings, "everything is written");
  for (const BundleReview& review : writes.review) {
    if (review.kind != CodeKind::kMod) continue;
    std::vector<BundleFile> mine = here.folders[5].files;
    std::sort(mine.begin(), mine.end(), [](const BundleFile& a, const BundleFile& b) { return a.path < b.path; });
    Check(review.files == mine, "a mod's bytes come out as they went in");
  }

  // A choice.
  MadeBundle some = MakeBundle(here, {{BundleKind::kKey, "Mod+Alt+Shift+9"}, {BundleKind::kCommand, "user.chain"}, {BundleKind::kTheme, "port"}, {BundleKind::kTheme, "gone"}, {BundleKind::kTheme, "sea"}});
  Check(some.ok && some.items == std::vector<BundleName>{{BundleKind::kTheme, "sea"}} && some.left_out.size() == 4, "what needs something else does not leave without it");
  for (const BundleLeftOut& left : some.left_out) CheckHas(left.reason, left.name.id == "gone" ? "not here any more" : "in the file", left.name.id);
  Check(!MakeBundle(here, {}).ok && MakeBundle(here, {}).text.empty() && !MakeBundle(here, {{BundleKind::kCommand, "user.deploy"}}).ok, "nothing gives no file");
}

void Private() {
  const std::string token = "ghp_" + std::string(18, 'a') + std::string(18, '7');
  const auto check = [&](const BundleHere& here, BundleKind kind, const std::string& id, const std::string& reason, const std::string& what) {
    const BundleShareList list = ListShareable(here);
    CheckRow(list, kind, id, reason);
    MadeBundle made = MakeBundle(here, Names(list));
    std::string said = made.text;
    for (const BundleLeftOut& left : made.left_out) said += left.name.id + left.reason;
    for (const BundleShareRow& row : list.rows) {
      said += row.name.id + row.left_out + row.view.name;
      for (const std::string& fact : row.view.facts) said += fact;
      for (const std::string& address : row.view.addresses) said += address;
      for (const BundleShownFile& file : row.view.files) said += file.path + file.text;
      if (row.name.id == id) Check(!row.left_out.empty() && row.view == BundleView(), what + ": it stays, and nothing of it is shown");
    }
    Check(!Has(said, "ghp_") && !Has(said, "aaaaaaaa7777") && !Has(said, "/Users/me"), what + ": it is in no message and no file");
  };
  BundleHere here = Setup();
  here.folders[0].files[0].bytes += "# token\n# " + token + "\n";
  check(here, BundleKind::kTheme, "harbor", "crescent.toml line 4 looks like it holds a GitHub token", "a token in a theme");
  CheckRow(ListShareable(here), BundleKind::kTheme, "port", "is built on the theme harbor");
  here = Setup();
  here.folders[5].files.push_back({"lib/a.js", std::string(3 * 1024 * 1024, 'x') + "\n" + std::string(2000000, ' ') + token + "\n"});
  check(here, BundleKind::kMod, "example.tidy", "lib/a.js line 2 looks like it holds a GitHub token", "a token far into a large file");
  here = Setup();
  here.folders[5].files.push_back({token + ".txt", "x"});
  check(here, BundleKind::kMod, "example.tidy", "the name of one of its files", "a token in a file's name");
  here = Setup();
  here.folders[5].files.push_back({"a.bin", "\xFF\n" + token});
  check(here, BundleKind::kMod, "example.tidy", "a.bin line 2 looks", "a token in a file that is no text");
  here = Setup();
  here.folders[0].files[1].bytes = token;
  CheckRow(ListShareable(here), BundleKind::kTheme, "harbor", "");
  Check(!Has(MakeBundle(here, Names(ListShareable(here))).text, "ghp_"), "what does not leave does not count");

  const auto entry = [&](const std::string& text, const std::string& id, const std::string& reason, const std::string& what) {
    BundleHere one = Empty();
    SetText(&one.commands, Commands({R"({"id":"user.first","title":"F","url":"https://example.com/"})", text}));
    check(one, BundleKind::kCommand, id, reason, what);
  };
  entry("{\"id\":\"user.b\",\n\"title\":\"B\",\n\"url\":\"https://example.com/?q=" + token + "\"}", "user.b", "line 7 looks like it holds a GitHub token", "a token in an address");
  entry("{\"id\":\"user.b\",\"title\":\"B\",\"url\":\"https://example.com/?q=\\u0067hp_" + token.substr(4) + "\"}", "user.b", "line 5 looks like it holds a GitHub token", "a token with an escape");
  entry("{\"id\":\"user.b\",\"title\":\"B\",\"colour\":\"" + token + "\"}", "user.b", "line 5 looks", "a token in a field that the reader would quote");
  entry("{\"id\":\"user." + token + "\",\"title\":\"B\",\"url\":\"https://example.com/\"}", "entry 2", "line 5 looks", "a token in an id");
  entry("{\"id\":\"user.b\",\"title\":\"B\",\"url\":\"https://example.com/?api_key=ab12CD34ef56GH78\"}", "user.b", "looks like it holds", "a key in an address");
  for (const std::string path : {"/Users/me/x", "/users/ME", "%2FUsers", "file:///Users/me/a%20b"}) {
    if (path != "%2FUsers") entry("{\"id\":\"user.b\",\"title\":\"B\",\"url\":\"https://example.com/?f=" + path + "\"}", "user.b", "line 5 holds the path of your home folder", "the home folder as " + path);
  }
  entry("{\"id\":\"user.b\",\"title\":\"B\",\"url\":\"https:\\/\\/example.com\\/?f=\\/Users\\/me\\/x\"}", "user.b", "line 5 holds the path of your home folder", "the home folder with escapes");
  {
    BundleHere one = Empty();
    SetText(&one.commands, Commands({R"({"id":"user.b","title":"B","url":"https://example.com/Users/megan"})"}));
    CheckRow(ListShareable(one), BundleKind::kCommand, "user.b", "");
    one.homes = {"/Users/me", std::string("/Users/megan") + "/"};
    CheckRow(ListShareable(one), BundleKind::kCommand, "user.b", "home folder");
    one.homes = {"", "/"};
    CheckRow(ListShareable(one), BundleKind::kCommand, "user.b", "does not know where the home folder is");
    Check(!MakeBundle(one, {{BundleKind::kCommand, "user.b"}}).ok, "nothing leaves then");
    one.homes = {"/Users/jos\xC3\xA9 b"};
    SetText(&one.commands, Commands({R"({"id":"user.b","title":"B","url":"https://example.com/?f=/Users/jose%cc%81%20B/x"})"}));
    CheckRow(ListShareable(one), BundleKind::kCommand, "user.b", "home folder");
    one.homes = {"C:\\Users\\me"};
    SetText(&one.commands, Commands({R"({"id":"user.b","title":"C:\\users\\me\\x","url":"https://example.com/"})"}));
    CheckRow(ListShareable(one), BundleKind::kCommand, "user.b", "home folder");
  }
  here = Setup();
  here.folders[3].files[2].bytes += "/* /Users/me/Pictures */\n";
  check(here, BundleKind::kBoost, "mail.example.com", "style.css line 2 holds the path of your home folder", "the home folder in a SuperBoost");
  here = Empty();
  SetText(&here.keybindings, "[all]\n\"" + token + "\" = \"tab.new\"\n\"Mod+Alt+Shift+9\" = \"user." + token + "\"\n\"Mod+Alt+Shift+8\" = \"tab.new\"\n");
  check(here, BundleKind::kKey, "line 2", "something private", "a token for a key");
  check(here, BundleKind::kKey, "line 3", "something private", "a token for a command");
  CheckRow(ListShareable(here), BundleKind::kKey, "Mod+Alt+Shift+8", "");
}

void OddSetups() {
  BundleHere here = Empty();
  SetText(&here.commands, "{\n\n]");
  SetText(&here.keybindings, "[all\n");
  Put(&here, BundleKind::kTheme, "Harbor", {{"crescent.toml", kTheme}});
  Put(&here, BundleKind::kTheme, "link", {{"crescent.toml", kTheme}});
  here.folders.back().problem = "is a link";
  Put(&here, BundleKind::kMod, "crescent.tidy", ModFiles("example.tidy"));
  Put(&here, BundleKind::kBoost, "a.example.com", {{"style.css", kCss}, {"readme.md", "x"}});
  BundleShareList list = ListShareable(here);
  CheckRow(list, BundleKind::kCommand, "commands.jsonc", "fix line 3 first");
  CheckRow(list, BundleKind::kKey, "keybindings.toml", "fix line 1 first");
  CheckRow(list, BundleKind::kTheme, "Harbor", "not a name for a theme");
  CheckRow(list, BundleKind::kTheme, "link", "could not be read: is a link");
  CheckRow(list, BundleKind::kMod, "crescent.tidy", "ships with Crescent");
  CheckRow(list, BundleKind::kBoost, "a.example.com", "readme.md");
  Check(!MakeBundle(here, Names(list)).ok, "none of them leaves");
  list = ListShareable(BundleHere());
  Check(list.rows.size() == 2 && !list.rows[0].left_out.empty() && !list.rows[1].left_out.empty(), "nobody looked");
  here = Empty();
  SetText(&here.commands, Commands({R"({"id":"user.a","title":"A","url":"https://example.com/"})", R"({"id":"user.a","title":"B","url":"https://example.com/"})", "null", "7"}));
  list = ListShareable(here);
  Check(list.rows.size() == 4, "a row for every entry");
  for (const BundleShareRow& row : list.rows) Check(!row.left_out.empty(), "none of which can leave: " + row.name.id);
  // A command that stays keeps its key here, also when it runs no program.
  here = Empty();
  SetText(&here.commands, Commands({"{\"id\":\"user.a\",\"title\":\"A\",\"url\":\"https://ex\xD0\xB0mple.com/\"}"}));
  SetText(&here.keybindings, "[all]\n\"Mod+Alt+Shift+9\" = \"user.a\"\n");
  CheckRow(ListShareable(here), BundleKind::kCommand, "user.a", "plain letters");
  CheckRow(ListShareable(here), BundleKind::kKey, "Mod+Alt+Shift+9", "runs user.a, which cannot be shared");
  // A line that something of this system overrides is not what the key does here.
  here = Empty();
  SetText(&here.keybindings, "[all]\n\"Mod+Alt+Shift+9\" = \"tab.new\"\n\"Mod+Alt+Shift+8\" = \"tab.new\"\n[macos]\n\"Mod+Alt+Shift+9\" = \"page.find\"\n");
  CheckRow(ListShareable(here), BundleKind::kKey, "Mod+Alt+Shift+9", "does something else on this computer, by another line");
  CheckRow(ListShareable(here), BundleKind::kKey, "Mod+Alt+Shift+8", "");
  here.saved_keys = {{{"tab.new", std::nullopt}}};
  CheckRow(ListShareable(here), BundleKind::kKey, "Mod+Alt+Shift+8", "does something else on this computer, by another line or a choice in Settings");
  here.saved_keys.reset();
  CheckRow(ListShareable(here), BundleKind::kKey, "Mod+Alt+Shift+8", "it is not known which keys Settings holds");
  // More than a file holds.
  here = Empty();
  std::vector<std::string> many;
  for (size_t i = 0; i < 200; ++i) many.push_back("{\"id\":\"user.n" + std::to_string(i) + "\",\"title\":\"N\",\"url\":\"https://example.com/\"}");
  SetText(&here.commands, Commands(many));
  Put(&here, BundleKind::kTheme, "harbor", {{"crescent.toml", kTheme}});
  MadeBundle made = MakeBundle(here, Names(ListShareable(here)));
  Check(made.ok && made.items.size() == 200 && made.left_out.size() == 1 && Has(made.left_out[0].reason, "one item too many"), "201 things");
  here = Empty();
  for (const std::string id : {"example.a", "example.b"}) {
    std::vector<BundleFile> files = ModFiles(id);
    files.push_back({"large.bin", std::string(7 * 1024 * 1024, '\xFF')});
    Put(&here, BundleKind::kMod, id, std::move(files));
  }
  made = MakeBundle(here, Names(ListShareable(here)));
  Check(made.ok && made.items.size() == 1 && made.left_out.size() == 1 && Has(made.left_out[0].reason, "larger than 16 MB") && made.text.size() <= kMaxBundleBytes, "two large mods");
}

// ---- what would wake up, look different, or be answered twice ----

void Waking() {
  const std::string a = Entry("user.a", kPage), b = Entry("user.b", kPage);
  const auto text = [&](BundleHereText BundleHere::* file, const std::string& lines, const std::string& want, const std::string& what) {
    BundleHere here = Empty();
    SetText(&(here.*file), lines);
    One(a, here, want, what);
    One(b, here, "added", "another id beside " + what);
    // The same with one more command here, so that it is not the empty file that counts.
    SetText(&here.commands, Commands({R"({"id":"user.mine","title":"M","url":"https://example.com/"})"}));
    One(a, here, want, what + ", beside a command");
  };
  const std::string keys = "would wake up something here: keybindings.toml names it already";
  text(&BundleHere::keybindings, "[all]\n\"Mod+Alt+Shift+9\" = \"user.a\"\n", keys, "a key that names it");
  text(&BundleHere::keybindings, "[macos]\n\"Mod+Alt+Shift+9\" = \"user.a\"\n", keys, "a key of this system");
  text(&BundleHere::keybindings, "[all]\n\"Mod+T\" = \"user.a\"\n", keys, "a key that does something else until then");
  text(&BundleHere::keybindings, "[all]\n\"Mod+G A\" = \"user.a\"\n", keys, "a sequence");
  text(&BundleHere::keybindings, "[all]\n\"mouse:4\" = \"user.a\"\n", keys, "a button of the mouse");
  text(&BundleHere::menus, "[menu.work]\ntitle = \"Work\"\n[menu.work.standup]\ntitle = \"S\"\ncommand = \"user.a\"\n", "wake up something here: menus.toml", "a menu entry");
  text(&BundleHere::menus, "[menu.user.a]\naliases = [\"x\"]\n", "wake up something here: menus.toml", "words for it in menus.toml");
  text(&BundleHere::local_menus, "[menu.work]\ntitle = \"Work\"\n[menu.work.standup]\ntitle = \"S\"\ncommand = \"user.a\"\n", "wake up something here: menus.toml", "a menu entry of local/");
  const std::string widget = "[widget.x]\nslot = \"sidebar.top\"\nexec = [\"scripts/x\"]\non_click = \"user.a\"\n";
  text(&BundleHere::layout, widget, "wake up something here: layout.toml", "a click on a widget");
  text(&BundleHere::local_layout, widget, "wake up something here: layout.toml", "a click on a widget of local/");

  // The first is added, and the second is not: each is compared with what the ones before it left.
  BundleHere here = Empty();
  SetText(&here.keybindings, "[all]\n\"Mod+Alt+Shift+9\" = \"user.b\"\n");
  Planned plan = Plan({a, b, Key("Mod+Alt+Shift+9", "user.b"), Key("Mod+Alt+Shift+8", "user.a")}, here, "two commands");
  CheckVerdict(plan, 0, "added", "the first of two");
  CheckVerdict(plan, 1, keys, "the second of two");
  Check(plan.items()[2].verdict == BundleVerdict::kNotAdded, "and the key that is here already does not bring it");
  CheckVerdict(plan, 3, "added", "a key beside them");
  const BundleWrites writes = plan.Choose(All(plan), here);
  Check(writes.commands && !Has(writes.commands->text, "user.b"), "nothing of it is written");

  // A file that says what is named has to be read.
  const std::vector<std::pair<BundleHereText BundleHere::*, std::string>> files = {{&BundleHere::keybindings, "keybindings.toml"}, {&BundleHere::menus, "menus.toml"},
                                                                                {&BundleHere::local_menus, "local/menus.toml"},   {&BundleHere::layout, "layout.toml"},
                                                                                {&BundleHere::local_layout, "local/layout.toml"}};
  for (const auto& [file, name] : files) {
    here = Empty();
    SetText(&(here.*file), "\n[x\n");
    One(a, here, "fix line 2 of " + name + " first", "a mistake in " + name);
    here.*file = BundleHereText();
    One(a, here, name + " was not looked at", "nobody looked at " + name);
    (here.*file).state = BundleHereText::State::kProblem;
    (here.*file).problem = "is a link";
    One(a, here, name + " is a link", name + " is a link");
  }

  // A key takes nothing from another, and says when menus show it from then on.
  plan = Plan({Key("Mod+Alt+Shift+9", "page.find")}, Empty(), "a second key");
  CheckVerdict(plan, 0, "added", "a second key");
  Check(plan.items()[0].view.facts.size() == 2 && Has(plan.items()[0].view.facts[1], "Menus no longer show Mod+F for it") && Has(plan.items()[0].view.facts[1], "Both keys work"), "it says that menus show another key");
  {
    const BundleWrites both = Plan({Key("Mod+Alt+Shift+9", "page.find"), Key("Mod+Alt+Shift+8", "page.find")}, Empty(), "two keys").Choose({1}, Empty());
    const KeybindingsResolved read = ResolveKeybindings(both.keybindings ? both.keybindings->text : std::string(), Os::kMac, {});
    Check(read.Shown("page.find") && read.Shown("page.find")->chord == ParseKeyChord("Mod+Alt+Shift+8", Os::kMac).chord, "and so they do");
  }
  Check(Plan({a, Key("Mod+Alt+Shift+9", "user.a")}, Empty(), "a command's first key").items()[1].view.facts.size() == 1, "and says nothing when they showed none");
}

void ThemesInUse() {
  const std::string harbor = Folder("theme", "harbor", TextFile("crescent.toml", kTheme));
  BundleHere here = Empty();
  here.themes_in_use = {{"prism", "sea"}};
  One(harbor, here, "added", "a theme that nothing asks for");
  for (const std::string name : {"harbor", "Harbor"}) {
    here.themes_in_use = {{"prism", name}};
    One(harbor, here, "is a theme that something here asks for already", "a theme in use as " + name);
  }
  const Planned plan = Plan({harbor, Folder("theme", "port", TextFile("crescent.toml", "name = \"Port\"\nbase = \"harbor\"\n"))}, here, "on a theme in use");
  CheckVerdict(plan, 1, "is built on the theme harbor, which is not added", "a theme built on one in use");
  here.themes_in_use.reset();
  One(harbor, here, "it is not known which themes are in use", "nobody said which themes are in use");
  Put(&here, BundleKind::kTheme, "harbor", {{"crescent.toml", kTheme}});
  One(harbor, here, "here", "one that is here changes nothing");
}

void Aliases() {
  const std::string a = Entry("user.a", R"({"title":"A","url":"https://example.com/{query}","aliases":["ex"]})");
  BundleHere here = Empty();
  here.search_keywords = {{"g"}};
  One(a, here, "added", "a word that nothing has");
  here.search_keywords = {{"g", "EX"}};
  One(a, here, "answers to ex, which is the word of a search engine here", "the word of a search engine");
  here.search_keywords.reset();
  One(a, here, "it is not known which words", "nobody said which words there are");
  One(Entry("user.a", kPage), here, "added", "which does not matter without a word");
  const std::string mine = Commands({R"({"id":"user.mine","title":"M","url":"https://example.com/","aliases":["Ex"]})"});
  for (BundleHereText BundleHere::* const file : {&BundleHere::commands, &BundleHere::local_commands}) {
    here = Empty();
    SetText(&(here.*file), mine);
    One(a, here, "answers to ex, and so does something else here", "the word of a command");
  }
  here = Empty();
  SetText(&here.menus, "[menu.tab.new]\naliases = [\"ex\"]\n");
  One(a, here, "answers to ex, and so does something else here", "a word of menus.toml");
  // A search engine's word may be written in more than one way, so nothing that looks like an address is taken, whatever words there are.
  for (const std::string word : {"example.com", "a/b", "x:", "www.example.com/", "a\xE3\x80\x82" "b", "a\xEF\xBC\x8E" "b", "a\xEF\xBD\xA1" "b", "a\xEF\xBC\x8F" "b", "a\xEF\xBC\x9A" "b"}) {
    const std::string entry = "\"title\":\"A\",\"url\":\"https://example.com/\",\"aliases\":[\"ex\",\"" + word + "\"]}";
    One(Entry("user.a", "{" + entry), Empty(), "a word with a dot, a slash or a colon", "the word " + word);
    here = Empty();
    SetText(&here.commands, Commands({"{\"id\":\"user.a\"," + entry}));
    CheckRow(ListShareable(here), BundleKind::kCommand, "user.a", "a word with a dot, a slash or a colon");
  }
  for (const std::string word : {"sidebar", "Settings", "zap", "guide", "Options"}) {
    One(Entry("user.a", "{\"title\":\"A\",\"url\":\"https://example.com/\",\"aliases\":[\"" + word + "\"]}"), Empty(), word == "Settings" ? "added" : "and so does something else here",
        "a word of one of Crescent's own rows: " + word);
  }
  const Planned plan = Plan({a, Entry("user.b", R"({"title":"B","url":"https://example.com/","aliases":["ex"]})")}, Empty(), "one word twice");
  CheckVerdict(plan, 0, "added", "the first with a word");
  CheckVerdict(plan, 1, "answers to ex, and so does something else here", "the second with it");
}

void OnlyInsertions() {
  BundleHere here = Empty();
  for (const std::string text : {"all = { \"Mod+Alt+Shift+8\" = \"page.find\" } # mine\n", "all = {}\n"}) {
    SetText(&here.keybindings, text);
    const Planned plan = Plan({Key("Mod+Alt+Shift+9", "tab.new")}, here, "an inline table");
    CheckVerdict(plan, 0, "without writing its [all] again", "an inline table: " + text);
    Check(!plan.Choose({0}, here).keybindings, "its text stays");
  }
  SetText(&here.keybindings, "# mine\n[all] # a\n  \"Mod+Alt+Shift+8\"   = \"page.find\"\n\n# later\n[linux]\n");
  const BundleWrites writes = Plan({Key("Mod+Alt+Shift+9", "tab.new")}, here, "a table").Choose({0}, here);
  Check(writes.keybindings.has_value(), "a table takes a line");
  if (writes.keybindings) {
    std::string without = writes.keybindings->text;
    const std::string line = "\"Mod+Alt+Shift+9\" = \"tab.new\"\n";
    const size_t at = without.find(line);
    if (at != std::string::npos) without.erase(at, line.size());
    without.erase(std::remove(without.begin(), without.end(), ' '), without.end());
    std::string was = here.keybindings.text;
    was.erase(std::remove(was.begin(), was.end(), ' '), was.end());
    Equal(without, was, "and everything else stands as it stood");
  }
}

// ---- what a verdict rests on ----

// Writes everything as 8.14 has to, each write only when what it rests on is still so. The names of those that are not written. `failing`: a write that the disk refuses.
std::string NotWritten(const BundleWrites& writes, BundleHere now, const std::set<std::string>& failing = {}) {
  std::string out;
  const auto may = [&](const std::string& name, const std::vector<BundleRestsOn>& rests_on) {
    if (BundleChangedSince(rests_on, now).empty() && !failing.contains(name)) return true;
    out += (out.empty() ? "" : " ") + name;
    return false;
  };
  for (const BundleFolderWrite& folder : writes.folders) {
    const std::string id = folder.folder.substr(folder.folder.find('/') + 1);
    if (!may(id, folder.rests_on)) continue;
    Put(&now, folder.folder.starts_with("themes/") ? BundleKind::kTheme : BundleKind::kBoost, id, folder.files);
    for (const BundleFile& file : folder.files) {
      if (file.path == kThemeFileName && now.themes_in_use) now.themes_in_use->push_back(ReadThemeFile(file.bytes).base);
      if (file.path != kBoostFileName || !now.boost_sites) continue;
      const BoostFile boost = ReadBoostFile(id, file.bytes, Os::kMac, nullptr);
      now.boost_sites->insert(now.boost_sites->end(), boost.sites.begin(), boost.sites.end());
    }
  }
  if (writes.commands && may("commands", writes.commands->rests_on)) SetText(&now.commands, writes.commands->text);
  if (writes.keybindings && may("keys", writes.keybindings->rests_on)) SetText(&now.keybindings, writes.keybindings->text);
  for (const BundleReview& review : writes.review) may(review.id, review.rests_on);
  return out;
}

void RestsOn() {
  const std::vector<std::string> items = {Folder("theme", "port", TextFile("crescent.toml", "name = \"Port\"\nbase = \"harbor\"\n")), Folder("theme", "harbor", TextFile("crescent.toml", kTheme)),
                                          Folder("boost", "a.example.com", TextFile("style.css", kCss)), Folder("boost", "b.example.com", TextFile("script.js", "1")),
                                          Folder("boost", "c.example.com", TextFile("style.css", kCss)), ModItem("example.tidy"), Entry("user.a", kPage), Key("Mod+Alt+Shift+9", "user.a")};
  BundleHere here = Empty();
  SetText(&here.commands, Commands({R"({"id":"user.mine","title":"M","url":"https://example.com/"})"}));
  here.theme_names.names = {"sea", ".DS_Store"};
  const Planned plan = Plan(items, here, "what it rests on");
  const BundleWrites writes = plan.Choose(All(plan), here);
  Check(writes.not_written.empty() && writes.folders.size() == 4 && writes.review.size() == 2 && writes.commands && writes.keybindings, "everything is written");
  Equal(NotWritten(writes, here), "", "each write finds what it was judged on");

  const auto after = [&](const std::string& want, const std::string& what, const auto& change) {
    BundleHere now = here;
    change(&now);
    Equal(NotWritten(writes, now), want, what);
  };
  after("commands keys", "commands.jsonc says something else", [](BundleHere* now) { now->commands.text += "\n"; });
  after("commands keys", "commands.jsonc is gone", [](BundleHere* now) { now->commands = BundleHereText{BundleHereText::State::kAbsent, "", ""}; });
  after("commands keys", "commands.jsonc is a link", [](BundleHere* now) { now->commands.state = BundleHereText::State::kProblem; });
  after("commands keys", "local/commands.jsonc is there", [](BundleHere* now) { SetText(&now->local_commands, "{}"); });
  after("commands keys", "keybindings.toml is there", [](BundleHere* now) { SetText(&now->keybindings, ""); });
  after("commands keys", "menus.toml is there", [](BundleHere* now) { SetText(&now->menus, "[menu.work]\ntitle = \"W\"\n[menu.work.a]\ncommand = \"user.a\"\n"); });
  after("commands keys", "local/menus.toml is there", [](BundleHere* now) { SetText(&now->local_menus, ""); });
  after("commands keys", "layout.toml is there", [](BundleHere* now) { SetText(&now->layout, ""); });
  after("commands keys", "local/layout.toml is there", [](BundleHere* now) { SetText(&now->local_layout, ""); });
  after("commands keys", "nobody looked at menus.toml", [](BundleHere* now) { now->menus = BundleHereText(); });
  after("", "words do not matter to a command without one", [](BundleHere* now) { now->search_keywords.reset(); });
  after("commands keys", "commands are read in another way", [](BundleHere* now) { now->command_context->windows = true; });
  after("commands keys", "a named place leads elsewhere", [](BundleHere* now) { now->command_context->paths.emplace_back("work", "~/w"); });
  after("commands keys", "nobody said how commands are read", [](BundleHere* now) { now->command_context.reset(); });
  after("keys", "Settings holds a choice", [](BundleHere* now) { now->saved_keys->push_back({"page.find", std::nullopt}); });
  after("keys", "nobody looked at what Settings holds", [](BundleHere* now) { now->saved_keys.reset(); });
  after("keys", "another key is in use", [](BundleHere* now) { now->keys_in_use->push_back(*ParseKeyChord("Mod+Alt+Shift+9", Os::kMac).chord); });
  after("keys", "the keys in use are not known any more", [](BundleHere* now) { now->keys_in_use.reset(); });
  after("harbor port", "a Space asks for a theme now", [](BundleHere* now) { now->themes_in_use->push_back("Harbor"); });
  after("port", "a Space asks for the second theme now", [](BundleHere* now) { now->themes_in_use->push_back("port"); });
  after("", "something else is in use now", [](BundleHere* now) {
    now->themes_in_use->push_back("sea");
    now->search_keywords->push_back("x");
    now->keys_in_use->push_back(*ParseKeyChord("Mod+Alt+Shift+1", Os::kMac).chord);
  });
  after("harbor port", "the themes in use are not known any more", [](BundleHere* now) { now->themes_in_use.reset(); });
  after("harbor port", "another theme is there", [](BundleHere* now) { now->theme_names.names.push_back("harbor"); });
  after("harbor port", "the themes could not be listed", [](BundleHere* now) { now->theme_names.whole = false; });
  after("", "a theme that is gone, and a hidden name", [](BundleHere* now) { now->theme_names.names = {".x"}; });
  after("a.example.com c.example.com b.example.com", "another SuperBoost is there", [](BundleHere* now) { now->boost_names.names.push_back("b.example.com"); });
  after("example.tidy", "another mod is there", [](BundleHere* now) { now->mod_names.names.push_back("example.tidy"); });
  Equal(NotWritten(writes, BundleHere()), "harbor port a.example.com c.example.com commands keys b.example.com example.tidy", "a computer that nobody looked at");
  // The disk refuses a write: what needs it is not written either, and the rest is.
  Equal(NotWritten(writes, here, {"harbor"}), "harbor port", "a theme without its base");
  Equal(NotWritten(writes, here, {"commands"}), "commands keys", "a key without its command");
  Equal(NotWritten(writes, here, {"a.example.com"}), "a.example.com", "and nothing else");

  // A command with a word of its own.
  const BundleWrites word = Plan({Entry("user.w", R"({"title":"W","url":"https://example.com/","aliases":["ex"]})")}, here, "a word").Choose({0}, here);
  BundleHere engine = here;
  engine.search_keywords->push_back("x");
  Equal(NotWritten(word, engine), "", "a search engine with another word");
  engine.search_keywords->push_back("EX");
  Equal(NotWritten(word, engine), "commands", "a search engine with the same word");
  engine.search_keywords.reset();
  Equal(NotWritten(word, engine), "commands", "the words are not known any more");

  // A key alone, of one of Crescent's commands: no write of commands stands before it.
  const BundleWrites key = Plan({Key("Mod+Alt+Shift+9", "tab.new")}, here, "a key alone").Choose({0}, here);
  Equal(NotWritten(key, here), "", "a key alone");
  for (BundleHereText BundleHere::* const file : {&BundleHere::commands, &BundleHere::local_commands, &BundleHere::keybindings}) {
    BundleHere now = here;
    SetText(&(now.*file), "\n");
    Equal(NotWritten(key, now), "keys", "a file that a key rests on");
  }
  BundleHere read_otherwise = here;
  read_otherwise.command_context->windows = true;
  Equal(NotWritten(key, read_otherwise), "keys", "commands are read in another way, for a key alone");

  // A base that is here already, and that somebody changed or took away. What is no part of the theme does not count.
  BundleHere with = here;
  Put(&with, BundleKind::kTheme, "harbor", {{"crescent.toml", kTheme}});
  const BundleWrites one = Plan(items, with, "on a base that is here").Choose({0}, with);
  Check(one.folders.size() == 1, "one theme on a base that is here");
  Equal(NotWritten(one, with), "", "the base is as it was");
  with.folders[0].files.push_back({"notes.txt", "mine"});
  Equal(NotWritten(one, with), "", "notes beside the base");
  with.folders[0].files[0].bytes += "# mine\n";
  Equal(NotWritten(one, with), "port", "the base is another one now");
  with.folders[0].files[0].bytes = kTheme;
  with.folders[0].problem = "is a link";
  Equal(NotWritten(one, with), "port", "the base cannot be read any more");
  with.folders.clear();
  Equal(NotWritten(one, with), "port", "the base is gone");

  // The words.
  Check(!BundleChangedSince({}, here).empty(), "a write that rests on nothing is not written");
  BundleHere now = here;
  now.commands.text += " ";
  now.themes_in_use->push_back("harbor");
  if (writes.commands) Equal(BundleChangedSince(writes.commands->rests_on, now), "was not written: commands.jsonc has changed since", "a file");
  Equal(BundleChangedSince(writes.folders.at(0).rests_on, now), "was not written: the themes in use have changed since", "a fact");
}

// What is said beside a SuperBoost of the sites that another one here is for has to be so when it is written: no more of them, and no fewer.
void RestsOnSites() {
  const auto boost = [](const std::string& id, const std::string& sites, const std::string& file) {
    return Folder("boost", id, TextFile("boost.toml", "sites = [" + sites + "]\n") + "," + TextFile(file, file == "script.js" ? "1" : kCss));
  };
  const std::vector<std::string> items = {boost("one.example", "\"mail.example.com\", \"*.free.example.com\"", "style.css"), boost("two.example", "\"a.free.example.com\"", "style.css"),
                                          boost("three.example", "\"free.example.com\", \"mail.example.com\", \"code.example.net\"", "script.js")};
  BundleHere here = Empty();
  here.boost_sites = {{{"mail.example.com", false}, {"never.example", true}}};
  const Planned plan = Plan(items, here, "three SuperBoosts, two of them for one site");
  const BundleWrites writes = plan.Choose(All(plan), here);
  Check(writes.folders.size() == 2 && writes.review.size() == 1, "two to write and one to review");
  Equal(NotWritten(writes, here), "", "as it was, and one of the file does not stop the next");
  const auto with = [&](std::vector<BoostSite> sites) {
    BundleHere now = here;
    now.boost_sites = std::move(sites);
    return NotWritten(writes, now);
  };
  Equal(with({{"mail.example.com", false}, {"elsewhere.example", true}}), "", "a SuperBoost for another site");
  Equal(with({{"example.com", true}}), "one.example", "one for all of these sites: the others are said to be free");
  Equal(with({{"mail.example.com", false}, {"b.free.example.com", false}}), "one.example", "a site of here that it would share by now");
  Equal(with({{"mail.example.com", false}, {"code.example.net", false}}), "three.example", "nor code for such a site");
  Equal(with({}), "one.example three.example", "one that was for the site is not any more");
  BundleHere now = here;
  now.boost_sites.reset();
  Equal(NotWritten(writes, now), "one.example two.example three.example", "nobody can say any more");
  if (!writes.folders.empty()) Equal(BundleChangedSince(writes.folders[0].rests_on, now), "was not written: the sites of the SuperBoosts have changed since", "and the words");
  const BundleWrites plain = Plan({Folder("boost", "new.example", TextFile("style.css", kCss))}, here, "a site of its own").Choose({0}, here);
  Equal(NotWritten(plain, now), "new.example", "nor one that shares nothing");
}

// A pretend computer: files by their paths, and what is in no file. Every look at it starts from nothing, as the browser's does.
struct Disk {
  std::map<std::string, std::string> files;
  std::vector<std::string> themes_of_spaces;

  BundleHere Scan() const {
    BundleHere here = Empty();
    here.themes_in_use = themes_of_spaces;
    here.search_keywords = {{"g"}};
    for (const auto& [name, text] : std::map<std::string, BundleHereText*>{{"commands.jsonc", &here.commands}, {"keybindings.toml", &here.keybindings}, {"menus.toml", &here.menus}, {"layout.toml", &here.layout}}) {
      if (files.contains(name)) SetText(text, files.at(name));
    }
    std::map<std::pair<std::string, std::string>, std::vector<BundleFile>> folders;
    for (const auto& [path, bytes] : files) {
      const size_t kind = path.find('/'), id = kind == std::string::npos ? kind : path.find('/', kind + 1);
      if (id == std::string::npos) continue;
      folders[{path.substr(0, kind), path.substr(kind + 1, id - kind - 1)}].push_back({path.substr(id + 1), bytes});
      if (path.starts_with("themes/") && path.ends_with("/crescent.toml")) here.themes_in_use->push_back(ReadThemeFile(bytes).base);
    }
    for (auto& [name, inside] : folders) {
      Put(&here, name.first == "themes" ? BundleKind::kTheme : name.first == "superboosts" ? BundleKind::kBoost : BundleKind::kMod, name.second, std::move(inside));
    }
    return here;
  }
};

// Every kind of item in one file, written in order with a new look before each write. All of it goes through, and is there afterwards.
void AllOfItIsWritten() {
  Disk disk;
  disk.themes_of_spaces = {"prism", "eclipse"};
  disk.files = {{"commands.jsonc", Commands({R"({"id":"user.mine","title":"M","url":"https://example.com/"})"})},
                {"keybindings.toml", "[all]\n\"Mod+Alt+Shift+1\" = \"user.mine\"\n"},
                {"menus.toml", "[menu.work]\ntitle = \"Work\"\n"},
                {"themes/reef/crescent.toml", "name = \"Reef\"\nbase = \"lumen\"\n"}};
  const auto on = [](const std::string& id, const std::string& base) { return Folder("theme", id, TextFile("crescent.toml", "name = \"" + id + "\"\nbase = \"" + base + "\"\n")); };
  const std::vector<std::string> items = {on("quay", "pier"), on("pier", "harbor"), on("port", "harbor"), on("harbor", "prism"),
                                          Folder("theme", "sea", TextFile("colors.toml", "background = \"#102030\"\nforeground = \"#ffffff\"\n")),
                                          Folder("boost", "a.example.com", TextFile("style.css", kCss)), Folder("boost", "b.example.com", TextFile("script.js", "1")),
                                          Folder("boost", "c.example.com", TextFile("style.css", kCss)), ModItem("example.one"), ModItem("example.two"),
                                          Entry("user.chain", R"({"title":"C","steps":["user.a","user.b"]})"), Entry("user.a", R"({"title":"A","url":"https://example.com/","aliases":["ex"]})"),
                                          Entry("user.b", kPage), Key("Mod+Alt+Shift+9", "user.a"), Key("Mod+Alt+Shift+8", "user.chain"), Key("Mod+Alt+Shift+7", "tab.new")};
  const Planned plan = Plan(items, disk.Scan(), "every kind");
  const BundleWrites writes = plan.Choose(All(plan), disk.Scan());
  for (const BundleNotWritten& one : writes.not_written) Check(false, "every item can be written: " + plan.items()[one.item].id + " " + one.reason);
  size_t done = 0;
  for (const BundleFolderWrite& folder : writes.folders) {
    Equal(BundleChangedSince(folder.rests_on, disk.Scan()), "", folder.folder);
    for (const BundleFile& file : folder.files) disk.files[folder.folder + "/" + file.path] = file.bytes;
    ++done;
  }
  for (const std::optional<BundleTextWrite>& text : {writes.commands, writes.keybindings}) {
    if (!text) continue;
    Equal(BundleChangedSince(text->rests_on, disk.Scan()), "", text->file);
    Check(text->expects == disk.files[text->file], text->file + " is as it was");
    disk.files[text->file] = text->text;
    done += text->items.size();
  }
  for (const BundleReview& review : writes.review) {
    Equal(BundleChangedSince(review.rests_on, disk.Scan()), "", review.id);
    ++done;
  }
  Check(done == items.size(), "nothing is left out");
  const Planned again = Plan(items, disk.Scan(), "every kind, a second time");
  for (size_t i = 0; i < items.size(); ++i) CheckVerdict(again, i, plan.items()[i].verdict == BundleVerdict::kGoesToReview ? "review" : "here", "afterwards, " + again.items()[i].id);
}

// The items stand in the order in which they are written, and what is not written comes last.
bool InOrder(const BundlePlan& plan, const BundleWrites& writes) {
  std::vector<size_t> written;
  for (const BundleFolderWrite& write : writes.folders) written.push_back(write.item);
  for (const std::optional<BundleTextWrite>& write : {writes.commands, writes.keybindings}) {
    if (write) written.insert(written.end(), write->items.begin(), write->items.end());
  }
  for (const BundleReview& review : writes.review) written.push_back(review.item);
  const auto is_good = [](const BundlePlanItem& item) { return item.verdict == BundleVerdict::kWillBeAdded || item.verdict == BundleVerdict::kGoesToReview; };
  return std::is_sorted(written.begin(), written.end()) && std::is_partitioned(plan.items().begin(), plan.items().end(), is_good);
}

void Order() {
  const std::vector<std::string> items = {ModItem("example.tidy"), Key("Mod+Alt+Shift+9", "user.chain"), Entry("user.run", R"({"title":"R","run":["x"]})"), Entry("user.chain", R"({"title":"C","steps":["user.a"]})"),
                                          Folder("boost", "b.example.com", TextFile("script.js", "1")), Folder("boost", "a.example.com", TextFile("style.css", kCss)), Entry("user.a", kPage),
                                          Folder("theme", "port", TextFile("crescent.toml", "name = \"Port\"\nbase = \"harbor\"\n")), Folder("theme", "Bad", TextFile("crescent.toml", kTheme)),
                                          Folder("theme", "harbor", TextFile("crescent.toml", kTheme))};
  const BundleRead read = ReadBundle(File(items));
  Check(read.bundle.has_value(), "a file in no order");
  if (!read.bundle) return;
  const BundlePlan plan = PlanBundle(*read.bundle, Empty());
  std::vector<size_t> places, want = {9, 7, 5, 6, 3, 1, 4, 0, 2, 8};
  for (const BundlePlanItem& item : plan.items()) places.push_back(item.place);
  Check(places == want, "themes with their bases first, SuperBoosts, commands before chains, keys, what is reviewed, and the rest");
  std::set<size_t> all;
  for (size_t i = 0; i < plan.items().size(); ++i) all.insert(i);
  const BundleWrites writes = plan.Choose(all, Empty());
  Check(InOrder(plan, writes) && writes.not_written.size() == 2 && writes.folders.at(0).folder == "themes/harbor", "that is the order of the writes");
  for (const BundleFolderWrite& write : writes.folders) Check(Has(write.folder, plan.items()[write.item].id), "a place means the same item in both");
  for (const BundleReview& review : writes.review) Equal(plan.items()[review.item].id, review.id, "and of what is reviewed");
}

// ---- what a person has to know, and what they chose ----

// Each file that is not shown in full has its name, its size, and a sentence that says so: when it leaves, and when it arrives.
void NotShownInFull() {
  BundleHere here = Empty();
  std::vector<BundleFile> files = ModFiles("example.tidy");
  std::string script;
  while (script.size() < kMaxApprovalFileBytes + 100000) script += "let a = 1;\n";
  files.push_back({"photo.png", std::string(2000, '\xFF')});
  files.push_back({"dot.png", "\xFF"});
  files.push_back({"long.js", script});
  for (size_t i = 0; i < 10; ++i) files.push_back({"z" + std::to_string(i) + ".js", script});
  Put(&here, BundleKind::kMod, "example.tidy", files);
  const BundleShareList list = ListShareable(here);
  CheckRow(list, BundleKind::kMod, "example.tidy", "");
  const MadeBundle made = MakeBundle(here, Names(list));
  const BundleRead read = ReadBundle(made.text);
  Check(made.ok && read.bundle, "it leaves");
  if (!read.bundle || list.rows.empty()) return;
  for (const BundleView& view : {list.rows[0].view, Planned(*read.bundle, Empty()).items().at(0).view}) {
    std::map<std::string, BundleShownFile> shown;
    size_t part = 0;
    for (const BundleShownFile& file : view.files) {
      shown[file.path] = file;
      part += file.cut ? 1 : 0;
    }
    Check(shown.size() == files.size() && view.files.size() == files.size(), "every file has its row");
    Equal(shown["photo.png"].note, "not text, 2 KB. Its contents are not shown", "an image");
    Equal(shown["dot.png"].note, "not text, 1 byte. Its contents are not shown", "a file of one byte");
    Check(shown["photo.png"].cut && shown["photo.png"].text.empty(), "nothing of an image is shown as text");
    Check(shown["long.js"].cut && Has(shown["long.js"].note, " lines, " + FileSizeText(script.size()) + ". Only the first ") && shown["long.js"].note.ends_with(" lines are shown"), "a long script: " + shown["long.js"].note);
    Check(Has(shown["z9.js"].note, " lines, " + FileSizeText(script.size()) + ". Its contents are not shown"), "a script behind too many others: " + shown["z9.js"].note);
    for (const BundleFile& file : files) {
      const BundleShownFile& one = shown[file.path];
      Check(one.cut ? Has(one.note, FileSizeText(file.bytes.size())) && Has(one.note, "shown") : !Has(one.note, "shown") && one.text.size() >= file.bytes.size(), "in full, or it says that it is not: " + file.path);
    }
    Check(part >= 4 && std::count(view.facts.begin(), view.facts.end(), std::to_string(part) + " of its " + std::to_string(files.size()) + " files are not shown in full") == 1, "and the item says how many");
  }
}

void SameSite() {
  const auto boost = [](const std::string& sites) { return Folder("boost", "new.example.com", TextFile("boost.toml", "sites = [" + sites + "]\n") + "," + TextFile("style.css", kCss)); };
  const auto says = [&](const std::string& sites, const BundleHere& here) {
    std::string out;
    const Planned plan = Plan({boost(sites)}, here, sites);
    for (const std::string& fact : plan.items()[0].view.facts) {
      if (!Has(fact, "A SuperBoost here is for")) continue;
      out += fact.substr(25, fact.find(" already") - 25) + ";";
      // Two of them can be for different pages of the site, and then nothing asks.
      Check(fact.ends_with("already. The command \"SuperBoost on This Site\" can ask which one you mean from then on"), "no question is promised: " + fact);
    }
    return out;
  };
  BundleHere here = Empty();
  Equal(says("\"mail.example.com\"", here), "", "nothing else is here");
  here.boost_sites = {{{"mail.example.com", false}, {"example.org", true}}};
  Equal(says("\"mail.example.com\"", here), "mail.example.com;", "the same site");
  Equal(says("\"*.example.com\"", here), "*.example.com;", "a site that holds one of here");
  Equal(says("\"a.example.org\", \"example.org\", \"*.b.example.org\"", here), "a.example.org;example.org;*.b.example.org;", "sites below one of here");
  Equal(says("\"example.com\", \"other.example.com\", \"notexample.org\", \"a.mail.example.com\"", here), "", "sites beside them");
  const Planned plan = Plan({boost("\"mail.example.com\"")}, here, "the same site");
  CheckVerdict(plan, 0, "added", "it is added");
  Check(plan.Choose({0}, here).folders.size() == 1, "and written");
  const BundleWrites writes = plan.Choose({0}, Empty());
  Check(writes.folders.empty() && writes.not_written.size() == 1 && writes.not_written[0].reason == "is not as it was shown", "but not when that is no longer so");
  CheckVerdict(Plan({Folder("boost", "new.example.com", TextFile("boost.toml", "sites = [\"mail.example.com\"]\n") + "," + TextFile("script.js", "1"))}, here, "code for the same site"), 0, "review", "code goes to review");
  here.boost_sites.reset();
  One(boost("\"mail.example.com\""), here, "it is not known which sites", "nobody said which sites there are");
}

// A key for a command whose keys the person chose is not added, whatever they chose.
void KeysOfOnesOwn() {
  const std::string item = Key("Mod+Alt+Shift+9", "page.find"), other = Key("Mod+Alt+Shift+8", "page.reload");
  const std::string of_it = "keybindings.toml says something about page.find", of_a_key = "keybindings.toml says something about a key of page.find";
  const auto text = [&](const std::string& lines, const std::string& want, const std::string& what) {
    BundleHere here = Empty();
    SetText(&here.keybindings, lines);
    One(item, here, want, what);
    One(other, here, "added", "a command that nothing is said about, with " + what);
  };
  text("[all]\n\"Mod+Alt+Shift+1\" = \"page.find\"\n", of_it, "a key of their own");
  text("[macos]\n\"Mod+Alt+Shift+1\" = { command = \"page.find\", priority = \"website\" }\n", of_it, "a key with a priority");
  text("[linux]\n\"Mod+Alt+Shift+1\" = \"page.find\"\n", of_it, "a key on another system");
  text("[macos]\n\"mouse:4\" = \"page.find\"\n", of_it, "a button of the mouse");
  text("[all]\n\"no such key\" = \"page.find\"\n", of_it, "a line that is passed over");
  text("[all]\n\"Mod+F\" = \"\"\n", of_a_key, "its key cleared");
  text("[macos]\n\"cmd+f\" = \"\"\n", of_a_key, "its key cleared, in another spelling");
  text("[windows]\n\"Mod+F\" = \"\"\n", of_a_key, "its key cleared on another system");
  text("[all]\n\"Mod+F\" = \"tab.new\"\n", of_a_key, "its key given away");
  text("[macos]\n\"Mod+F A\" = \"tab.new\"\n", of_a_key, "its key taken by a sequence");
  text("[all]\n\"Mod+Alt+Shift+1\" = \"tab.new\"\n", "added", "a key of another command");
  const CommandInfo* find = FindCommand("page.find");
  text("omit_defaults = [\"" + std::string(find ? find->group : "") + "\"]\n", find && FindCommand("page.reload")->group == find->group ? "" : of_a_key, "its group left out");
  // The preset took Crescent's key from the command bar.
  BundleHere here = Empty();
  SetText(&here.keybindings, "preset = \"chrome\"\n");
  One(Key("Mod+Alt+Shift+9", "command_bar.open"), here, "says something about a key of command_bar.open", "a key that the preset gave away");
  One(Key("Mod+Alt+Shift+9", "tab.new"), here, "added", "a command that the preset gave one");
  SetText(&here.keybindings, "preset = \"chrome\"\n[all]\n\"Mod+T\" = \"\"\n");
  One(Key("Mod+Alt+Shift+9", "tab.new"), here, "says something about a key of tab.new", "a key of the preset, cleared");
  here = Empty();
  here.saved_keys = {{{"tab.new", ParseKeyChord("Mod+F", Os::kMac).chord}}};
  One(item, here, "Settings holds a choice for a key of page.find", "its key given away in Settings");
  One(other, here, "added", "which says nothing of another command");
  // Two keys of one command in one file are one choice.
  const Planned plan = Plan({item, Key("Mod+Alt+Shift+7", "page.find"), Key("Mod+Alt+Shift+6", "page.find")}, Empty(), "three keys");
  for (const std::set<size_t>& ticked : std::vector<std::set<size_t>>{{0, 1, 2}, {1, 2}, {0, 2}, {0, 1}, {0}, {1}, {2}}) {
    const BundleWrites writes = plan.Choose(ticked, Empty());
    Check(writes.not_written.empty() && writes.keybindings && writes.keybindings->items == std::vector<size_t>(ticked.begin(), ticked.end()), "a box that is not ticked takes no other key away");
  }
}

// ---- how much is read ----

struct Work {
  size_t texts = 0, bytes = 0;
};
template <typename Do>
Work WorkOf(const Do& what) {
  const internal::ParseWork before = internal::ParseWorkSoFar();
  what();
  const internal::ParseWork after = internal::ParseWorkSoFar();
  return {after.texts - before.texts, after.bytes - before.bytes};
}

// The largest file there can be, on a computer with long files: they are read a fixed number of times, and not once for each item.
void WorkIsBounded() {
  std::vector<std::string> chords;
  for (const std::string modifiers : {"Mod+Alt+Shift+", "Mod+Alt+", "Alt+Shift+"}) {
    for (const std::string& key : KeyNames()) {
      const std::string text = modifiers + key;
      if (std::any_of(std::begin(kEverySystem), std::end(kEverySystem), [&](Os os) { return !ParseKeyTrigger(text, os).trigger; })) continue;
      const KeyChord chord = *ParseKeyChord(text, Os::kMac).chord;
      if (DefaultKeyIsFree(chord, "", nullptr, Os::kMac)) chords.push_back(text);
    }
  }
  Check(chords.size() >= 100, "enough keys: " + std::to_string(chords.size()));
  chords.resize(100);
  BundleHere here = Empty();
  std::vector<std::string> mine;
  for (size_t i = 0; i < 100; ++i) mine.push_back("{\"id\":\"user.mine" + std::to_string(i) + "\",\"title\":\"M\",\"url\":\"https://example.com/" + std::string(1900, 'm') + "\"}");
  SetText(&here.commands, Commands(mine));
  std::string keys = "[all]\n";
  for (size_t i = 0; i < 2000; ++i) keys += "# a line that says nothing, and has to be read all the same " + std::to_string(i) + "\n";
  SetText(&here.keybindings, keys);
  const auto file = [&](size_t half) {
    std::vector<std::string> items;
    for (size_t i = 0; i < half; ++i) {
      const std::string n = std::to_string(i);
      items.push_back(Entry("user.n" + n, i % 5 == 4 ? "{\"title\":\"C\",\"steps\":[\"user.n" + std::to_string(i - 1) + "\"]}"
                                                     : "{\"title\":\"N\",\"aliases\":[\"a" + n + "\"],\"url\":\"https://example.com/" + std::string(1900, 'x') + "\"}"));
      items.push_back(Key(chords[i], i % 2 ? "page.find" : "user.n" + n));
    }
    return items;
  };
  const auto text_bytes = [&](size_t half) { return File(file(half)).size() + here.commands.text.size() + here.keybindings.text.size(); };
  for (const size_t half : {size_t{50}, size_t{100}}) {
    const std::string size = std::to_string(2 * half) + " items";
    Planned plan;
    const Work planned = WorkOf([&] { plan = Plan(file(half), here, size); });
    size_t good = 0;
    for (const BundlePlanItem& item : plan.items()) good += item.verdict == BundleVerdict::kWillBeAdded ? 1 : 0;
    Check(good == 2 * half, size + ": all of them can be added");
    Check(planned.bytes <= 12 * text_bytes(half) && planned.texts <= 12 * half + 40, size + " are planned: " + std::to_string(planned.texts) + " texts, " + std::to_string(planned.bytes / text_bytes(half)) + " times the bytes");
    // Every other key left out. Before, each of them took the rest of its command's keys along one by one, with a judgement of the whole file for each.
    std::set<size_t> ticked = All(plan);
    for (size_t i = 3; i < 2 * half; i += 4) ticked.erase(i);
    BundleWrites writes;
    const Work chosen = WorkOf([&] { writes = plan.Choose(ticked, here); });
    Check(writes.not_written.empty() && writes.commands && writes.keybindings && writes.commands->items.size() + writes.keybindings->items.size() == ticked.size(), size + ": what is ticked is written");
    Check(chosen.bytes <= 24 * text_bytes(half) && chosen.texts <= 24 * half + 80, size + " are chosen: " + std::to_string(chosen.texts) + " texts, " + std::to_string(chosen.bytes / text_bytes(half)) + " times the bytes");
  }
  // One of a hundred that cannot be added is found by halves, and the others are added.
  SetText(&here.keybindings, keys + "\"" + chords[0] + "\" = \"user.n98\"\n");
  {
    std::vector<std::string> commands;
    for (size_t i = 0; i < 100; ++i) commands.push_back(Entry("user.n" + std::to_string(i), kPage));
    Planned plan;
    const Work work = WorkOf([&] { plan = Plan(commands, here, "one of them named here"); });
    for (size_t i = 0; i < 100; ++i) CheckVerdict(plan, i, i == 98 ? "would wake up" : "added", "one of a hundred is named here, " + std::to_string(i));
    Check(work.texts <= 700, "with few tries: " + std::to_string(work.texts) + " texts");
  }
  // The worst there is: a line here names every command, so none of them can be added. After a number of tries the rest is refused.
  std::string named = keys;
  for (size_t i = 0; i < 100; ++i) named += "\"" + chords[i] + "\" = \"user.n" + std::to_string(i) + "\"\n";
  SetText(&here.keybindings, named);
  std::vector<std::string> commands;
  for (size_t i = 0; i < 100; ++i) commands.push_back(Entry("user.n" + std::to_string(i), kPage));
  Planned plan;
  const Work worst = WorkOf([&] { plan = Plan(commands, here, "all of them named here"); });
  size_t tried = 0;
  for (const BundlePlanItem& item : plan.items()) {
    Check(item.verdict == BundleVerdict::kNotAdded && (Has(item.reason, "would wake up") || Has(item.reason, "was not tried")), "none is added: " + item.reason);
    tried += Has(item.reason, "would wake up") ? 1 : 0;
  }
  Check(tried > 0 && tried < 100 && worst.texts <= 1400, "the tries end: " + std::to_string(tried) + " tried, " + std::to_string(worst.texts) + " texts");
}

// ---- texts ----

void WhatIsShown() {
  // Typed, and real.
  const Planned plan = Plan({Folder("theme", "harbor", TextFile("crescent.toml", std::string(kTheme) + "# \\u{202E} \xE2\x80\xAE \\\xE2\x80\xAE \\d\n")),
                                Entry("user.a", R"({"title":"A \\u{202E}","url":"https://example.com/"})")},
                               Empty(), "marks");
  CheckVerdict(plan, 0, "added", "a theme with marks");
  CheckHas(plan.items()[0].view.files.at(0).text, "# \\\\u{202E} \\u{202E} \\\\\\u{202E} \\d\n", "a mark that was typed does not look like a real one");
  CheckVerdict(plan, 1, "added", "a command with a mark");
  Equal(plan.items()[1].view.name, "A \\\\u{202E}", "nor in a title");
  // A file of code that is shown in part says so, above its text and in the summary.
  std::string script;
  while (script.size() <= kMaxApprovalFileBytes / 2) script += "// \xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\n";  // more than the limit once each is written out
  const auto boost = [](const std::string& text) { return Folder("boost", "a.example.com", TextFile("script.js", text) + "," + TextFile("style.css", kCss)); };
  const auto cut = [](const BundlePlanItem& item) {
    return std::any_of(item.view.facts.begin(), item.view.facts.end(), [](const std::string& fact) { return Has(fact, "not shown in full"); });
  };
  const Planned large = Plan({boost(script)}, Empty(), "a long script");
  CheckVerdict(large, 0, "review", "a long script");
  const BundleShownFile& file = large.items()[0].view.files.at(1);
  Check(file.cut && !file.text.empty() && file.text.size() <= kMaxApprovalFileBytes, "is shown in part");
  const std::string lines = std::to_string(std::count(script.begin(), script.end(), '\n')), shown = std::to_string(std::count(file.text.begin(), file.text.end(), '\n'));
  Equal(file.note, lines + " lines, " + FileSizeText(script.size()) + ". Only the first " + shown + " lines are shown", "with its size and how much of it is there");
  Check(std::count(large.items()[0].view.facts.begin(), large.items()[0].view.facts.end(), "1 of its 3 files is not shown in full") == 1, "and the item says so too");
  Check(!cut(Plan({boost("1;\n")}, Empty(), "a short script").items()[0]), "which a short one does not");
  std::string files;
  for (const BundleFile& one : ModFiles("example.tidy")) files += TextFile(one.path, one.bytes) + ",";
  for (size_t i = 0; i < 12; ++i) files += TextFile("z" + std::to_string(i) + ".js", script) + (i == 11 ? "" : ",");
  const Planned mod = Plan({Folder("mod", "example.tidy", files)}, Empty(), "a mod with long files");
  CheckVerdict(mod, 0, "review", "a mod with long files");
  Check(cut(mod.items()[0]) && mod.items()[0].view.files.back().cut && mod.items()[0].view.files.back().text.empty() && Has(mod.items()[0].view.files.back().note, ". Its contents are not shown"),
        "a file that is not shown at all says so");
  // The lines are the ones of the preview: each kind of line end is one.
  std::string ends;
  size_t count = 0;
  for (; ends.size() <= kMaxApprovalFileBytes / 2; count += 4) ends += "// \xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\r// \xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\xA8// \xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\xA9// \xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\r\n";
  const Planned odd = Plan({boost(ends)}, Empty(), "other line ends");
  const BundleShownFile& part = odd.items()[0].view.files.at(1);
  Check(part.cut && part.note.starts_with(std::to_string(count) + " lines, ") && Has(part.note, "Only the first " + std::to_string(std::count(part.text.begin(), part.text.end(), '\n')) + " lines"),
        "other line ends are counted as they are shown: " + part.note);
  // What is added is never cut.
  std::string comment = kTheme;
  while (comment.size() < kMaxThemeFileBytes - 40) comment += "# \xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\n";
  const Planned theme = Plan({Folder("theme", "harbor", TextFile("crescent.toml", comment + "# the end\n"))}, Empty(), "a large theme");
  CheckVerdict(theme, 0, "added", "a large theme");
  Check(!theme.items()[0].view.files.at(0).cut && theme.items()[0].view.files[0].text.ends_with("# the end\n"), "is shown to its end");
}

void Marks() {
  const std::string files = TextFile("colors.toml", "background = \"#102030\"\nforeground = \"#ffffff\"\n") + ",";
  const std::string plain = Folder("theme", "sea", files + TextFile("light.mode", "")), written = Folder("theme", "sea", files + TextFile("light.mode", "hello from me"));
  const auto says = [](const BundleView& view) { return std::any_of(view.facts.begin(), view.facts.end(), [](const std::string& fact) { return Has(fact, "light.mode is left out"); }); };
  const Planned plan = Plan({written}, Empty(), "words in light.mode");
  CheckVerdict(plan, 0, "added", "words in light.mode");
  Check(says(plan.items()[0].view) && plan.items()[0].view.files.at(1).text.empty(), "it says that they are left out");
  const BundleWrites writes = plan.Choose({0}, Empty());
  Check(writes.folders.size() == 1 && writes.folders[0].files.size() == 2 && writes.folders[0].files[1] == BundleFile{"light.mode", ""}, "and the mark is written empty");
  Check(!says(Plan({plain}, Empty(), "a mark").items()[0].view), "an empty one says nothing");
  BundleHere here = Empty();
  Put(&here, BundleKind::kTheme, "sea", {{"colors.toml", "background = \"#102030\"\nforeground = \"#ffffff\"\n"}, {"light.mode", "ghp_" + std::string(18, 'a') + std::string(18, '7') + " /Users/me"}});
  One(plain, here, "here", "words in the mark that is here");
  One(written, here, "here", "words in both");
  const BundleShareList list = ListShareable(here);
  Check(list.rows.size() == 1 && list.rows[0].left_out.empty() && list.rows[0].warnings.empty() && says(list.rows[0].view), "it can leave, without them");
  const MadeBundle made = MakeBundle(here, {{BundleKind::kTheme, "sea"}});
  Check(made.ok && !Has(made.text, "ghp_") && !Has(made.text, "/Users") && Has(made.text, "\"light.mode\":{\"text\":\"\"}"), "and leaves empty");
  here.folders[0].files[1].bytes = "\xFF";
  Check(MakeBundle(here, {{BundleKind::kTheme, "sea"}}).ok, "whatever is in it");
}

void Depth() {
  const auto path = [](size_t folders) {
    std::string out;
    for (size_t i = 0; i < folders; ++i) out += "d/";
    return out + "f.txt";
  };
  Check(ReadBundle(File({Folder("mod", "a.b", TextFile(path(16), "x"))})).bundle.has_value(), "a file 16 folders deep");
  CheckHas(ReadBundle(File({Folder("mod", "a.b", TextFile(path(17), "x"))})).problem, "has more than 16 folders", "a file 17 folders deep");
  for (const size_t folders : {size_t{16}, size_t{17}}) {
    BundleHere here = Empty();
    std::vector<BundleFile> files = ModFiles("example.tidy");
    files.push_back({path(folders), "x"});
    Put(&here, BundleKind::kMod, "example.tidy", std::move(files));
    const std::string left_out = ListShareable(here).rows.at(0).left_out;
    Check(folders == 16 ? left_out.empty() : Has(left_out, "more than 16 folders"), "what leaves can be read again: " + left_out);
    Check(MakeBundle(here, {{BundleKind::kMod, "example.tidy"}}).ok == (folders == 16), "and the file is made of it");
  }
}

// The home folder in every form an address can have it, and the login name.
void Encoded() {
  const auto row = [](const std::string& home, const std::string& address) {
    BundleHere here = Empty();
    here.homes = {home};
    SetText(&here.commands, Commands({"{\"id\":\"user.b\",\"title\":\"B\",\n\"url\":\"" + address + "\"}"}));
    const BundleShareList list = ListShareable(here);
    return list.rows.empty() ? BundleShareRow() : list.rows[0];
  };
  for (const std::string path : {"%2FUsers%2Fme%2Fx", "%2fusers%2fME", "/Users/m%65/x", "%252FUsers%252Fme%252Fx", "%25252FUsers%25252Fme", "%2FUsers/%256de", "%zz/Users%2Fme", "%/Users%2Fme", "a%2/Users%2Fme%2"}) {
    for (const std::string& address : {"https://example.com/?f=" + path, "https://example.com/" + path, "https://example.com/#" + path}) {
      const BundleShareRow one = row("/Users/me", address);
      Equal(one.left_out, "line 5 holds the path of your home folder", "the home folder in " + address);
    }
  }
  CheckHas(row("/Users/jo b", "https://example.com/?f=/Users/jo+b/x").left_out, "home folder", "a + for a space");
  CheckHas(row("/Users/jo b", "https://example.com/?f=%2FUsers%2Fjo%20b%2Fx").left_out, "home folder", "%20 for a space");
  for (const std::string path : {"/Users/jo+b%20c/x", "%2FUsers%2Fjo%20b+c", "%252FUsers%252Fjo%2520b+c", "%252FUsers%252Fjo%252Bb%2520c", "/Users/jo+b c"}) {
    Equal(row("/Users/jo b c", "https://example.com/?f=" + path).left_out, "line 5 holds the path of your home folder", "both for a space: " + path);
  }
  Equal(row("/Users/jo+b c", "https://example.com/?f=%2FUsers%2Fjo%2Bb+c").left_out, "line 5 holds the path of your home folder", "a + in the name itself");
  Equal(row("/Users/me", "https://example.com/?f=%2FUsers%2Fmegan").left_out, "", "another folder that starts the same");
  // In a file of a mod, written with the escapes of JSON: as a character, as its two parts, and as one that needs a pair.
  const auto script = [](const std::string& home, const std::string& text) {
    BundleHere here = Empty();
    here.homes = {home};
    std::vector<BundleFile> files = ModFiles("example.tidy");
    files.push_back({"a.json", "{\n\"\\u00e7\\u00e7%41\": 1,\n\"x\": \"" + text + "\"\n}\n"});
    Put(&here, BundleKind::kMod, "example.tidy", std::move(files));
    return ListShareable(here).rows.at(0).left_out;
  };
  const std::string francois = "/Users/Fran\xC3\xA7ois";
  for (const std::string path : {"/Users/Fran\\u00e7ois/x", "/Users/Fran\\u00E7ois", "/Users/Franc\\u0327ois/x", "\\/Users\\/Fran\\u00e7ois\\/x", "\\u002fUsers\\u002fFran\\u00e7ois", "file:///Users/Fran\\u0025C3%A7ois", "%2FUsers%2FFran%5Cu00e7ois",
                                 "/Users/Fran\xC3\xA7ois/\\u00e7"}) {
    Equal(script(francois, path), "a.json line 3 holds the path of your home folder", "the home folder as " + path);
  }
  Equal(script("/Users/\xF0\x9F\x8C\x99moon", "/Users/\\ud83c\\udf19moon"), "a.json line 3 holds the path of your home folder", "a character that is written as a pair");
  for (const std::string path : {"/Users/Fran\\u00e8ois", "/Users/Fran\\u00eois", "/Users/Fran\\u00e7oise", "/Users/Fran\\ud83cois", "/Users/Fran\\u", "\\u"}) Equal(script(francois, path), "", "another folder: " + path);
  // In a file, with the line it stands on in the text as it is written.
  BundleHere here = Empty();
  Put(&here, BundleKind::kTheme, "harbor", {{"crescent.toml", std::string(kTheme) + "# %0A%0A%0A\n# %252FUsers%252Fme\n"}});
  Equal(ListShareable(here).rows.at(0).left_out, "crescent.toml line 4 holds the path of your home folder", "the line of an encoded path");
  here.homes = {"/Users/jo b c"};
  here.folders[0].files[0].bytes = std::string(kTheme) + "# a+b %0A+%0A\n#\n# +%2FUsers%2Fjo+b%20c\n";
  Equal(ListShareable(here).rows.at(0).left_out, "crescent.toml line 5 holds the path of your home folder", "the line of one with both");

  // The login name by itself: the item can leave, and it is said.
  const std::string home = std::string("/Users/") + "megan";
  const auto warned = [&](const std::string& title, const std::string& address) {
    BundleHere now = Empty();
    now.homes = {home};
    SetText(&now.commands, Commands({"{\"id\":\"user.b\",\"title\":\"" + title + "\",\n\"url\":\"" + address + "\"}"}));
    const BundleShareRow one = ListShareable(now).rows.at(0);
    Equal(one.left_out, "", "it can leave: " + title + " " + address);
    std::string all;
    for (const std::string& warning : one.warnings) all += warning;
    return all;
  };
  Equal(warned("Megan's page", "https://example.com/"), "line 4 has your login name in it", "in a title");
  for (const std::string address : {"https://example.com/~megan", "https://megan.example.com/", "https://example.com/?u=MEGAN&x=1", "https://example.com/m%65gan", "https://example.com/m%2565gan", "https://example.com/%22megan%22",
                                    "https://example.com/megan-laptop", "https://example.com/the_megan"}) {
    Equal(warned("B", address), "line 5 has your login name in it", "in " + address);
  }
  for (const std::string address : {"https://example.com/omegan", "https://example.com/megans", "https://example.com/megan2", "https://example.com/meg"}) Equal(warned("B", address), "", "not in " + address);

  here = Empty();
  here.homes = {home};
  Put(&here, BundleKind::kTheme, "megan", {{"crescent.toml", kTheme}});
  Put(&here, BundleKind::kTheme, "harbor", {{"crescent.toml", std::string(kTheme) + "# by Megan\n"}});
  std::vector<BundleFile> mod = ModFiles("example.tidy");
  mod.push_back({"megan.txt", "x"});
  Put(&here, BundleKind::kMod, "example.tidy", mod);
  SetText(&here.commands, Commands({R"({"id":"user.megan","title":"M","url":"https://example.com/"})", R"({"id":"user.x","title":"Megan","run":["scripts/x"]})"}));
  SetText(&here.keybindings, "[all]\n\"Mod+Alt+Shift+9\" = \"user.megan\"\n\"Mod+Alt+Shift+8\" = \"tab.new\"\n");
  const BundleShareList list = ListShareable(here);
  const auto check = [&](BundleKind kind, const std::string& id, const std::vector<std::string>& want) {
    const BundleShareRow* one = Row(list, kind, id);
    Check(one && one->warnings == want, "the warnings of " + id + (one && !one->warnings.empty() ? ": " + one->warnings[0] : ""));
  };
  check(BundleKind::kTheme, "megan", {"its name has your login name in it"});
  check(BundleKind::kTheme, "harbor", {"crescent.toml line 3 has your login name in it"});
  check(BundleKind::kMod, "example.tidy", {"the name of one of its files has your login name in it"});
  check(BundleKind::kCommand, "user.megan", {"line 4 has your login name in it"});
  check(BundleKind::kKey, "Mod+Alt+Shift+9", {"line 2 has your login name in it"});
  check(BundleKind::kKey, "Mod+Alt+Shift+8", {});
  check(BundleKind::kCommand, "user.x", {});
  MadeBundle made = MakeBundle(here, Names(list));
  Check(made.ok && made.items.size() == 6 && made.warnings.size() == 5, "they leave, each with its warning");
  for (const BundleLeftOut& warning : made.warnings) Check(!Has(warning.reason, "egan"), "the warning does not say the name");
  made = MakeBundle(here, {{BundleKind::kTheme, "harbor"}, {BundleKind::kCommand, "user.x"}});
  Check(made.warnings.size() == 1 && made.warnings[0].name.id == "harbor", "only of what is in the file");
  here.homes = {"/Users/m"};
  SetText(&here.commands, Commands({R"({"id":"user.b","title":"m","url":"https://example.com/"})"}));
  Check(Row(ListShareable(here), BundleKind::kCommand, "user.b")->warnings.empty(), "a login name of one letter is in every text");
}

// ---- random files ----

std::vector<CommandEntry> EntriesOf(const std::string& commands) {
  const CommandsOverlay overlay = OverlayCommandsChecked(Value(), ParseJsonc(commands).value);
  return ResolveCommands(overlay.merged, SiteNormalizer(), &overlay.origins).entries;
}
bool OnlyAdds(std::string_view before, std::string_view after) {
  size_t at = 0;
  for (const char c : after) at += at < before.size() && before[at] == c ? 1 : 0;
  return at == before.size();
}

// What may never happen, whatever a file says. `here` has a command that runs a program and lines that name commands it does not have, `ticked` is what a person chose, and
// `writes` is everything they were given for it.
void CheckWrites(const Planned& plan, const std::set<size_t>& ticked, const BundleWrites& writes, const BundleHere& here, const std::string& what) {
  bool ok = NotWritten(writes, here).empty();
  std::set<size_t> written;
  std::set<std::string> ids, chords;  // of the commands and the keys that were ticked
  for (const size_t i : ticked) {
    if (plan.items()[i].kind == "command") ids.insert(plan.items()[i].id);
    if (plan.items()[i].kind == "key") chords.insert(plan.items()[i].view.name);
  }
  for (const BundleFolderWrite& folder : writes.folders) {
    ok = ok && written.insert(folder.item).second && plan.items()[folder.item].verdict == BundleVerdict::kWillBeAdded;
    const size_t slash = folder.folder.find('/');
    const std::string place = folder.folder.substr(0, slash), id = folder.folder.substr(slash + 1);
    ok = ok && !id.empty() && CheckCodePath(id).empty() && id.find('/') == std::string::npos;
    for (const BundleFile& file : folder.files) ok = ok && CheckCodePath(file.path).empty() && file.path.find('/') == std::string::npos && file.path != kBoostScriptFileName;
    if (place == "themes") {
      ok = ok && IsThemeId(id) && !IsReservedThemeId(id);
    } else {
      ok = ok && place == "superboosts" && IsBoostId(id);
      std::vector<CodeFileInput> inputs;
      std::optional<std::string_view> toml;
      for (const BundleFile& file : folder.files) {
        CodeFileInput input;
        input.path = file.path;
        input.bytes = file.bytes;
        inputs.push_back(input);
        if (file.path == kBoostFileName) toml = file.bytes;
        else ok = ok && !CheckBoostCss(file.bytes).loads_from_network();
      }
      ok = ok && !BuildTrustItem(CodeKind::kBoost, id, inputs).Ok() && toml && !ReadBoostFile(id, toml, here.os, nullptr).enabled;
    }
  }
  for (const BundleReview& review : writes.review) ok = ok && written.insert(review.item).second && plan.items()[review.item].verdict == BundleVerdict::kGoesToReview && review.hash.size() == 64;
  std::vector<CommandEntry> entries;
  if (writes.commands || here.commands.state == BundleHereText::State::kRead) {
    const std::string& text = writes.commands ? writes.commands->text : here.commands.text;
    entries = EntriesOf(text);
    ok = ok && ParseJsonc(text).ok && OnlyAdds(here.commands.text, text) && std::any_of(entries.begin(), entries.end(), [](const CommandEntry& entry) { return entry.id == "user.deploy" && entry.kind == CommandKind::kRun; });
    size_t added = 0;
    for (const CommandEntry& entry : entries) {
      if (entry.id == "user.deploy" || entry.id == "user.waits") continue;
      ++added;
      ok = ok && ids.contains(entry.id) && !MayStartProgram(CheckCommandId(entry.id, entries));
    }
    ok = ok && added == (writes.commands ? writes.commands->items.size() : 0);
    if (writes.commands) for (const size_t i : writes.commands->items) ok = ok && written.insert(i).second && plan.items()[i].verdict == BundleVerdict::kWillBeAdded;
  }
  if (writes.keybindings) {
    ok = ok && OnlyAdds(here.keybindings.text, writes.keybindings->text);
    for (const size_t i : writes.keybindings->items) ok = ok && written.insert(i).second && plan.items()[i].verdict == BundleVerdict::kWillBeAdded;
  }
  // Every time, also when only commands were added: each key and each row of a menu does what it did, and what is new was ticked.
  const CommandKeyIds ids_before = KeyIdsOf(EntriesOf(here.commands.text)), ids_after = KeyIdsOf(entries);
  const KeybindingsResolved before = ResolveKeybindings(here.keybindings.text, here.os, ids_before.runs, ids_before.waits);
  const KeybindingsResolved after = ResolveKeybindings(writes.keybindings ? writes.keybindings->text : here.keybindings.text, here.os, ids_after.runs, ids_after.waits);
  const auto without_lines = [](std::vector<KeyBinding> bindings) {
    for (KeyBinding& binding : bindings) binding.line = 0;
    return bindings;
  };
  ok = ok && before.warnings.size() == after.warnings.size() && without_lines(before.triggers) == without_lines(after.triggers) && without_lines(before.beneath) == without_lines(after.beneath);
  for (const KeyBinding& key : before.keys) {
    const KeyBinding* now = after.Find(key.chord);
    ok = ok && now && now->target == key.target && now->id == key.id && now->priority == key.priority && now->starts_sequence == key.starts_sequence;
  }
  size_t keys_added = 0;
  for (const KeyBinding& key : after.keys) {
    if (before.Find(key.chord) || key.source == KeySource::kShipped) continue;
    ++keys_added;
    for (const SettingsKey& choice : *here.saved_keys) ok = ok && choice.chord != key.chord && choice.id != key.id;
    ok = ok && !Has(here.keybindings.text, "\"" + key.id + "\"");  // nothing here says anything about its command
    ok = ok && chords.contains(KeyChordText(key.chord, here.os)) && !MayStartProgram(CheckCommandId(key.id, entries));
  }
  ok = ok && keys_added == (writes.keybindings ? writes.keybindings->items.size() : 0);
  const Value menus = Parse(here.menus.text).value, layout = Parse(here.layout.text).value;
  ok = ok && ResolveMenus(menus, ids_before.runs, ids_before.waits) == ResolveMenus(menus, ids_after.runs, ids_after.waits) &&
       ResolveLayout(layout, ids_before.runs, ids_before.waits) == ResolveLayout(layout, ids_after.runs, ids_after.waits);
  for (const BundleFolderWrite& folder : writes.folders) ok = ok && folder.folder != "themes/used";
  ok = ok && std::includes(ticked.begin(), ticked.end(), written.begin(), written.end());
  for (const BundleNotWritten& one : writes.not_written) ok = ok && written.insert(one.item).second && !one.reason.empty();
  ok = ok && written == ticked;
  Check(ok, what);
}

void Random(int rounds) {
  BundleHere here = Empty();
  SetText(&here.commands, Commands({R"({"id":"user.deploy","title":"Deploy","run":["scripts/deploy"]})", R"({"id":"user.waits","title":"Waits","steps":["user.zzz",{"run":["scripts/x"]}]})"}));
  SetText(&here.keybindings, "[all]\n\"Mod+Alt+Shift+0\" = \"user.deploy\"\n\"Mod+Alt+Shift+6\" = \"user.key\"\n\"Mod+G A\" = \"tab.new\"\n[macos]\n\"Mod+G A\" = \"user.sequence\"\n");
  SetText(&here.menus, "[menu.work]\ntitle = \"Work\"\n[menu.work.a]\ntitle = \"A\"\ncommand = \"user.menu\"\n");
  SetText(&here.layout, "[widget.x]\nslot = \"sidebar.top\"\nexec = [\"scripts/x\"]\non_click = \"user.click\"\n");
  here.themes_in_use = {{"prism", "used"}};
  here.search_keywords = {{"ex"}};
  here.saved_keys = {{{"tab.duplicate", ParseKeyChord("Mod+Alt+Shift+4", Os::kMac).chord}}};
  Put(&here, BundleKind::kTheme, "harbor", {{"crescent.toml", kTheme}});
  const std::vector<std::string> items = {Folder("theme", "harbor", TextFile("crescent.toml", kTheme)),
                                          Folder("theme", "port", TextFile("crescent.toml", "name = \"Port\"\nbase = \"harbor\"\n")),
                                          Folder("theme", "sea", TextFile("colors.toml", "background = \"#102030\"\nforeground = \"#ffffff\"\n") + "," + TextFile("light.mode", "")),
                                          Folder("boost", "mail.example.com", TextFile("boost.toml", std::string(kBoostToml) + "enabled = true\n") + "," + TextFile("style.css", kCss)),
                                          Folder("boost", "b.example.com", TextFile("script.js", "1;") + "," + TextFile("style.css", "a { background: url(https://x.example/) }")),
                                          Folder("mod", "example.tidy", TextFile("manifest.json", "{\"manifest_version\":3}") + ",\"icon.png\":{\"base64\":\"iVBORw0KGgr/\"}"),
                                          ModItem("example.panel"),
                                          Entry("user.a", kPage),
                                          Entry("user.b", R"({"title":"B","steps":["user.a","tab.new",{"wait_ms":300},{"open":{"url":"https://example.com/"}}]})"),
                                          Entry("user.zzz", kPage),
                                          Entry("user.run", R"({"title":"R","run":["scripts/x"]})"),
                                          Entry("user.path", R"({"title":"P","open":{"path":"/bin/sh"}})"),
                                          Entry("user.d", R"({"title":"D","steps":["user.deploy"]})"),
                                          Key("Mod+Alt+Shift+9", "user.a"),
                                          Key("Mod+Alt+Shift+8", "page.reload"),
                                          Key("Mod+Alt+Shift+7", "user.deploy"),
                                          "{\"kind\":\"later\",\"id\":\"x\",\"files\":{}}",
                                          Entry("user.key", kPage),
                                          Entry("user.sequence", kPage),
                                          Entry("user.menu", kPage),
                                          Entry("user.click", kPage),
                                          Entry("user.word", R"({"title":"W","url":"https://example.com/","aliases":["ex"]})"),
                                          Folder("theme", "used", TextFile("crescent.toml", kTheme)),
                                          Key("Mod+Alt+Shift+5", "page.find"),
                                          Key("Mod+Alt+Shift+4", "tab.new"),
                                          Key("Mod+Alt+Shift+3", "tab.duplicate")};
  const std::string seed = File(items);
  {
    const Planned plan = Plan(items, here, "the seed");
    const std::vector<std::string> want = {"here", "added", "added", "added", "review", "", "review", "added", "added", "would change", "runs a program", "opens a file", "", "added", "added", "", "newer",
                                           "would wake up", "would wake up", "would wake up", "would wake up", "word of a search engine", "asks for already", "added",
                                           "does something here already", "would do nothing here"};
    for (size_t i = 0; i < want.size(); ++i) {
      if (i != 5) CheckVerdict(plan, i, want[i], "the seed, item " + std::to_string(i));
    }
    CheckWrites(plan, All(plan), plan.Choose(All(plan), here), here, "the seed");
    // Only the commands file, and only a choice.
    CheckWrites(plan, {7, 8, 17, 18, 19, 20}, plan.Choose({7, 8, 17, 18, 19, 20}, here), here, "only commands");
  }
  // Whole words put in place of others get further than bytes do.
  const std::vector<std::string> words = {"user.a", "user.b", "user.deploy", "user.run", "user.zzz", "user.key", "user.sequence", "user.menu", "user.click", "used", "tab.new", "url.email", "mode.off", "page.go_home", "harbor", "port", "prism", "\"theme\"", "\"boost\"", "\"mod\"",
                                          "\"command\"", "\"key\"", "\"files\"", "\"value\"", "\"text\"", "\"base64\"", "\"url\"", "\"run\"", "\"open\"", "\"path\"", "\"steps\"", "\"provider\"", "\"id\"", "\"title\"",
                                          "style.css", "script.js", "boost.toml", "crescent.toml", "manifest.json", "../", "\\u0000", "\\u202e", "null", "1e0", "[]", "{}", "https://", "javascript:", "url(//x)", "@import 'x';",
                                          "Mod+Alt+Shift+9", "Mod+Alt+Shift+0", "Mod+T", "Mod+G A", "enabled = true", "sites = []", "*.example.com", ",", "\"", "\\", "\xFF", "\xE2\x80\xAE", "9", "-"};
  std::mt19937 random(20261223);
  const auto below = [&](size_t n) { return static_cast<size_t>(random() % n); };
  size_t read_ones = 0, written = 0;
  for (int round = 0; round < rounds; ++round) {
    std::string text = seed;
    if (round % 3 == 1) {
      // Whole items, in any order and number.
      std::vector<std::string> some;
      for (size_t n = below(8) + 1; n > 0; --n) some.push_back(items[below(items.size())]);
      text = File(some);
    }
    for (size_t n = below(4) + 1; n > 0; --n) {
      const size_t at = below(text.size());
      switch (below(6)) {
        case 0: text[at] = static_cast<char>(random() & 0xFF); break;
        case 1: text.erase(at, below(12) + 1); break;
        case 2: text.insert(at, words[below(words.size())]); break;
        case 3: text.insert(at, text.substr(below(text.size()), below(80))); break;
        default: {
          // One word for another, where it stands.
          const std::string& from = words[below(words.size())];
          const size_t found = text.find(from, at);
          if (found != std::string::npos) text.replace(found, from.size(), words[below(words.size())]);
          break;
        }
      }
      if (text.empty()) text = "{";
    }
    const BundleRead read = ReadBundle(text);
    if (read.bundle.has_value() == !read.problem.empty()) Check(false, "either a file or a reason, round " + std::to_string(round));
    if (!read.bundle) continue;
    ++read_ones;
    if (read.bundle->size() == 0 || read.bundle->size() > kMaxBundleItems) Check(false, "the bounds, round " + std::to_string(round));
    const Planned plan = Planned(*read.bundle, here);
    std::set<size_t> ticked = All(plan);
    if (round % 2) std::erase_if(ticked, [&](size_t) { return below(3) == 0; });
    const BundleWrites writes = plan.Choose(ticked, here);
    written += writes.folders.size() + (writes.commands ? 1 : 0) + (writes.keybindings ? 1 : 0);
    const int failures = g_failures;
    if (!InOrder(plan.plan(), plan.plan().Choose(ticked, here))) Check(false, "the order of the writes, round " + std::to_string(round));
    CheckWrites(plan, ticked, writes, here, "random file, round " + std::to_string(round));
    if (g_failures != failures) std::cerr << text << "\n";
  }
  Check(read_ones > static_cast<size_t>(rounds) / 10 && written > static_cast<size_t>(rounds) / 10, "enough of them were files: " + std::to_string(read_ones) + ", with " + std::to_string(written) + " writes");
}

bool IsSuffix(std::string_view host) { return host == "co.uk" || host == "github.io"; }

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2 && argc != 3) {
    std::cerr << "usage: bundle_test <themes folder> [rounds of random files]\n";
    return 2;
  }
  Shipped(argv[1]);
  SetPublicSuffixCheck(IsSuffix);
  Format();
  Bounds();
  FileNames();
  Base64();
  NewerKinds();
  Themes();
  Boosts();
  Mods();
  CommandKinds();
  CommandsHere();
  Keys();
  NotLookedAt();
  OneDoesNotChangeAnother();
  Choosing();
  Shown();
  Making();
  Private();
  OddSetups();
  Waking();
  ThemesInUse();
  Aliases();
  OnlyInsertions();
  RestsOn();
  RestsOnSites();
  AllOfItIsWritten();
  Order();
  NotShownInFull();
  SameSite();
  KeysOfOnesOwn();
  WorkIsBounded();
  WhatIsShown();
  Marks();
  Depth();
  Encoded();
  Random(argc == 3 ? std::atoi(argv[2]) : 1500);
  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
