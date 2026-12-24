// Copyright 2026 Crescent Authors. MIT License.
// Code items (code_item.h, canonical_json.h): the manifest of each kind, its canonical JSON byte for byte against the shipped vectors, the writer against the
// protocol's vectors and the sync core's writer, every tree and list that is refused, that each kind of change gives a new hash, what changed and the words of
// the approval prompt, and input made to hurt. The arguments are test/code_item_vectors.json and packages/protocol/vectors/canonical-json.json.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/canonical_json.h"
#include "native/core/config/code_item.h"
#include "native/core/config/migrations.h"
#include "native/core/config/toml.h"
#include "native/core/sync/json.h"

namespace cfg = crescent::config;
namespace sync = crescent::sync;
using Change = cfg::CodeFileDelta::Change;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 60) std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}
void Equal(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + "\n  got:  " + got.substr(0, 1500) + "\n  want: " + want.substr(0, 1500));
}
void Equal(const std::vector<std::string>& got, const std::vector<std::string>& want, const std::string& what) {
  const auto joined = [](const std::vector<std::string>& list) {
    std::string out;
    for (const std::string& item : list) out += "[" + item + "]";
    return out;
  };
  Equal(joined(got), joined(want), what);
}

// ---- Building inputs ----

std::deque<std::string> g_contents;  // what the inputs' `bytes` point into

cfg::CodeFileInput File(const std::string& path, const std::string& content = "x", bool exec = false) {
  cfg::CodeFileInput file;
  file.path = path;
  g_contents.push_back(content);
  file.bytes = g_contents.back();
  file.exec = exec;
  return file;
}

cfg::CodeFileInput Digest(const std::string& path, uint64_t size, char digit = 'a') {
  cfg::CodeFileInput file;
  file.path = path;
  file.sha256 = std::string(64, digit);
  file.size = size;
  return file;
}

cfg::CodeItemInput Mod(std::vector<cfg::CodeFileInput> more = {}) {
  cfg::CodeItemInput input;
  input.kind = cfg::CodeKind::kMod;
  input.id = "alex.pomodoro";
  input.files = {File("manifest.json", "{}")};
  for (cfg::CodeFileInput& file : more) input.files.push_back(std::move(file));
  return input;
}

cfg::CodeItemInput Boost(std::vector<cfg::CodeFileInput> files = {}) {
  cfg::CodeItemInput input;
  input.kind = cfg::CodeKind::kBoost;
  input.id = "mail.google.com";
  input.files = files.empty() ? std::vector<cfg::CodeFileInput>{File("script.js")} : std::move(files);
  input.match.emplace();
  input.match->sites = {"mail.google.com"};
  return input;
}

cfg::ContentScript Content(std::vector<std::string> matches) {
  cfg::ContentScript script;
  script.matches = std::move(matches);
  return script;
}

// An entry of a permission list: the host grants have to be patterns Chromium reads.
std::string Entry(std::string_view list, const std::string& token) { return list == "hosts" || list == "optional_hosts" ? "https://" + token + ".test/*" : token; }
std::string Entry(const std::vector<std::string> cfg::CodePermissions::*list, const std::string& token) {
  return Entry(list == &cfg::CodePermissions::hosts ? "hosts" : list == &cfg::CodePermissions::optional_hosts ? "optional_hosts" : "", token);
}

cfg::CodeItemInput Script(const std::string& id = "ci-status") {
  cfg::CodeItemInput input;
  input.kind = cfg::CodeKind::kScript;
  input.id = id;
  input.files = {File(id, "#!/bin/sh\n", true)};
  return input;
}

cfg::CodeItemInput Hook(const std::string& id, const std::string& path) {
  cfg::CodeItemInput input;
  input.kind = cfg::CodeKind::kHook;
  input.id = id;
  input.files = {File(path, "#!/bin/sh\n", true)};
  return input;
}

std::string Messages(const cfg::CodeItemResult& result) {
  std::string out;
  for (const cfg::CodeProblem& problem : result.problems) out += problem.message + " | ";
  return out;
}

void Accepted(const cfg::CodeItemInput& input, const std::string& what) {
  const cfg::CodeItemResult result = cfg::BuildCodeItem(input);
  Check(result.item.has_value() && result.problems.empty(), what + " is accepted: " + Messages(result));
}

// Refused, with exactly one problem whose message holds `words`.
void Refused(const cfg::CodeItemInput& input, const std::string& words, const std::string& what) {
  const cfg::CodeItemResult result = cfg::BuildCodeItem(input);
  Check(!result.item && result.problems.size() == 1 && result.problems[0].message.find(words) != std::string::npos,
        what + " is refused with \"" + words + "\", got: " + Messages(result));
}

cfg::CodeItem Item(const cfg::CodeItemInput& input) {
  const cfg::CodeItemResult result = cfg::BuildCodeItem(input);
  Check(result.item.has_value(), "builds: " + Messages(result));
  return result.item.value_or(cfg::CodeItem());
}

std::string Hash(const cfg::CodeItemInput& input) { return cfg::CodeItemHash(Item(input)); }

// ---- JSON of the test files, read by the sync core's parser ----

std::string ReadWhole(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}

sync::Json ReadJson(const std::string& path) {
  sync::ParseOptions options;
  options.strict_keys = false;
  options.max_depth = 80;
  return sync::ParseJson(ReadWhole(path), options);
}

std::vector<std::string> Strings(const sync::Json* list) {
  std::vector<std::string> out;
  if (list) {
    for (const sync::Json& item : list->items()) out.push_back(item.as_string());
  }
  return out;
}

const std::string& Text(const sync::Json& object, const char* key) {
  static const std::string kNone;
  const sync::Json* value = object.Get(key);
  return value ? value->as_string() : kNone;
}

cfg::CodeItemInput InputOf(const sync::Json& json) {
  cfg::CodeItemInput input;
  input.kind = cfg::CodeKindFromName(Text(json, "kind")).value_or(cfg::CodeKind::kMod);
  input.id = Text(json, "id");
  for (const sync::Json& entry : json.Get("files")->items()) {
    cfg::CodeFileInput file = entry.Has("text") ? File(Text(entry, "path"), Text(entry, "text")) : Digest(Text(entry, "path"), 0);
    if (!entry.Has("text")) {
      file.sha256 = Text(entry, "sha256");
      file.size = static_cast<uint64_t>(entry.Get("bytes")->as_int());
    }
    file.exec = entry.Has("exec") && entry.Get("exec")->as_bool();
    input.files.push_back(std::move(file));
  }
  if (const sync::Json* match = json.Get("match")) {
    input.match.emplace();
    input.match->sites = Strings(match->Get("sites"));
    input.match->paths = Strings(match->Get("paths"));
    input.match->exclude = Strings(match->Get("exclude"));
    input.match->http = match->Get("http")->as_bool();
    input.match->frames = Text(*match, "frames");
    input.match->world = Text(*match, "world");
    input.match->run_at = Text(*match, "run_at");
  }
  if (const sync::Json* held = json.Get("permissions")) {
    cfg::CodePermissions& p = input.permissions;
    p.chrome = Strings(held->Get("chrome"));
    p.hosts = Strings(held->Get("hosts"));
    p.crescent = Strings(held->Get("crescent"));
    p.optional = Strings(held->Get("optional"));
    p.optional_chrome = Strings(held->Get("optional_chrome"));
    p.optional_hosts = Strings(held->Get("optional_hosts"));
    p.history_hosts = Strings(held->Get("history_hosts"));
    p.secrets = Strings(held->Get("secrets"));
    if (const sync::Json* scripts = held->Get("content_scripts")) {
      for (const sync::Json& entry : scripts->items()) {
        cfg::ContentScript script;
        script.matches = Strings(entry.Get("matches"));
        script.exclude_matches = Strings(entry.Get("exclude_matches"));
        script.include_globs = Strings(entry.Get("include_globs"));
        script.exclude_globs = Strings(entry.Get("exclude_globs"));
        script.all_frames = entry.Get("all_frames")->as_bool();
        script.match_about_blank = entry.Get("match_about_blank")->as_bool();
        if (const sync::Json* fallback = entry.Get("match_origin_as_fallback")) script.match_origin_as_fallback = fallback->as_bool();
        script.world = Text(entry, "world");
        script.run_at = Text(entry, "run_at");
        p.content_scripts.push_back(std::move(script));
      }
    }
  }
  return input;
}

// ---- The vectors ----

void Vectors(const std::string& path) {
  const sync::Json file = ReadJson(path);
  const sync::Json* vectors = file.Get("vectors");
  Check(vectors && vectors->items().size() >= 7, "the vectors were read");
  if (!vectors) return;
  std::vector<std::string> kinds;
  for (const sync::Json& vector : vectors->items()) {
    const std::string name = Text(vector, "name");
    const cfg::CodeItemInput input = InputOf(*vector.Get("input"));
    const cfg::CodeItemResult built = cfg::BuildCodeItem(input);
    Check(built.item.has_value(), name + " builds: " + Messages(built));
    if (!built.item) continue;
    const std::string& manifest = Text(vector, "manifest");
    kinds.push_back(std::string(cfg::CodeKindName(built.item->kind)));
    Equal(cfg::CodeItemManifest(*built.item), manifest, name + ": the manifest");
    Equal(cfg::CodeItemHash(*built.item), Text(vector, "hash"), name + ": the hash");
    Equal(cfg::CodePermissionsHash(*built.item), Text(vector, "permissionsHash"), name + ": the permissions hash");
    Equal(cfg::CodeItemKey(*built.item), Text(*vector.Get("input"), "kind") + "." + input.id, name + ": the key");
    const cfg::CodeItemResult read = cfg::ParseCodeItem(manifest);
    Check(read.item && *read.item == *built.item, name + " reads back: " + Messages(read));
    // The sync core's writer makes the same bytes of the same value.
    Equal(sync::CanonicalJson(sync::ParseJson(manifest)), manifest, name + ": the sync core's writer");
  }
  for (const char* kind : {"mod", "boost", "script", "hook"}) {
    Check(std::find(kinds.begin(), kinds.end(), kind) != kinds.end(), std::string("a vector for ") + kind);
  }
}

// ---- Canonical JSON ----

cfg::Value ValueOf(const sync::Json& json) {
  switch (json.type()) {
    case sync::Json::Type::kNull: return cfg::Value::MakeNull();
    case sync::Json::Type::kBool: return cfg::Value::MakeBool(json.as_bool());
    case sync::Json::Type::kInt: return cfg::Value::MakeInteger(json.as_int());
    case sync::Json::Type::kString: return cfg::Value::MakeString(json.as_string());
    case sync::Json::Type::kArray: {
      cfg::Value out = cfg::Value::MakeArray();
      for (const sync::Json& item : json.items()) out.Append(ValueOf(item));
      return out;
    }
    case sync::Json::Type::kObject: {
      cfg::Value out = cfg::Value::MakeTable();
      for (const sync::Json::Member& member : json.members()) out.Set(member.first, ValueOf(member.second));
      return out;
    }
  }
  return cfg::Value::MakeNull();
}

std::string Written(const cfg::Value& value) { return cfg::CanonicalJson(value).value_or("(refused)"); }

void Canonical(const std::string& vectors_path) {
  const sync::Json file = ReadJson(vectors_path);
  const sync::Json* encode = file.Get("encode");
  Check(encode && encode->items().size() >= 10, "the protocol's vectors were read");
  if (encode) {
    for (const sync::Json& vector : encode->items()) {
      const std::string name = Text(vector, "name");
      const sync::Json input = sync::ParseJson(Text(vector, "input"));
      Equal(Written(ValueOf(input)), Text(vector, "canonical"), "protocol vector " + name);
      Equal(cfg::Sha256Hex(Written(ValueOf(input))), Text(vector, "sha256"), "protocol vector " + name + " hash");
      Equal(Written(ValueOf(input)), sync::CanonicalJson(input), "protocol vector " + name + " against the sync writer");
    }
  }

  // Every code point below U+0100 and some further ones, in a value and nested: the same bytes as the sync core's writer.
  std::string all;
  for (int c = 0; c < 0x80; ++c) all += static_cast<char>(c);
  for (int c = 0x80; c < 0x100; ++c) {
    all += static_cast<char>(0xC0 | (c >> 6));
    all += static_cast<char>(0x80 | (c & 0x3F));
  }
  all += "\xE2\x80\xA8\xE2\x80\xA9\xEF\xBB\xBF\xF0\x9F\x98\x80\xF4\x8F\xBF\xBF";
  sync::Json object = sync::Json::MakeObject();
  object.Set("s", sync::Json(all));
  object.Set("B", sync::Json(int64_t{9007199254740991}));
  object.Set("a", sync::Json(int64_t{-9007199254740991}));
  object.Set("a.b", sync::Json(true));
  object.Set("a-b", sync::Json(false));
  object.Set("a:b", sync::Json());
  object.Set("a_b", sync::Json::MakeArray());
  object.Set("Z", sync::Json::MakeObject());
  object.Set(std::string(64, 'k'), sync::Json(0));
  Equal(Written(ValueOf(object)), sync::CanonicalJson(object), "every escape and key order, against the sync writer");

  // What canonical JSON cannot hold.
  const auto refused = [](const cfg::Value& value, const char* what) { Check(!cfg::CanonicalJson(value).has_value(), std::string("canonical JSON refuses ") + what); };
  refused(cfg::Value::MakeFloat(1.5), "a float");
  refused(cfg::Value::MakeFloat(1.0), "a whole float");
  cfg::Value date;
  Check(cfg::Value::MakeDateTime("1979-05-27", &date), "a date was made");
  refused(date, "a date");
  refused(cfg::Value::MakeInteger(9007199254740992), "2^53");
  refused(cfg::Value::MakeInteger(-9007199254740992), "-2^53");
  refused(cfg::Value::MakeString("\xC3"), "bytes that are not UTF-8");
  refused(cfg::Value::MakeString("\xED\xA0\x80"), "a surrogate");
  for (const std::string& key : {std::string(), std::string("a b"), std::string("\xC3\xA9"), std::string("a/b"), std::string(65, 'k')}) {
    cfg::Value table = cfg::Value::MakeTable();
    table.Set(key, cfg::Value::MakeBool(true));
    refused(table, ("the key \"" + key + "\"").c_str());
  }
  cfg::Value nested_float = cfg::Value::MakeArray();
  nested_float.Append(cfg::Value::MakeFloat(1));
  refused(nested_float, "a float inside a list");
  cfg::Value holds_float = cfg::Value::MakeTable();
  holds_float.Set("a", nested_float);
  refused(holds_float, "a float inside a table");
  // 64 is the deepest a value may be: the sync writer draws the line in the same place.
  for (const int depth : {64, 65}) {
    cfg::Value deep = cfg::Value::MakeInteger(1);
    sync::Json same(1);
    for (int i = 0; i < depth; ++i) {
      cfg::Value list = cfg::Value::MakeArray();
      list.Append(deep);
      deep = list;
      sync::Json wrap = sync::Json::MakeArray();
      wrap.Push(same);
      same = wrap;
    }
    bool sync_wrote = true;
    try {
      sync::CanonicalJson(same);
    } catch (const sync::ProtocolError&) {
      sync_wrote = false;
    }
    Check(cfg::CanonicalJson(deep).has_value() == (depth == 64) && sync_wrote == (depth == 64), "nesting " + std::to_string(depth) + " deep");
  }
}

// ---- Ids ----

void Ids() {
  const auto accepted = [](cfg::CodeKind kind, const std::string& id) {
    Check(cfg::CheckCodeItemId(kind, id).empty(), std::string(cfg::CodeKindName(kind)) + " id accepted: " + id);
  };
  const auto refused = [](cfg::CodeKind kind, const std::string& id) {
    Check(!cfg::CheckCodeItemId(kind, id).empty(), std::string(cfg::CodeKindName(kind)) + " id refused: " + id.substr(0, 80));
  };
  const std::string a32(32, 'a'), a33(33, 'a'), a64(64, 'a'), a65(65, 'a'), a128(128, 'a'), a129(129, 'a');
  for (const std::string& id : {std::string("a.b"), std::string("0.1"), std::string("alex.pomodoro"), std::string("a-.b-"), a32 + "." + a32, std::string("crescent.pages")}) {
    accepted(cfg::CodeKind::kMod, id);
  }
  for (const std::string& id : {std::string(""), std::string("a"), std::string("a."), std::string(".b"), std::string("a.b.c"), std::string("-a.b"), std::string("a.-b"), std::string("A.b"),
                                std::string("a.B"), std::string("a_c.b"), std::string("a.b_c"), std::string("a b.c"), a33 + ".b", "a." + a33, std::string("a/b.c")}) {
    refused(cfg::CodeKind::kMod, id);
  }
  for (const std::string& id : {std::string("a"), std::string("mail.google.com"), std::string("0-x"), std::string("a..b"), a64}) accepted(cfg::CodeKind::kBoost, id);
  for (const std::string& id : {std::string(""), std::string(".a"), std::string("-a"), std::string("A"), std::string("a_b"), std::string("a/b"), std::string("a b"), a65}) {
    refused(cfg::CodeKind::kBoost, id);
  }
  for (const std::string& id : {std::string("ci-status"), std::string("ci status.sh"), std::string("caf\xC3\xA9.py"), a128}) accepted(cfg::CodeKind::kScript, id);
  for (const std::string& id : {std::string(""), std::string(".env"), std::string("a/b"), std::string(".."), std::string("a."), std::string("con"), std::string("a\nb"), std::string("e\xCC\x81"), a129}) {
    refused(cfg::CodeKind::kScript, id);
  }
  for (const std::string& id : {std::string("space-switched"), std::string("theme-changed"), std::string("download-finished"), std::string("profile-switched"), std::string("post-update"),
                                std::string("post-update.d.notify"), std::string("post-update.d.a.d.b"), "post-update.d." + a128}) {
    accepted(cfg::CodeKind::kHook, id);
  }
  for (const std::string& id : {std::string(""), std::string("boot"), std::string("post-update.d"), std::string("post-update.d."), std::string("post-update.d..x"), std::string("post-update.d.a/b"),
                                std::string("post-update.d.x.bak"), std::string("post-update.d.x~"), std::string("post-update.d.x.disabled"), std::string("post-update.x"),
                                std::string("boot.d.x"), "post-update.d." + a129}) {
    refused(cfg::CodeKind::kHook, id);
  }
  // An id is a folder's name. A device's stem with any extension, a trailing dot and capitals would each make two ids one folder, or none.
  for (const std::string& id : {std::string("con.tools"), std::string("aux.x"), std::string("nul.a"), std::string("com1.x"), std::string("lpt9.x")}) {
    refused(cfg::CodeKind::kMod, id);
  }
  accepted(cfg::CodeKind::kMod, "x.con");
  accepted(cfg::CodeKind::kMod, "console.tools");
  for (const std::string& id : {std::string("example.com."), std::string("a.."), std::string("con"), std::string("con.example.com"), std::string("prn.x")}) {
    refused(cfg::CodeKind::kBoost, id);
  }
  accepted(cfg::CodeKind::kBoost, "example.com");
  accepted(cfg::CodeKind::kBoost, "example.con");
  for (const std::string& id : {std::string("Deploy.sh"), std::string("caf\xC3\x89.py"), std::string("stra\xC3\x9F" "e"), std::string("con.sh"), std::string("a "), std::string("a<b")}) {
    refused(cfg::CodeKind::kScript, id);
  }
  for (const std::string& id : {std::string("post-update.d.Notify"), std::string("post-update.d.con"), std::string("post-update.d.x."), std::string("post-update.d.a:b")}) {
    refused(cfg::CodeKind::kHook, id);
  }
  Check(cfg::CheckCodeItemId(cfg::CodeKind::kMod, "con.tools").find("Windows keeps for a device") != std::string::npos, "and the id says why");
  Check(cfg::CheckCodeItemId(cfg::CodeKind::kScript, "Deploy.sh").find("not in small letters") != std::string::npos, "capitals too");
  Check(cfg::CheckCodeItemId(cfg::CodeKind::kScript, "Deploy.sh").find("Rename “Deploy.sh” to “deploy.sh”") != std::string::npos, "and names the small spelling");
  Check(cfg::CheckCodeItemId(cfg::CodeKind::kHook, "post-update.d.Notify").find("Rename “post-update.d.Notify” to “post-update.d.notify”") != std::string::npos,
        "for a hook too");

  cfg::CodeItemInput bad = Mod();
  bad.id = "Alex";
  Refused(bad, "“Alex” is not a mod id", "a bad id");
  const cfg::CodeItemResult result = cfg::BuildCodeItem(bad);
  Check(!result.problems.empty() && result.problems[0].area == cfg::CodeProblemArea::kId, "an id problem says so");
  for (const cfg::CodeKind kind : {cfg::CodeKind::kMod, cfg::CodeKind::kBoost, cfg::CodeKind::kScript, cfg::CodeKind::kHook}) {
    Check(cfg::CodeKindFromName(cfg::CodeKindName(kind)) == kind, "a kind's name reads back");
  }
  Check(!cfg::CodeKindFromName("Mod") && !cfg::CodeKindFromName(""), "other names are no kind");
}

