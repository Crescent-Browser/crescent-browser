// Copyright 2026 Crescent Authors. MIT License.
// Tests for the portable half of the config loader (loader.h): folder rules for every operating system, the two layers of a file and the fail-soft rule,
// config-status.json, the status line, and what a write does to a user file's text. No file system is touched here; the browser's smoke tests do that.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "native/core/config/loader.h"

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

std::string Show(const std::string& s) { return s; }
std::string Show(const char* s) { return s; }
std::string Show(int64_t v) { return std::to_string(v); }

template <typename A, typename B>
void CheckEq(const A& got, const B& want, const std::string& what) {
  const bool ok = got == want;
  Check(ok, what);
  if (!ok) std::fprintf(stderr, "    got:  %s\n    want: %s\n", Show(got).c_str(), Show(want).c_str());
}

FolderInputs Inputs(Os os) {
  FolderInputs in;
  in.os = os;
  return in;
}

// Where Omarchy keeps its state (Follow Omarchy, issue #281).
void TestOmarchyFolder() {
  g_section = "omarchy folder";
  OmarchyInputs in;
  in.os = Os::kLinux;
  in.home = "/home/ada";
  FolderResult r = ResolveOmarchyFolder(in);
  Check(r.ok && r.source == FolderSource::kHome, "the default");
  CheckEq(r.path, "/home/ada/.local/state/omarchy", "under $HOME");
  in.xdg_state_home = "/home/ada/state";
  CheckEq(ResolveOmarchyFolder(in).path, "/home/ada/state/omarchy", "XDG_STATE_HOME");
  for (const char* unset : {"", "state"}) {
    in.xdg_state_home = unset;
    CheckEq(ResolveOmarchyFolder(in).path, "/home/ada/.local/state/omarchy", std::string("not absolute, not used: ") + unset);
  }
  in.switch_dir = "/tmp/fake/";
  r = ResolveOmarchyFolder(in);
  Check(r.ok && r.source == FolderSource::kSwitch, "the switch");
  CheckEq(r.path, "/tmp/fake", "replaces the whole root");
  for (const char* bad : {"", "relative/dir", "/", "/home/ada"}) {
    in.switch_dir = bad;
    r = ResolveOmarchyFolder(in);
    Check(!r.ok && r.path.empty() && r.error.find("--omarchy-state-dir") != std::string::npos, std::string("refused, never the real folder: ") + bad + " " + r.error);
  }
  in.switch_dir = std::nullopt;
  in.xdg_state_home = std::nullopt;
  in.home = std::nullopt;
  Check(!ResolveOmarchyFolder(in).ok, "no $HOME");
}

