// Copyright 2026 Crescent Authors. MIT License.
// What the tests of the config folder's history (config_history_test.cc) and of its undo (config_undo_test.cc) share: checks, real files in a temporary folder, and a look at a store.
#pragma once

#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "native/core/config/config_history.h"
#include "native/core/config/migrations.h"
#include "native/core/fs/fs.h"

namespace history_test {

using namespace crescent::config;
namespace fs = crescent::fs;


inline int g_checks = 0, g_failures = 0;

inline void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 60) std::fprintf(stderr, "FAIL %s\n", what.substr(0, 900).c_str());
  }
}
inline void Equal(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + "\n  got:  " + got + "\n  want: " + want); }
inline bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// ---- Files ----

inline void Run(const std::string& command) {
  if (std::system(command.c_str()) != 0) {
    std::fprintf(stderr, "failed: %s\n", command.c_str());
    std::exit(2);
  }
}
inline void Remove(const std::string& path) {
  std::error_code error;
  std::filesystem::remove_all(path, error);
}
inline void MakeDirs(const std::string& path) {
  for (size_t at = path.find('/', 1); at != std::string::npos; at = path.find('/', at + 1)) mkdir(path.substr(0, at).c_str(), 0755);
  mkdir(path.c_str(), 0755);
}
inline void Write(const std::string& path, const std::string& text) {
  MakeDirs(path.substr(0, path.find_last_of('/')));
  std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}