// ---- Paths and trees ----

void Paths() {
  for (const char* path : {"a", "manifest.json", "a/b/c.js", "with space.js", "a..b", "caf\xC3\xA9/\xE6\x97\xA5.js", "CONSOLE.log", "com10", "lpt", "nullable", "auxiliary/x"}) {
    const std::string why = cfg::CheckCodePath(path);
    Check(why.empty(), std::string("path \"") + path + "\": " + why);
  }
  const std::vector<std::pair<std::string, std::string>> refused = {
      {"", "has an empty name"},
      {"/etc/passwd", "is not a relative path"},
      {"a//b", "has an empty part"},
      {"a/", "has an empty part"},
      {"..", "goes up with .."},
      {"../x", "goes up with .."},
      {"a/../b", "goes up with .."},
      {"a/..", "goes up with .."},
      {".", "has a . part"},
      {"a/./b", "has a . part"},
      {".env", "starts with a dot"},
      {"a/.git/config", "starts with a dot"},
      {"...", "starts with a dot"},
      {"a\\b", "holds a backslash"},
      {"..\\x", "holds a backslash"},
      {"C:/x", "Windows cannot use"},
      {"a.js:stream", "Windows cannot use"},
      {"a<b", "Windows cannot use"},
      {"a>b", "Windows cannot use"},
      {"a\"b", "Windows cannot use"},
      {"a|b", "Windows cannot use"},
      {"a?b", "Windows cannot use"},
      {"a*b", "Windows cannot use"},
      {"a./b", "ends in a dot or a space"},
      {"a ", "ends in a dot or a space"},
      {"a.b.", "ends in a dot or a space"},
      {"a /b", "ends in a dot or a space"},
      {"CON", "keeps for a device"},
      {"con.js", "keeps for a device"},
      {"a/Nul.tar.gz", "keeps for a device"},
      {"prn", "keeps for a device"},
      {"aux/x", "keeps for a device"},
      {"COM1", "keeps for a device"},
      {"com0.txt", "keeps for a device"},
      {"LPT9", "keeps for a device"},
      {"COM\xC2\xB9", "keeps for a device"},
      {"lpt\xC2\xB3.txt", "keeps for a device"},
      {"con .txt", "keeps for a device"},
      {"CONIN$", "keeps for a device"},
      {"conout$", "keeps for a device"},
      {std::string("a\0b", 3), "control or invisible"},
      {"a\tb", "control or invisible"},
      {"a\nb", "control or invisible"},
      {"a\x7F", "control or invisible"},
      {"a\xC2\x85", "control or invisible"},
      {"gnp.\xE2\x80\xAE" "sj", "invisible character, U+202E"},
      {"a\xE2\x80\x8B.js", "invisible character, U+200B"},
      {"\xEF\xBB\xBF" "a", "invisible character, U+FEFF"},
      {"a\xFF", "is not valid UTF-8"},
      {"\xC0\xAE\xC0\xAE/x", "is not valid UTF-8"},  // ".." written too long
      {"a\xED\xA0\x80", "is not valid UTF-8"},
      {"e\xCC\x81.js", "not in Unicode NFC"},
      {"a/\xE2\x84\xAB", "not in Unicode NFC"},  // the Angstrom sign, which NFC writes as Å
  };
  for (const auto& [path, words] : refused) {
    const std::string why = cfg::CheckCodePath(path);
    Check(why.find(words) != std::string::npos, "path " + cfg::PrintableCodeText(path) + " is refused with " + words + ", got: " + why);
    // Every path rule holds in an item, with the file named.
    Refused(Mod({File(path)}), words, "a mod with the path " + cfg::PrintableCodeText(path));
  }
  Check(cfg::CheckCodePath(std::string(255, 'a')).empty(), "a name of 255 bytes");
  Check(cfg::CheckCodePath(std::string(256, 'a')).find("name longer than 255") != std::string::npos, "a name of 256 bytes");
  Check(cfg::CheckCodePath(std::string(255, 'a') + "/" + std::string(254, 'b') + "/c").empty(), "a path of 512 bytes");
  Check(cfg::CheckCodePath(std::string(255, 'a') + "/" + std::string(255, 'b') + "/c").find("longer than 512") != std::string::npos, "a path of 513 bytes");

  Check(cfg::IsHiddenCodePath(".DS_Store") && cfg::IsHiddenCodePath("a/.git/x"), "hidden paths");
  Check(!cfg::IsHiddenCodePath("a.b/c.d") && !cfg::IsHiddenCodePath("a"), "plain paths");
}

void Trees() {
  Accepted(Mod({File("a/b.js"), File("A-b.js"), File("a/c/d.js")}), "a plain mod");

  cfg::CodeItemInput linked = Mod({File("link.js")});
  linked.files[1].type = cfg::CodeFileType::kSymbolicLink;
  Refused(linked, "“link.js” is a link", "a symbolic link");
  linked.files[1].type = cfg::CodeFileType::kOther;
  Refused(linked, "“link.js” is not an ordinary file", "a folder or a socket");
  linked.files[1].type = cfg::CodeFileType::kRegular;
  linked.files[1].hard_linked = true;
  Refused(linked, "“link.js” is a hard link", "a hard link");

  for (const std::string& digest : {std::string(), std::string(63, 'a'), std::string(65, 'a'), std::string(64, 'A'), std::string(64, 'g')}) {
    cfg::CodeItemInput input = Mod({Digest("d.js", 1)});
    input.files[1].sha256 = digest;
    Refused(input, "has no SHA-256 digest", "a digest of " + digest);
  }
  Accepted(Mod({Digest("d.js", 1, '9')}), "a file by its digest");

  Refused(Mod({File("a.js"), File("a.js")}), "“a.js” is listed twice", "a file twice");
  Refused(Mod({File("a.js"), File("A.js")}), "“a.js” differs only by case from “A.js”", "two cases of a file");
  Refused(Mod({File("lib/a.js"), File("Lib/b.js")}), "“lib” differs only by case from “Lib”", "two cases of a folder");
  Refused(Mod({File("x/Y/a"), File("x/y/b"), File("x/y/c"), File("x/y/d")}), "differs only by case", "one folder spelled twice says so once");
  Refused(Mod({File("stra\xC3\x9F" "e.js"), File("STRASSE.js")}), "differs only by case", "ß and SS");
  Refused(Mod({File("\xC4\xB0"), File("i\xCC\x87")}), "differs only by case", "İ and i with a dot");
  Refused(Mod({File("\xC3\x89t\xC3\xA9"), File("\xC3\xA9T\xC3\x89")}), "differs only by case", "accented capitals");
  Refused(Mod({File("A"), File("a/b")}), "differs only by case", "a file and a folder of two cases");
  Refused(Mod({File("a"), File("a/b")}), "is both a file and a folder", "a file that is also a folder");
  Refused(Mod({File("a/b/c"), File("a/b")}), "is both a file and a folder", "a folder that is also a file");
  Accepted(Mod({File("a/b"), File("a/c"), File("b/a"), File("ab")}), "one folder many times");
  const cfg::CodeItemResult unfit = cfg::BuildCodeItem(Mod({File(".x"), File(".x")}));
  Check(unfit.problems.size() == 2 && Messages(unfit).find("listed twice") == std::string::npos, "paths that are refused are not compared: " + Messages(unfit));

  for (const char* path : {"node_modules/x.js", "a/node_modules/b/c.js", "Node_Modules/x", "node_modules"}) {
    Refused(Mod({File(path)}), "is inside node_modules", path);
  }
  Accepted(Mod({File("node_modules.js"), File("my_node_modules/x")}), "names that only hold the word");
  Accepted(Script("node_modules"), "a script of that name is not a mod's");

  // A path that is refused is looked at no further: not split, compared, sorted or judged by what else it is.
  cfg::CodeItemInput stray = Mod({File("node_modules/../x")});
  stray.files.back().type = cfg::CodeFileType::kSymbolicLink;
  stray.files.push_back(File("node_modules/../x"));
  const cfg::CodeItemResult refused = cfg::BuildCodeItem(stray);
  Equal(Messages(refused), "“node_modules/../x” goes up with .. | “node_modules/../x” goes up with .. | ", "one problem for each bad path");
  const cfg::CodeItemResult unsorted = cfg::BuildCodeItem(Mod({File("z" + std::string(600, 'z')), File("a" + std::string(600, 'a'))}));
  Check(unsorted.problems.size() == 2 && unsorted.problems[0].path.starts_with("z") && unsorted.problems[1].path.starts_with("a"),
        "bad paths are not sorted: " + Messages(unsorted));
  cfg::CodeItemInput astray = Script();
  astray.files[0].path = "../x";
  Refused(astray, "goes up with ..", "a script's one file with a bad path");
  Refused(Boost({File("style.css"), File("../x")}), "goes up with ..", "a boost with a bad path");

  const std::vector<std::string> binaries = {std::string("\x7f" "ELF\2\1\1", 7),
                                             std::string("\xfe\xed\xfa\xce", 4),
                                             std::string("\xce\xfa\xed\xfe", 4),
                                             std::string("\xfe\xed\xfa\xcf", 4),
                                             std::string("\xcf\xfa\xed\xfe", 4),
                                             std::string("\xca\xfe\xba\xbe", 4),
                                             std::string("\xbe\xba\xfe\xca", 4),
                                             std::string("\xca\xfe\xba\xbf", 4),
                                             std::string("\xbf\xba\xfe\xca", 4),
                                             std::string("MZ\x90\0\3\0", 6)};
  for (const std::string& head : binaries) {
    Check(cfg::IsNativeBinary(head), "a compiled program: " + cfg::PrintableCodeText(head));
    Refused(Mod({File("run", head)}), "“run” is a compiled program", "a mod with a program");
    Refused(Boost({File("script.js", head)}), "is a compiled program", "a boost with a program");
    cfg::CodeItemInput script = Script();
    script.files = {File("ci-status", head, true)};
    Accepted(script, "a script that is a compiled program");
  }
  cfg::CodeItemInput digest_program = Mod({Digest("run", 4)});
  digest_program.files[1].native_binary = true;
  Refused(digest_program, "is a compiled program", "a program the caller saw");
  for (const std::string& head : {std::string(), std::string("MZ is a fine way to start a comment"), std::string("#!/bin/sh\n"), std::string("\0asm\1\0\0\0", 8),
                                  std::string("\x7f" "EL", 3), "MZ" + std::string(100, 'a') + std::string(1, '\0')}) {
    Check(!cfg::IsNativeBinary(head), "not a compiled program: " + cfg::PrintableCodeText(head));
  }

  cfg::CodeItemInput no_manifest = Mod();
  no_manifest.files = {File("panel.html")};
  Refused(no_manifest, "the mod has no manifest.json", "a mod without manifest.json");
  no_manifest.files = {File("a/manifest.json")};
  Refused(no_manifest, "the mod has no manifest.json", "a manifest.json further down");
  no_manifest.files = {};
  Refused(no_manifest, "the mod has no files", "an empty mod");

  Accepted(Boost({File("boost.toml"), File("style.css"), File("zap.css"), File("script.js")}), "a boost's four files");
  Accepted(Boost({File("style.css")}), "a boost of CSS");
  Accepted(Boost({File("zap.css")}), "a boost of zaps");
  Refused(Boost({File("boost.toml")}), "has no script.js, style.css or zap.css", "a boost with no code");
  for (const char* path : {"other.js", "Script.js", "a/script.js", "manifest.json"}) {
    Refused(Boost({File("style.css"), File(path)}), "is not one of a SuperBoost's files", path);
  }

  cfg::CodeItemInput two = Script();
  two.files.push_back(File("other"));
  const cfg::CodeItemResult both = cfg::BuildCodeItem(two);
  Check(!both.item && Messages(both).find("a script is one file") != std::string::npos && Messages(both).find("“other” is not the file of “ci-status”") != std::string::npos,
        "a script with two files: " + Messages(both));
  cfg::CodeItemInput named = Script();
  named.files = {File("other")};
  Refused(named, "“other” is not the file of “ci-status”", "a script's file under another name");
  named.files = {};
  Refused(named, "the script has no files", "a script with no file");
  Accepted(Hook("post-update", "post-update"), "a hook");
  Accepted(Hook("post-update.d.a.sh", "post-update.d/a.sh"), "a hook in its folder");
  Refused(Hook("post-update.d.a.sh", "a.sh"), "is not the file of", "a hook's file without its folder");
  Refused(Hook("post-update", "post-update.d/a"), "is not the file of", "a hook's file in a folder");
}

// ---- Limits ----

void Limits() {
  cfg::CodeItemInput many = Mod();
  for (int i = 0; i < 1999; ++i) many.files.push_back(Digest("f" + std::to_string(i), 1));
  Accepted(many, "2,000 files");
  many.files.push_back(Digest("g", 1));
  Refused(many, "the mod has 2001 files; the limit is 2000", "2,001 files");

  const uint64_t mb = 1024 * 1024;
  cfg::CodeItemInput big = Mod({Digest("a", 20 * mb - 2)});
  Accepted(big, "20 MB of files");
  big.files[1].size += 1;
  Refused(big, "the mod is larger than 20 MB", "20 MB and a byte");
  big.files = {File("manifest.json", "{}"), Digest("a", uint64_t{1} << 63), Digest("b", uint64_t{1} << 63)};
  Refused(big, "the mod is larger than 20 MB", "sizes that would wrap around");

  const auto boost_file = [](const std::string& name, uint64_t size) {
    cfg::CodeItemInput input = Boost();
    input.files = {File("script.js")};
    if (name == "script.js") {
      input.files = {Digest(name, size)};
    } else {
      input.files.push_back(Digest(name, size));
    }
    return input;
  };
  Accepted(boost_file("boost.toml", 64 * 1024), "boost.toml of 64 KB");
  Refused(boost_file("boost.toml", 64 * 1024 + 1), "“boost.toml” is larger than 64 KB", "boost.toml over");
  for (const char* css : {"style.css", "zap.css"}) {
    Accepted(boost_file(css, 256 * 1024), "CSS of 256 KB");
    Refused(boost_file(css, 256 * 1024 + 1), "is larger than 256 KB", "CSS over");
  }
  Accepted(boost_file("script.js", 512 * 1024), "script.js of 512 KB");
  Refused(boost_file("script.js", 512 * 1024 + 1), "“script.js” is larger than 512 KB", "script.js over");
  cfg::CodeItemInput script = Script();
  script.files = {Digest("ci-status", 20 * mb)};
  Accepted(script, "a script of 20 MB");
  script.files = {Digest("ci-status", 20 * mb + 1)};
  Refused(script, "is larger than 20 MB", "a script over");

  const std::vector<std::pair<std::string, std::function<std::vector<std::string>&(cfg::CodeItemInput&)>>> lists = {
      {"chrome", [](cfg::CodeItemInput& i) -> std::vector<std::string>& { return i.permissions.chrome; }},
      {"hosts", [](cfg::CodeItemInput& i) -> std::vector<std::string>& { return i.permissions.hosts; }},
      {"crescent", [](cfg::CodeItemInput& i) -> std::vector<std::string>& { return i.permissions.crescent; }},
      {"optional", [](cfg::CodeItemInput& i) -> std::vector<std::string>& { return i.permissions.optional; }},
      {"optional_chrome", [](cfg::CodeItemInput& i) -> std::vector<std::string>& { return i.permissions.optional_chrome; }},
      {"optional_hosts", [](cfg::CodeItemInput& i) -> std::vector<std::string>& { return i.permissions.optional_hosts; }},
      {"history_hosts", [](cfg::CodeItemInput& i) -> std::vector<std::string>& { return i.permissions.history_hosts; }},
  };
  for (const auto& [name, list] : lists) {
    cfg::CodeItemInput input = Mod();
    for (int i = 0; i < 500; ++i) list(input).push_back(Entry(name, "p" + std::to_string(i)));
    Accepted(input, "500 of " + name);
    list(input).push_back(Entry(name, "p500"));
    Refused(input, "“" + name + "” has more than 500 entries", "501 of " + name);
    const std::string start = Entry(name, "a").substr(0, Entry(name, "a").size() - 1);  // a pattern without its *
    const std::string pad = start == "a" ? "" : start;
    list(input) = {pad + std::string(512 - pad.size(), 'p')};
    Accepted(input, "an entry of 512 bytes in " + name);
    list(input) = {pad + std::string(513 - pad.size(), 'p')};
    Refused(input, "has an entry longer than 512 bytes", "an entry of 513 bytes in " + name);
    for (const std::string& bad : {std::string(), std::string("a\nb"), std::string("a\xE2\x80\xAE"), std::string("\xFF"), std::string("a\0", 2)}) {
      list(input) = {bad};
      Refused(input, "“" + name + "” has an", "the entry " + cfg::PrintableCodeText(bad) + " in " + name);
    }
  }
}

// ---- Match and permissions per kind ----

void MatchAndPermissions() {
  for (cfg::CodeItemInput input : {Mod(), Script(), Hook("post-update", "post-update")}) {
    input.match.emplace();
    input.match->sites = {"a.com"};
    Refused(input, "only a boost says which sites it runs on", "a match on another kind");
  }
  cfg::CodeItemInput boost = Boost();
  cfg::CodeItemInput unmatched;  // never had a match
  unmatched.kind = cfg::CodeKind::kBoost;
  unmatched.id = boost.id;
  unmatched.files = boost.files;
  Refused(unmatched, "does not say which sites it runs on", "a boost without a match");
  boost = Boost();
  boost.match->sites = {};
  Refused(boost, "the boost names no site", "a boost without a site");
  for (const auto list : {&cfg::BoostMatch::sites, &cfg::BoostMatch::paths, &cfg::BoostMatch::exclude}) {
    boost = Boost();
    (*boost.match).*list = {"a\nb"};
    Refused(boost, "has an entry with a control or invisible character", "a bad entry of a match list");
    (*boost.match).*list = std::vector<std::string>(501, "a");
    Refused(boost, "has more than 500 entries", "a long match list");
  }
  const std::vector<std::pair<std::string cfg::BoostMatch::*, std::vector<std::string>>> words = {
      {&cfg::BoostMatch::frames, {"top", "all"}},
      {&cfg::BoostMatch::world, {"isolated", "main"}},
      {&cfg::BoostMatch::run_at, {"start", "end", "idle"}},
  };
  for (const auto& [member, allowed] : words) {
    for (const std::string& word : allowed) {
      boost = Boost();
      (*boost.match).*member = word;
      Accepted(boost, "the word " + word);
    }
    for (const char* word : {"", "Top", "other", "document_idle"}) {
      boost = Boost();
      (*boost.match).*member = word;
      Refused(boost, "cannot be “" + std::string(word) + "”", "the word " + std::string(word));
    }
  }

  // Which lists each kind has.
  struct Holds {
    cfg::CodeItemInput input;
    bool mod_lists, crescent, secrets;
  };
  for (const Holds& holds : {Holds{Mod(), true, true, false}, Holds{Boost(), false, true, false}, Holds{Script(), false, false, true},
                             Holds{Hook("post-update", "post-update"), false, false, true}}) {
    const std::string kind(cfg::CodeKindName(holds.input.kind));
    const auto check = [&](std::vector<std::string> cfg::CodePermissions::*list, bool allowed, const std::string& name) {
      cfg::CodeItemInput input = holds.input;
      input.permissions.*list = {Entry(list, "x")};
      if (allowed) {
        Accepted(input, kind + " with " + name);
      } else {
        Refused(input, "a " + kind + " has no “" + name + "” permissions", kind + " with " + name);
      }
    };
    check(&cfg::CodePermissions::chrome, holds.mod_lists, "chrome");
    check(&cfg::CodePermissions::hosts, holds.mod_lists, "hosts");
    check(&cfg::CodePermissions::optional, holds.mod_lists, "optional");
    check(&cfg::CodePermissions::optional_chrome, holds.mod_lists, "optional_chrome");
    check(&cfg::CodePermissions::optional_hosts, holds.mod_lists, "optional_hosts");
    check(&cfg::CodePermissions::history_hosts, holds.mod_lists, "history_hosts");
    check(&cfg::CodePermissions::crescent, holds.crescent, "crescent");
    check(&cfg::CodePermissions::secrets, holds.secrets, "secrets");
  }
}