void TestFolder() {
  g_section = "folder";
  {  // defaults
    FolderInputs in = Inputs(Os::kMac);
    in.home = "/mac-home/ada";
    FolderResult r = ResolveConfigFolder(in);
    Check(r.ok, "mac default ok");
    CheckEq(r.path, "/mac-home/ada/.config/crescent", "mac default path");
    Check(r.source == FolderSource::kHome, "mac default source");
    in.os = Os::kLinux;
    CheckEq(ResolveConfigFolder(in).path, "/mac-home/ada/.config/crescent", "linux default path");
    in.home = "/home/ada/";
    CheckEq(ResolveConfigFolder(in).path, "/home/ada/.config/crescent", "trailing slash on $HOME");
  }
  {  // XDG
    FolderInputs in = Inputs(Os::kLinux);
    in.home = "/home/ada";
    in.xdg_config_home = "/home/ada/cfg";
    FolderResult r = ResolveConfigFolder(in);
    CheckEq(r.path, "/home/ada/cfg/crescent", "xdg path");
    Check(r.source == FolderSource::kXdgConfigHome, "xdg source");
    in.xdg_config_home = "cfg";  // relative: ignored, as the XDG specification says
    r = ResolveConfigFolder(in);
    CheckEq(r.path, "/home/ada/.config/crescent", "relative xdg ignored");
    in.xdg_config_home = "";
    CheckEq(ResolveConfigFolder(in).path, "/home/ada/.config/crescent", "empty xdg ignored");
    in.xdg_config_home = std::nullopt;
    in.home = std::nullopt;
    r = ResolveConfigFolder(in);
    Check(!r.ok && !r.error.empty(), "no home, no xdg: refused");
    in.home = "relative/home";
    Check(!ResolveConfigFolder(in).ok, "relative $HOME refused");
  }
  {  // override precedence
    FolderInputs in = Inputs(Os::kMac);
    in.home = "/mac-home/ada";
    in.env_dir = "/tmp/env-dir";
    FolderResult r = ResolveConfigFolder(in);
    CheckEq(r.path, "/tmp/env-dir", "env override");
    Check(r.source == FolderSource::kEnvironment, "env source");
    in.switch_dir = "/tmp/switch-dir/";
    r = ResolveConfigFolder(in);
    CheckEq(r.path, "/tmp/switch-dir", "switch beats env, trailing slash trimmed");
    Check(r.source == FolderSource::kSwitch, "switch source");
    in.switch_dir = "/";
    Check(!ResolveConfigFolder(in).ok, "the root is refused as a folder (see below)");
  }
  {  // present-but-empty overrides are refused, never the real folder; empty XDG is still "not set"
    FolderInputs in = Inputs(Os::kMac);
    in.home = "/mac-home/ada";
    in.switch_dir = "";
    FolderResult r = ResolveConfigFolder(in);
    Check(!r.ok && r.path.empty() && r.source == FolderSource::kSwitch, "an empty switch is refused");
    Check(r.error.find("--crescent-config-dir") != std::string::npos && r.error.find("empty") != std::string::npos, "and says it is empty");
    in.env_dir = "/tmp/env-dir";
    Check(!ResolveConfigFolder(in).ok, "an empty switch is not rescued by a good env value");
    in.switch_dir = std::nullopt;
    in.env_dir = "";
    r = ResolveConfigFolder(in);
    Check(!r.ok && r.path.empty() && r.source == FolderSource::kEnvironment && r.error.find("CRESCENT_CONFIG_DIR") != std::string::npos, "an empty CRESCENT_CONFIG_DIR is refused");
    in.env_dir = std::nullopt;
    in.xdg_config_home = "";
    CheckEq(ResolveConfigFolder(in).path, "/mac-home/ada/.config/crescent", "an empty XDG_CONFIG_HOME is not set");
    Check(ResolveConfigFolder(in).ok, "and the default applies");
  }
  {  // the root of the disk and the home folder are refused
    FolderInputs in = Inputs(Os::kLinux);
    in.home = "/home/ada";
    for (const char* bad : {"/", "//", "///"}) {
      in.switch_dir = bad;
      FolderResult r = ResolveConfigFolder(in);
      Check(!r.ok && r.path.empty() && r.error.find("root") != std::string::npos, std::string("the root is refused: ") + bad);
    }
    in.switch_dir = std::nullopt;
    for (const char* bad : {"/home/ada", "/home/ada/", "/home/ada//"}) {
      in.env_dir = bad;
      FolderResult r = ResolveConfigFolder(in);
      Check(!r.ok && r.path.empty() && r.error.find("home folder") != std::string::npos, std::string("$HOME is refused: ") + bad);
    }
    in.env_dir = "/home/ada/crescent-test";
    Check(ResolveConfigFolder(in).ok, "a folder inside $HOME is fine");
    in.env_dir = "/home/adam";
    Check(ResolveConfigFolder(in).ok, "a sibling of $HOME with the same prefix is fine");
    in.home = std::nullopt;
    in.env_dir = "/home/ada";
    Check(ResolveConfigFolder(in).ok, "with no $HOME there is nothing to compare with");
    FolderInputs win = Inputs(Os::kWindows);
    win.appdata = "C:\\People\\ada\\AppData\\Roaming";
    win.env_dir = "C:\\";
    Check(!ResolveConfigFolder(win).ok, "a drive root is refused on windows");
    win.env_dir = "C:/";
    Check(!ResolveConfigFolder(win).ok, "a drive root with a forward slash is refused");
    win.env_dir = "";
    Check(!ResolveConfigFolder(win).ok, "an empty override is refused on windows");
  }
  {  // relative overrides are refused and never fall through
    FolderInputs in = Inputs(Os::kLinux);
    in.home = "/home/ada";
    in.switch_dir = "relative/dir";
    FolderResult r = ResolveConfigFolder(in);
    Check(!r.ok, "relative switch refused");
    Check(r.path.empty(), "relative switch gives no path (never the real folder)");
    Check(r.error.find("--crescent-config-dir") != std::string::npos, "the error names the switch");
    in.switch_dir = std::nullopt;
    in.env_dir = "./here";
    r = ResolveConfigFolder(in);
    Check(!r.ok && r.error.find("CRESCENT_CONFIG_DIR") != std::string::npos, "relative env refused, names the variable");
    in.env_dir = "~/dir";
    Check(!ResolveConfigFolder(in).ok, "a tilde is not absolute");
    in.env_dir = std::string("/a\0b", 4);
    Check(!ResolveConfigFolder(in).ok, "a NUL byte is refused");
    in.env_dir = std::nullopt;
    in.switch_dir = "relative";
    in.env_dir = "/abs";
    Check(!ResolveConfigFolder(in).ok, "a bad switch is not rescued by a good env value");
  }
  {  // Windows
    FolderInputs in = Inputs(Os::kWindows);
    in.appdata = "C:\\People\\ada\\AppData\\Roaming";
    FolderResult r = ResolveConfigFolder(in);
    Check(r.ok, "windows default ok");
    CheckEq(r.path, "C:\\People\\ada\\AppData\\Roaming\\Crescent\\config", "windows default path");
    Check(r.source == FolderSource::kAppData, "appdata source");
    in.appdata = "C:\\People\\ada\\AppData\\Roaming\\";
    CheckEq(ResolveConfigFolder(in).path, "C:\\People\\ada\\AppData\\Roaming\\Crescent\\config", "trailing backslash");
    in.xdg_config_home = "/ignored";
    in.home = "/ignored";
    CheckEq(ResolveConfigFolder(in).path, "C:\\People\\ada\\AppData\\Roaming\\Crescent\\config", "xdg and home are not used on windows");
    in.appdata = std::nullopt;
    Check(!ResolveConfigFolder(in).ok, "no appdata: refused");
    in.appdata = "Roaming";
    Check(!ResolveConfigFolder(in).ok, "relative appdata refused");
    in.env_dir = "D:/crescent-test/";
    CheckEq(ResolveConfigFolder(in).path, "D:/crescent-test", "windows env override, forward slashes accepted");
    in.env_dir = "D:\\";
    Check(!ResolveConfigFolder(in).ok, "a drive root is refused as a folder");
    in.env_dir = "D:\\crescent";
    CheckEq(ResolveConfigFolder(in).path, "D:\\crescent", "a folder on a drive is fine");
    in.env_dir = "\\\\server\\share\\crescent";
    Check(ResolveConfigFolder(in).ok, "UNC path is absolute");
    in.env_dir = "\\rooted";
    Check(!ResolveConfigFolder(in).ok, "\\rooted is not absolute");
    in.env_dir = "D:rel";
    Check(!ResolveConfigFolder(in).ok, "D:rel is not absolute");
  }
  Check(IsAbsolutePath(Os::kMac, "/a"), "abs posix");
  Check(!IsAbsolutePath(Os::kMac, "C:\\a"), "a drive path is not absolute on posix");
  Check(!IsAbsolutePath(Os::kMac, ""), "empty is not absolute");
  Check(IsKnownFile("settings.toml") && IsKnownFile("keybindings.toml") && IsKnownFile("links.toml"), "known files");
  Check(!IsKnownFile("../settings.toml") && !IsKnownFile("other.toml") && !IsKnownFile(""), "unknown files");
}