inline std::string Read(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
inline bool There(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0;
}
inline unsigned ModeOf(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0 ? static_cast<unsigned>(info.st_mode & 07777) : 0;
}
// Every file below `path`, relative, with its bytes. A folder ends in "/", a link is "-> target".
inline void Collect(const std::string& path, const std::string& below, std::map<std::string, std::string>* out) {
  for (const std::string& name : fs::ListEntries(path).names) {
    const std::string full = path + "/" + name, relative = below.empty() ? name : below + "/" + name;
    switch (fs::KindOf(full)) {
      case fs::PathKind::kFolder:
        (*out)[relative + "/"] = "";
        Collect(full, relative, out);
        break;
      case fs::PathKind::kLink: (*out)[relative] = "-> link"; break;
      default: (*out)[relative] = Read(full);
    }
  }
}
inline std::map<std::string, std::string> Tree(const std::string& path) {
  std::map<std::string, std::string> out;
  Collect(path, "", &out);
  return out;
}

inline std::string g_root;
inline int g_number = 0;

// A flush takes milliseconds and shows a test nothing: here none is made. That each is asked for at its time is tested through the hook.
inline int Quick(const std::string& op) { return op == "fsync" ? fs::kFlushedForTesting : 0; }
// Whether a call changes something on the disk. A stop before one that only reads is a stop before the next one that does.
inline bool Changes(const std::string& op) {
  for (const char* name : {"write", "rename", "exchange", "unlink", "rmdir", "mkdir", "chmod", "symlink", "link", "truncate", "fsync"}) {
    if (op == name) return true;
  }
  return false;
}
inline const fs::FaultHook g_quick = [](const std::string& op, const std::string&) { return Quick(op); };

// A data folder and a config folder of its own.
struct Place {
  Place() : root(g_root + "/" + std::to_string(++g_number)), data(root + "/data"), config(root + "/config"), store(data + "/config-history"), index(store + "/index.jsonl") {
    MakeDirs(data);
    MakeDirs(config);
  }
  void Put(const std::string& path, const std::string& text) const { Write(config + "/" + path, text); }
  void Drop(const std::string& path) const { Remove(config + "/" + path); }
  std::string root, data, config, store, index;
};

// The time of the tests, one for the whole run: a little after every file that they make. A function, and not a constant of the namespace: such a one gets its value when the program
// starts, in an order that nobody promises, and another constant that is made from it can get a zero.
inline int64_t Now() {
  static const int64_t now = static_cast<int64_t>(time(nullptr)) + 1000;
  return now;
}
inline int64_t NowMs() { return Now() * 1000; }
inline constexpr int64_t kDay = 24 * 60 * 60;

inline std::string Hash(const std::string& text) { return Sha256Hex(text); }
inline std::string Show(const HistoryVersion& version) {
  switch (version.kind) {
    case HistoryVersion::Kind::kAbsent: return "-";
    case HistoryVersion::Kind::kKept: return "kept";
    case HistoryVersion::Kind::kHeld: return std::string("held:") + HistoryHeldText(version.held);
    case HistoryVersion::Kind::kMod: return "mod";
  }
  return "?";
}
inline std::string ShowState(const HistoryState& state) {
  std::string out;
  for (const auto& [path, version] : state) out += path + "=" + Show(version) + ";";
  return out;
}
// "settings a.toml:-/kept, ..." of a change.
inline std::string ShowLine(const HistoryLine* line) {
  if (line == nullptr) return "none";
  std::string out = line->base ? "base" : HistorySourceName(line->source);
  for (const HistoryFile& file : line->files) out += " " + file.path + ":" + Show(file.before) + "/" + Show(file.after);
  return out;
}
// The texts of a state, or a word for what is not kept.
inline std::map<std::string, std::string> Texts(const Place& place, const HistoryState& state) {
  std::map<std::string, std::string> out;
  for (const auto& [path, version] : state) {
    const HistoryText text = ReadHistoryVersion(place.data, version);
    out[path] = text.status == HistoryText::Status::kOk ? text.text : "<" + Show(version) + ">";
  }
  return out;
}

inline const std::string& Token() {  // the shape of a token, and nobody's
  static const std::string token = "ghp_" + std::string(18, 'a') + std::string(18, '7');
  return token;
}
inline const std::string& SecretText() {
  static const std::string text = "[x]\ntoken = \"" + Token() + "\"\n";
  return text;
}

// The store is whole: it reads, every version that a line names is there with the bytes of its name, and nothing else is.
inline void CheckWhole(const Place& place, const std::string& what, bool swept = true) {
  const HistoryRead read = ReadHistory(place.data);
  Check(read.status == HistoryRead::Status::kOk, what + ": the history reads: " + read.why);
  std::set<std::string> named;
  for (const HistoryLine& line : read.index.lines()) {
    for (const HistoryFile& file : line.files) {
      for (const HistoryVersion* version : {&file.before, &file.after}) {
        if (version->kind != HistoryVersion::Kind::kKept) continue;
        named.insert(version->id);
        Check(ReadHistoryVersion(place.data, *version).status == HistoryText::Status::kOk, what + ": " + file.path + " of " + std::to_string(line.n) + " is there");
      }
    }
  }
  for (const std::string& name : fs::ListEntries(place.store + "/objects").names) {
    if (swept) Check(named.contains(name), what + ": nothing else is in objects/: " + name);
    Check(ModeOf(place.store + "/objects/" + name) == 0600, what + ": an object is private");
  }
  if (swept) Check(fs::ListEntries(place.store).names == std::vector<std::string>({"index.jsonl", "objects"}), what + ": nothing else is in the store");
  Check(ModeOf(place.store) == 0700 && ModeOf(place.store + "/objects") == 0700 && ModeOf(place.index) == 0600, what + ": the store is private");
}

// Runs the tests in a temporary folder of their own. What a test needs often is quick: see Quick.
inline int RunTests(const char* name, const std::function<void()>& tests) {
  std::string pattern = std::string(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp") + "/crescent-" + name + "-XXXXXX";
  if (!mkdtemp(pattern.data())) return 2;
  g_root = fs::Canonical(pattern);
  if (!fs::FaultsAvailable()) {
    std::fprintf(stderr, "this test needs the fault hook\n");
    return 2;
  }
  umask(022);
  Check(Now() > 1700000000 && Now() == NowMs() / 1000 && Token().size() == 40 && Has(SecretText(), Token()), "the time and the texts of the tests are there");
  {
    const fs::ScopedFaults faults(&g_quick);
    tests();
  }
  Remove(g_root);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}

// CRESCENT_LONG_TESTS=1: the random runs are as long as they were when this was written, and not a short piece of them.
inline bool Long() { return getenv("CRESCENT_LONG_TESTS") != nullptr; }

// How long each test took, with CRESCENT_TEST_TIMES=1.
inline void Timed(const char* name, void (*test)()) {
  const std::time_t begin = time(nullptr);
  test();
  if (getenv("CRESCENT_TEST_TIMES")) std::fprintf(stderr, "%4lld s  %s\n", static_cast<long long>(time(nullptr) - begin), name);
}

}  // namespace history_test