// ---- A new hash for every change ----

void Hashes() {
  const cfg::CodeItemInput mod = Mod({File("a.js", "1")});
  const std::string base = Hash(mod);
  Check(base.size() == 64, "a hash is 64 hex digits");
  Equal(Hash(mod), base, "the same input, the same hash");
  cfg::CodeItemInput changed = mod;
  std::reverse(changed.files.begin(), changed.files.end());
  Equal(Hash(changed), base, "the order the caller lists files in does not matter");
  changed = mod;
  changed.files[1] = Digest("a.js", 1);
  changed.files[1].sha256 = cfg::Sha256Hex("1");
  Equal(Hash(changed), base, "a file by digest or by bytes");
  changed.files[1] = File("a.js", "1");
  changed.files[1].sha256 = "junk";
  changed.files[1].size = 999;
  Equal(Hash(changed), base, "bytes win over a digest and a size given with them");

  std::vector<std::string> seen = {base};
  const auto differs = [&](const cfg::CodeItemInput& input, const std::string& what) {
    const std::string hash = Hash(input);
    Check(std::find(seen.begin(), seen.end(), hash) == seen.end(), what + " gives a new hash");
    seen.push_back(hash);
  };
  changed = mod;
  changed.files[1] = File("a.js", "2");
  differs(changed, "one byte of a file");
  changed.files[1] = File("a.js", "11");
  differs(changed, "one byte more");
  changed = mod;
  changed.files[1].exec = true;
  differs(changed, "an exec bit");
  changed = mod;
  changed.files[1].path = "b.js";
  differs(changed, "a file's name");
  changed = mod;
  changed.files.push_back(File("c.js", ""));
  differs(changed, "one more empty file");
  changed = mod;
  changed.id = "alex.pomodorp";
  differs(changed, "the id");
  for (const auto list : {&cfg::CodePermissions::chrome, &cfg::CodePermissions::hosts, &cfg::CodePermissions::crescent, &cfg::CodePermissions::optional,
                          &cfg::CodePermissions::optional_chrome, &cfg::CodePermissions::optional_hosts, &cfg::CodePermissions::history_hosts}) {
    changed = mod;
    changed.permissions.*list = {Entry(list, "x")};
    differs(changed, "a permission");
    const std::string one = Hash(changed);
    changed.permissions.*list = {Entry(list, "x"), Entry(list, "x")};
    Equal(Hash(changed), one, "a permission named twice");
  }
  changed = mod;
  changed.permissions.crescent = {"b", "a"};
  const std::string ordered = Hash(changed);
  changed.permissions.crescent = {"a", "b"};
  Equal(Hash(changed), ordered, "the order of permissions does not matter");

  const cfg::CodeItemInput boost = Boost();
  seen = {Hash(boost)};
  const auto match = [&](const std::function<void(cfg::BoostMatch&)>& edit, const std::string& what) {
    cfg::CodeItemInput input = boost;
    edit(*input.match);
    differs(input, what);
  };
  match([](cfg::BoostMatch& m) { m.sites = {"mail.google.co"}; }, "a site");
  match([](cfg::BoostMatch& m) { m.sites.push_back("a.com"); }, "one more site");
  match([](cfg::BoostMatch& m) { m.paths = {"/a"}; }, "a path");
  match([](cfg::BoostMatch& m) { m.exclude = {"/a"}; }, "an excluded path");
  match([](cfg::BoostMatch& m) { m.http = true; }, "http");
  match([](cfg::BoostMatch& m) { m.frames = "all"; }, "frames");
  match([](cfg::BoostMatch& m) { m.world = "main"; }, "world");
  match([](cfg::BoostMatch& m) { m.run_at = "end"; }, "run_at");
  cfg::CodeItemInput two_sites = boost;
  two_sites.match->sites = {"b.com", "a.com"};
  const std::string both = Hash(two_sites);
  two_sites.match->sites = {"a.com", "b.com", "a.com"};
  Equal(Hash(two_sites), both, "sites are a set");
  cfg::CodeItemInput script_secret = Script();
  seen = {Hash(script_secret)};
  script_secret.permissions.secrets = {"TOKEN"};
  differs(script_secret, "a secret");
}

// ---- Reading a manifest back ----

void Parsing() {
  cfg::CodeItemInput input = Mod({File("a.js", "1")});
  input.permissions.crescent = {"tabs.read", "spaces.read"};
  const std::string good = cfg::CodeItemManifest(Item(input));
  Check(cfg::ParseCodeItem(good).item.has_value(), "the manifest reads back");

  const auto refused = [](const std::string& text, const std::string& words, const std::string& what) {
    const cfg::CodeItemResult result = cfg::ParseCodeItem(text);
    Check(!result.item && !result.problems.empty() && result.problems[0].message.find(words) != std::string::npos,
          what + " is refused with \"" + words + "\", got: " + Messages(result));
  };
  const auto edited = [&](const std::string& from, const std::string& to) {
    std::string text = good;
    const size_t at = text.find(from);
    Check(at != std::string::npos, "the edit finds " + from);
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
  };
  const std::string canonical = "not in canonical form";
  refused(good + " ", canonical, "a space after");
  refused(" " + good, canonical, "a space before");
  refused(good + "\n", canonical, "a newline after");
  refused(edited("{\"files\"", "{/*x*/\"files\""), canonical, "a comment");
  refused(edited("\"v\":1}", "\"v\":1,}"), canonical, "a trailing comma");
  refused(edited("\"v\":1}", "\"v\":1,\"w\":1}"), canonical, "a member too many");
  refused(edited("[\"spaces.read\",\"tabs.read\"]", "[\"tabs.read\",\"spaces.read\"]"), canonical, "a list out of order");
  refused(edited("[\"spaces.read\",\"tabs.read\"]", "[\"spaces.read\",\"spaces.read\",\"tabs.read\"]"), canonical, "a repeat");
  refused(edited("\"id\":\"alex.pomodoro\"", "\"id\":\"\\u0061lex.pomodoro\""), canonical, "an escape that need not be");
  refused(edited("\"match\":null,", ""), canonical, "no match member");
  refused(edited("\"v\":1}", "\"v\":2}"), "a version this Crescent does not know", "version 2");
  refused(edited("\"v\":1}", "\"v\":\"1\"}"), "\"v\" is missing", "a version that is text");
  refused(edited("\"kind\":\"mod\"", "\"kind\":\"theme\""), "not a kind", "another kind");
  refused(edited("\"id\":\"alex.pomodoro\"", "\"id\":1"), "\"id\" is missing", "an id that is a number");
  refused(edited("\"id\":\"alex.pomodoro\"", "\"id\":\"ALEX.p\""), "is not a mod id", "a bad id");
  refused(edited("\"exec\":false", "\"exec\":0"), "a file lacks a member", "exec as a number");
  refused(edited("\"bytes\":1,", "\"bytes\":-1,"), "a file lacks a member", "a negative size");
  refused(edited("\"bytes\":1,", "\"bytes\":1.5,"), "a file lacks a member", "a size with a fraction");
  refused(edited("\"bytes\":1,", ""), "a file lacks a member", "no size");
  refused(edited("\"files\":[", "\"files\":[1,"), "a file is not an object", "a file that is a number");
  refused(edited("\"match\":null", "\"match\":1"), "\"match\" is not an object", "a match that is a number");
  refused(edited("\"match\":null", "\"match\":{}"), "\"match\" lacks a list", "an empty match");
  refused(edited("\"permissions\":{", "\"permissions\":1,\"q\":{"), "\"permissions\" is not an object", "permissions that are a number");
  refused(edited("\"crescent\":[", "\"crescent\":[1,"), "a permission list is not a list of text", "a permission that is a number");
  refused(edited("\"path\":\"a.js\"", "\"path\":\"../a.js\""), "goes up with ..", "a manifest with a path out of the item");
  refused(edited("\"path\":\"a.js\"", "\"path\":\"Manifest.json\""), "differs only by case", "a manifest with a case collision");
  refused(edited("\"crescent\":[", "\"secrets\":[\"x\"],\"crescent\":["), "has no “secrets” permissions", "a mod that names secrets");
  refused("", "cannot be read", "nothing");
  refused("null", "cannot be read", "null");
  refused("[]", "cannot be read", "a list");
  refused("{}", "\"v\" is missing", "an empty object");
  refused("{\"v\":1,\"v\":1}", "cannot be read", "a key twice");
  refused(std::string(100000, '['), "cannot be read", "a hundred thousand brackets");
  refused(std::string(cfg::kMaxCodeManifestBytes + 1, ' '), "cannot be read", "a manifest over the limit");
  refused("{\"files\":[" + std::string(2001 * 3 - 1, ' ') + "],\"id\":\"a.b\",\"kind\":\"mod\",\"permissions\":{},\"v\":1}", "no files", "an empty list of files");
  std::string too_many = "{\"files\":[{}";
  for (int i = 0; i < 2000; ++i) too_many += ",{}";
  refused(too_many + "],\"id\":\"a.b\",\"kind\":\"mod\",\"permissions\":{},\"v\":1}", "it lists too many files", "2,001 files");
  refused(cfg::CodeItemManifest(Item(Boost())).substr(1), "cannot be read", "a cut manifest");
  std::string no_http = cfg::CodeItemManifest(Item(Boost()));
  no_http.replace(no_http.find("\"http\":false,"), 13, "");
  refused(no_http, "\"match\" lacks \"http\"", "a match without http");

  // A mod's content scripts.
  cfg::CodeItemInput scripted = Mod({File("a.js", "1")});
  scripted.permissions.content_scripts = {Content({"https://a.com/*"})};
  const std::string with_script = cfg::CodeItemManifest(Item(scripted));
  Check(cfg::ParseCodeItem(with_script).item.has_value(), "a manifest with a content script reads back");
  const auto script_edit = [&](const std::string& from, const std::string& to) {
    std::string text = with_script;
    const size_t at = text.find(from);
    Check(at != std::string::npos, "the edit finds " + from);
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
  };
  refused(script_edit("\"content_scripts\":[", "\"content_scripts\":1,\"q\":["), "\"content_scripts\" is not a list", "content scripts that are not a list");
  refused(script_edit("\"content_scripts\":[{", "\"content_scripts\":[1,{"), "a content script is not an object", "a declaration that is a number");
  refused(script_edit("\"all_frames\":false,", ""), "a content script lacks a flag", "no all_frames");
  refused(script_edit("\"all_frames\":false", "\"all_frames\":0"), "a content script lacks a flag", "all_frames as a number");
  refused(script_edit("\"match_about_blank\":false,", ""), "a content script lacks a flag", "no match_about_blank");
  refused(script_edit("\"match_about_blank\":false,", "\"match_about_blank\":false,\"match_origin_as_fallback\":0,"), "a content script has a flag that is not true or false",
          "match_origin_as_fallback as a number");
  Check(cfg::ParseCodeItem(script_edit("\"match_about_blank\":false,", "\"match_about_blank\":false,\"match_origin_as_fallback\":false,")).item.has_value(), "a written false reads back");
  refused(script_edit(",\"world\":\"isolated\"", ""), "a content script lacks a word", "no world");
  refused(script_edit("\"run_at\":\"idle\"", "\"run_at\":1"), "a content script lacks a word", "run_at as a number");
  refused(script_edit("\"world\":\"isolated\"", "\"world\":\"page\""), "“world” cannot be “page”", "a world that is none");
  refused(script_edit("\"exclude_matches\":[],", ""), "a content script lacks a list", "no exclude_matches");
  refused(script_edit("\"include_globs\":[],", ""), "a content script lacks a list", "no include_globs");
  refused(script_edit("\"exclude_globs\":[],", ""), "a content script lacks a list", "no exclude_globs");
  refused(script_edit("\"exclude_globs\":[],", "\"exclude_globs\":[1],"), "a content script lacks a list", "an exclude_globs that is not text");
  refused(script_edit("\"matches\":[\"https://a.com/*\"]", "\"matches\":[]"), "names no pattern", "no pattern");
  std::string many = "{\"files\":[{\"bytes\":1,\"exec\":false,\"path\":\"a.js\",\"sha256\":\"" + std::string(64, 'a') + "\"}],\"id\":\"a.b\",\"kind\":\"mod\",\"match\":null,\"permissions\":{\"content_scripts\":[{}";
  for (int i = 0; i < 50; ++i) many += ",{}";
  refused(many + "]},\"v\":1}", "it lists too many content scripts", "51 declarations");

  // Larger than the parser's own default of 1 MiB: the largest items still read back.
  cfg::CodeItemInput large = Mod();
  for (int i = 0; i < 1999; ++i) large.files.push_back(Digest(std::string(200, 'd') + "/" + std::string(250, 'f') + std::to_string(i), 1));
  const std::string text = cfg::CodeItemManifest(Item(large));
  Check(text.size() > (1u << 20) && cfg::ParseCodeItem(text).item.has_value(), "a manifest of over 1 MiB reads back");

  cfg::CodeItem broken = Item(Mod());
  broken.id = "\xFF";
  Equal(cfg::CodeItemManifest(broken), "", "an item canonical JSON cannot hold has no manifest");
  Equal(cfg::CodeItemHash(broken), "", "and no hash");
}

// ---- What changed ----

std::string Files(const cfg::CodeChange& change) {
  std::string out;
  for (const cfg::CodeFileDelta& delta : change.files) {
    out += delta.change == Change::kAdded ? "+" : delta.change == Change::kRemoved ? "-" : "~";
    out += delta.path + " " + std::to_string(delta.old_bytes) + ">" + std::to_string(delta.new_bytes) + (delta.contents ? " c" : "") +
           (delta.old_exec ? " was" : "") + (delta.new_exec ? " is" : "") + "; ";
  }
  return out;
}

void Comparing() {
  const cfg::CodeItem first = Item(Mod({File("a.js", "1", true), File("keep", "k"), File("old.js", "old", true), File("mode", "m")}));
  cfg::CodeChange change = cfg::CompareCodeItems(nullptr, first);
  Check(change.first && !change.same && change.gained == cfg::CodePermissions() && !change.permissions_grew, "a first version");
  Equal(Files(change), "+a.js 0>1 c is; +keep 0>1 c; +manifest.json 0>2 c; +mode 0>1 c; +old.js 0>3 c is; ", "a first version's files are all new");

  change = cfg::CompareCodeItems(&first, first);
  Check(!change.first && change.same && change.files.empty() && !change.permissions_grew, "the same item");

  const cfg::CodeItem next = Item(Mod({File("a.js", "22", true), File("keep", "k"), File("mode", "m", true), File("new.js", "new")}));
  change = cfg::CompareCodeItems(&first, next);
  Check(!change.first && !change.same, "another item");
  Equal(Files(change), "~a.js 1>2 c was is; ~mode 1>1 is; +new.js 0>3 c; -old.js 3>0 c was; ", "added, removed and changed files");
  const cfg::CodeItem off = Item(Mod({File("a.js", "1"), File("keep", "j"), File("old.js", "old", true), File("mode", "m")}));
  Equal(Files(cfg::CompareCodeItems(&first, off)), "~a.js 1>1 was; ~keep 1>1 c; ", "an exec bit taken away, and a change that keeps the size");

  cfg::CodeItemInput other = Mod();
  other.id = "alex.other";
  Check(cfg::CompareCodeItems(&first, Item(other)).first, "another id has nothing to compare with");
  const cfg::CodeItem boost = Item(Boost());
  Check(cfg::CompareCodeItems(&first, boost).first && cfg::CompareCodeItems(&boost, first).first, "nor does another kind");
  cfg::CodeItemInput renamed = Boost();
  renamed.id = "alex.pomodoro";
  const cfg::CodeItem twin = Item(renamed);
  Check(cfg::CompareCodeItems(&first, twin).first, "the same id in another kind");

  // Each list gained and lost, and which of them count as the set growing.
  const std::vector<std::vector<std::string> cfg::CodePermissions::*> lists = {
      &cfg::CodePermissions::chrome,          &cfg::CodePermissions::hosts,
      &cfg::CodePermissions::crescent,        &cfg::CodePermissions::history_hosts, &cfg::CodePermissions::optional,
      &cfg::CodePermissions::optional_chrome, &cfg::CodePermissions::optional_hosts,
  };
  for (const auto list : lists) {
    cfg::CodeItemInput before = Mod();
    before.permissions.*list = {Entry(list, "a"), Entry(list, "b")};
    cfg::CodeItemInput after = Mod();
    after.permissions.*list = {Entry(list, "b"), Entry(list, "c")};
    const cfg::CodeItem a = Item(before), b = Item(after);
    change = cfg::CompareCodeItems(&a, b);
    Equal(change.gained.*list, {Entry(list, "c")}, "gained");
    Equal(change.lost.*list, {Entry(list, "a")}, "lost");
    Check(change.permissions_grew, "a new declaration, required or optional, is growth");
    after.permissions.*list = {Entry(list, "a")};
    Check(!cfg::CompareCodeItems(&a, Item(after)).permissions_grew, "a smaller set did not grow");
  }
  cfg::CodeItemInput secret = Script();
  const cfg::CodeItem bare = Item(secret);
  secret.permissions.secrets = {"TOKEN"};
  change = cfg::CompareCodeItems(&bare, Item(secret));
  Check(change.permissions_grew && change.gained.secrets == std::vector<std::string>{"TOKEN"}, "a new secret");

  // A boost's sites and the sentences about the rest of its match.
  cfg::CodeItemInput before = Boost();
  before.match->sites = {"a.com", "b.com"};
  const cfg::CodeItem plain = Item(before);
  cfg::CodeItemInput after = before;
  after.match->sites = {"b.com", "c.com"};
  change = cfg::CompareCodeItems(&plain, Item(after));
  Equal(change.match_added.sites, {"c.com"}, "a site added");
  Equal(change.match_removed.sites, {"a.com"}, "a site removed");
  Equal(change.match_changes, {}, "sites are not sentences");
  Check(change.permissions_grew, "a new site is more reach");

  const auto sentences = [&](const cfg::CodeItem& from, const std::function<void(cfg::BoostMatch&)>& edit) {
    cfg::CodeItemInput input;
    input = before;
    input.match = *from.match;
    edit(*input.match);
    return cfg::CompareCodeItems(&from, Item(input)).match_changes;
  };
  Equal(sentences(plain, [](cfg::BoostMatch& m) { m.paths = {"/a/*", "/b"}; }), {"Now works only on paths matching /a/* and /b"}, "paths given");
  Equal(sentences(plain, [](cfg::BoostMatch& m) { m.paths = {"/1", "/2", "/3", "/4", "/5", "/6", "/7"}; }),
        {"Now works only on paths matching /1, /2, /3, /4, /5, /6 and /7"}, "every path given is named");
  cfg::CodeItemInput scoped = before;
  scoped.match->paths = {"/a", "/b"};
  scoped.match->exclude = {"/x"};
  const cfg::CodeItem narrow = Item(scoped);
  Equal(sentences(narrow, [](cfg::BoostMatch& m) { m.paths = {}; }),
        {"Now works on every page of its sites", "No longer lists path pattern /a", "No longer lists path pattern /b"}, "paths taken away");
  Equal(sentences(narrow, [](cfg::BoostMatch& m) { m.paths = {"/b", "/c"}; }), {"Now also matches pattern /c", "No longer lists path pattern /a"}, "paths changed");
  Equal(sentences(narrow, [](cfg::BoostMatch& m) { m.exclude = {"/y"}; }), {"Now also excludes pattern /y", "No longer lists excluded pattern /x"}, "excluded paths");
  Equal(sentences(plain, [](cfg::BoostMatch& m) { m.frames = "all"; }), {"Now works in every frame of a page"}, "frames");
  Equal(sentences(plain, [](cfg::BoostMatch& m) { m.world = "main"; }), {"Now runs in the page's own JavaScript world"}, "world");
  Equal(sentences(plain, [](cfg::BoostMatch& m) { m.run_at = "start"; }), {"Its script now runs as a page starts to load"}, "run at start");
  Equal(sentences(plain, [](cfg::BoostMatch& m) { m.run_at = "end"; }), {"Its script now runs as soon as a page's content is read"}, "run at end");
  Equal(sentences(plain, [](cfg::BoostMatch& m) { m.http = true; }), {"Now works on http pages too, which are not encrypted"}, "http on");
  cfg::CodeItemInput wide = before;
  wide.match->frames = "all";
  wide.match->world = "main";
  wide.match->run_at = "start";
  wide.match->http = true;
  Equal(sentences(Item(wide), [](cfg::BoostMatch& m) { m = cfg::BoostMatch{m.sites, {}, {}, false, "top", "isolated", "idle"}; }),
        {"Now works only in a page's top frame", "Now runs in a JavaScript world of its own", "Its script now runs after a page has loaded",
         "No longer works on http pages"},
        "each word back");

  const auto grew = [](const cfg::CodeItemInput& from, const std::function<void(cfg::CodeItemInput&)>& edit) {
    cfg::CodeItemInput to = from;
    edit(to);
    const cfg::CodeItem a = Item(from), b = Item(to);
    return cfg::CompareCodeItems(&a, b).permissions_grew;
  };
  using In = cfg::CodeItemInput;
  Check(grew(scoped, [](In& i) { i.match->sites.push_back("z.com"); }), "a site more");
  Check(!grew(scoped, [](In& i) { i.match->sites = {"a.com"}; }), "a site fewer");
  Check(grew(scoped, [](In& i) { i.match->paths.push_back("/c"); }), "a path pattern more");
  Check(grew(scoped, [](In& i) { i.match->paths = {}; }), "no path limit any more");
  Check(!grew(scoped, [](In& i) { i.match->paths = {"/a"}; }), "a path pattern fewer");
  Check(!grew(before, [](In& i) { i.match->paths = {"/a"}; }), "a path limit where there was none");
  Check(grew(scoped, [](In& i) { i.match->exclude = {}; }), "an exclusion taken away");
  Check(!grew(scoped, [](In& i) { i.match->exclude.push_back("/y"); }), "an exclusion more");
  Check(grew(before, [](In& i) { i.match->frames = "all"; }) && !grew(wide, [](In& i) { i.match->frames = "top"; }), "every frame");
  Check(grew(before, [](In& i) { i.match->world = "main"; }) && !grew(wide, [](In& i) { i.match->world = "isolated"; }), "the page's world");
  Check(grew(before, [](In& i) { i.match->run_at = "start"; }) && !grew(wide, [](In& i) { i.match->run_at = "idle"; }) &&
            grew(before, [](In& i) { i.match->run_at = "end"; }) && !grew(wide, [](In& i) { i.match->run_at = "end"; }),
        "an earlier start");
  cfg::CodeItemInput at_end = before;
  at_end.match->run_at = "end";
  Check(grew(at_end, [](In& i) { i.match->run_at = "start"; }) && !grew(at_end, [](In& i) { i.match->run_at = "idle"; }) &&
            !grew(at_end, [](In& i) { i.match->run_at = "end"; }),
        "start comes before end, and end before idle");
  Check(grew(before, [](In& i) { i.match->http = true; }) && !grew(wide, [](In& i) { i.match->http = false; }), "http");
  Check(grew(Boost({File("style.css")}), [](In& i) { i.files.push_back(File("script.js")); }), "a script where there was none");
  Check(!grew(Boost(), [](In& i) { i.files.push_back(File("style.css")); }) && !grew(Boost(), [](In& i) { i.files[0] = File("script.js", "other"); }),
        "a stylesheet or an edit is not");
  for (const In& input : {Script(), Hook("post-update", "post-update")}) {
    In quiet = input;
    quiet.files[0].exec = false;
    Check(grew(quiet, [](In& i) { i.files[0].exec = true; }) && !grew(input, [](In& i) { i.files[0].exec = false; }), "a program that may now be run");
  }
  Check(!grew(Mod({File("a.js")}), [](In& i) { i.files.back().exec = true; }), "a mod's files are never run as programs");
}