UserRead Content(std::string text, bool symlink = false) {
  UserRead r;
  r.kind = UserRead::Kind::kContent;
  r.text = std::move(text);
  r.symlink = symlink;
  return r;
}
UserRead Kind(UserRead::Kind kind, bool symlink = false) {
  UserRead r;
  r.kind = kind;
  r.symlink = symlink;
  return r;
}

void TestLayers() {
  g_section = "layers";
  const std::string defaults = "# shipped\n[appearance]\ncompact = false\nscale = 1\n[sidebar]\nwidth = 240\n";
  {  // no user file
    LayerInput in;
    in.name = "settings.toml";
    in.defaults_text = defaults;
    in.user = Kind(UserRead::Kind::kMissing);
    LayerOutput out = LoadLayer(in);
    Check(out.status.state == FileState::kMissing, "missing state");
    Check(!out.user_layer.has_value(), "missing: no user layer");
    CheckEq(out.merged.GetInteger({"sidebar", "width"}).value_or(-1), int64_t{240}, "default shows through");
  }
  {  // a thin user file overrides only what it names
    LayerInput in;
    in.name = "settings.toml";
    in.defaults_text = defaults;
    in.user = Content("[appearance]\ncompact = true\n");
    LayerOutput out = LoadLayer(in);
    Check(out.status.state == FileState::kOk && !out.status.symlink, "ok state");
    Check(out.user_layer.has_value(), "user layer kept");
    Check(out.merged.GetBool({"appearance", "compact"}) == std::optional<bool>(true), "user value wins");
    Check(out.merged.GetInteger({"appearance", "scale"}) == std::optional<int64_t>(1), "untouched default stays");
    Check(out.merged.GetInteger({"sidebar", "width"}) == std::optional<int64_t>(240), "other table stays");
  }
  {  // a symlink that parses
    LayerInput in;
    in.name = "settings.toml";
    in.defaults_text = defaults;
    in.user = Content("[sidebar]\nwidth = 300\n", true);
    LayerOutput out = LoadLayer(in);
    Check(out.status.state == FileState::kSymlink && out.status.symlink, "symlink state");
    Check(out.merged.GetInteger({"sidebar", "width"}) == std::optional<int64_t>(300), "a symlinked file is read");
  }
  {  // fail soft: first load, no last good layer
    LayerInput in;
    in.name = "settings.toml";
    in.defaults_text = defaults;
    in.user = Content("[appearance\ncompact = true\n");
    LayerOutput out = LoadLayer(in);
    Check(out.status.state == FileState::kError, "error state");
    Check(out.status.error.line == 1 && out.status.error.column > 0 && !out.status.error.message.empty(), "error has a place and a message");
    Check(!out.user_layer.has_value(), "first load: no user layer");
    Check(out.merged.GetBool({"appearance", "compact"}) == std::optional<bool>(false), "defaults keep working");
  }
  {  // fail soft: the last good layer stays
    LayerInput first;
    first.name = "settings.toml";
    first.defaults_text = defaults;
    first.user = Content("[appearance]\ncompact = true\n");
    LayerOutput good = LoadLayer(first);
    LayerInput in;
    in.name = "settings.toml";
    in.defaults_text = defaults;
    in.user = Content("[appearance]\ncompact = \n");
    in.last_good_user = good.user_layer ? &*good.user_layer : nullptr;
    LayerOutput out = LoadLayer(in);
    Check(out.status.state == FileState::kError, "second: error");
    Check(out.user_layer.has_value(), "last good layer kept");
    Check(out.merged.GetBool({"appearance", "compact"}) == std::optional<bool>(true), "the last good values still apply");
    // the same error twice compares equal (the caller logs only changes)
    LayerOutput again = LoadLayer(in);
    Check(again.status == out.status, "the same error is the same status");
    in.user = Content("[appearance]\n\ncompact = \n");
    Check(LoadLayer(in).status != out.status, "a different error is a different status");
    // and recovery
    in.user = Content("[appearance]\ncompact = false\n");
    LayerOutput fixed = LoadLayer(in);
    Check(fixed.status.state == FileState::kOk, "recovers");
    Check(fixed.merged.GetBool({"appearance", "compact"}) == std::optional<bool>(false), "recovered value");
    // the file is deleted: the layer goes
    in.user = Kind(UserRead::Kind::kMissing);
    LayerOutput gone = LoadLayer(in);
    Check(gone.status.state == FileState::kMissing && !gone.user_layer.has_value(), "a deleted file drops its layer");
  }
  {  // a symlink that is broken: error and symlink flag
    LayerInput in;
    in.name = "settings.toml";
    in.defaults_text = defaults;
    in.user = Content("= nope", true);
    LayerOutput out = LoadLayer(in);
    Check(out.status.state == FileState::kError && out.status.symlink, "broken symlinked file: error, still flagged");
  }
  {  // unreadable and too large keep the last good layer
    LayerOutput good;
    {
      LayerInput first;
      first.name = "links.toml";
      first.user = Content("a = 1\n");
      good = LoadLayer(first);
    }
    for (auto kind : {UserRead::Kind::kUnreadable, UserRead::Kind::kTooLarge}) {
      LayerInput in;
      in.name = "links.toml";
      in.user = Kind(kind);
      in.last_good_user = &*good.user_layer;
      LayerOutput out = LoadLayer(in);
      Check(out.status.state == (kind == UserRead::Kind::kUnreadable ? FileState::kUnreadable : FileState::kTooLarge), "state for refused read");
      Check(out.merged.GetInteger({"a"}) == std::optional<int64_t>(1), "the last good layer stays");
    }
    LayerInput big;
    big.name = "links.toml";
    big.user = Content(std::string(kMaxUserFileBytes + 1, '#'));
    Check(LoadLayer(big).status.state == FileState::kTooLarge, "oversized text is too_large even when handed over");
    big.user = Content(std::string(kMaxUserFileBytes, '#'));
    Check(LoadLayer(big).status.state == FileState::kOk, "exactly 1 MiB is read");
  }
  {  // a bad shipped default is a bug of the build, not a crash
    LayerInput in;
    in.name = "settings.toml";
    in.defaults_text = "[[[";
    in.user = Content("a = 1\n");
    LayerOutput out = LoadLayer(in);
    Check(!out.status.defaults_error.empty(), "defaults error recorded");
    Check(out.status.state == FileState::kOk, "the user file still loads");
    Check(out.merged.GetInteger({"a"}) == std::optional<int64_t>(1), "user value present");
  }
  {  // no defaults at all
    LayerInput in;
    in.name = "keybindings.toml";
    in.user = Kind(UserRead::Kind::kMissing);
    LayerOutput out = LoadLayer(in);
    Check(out.merged.IsTable() && out.merged.size() == 0, "nothing shipped, nothing set: an empty table");
  }
  {  // an array in the user file replaces the default array (Merge's rule)
    LayerInput in;
    in.name = "links.toml";
    in.defaults_text = "x = [1, 2, 3]\n";
    in.user = Content("x = [9]\n");
    LayerOutput out = LoadLayer(in);
    const Value* x = out.merged.Get({"x"});
    Check(x && x->IsArray() && x->size() == 1, "user array replaces");
  }
  CheckEq(std::string(FileStateName(FileState::kTooLarge)), "too_large", "state name");
}