// ---- The prompt ----

std::vector<std::string> Lines(const std::vector<cfg::CodeAsk>& asks) {
  std::vector<std::string> out;
  for (const cfg::CodeAsk& ask : asks) out.push_back((ask.is_new ? "+ " : "") + std::string(ask.later ? "later: " : "") + ask.text);
  return out;
}

std::vector<std::string> FileLines(const std::vector<cfg::CodeFileLine>& files) {
  std::vector<std::string> out;
  for (const cfg::CodeFileLine& file : files) out.push_back(file.path + ": " + file.note);
  return out;
}

// ---- A widening is always seen ----

bool Holds(const std::vector<std::string>& lines, const std::string& line) { return std::find(lines.begin(), lines.end(), line) != lines.end(); }

void Widening() {
  // A host permission for pages a content script already runs in is a grant of its own.
  cfg::CodeItemInput script = Mod();
  script.permissions.content_scripts = {Content({"https://example.com/reports/*"})};
  cfg::CodeItemInput granted = script;
  granted.permissions.hosts = {"https://example.com/reports/*"};
  const cfg::CodeItem matched = Item(script), hosted = Item(granted);
  Check(cfg::CodeItemHash(matched) != cfg::CodeItemHash(hosted) && cfg::CodePermissionsHash(matched) != cfg::CodePermissionsHash(hosted), "a grant changes the hashes");
  cfg::CodeChange change = cfg::CompareCodeItems(&matched, hosted);
  Check(change.permissions_grew, "a grant is growth");
  Equal(change.gained.hosts, {"https://example.com/reports/*"}, "as a host");
  Check(change.gained.content_scripts.empty(), "not as a content script");
  Equal(Lines(cfg::DescribeCodeItem(&matched, hosted).asks),
        {"+ Read and change your data on example.com (https://example.com/reports/*)", "Run its scripts inside pages on example.com (https://example.com/reports/*)"},
        "and by name");
  Equal(Lines(cfg::DescribeCodeItem(&hosted, matched).no_longer), {"No longer lists site permission https://example.com/reports/*"}, "and its end");
  Equal(Lines(cfg::DescribeCodeItem(&hosted, Item(Mod())).no_longer),
        {"No longer lists site permission https://example.com/reports/*", "No longer lists content script pattern https://example.com/reports/*"}, "both taken away");

  // An optional site beside a required one of the same host.
  cfg::CodeItemInput secure = Mod();
  secure.permissions.hosts = {"https://example.com/*"};
  cfg::CodeItemInput also_plain = secure;
  also_plain.permissions.optional_hosts = {"http://example.com/*"};
  const cfg::CodeItem required = Item(secure), both = Item(also_plain);
  Check(cfg::CompareCodeItems(&required, both).permissions_grew, "an optional site is growth");
  Equal(Lines(cfg::DescribeCodeItem(&required, both).asks),
        {"+ later: Read and change your data on example.com (http://example.com/*), may ask for later", "Read and change your data on example.com (https://example.com/*)"},
        "each with its pattern, the new one marked and first");
  Equal(Lines(cfg::DescribeCodeItem(&both, required).no_longer), {"later: No longer lists optional site permission http://example.com/*"}, "and its end");

  // What changed is never under a count.
  cfg::CodeItemInput history = Mod();
  history.permissions.crescent = {"history.visited"};
  history.permissions.history_hosts = {"a.com", "b.com", "c.com", "d.com", "e.com"};
  const cfg::CodeItem five = Item(history);
  history.permissions.history_hosts.push_back("f.com");
  Equal(Lines(cfg::DescribeCodeItem(&five, Item(history)).asks), {"+ See which pages on f.com, a.com, b.com, c.com, d.com and 1 more sites you have visited"},
        "a sixth history site is named");
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(history)).asks), {"See which pages on a.com, b.com, c.com, d.com, e.com and f.com you have visited"},
        "a first version names every one");
  history.permissions.history_hosts = {};
  const cfg::CodeItem open = Item(history);
  Check(cfg::CompareCodeItems(&five, open).permissions_grew, "no named site any more is growth");
  Equal(Lines(cfg::DescribeCodeItem(&five, open).asks), {"+ See which pages on a site you choose you have visited"}, "and marked");
  cfg::CodeItemInput unnamed = Mod();
  unnamed.permissions.history_hosts = {"a.com"};
  const cfg::CodeItem named = Item(unnamed);
  unnamed.permissions.history_hosts = {};
  Check(!cfg::CompareCodeItems(&named, Item(unnamed)).permissions_grew, "a site taken away with no permission is not");

  // A history permission this Crescent does not know names no site in its sentence, so the sites have their lines.
  cfg::CodeItemInput unknown = Mod();
  unknown.permissions.crescent = {"history.export"};
  unknown.permissions.history_hosts = {"a.com"};
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(unknown)).asks), {"Use “history.export”, which this Crescent does not know", "Ask about your history on a.com"},
        "the site is not lost");

  // Six exclusions taken away are six names.
  cfg::CodeItemInput excluding = Boost();
  excluding.match->exclude = {"/1", "/2", "/3", "/4", "/5", "/6"};
  const cfg::CodeItem six = Item(excluding);
  change = cfg::CompareCodeItems(&six, Item(Boost()));
  Equal(change.match_removed.exclude, {"/1", "/2", "/3", "/4", "/5", "/6"}, "every one in the change");
  Equal(change.match_changes.size() == 6 ? change.match_changes[5] : std::string(), "No longer lists excluded pattern /6", "and in the sentences");
  cfg::CodeItemInput pathed = Boost();
  pathed.match->paths = {"/a"};
  const cfg::CodeItem one_path = Item(pathed);
  pathed.match->paths = {"/a", "/b1", "/b2", "/b3", "/b4", "/b5", "/b6"};
  change = cfg::CompareCodeItems(&one_path, Item(pathed));
  Equal(change.match_added.paths, {"/b1", "/b2", "/b3", "/b4", "/b5", "/b6"}, "added paths in the change");
  Check(change.match_changes.size() == 6 && change.match_changes[5] == "Now also matches pattern /b6", "and in the sentences");

  // Sites a boost gains are named ahead of the ones it had.
  cfg::CodeItemInput sites = Boost();
  sites.match->sites = {"a.com", "b.com", "c.com", "d.com"};
  const cfg::CodeItem four = Item(sites);
  sites.match->sites.push_back("z.com");
  Equal(cfg::DescribeCodeItem(&four, Item(sites)).runs_inside, "Runs inside pages on z.com, a.com, b.com and 2 more sites while you are signed in there",
        "the new site first");

  // Names are told apart however far in they differ.
  // (A host permission's path is not read, so the grants differ far into the host name.)
  const std::string long_host = std::string(60, 'w') + "." + std::string(60, 'x') + "." + std::string(60, 'y') + "." + std::string(60, 'z') + ".";
  const std::string long_a = "https://" + long_host + "a.com/*", long_b = "https://" + long_host + "b.com/*";
  cfg::CodeItemInput lengthy = Mod();
  lengthy.permissions.hosts = {long_a};
  const cfg::CodeItem first_long = Item(lengthy);
  lengthy.permissions.hosts = {long_b};
  lengthy.permissions.crescent = {long_b};
  lengthy.permissions.chrome = {long_b};
  const cfg::CodePrompt prompt = cfg::DescribeCodeItem(&first_long, Item(lengthy));
  Equal(Lines(prompt.asks),
        {"+ Use “" + long_b + "”, which this Crescent does not know", "+ Read and change your data on " + long_host + "b.com (" + long_b + ")",
         "+ Browser permission: " + long_b},
        "nothing is cut");
  Equal(Lines(prompt.no_longer), {"No longer lists site permission " + long_a}, "nor here");
  cfg::CodeItemInput secret = Script();
  secret.permissions.secrets = {long_b};
  Check(Holds(Lines(cfg::DescribeCodeItem(nullptr, Item(secret)).asks), "Use your secret “" + long_b + "”"), "nor a secret's name");

  // What lets a mod use chrome.crescent at all is said when a later version adds it.
  cfg::CodeItemInput api = Mod();
  const cfg::CodeItem without = Item(api);
  api.permissions.chrome = {"crescent"};
  Equal(Lines(cfg::DescribeCodeItem(&without, Item(api)).asks), {"+ Use Crescent's API for mods"}, "added");
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(api)).asks), {}, "not in a first version");
  const cfg::CodeItem with = Item(api);
  Equal(Lines(cfg::DescribeCodeItem(&with, with).asks), {}, "nor when it stays");

  // A boost whose script now starts before the page's own.
  cfg::CodeItemInput early = Boost();
  early.match->run_at = "start";
  const cfg::CodeItem plain = Item(Boost());
  Check(Holds(Lines(cfg::DescribeCodeItem(&plain, Item(early)).asks), "+ Run its script before the page's own scripts"), "an early start is a line");
}

void Prompt() {
  // The design's example: a later version of a mod that now asks about history.
  cfg::CodeItemInput before = Mod({File("worker.js", "1")});
  before.permissions.chrome = {"crescent", "sidePanel", "storage"};
  before.permissions.crescent = {"widgets", "spaces.switch", "spaces.read"};
  const cfg::CodeItem approved = Item(before);
  cfg::CodeItemInput after = before;
  after.files = {File("manifest.json", std::string(1030, 'm')), File("worker.js", "1"), File("new.js", std::string(912, 'n'))};
  after.permissions.optional = {"history.visited"};
  const cfg::CodeItem next = Item(after);

  cfg::CodePrompt prompt = cfg::DescribeCodeItem(nullptr, approved);
  Equal(prompt.kind_text, "A mod", "the kind");
  Equal(prompt.size_text, "2 files, 3 bytes", "the size");
  Equal(prompt.runs_inside, "", "no sites");
  Equal(Lines(prompt.asks), {"See the names of your Spaces", "Switch between your Spaces", "Show a line in your sidebar", "Show a panel beside your page",
                             "Keep its own data"},
        "a first version asks, in the table's order, with nothing marked new");
  Equal(Lines(prompt.no_longer), {}, "and drops nothing");
  Equal(FileLines(prompt.files), {"manifest.json: 2 bytes", "worker.js: 1 byte"}, "a first version shows every file");
  Check(!prompt.files[0].change.has_value(), "without a change");
  Check(prompt.asks[0].kind == cfg::CodeAskKind::kCrescent && prompt.asks[0].name == "spaces.read" && prompt.asks[3].kind == cfg::CodeAskKind::kBrowser &&
            prompt.asks[3].name == "sidePanel",
        "each line says what it is about");

  prompt = cfg::DescribeCodeItem(&approved, next);
  Equal(Lines(prompt.asks),
        {"+ later: See which pages on a site you choose you have visited, may ask for later", "See the names of your Spaces", "Switch between your Spaces",
         "Show a line in your sidebar", "Show a panel beside your page", "Keep its own data"},
        "a new optional permission is marked, and comes first");
  Check(prompt.asks.size() == 6 && prompt.asks[0].is_new && prompt.asks[0].later, "and comes first");
  Equal(FileLines(prompt.files), {"manifest.json: changed, 2 bytes to 1.0 KB", "new.js: new file, 912 bytes"}, "a later version shows what changed");
  Check(prompt.files[0].change == Change::kChanged && prompt.files[1].change == Change::kAdded, "with the change");

  cfg::CodeItemInput less = before;
  less.files = {File("manifest.json", "{}"), File("worker.js", "1", true)};
  less.permissions.crescent = {"spaces.read"};
  less.permissions.chrome = {};
  prompt = cfg::DescribeCodeItem(&approved, Item(less));
  Equal(Lines(prompt.asks), {"See the names of your Spaces"}, "what stays");
  Equal(Lines(prompt.no_longer), {"Switch between your Spaces", "Show a line in your sidebar", "Show a panel beside your page", "Keep its own data"},
        "what is dropped");
  Equal(FileLines(prompt.files), {"worker.js: can now run as a program"}, "an exec bit alone");
  const cfg::CodeItem runs = Item(less);
  less.files = {File("manifest.json", "{}"), File("worker.js", "22")};
  Equal(FileLines(cfg::DescribeCodeItem(&runs, Item(less)).files), {"worker.js: changed, 1 byte to 2 bytes, can no longer run as a program"}, "both");
  less.files = {File("manifest.json", "{}"), File("z", "z", true)};
  Equal(FileLines(cfg::DescribeCodeItem(&runs, Item(less)).files), {"worker.js: removed", "z: new file, 1 byte, runs as a program"}, "removed and new");

  // What moved between required and optional was not agreed to that way.
  cfg::CodeItemInput optional = Mod();
  optional.permissions.optional = {"tabs.read"};
  optional.permissions.optional_chrome = {"tabs"};
  cfg::CodeItemInput required = Mod();
  required.permissions.crescent = {"tabs.read"};
  required.permissions.chrome = {"tabs"};
  const cfg::CodeItem as_optional = Item(optional), as_required = Item(required);
  Equal(Lines(cfg::DescribeCodeItem(&as_optional, as_required).asks), {"+ See which tabs are in which Space", "+ See the addresses, titles and icons of your open tabs, also while they load"}, "now required");
  Equal(Lines(cfg::DescribeCodeItem(&as_required, as_optional).asks),
        {"+ later: See which tabs are in which Space, may ask for later", "+ later: See the addresses, titles and icons of your open tabs, also while they load, may ask for later"}, "now optional");
  Equal(Lines(cfg::DescribeCodeItem(&as_required, as_optional).no_longer), {}, "nothing dropped");

  // Each declaration has its line.
  cfg::CodeItemInput twice = required;
  twice.permissions.optional = {"tabs.read"};
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(twice)).asks),
        {"See which tabs are in which Space", "See the addresses, titles and icons of your open tabs, also while they load", "later: See which tabs are in which Space, may ask for later"}, "both said");

  // Every permission of the table, with history hosts, and one this Crescent does not know.
  cfg::CodeItemInput all = Mod();
  for (const cfg::CrescentPermission& permission : cfg::kCrescentPermissions) all.permissions.crescent.push_back(std::string(permission.name));
  all.permissions.crescent.push_back("spaces.hide");
  all.permissions.history_hosts = {"youtube.com", "vimeo.com"};
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(all)).asks),
        {"See the names of your Spaces", "See which tabs are in which Space", "See your pins and Favorites, with their addresses", "See the names of your folders",
         "Open pages", "Pin tabs", "Switch between your Spaces", "Show a line in your sidebar", "Fill sections of your pages",
         "See which pages on vimeo.com and youtube.com you have visited", "See the pages on vimeo.com and youtube.com you have visited, with their titles",
         "Use “spaces.hide”, which this Crescent does not know"},
        "every permission's sentence");

  // Contents that change without changing size.
  const cfg::CodeItem first_text = Item(Mod({File("worker.js", "1")}));
  const cfg::CodeItem other_text = Item(Mod({File("worker.js", "2")}));
  Equal(FileLines(cfg::DescribeCodeItem(&first_text, other_text).files), {"worker.js: changed, 1 byte to 1 byte"}, "the same size, other bytes");

  // What was approved under another id is nothing that was approved.
  cfg::CodeItemInput elsewhere = before;
  elsewhere.id = "someone.else";
  elsewhere.permissions.crescent = {};
  const cfg::CodeItem unrelated = Item(elsewhere);
  prompt = cfg::DescribeCodeItem(&unrelated, approved);
  Equal(Lines(prompt.asks), Lines(cfg::DescribeCodeItem(nullptr, approved).asks), "another item's approval marks nothing new");
  Equal(FileLines(prompt.files), {"manifest.json: 2 bytes", "worker.js: 1 byte"}, "and every file is shown");
  Check(!prompt.files[0].change.has_value() && !prompt.files[1].change.has_value(), "without a change");

  // Searching history is a history permission of its own.
  cfg::CodeItemInput search = Mod();
  search.permissions.crescent = {"history.search"};
  search.permissions.history_hosts = {"a.com"};
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(search)).asks), {"See the pages on a.com you have visited, with their titles"}, "the sites are in its sentence");

  // History sites: a new one marks the sentence, a taken one has its own line.
  cfg::CodeItemInput history = Mod();
  history.permissions.optional = {"history.visited"};
  history.permissions.history_hosts = {"a.com", "b.com"};
  const cfg::CodeItem two_sites = Item(history);
  history.permissions.history_hosts = {"b.com", "c.com"};
  prompt = cfg::DescribeCodeItem(&two_sites, Item(history));
  Equal(Lines(prompt.asks), {"+ later: See which pages on c.com and b.com you have visited, may ask for later"}, "a new history site, first");
  Equal(Lines(prompt.no_longer), {"Ask about your history on a.com"}, "a history site taken away");
  history.permissions.history_hosts = {"a.com"};
  Equal(Lines(cfg::DescribeCodeItem(&two_sites, Item(history)).asks), {"later: See which pages on a.com you have visited, may ask for later"},
        "fewer history sites are not new");
  cfg::CodeItemInput gone = Mod();
  Equal(Lines(cfg::DescribeCodeItem(&two_sites, Item(gone)).no_longer), {"later: See which pages on a.com and b.com you have visited, may ask for later"},
        "the permission taken away says it once");
  cfg::CodeItemInput unasked = Mod();
  unasked.permissions.history_hosts = {"a.com"};
  const cfg::CodeItem named_only = Item(unasked);
  Equal(Lines(cfg::DescribeCodeItem(nullptr, named_only).asks), {"Ask about your history on a.com"}, "history sites without a history permission are shown");
  unasked.permissions.optional = {"history.visited"};
  prompt = cfg::DescribeCodeItem(&named_only, Item(unasked));
  Equal(Lines(prompt.asks), {"+ later: See which pages on a.com you have visited, may ask for later"}, "then the permission");
  Equal(Lines(prompt.no_longer), {}, "and its site is not dropped");
  unasked.permissions.optional = {};
  unasked.permissions.history_hosts = {};
  Equal(Lines(cfg::DescribeCodeItem(&named_only, Item(unasked)).no_longer), {"Ask about your history on a.com"}, "a site named alone and taken away");

  // Sites a mod can read and change.
  cfg::CodeItemInput hosts = Mod();
  hosts.permissions.hosts = {"*://*/*",        "<all_urls>",          "https://*/*",           "file:///*", "https://*.example.com/*",
                             "http://a.com/x", "https://a.com/*",     "https://localhost:8/*", "ftp://a.test:21/x"};
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(hosts)).asks),
        {"Read and change your data on every website (*://*/*)",
         "Read and change your data on every website, and files on this computer if file access is turned on for it (<all_urls>)",
         "Read and change files on this computer if file access is turned on for it (file:///*)", "Read and change your data on a.test:21 (ftp://a.test:21/x)",
         "Read and change your data on a.com (http://a.com/x)",
         "Read and change your data on example.com and its subdomains (https://*.example.com/*)", "Read and change your data on every website (https://*/*)",
         "Read and change your data on a.com (https://a.com/*)", "Read and change your data on localhost:8 (https://localhost:8/*)"},
        "every pattern, in full");
  cfg::CodeItemInput scripts = Mod();
  scripts.permissions.content_scripts = {Content({"<all_urls>", "file:///*", "https://a.com/*"})};
  const cfg::CodePrompt matched = cfg::DescribeCodeItem(nullptr, Item(scripts));
  Equal(Lines(matched.asks),
        {"Run its scripts inside pages on every website, and inside files on this computer if file access is turned on for it (<all_urls>)",
         "Run its scripts inside files on this computer if file access is turned on for it (file:///*)",
         "Run its scripts inside pages on a.com (https://a.com/*)"},
        "content scripts");
  Check(matched.asks[0].kind == cfg::CodeAskKind::kMatch && matched.asks[0].name == "<all_urls>", "a match says what it is");
  cfg::CodeItemInput narrow = Mod();
  narrow.permissions.hosts = {"https://a.com/x/*"};
  cfg::CodeItemInput widened = Mod();
  widened.permissions.hosts = {"https://a.com/*"};
  const cfg::CodeItem narrow_item = Item(narrow);
  prompt = cfg::DescribeCodeItem(&narrow_item, Item(widened));
  // Chromium reads a host permission as its whole host, whatever path is written.
  Equal(Lines(prompt.asks), {"Read and change your data on a.com (https://a.com/*)"}, "another path on the same host is the same grant");
  Equal(Lines(prompt.no_longer), {}, "and nothing is dropped");
  Check(!cfg::CompareCodeItems(&narrow_item, Item(widened)).permissions_grew, "which is not growth");
  // A second pattern of a host the mod had already: the one line is marked.
  cfg::CodeItemInput one_scheme = Mod();
  one_scheme.permissions.hosts = {"http://a.com/*"};
  cfg::CodeItemInput both_schemes = Mod();
  both_schemes.permissions.hosts = {"http://a.com/*", "https://a.com/*"};
  const cfg::CodeItem one_item = Item(one_scheme);
  Equal(Lines(cfg::DescribeCodeItem(&one_item, Item(both_schemes)).asks),
        {"+ Read and change your data on a.com (https://a.com/*)", "Read and change your data on a.com (http://a.com/*)"}, "a new scheme of an old host is marked, and first");
  cfg::CodeItemInput optional_hosts = Mod();
  optional_hosts.permissions.optional_hosts = {"https://b.com/*"};
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(optional_hosts)).asks), {"later: Read and change your data on b.com (https://b.com/*), may ask for later"},
        "an optional site");

  // A boost.
  cfg::CodeItemInput boost = Boost();
  prompt = cfg::DescribeCodeItem(nullptr, Item(boost));
  Equal(prompt.kind_text, "A SuperBoost", "a boost");
  Equal(prompt.runs_inside, "Runs inside pages on mail.google.com while you are signed in there", "where a script runs");
  Equal(Lines(prompt.asks), {"Work on pages of mail.google.com", "Run its script inside those pages, where you are signed in"}, "a boost's asks");
  cfg::CodeItemInput css = Boost({File("style.css")});
  const cfg::CodeItem css_item = Item(css);
  prompt = cfg::DescribeCodeItem(nullptr, css_item);
  Equal(prompt.runs_inside, "", "CSS runs no script");
  Equal(Lines(prompt.asks), {"Work on pages of mail.google.com"}, "CSS only");
  css.files.push_back(File("script.js"));
  prompt = cfg::DescribeCodeItem(&css_item, Item(css));
  Equal(Lines(prompt.asks), {"+ Run its script inside those pages, where you are signed in", "Work on pages of mail.google.com"}, "a script added, first");
  boost.match->sites = {"*.google.com", "a.com", "b.com", "c.com", "d.com"};
  boost.match->frames = "all";
  boost.match->world = "main";
  boost.match->http = true;
  boost.permissions.crescent = {"tabs.open"};
  const cfg::CodeItem wide = Item(boost);
  const cfg::CodeItem small = Item(Boost());
  prompt = cfg::DescribeCodeItem(&small, wide);
  Equal(prompt.runs_inside, "Runs inside pages on google.com and its subdomains, a.com, b.com, c.com and d.com while you are signed in there", "every new site");
  Equal(Lines(prompt.asks),
        {"+ Work on pages of google.com and its subdomains", "+ Work on pages of a.com", "+ Work on pages of b.com", "+ Work on pages of c.com",
         "+ Work on pages of d.com", "+ Work in every frame of those pages", "+ Run in the page's own JavaScript world",
         "+ Work on http pages too, which are not encrypted", "+ Open pages", "Run its script inside those pages, where you are signed in"},
        "a boost that widened");
  Equal(Lines(prompt.no_longer), {"No longer lists site mail.google.com"}, "the site it left");
  Equal(prompt.match_changes,
        {"Now works in every frame of a page", "Now runs in the page's own JavaScript world", "Now works on http pages too, which are not encrypted"},
        "and the sentences");

  // Scripts and hooks.
  prompt = cfg::DescribeCodeItem(nullptr, Item(Script()));
  Equal(prompt.kind_text, "A script", "a script");
  Equal(Lines(prompt.asks), {"Run on this computer as you, with your files and network"}, "a script's asks");
  Equal(FileLines(prompt.files), {"ci-status: 10 bytes, runs as a program"}, "a script's file");
  cfg::CodeItemInput secret = Script();
  secret.permissions.secrets = {"TOKEN"};
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(secret)).asks), {"Run on this computer as you, with your files and network", "Use your secret “TOKEN”"}, "a secret");
  prompt = cfg::DescribeCodeItem(nullptr, Item(Hook("download-finished.d.a", "download-finished.d/a")));
  Equal(prompt.kind_text, "A hook", "a hook");
  Equal(Lines(prompt.asks), {"Run on this computer as you, with your files and network, at every download-finished event"}, "a hook's asks");

  // The size text at its edges.
  const auto size = [](uint64_t bytes) {
    cfg::CodeItemInput input = Script();
    input.files = {Digest("ci-status", bytes)};
    return cfg::DescribeCodeItem(nullptr, Item(input)).size_text;
  };
  Equal(size(0), "1 file, 0 bytes", "nothing");
  Equal(size(1023), "1 file, 1023 bytes", "under a KB");
  Equal(size(1024), "1 file, 1.0 KB", "a KB");
  Equal(size(1075), "1 file, 1.0 KB", "rounded down");
  Equal(size(1076), "1 file, 1.1 KB", "rounded up");
  Equal(size(10188), "1 file, 9.9 KB", "under ten");
  Equal(size(10189), "1 file, 10 KB", "ten");
  Equal(size(14 * 1024), "1 file, 14 KB", "fourteen");
  Equal(size(1024 * 1024), "1 file, 1.0 MB", "a MB");
  Equal(size(20 * 1024 * 1024), "1 file, 20 MB", "twenty");
}

// ---- Input made to hurt ----

void Hostile() {
  cfg::CodeItemInput many = Mod();
  for (int i = 0; i < 200000; ++i) many.files.push_back(Digest("../" + std::to_string(i), 1));
  Refused(many, "the mod has 200001 files; the limit is 2000", "very many files: one problem, and none looked at");

  cfg::CodeItemInput huge = Mod();
  huge.permissions.crescent = std::vector<std::string>(200000, "tabs.read");
  Refused(huge, "has more than 500 entries", "a huge permission list");
  huge = Mod();
  huge.permissions.hosts = {std::string(5 * 1024 * 1024, 'h')};
  Refused(huge, "longer than 512 bytes", "one huge permission");
  cfg::CodeItemInput boost = Boost();
  boost.match->sites = std::vector<std::string>(200000, "a.com");
  Refused(boost, "has more than 500 entries", "a huge list of sites");

  const std::string endless = std::string(1 << 20, 'a') + "/\xE2\x80\xAE";
  cfg::CodeItemResult result = cfg::BuildCodeItem(Mod({File(endless)}));
  Check(!result.item && result.problems.size() == 1 && result.problems[0].message.size() < 400 && result.problems[0].path.size() < 300,
        "a very long path gives a short message: " + std::to_string(result.problems.size()));
  // Marks that have to be put in order, as many as a path holds.
  std::string marks = "a";
  for (int i = 0; i < 63; ++i) marks += "\xCC\x81\xCC\xA3";
  Refused(Mod({File(marks)}), "not in Unicode NFC", "a path of combining marks");

  cfg::CodeItemInput bad = Mod();
  for (int i = 0; i < 1999; ++i) bad.files.push_back(Digest(".h" + std::to_string(i), 1));
  result = cfg::BuildCodeItem(bad);
  Check(!result.item && result.problems.size() == cfg::kMaxCodeProblems && result.more_problems == 1999 - cfg::kMaxCodeProblems,
        "problems past the first 50 are counted: " + std::to_string(result.problems.size()) + " and " + std::to_string(result.more_problems));

  cfg::CodeItemInput deep = Mod();
  std::string folder;
  for (int i = 0; i < 250; ++i) folder += "a/";
  for (int i = 0; i < 1999; ++i) deep.files.push_back(Digest(folder + std::to_string(i), 1));
  Accepted(deep, "2,000 files 250 folders deep");

  Equal(cfg::PrintableCodeText("a\xE2\x80\xAE" "b\n\x7F"), "a\\u{202E}b\\u{A}\\u{7F}", "hidden characters are shown");
  // ExactCodeText: what somebody typed never looks like a mark.
  const std::string mark = "\xE2\x80\xAE";
  for (const auto& [text, want] : std::vector<std::pair<std::string, std::string>>{{mark, R"(\u{202E})"},
                                                                                   {R"(\u{202E})", R"(\\u{202E})"},
                                                                                   {"\\" + mark, R"(\\\u{202E})"},
                                                                                   {R"(\\u{202E})", R"(\\\\u{202E})"},
                                                                                   {"\xFF", R"(\xff)"},
                                                                                   {R"(\xff)", R"(\\xff)"},
                                                                                   {R"(\x41 \d \\ "\n" \u0041 \)", R"(\x41 \d \\ "\n" \u0041 \)"},
                                                                                   {"plain \xC3\xA9", "plain \xC3\xA9"}}) {
    Equal(cfg::ExactCodeText(text), want, "exactly " + want);
  }
  std::vector<std::string> texts = {""};
  std::map<std::string, std::string> seen;
  for (size_t from = 0, length = 0; length < 5; ++length) {
    const size_t end = texts.size();
    for (; from < end; ++from) {
      for (const std::string& part : {std::string("\\"), std::string("u{202E}"), mark, std::string("\xFF"), std::string("xff"), std::string("x")}) texts.push_back(texts[from] + part);
    }
  }
  std::string twice;
  for (const std::string& text : texts) {
    const auto [at, is_new] = seen.emplace(cfg::ExactCodeText(text), text);
    if (!is_new && at->second != text) twice = at->first;
  }
  Equal(twice, "", "two texts never read the same");
  Equal(cfg::PrintableCodeText(std::string("\xFF" "a\0\xC3", 4)), "\\xffa\\u{0}\\xc3", "and bytes that are no character");
  Equal(cfg::PrintableCodeText("a\x80" "b\xE6\x97" "c\xC3\xA9\xBF"), "a\\x80b\\xe6\\x97c\xC3\xA9\\xbf", "a stray or a cut character, and nothing around it");
  Equal(cfg::PrintableCodeText("é 日 😀 \xF3\xA0\x80\x81"), "é 日 😀 \\u{E0001}", "plain text stays, a tag character that shows nothing does not");
  Equal(cfg::PrintableCodeText("review\xC2\xAD.js"), "review\\u{AD}.js", "a soft hyphen is written out");
  Equal(cfg::PrintableCodeText(std::string(1000, 'x')), std::string(200, 'x') + "…", "a long text is cut");
}


// ---- Names that look alike ----

void Invisible() {
  // review.js and review<soft hyphen>.js must not be two files that look the same.
  const std::string hyphen = "review\xC2\xAD.js";
  Check(cfg::CheckCodePath(hyphen) == "holds an invisible character, U+00AD", "a soft hyphen in a path is named: " + cfg::CheckCodePath(hyphen));
  Check(cfg::CheckCodePath("review.js").empty(), "and review.js is fine");
  struct Case {
    std::string text;
    std::string code;
  };
  const std::vector<Case> cases = {
      {"a\xCD\x8F" "b", "U+034F"},          // combining grapheme joiner
      {"a\xD8\x9C" "b", "U+061C"},          // Arabic letter mark, a bidi control
      {"a\xE1\x85\x9F" "b", "U+115F"},      // Hangul choseong filler
      {"a\xE2\x80\x8B" "b", "U+200B"},      // zero width space
      {"a\xE2\x80\x8E" "b", "U+200E"},      // left-to-right mark
      {"a\xE2\x80\xAA" "b", "U+202A"},      // left-to-right embedding
      {"a\xE2\x80\xAE" "b", "U+202E"},      // right-to-left override
      {"a\xE2\x81\xA0" "b", "U+2060"},      // word joiner
      {"a\xE2\x81\xA6" "b", "U+2066"},      // left-to-right isolate
      {"a\xE2\x81\xA9" "b", "U+2069"},      // pop directional isolate
      {"a\xE3\x85\xA4" "b", "U+3164"},      // Hangul filler
      {"a\xEF\xB8\x8F" "b", "U+FE0F"},      // variation selector 16
      {"a\xEF\xBB\xBF" "b", "U+FEFF"},      // byte order mark
      {"a\xEF\xBE\xA0" "b", "U+FFA0"},      // halfwidth Hangul filler
      {"a\xF3\xA0\x80\x81" "b", "U+E0001"},  // language tag
      {"a\xF3\xA0\x87\xAF" "b", "U+E01EF"},  // the last variation selector
  };
  for (const Case& one : cases) {
    const std::string why = cfg::CheckCodePath(one.text);
    Check(why == "holds an invisible character, " + one.code, "a path with " + one.code + ": " + why);
    for (const cfg::CodeKind kind : {cfg::CodeKind::kScript, cfg::CodeKind::kBoost, cfg::CodeKind::kMod, cfg::CodeKind::kHook}) {
      const std::string id = cfg::CheckCodeItemId(kind, one.text);
      Check(id.find("holds an invisible character, " + one.code) != std::string::npos, std::string("an id of a ") + std::string(cfg::CodeKindName(kind)) + " with " + one.code + ": " + id);
    }
    Check(cfg::PrintableCodeText(one.text).find("\\u{") != std::string::npos, "and it is written out where it is shown: " + one.code);
  }
  // Characters next to the ignorable ones are not refused.
  for (const char* text : {"a\xC2\xA0" "b", "a\xE2\x80\x8A" "b", "a\xE2\x80\xB0" "b", "a\xEF\xBB\xBE" "b", "caf\xC3\xA9", "\xE6\x97\xA5\xE6\x9C\xAC"}) {
    Check(cfg::CheckCodePath(text).find("invisible character, U+") == std::string::npos, std::string("not ignorable: ") + text);
  }
  // A refused file name is one problem that names the code point.
  cfg::CodeItemInput mod = Mod({File(hyphen)});
  Refused(mod, "holds an invisible character, U+00AD", "a mod file with a soft hyphen");
  Refused(Mod({File("a\xE2\x80\xAE" "b.js")}), "U+202E", "a bidi override in a file name");
  cfg::CodeItemInput script = Script("review\xC2\xAD.js");
  script.files = {File("review\xC2\xAD.js", "#!/bin/sh\n", true)};
  Check(cfg::BuildCodeItem(script).problems.size() >= 1 && !cfg::BuildCodeItem(script).item, "a script named with a soft hyphen");
  Check(cfg::CheckCodeItemId(cfg::CodeKind::kScript, "review\xC2\xAD.js") == "“review\\u{AD}.js” holds an invisible character, U+00AD", "an id says what it holds: " + cfg::CheckCodeItemId(cfg::CodeKind::kScript, "review\xC2\xAD.js"));
  // Past the length a path may have the id is refused by its shape, with no scan of all of it.
  Check(!cfg::CheckCodeItemId(cfg::CodeKind::kScript, std::string(100000, 'a') + "\xC2\xAD").empty(), "a very long id");

  // In other text a person is asked to read, they are written out.
  cfg::CodeItemInput named = Mod();
  named.permissions.chrome = {"stor\xC2\xAD" "age"};
  named.permissions.hosts = {"https://example.com/a\xC2\xAD" "b"};
  const cfg::CodePrompt prompt = cfg::DescribeCodeItem(nullptr, Item(named));
  const std::vector<std::string> lines = Lines(prompt.asks);
  Check(lines.size() == 2 && Holds(lines, "Browser permission: stor\\u{AD}age"), "a permission name shows the soft hyphen");
  Check(lines.size() == 2 && lines[0].find("(https://example.com/a\\u{AD}b)") != std::string::npos, "and a host too");
}

// ---- A mod's content scripts ----