void TestStatus() {
  g_section = "status";
  {  // the status line: a broken shipped default never reads "All config files loaded"
    FileStatus ok;
    ok.name = "settings.toml";
    ok.state = FileState::kOk;
    FileStatus links;
    links.name = "links.toml";
    links.state = FileState::kMissing;
    CheckEq(SummarizeStatus({ok, links}).text, "All config files loaded", "all loaded");
    links.defaults_error = "cannot be read";
    StatusLine line = SummarizeStatus({ok, links});
    Check(line.kind == StatusLine::Kind::kProblem, "a broken default is a problem");
    CheckEq(line.text, "Crescent's own defaults could not be read (links.toml)", "and says so");
    links.state = FileState::kMissing;
    CheckEq(SummarizeStatus({links}).kind == StatusLine::Kind::kProblem, true, "even when no user file exists");
    FileStatus bad;
    bad.name = "keybindings.toml";
    bad.state = FileState::kError;
    bad.error.line = 2;
    bad.error.message = "oops";
    CheckEq(SummarizeStatus({links, bad}).text, "keybindings.toml, line 2: oops", "a person's own problem is shown first");
    LayerInput in;
    in.name = "settings.toml";
    in.defaults_unreadable = true;
    in.user = UserRead();
    LayerOutput out = LoadLayer(in);
    Check(!out.status.defaults_error.empty() && out.status.state == FileState::kMissing, "an unreadable default is recorded and the file still loads");
    Check(BuildStatusJson({"", false, "", {out.status}}).find("\"defaultsError\": \"cannot be read\"") != std::string::npos, "and the status file says so");
  }
  {
    StatusDocument doc;
    doc.folder = "/home/ada/.config/crescent";
    doc.folder_exists = true;
    FileStatus ok;
    ok.name = "settings.toml";
    ok.state = FileState::kOk;
    FileStatus err;
    err.name = "keybindings.toml";
    err.state = FileState::kError;
    err.error.line = 3;
    err.error.column = 9;
    err.error.message = "expected a value, found \"x\"";
    FileStatus link;
    link.name = "links.toml";
    link.state = FileState::kSymlink;
    link.symlink = true;
    link.read_only = true;
    ok.warnings = {"appearance.tab_size can't be \"huge\"; use compact, default or large", "sidebar.x isn't a Crescent setting"};
    doc.files = {ok, err, link};
    const std::string json = BuildStatusJson(doc);
    const std::string expected =
        "{\n"
        "  \"version\": 1,\n"
        "  \"folder\": \"/home/ada/.config/crescent\",\n"
        "  \"folderExists\": true,\n"
        "  \"files\": [\n"
        "    {\"name\": \"settings.toml\", \"state\": \"ok\", \"symlink\": false, \"readOnly\": false, \"warnings\": [\"appearance.tab_size can't be \\\"huge\\\"; use compact, default or large\", \"sidebar.x isn't a Crescent setting\"]},\n"
        "    {\"name\": \"keybindings.toml\", \"state\": \"error\", \"symlink\": false, \"readOnly\": false, \"error\": {\"line\": 3, \"column\": 9, \"message\": \"expected a value, found \\\"x\\\"\"}, \"warnings\": []},\n"
        "    {\"name\": \"links.toml\", \"state\": \"symlink\", \"symlink\": true, \"readOnly\": true, \"warnings\": []}\n"
        "  ]\n"
        "}\n";
    CheckEq(json, expected, "status json");
  }
  {  // no folder, no files
    StatusDocument doc;
    doc.folder_error = "$HOME is not set to an absolute path";
    const std::string json = BuildStatusJson(doc);
    Check(json.find("\"folder\": null") != std::string::npos, "null folder");
    Check(json.find("\"folderExists\": false") != std::string::npos, "folderExists false");
    Check(json.find("\"folderError\": \"$HOME") != std::string::npos, "folder error");
    Check(json.find("\"files\": []") != std::string::npos, "empty files");
  }
  {  // every state's name, and a defaults error
    StatusDocument doc;
    doc.folder = "/x";
    const FileState states[] = {FileState::kOk, FileState::kMissing, FileState::kError, FileState::kSymlink, FileState::kUnreadable, FileState::kTooLarge};
    for (FileState s : states) {
      FileStatus f;
      f.name = "settings.toml";
      f.state = s;
      doc.files.push_back(f);
    }
    doc.files[0].defaults_error = "line 1: bad";
    const std::string json = BuildStatusJson(doc);
    for (const char* name : {"\"ok\"", "\"missing\"", "\"error\"", "\"symlink\"", "\"unreadable\"", "\"too_large\""})
      Check(json.find(std::string("\"state\": ") + name) != std::string::npos, std::string("has state ") + name);
    Check(json.find("\"defaultsError\": \"line 1: bad\"") != std::string::npos, "defaults error present");
  }
  {  // theme sync: listed only while it is on
    StatusDocument doc;
    Check(BuildStatusJson(doc).find("themeSync") == std::string::npos, "no theme sync: not listed");
    doc.theme_sync = ThemeSyncReport();
    Check(BuildStatusJson(doc).find("\"themeSync\": {\"themes\": []}") != std::string::npos, "on, with nothing to say");
    doc.theme_sync->themes = {{"harbor", true, ""}, {"reef", false, "CANNOT_WRITE", "Can't change \"reef\"."}};
    doc.theme_sync->deletion_waiting = {"a", "b"};
    doc.theme_sync->problem = "a \"problem\"";
    Check(BuildStatusJson(doc).find("\"themeSync\": {\"themes\": [{\"id\": \"harbor\", \"synced\": true}, {\"id\": \"reef\", \"synced\": false, \"reason\": \"CANNOT_WRITE\", \"message\": \"Can't change \\\"reef\\\".\"}], "
                                    "\"deletionWaiting\": [\"a\", \"b\"], \"problem\": \"a \\\"problem\\\"\"}") != std::string::npos,
          "each theme, what waits for the person and the problem: " + BuildStatusJson(doc));
  }
  {  // entry sync: listed only while it is on
    StatusDocument doc;
    Check(BuildStatusJson(doc).find("entrySync") == std::string::npos, "no entry sync: not listed");
    doc.entry_sync = EntrySyncReport();
    Check(BuildStatusJson(doc).find("\"entrySync\": {\"entries\": []}") != std::string::npos, "on, with nothing to say");
    doc.entry_sync->entries = {{"appearance.tab_size", true}, {"peek.dim", false, "HAS_MISTAKE", "A \"mistake\"."}};
    doc.entry_sync->differs = {"sidebar.side", "peek.size"};
    doc.entry_sync->gone = {"appearance.page_frame"};
    doc.entry_sync->arrived = {"cmd.user.docs"};
    doc.entry_sync->problem = "a \"problem\"";
    doc.theme_sync = ThemeSyncReport();
    doc.config_sync = ConfigSyncReport();
    Check(BuildStatusJson(doc).find("\"themeSync\": {\"themes\": []},\n  \"entrySync\": {\"entries\": [{\"id\": \"appearance.tab_size\", \"synced\": true}, {\"id\": \"peek.dim\", \"synced\": false, "
                                    "\"reason\": \"HAS_MISTAKE\", \"message\": \"A \\\"mistake\\\".\"}], \"differs\": [\"sidebar.side\", \"peek.size\"], \"gone\": [\"appearance.page_frame\"], \"arrived\": [\"cmd.user.docs\"], "
                                    "\"problem\": \"a \\\"problem\\\"\"},\n  \"configSync\"") != std::string::npos,
          "each entry, the questions and the problem: " + BuildStatusJson(doc));
  }
  {  // config sync: the link's state, listed only when given, never an account or an email
    StatusDocument doc;
    Check(BuildStatusJson(doc).find("configSync") == std::string::npos, "no config sync: not listed");
    doc.config_sync = ConfigSyncReport();
    Check(BuildStatusJson(doc).find("\"configSync\": {\"link\": \"none\"}") != std::string::npos, "given, nothing judged: none");
    for (const char* link : {"same", "other", "unknown", "none"}) {
      doc.config_sync->link = link;
      Check(BuildStatusJson(doc).find(std::string("\"configSync\": {\"link\": \"") + link + "\"}\n}") != std::string::npos, std::string("the state ") + link + " is the last member");
    }
    doc.config_sync->link = "ot\"her";
    Check(BuildStatusJson(doc).find("\"configSync\": {\"link\": \"ot\\\"her\"}") != std::string::npos, "the text is escaped");
    doc.theme_sync = ThemeSyncReport();
    const std::string both = BuildStatusJson(doc);
    Check(both.find("\"themeSync\"") < both.find("\"configSync\""), "listed after theme sync");
  }
  {  // config sync: the computers of the vault (SPEC 6.14), listed only when there are some
    StatusDocument doc;
    doc.config_sync = ConfigSyncReport();
    doc.config_sync->link = "same";
    Check(BuildStatusJson(doc).find("devices") == std::string::npos, "no computer known: no devices member");
    doc.config_sync->devices.push_back({"AAAAAAAAAAAAAAAAAAAAAA", "macos", "Mac mini", 1, {"themes"}});
    doc.config_sync->devices.push_back({"BBBBBBBBBBBBBBBBBBBBBB", "linux", "ThinkPad \"X\"\n\xe2\x80\x99s", 1, {}});
    doc.config_sync->devices.push_back({"CCCCCCCCCCCCCCCCCCCCCC", "windows", "Desk", 999, {"mods", "themes"}});
    const std::string json = BuildStatusJson(doc);
    Check(json.find("\"configSync\": {\"link\": \"same\", \"devices\": [{\"device\": \"AAAAAAAAAAAAAAAAAAAAAA\", \"os\": \"macos\", \"name\": \"Mac mini\", \"cfg\": 1, \"on\": [\"themes\"]}, "
                     "{\"device\": \"BBBBBBBBBBBBBBBBBBBBBB\", \"os\": \"linux\", \"name\": \"ThinkPad \\\"X\\\"\\n\xe2\x80\x99s\", \"cfg\": 1, \"on\": []}, "
                     "{\"device\": \"CCCCCCCCCCCCCCCCCCCCCC\", \"os\": \"windows\", \"name\": \"Desk\", \"cfg\": 999, \"on\": [\"mods\", \"themes\"]}]}\n}") != std::string::npos,
          "each computer, and the member is the last: " + json);
    Check(json.find("@") == std::string::npos, "no email address in it");
  }
  {  // an email-like name is not written into config-status.json
    Check(StatusDeviceName("ada@example.com") == "Computer" && StatusDeviceName("Ada <ada@example.test>") == "Computer" && StatusDeviceName("") == "Computer", "an email, and a blank name, are Computer");
    Check(StatusDeviceName("Desk") == "Desk" && StatusDeviceName("Mac mini") == "Mac mini", "a name that is not an email is kept");
    StatusDocument doc;
    doc.config_sync = ConfigSyncReport();
    doc.config_sync->link = "same";
    doc.config_sync->devices.push_back({"AAAAAAAAAAAAAAAAAAAAAA", "macos", "ada@example.com", 1, {"themes"}});
    doc.config_sync->devices.push_back({"BBBBBBBBBBBBBBBBBBBBBB", "linux", "Ada <ada@example.test>", 1, {}});
    doc.config_sync->devices.push_back({"CCCCCCCCCCCCCCCCCCCCCC", "windows", "Desk", 1, {}});
    const std::string json = BuildStatusJson(doc);
    Check(json.find("ada@") == std::string::npos && json.find('@') == std::string::npos, "neither email is in the file: " + json);
    Check(json.find("\"name\": \"Computer\"") != std::string::npos && json.find("\"name\": \"Desk\"") != std::string::npos, "the emails are shown as Computer, and Desk is kept");
  }
  {  // escaping
    CheckEq(JsonString("a\"b\\c\nd\te\rf"), "\"a\\\"b\\\\c\\nd\\te\\rf\"", "basic escapes");
    CheckEq(JsonString(std::string("x\x01y\x1f", 4)), "\"x\\u0001y\\u001f\"", "control characters");
    CheckEq(JsonString("\x7f"), "\"\\u007f\"", "DEL");
    CheckEq(JsonString("caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80"), "\"caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80\"", "valid UTF-8 passes through");
    CheckEq(JsonString("a\xffz"), "\"a\\ufffdz\"", "a stray byte becomes U+FFFD");
    CheckEq(JsonString("\xc3"), "\"\\ufffd\"", "a truncated sequence becomes U+FFFD");
    CheckEq(JsonString("\xc0\xaf"), "\"\\ufffd\\ufffd\"", "an overlong sequence is refused byte by byte");
    CheckEq(JsonString("\xed\xa0\x80"), "\"\\ufffd\\ufffd\\ufffd\"", "a surrogate is refused");
    CheckEq(JsonString("\xf4\x90\x80\x80"), "\"\\ufffd\\ufffd\\ufffd\\ufffd\"", "past U+10FFFF is refused");
    CheckEq(JsonString(""), "\"\"", "empty");
    // a hostile path in the folder field stays inside its string
    StatusDocument doc;
    doc.folder = "/a\",\"version\":99,\"x\":\"b";
    const std::string json = BuildStatusJson(doc);
    Check(json.find("\"version\": 99") == std::string::npos && json.find("\\\"version\\\":99") != std::string::npos, "an injected quote is escaped");
  }
  {  // the summary line
    FileStatus a, b, c;
    a.name = "settings.toml";
    b.name = "keybindings.toml";
    c.name = "links.toml";
    std::vector<FileStatus> files = {a, b, c};  // all missing
    StatusLine line = SummarizeStatus(files);
    Check(line.kind == StatusLine::Kind::kNoFiles, "no files kind");
    CheckEq(line.text, "No config files yet", "no files text");
    files[0].state = FileState::kOk;
    line = SummarizeStatus(files);
    Check(line.kind == StatusLine::Kind::kAllLoaded, "all loaded kind");
    CheckEq(line.text, "All config files loaded", "all loaded text");
    files[2].state = FileState::kSymlink;
    CheckEq(SummarizeStatus(files).text, "All config files loaded", "a symlink is loaded");
    files[1].state = FileState::kError;
    files[1].error.line = 3;
    files[1].error.message = "expected a value";
    line = SummarizeStatus(files);
    Check(line.kind == StatusLine::Kind::kProblem, "problem kind");
    CheckEq(line.text, "keybindings.toml, line 3: expected a value", "first error text");
    files[0].state = FileState::kError;
    files[0].error.line = 7;
    files[0].error.message = "duplicate key";
    CheckEq(SummarizeStatus(files).text, "settings.toml, line 7: duplicate key", "the first error in list order");
    files[0].state = FileState::kTooLarge;
    files[1].state = FileState::kOk;
    CheckEq(SummarizeStatus(files).text, "settings.toml: larger than 1 MiB, not read", "too large text");
    files[0].state = FileState::kUnreadable;
    CheckEq(SummarizeStatus(files).text, "settings.toml: cannot be read", "unreadable text");
    {
      FileStatus gone = files[0];
      gone.folder_unreachable = true;
      CheckEq(SummarizeStatus({gone}).text, "settings.toml: the folder it is in cannot be reached", "an unreachable folder is said");
      Check(gone != files[0], "and is a different status (observers are told)");
    }
    {  // warnings come after every problem, and say how many more there are
      std::vector<FileStatus> warned = {a, b, c};
      warned[0].state = FileState::kOk;
      warned[0].warnings = {"appearance.tab_size can't be \"huge\"; use compact, default or large"};
      line = SummarizeStatus(warned);
      Check(line.kind == StatusLine::Kind::kWarning, "warning kind");
      CheckEq(line.text, "settings.toml: appearance.tab_size can't be \"huge\"; use compact, default or large", "warning text");
      warned[0].warnings.push_back("sidebar.x isn't a Crescent setting");
      warned[0].warnings.push_back("sidebar.y isn't a Crescent setting");
      CheckEq(SummarizeStatus(warned).text, "settings.toml: appearance.tab_size can't be \"huge\"; use compact, default or large (and 2 more)", "warning count");
      warned[1].state = FileState::kError;
      warned[1].error.line = 2;
      warned[1].error.message = "bad";
      Check(SummarizeStatus(warned).kind == StatusLine::Kind::kProblem, "a problem comes before a warning");
      warned[1].state = FileState::kMissing;
      FileStatus changed = warned[0];
      changed.warnings.pop_back();
      Check(changed != warned[0], "different warnings are a different status (observers are told)");
      FileStatus ro = warned[0];
      ro.read_only = true;
      Check(ro != warned[0], "read-only is part of the status");
      FileStatus noted = warned[0];
      noted.notes = {"line 2: not used yet"};
      Check(noted != warned[0], "a change to the notes alone is a different status (observers are told)");
    }
    {  // more warnings than are listed (the 25 unknown keys of a file: 20 listed, 5 left out): the count is the real one, and the list holds real warnings only
      std::vector<FileStatus> many = {a, b, c};
      many[0].state = FileState::kOk;
      for (int i = 0; i < 20; ++i) many[0].warnings.push_back("sidebar.k" + std::to_string(i) + " isn't a Crescent setting");
      many[0].more_warnings = 5;
      CheckEq(SummarizeStatus(many).text, "settings.toml: sidebar.k0 isn't a Crescent setting (and 24 more)", "25 warnings are the first and 24 more");
      many[0].more_warnings = 0;
      CheckEq(SummarizeStatus(many).text, "settings.toml: sidebar.k0 isn't a Crescent setting (and 19 more)", "20 warnings are the first and 19 more");
      FileStatus other = many[0];
      other.more_warnings = 5;
      Check(other != many[0], "a different count of left-out warnings is a different status");
      StatusDocument many_doc;
      many_doc.files = {other};
      const std::string json = BuildStatusJson(many_doc);
      Check(json.find("\"moreWarnings\": 5") != std::string::npos, "config-status.json has the count of left-out warnings");
      Check(json.find("and 5 more") == std::string::npos, "…and the list holds no 'and 5 more' line");
    }
    CheckEq(SummarizeStatus({}).text, "No config files yet", "no files at all");
  }
}