void ContentScripts() {
  using Edit = std::function<void(cfg::ContentScript&)>;
  cfg::ContentScript base = Content({"https://a.com/*"});
  base.exclude_matches = {"https://a.com/private/*"};
  base.include_globs = {"*/inbox*", "*/sent*"};
  base.exclude_globs = {"*/print*"};
  cfg::CodeItemInput from = Mod();
  from.permissions.content_scripts = {base};
  const cfg::CodeItem approved = Item(from);
  const auto compare = [&](const Edit& edit) {
    cfg::ContentScript changed = base;
    edit(changed);
    cfg::CodeItemInput to = from;
    to.permissions.content_scripts = {changed};
    return cfg::CompareCodeItems(&approved, Item(to));
  };
  const auto grows = [&](const Edit& edit) { return compare(edit).permissions_grew; };

  Check(!grows([](cfg::ContentScript&) {}), "the same declaration");
  Check(grows([](cfg::ContentScript& s) { s.all_frames = true; }), "the frames inside pages");
  Check(grows([](cfg::ContentScript& s) { s.match_about_blank = true; }), "about:blank");
  Check(grows([](cfg::ContentScript& s) { s.match_origin_as_fallback = true; }), "a parent page's origin");
  Check(grows([](cfg::ContentScript& s) { s.world = "main"; }), "the page's own world");
  Check(grows([](cfg::ContentScript& s) { s.run_at = "end"; }) && grows([](cfg::ContentScript& s) { s.run_at = "start"; }), "an earlier run_at");
  Check(grows([](cfg::ContentScript& s) { s.matches.push_back("https://b.com/*"); }), "a pattern more");
  Check(grows([](cfg::ContentScript& s) { s.exclude_matches = {}; }), "an exclusion fewer");
  Check(grows([](cfg::ContentScript& s) { s.exclude_matches = {"https://a.com/other/*"}; }), "another exclusion");
  Check(grows([](cfg::ContentScript& s) { s.include_globs = {}; }), "no address limit");
  Check(grows([](cfg::ContentScript& s) { s.include_globs.push_back("*/trash*"); }), "an address more");
  Check(grows([](cfg::ContentScript& s) { s.exclude_globs = {}; }), "an address skipped fewer");
  Check(!grows([](cfg::ContentScript& s) { s.matches = {}; s.matches.push_back("https://a.com/*"); }), "the same pattern");
  Check(!grows([](cfg::ContentScript& s) { s.exclude_matches.push_back("https://a.com/x/*"); }), "an exclusion more");
  Check(!grows([](cfg::ContentScript& s) { s.exclude_globs.push_back("*/a*"); }), "an address skipped more");
  // The rest of what a declaration says must be the same as the one before it, even a narrowing: Chromium's frame and world rules are not modelled.
  Check(grows([](cfg::ContentScript& s) { s.include_globs = {"*/inbox*"}; }), "an address fewer is asked again");
  Check(grows([](cfg::ContentScript& s) { s.include_globs = {"*/other*"}; }), "another address");
  Check(grows([](cfg::ContentScript& s) { s.run_at = "start"; s.matches.push_back("https://b.com/*"); }), "an earlier start and a pattern");
  cfg::ContentScript all = base;
  all.all_frames = all.match_about_blank = true;
  all.match_origin_as_fallback = true;
  all.world = "main";
  all.run_at = "start";
  cfg::CodeItemInput all_from = from;
  all_from.permissions.content_scripts = {all};
  const cfg::CodeItem all_item = Item(all_from);
  const auto narrows = [&](const Edit& edit) {
    cfg::ContentScript changed = all;
    edit(changed);
    cfg::CodeItemInput to = from;
    to.permissions.content_scripts = {changed};
    return cfg::CompareCodeItems(&all_item, Item(to));
  };
  Equal(narrows([](cfg::ContentScript& s) { s.all_frames = false; }).match_changes, {"A content script now runs only in the top frame of a page"}, "no longer every frame, named");
  // With the origin as a fallback written true, match_about_blank changes nothing: the mode is the same.
  Check(!narrows([](cfg::ContentScript& s) { s.match_about_blank = false; }).permissions_grew && narrows([](cfg::ContentScript& s) { s.match_about_blank = false; }).match_changes.empty(),
        "about:blank given up beside a fallback of true is no change");
  Equal(narrows([](cfg::ContentScript& s) { s.match_origin_as_fallback = false; }).match_changes, {"A content script no longer runs in frames that take their parent page's origin"},
        "no longer a parent's origin, named");
  Equal(narrows([](cfg::ContentScript& s) { s.world = "isolated"; }).match_changes, {"A content script now runs in a JavaScript world of its own"}, "the other world, named");
  Equal(narrows([](cfg::ContentScript& s) { s.run_at = "idle"; }).match_changes, {"A content script now runs after a page has loaded"}, "a later start, named");
  Equal(narrows([](cfg::ContentScript& s) { s.run_at = "end"; }).match_changes, {"A content script now runs as soon as a page's content is read"}, "a later start, but not the last");
  for (const Edit& edit : std::vector<Edit>{[](cfg::ContentScript& s) { s.all_frames = false; },
                                            [](cfg::ContentScript& s) { s.match_origin_as_fallback = false; }, [](cfg::ContentScript& s) { s.world = "isolated"; },
                                            [](cfg::ContentScript& s) { s.run_at = "idle"; }, [](cfg::ContentScript& s) { s.include_globs.push_back("*/q"); }}) {
    Check(narrows(edit).permissions_grew, "any other change asks again");
  }
  // The world a declaration moves to is named in its line.
  cfg::ContentScript moved = all;
  moved.world = "isolated";
  moved.matches.push_back("https://b.com/*");
  cfg::CodeItemInput moved_input = from;
  moved_input.permissions.content_scripts = {moved};
  Equal(Lines(cfg::DescribeCodeItem(&all_item, Item(moved_input)).asks).front().substr(0, 60), "+ Run its scripts inside pages on a.com (https://a.com/*), i", "a line for a moved world");
  Check(Lines(cfg::DescribeCodeItem(&all_item, Item(moved_input)).asks).front().find(", in a JavaScript world of its own,") != std::string::npos, "names the world it moves to");

  // The world a declaration moves to is named on its lines even when no pattern is shared with the one it replaces.
  cfg::ContentScript in_main = Content({"https://a.test/*"});
  in_main.world = "main";
  cfg::CodeItemInput main_input = Mod();
  main_input.permissions.content_scripts = {in_main};
  const cfg::CodeItem main_item = Item(main_input);
  cfg::ContentScript in_isolated = Content({"https://b.test/*"});
  main_input.permissions.content_scripts = {in_isolated};
  const std::vector<std::string> world_lines = Lines(cfg::DescribeCodeItem(&main_item, Item(main_input)).asks);
  Check(world_lines.size() == 1 && world_lines[0] == "+ Run its scripts inside pages on b.test (https://b.test/*), in a JavaScript world of its own",
        "an unrelated declaration names its world: " + (world_lines.empty() ? std::string("none") : world_lines[0]));
  cfg::CodeItemInput same_world_input = Mod();
  same_world_input.permissions.content_scripts = {in_isolated};
  const cfg::CodeItem isolated_item = Item(same_world_input);
  cfg::ContentScript also_isolated = Content({"https://c.test/*"});
  same_world_input.permissions.content_scripts = {in_isolated, also_isolated};
  const std::vector<std::string> unnamed = Lines(cfg::DescribeCodeItem(&isolated_item, Item(same_world_input)).asks);
  Check(unnamed.size() == 2 && unnamed[0].find(", in a JavaScript world of its own") != std::string::npos && unnamed[1].find("JavaScript world") == std::string::npos,
        "a new line names its world, one that is not new does not");
  // A script moved from the page's world to the isolated one on another host, while an unrelated isolated script stays: the new line still says isolated.
  cfg::ContentScript app_main = Content({"https://app.test/*"});
  app_main.world = "main";
  cfg::ContentScript login = Content({"https://login.test/*"});
  cfg::CodeItemInput move_input = Mod();
  move_input.permissions.content_scripts = {app_main, login};
  const cfg::CodeItem move_item = Item(move_input);
  cfg::ContentScript v2_isolated = Content({"https://v2.app.test/*"});
  move_input.permissions.content_scripts = {v2_isolated, login};
  const std::vector<std::string> move_lines = Lines(cfg::DescribeCodeItem(&move_item, Item(move_input)).asks);
  Check(move_lines.size() == 2 && move_lines[0] == "+ Run its scripts inside pages on v2.app.test (https://v2.app.test/*), in a JavaScript world of its own" &&
            move_lines[1] == "Run its scripts inside pages on login.test (https://login.test/*)",
        "the moved script's new line names isolated: " + (move_lines.empty() ? std::string("none") : move_lines[0]));

  // The world is named for what moved, not for what is covered or what only shares a world with another declaration.
  cfg::ContentScript wide_main = Content({"https://a.test/*", "https://b.test/*", "https://c.test/*", "https://d.test/*"});
  wide_main.world = "main";
  cfg::ContentScript wide_plain = Content({"https://a.test/*", "https://b.test/*", "https://c.test/*"});
  cfg::CodeItemInput two_input = Mod();
  two_input.permissions.content_scripts = {wide_main, wide_plain};
  const cfg::CodeItem two_item = Item(two_input);
  two_input.permissions.content_scripts = {wide_plain};
  const cfg::CodePrompt covered_prompt = cfg::DescribeCodeItem(&two_item, Item(two_input));
  Check(std::none_of(covered_prompt.asks.begin(), covered_prompt.asks.end(), [](const cfg::CodeAsk& ask) { return ask.text.find("JavaScript world") != std::string::npos; }),
        "a covered declaration names no world");
  cfg::ContentScript a_main = Content({"https://a.test/*"});
  a_main.world = "main";
  cfg::ContentScript b_plain = Content({"https://b.test/*"});
  cfg::CodeItemInput pair_input = Mod();
  pair_input.permissions.content_scripts = {a_main, b_plain};
  const cfg::CodeItem pair_item = Item(pair_input);
  cfg::ContentScript a_plain = Content({"https://a.test/*"});
  pair_input.permissions.content_scripts = {a_plain, b_plain};
  const std::vector<std::string> pair_lines = Lines(cfg::DescribeCodeItem(&pair_item, Item(pair_input)).asks);
  Check(pair_lines.size() == 2 && pair_lines[0] == "+ Run its scripts inside pages on a.test (https://a.test/*), in a JavaScript world of its own",
        "a declaration that left the page's world names its new one, though another declaration is in it already: " + (pair_lines.empty() ? std::string("none") : pair_lines[0]));
  Check(pair_lines.size() == 2 && pair_lines[1].find("JavaScript world") == std::string::npos, "and the one that did not move does not");

  // The frames that take their parent's origin are named for their mode, not for about:blank alone.
  cfg::ContentScript about_only = Content({"https://a.test/*"});
  about_only.match_about_blank = true;
  cfg::CodeItemInput about_input = Mod();
  about_input.permissions.content_scripts = {about_only};
  const std::vector<std::string> about_lines = Lines(cfg::DescribeCodeItem(nullptr, Item(about_input)).asks);
  Check(about_lines.size() == 1 && about_lines[0].find("in about:blank frames too") != std::string::npos && about_lines[0].find("parent page's origin") == std::string::npos,
        "about:blank alone is not the parent's origin: " + (about_lines.empty() ? std::string("none") : about_lines[0]));
  about_only.match_origin_as_fallback = true;
  about_input.permissions.content_scripts = {about_only};
  const std::vector<std::string> origin_lines = Lines(cfg::DescribeCodeItem(nullptr, Item(about_input)).asks);
  Check(origin_lines.size() == 1 && origin_lines[0].find("in frames that take their parent page's origin") != std::string::npos, "the origin as a fallback is named");
  about_only.match_origin_as_fallback = false;
  about_input.permissions.content_scripts = {about_only};
  const std::vector<std::string> never_lines = Lines(cfg::DescribeCodeItem(nullptr, Item(about_input)).asks);
  Check(never_lines.size() == 1 && never_lines[0].find("parent page's origin") == std::string::npos, "written false is not named");

  // The two flags are read as the mode they give: (about:blank, origin) of (true, false) is never and (false, true) is always, which gains frames.
  cfg::ContentScript pair_never = Content({"https://a.test/*"});
  pair_never.all_frames = true;
  pair_never.match_about_blank = true;
  pair_never.match_origin_as_fallback = false;
  cfg::ContentScript pair_origin = pair_never;
  pair_origin.match_about_blank = false;
  pair_origin.match_origin_as_fallback = true;
  const auto pair_change = [&](const cfg::ContentScript& before, const cfg::ContentScript& after) {
    cfg::CodeItemInput a = Mod();
    a.permissions.content_scripts = {before};
    const cfg::CodeItem held = Item(a);
    cfg::CodeItemInput b = Mod();
    b.permissions.content_scripts = {after};
    return std::make_pair(cfg::CompareCodeItems(&held, Item(b)), Lines(cfg::DescribeCodeItem(&held, Item(b)).asks));
  };
  const auto gained_origin = pair_change(pair_never, pair_origin);
  Check(gained_origin.first.permissions_grew, "(true, false) to (false, true) asks again");
  Equal(gained_origin.first.match_changes, {"A content script now also runs in frames that take their parent page's origin"}, "and says it gains the frames, not that it loses about:blank");
  Equal(gained_origin.second, {"+ Run its scripts inside pages on a.test (https://a.test/*), in every frame, in frames that take their parent page's origin, in a JavaScript world of its own"},
        "and the line names the frames that take the origin and every frame");
  const auto lost_origin = pair_change(pair_origin, pair_never);
  Check(lost_origin.first.permissions_grew, "(false, true) to (true, false) asks again too (strict)");
  Equal(lost_origin.first.match_changes, {"A content script no longer runs in frames that take their parent page's origin"}, "and says what it stops");
  Equal(lost_origin.second, {"+ Run its scripts inside pages on a.test (https://a.test/*), in every frame, in a JavaScript world of its own"}, "and its line is the mode it has now");
  cfg::ContentScript pair_off = pair_never;
  pair_off.match_about_blank = false;
  const auto same_mode = pair_change(pair_never, pair_off);
  Check(!same_mode.first.permissions_grew && same_mode.first.match_changes.empty(), "(true, false) and (false, false) are the same mode");

  // Whether match_origin_as_fallback is written is a change: left out, Chromium takes its mode from match_about_blank, and written as false it is never.
  cfg::ContentScript blank = base;
  blank.match_about_blank = true;
  cfg::ContentScript written_false = blank;
  written_false.match_origin_as_fallback = false;
  cfg::ContentScript written_true = blank;
  written_true.match_origin_as_fallback = true;
  const auto from_to = [&](const cfg::ContentScript& before, const cfg::ContentScript& after) {
    cfg::CodeItemInput a = from;
    a.permissions.content_scripts = {before};
    const cfg::CodeItem held = Item(a);
    cfg::CodeItemInput b = from;
    b.permissions.content_scripts = {after};
    return cfg::CompareCodeItems(&held, Item(b));
  };
  const cfg::CodeChange dropped_false = from_to(written_false, blank);
  Check(dropped_false.permissions_grew, "taking out a written false reaches about:blank frames and asks again");
  Equal(dropped_false.match_changes, {"A content script now also runs in about:blank frames"}, "and says so");
  const cfg::CodeChange written_over = from_to(blank, written_false);
  Check(written_over.permissions_grew, "writing the false over an omitted flag asks again too");
  Equal(written_over.match_changes, {"A content script no longer runs in about:blank frames"}, "and says what it stops");
  Check(!from_to(base, [&] { cfg::ContentScript s = base; s.match_origin_as_fallback = false; return s; }()).permissions_grew, "no about:blank match: omitted and false are the same mode");
  Check(!from_to([&] { cfg::ContentScript s = base; s.match_origin_as_fallback = false; return s; }(), base).permissions_grew, "and the other way");
  Check(from_to(blank, written_true).permissions_grew, "the origin as a fallback is a wider mode");
  Equal(from_to(blank, written_true).match_changes, {"A content script now also runs in frames that take their parent page's origin"}, "and is named");
  Equal(from_to(written_true, blank).match_changes, {"A content script no longer runs in frames that take their parent page's origin"}, "and its loss");
  Check(from_to(written_true, written_false).permissions_grew, "from always to never asks again (strict)");

  // What is asked once it has grown, and the line that names it.
  cfg::CodeChange change = compare([](cfg::ContentScript& s) { s.all_frames = true; });
  Equal(change.match_changes, {"A content script now also runs in frames inside pages it matches"}, "frames named");
  Equal(Lines(cfg::DescribeCodeItem(&approved, [&] {
          cfg::CodeItemInput to = from;
          to.permissions.content_scripts[0].all_frames = true;
          return Item(to);
        }()).asks),
        {"+ Run its scripts inside pages on a.com (https://a.com/*), in every frame, in a JavaScript world of its own, not on https://a.com/private/*, only where the address matches */inbox* and */sent*, "
         "not where the address matches */print*"},
        "the line says every frame");
  Equal(compare([](cfg::ContentScript& s) { s.match_about_blank = true; s.match_origin_as_fallback = true; s.world = "main"; }).match_changes,
        {"A content script now also runs in frames that take their parent page's origin", "A content script now runs in the page's own JavaScript world"},
        "a parent's origin and the page's world named");
  Equal(compare([](cfg::ContentScript& s) { s.run_at = "start"; }).match_changes, {"A content script now runs as a page starts to load"}, "an earlier start named");
  Equal(compare([](cfg::ContentScript& s) { s.run_at = "end"; }).match_changes, {"A content script now runs as soon as a page's content is read"}, "an earlier end named");
  Equal(compare([](cfg::ContentScript& s) { s.matches.push_back("https://b.com/*"); s.exclude_matches = {}; s.include_globs = {}; s.exclude_globs = {}; }).match_changes,
        {"A content script now also matches pattern https://b.com/*", "A content script no longer lists excluded pattern https://a.com/private/*",
         "A content script no longer runs only where the address matches a pattern", "A content script no longer skips addresses matching */print*"},
        "patterns and limits named");
  Equal(compare([](cfg::ContentScript& s) { s.include_globs.push_back("*/trash*"); }).match_changes, {"A content script now also runs where the address matches */trash*"}, "an address more");

  // Sentences name what a declaration has more than the one it grew from, and nothing that it has less or the same.
  cfg::ContentScript limitless = Content({"https://a.com/*"});
  cfg::CodeItemInput limitless_input = Mod();
  limitless_input.permissions.content_scripts = {limitless};
  const cfg::CodeItem limitless_item = Item(limitless_input);
  limitless.matches.push_back("https://b.com/*");
  limitless.include_globs = {"*/inbox*"};
  limitless_input.permissions.content_scripts = {limitless};
  Equal(cfg::CompareCodeItems(&limitless_item, Item(limitless_input)).match_changes,
        {"A content script now also matches pattern https://b.com/*", "A content script now runs only where the address matches */inbox*"}, "an address limit that is new is told");
  cfg::ContentScript late_run = base;
  late_run.run_at = "start";
  cfg::CodeItemInput late_input = from;
  late_input.permissions.content_scripts = {late_run};
  const cfg::CodeItem early_item = Item(late_input);
  late_run.run_at = "idle";
  late_run.matches.push_back("https://b.com/*");
  late_input.permissions.content_scripts = {late_run};
  Equal(cfg::CompareCodeItems(&early_item, Item(late_input)).match_changes,
        {"A content script now also matches pattern https://b.com/*", "A content script now runs after a page has loaded"}, "a later start is told");

  // A limit on addresses where there was none is a change too, and a changed list of them is told both ways.
  cfg::ContentScript limited = Content({"https://a.com/*"});
  limited.include_globs = {"*/inbox*"};
  cfg::CodeItemInput limited_input = Mod();
  limited_input.permissions.content_scripts = {limited};
  const cfg::CodeChange limited_change = cfg::CompareCodeItems(&limitless_item, Item(limited_input));
  Check(limited_change.permissions_grew, "a limit on addresses asks again");
  Equal(limited_change.match_changes, {"A content script now runs only where the address matches */inbox*"}, "and says so");
  Equal(compare([](cfg::ContentScript& s) { s.include_globs = {"*/inbox*", "*/trash*"}; }).match_changes,
        {"A content script now also runs where the address matches */trash*", "A content script no longer runs where the address matches */sent*"}, "an address swapped, told both ways");
  Equal(compare([](cfg::ContentScript& s) { s.include_globs = {"*/inbox*", "*/trash*"}; s.matches.push_back("https://b.com/*"); }).match_changes,
        {"A content script now also matches pattern https://b.com/*", "A content script now also runs where the address matches */trash*",
         "A content script no longer runs where the address matches */sent*"}, "an address swapped beside a pattern");
  Equal(compare([](cfg::ContentScript& s) { s.include_globs = {"*/inbox*"}; }).match_changes, {"A content script no longer runs where the address matches */sent*"}, "an address fewer, told");
  // A declaration with no partner says what it reaches, not what it limits.
  cfg::ContentScript alone = Content({"https://z.com/*"});
  alone.include_globs = {"*/g*"};
  alone.exclude_globs = {"*/h*"};
  cfg::CodeItemInput alone_input = from;
  alone_input.permissions.content_scripts = {base, alone};
  Equal(cfg::CompareCodeItems(&approved, Item(alone_input)).match_changes, {"A content script now also matches pattern https://z.com/*"}, "no partner: its patterns only");
  alone.world = "main";
  alone.run_at = "end";
  alone_input.permissions.content_scripts = {base, alone};
  Equal(cfg::CompareCodeItems(&approved, Item(alone_input)).match_changes,
        {"A content script now also matches pattern https://z.com/*", "A content script now runs in the page's own JavaScript world",
         "A content script now runs as soon as a page's content is read"},
        "no partner: and how it runs");
  // The same limit on addresses on both sides, or none, is no change to what it limits; only a change to the limit is.
  cfg::ContentScript wild = Content({"https://a.com/*"});
  cfg::CodeItemInput wild_input = Mod();
  wild_input.permissions.content_scripts = {wild};
  const cfg::CodeItem wild_item = Item(wild_input);
  wild.include_globs = {"*/only*"};
  wild_input.permissions.content_scripts = {wild};
  Check(cfg::CompareCodeItems(&wild_item, Item(wild_input)).permissions_grew, "no limit to a limit asks again");

  // A world given up is a change too, and a declaration of another world is a new one.
  cfg::ContentScript in_page = base;
  in_page.world = "main";
  cfg::CodeItemInput page_world = from;
  page_world.permissions.content_scripts = {in_page};
  const cfg::CodeItem page_item = Item(page_world);
  Check(cfg::CompareCodeItems(&page_item, approved).permissions_grew, "the page's own world given up asks again");
  Equal(cfg::CompareCodeItems(&page_item, approved).match_changes, {"A content script now runs in a JavaScript world of its own"}, "and says so");
  cfg::ContentScript full = base;
  full.all_frames = true;
  full.match_about_blank = true;
  full.match_origin_as_fallback = true;
  full.world = "main";
  full.run_at = "start";
  cfg::CodeItemInput full_input = from;
  full_input.permissions.content_scripts = {full};
  const cfg::CodeItem full_item = Item(full_input);
  full.matches.push_back("https://b.com/*");
  full_input.permissions.content_scripts = {full};
  const cfg::CodeChange more = cfg::CompareCodeItems(&full_item, Item(full_input));
  Equal(more.match_changes, {"A content script now also matches pattern https://b.com/*"}, "what it had before is not said again");
  Equal(more.gained.content_scripts.size() == 1 && more.lost.content_scripts.size() == 1 ? std::string("one each") : std::string("other"), "one each", "a declaration as a whole gained and lost");
  Check(more.gained.content_scripts[0] == full && more.lost.content_scripts[0].matches.size() == 1, "the one gained is the new one");
  Check(cfg::CompareCodeItems(&full_item, full_item).gained.content_scripts.empty() && cfg::CompareCodeItems(&full_item, full_item).lost.content_scripts.empty(), "none when nothing changed");
  // The same sentence of two declarations is said once.
  cfg::ContentScript framed = Content({"https://c.com/*"});
  framed.all_frames = true;
  cfg::ContentScript framed_too = Content({"https://d.com/*"});
  framed_too.all_frames = true;
  cfg::CodeItemInput two_new = from;
  two_new.permissions.content_scripts = {base, framed, framed_too};
  Equal(cfg::CompareCodeItems(&approved, Item(two_new)).match_changes,
        {"A content script now also matches pattern https://c.com/*", "A content script now also runs in frames inside pages it matches",
         "A content script now also matches pattern https://d.com/*"},
        "a sentence two declarations share is said once");
  // Everything a declaration adds to a line.
  cfg::ContentScript everything = Content({"https://e.com/*"});
  everything.all_frames = everything.match_about_blank = true;
  everything.match_origin_as_fallback = true;
  everything.world = "main";
  everything.run_at = "start";
  everything.exclude_matches = {"https://e.com/x/*"};
  everything.include_globs = {"*/a*"};
  everything.exclude_globs = {"*/b*"};
  cfg::CodeItemInput all_options = Mod();
  all_options.permissions.content_scripts = {everything};
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(all_options)).asks),
        {"Run its scripts inside pages on e.com (https://e.com/*), in every frame, in frames that take their parent page's origin, in the page's "
         "own JavaScript world, as a page starts to load, not on https://e.com/x/*, only where the address matches */a*, not where the address matches */b*"},
        "every option");
  everything.run_at = "end";
  everything.exclude_matches = {"https://e.com/1", "https://e.com/2", "https://e.com/3", "https://e.com/4", "https://e.com/5"};
  everything.include_globs = {"/g1", "/g2", "/g3", "/g4"};
  everything.exclude_globs = {};
  all_options.permissions.content_scripts = {everything};
  Equal(Lines(cfg::DescribeCodeItem(nullptr, Item(all_options)).asks),
        {"Run its scripts inside pages on e.com (https://e.com/*), in every frame, in frames that take their parent page's origin, in the page's "
         "own JavaScript world, as soon as a page's content is read, not on https://e.com/1, https://e.com/2, https://e.com/3 and 2 more patterns, only where the address matches /g1, /g2, /g3 and 1 more patterns"},
        "the longer lists are counted past three");

  // An item that only gets narrower is quiet, whatever the number of declarations; a declaration that is covered by one before it is not new.
  cfg::CodeItemInput two = from;
  cfg::ContentScript wide = Content({"https://a.com/*", "https://b.com/*"});
  wide.all_frames = true;
  wide.run_at = "start";
  two.permissions.content_scripts = {base, wide};
  const cfg::CodeItem both = Item(two);
  Check(!cfg::CompareCodeItems(&both, Item(from)).permissions_grew, "a declaration fewer");
  Check(cfg::CompareCodeItems(&approved, both).permissions_grew, "a declaration more");
  cfg::CodeItemInput one_wide = from;
  one_wide.permissions.content_scripts = {wide};
  const cfg::CodeItem wide_only = Item(one_wide);
  Check(cfg::CompareCodeItems(&wide_only, Item(from)).permissions_grew, "a declaration with other settings is not covered, though it reaches less");
  cfg::ContentScript wider = base;
  wider.matches = {"https://a.com/*", "https://b.com/*"};
  cfg::CodeItemInput wider_input = from;
  wider_input.permissions.content_scripts = {wider};
  const cfg::CodeItem wider_only = Item(wider_input);
  Check(!cfg::CompareCodeItems(&wider_only, Item(from)).permissions_grew, "a declaration with fewer patterns and the same settings is covered");
  Check(cfg::CompareCodeItems(&approved, wider_only).permissions_grew, "and the wider one is not covered by the narrow");
  Equal(Lines(cfg::DescribeCodeItem(&wider_only, Item(from)).asks), {"Run its scripts inside pages on a.com (https://a.com/*), not on https://a.com/private/*, only where the address matches */inbox* and */sent*, not where the address matches */print*"}, "nothing is new");
  Equal(Lines(cfg::DescribeCodeItem(&wider_only, Item(from)).no_longer), {"No longer lists content script pattern https://b.com/*"}, "and the pattern that went is named");

  // The order of the declarations and of the lists inside them does not matter, and a repeat is one.
  cfg::CodeItemInput shuffled = two;
  shuffled.permissions.content_scripts = {wide, base, wide};
  std::reverse(shuffled.permissions.content_scripts[1].include_globs.begin(), shuffled.permissions.content_scripts[1].include_globs.end());
  Check(Hash(shuffled) == Hash(two) && cfg::CodePermissionsHash(Item(shuffled)) == cfg::CodePermissionsHash(Item(two)), "the same hashes");
  Check(Item(shuffled).permissions.content_scripts.size() == 2, "a repeated declaration is one");
  // Every part of a declaration is in the permissions hash.
  const std::string known = cfg::CodePermissionsHash(approved);
  for (const Edit& edit : std::vector<Edit>{[](cfg::ContentScript& s) { s.all_frames = true; }, [](cfg::ContentScript& s) { s.match_about_blank = true; },
                                            [](cfg::ContentScript& s) { s.match_origin_as_fallback = true; }, [](cfg::ContentScript& s) { s.world = "main"; },
                                            [](cfg::ContentScript& s) { s.run_at = "start"; }, [](cfg::ContentScript& s) { s.exclude_globs = {}; },
                                            [](cfg::ContentScript& s) { s.include_globs = {}; }, [](cfg::ContentScript& s) { s.exclude_matches = {}; }}) {
    cfg::ContentScript changed = base;
    edit(changed);
    cfg::CodeItemInput to = from;
    to.permissions.content_scripts = {changed};
    Check(cfg::CodePermissionsHash(Item(to)) != known && Hash(to) != Hash(from), "each part changes both hashes");
  }
  Check(Hash(from) != Hash(Mod()) && cfg::CodePermissionsHash(approved) != cfg::CodePermissionsHash(Item(Mod())), "and having content scripts at all");

  // The manifest reads back.
  const std::string text = cfg::CodeItemManifest(both);
  const cfg::CodeItemResult read = cfg::ParseCodeItem(text);
  Check(read.item && *read.item == both, "a manifest with content scripts reads back: " + Messages(read));
  Check(text.find("\"content_scripts\"") != std::string::npos && cfg::CodeItemManifest(Item(Mod())).find("content_scripts") == std::string::npos, "and is written only when there are some");

  // What is refused.
  cfg::CodeItemInput bad = from;
  bad.permissions.content_scripts = {cfg::ContentScript()};
  Refused(bad, "names no pattern", "a declaration without a pattern");
  bad.permissions.content_scripts = {base};
  bad.permissions.content_scripts[0].world = "page";
  Refused(bad, "“world” cannot be “page”", "a world that is none");
  bad.permissions.content_scripts[0].world = "isolated";
  bad.permissions.content_scripts[0].run_at = "document_end";
  Refused(bad, "“run_at” cannot be “document_end”", "Chromium's word for run_at");
  bad.permissions.content_scripts[0].run_at = "idle";
  bad.permissions.content_scripts[0].exclude_globs = {"a\nb"};
  Refused(bad, "control or invisible", "a bad entry in a declaration's list");
  bad.permissions.content_scripts[0].exclude_globs = std::vector<std::string>(501, "a");
  Refused(bad, "has more than 500 entries", "a long list in a declaration");
  bad.permissions.content_scripts.assign(51, base);
  for (size_t i = 0; i < bad.permissions.content_scripts.size(); ++i) bad.permissions.content_scripts[i].matches = {"https://a.com/" + std::to_string(i)};
  Refused(bad, "more than 50 entries", "too many declarations");
  bad.permissions.content_scripts.resize(50);
  Accepted(bad, "fifty declarations");
  cfg::CodeItemInput script = Script();
  script.permissions.content_scripts = {base};
  Refused(script, "has no “content_scripts”", "content scripts of a script");
  cfg::CodeItemInput boost = Boost();
  boost.permissions.content_scripts = {base};
  Refused(boost, "has no “content_scripts”", "content scripts of a boost");
}

// ---- Patterns Chromium would not read ----

void Patterns() {
  // A pattern that fails is ignored by Chromium, so two that fail differently must not be told apart by their text: it is refused by name.
  const std::vector<std::pair<std::string, std::string>> refused = {
      {"https://example.test", "has no path, and Chromium ignores a pattern without one: end it with /*"},
      {"example.test", "is not a pattern"},
      {"nonsense", "is not a pattern"},
      {"", "has an empty entry"},
      {"https:/example.test/*", "is not a pattern"},
      {"HTTPS://example.test/*", "has a scheme Chromium does not read here"},
      {"gopher://example.test/*", "has a scheme Chromium does not read here"},
      {"chrome://settings/*", "has a scheme Chromium does not read here"},
      {"https:///*", "has no host"},
      {"https://*.*/*", "has a * that is not the whole host or a leading *."},
      {"https://*./*", "has no host"},
      {"https://a*.test/*", "has a * that is not the whole host or a leading *."},
      {"https://a.*.test/*", "has a * that is not the whole host or a leading *."},
      {"https://**.test/*", "has a * that is not the whole host or a leading *."},
      {"https://a..test/*", "has an empty part in its host"},
      {"https://.a.test/*", "has an empty part in its host"},
      {"https://a b.test/*", "has a character a host cannot hold"},
      {"https://a%41.test/*", "has a character a host cannot hold"},
      {"https://user@a.test/*", "has a character a host cannot hold"},
      {"https://b\xC3\xBC" "cher.example/*", "has a host that is not ASCII: write its xn-- form"},
      {"https://\xE4\xBE\x8B.test/*", "has a host that is not ASCII: write its xn-- form"},
      {"https://a.test:/*", "has a : and no port"},
      {"https://a.test:80a/*", "has a port that is not a number up to 65535 or *"},
      {"https://a.test:65536/*", "has a port that is not a number up to 65535 or *"},
      {"https://a.test:123456/*", "has a port that is not a number up to 65535 or *"},
      {"https://a.test:4294967297/*", "has a port that is not a number up to 65535 or *"},
      {"https://a.test:-1/*", "has a port that is not a number up to 65535 or *"},
      {"https://[::1]/*", "has an IP address in [ ] as its host, which Crescent does not take: write a host name"},
      {"https://[::::]/*", "has an IP address in [ ] as its host, which Crescent does not take: write a host name"},
      {"https://[fe80::1]:8080/*", "has an IP address in [ ] as its host, which Crescent does not take: write a host name"},
      {"https://[::1/*", "has an IP address in [ ] as its host"},
      {"https://a].test/*", "has an IP address in [ ] as its host"},
      {"*://a.test:443/*", "has a port, and a pattern for every scheme cannot"},
      {"*://a.test:*/*", "has a port, and a pattern for every scheme cannot"},
      {"file://host/path", "is a file pattern Crescent does not read: write file:///path/*"},
      {"file://localhost/tmp/*", "is a file pattern Crescent does not read: write file:///path/*"},
      {"file://*", "is a file pattern Crescent does not read: write file:///path/*"},
      {"file://", "is a file pattern Crescent does not read: write file:///path/*"},
      {"file://a.test:80/x", "is a file pattern Crescent does not read: write file:///path/*"},
  };
  for (const auto& [pattern, words] : refused) {
    cfg::CodeItemInput grant = Mod();
    grant.permissions.hosts = {pattern};
    Refused(grant, words, "the host grant " + cfg::PrintableCodeText(pattern));
    cfg::CodeItemInput optional = Mod();
    optional.permissions.optional_hosts = {pattern};
    Refused(optional, words, "the optional host grant " + cfg::PrintableCodeText(pattern));
    if (pattern.empty()) continue;
    cfg::CodeItemInput script = Mod();
    script.permissions.content_scripts = {Content({pattern})};
    Refused(script, words, "the match pattern " + cfg::PrintableCodeText(pattern));
    cfg::ContentScript excluding = Content({"https://a.test/*"});
    excluding.exclude_matches = {pattern};
    cfg::CodeItemInput excluded = Mod();
    excluded.permissions.content_scripts = {excluding};
    Refused(excluded, words, "the excluded pattern " + cfg::PrintableCodeText(pattern));
  }
  // The message names the list and the entry.
  cfg::CodeItemInput one = Mod();
  one.permissions.hosts = {"https://example.test"};
  const cfg::CodeItemResult result = cfg::BuildCodeItem(one);
  Check(result.problems.size() == 1 && result.problems[0].message ==
                                             "“hosts” entry “https://example.test” has no path, and Chromium ignores a pattern without one: end it with /*",
        "the refusal names the list and the pattern: " + Messages(result));
  // The globs are not patterns.
  cfg::ContentScript globs = Content({"https://a.test/*"});
  globs.include_globs = {"nonsense", "*/x"};
  globs.exclude_globs = {"y"};
  cfg::CodeItemInput globbed = Mod();
  globbed.permissions.content_scripts = {globs};
  Accepted(globbed, "globs that are no patterns");
  // What Chromium reads is accepted: each scheme, wildcards, ports, IP addresses, a trailing dot.
  for (const char* pattern : {"<all_urls>", "*://*/*", "http://*/*", "https://*/x", "ftp://a.test/*", "ws://a.test/*", "wss://*.a.test/*", "file:///*", "file:///a/b", "https://a.test/*",
                              "https://*.a.test/*", "https://a.test:8080/*", "https://a.test:*/*", "https://a.test:0/*", "https://a.test:65535/*", "https://127.0.0.1/*",
                              "https://a-b.test/*", "https://a.test./*", "https://xn--bcher-kva.example/*", "https://a_b.test/*", "https://A.Test/X"}) {
    cfg::CodeItemInput grant = Mod();
    grant.permissions.hosts = {pattern};
    Accepted(grant, std::string("the grant ") + pattern);
    cfg::CodeItemInput script = Mod();
    script.permissions.content_scripts = {Content({pattern})};
    Accepted(script, std::string("the match ") + pattern);
  }
  // Only a boost's sites are looked at for a character that shows nothing, by name.
  for (const char* site : {"mail.goo\xC2\xAD" "gle.com", "mail.google.com\xE2\x80\x8B", "\xE2\x80\xAE" "moc.elgoog", "a\xEF\xB8\x8F.com", "a\xE3\x85\xA4.com"}) {
    cfg::CodeItemInput boost = Boost();
    boost.match->sites = {site};
    const cfg::CodeItemResult built = cfg::BuildCodeItem(boost);
    Check(!built.item && built.problems.size() == 1 && built.problems[0].message.find("“sites” has an entry that holds an invisible character, U+") != std::string::npos,
          std::string("a boost site that hides a character: ") + Messages(built));
  }
  // Nor may a site be written outside ASCII; the invisible-character refusal comes first.
  for (const char* site : {"b\xC3\xBC" "cher.example", "\xE4\xBE\x8B.test", "*.b\xC3\xBC" "cher.example"}) {
    cfg::CodeItemInput boost = Boost();
    boost.match->sites = {site};
    const cfg::CodeItemResult built = cfg::BuildCodeItem(boost);
    Check(!built.item && built.problems.size() == 1 &&
              built.problems[0].message == std::string("“sites” has an entry with a host that is not ASCII: write its xn-- form (the name in punycode): “") + site + "”",
          std::string("a boost site that is not ASCII: ") + Messages(built));
  }
  cfg::CodeItemInput hidden = Boost();
  hidden.match->sites = {"mail.goo\xC2\xAD" "gle.com"};
  Check(Messages(cfg::BuildCodeItem(hidden)).find("U+00AD: “mail.goo\\u{AD}gle.com”") != std::string::npos, "names the code point and the site: " + Messages(cfg::BuildCodeItem(hidden)));
  cfg::CodeItemInput plain_site = Boost();
  plain_site.match->sites = {"*.example.com", "a.com", "xn--bcher-kva.example"};
  Accepted(plain_site, "plain sites");
  // The paths and exclusions of a boost keep the generic refusal.
  cfg::CodeItemInput path_hidden = Boost();
  path_hidden.match->paths = {"/a\xC2\xAD"};
  Accepted(path_hidden, "a path with a soft hyphen is a glob like any other");
}

// ---- Host grants are read as Chromium reads them ----

void HostGrants() {
  const std::vector<std::pair<std::string, std::string>> forms = {
      {"https://Example.COM/Path", "https://example.com/*"},
      {"https://example.com./x?y#z", "https://example.com/*"},
      {"HTTPS://example.com", "https://example.com/*"},
      {"https://example.com:8080/a/b", "https://example.com:8080/*"},
      {"https://*.Example.com./*", "https://*.example.com/*"},
      {"<all_urls>", "<all_urls>"},
      {"nonsense", "nonsense"},
      {"file:///Docs/A/*", "file:///Docs/A/*"},
      {"FILE:///a", "file:///a"},
      {"*://*/*", "*://*/*"},
      {"hTTps://AZaz09.EXAMPLE.Com/", "https://azaz09.example.com/*"},
      {"https://@[`{.com/", "https://@[`{.com/*"},  // the characters just outside A to Z are not changed
      {"https://example.com..", "https://example.com./*"},
      {"https://./x", "https:///*"},
  };
  for (const auto& [written, normal] : forms) Equal(cfg::NormalizeHostPermission(written), normal, "the grant " + written);

  cfg::CodeItemInput one = Mod();
  one.permissions.hosts = {"https://example.com/*"};
  cfg::CodeItemInput other = Mod();
  other.permissions.hosts = {"https://Example.com./docs/x"};
  const cfg::CodeItem a = Item(one), b = Item(other);
  Check(cfg::CodePermissionsHash(a) == cfg::CodePermissionsHash(b), "grants Chromium reads alike have one permissions hash");
  Check(cfg::CodeItemHash(a) != cfg::CodeItemHash(b), "and the file bytes keep their own: the content hash differs");
  cfg::CodeChange change = cfg::CompareCodeItems(&a, b);
  Check(!change.permissions_grew && change.gained.hosts.empty() && change.lost.hosts.empty() && !change.same, "no change of permissions");
  const cfg::CodePrompt prompt = cfg::DescribeCodeItem(&a, b);
  Equal(Lines(prompt.asks), {"Read and change your data on Example.com. (https://Example.com./docs/x)"}, "and the line keeps what was written");
  Equal(Lines(prompt.no_longer), {}, "with nothing dropped");

  // Two grants of one host are one, a grant of another host or scheme is another, and a file's path counts.
  cfg::CodeItemInput twice = Mod();
  twice.permissions.hosts = {"https://example.com/a", "https://EXAMPLE.com/b"};
  Check(cfg::CodePermissionsHash(Item(twice)) == cfg::CodePermissionsHash(a), "two paths of a host are one grant");
  cfg::CodeItemInput http = Mod();
  http.permissions.hosts = {"http://example.com/*"};
  Check(cfg::CodePermissionsHash(Item(http)) != cfg::CodePermissionsHash(a) && cfg::CompareCodeItems(&a, Item(http)).permissions_grew, "another scheme");
  cfg::CodeItemInput sub = Mod();
  sub.permissions.hosts = {"https://*.example.com/*"};
  Check(cfg::CodePermissionsHash(Item(sub)) != cfg::CodePermissionsHash(a) && cfg::CompareCodeItems(&a, Item(sub)).permissions_grew, "and its subdomains");
  cfg::CodeItemInput file_a = Mod(), file_b = Mod();
  file_a.permissions.hosts = {"file:///a/*"};
  file_b.permissions.hosts = {"file:///b/*"};
  Check(cfg::CodePermissionsHash(Item(file_a)) != cfg::CodePermissionsHash(Item(file_b)), "a file pattern keeps its path");
  // The optional list is read the same way, and a grant moving between the lists is a new declaration.
  cfg::CodeItemInput opt = Mod();
  opt.permissions.optional_hosts = {"https://Example.com./y"};
  cfg::CodeItemInput opt_other = Mod();
  opt_other.permissions.optional_hosts = {"https://example.com/z"};
  Check(cfg::CodePermissionsHash(Item(opt)) == cfg::CodePermissionsHash(Item(opt_other)), "optional grants too");
  const cfg::CodeItem optional = Item(opt);
  change = cfg::CompareCodeItems(&optional, Item(opt_other));
  Check(!change.permissions_grew && change.gained.optional_hosts.empty() && change.lost.optional_hosts.empty(), "and no change in them");
  change = cfg::CompareCodeItems(&a, Item([&] {
                                   cfg::CodeItemInput moved = Mod();
                                   moved.permissions.optional_hosts = {"https://example.com/*"};
                                   return moved;
                                 }()));
  Check(change.permissions_grew && change.gained.optional_hosts.size() == 1 && change.lost.hosts.size() == 1, "a move to the optional list is a new declaration");
  // Only the grants that are new are marked.
  cfg::CodeItemInput more = Mod();
  more.permissions.hosts = {"https://EXAMPLE.com/q", "https://new.example.org/*"};
  const cfg::CodePrompt added = cfg::DescribeCodeItem(&a, Item(more));
  Equal(Lines(added.asks), {"+ Read and change your data on new.example.org (https://new.example.org/*)", "Read and change your data on EXAMPLE.com (https://EXAMPLE.com/q)"},
        "the new host is marked and first");
}