void TestWrite() {
  g_section = "write";
  {  // a new file
    PreparedWrite w = PrepareWrite("settings.toml", std::nullopt, {"appearance", "compact"}, Value::MakeBool(true));
    Check(w.status == WriteStatus::kOk, "new file: ok");
    Check(w.text.rfind("# settings.toml\n", 0) == 0, "new file starts with the comment header");
    ParseResult parsed = Parse(w.text);
    Check(parsed.ok, "the new file parses");
    Check(parsed.value.GetBool({"appearance", "compact"}) == std::optional<bool>(true), "the new file holds the key");
    CheckEq(NewFileHeader("settings.toml"), w.text.substr(0, NewFileHeader("settings.toml").size()), "header text");
    Check(Parse(NewFileHeader("settings.toml")).ok && Parse(NewFileHeader("settings.toml")).value.size() == 0, "the header alone is an empty table");
  }
  {  // removing from a file that is not there creates nothing
    PreparedWrite w = PrepareWrite("settings.toml", std::nullopt, {"a"}, std::nullopt);
    Check(w.status == WriteStatus::kUnchanged && w.text.empty(), "remove from nothing");
  }
  const std::string existing = "# my notes\n[appearance]\ncompact = false  # keep\nscale = 2\n\n# bottom\n";
  {  // comments and layout survive
    PreparedWrite w = PrepareWrite("settings.toml", existing, {"appearance", "compact"}, Value::MakeBool(true));
    Check(w.status == WriteStatus::kOk, "set existing: ok");
    CheckEq(w.text, "# my notes\n[appearance]\ncompact = true  # keep\nscale = 2\n\n# bottom\n", "only the value's bytes changed");
    PreparedWrite add = PrepareWrite("settings.toml", existing, {"sidebar", "width"}, Value::MakeInteger(300));
    Check(add.status == WriteStatus::kOk && add.text.rfind(existing.substr(0, 30), 0) == 0, "new section keeps the start of the file");
    Check(add.text.find("# bottom\n") != std::string::npos, "keeps the trailing comment");
    PreparedWrite rm = PrepareWrite("settings.toml", existing, {"appearance", "scale"}, std::nullopt);
    CheckEq(rm.text, "# my notes\n[appearance]\ncompact = false  # keep\n\n# bottom\n", "remove deletes one line");
  }
  {  // already equal
    PreparedWrite w = PrepareWrite("settings.toml", existing, {"appearance", "scale"}, Value::MakeInteger(2));
    Check(w.status == WriteStatus::kUnchanged, "same value: unchanged");
    PreparedWrite none = PrepareWrite("settings.toml", existing, {"appearance", "missing"}, std::nullopt);
    Check(none.status == WriteStatus::kUnchanged, "absent key removal: unchanged");
  }
  {  // refusals
    PreparedWrite broken = PrepareWrite("settings.toml", std::string("[appearance\n"), {"a"}, Value::MakeInteger(1));
    Check(broken.status == WriteStatus::kRefusedParseError, "broken file refused");
    Check(broken.message.rfind("settings.toml, line 1:", 0) == 0, "message has the file and line");
    PreparedWrite big = PrepareWrite("settings.toml", std::string(kMaxUserFileBytes + 1, '#'), {"a"}, Value::MakeInteger(1));
    Check(big.status == WriteStatus::kRefusedTooLarge, "oversized refused");
    PreparedWrite arr = PrepareWrite("links.toml", std::string("[[rule]]\nname = \"a\"\n"), {"rule", "name"}, Value::MakeString("b"));
    Check(arr.status == WriteStatus::kEditRefused && !arr.message.empty(), "a key inside an array of tables is refused with a reason");
    PreparedWrite empty_path = PrepareWrite("settings.toml", existing, {}, Value::MakeInteger(1));
    Check(empty_path.status == WriteStatus::kEditRefused, "an empty path is refused");
    Check(std::string(WriteStatusMessage(WriteStatus::kRefusedSymlink)).find("symbolic link") != std::string::npos, "symlink reason");
    Check(std::string(WriteStatusMessage(WriteStatus::kRefusedReadOnly)).find("read-only") != std::string::npos, "read-only reason");
    const std::string changed = WriteStatusMessage(WriteStatus::kFileChanged);
    Check(changed.find("changed while saving") != std::string::npos && changed.find("try again") != std::string::npos, "the retryable reason says to try again");
  }
  {  // CRLF and BOM files keep their style
    PreparedWrite w = PrepareWrite("settings.toml", std::string("\xEF\xBB\xBF[a]\r\nb = 1\r\n"), {"a", "b"}, Value::MakeInteger(2));
    CheckEq(w.text, std::string("\xEF\xBB\xBF[a]\r\nb = 2\r\n"), "CRLF and BOM kept");
  }
}

}  // namespace

int main() {
  TestFolder();
  TestOmarchyFolder();
  TestLayers();
  TestStatus();
  TestWrite();
  std::printf("config loader: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