// ---- A path pattern that a longer one lies inside ----

// A mod may not name a port (mod_manifest.h), but the comparison is shared with other kinds of item and keeps one: another string is another grant, a gain either way.
void PortsKeptApart() {
  const std::vector<std::string> grants = {"https://example.test/*", "https://example.test:*/*", "https://example.test:443/*", "https://example.test:8443/*", "https://example.test:8444/*"};
  for (const std::string& from : grants) {
    for (const std::string& to : grants) {
      cfg::CodeItemInput before = Mod();
      before.permissions.hosts = {from};
      cfg::CodeItemInput after = Mod();
      after.permissions.hosts = {to};
      const cfg::CodeItem first = Item(before), second = Item(after);
      const cfg::CodeChange change = cfg::CompareCodeItems(&first, second);
      Check(change.permissions_grew == (from != to), "the port in " + from + " to " + to + (from != to ? " is a gain" : " is no gain"));
    }
  }
}

void Containment() {
  using In = cfg::CodeItemInput;
  cfg::CodeItemInput base = Boost();
  base.match->paths = {"/docs/*"};
  const cfg::CodeItem approved = Item(base);
  const auto change = [&](const std::vector<std::string>& paths) {
    In to = base;
    to.match->paths = paths;
    return cfg::CompareCodeItems(&approved, Item(to));
  };
  cfg::CodeChange narrowed = change({"/docs/public/*"});
  Check(!narrowed.permissions_grew, "a prefix that lies inside the one before is not growth");
  Equal(narrowed.match_changes, {"Now lists path pattern /docs/public/*", "No longer lists path pattern /docs/*"}, "and is said as a rewrite");
  Check(!change({"/docs/*", "/docs/a", "/docs/b/*"}).permissions_grew, "more patterns inside it");
  Check(change({"/docs*"}).permissions_grew, "a wider prefix");
  Check(change({"/doc/*"}).permissions_grew, "another prefix");
  Check(change({"/docs/*", "/other"}).permissions_grew, "another path");
  Check(change({"/docs"}).permissions_grew, "a pattern that does not start with the prefix");
  Check(change({"/d?cs/*"}).permissions_grew, "a wildcard before the end");
  In wild = base;
  wild.match->paths = {"/a*b/*"};
  const cfg::CodeItem wild_item = Item(wild);
  wild.match->paths = {"/a*b/c"};
  Check(cfg::CompareCodeItems(&wild_item, Item(wild)).permissions_grew, "a prefix with a wildcard in it does not cover");
  wild.match->paths = {"/a*b/*"};
  Check(!cfg::CompareCodeItems(&wild_item, Item(wild)).permissions_grew, "except itself");
  for (const char wildcard : {'*', '?', '[', ']', '{', '}', '\\'}) {
    In odd = base;
    odd.match->paths = {std::string("/a") + wildcard + "b/*"};
    const cfg::CodeItem odd_item = Item(odd);
    odd.match->paths = {std::string("/a") + wildcard + "b/c"};
    Check(cfg::CompareCodeItems(&odd_item, Item(odd)).permissions_grew, std::string("a prefix with ") + wildcard + " in it covers nothing");
  }
  In escaped = base;
  escaped.match->paths = {"/a\\*"};
  const cfg::CodeItem escaped_item = Item(escaped);
  escaped.match->paths = {"/a\\*/b"};
  Check(cfg::CompareCodeItems(&escaped_item, Item(escaped)).permissions_grew, "nor a prefix with an escape");
}

// ---- What each line of the prompt is made from ----

void Followups() {
  using In = cfg::CodeItemInput;
  // Another kind or id has nothing to compare with, so nothing in it is marked and nothing is dropped.
  In script_input = Script("ci-status");
  script_input.permissions.secrets = {"TOKEN"};
  const cfg::CodeItem script_item = Item(script_input);
  In mod_input = Mod();
  mod_input.permissions.chrome = {"storage"};
  mod_input.permissions.optional_hosts = {"https://a.com/*"};
  const cfg::CodePrompt other = cfg::DescribeCodeItem(&script_item, Item(mod_input));
  Check(other.no_longer.empty() && std::none_of(other.asks.begin(), other.asks.end(), [](const cfg::CodeAsk& ask) { return ask.is_new; }), "nothing to compare with: nothing dropped or new");
  Check(Lines(other.asks).size() == 2, "and every declaration is asked");
  const cfg::CodeItem mod_item = Item(mod_input);
  const cfg::CodePrompt reverse = cfg::DescribeCodeItem(&mod_item, Item(script_input));
  Check(reverse.no_longer.empty() && std::none_of(reverse.asks.begin(), reverse.asks.end(), [](const cfg::CodeAsk& ask) { return ask.is_new; }), "the other way too");
  Check(Lines(reverse.asks) == std::vector<std::string>{"Run on this computer as you, with your files and network", "Use your secret “TOKEN”"}, "and the lines of a script");

  // A new secret is marked; one that was there is not.
  In more_secrets = script_input;
  more_secrets.permissions.secrets = {"TOKEN", "OTHER"};
  Equal(Lines(cfg::DescribeCodeItem(&script_item, Item(more_secrets)).asks),
        {"+ Use your secret “OTHER”", "Run on this computer as you, with your files and network", "Use your secret “TOKEN”"}, "a new secret first");
  const cfg::CodeItem two_secrets = Item(more_secrets);
  Equal(Lines(cfg::DescribeCodeItem(&script_item, two_secrets).no_longer), {}, "and nothing dropped");
  Equal(Lines(cfg::DescribeCodeItem(&two_secrets, script_item).no_longer), {"Use your secret “OTHER”"}, "a secret taken away");

  // History: a site named without a permission.
  In named_a = Mod();
  named_a.permissions.history_hosts = {"a.com"};
  const cfg::CodeItem named_a_item = Item(named_a);
  In named_ab = named_a;
  named_ab.permissions.history_hosts = {"a.com", "b.com"};
  Equal(Lines(cfg::DescribeCodeItem(&named_a_item, Item(named_ab)).asks), {"+ Ask about your history on b.com", "Ask about your history on a.com"}, "a new site named alone");
  // A permission that was there, taken away, leaves its site as a line of its own, and that line is new.
  In holds = Mod();
  holds.permissions.optional = {"history.visited"};
  holds.permissions.history_hosts = {"a.com"};
  const cfg::CodeItem holds_item = Item(holds);
  Equal(Lines(cfg::DescribeCodeItem(&holds_item, named_a_item).asks), {"+ Ask about your history on a.com"}, "a site that was under a permission is new alone");
  Equal(Lines(cfg::DescribeCodeItem(&holds_item, named_a_item).no_longer), {"later: See which pages on a.com you have visited, may ask for later"}, "and the permission is dropped");
  // A history permission that may now ask about more sites marks that permission, and no other.
  In wide_history = Mod();
  wide_history.permissions.optional = {"history.visited"};
  wide_history.permissions.crescent = {"spaces.read"};
  wide_history.permissions.history_hosts = {"a.com"};
  const cfg::CodeItem narrow_history = Item(wide_history);
  wide_history.permissions.history_hosts = {};
  Equal(Lines(cfg::DescribeCodeItem(&narrow_history, Item(wide_history)).asks),
        {"+ later: See which pages on a site you choose you have visited, may ask for later", "See the names of your Spaces"}, "no named site left: only the history permission is new");

  // A new site that sorts before the ones the person knows is named, and the others come after it.
  In many = Mod();
  many.permissions.optional = {"history.visited"};
  many.permissions.history_hosts = {"b.com", "c.com", "d.com", "e.com", "f.com"};
  const cfg::CodeItem five = Item(many);
  many.permissions.history_hosts.insert(many.permissions.history_hosts.begin(), "a.com");
  Equal(Lines(cfg::DescribeCodeItem(&five, Item(many)).asks), {"+ later: See which pages on a.com, b.com, c.com, d.com, e.com and 1 more sites you have visited, may ask for later"},
        "the new site is first, once");

  // What is taken away is told: scope lines, and what moved between required and optional is not.
  In frames = Boost();
  frames.match->frames = "all";
  frames.match->world = "main";
  const cfg::CodeItem frames_item = Item(frames);
  Equal(Lines(cfg::DescribeCodeItem(&frames_item, Item(Boost())).no_longer), {"Work in every frame of those pages", "Run in the page's own JavaScript world"}, "scope lines taken away");
  In required = Mod();
  required.permissions.hosts = {"https://A.com/y"};
  required.permissions.chrome = {"storage"};
  required.permissions.crescent = {"spaces.read"};
  In optional = Mod();
  optional.permissions.optional_hosts = {"https://A.com/x"};
  optional.permissions.optional_chrome = {"storage"};
  optional.permissions.optional = {"spaces.read"};
  const cfg::CodeItem required_item = Item(required), optional_item = Item(optional);
  Equal(Lines(cfg::DescribeCodeItem(&required_item, optional_item).no_longer), {}, "nothing is dropped when it only became optional");
  Equal(Lines(cfg::DescribeCodeItem(&optional_item, required_item).no_longer), {}, "nor when it only became required");
  Equal(Lines(cfg::DescribeCodeItem(&required_item, Item(Mod())).no_longer),
        {"See the names of your Spaces", "No longer lists site permission https://A.com/y", "Keep its own data"}, "but is when it goes");
  Equal(Lines(cfg::DescribeCodeItem(&optional_item, Item(Mod())).no_longer),
        {"later: See the names of your Spaces, may ask for later", "later: Keep its own data, may ask for later",
         "later: No longer lists optional site permission https://A.com/x"},
        "an optional declaration that goes");

  // Content scripts that go: a pattern once, and one that stays in another declaration is not dropped, wherever it sorts.
  cfg::ContentScript top = Content({"https://p.com/*", "https://z.com/*"});
  cfg::ContentScript deep = Content({"https://p.com/*"});
  deep.all_frames = true;
  In both_scripts = Mod();
  both_scripts.permissions.content_scripts = {top, deep};
  const cfg::CodeItem both_item = Item(both_scripts);
  Equal(Lines(cfg::DescribeCodeItem(&both_item, Item(Mod())).no_longer),
        {"No longer lists content script pattern https://p.com/*", "No longer lists content script pattern https://z.com/*"}, "a pattern of two declarations is dropped once");
  cfg::ContentScript late = Content({"https://z.com/*"});
  late.all_frames = true;
  cfg::ContentScript early = Content({"https://a.com/*"});
  In kept = Mod();
  kept.permissions.content_scripts = {late, early};
  const cfg::CodeItem kept_item = Item(kept);
  cfg::ContentScript was = Content({"https://a.com/*", "https://z.com/*"});
  In before_kept = Mod();
  before_kept.permissions.content_scripts = {was};
  const cfg::CodeItem before_kept_item = Item(before_kept);
  Equal(Lines(cfg::DescribeCodeItem(&before_kept_item, kept_item).no_longer), {}, "patterns that stay in other declarations are not dropped");

  // Patterns that stay among the others of another declaration are found wherever they sort.
  cfg::ContentScript only_m = Content({"https://m.com/*"});
  cfg::ContentScript az = Content({"https://a.com/*", "https://z.com/*"});
  In split = Mod();
  split.permissions.content_scripts = {only_m, az};
  In whole = Mod();
  whole.permissions.content_scripts = {Content({"https://a.com/*", "https://m.com/*", "https://z.com/*"})};
  const cfg::CodeItem whole_item = Item(whole);
  Equal(Lines(cfg::DescribeCodeItem(&whole_item, Item(split)).no_longer), {}, "unsorted declarations still find a pattern that stays");
  Check(!cfg::CompareCodeItems(&whole_item, Item(split)).permissions_grew, "and are covered");

  // Only a declaration that reaches further is told about, against the one it grew from.
  cfg::ContentScript in_frames = Content({"https://a.com/*"});
  in_frames.all_frames = true;
  cfg::ContentScript in_top = Content({"https://a.com/*", "https://b.com/*"});
  In grown_from = Mod();
  grown_from.permissions.content_scripts = {in_frames, in_top};
  const cfg::CodeItem grown_from_item = Item(grown_from);
  in_top.matches.push_back("https://c.com/*");
  grown_from.permissions.content_scripts = {in_frames, in_top};
  Equal(cfg::CompareCodeItems(&grown_from_item, Item(grown_from)).match_changes, {"A content script now also matches pattern https://c.com/*"},
        "a declaration that is covered is not told about");

  // The lists of a declaration are sorted and without repeats, each of them, and each is checked.
  cfg::ContentScript untidy = Content({"https://b.com/*", "https://a.com/*", "https://b.com/*"});
  untidy.exclude_matches = {"https://b.com/x", "https://b.com/a", "https://b.com/x"};
  untidy.include_globs = {"*/z", "*/y", "*/z"};
  untidy.exclude_globs = {"*/q", "*/p", "*/q"};
  In untidy_input = Mod();
  untidy_input.permissions.content_scripts = {untidy};
  const cfg::CodeItem tidy_item = Item(untidy_input);
  const cfg::ContentScript& tidy = tidy_item.permissions.content_scripts[0];
  Equal(tidy.matches, {"https://a.com/*", "https://b.com/*"}, "matches sorted, once");
  Equal(tidy.exclude_matches, {"https://b.com/a", "https://b.com/x"}, "exclude_matches sorted, once");
  Equal(tidy.include_globs, {"*/y", "*/z"}, "include_globs sorted, once");
  Equal(tidy.exclude_globs, {"*/p", "*/q"}, "exclude_globs sorted, once");
  for (const std::function<void(cfg::ContentScript&)>& spoil : std::vector<std::function<void(cfg::ContentScript&)>>{
           [](cfg::ContentScript& s) { s.matches.push_back("a\nb"); }, [](cfg::ContentScript& s) { s.exclude_matches.push_back("a\nb"); },
           [](cfg::ContentScript& s) { s.include_globs.push_back("a\nb"); }, [](cfg::ContentScript& s) { s.exclude_globs.push_back("a\nb"); }}) {
    cfg::ContentScript bad = Content({"https://a.com/*"});
    spoil(bad);
    In bad_input = Mod();
    bad_input.permissions.content_scripts = {bad};
    Refused(bad_input, "control or invisible", "a bad entry in each list of a declaration");
  }
  // Only a mod has content scripts, even in an item that was not built here.
  cfg::CodeItem handmade = Item(Script());
  const std::string without = cfg::CodePermissionsHash(handmade);
  handmade.permissions.content_scripts = {Content({"https://a.com/*"})};
  Check(cfg::CodePermissionsHash(handmade) == without, "the permissions of a script have no content scripts");

  // A change to the other lists beside a widened history is not marked.
  In holds_two = Mod();
  holds_two.permissions.crescent = {"spaces.read"};
  holds_two.permissions.optional = {"history.visited"};
  holds_two.permissions.history_hosts = {"a.com"};
  const cfg::CodeItem holds_two_item = Item(holds_two);
  holds_two.permissions.history_hosts = {"a.com", "b.com"};
  Equal(Lines(cfg::DescribeCodeItem(&holds_two_item, Item(holds_two)).asks),
        {"+ later: See which pages on b.com and a.com you have visited, may ask for later", "See the names of your Spaces"}, "the other permission is not new");
}

// ---- A great many long patterns ----

void Crowd() {
  const std::string shared = "https://example.com/" + std::string(440, 'p') + "/";
  std::vector<std::string> patterns;
  for (int i = 0; i < 500; ++i) {
    std::string number = std::to_string(i);
    patterns.push_back(shared + std::string(3 - number.size(), '0') + number + "/*");
  }
  cfg::CodeItemInput before = Mod();
  before.permissions.content_scripts = {Content(std::vector<std::string>(patterns.begin(), patterns.begin() + 499))};
  cfg::CodeItemInput after = Mod();
  after.permissions.content_scripts = {Content(patterns)};
  // The new pattern sorts first, in the middle and last.
  for (const size_t drop : {size_t(0), size_t(250), size_t(499)}) {
    cfg::CodeItemInput from = before;
    from.permissions.content_scripts[0].matches = patterns;
    from.permissions.content_scripts[0].matches.erase(from.permissions.content_scripts[0].matches.begin() + static_cast<std::ptrdiff_t>(drop));
    const cfg::CodeItem approved = Item(from);
    const cfg::CodePrompt prompt = cfg::DescribeCodeItem(&approved, Item(after));
    Check(prompt.asks.size() == 500, "every pattern has its line");
    Check(!prompt.asks.empty() && prompt.asks[0].is_new && prompt.asks[0].name == patterns[drop], "the new line is the first, whatever its place in the list");
    Check(std::count_if(prompt.asks.begin(), prompt.asks.end(), [](const cfg::CodeAsk& ask) { return ask.is_new; }) == 1, "and the only one new");
    Check(prompt.asks.size() > 1 && prompt.asks[1].name == (drop == 0 ? patterns[1] : patterns[0]), "the others keep their order");
    Check(prompt.no_longer.empty(), "nothing is dropped");
  }
  // The same with a boost's sites, hosts and paths.
  cfg::CodeItemInput boost = Boost();
  boost.match->sites.clear();
  for (int i = 0; i < 499; ++i) boost.match->sites.push_back("s" + std::to_string(100 + i) + ".example.com");
  const cfg::CodeItem approved_boost = Item(boost);
  boost.match->sites.push_back("zzz.example.com");
  const cfg::CodePrompt prompt = cfg::DescribeCodeItem(&approved_boost, Item(boost));
  Check(prompt.asks.size() == 501 && prompt.asks[0].is_new && prompt.asks[0].name == "zzz.example.com", "a new site first among 499");
  Check(prompt.runs_inside.starts_with("Runs inside pages on zzz.example.com, s100.example.com"), "also in what it runs inside: " + prompt.runs_inside.substr(0, 90));
  // The change itself is in the lists.
  const cfg::CodeChange change = cfg::CompareCodeItems(&approved_boost, Item(boost));
  Equal(change.match_added.sites, {"zzz.example.com"}, "the change names it");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s <code_item_vectors.json> <canonical-json.json>\n", argv[0]);
    return 2;
  }
  Vectors(argv[1]);
  Canonical(argv[2]);
  Ids();
  Paths();
  Trees();
  Limits();
  MatchAndPermissions();
  Hashes();
  Parsing();
  Comparing();
  Widening();
  Prompt();
  Hostile();
  Invisible();
  ContentScripts();
  HostGrants();
  PortsKeptApart();
  Containment();
  Patterns();
  Crowd();
  Followups();
  std::printf("code item: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
