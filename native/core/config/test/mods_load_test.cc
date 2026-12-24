// Copyright 2026 Crescent Authors. MIT License.
// Tests for what the browser's mods service stands on (v0.2 step 7, PR 13): the extension id a mod has and the key it comes from, the path rule that lets a staged copy (and
// nothing else) load without developer mode, the reader of a mod's folder, the staged copy (made from the bytes that were read, read back before it is used, refused when it is
// not what was read), the scan of mods/, and every decision about what runs, what is turned off, what is removed and what the person is told. Folders are made in a
// temporary folder, never in a home folder.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "native/core/config/code_item.h"
#include "native/core/config/migrations.h"
#include "native/core/config/mod_folder_read.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/mod_stage.h"
#include "native/core/config/mods_stamp.h"
#include "native/core/config/mods_state.h"
#include "native/core/fs/fs.h"

using namespace crescent::config;
namespace fs = crescent::fs;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 80) std::fprintf(stderr, "FAIL %s\n", what.substr(0, 900).c_str());
  }
}
void Equal(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + "\n  got:  " + got + "\n  want: " + want); }
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// ---- A temporary folder ----

std::string g_root;

void MakeDirs(const std::string& path) {
  for (size_t at = path.find('/', 1); at != std::string::npos; at = path.find('/', at + 1)) mkdir(path.substr(0, at).c_str(), 0755);
  mkdir(path.c_str(), 0755);
}
void Write(const std::string& path, const std::string& text, mode_t mode = 0644) {
  MakeDirs(path.substr(0, path.find_last_of('/')));
  std::ofstream out(path, std::ios::binary);
  out << text;
  out.close();
  chmod(path.c_str(), mode);
}
std::string Read(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}
bool Exists(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0;
}
mode_t ModeOf(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0 ? (info.st_mode & 07777) : 0;
}
void Remove(const std::string& path) {
  // A finished staged copy is read-only all through: it is made writable first, as the browser does before it removes one.
  const std::string command = "chmod -R u+rwx '" + path + "' 2>/dev/null; rm -rf '" + path + "'";
  if (std::system(command.c_str()) != 0) std::fprintf(stderr, "could not remove %s\n", path.c_str());
}

// Makes everything below `path` writable, as the browser does before it removes a finished (read-only) copy, so that a test can damage one.
void Unlock(const std::string& path) {
  const std::string command = "chmod -R u+rwx '" + path + "' 2>/dev/null";
  if (std::system(command.c_str()) != 0) std::fprintf(stderr, "could not unlock %s\n", path.c_str());
}

// Puts a copy's bits as a finished one has them: files 0444, folders 0555.
void Seal(const std::string& path) {
  const std::string command = "find '" + path + "' -type f -exec chmod 0444 {} + ; find '" + path + "' -type d -exec chmod 0555 {} +";
  if (std::system(command.c_str()) != 0) std::fprintf(stderr, "could not seal %s\n", path.c_str());
}

// The relative paths of the regular files below `path`, and of folders (with a trailing /), sorted.
void ListInto(const std::string& base, const std::string& relative, std::vector<std::string>* out) {
  const fs::Listing listing = fs::ListEntries(relative.empty() ? base : base + "/" + relative);
  for (const std::string& name : listing.names) {
    const std::string next = relative.empty() ? name : relative + "/" + name;
    const fs::PathKind kind = fs::KindOf(base + "/" + next);
    if (kind == fs::PathKind::kFolder) {
      out->push_back(next + "/");
      ListInto(base, next, out);
    } else {
      out->push_back(next);
    }
  }
}
std::vector<std::string> Tree(const std::string& path) {
  std::vector<std::string> out;
  ListInto(path, std::string(), &out);
  std::sort(out.begin(), out.end());
  return out;
}
std::string Joined(const std::vector<std::string>& list) {
  std::string out;
  for (const std::string& item : list) out += "[" + item + "]";
  return out;
}

// A mod made of the files `crescent mods new` writes, in <config>/mods/<folder>/.
void MakeMod(const std::string& config, const std::string& folder, const std::string& id, ModKind kind = ModKind::kPanel) {
  for (const ModSkeletonFile& file : ModSkeleton(id, kind)) Write(config + "/mods/" + folder + "/" + file.path, file.text);
}

std::string ConfigOf(const std::string& name) { return g_root + "/" + name + "/config"; }
// The staging folder of a Profile: the Profile's folder is there already (the browser made it), the staging folder is not.
std::string StagingOf(const std::string& name) {
  MakeDirs(g_root + "/" + name + "/profile");
  return g_root + "/" + name + "/profile/Crescent Mods";
}

ScannedMod Find(const ModsScan& scan, const std::string& folder) {
  for (const ScannedMod& mod : scan.mods) {
    if (mod.folder == folder) return mod;
  }
  return ScannedMod();
}

// ---- Identity ----

void IdentityTests() {
  // Vectors worked out outside this code: the SHA-256 of "crescent/mod-key/1" 0x00 <id>, in base64, is the key; the first 16 bytes of the SHA-256 of the 32 bytes the key
  // decodes to, in hexadecimal with 0-f written a-p, is the id Chromium gives.
  Equal(ModExtensionKey("alex.pomodoro"), "d+eG3/inVPltknfVqb/adporuJfoZJxnYQIXkFuEOT4=", "the key of alex.pomodoro");
  Equal(ModExtensionId("alex.pomodoro"), "gnkfapckcmdnpimoappaaanlfefgeoff", "the extension id of alex.pomodoro");
  Equal(ModExtensionKey("a1.b2"), "8d3HwhaUDUoOwJctU1B5Le5Gi+WRO7E3cux4oqmL1N8=", "the key of a1.b2");
  Equal(ModExtensionId("a1.b2"), "bogedcfbcimkmdbbciceelpbneoidegp", "the extension id of a1.b2");
  Equal(ModExtensionId("sam.focus-timer"), "cnmfocpjcdbnelaflepflpecaddimelp", "the extension id of sam.focus-timer");
  Equal(ModExtensionId("alex.pomodoro"), ModExtensionId("alex.pomodoro"), "the same id twice");
  Check(ModExtensionId("alex.pomodoro") != ModExtensionId("alex.pomodoro2"), "another mod id, another extension id");
  const std::string id = ModExtensionId("alex.pomodoro");
  Check(id.size() == 32 && std::all_of(id.begin(), id.end(), [](char c) { return c >= 'a' && c <= 'p'; }), "an extension id is 32 letters a to p");
  // The id depends on the id alone: the files and the permissions of a mod do not change it.
  Equal(ExtensionIdFromKey(ModExtensionKey("alex.pomodoro")), id, "ExtensionIdFromKey of the key is the id");
  // What Chromium's decoder would refuse, this refuses: no id comes out.
  Check(ExtensionIdFromKey("").empty() && ExtensionIdFromKey("abc").empty() && ExtensionIdFromKey("ab=c").empty() && ExtensionIdFromKey("a!cd").empty() &&
            ExtensionIdFromKey("d+eG3/inVPltknfVqb/adporuJfoZJxnYQIXkFuEOT4").empty() && ExtensionIdFromKey("====").empty() && ExtensionIdFromKey("ab==cd==").empty(),
        "a key that is not padded base64 gives no id");
  Check(!ExtensionIdFromKey("YQ==").empty() && !ExtensionIdFromKey("YWI=").empty() && !ExtensionIdFromKey("YWJj").empty(), "base64 of one, two and three bytes decodes");
  // The key is the same bytes as the SHA-256 the id is made from: a key of other bytes is another id.
  Check(ExtensionIdFromKey("YWJj") != ExtensionIdFromKey("YWJk"), "other bytes, another id");
}

void StagedPathRuleTests() {
  const std::string key = ModExtensionKey("alex.pomodoro");
  const std::string id = ModExtensionId("alex.pomodoro");
  const std::string hash(64, 'a');
  Check(IsStagedModExtension({"alex.pomodoro", hash}, id, key), "a staged copy of the mod, with its id and its key, may load without developer mode");
  Check(!IsStagedModExtension({"alex.pomodoro"}, id, key), "a path that stops at the mod's folder is not a staged copy");
  Check(!IsStagedModExtension({"alex.pomodoro", hash, "sub"}, id, key), "a path below a staged copy is not one");
  Check(!IsStagedModExtension({}, id, key), "an extension that is not below the staging folder is refused");
  Check(!IsStagedModExtension({"alex.pomodoro", std::string(63, 'a')}, id, key) && !IsStagedModExtension({"alex.pomodoro", std::string(65, 'a')}, id, key), "a hash is 64 digits");
  Check(!IsStagedModExtension({"alex.pomodoro", std::string(64, 'A')}, id, key) && !IsStagedModExtension({"alex.pomodoro", std::string(63, 'a') + "g"}, id, key), "a hash is lower-case hexadecimal");
  Check(!IsStagedModExtension({"alex.pomodoro", hash + ".partial"}, id, key) && !IsStagedModExtension({"alex.pomodoro", hash.substr(0, 60) + ".par"}, id, key), "a copy that is being written is not one");
  Check(!IsStagedModExtension({"alex.other", hash}, id, key), "the id of another mod is refused: the extension is not that mod's");
  Check(!IsStagedModExtension({"alex.pomodoro", hash}, ModExtensionId("alex.other"), key), "another extension id with this mod's key is refused");
  Check(!IsStagedModExtension({"alex.pomodoro", hash}, id, ModExtensionKey("alex.other")), "another key is refused");
  Check(!IsStagedModExtension({"alex.pomodoro", hash}, id, ""), "an extension without a key is refused");
  Check(!IsStagedModExtension({"alex.pomodoro", hash}, "", key), "no extension id is refused");
  Check(!IsStagedModExtension({"..", hash}, id, key) && !IsStagedModExtension({".", hash}, id, key) && !IsStagedModExtension({"", hash}, id, key), "a part that is no mod id is refused");
  Check(!IsStagedModExtension({"crescent.menu", hash}, ModExtensionId("crescent.menu"), ModExtensionKey("crescent.menu")), "a reserved id is no staged mod of a person's");
  Check(!IsStagedModExtension({"Alex.Pomodoro", hash}, id, key), "an id is in small letters");
}

// ---- Reading and staging ----

void ReadAndStageTests() {
  const std::string config = ConfigOf("stage"), staging = StagingOf("stage");
  MakeMod(config, "alex.hello", "alex.hello");
  Write(config + "/mods/alex.hello/.hidden-note", "not part of the mod");
  // A file with the execute bit: the copy never has it.
  Write(config + "/mods/alex.hello/tool.js", "// a script\n", 0755);
  MakeDirs(config + "/mods/alex.hello/icons");
  Write(config + "/mods/alex.hello/icons/x.svg", "<svg/>");
  fs::OpenResult opened;
  int error = 0;
  const fs::Folder mods = fs::Folder::Open(config + "/mods", &opened, &error);
  Check(mods.ok(), "mods/ opens");
  ModDiskRead read = ReadModFromDisk(mods, "alex.hello", config + "/mods");
  Check(read.Ok(), "a mod made by `crescent mods new` reads");
  Check(read.reading.hidden_files == 1, "a hidden file is passed over and counted");
  const std::string hash = read.reading.hash;
  Check(hash.size() == 64, "it has a content hash");

  std::string why;
  const fs::Folder root = OpenStagingRoot(staging, /*create=*/true, &why);
  Check(root.ok() && ModeOf(staging) == 0700, "the staging folder is made, with mode 0700: " + why);

  // The source changes after the folder was read and before it is staged: the copy is of what was read.
  Write(config + "/mods/alex.hello/panel.html", "<html>changed after the read</html>");
  StageResult staged = StageMod(root, staging, read);
  Check(staged.ok && !staged.already_there && staged.path == staging + "/alex.hello/" + hash, "a valid mod is staged in <id>/<content hash>: " + staged.error);
  Check(Has(Read(staged.path + "/panel.html"), "<title>Hello</title>") && !Has(Read(staged.path + "/panel.html"), "changed after the read"), "the copy is made from the bytes that were read, not from the folder again");
  const std::vector<std::string> tree = Tree(staged.path);
  Equal(Joined(tree), Joined({"crescent-theme.js", "icons/", "icons/x.svg", "manifest.json", "panel.html", "tool.js"}), "the copy holds the mod's files and nothing hidden");
  Check(ModeOf(staged.path + "/tool.js") == 0444 && ModeOf(staged.path + "/manifest.json") == 0444 && ModeOf(staged.path + "/panel.html") == 0444, "files are made 0444: read-only, and none is executable");
  Check(ModeOf(staged.path) == 0555 && ModeOf(staged.path + "/icons") == 0555, "folders are made 0555");
  Check(ModeOf(staging + "/alex.hello") == 0700, "the folder of the id is the browser's, 0700");
  // The staged manifest: the key, the runtime defaults, and nothing else of the mod's changed.
  const std::string staged_manifest = Read(staged.path + "/manifest.json");
  Check(Has(staged_manifest, "\"key\":\"" + ModExtensionKey("alex.hello") + "\""), "the staged manifest has the mod's key");
  Check(Has(staged_manifest, "\"incognito\":\"not_allowed\"") && Has(staged_manifest, "\"externally_connectable\":{\"ids\":[],\"matches\":[]}"), "the staged manifest has the runtime defaults");
  Check(Has(staged_manifest, "\"manifest_version\":3") && Has(staged_manifest, "\"name\":\"Hello\"") && !Has(staged_manifest, "content_security_policy"), "and the mod's own keys, with no policy of a mod that does not ask about history");
  Check(VerifyStagedMod(staging, "alex.hello", hash, staged.spec).empty(), "a copy reads back as it should");

  // Staged again: it is read back and used, nothing is written.
  const struct stat before = [&] {
    struct stat info;
    stat((staged.path + "/panel.html").c_str(), &info);
    return info;
  }();
  StageResult again = StageMod(root, staging, read);
  struct stat after;
  stat((staged.path + "/panel.html").c_str(), &after);
  Check(again.ok && again.already_there && again.path == staged.path && before.st_ino == after.st_ino && before.st_mtime == after.st_mtime, "a copy that is there and right is used as it is");

  // Every way a copy can differ from what was read is caught, and the copy is made again.
  const auto breaks = [&](const std::string& what, const std::function<void()>& damage, const std::string& expected_reason) {
    Unlock(staged.path);
    damage();
    const std::string reason = VerifyStagedMod(staging, "alex.hello", hash, staged.spec);
    Check(!reason.empty() && Has(reason, expected_reason), what + ": read back, it is refused (" + reason + ")");
    StageResult redone = StageMod(root, staging, read);
    Check(redone.ok && !redone.already_there && VerifyStagedMod(staging, "alex.hello", hash, staged.spec).empty(), what + ": a copy that is not right is removed and made again: " + redone.error);
    Check(!Exists(staged.path + "/extra.txt") && !Exists(staged.path + "/.extra") && !Exists(staged.path + "/linked"), what + ": and what was added is gone");
  };
  breaks("a file with other bytes", [&] { Write(staged.path + "/panel.html", "<html>evil</html>", 0600); }, "differs from what was read");
  breaks("a file with the same size and other bytes", [&] {
    std::string bytes = Read(staged.path + "/tool.js");
    bytes[3] = 'X';
    Write(staged.path + "/tool.js", bytes, 0600);
  }, "differs from what was read");
  breaks("a file added", [&] { Write(staged.path + "/extra.txt", "x", 0600); }, "not read");
  breaks("a hidden file added", [&] { Write(staged.path + "/.extra", "x", 0600); }, "not read");
  breaks("a file taken away", [&] { unlink((staged.path + "/panel.html").c_str()); }, "has no panel.html");
  breaks("a file made a link", [&] {
    unlink((staged.path + "/panel.html").c_str());
    if (symlink((config + "/mods/alex.hello/panel.html").c_str(), (staged.path + "/panel.html").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  }, "link");
  breaks("a link added", [&] { symlink("/etc/hosts", (staged.path + "/linked").c_str()); }, "not read");
  breaks("a file given a second name", [&] {
    if (::link((staged.path + "/tool.js").c_str(), (g_root + "/stage/second-name").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  }, "another name");
  unlink((g_root + "/stage/second-name").c_str());
  breaks("a file in a new folder", [&] { Write(staged.path + "/icons/extra.txt", "x", 0600); }, "not read");
  Remove(staged.path + "/icons/extra.txt");

  // A staged folder that is gone, and a partial copy left by a crash.
  Remove(staged.path);
  Write(staging + "/alex.hello/" + hash + ".partial/junk", "x");
  StageResult remade = StageMod(root, staging, read);
  Check(remade.ok && !remade.already_there && !Exists(staging + "/alex.hello/" + hash + ".partial"), "a copy that is gone is made again, and a partial one a crash left is removed");

  // A reading whose folder is not the mod's id is not staged, whatever the reading says.
  {
    ModDiskRead other = ReadModFromDisk(mods, "alex.hello", config + "/mods");
    other.folder = "alex.other";
    StageResult refused = StageMod(root, staging, other);
    Check(!refused.ok && !Exists(staging + "/alex.other"), "a mod whose id is not its folder's name is not staged: " + refused.error);
  }

  // A link in the place of the mod's staging folder is never written through.
  Remove(staging + "/alex.hello");
  MakeDirs(g_root + "/stage/elsewhere");
  if (symlink((g_root + "/stage/elsewhere").c_str(), (staging + "/alex.hello").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  StageResult linked = StageMod(root, staging, read);
  Check(!linked.ok && Has(linked.error, "link") && Tree(g_root + "/stage/elsewhere").empty(), "a link where the mod's staging folder should be is refused, and nothing is written through it: " + linked.error);
  unlink((staging + "/alex.hello").c_str());

  // A mod that is not valid is not staged.
  ModDiskRead missing = ReadModFromDisk(mods, "alex.nothing", config + "/mods");
  Check(!missing.Ok() && !missing.fs_problems.empty(), "a folder that is not there is a problem of the file system");
  StageResult none = StageMod(root, staging, missing);
  Check(!none.ok && !none.error.empty() && !Exists(staging + "/alex.nothing"), "a mod that was not read is not staged");

  // Failures while writing leave nothing behind: no partial copy, no final one.
  Remove(staging + "/alex.hello");
  if (fs::FaultsAvailable()) {
    int writes = 0;
    const fs::FaultHook fail_second_write = [&](const std::string& op, const std::string& path) {
      if (op == "write" && path.find(".partial") != std::string::npos && ++writes == 2) return EIO;
      return 0;
    };
    {
      const fs::ScopedFaults faults(&fail_second_write);
      StageResult failed = StageMod(root, staging, read);
      Check(!failed.ok && Has(failed.error, "could not be written") && !Exists(staging + "/alex.hello/" + hash) && !Exists(staging + "/alex.hello/" + hash + ".partial"),
            "a write that fails leaves no copy and no partial one: " + failed.error);
    }
    const fs::FaultHook fail_rename = [&](const std::string& op, const std::string& path) { return op == "rename" && path.find(".partial") != std::string::npos ? EXDEV : 0; };
    {
      const fs::ScopedFaults faults(&fail_rename);
      StageResult failed = StageMod(root, staging, read);
      Check(!failed.ok && !Exists(staging + "/alex.hello/" + hash) && !Exists(staging + "/alex.hello/" + hash + ".partial"), "a rename that fails leaves no copy and no partial one: " + failed.error);
    }
    StageResult fine = StageMod(root, staging, read);
    Check(fine.ok, "and it stages once the file system is well again");
  }
}

void RefusalTests() {
  const std::string config = ConfigOf("refuse"), staging = StagingOf("refuse");
  MakeMod(config, "alex.link", "alex.link");
  if (symlink("/etc/hosts", (config + "/mods/alex.link/hosts-link").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  MakeMod(config, "alex.hard", "alex.hard");
  Write(g_root + "/refuse/outside.txt", "outside");
  if (::link((g_root + "/refuse/outside.txt").c_str(), (config + "/mods/alex.hard/hard.txt").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  MakeMod(config, "alex.wrong", "alex.right");  // the folder's name is not the mod's id
  MakeMod(config, "crescent.mine", "alex.mine");  // reserved: whatever it holds
  MakeMod(config, "alex.errors", "alex.errors");
  Write(config + "/mods/alex.errors/manifest.json", "{ \"manifest_version\": 3, \"name\": \"x\"");
  MakeMod(config, "alex.newer", "alex.newer");
  {
    std::string text = Read(config + "/mods/alex.newer/manifest.json");
    const size_t at = text.find("\"v\": 1");
    text.replace(at, 6, "\"v\": 2");
    Write(config + "/mods/alex.newer/manifest.json", text);
  }
  MakeMod(config, "alex.fine", "alex.fine");
  MakeMod(config, "Alex.Upper", "alex.upper");  // not a mod's folder name
  Write(config + "/mods/note.txt", "file");  // an id by its shape, and not a folder
  MakeMod(config, "alex.node", "alex.node");
  Write(config + "/mods/alex.node/node_modules/x/index.js", "1");
  MakeMod(config, "alex.bin", "alex.bin");
  Write(config + "/mods/alex.bin/prog", std::string("\x7f" "ELF") + std::string(100, 'x'));
  if (symlink((config + "/mods/alex.fine").c_str(), (config + "/mods/alex.linked").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");

  const ModsScan scan = ScanMods(config, staging);
  Check(scan.mods_folder == ModsScan::Folder::kRead && scan.Known(), "mods/ is read");
  const ScannedMod link = Find(scan, "alex.link");
  Check(link.kind == ScanKind::kInvalid && Has(link.reason, "is a link") && link.staged_path.empty() && !Exists(staging + "/alex.link"), "a symbolic link in a mod refuses the mod, and it is not staged: " + link.reason);
  const ScannedMod hard = Find(scan, "alex.hard");
  Check(hard.kind == ScanKind::kInvalid && Has(hard.reason, "hard link") && !Exists(staging + "/alex.hard"), "a hard link in a mod refuses the mod, and it is not staged: " + hard.reason);
  const ScannedMod wrong = Find(scan, "alex.wrong");
  Check(wrong.kind == ScanKind::kInvalid && Has(wrong.reason, "must be the name") && !Exists(staging + "/alex.wrong"), "a folder whose name is not the mod's id is refused: " + wrong.reason);
  const ScannedMod errors = Find(scan, "alex.errors");
  Check(errors.kind == ScanKind::kInvalid && Has(errors.reason, "not JSON") && errors.hash.empty() && !Exists(staging + "/alex.errors"), "a mod with an error is refused, with no hash: " + errors.reason);
  const ScannedMod newer = Find(scan, "alex.newer");
  Check(newer.kind == ScanKind::kNeedsNewer && newer.hash.empty() && !Exists(staging + "/alex.newer"), "a mod that needs a newer Crescent is listed so, and not staged");
  const ScannedMod node = Find(scan, "alex.node");
  Check(node.kind == ScanKind::kInvalid && Has(node.reason, "node_modules") && !Exists(staging + "/alex.node"), "node_modules refuses the mod: " + node.reason);
  const ScannedMod bin = Find(scan, "alex.bin");
  Check(bin.kind == ScanKind::kInvalid && !Exists(staging + "/alex.bin"), "a compiled program refuses the mod: " + bin.reason);
  const ScannedMod linked = Find(scan, "alex.linked");
  Check(linked.kind == ScanKind::kInvalid && Has(linked.reason, "link") && !Exists(staging + "/alex.linked"), "a mod folder that is a link is refused, and not followed: " + linked.reason);
  const ScannedMod fine = Find(scan, "alex.fine");
  Check(fine.kind == ScanKind::kValid && fine.hash.size() == 64 && fine.permissions_hash.size() == 64 && !fine.staged_path.empty() && Exists(fine.staged_path + "/manifest.json"), "a good mod is valid and staged");
  Check(fine.file_count == 3 && fine.name == "Fine" && fine.kinds == std::vector<ModKind>{ModKind::kPanel} && fine.stage_error.empty(), "and listed with its name, kinds and files");
  Check(Find(scan, "crescent.mine").folder.empty() && Find(scan, "Alex.Upper").folder.empty(), "folders that SelectModFolders skips are not read");
  const ScannedMod note = Find(scan, "note.txt");
  Check(note.kind == ScanKind::kInvalid && !note.reason.empty() && !Exists(staging + "/note.txt"), "a file that has the shape of a mod id is not a mod: " + note.reason);
  Check(std::any_of(scan.skipped.begin(), scan.skipped.end(), [](const ModFolderSkip& skip) { return skip.name == "crescent.mine" && Has(skip.reason, "crescent."); }), "an id under crescent. is skipped, with its reason");
  Check(std::any_of(scan.skipped.begin(), scan.skipped.end(), [](const ModFolderSkip& skip) { return skip.name == "Alex.Upper"; }), "a name that is no mod id is skipped, with its reason");
  // Only the good mod has a folder in the staging root.
  Equal(Joined(Tree(staging)), Joined({"alex.fine/", "alex.fine/" + fine.hash + "/", "alex.fine/" + fine.hash + "/crescent-theme.js", "alex.fine/" + fine.hash + "/manifest.json", "alex.fine/" + fine.hash + "/panel.html"}), "nothing but the good mod is staged");
  // Another mod with the same extension id as a good one cannot be made by naming: the id is the folder's name.
  Check(ModExtensionId("alex.fine") != ModExtensionId("alex.wrong"), "two mod ids, two extension ids");
}

void HistoryModTests() {
  const std::string config = ConfigOf("history"), staging = StagingOf("history");
  MakeMod(config, "alex.hist", "alex.hist");
  std::string text = Read(config + "/mods/alex.hist/manifest.json");
  const size_t at = text.find("\"permissions\": []");
  text.replace(at, 17, "\"permissions\": [], \"optional_permissions\": [\"history.visited\"], \"history_hosts\": [\"youtube.com\"]");
  Write(config + "/mods/alex.hist/manifest.json", text);
  const ModsScan scan = ScanMods(config, staging);
  const ScannedMod mod = Find(scan, "alex.hist");
  Check(mod.kind == ScanKind::kValid && !mod.staged_path.empty(), "a mod that asks about history is staged: " + mod.reason + mod.stage_error);
  const std::string staged = Read(mod.staged_path + "/manifest.json");
  Check(Has(staged, "\"content_security_policy\":{\"extension_pages\":\"" + std::string(kModHistoryCsp) + "\"}"), "its staged manifest has the policy that keeps its pages off the network: " + staged);
  Check(Has(staged, "\"incognito\":\"not_allowed\"") && Has(staged, "\"key\":\"" + ModExtensionKey("alex.hist") + "\""), "and the key and the defaults");
}

void ScanFolderTests() {
  // No config folder: nothing is known, so nothing may be taken to be gone.
  ModsScan scan = ScanMods(g_root + "/scan-none/config", g_root + "/scan-none/profile/Crescent Mods");
  Check(scan.mods_folder == ModsScan::Folder::kUnknown && !scan.Known() && !scan.mods_problem.empty() && scan.mods.empty(), "no config folder: unknown, not 'no mods'");
  Check(!Exists(g_root + "/scan-none/profile"), "and nothing is made");
  // A config folder without mods/: definitely no mods.
  MakeDirs(g_root + "/scan-empty/config");
  scan = ScanMods(g_root + "/scan-empty/config", g_root + "/scan-empty/profile/Crescent Mods");
  Check(scan.mods_folder == ModsScan::Folder::kMissing && scan.Known() && scan.mods.empty(), "a config folder with no mods/: known, no mods");
  Check(!scan.incomplete, "a short mods/ is read whole");
  // An empty mods/.
  MakeDirs(g_root + "/scan-empty2/config/mods");
  scan = ScanMods(g_root + "/scan-empty2/config", g_root + "/scan-empty2/profile/Crescent Mods");
  Check(scan.mods_folder == ModsScan::Folder::kRead && scan.mods.empty(), "an empty mods/ is read, and is empty");
  // mods/ a link: never followed, and nothing is known.
  MakeDirs(g_root + "/scan-link/config");
  MakeDirs(g_root + "/scan-link/elsewhere");
  MakeMod(g_root + "/scan-link/elsewhere", "alex.far", "alex.far");
  if (symlink((g_root + "/scan-link/elsewhere/mods").c_str(), (g_root + "/scan-link/config/mods").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  scan = ScanMods(g_root + "/scan-link/config", g_root + "/scan-link/profile/Crescent Mods");
  Check(scan.mods_folder == ModsScan::Folder::kUnknown && Has(scan.mods_problem, "link") && scan.mods.empty() && !Exists(g_root + "/scan-link/profile"), "mods/ that is a link is not followed, and says nothing of what it leads to: " + scan.mods_problem);
  // mods/ a file.
  MakeDirs(g_root + "/scan-file/config");
  Write(g_root + "/scan-file/config/mods", "a file");
  scan = ScanMods(g_root + "/scan-file/config", g_root + "/scan-file/profile/Crescent Mods");
  Check(scan.mods_folder == ModsScan::Folder::kUnknown && Has(scan.mods_problem, "not a folder"), "mods/ that is a file is unknown");
  // The config folder itself a link (a dotfile manager's): followed once.
  MakeDirs(g_root + "/scan-cfglink/real");
  MakeMod(g_root + "/scan-cfglink/real", "alex.ok", "alex.ok");
  if (symlink((g_root + "/scan-cfglink/real").c_str(), (g_root + "/scan-cfglink/config").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  scan = ScanMods(g_root + "/scan-cfglink/config", g_root + "/scan-cfglink/profile/Crescent Mods");
  Check(scan.mods_folder == ModsScan::Folder::kRead && Find(scan, "alex.ok").kind == ScanKind::kValid, "a config folder that is a link is followed once");
  // A mod folder that cannot be read: kUnreadable, which is not "gone".
  if (fs::FaultsAvailable()) {
    MakeMod(g_root + "/scan-eio/config", "alex.slow", "alex.slow");
    const std::string mod_path = g_root + "/scan-eio/config/mods/alex.slow";
    const fs::FaultHook fail = [&](const std::string& op, const std::string& path) { return op == "readdir" && path.find("alex.slow") != std::string::npos ? EIO : 0; };
    {
      const fs::ScopedFaults faults(&fail);
      scan = ScanMods(g_root + "/scan-eio/config", g_root + "/scan-eio/profile/Crescent Mods");
    }
    const ScannedMod slow = Find(scan, "alex.slow");
    Check(scan.Known() && slow.kind == ScanKind::kUnreadable && !slow.reason.empty() && slow.hash.empty() && slow.staged_path.empty(), "a folder the file system will not list is unreadable, with no hash and no copy: " + slow.reason);
    (void)mod_path;
    // The staging folder that cannot be made: the mod is valid and not staged, with the reason.
    MakeMod(g_root + "/scan-nostage/config", "alex.here", "alex.here");
    Write(g_root + "/scan-nostage/profile/Crescent Mods", "a file where the folder goes");
    scan = ScanMods(g_root + "/scan-nostage/config", g_root + "/scan-nostage/profile/Crescent Mods");
    const ScannedMod here = Find(scan, "alex.here");
    Check(here.kind == ScanKind::kValid && here.staged_path.empty() && !here.stage_error.empty(), "a staging folder that cannot be used leaves a valid mod not staged, with the reason: " + here.stage_error);
  }
}

void IncompleteScanTests() {
  // More mods than a Profile reads: the ones that were not read are not known to be gone.
  const std::string config = ConfigOf("many");
  for (size_t i = 0; i < kMaxMods + 2; ++i) {
    std::string name = std::to_string(1000 + i);
    MakeDirs(config + "/mods/a." + name);
  }
  ModsScan scan = ScanMods(config, StagingOf("many"));
  Check(scan.mods_folder == ModsScan::Folder::kRead && scan.incomplete && scan.mods.size() == kMaxMods, "more mods than are read: the scan says it is not whole");
  // More entries in mods/ than a Profile looks at.
  const std::string crowded = ConfigOf("crowded");
  for (size_t i = 0; i < kMaxModFolderEntries + 8; ++i) MakeDirs(crowded + "/mods/b." + std::to_string(10000 + i));
  scan = ScanMods(crowded, StagingOf("crowded"));
  Check(scan.mods_folder == ModsScan::Folder::kRead && scan.incomplete, "more entries than are looked at: the scan says it is not whole");
}

void SweepTests() {
  const std::string staging = StagingOf("sweep");
  const std::string h1(64, '1'), h2(64, '2'), h3(64, '3');
  Write(staging + "/a.one/" + h1 + "/manifest.json", "{}");
  Write(staging + "/a.one/" + h2 + "/manifest.json", "{}");
  Write(staging + "/a.one/" + h3 + ".partial/x", "x");
  Write(staging + "/a.two/" + h1 + "/manifest.json", "{}");
  Write(staging + "/a.gone/" + h1 + "/sub/deep/file", "x");
  // A finished copy is read-only all through: the sweep makes it writable before it removes it.
  const std::string sealed = "chmod -R a-w '" + staging + "/a.gone/" + h1 + "'";
  Check(std::system(sealed.c_str()) == 0, "a removed copy is read-only, as a finished one is");
  if (symlink("/etc", (staging + "/a.link").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  // What is not named like something staged here is not ours: a file or a folder of any other name, at the top and in a mod's folder.
  Write(staging + "/stray-file", "x");
  Write(staging + "/Readme/notes.txt", "x");
  Write(staging + "/a.two/notes.txt", "x");
  // An id that is not kept: what is named like a copy goes, a name that is not ours stays, and the folder stays with it (it is removed only when it is empty).
  Write(staging + "/a.foreign/" + h1 + "/manifest.json", "{}");
  Write(staging + "/a.foreign/" + h2 + ".partial/x", "x");
  Write(staging + "/a.foreign/notes.txt", "not ours");
  Write(staging + "/a.foreign/" + h3.substr(0, 63) + "/x", "not ours either");
  Write(staging + "/a.two/" + h1 + "-copy/x", "x");
  Write(staging + "/a.one/" + h3.substr(0, 63) + "/x", "x");
  std::vector<std::string> problems;
  const std::map<std::string, std::set<std::string>> keep = {{"a.one", {h2}}, {"a.two", {h1}}};
  const size_t removed = SweepStagedMods(staging, keep, &problems);
  Check(problems.empty(), "the sweep has no problem: " + (problems.empty() ? std::string() : problems.front()));
  Equal(Joined(Tree(staging)),
        Joined({"Readme/", "Readme/notes.txt", "a.foreign/", "a.foreign/" + h3.substr(0, 63) + "/", "a.foreign/" + h3.substr(0, 63) + "/x", "a.foreign/notes.txt", "a.one/", "a.one/" + h2 + "/", "a.one/" + h2 + "/manifest.json", "a.one/" + h3.substr(0, 63) + "/", "a.one/" + h3.substr(0, 63) + "/x", "a.two/", "a.two/" + h1 + "-copy/",
                "a.two/" + h1 + "-copy/x", "a.two/" + h1 + "/", "a.two/" + h1 + "/manifest.json", "a.two/notes.txt", "stray-file"}),
        "the sweep removes what is named like a staged copy and is not wanted (other hashes, partial copies, ids that are not kept, links with an id's name) and leaves every other name alone");
  Check(removed == 7, "and counts what it removed: " + std::to_string(removed));
  Check(Exists("/etc/hosts"), "a link in the staging folder was removed, never followed");
  Check(SweepStagedMods(g_root + "/sweep/nothing", keep, &problems) == 0, "a staging folder that is not there is nothing to sweep");
  // The sweep with an id of a link inside the kept ones.
  Remove(staging + "/a.one");
  if (symlink("/etc", (staging + "/a.one").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  Check(SweepStagedMods(staging, keep, &problems) == 1 && !Exists(staging + "/a.one") && Exists("/etc/hosts"), "an id folder that became a link is removed, not looked into");
  // A copy whose mode cannot be changed (so that it can be emptied) is reported, not dropped, and what could not be removed stays.
  if (fs::FaultsAvailable()) {
    const std::string h4(64, '4');
    Write(staging + "/a.fault/" + h4 + "/manifest.json", "{}");
    const fs::FaultHook deny = [](const std::string& op, const std::string&) { return op == "chmod" ? EPERM : 0; };
    std::vector<std::string> fault_problems;
    {
      const fs::ScopedFaults faults(&deny);
      SweepStagedMods(staging, {}, &fault_problems);
    }
    Check(!fault_problems.empty() && Exists(staging + "/a.fault/" + h4 + "/manifest.json"), "a copy that cannot be made writable is reported, and stays: " + (fault_problems.empty() ? std::string("no problem") : fault_problems.front()));
  }
}

// A link put above the staging folder after it was opened leads nowhere that is written to or removed from: everything is done in the folder that was opened.
void AncestorSwapTests() {
  const std::string config = ConfigOf("swap");
  const std::string profile = g_root + "/swap/profile";
  const std::string staging = profile + "/Crescent Mods";
  const std::string victim = g_root + "/swap/victim";
  const std::string h1(64, '1');
  Write(staging + "/a.one/" + h1 + "/manifest.json", "{}");
  Write(staging + "/a.two/" + h1 + "/manifest.json", "{}");
  Write(victim + "/a.one/" + h1 + "/precious", "do not remove");
  Write(victim + "/a.two/" + h1 + "/precious", "do not remove");
  std::string why;
  const fs::Folder root = OpenStagingRoot(staging, /*create=*/false, &why);
  Check(root.ok(), "the staging folder opens: " + why);
  // The folder is moved away and a link to another folder takes its place.
  Check(rename(staging.c_str(), (profile + "/moved").c_str()) == 0 && symlink(victim.c_str(), staging.c_str()) == 0, "the staging folder is swapped for a link");
  std::vector<std::string> problems;
  const size_t removed = SweepStagedMods(root, {}, &problems);
  Check(removed == 4 && problems.empty(), "the sweep of the folder that was opened removes what is in it: " + std::to_string(removed));
  Check(Exists(victim + "/a.one/" + h1 + "/precious") && Exists(victim + "/a.two/" + h1 + "/precious"), "and nothing of what the link leads to");
  Check(!Exists(profile + "/moved/a.one") && !Exists(profile + "/moved/a.two"), "it went from the folder that was opened (now moved)");
  // A sweep that opens the staging folder afterwards finds a link, and does nothing.
  std::vector<std::string> later;
  Check(SweepStagedMods(staging, {}, &later) == 0 && !later.empty() && Has(later.front(), "link") && Exists(victim + "/a.one/" + h1 + "/precious"), "a sweep opened after the swap finds a link and removes nothing");
  Check(!OpenStagingRoot(staging, true, &why).ok() && Has(why, "link"), "a staging folder that is a link is not opened, not even to make one: " + why);
  // Publishing goes into the folder that was opened too: a mod staged now lands in `moved`, and nothing is written below the link.
  MakeMod(config, "alex.hello", "alex.hello");
  fs::OpenResult opened;
  int error = 0;
  const fs::Folder mods = fs::Folder::Open(config + "/mods", &opened, &error);
  ModDiskRead read = ReadModFromDisk(mods, "alex.hello", config + "/mods");
  StageResult staged = StageMod(root, staging, read);
  Check(staged.ok && Exists(profile + "/moved/alex.hello/" + read.reading.hash + "/manifest.json") && !Exists(victim + "/alex.hello"), "a copy is published in the folder that was opened, not through the link: " + staged.error);
  // The id folder swapped for a link between the scan's open and the publish is never written through.
  Remove(profile + "/moved/alex.hello");
  if (symlink(victim.c_str(), (profile + "/moved/alex.hello").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  StageResult linked = StageMod(root, staging, read);
  Check(!linked.ok && !Exists(victim + "/" + read.reading.hash), "an id folder that is a link is not written through: " + linked.error);
}

// ---- Read-only copies ----

void ReadOnlyTests() {
  const std::string config = ConfigOf("ro"), staging = StagingOf("ro");
  MakeMod(config, "alex.hello", "alex.hello");
  Write(config + "/mods/alex.hello/tool.js", "// a script\nconsole.log(1);\n");
  MakeDirs(config + "/mods/alex.hello/icons");
  Write(config + "/mods/alex.hello/icons/x.svg", "<svg/>");
  fs::OpenResult opened;
  int error = 0;
  const fs::Folder mods = fs::Folder::Open(config + "/mods", &opened, &error);
  ModDiskRead read = ReadModFromDisk(mods, "alex.hello", config + "/mods");
  std::string why;
  const fs::Folder root = OpenStagingRoot(staging, true, &why);
  // A strict umask changes nothing: the bits are set, not asked for.
  const mode_t old_mask = umask(0077);
  StageResult staged = StageMod(root, staging, read);
  umask(old_mask);
  const std::string hash = read.reading.hash;
  Check(staged.ok && ModeOf(staged.path + "/tool.js") == 0444 && ModeOf(staged.path) == 0555 && ModeOf(staged.path + "/icons") == 0555, "with a strict umask the copy is still 0444 and 0555: " + staged.error);
  const mode_t wide = umask(0);
  Remove(staged.path);
  StageResult wider = StageMod(root, staging, read);
  umask(wide);
  Check(wider.ok && ModeOf(wider.path + "/tool.js") == 0444 && ModeOf(wider.path + "/icons/x.svg") == 0444 && ModeOf(wider.path + "/icons") == 0555, "and with no umask at all: " + wider.error);
  Check(VerifyStagedMod(staging, "alex.hello", hash, staged.spec).empty(), "a read-only copy reads back");
  Check(access((staged.path + "/tool.js").c_str(), W_OK) != 0 || geteuid() == 0, "a file of the copy cannot be written by the browser's own user without changing its bits first");

  // Every bit that makes a copy something other than read-only is refused.
  const auto refused = [&](const std::string& what, const std::function<void()>& damage, const std::string& expected) {
    // Everything as a finished copy has it, so that the one thing the damage changes is the one thing that is wrong.
    Unlock(staged.path);
    Seal(staged.path);
    damage();
    const std::string reason = VerifyStagedMod(staging, "alex.hello", hash, staged.spec);
    Check(Has(reason, expected), what + ": refused with '" + expected + "': " + reason);
    StageResult redone = StageMod(root, staging, read);
    Check(redone.ok && !redone.already_there && VerifyStagedMod(staging, "alex.hello", hash, staged.spec).empty() && ModeOf(staged.path + "/tool.js") == 0444, what + ": made again, read-only: " + redone.error);
  };
  refused("a file made writable", [&] { chmod((staged.path + "/tool.js").c_str(), 0644); }, "is not read-only");
  refused("a file made executable", [&] { chmod((staged.path + "/tool.js").c_str(), 0555); }, "is not read-only");
  refused("a file made private", [&] { chmod((staged.path + "/tool.js").c_str(), 0400); }, "is not read-only");
  refused("a folder made writable", [&] { chmod((staged.path + "/icons").c_str(), 0755); }, "is not read-only");
  refused("the copy's folder made writable", [&] { chmod(staged.path.c_str(), 0755); }, "is not read-only");
  refused("an empty folder added", [&] {
    chmod(staged.path.c_str(), 0755);
    MakeDirs(staged.path + "/empty");
    Seal(staged.path);
  }, "not part of it");
  refused("a hidden folder added", [&] {
    chmod(staged.path.c_str(), 0755);
    MakeDirs(staged.path + "/.hidden");
  }, "not read");

  // A script changed in the copy, with its bits and its folders put back, is still not the copy that was read.
  {
    Unlock(staged.path);
    Write(staged.path + "/tool.js", "// a script\nconsole.log(2);\n", 0444);
    chmod((staged.path + "/icons").c_str(), 0555);
    chmod(staged.path.c_str(), 0555);
    const std::string reason = VerifyStagedMod(staging, "alex.hello", hash, staged.spec);
    Check(Has(reason, "differs from what was read") && Has(reason, "tool.js"), "a script changed, with its permissions changed back, is refused: " + reason);
    // The same size, one byte other.
    Unlock(staged.path);
    std::string bytes = Read(staged.path + "/tool.js");
    bytes[bytes.size() - 3] = '9';
    Write(staged.path + "/tool.js", bytes, 0444);
    chmod((staged.path + "/icons").c_str(), 0555);
    chmod(staged.path.c_str(), 0555);
    Check(Has(VerifyStagedMod(staging, "alex.hello", hash, staged.spec), "differs"), "a byte changed, the size and the bits as they were, is refused");
    StageResult redone = StageMod(root, staging, read);
    Check(redone.ok && Read(staged.path + "/tool.js") == "// a script\nconsole.log(1);\n", "and the copy is made again from what was read: " + redone.error);
  }

  // A copy that an older Crescent made (0600 and 0700) is not read-only: it is removed and made again.
  Remove(staged.path);
  Write(staged.path + "/manifest.json", "{}", 0600);
  chmod(staged.path.c_str(), 0700);
  StageResult old_copy = StageMod(root, staging, read);
  Check(old_copy.ok && !old_copy.already_there && ModeOf(old_copy.path + "/tool.js") == 0444, "a copy of the wrong shape is replaced: " + old_copy.error);

  // Someone else's file cannot be checked here (it needs another user), but a file that is not ours by its owner is part of the rule: the check is on the owner too.
  // The staged manifest is held to the same limit as a source manifest: a copy whose manifest is longer is not made, and one that is exactly at the limit is.
  {
    const std::string big_dir = g_root + "/ro/big";
    MakeDirs(big_dir);
    std::string manifest(kMaxModManifestBytes, ' ');
    manifest.replace(0, 2, "{}");
    manifest.back() = '\n';
    StagedCopySpec spec;
    spec.files.push_back({"manifest.json", Sha256Hex(manifest), manifest.size(), false});
    spec.files.push_back({"panel.html", Sha256Hex("x"), 1, false});
    Write(big_dir + "/manifest.json", manifest, 0444);
    Write(big_dir + "/panel.html", "x", 0444);
    chmod(big_dir.c_str(), 0555);
    fs::OpenResult big_opened;
    int big_error = 0;
    const fs::Folder big = fs::Folder::Open(big_dir, &big_opened, &big_error);
    Check(VerifyStagedFolder(big, spec).empty(), "a staged manifest of exactly the limit is read back whole: " + VerifyStagedFolder(big, spec));
    // A copy whose manifest is longer than it was made is not.
    spec.files[0].bytes = manifest.size() - 1;
    Check(!VerifyStagedFolder(big, spec).empty(), "a manifest longer than the copy is to have is refused: " + VerifyStagedFolder(big, spec));
    // A copy that is to have a manifest over the limit is refused too, whatever is on disk.
    spec.files[0].bytes = manifest.size() + 1;
    Check(!VerifyStagedFolder(big, spec).empty(), "a copy that is to have a manifest over the limit is refused: " + VerifyStagedFolder(big, spec));
    // And a copy whose files are more bytes than it is to have is not read past that.
    spec.files[0].bytes = manifest.size();
    spec.files[1].bytes = 0;
    spec.files[1].sha256 = Sha256Hex("");
    Check(!VerifyStagedFolder(big, spec).empty(), "a file with more bytes than the copy is to have is refused");
    Unlock(big_dir);
  }
}

// What StageMod adds to a manifest (the copy's own marks) is counted in the limit: the staged manifest is held to it, not only the source. A valid manifest cannot come near the
// limit (its lists are short), so the bytes the reader gave are swapped for others here: the same manifest with a long text added where only the copy's manifest sees it.
void StagedManifestLimitTests() {
  const std::string config = ConfigOf("limit"), staging = StagingOf("limit");
  MakeMod(config, "alex.hello", "alex.hello");
  fs::OpenResult opened;
  int error = 0;
  std::string why;
  const fs::Folder root = OpenStagingRoot(staging, true, &why);
  const fs::Folder mods = fs::Folder::Open(config + "/mods", &opened, &error);
  const StageResult plain = StageMod(root, staging, ReadModFromDisk(mods, "alex.hello", config + "/mods"));
  Check(plain.ok, "a mod is staged: " + plain.error);
  // The source, with its white space taken out (the staged manifest has none): what the copy adds to it is then more bytes than the source has.
  std::string minified;
  {
    const std::string text = Read(config + "/mods/alex.hello/manifest.json");
    bool in_string = false, escaped = false;
    for (const char c : text) {
      if (in_string) {
        minified += c;
        if (escaped) {
          escaped = false;
        } else if (c == '\\') {
          escaped = true;
        } else if (c == '"') {
          in_string = false;
        }
      } else if (c == '"') {
        in_string = true;
        minified += c;
      } else if (c != ' ' && c != '\n' && c != '\t' && c != '\r') {
        minified += c;
      }
    }
  }
  const size_t closing = minified.rfind('}');
  Check(closing != std::string::npos && minified.size() < kMaxModManifestBytes, "and its manifest is far from the limit");
  auto stage_with = [&](size_t padding, uint64_t* staged_bytes) {
    std::string source = minified;
    source.insert(closing, ",\"zz\":\"" + std::string(padding, 'x') + "\"");
    ModDiskRead read = ReadModFromDisk(mods, "alex.hello", config + "/mods");
    for (CodeFileInput& input : read.files.files) {
      if (input.path == kModManifestFileName) input.bytes = std::string_view(source);
    }
    StageResult result = StageMod(root, staging, read);
    *staged_bytes = 0;
    for (const CodeFile& file : result.spec.files) {
      if (file.path == kModManifestFileName) *staged_bytes = file.bytes;
    }
    return result;
  };
  uint64_t measured = 0;
  stage_with(1000, &measured);
  Check(measured > 1000 && measured < kMaxModManifestBytes, "the staged manifest is measured: " + std::to_string(measured));
  const size_t exact = 1000 + (kMaxModManifestBytes - static_cast<size_t>(measured));
  uint64_t at_limit_bytes = 0;
  const StageResult at_limit = stage_with(exact, &at_limit_bytes);
  Check(at_limit_bytes == kMaxModManifestBytes && at_limit.ok, "a staged manifest of exactly 256 KiB is staged: " + at_limit.error + " (" + std::to_string(at_limit_bytes) + " bytes)");
  uint64_t over_bytes = 0;
  const StageResult over = stage_with(exact + 1, &over_bytes);
  Check(!over.ok && Has(over.error, "256 KiB"), "one byte more is refused: " + over.error);
  Check(over.path.empty(), "and nothing is published for it");
}

// ---- Which paths are inside the staging folder ----

void StagingPathTests() {
  const std::string hash(64, 'a');
  Check(IsStagingPath({"/", "Users", "x", "Library", "Profile 1", "Crescent Mods", "alex.pomodoro", hash}), "a staged copy is in a staging path");
  Check(IsStagingPath({"/", "Users", "x", "Library", "Profile 1", "Crescent Mods"}), "so is the staging folder itself");
  Check(IsStagingPath({"/", "Users", "x", "Library", "Profile 1", "Crescent Mods", "alex.pomodoro", hash, "sub", "deeper"}), "and anything below a copy");
  Check(IsStagingPath({"/", "users", "X", "library", "PROFILE 1", "crescent mods", "a.b", hash}), "letters are compared without case: a folder that the file system calls the same is the same");
  Check(IsStagingPath({"/", "Users", "x", ".", "", "Crescent Mods", "a.b"}), "a '.' and an empty part change nothing");
  Check(IsStagingPath({"/", "somewhere", "else", "Crescent Mods", "a.b", hash}), "it does not matter what is above the name: any Profile, any user-data folder, one that no engine has seen");
  Check(IsStagingPath({"/", "a", "Crescent Mods", "..", "..", "b"}), "a '..' that leaves it again is judged on what is written: it is staged as far as the policy is concerned");
  Check(!IsStagingPath({"/", "Users", "x", "Library", "Profile 1", "Crescent Mods2", "a.b", hash}), "a folder whose name only starts the same is not");
  Check(!IsStagingPath({"/", "Users", "x", "Library", "Profile 1"}), "the Profile's folder is not");
  Check(!IsStagingPath({}) && !IsStagingPath({"/"}), "an empty path and the root are not");
  Check(!IsStagingPath({"/", "tmp", "dev-extension"}), "an unpacked extension of a person's is not");
}

// ---- Looking at a mod by name ----

void ReadByNameTests() {
  const std::string config = ConfigOf("byname");
  for (size_t i = 0; i < kMaxMods + 2; ++i) MakeDirs(config + "/mods/a." + std::to_string(1000 + i));
  MakeMod(config, "zz.late", "zz.late");
  MakeMod(config, "zz.also", "zz.also");
  const std::string staging = StagingOf("byname");
  ModsScan plain = ScanMods(config, staging);
  Check(plain.incomplete && Find(plain, "zz.late").folder.empty() && plain.absent.empty(), "a mod the listing was cut short of is not read by a plain scan, and the scan says it is not whole");
  ModsScan named = ScanMods(config, staging, {"zz.late", "zz.never", "zz.also", "crescent.menu", "../x", "Bad Id", "zz.late"});
  const ScannedMod late = Find(named, "zz.late");
  Check(named.incomplete && late.kind == ScanKind::kValid && !late.staged_path.empty() && Find(named, "zz.also").kind == ScanKind::kValid, "a mod that is asked for by name is read though the listing was cut short, and staged: " + late.stage_error);
  Check(named.absent.size() == 1 && named.absent.contains("zz.never") && Find(named, "zz.never").folder.empty(), "one that is not in mods/ is found to be gone (and only that one: a bad id is not looked at)");
  Check(named.mods.size() == kMaxMods + 2, "and the mods are the chosen ones and the named ones: " + std::to_string(named.mods.size()));
  Check(std::is_sorted(named.mods.begin(), named.mods.end(), [](const ScannedMod& a, const ScannedMod& b) { return a.folder < b.folder; }), "in byte order of the folder names");
  // A mod that was chosen is not read twice.
  ModsScan twice = ScanMods(config, staging, {"a.1000", "a.1000"});
  size_t count = 0;
  for (const ScannedMod& mod : twice.mods) count += mod.folder == "a.1000";
  Check(count == 1, "a mod that the listing chose is read once, however often it is named");
  // The number looked at by name is bounded.
  std::vector<std::string> many;
  for (size_t i = 0; i < kMaxModsReadByName + 40; ++i) many.push_back("q." + std::to_string(10000 + i));
  ModsScan bounded = ScanMods(config, staging, many);
  Check(bounded.absent.size() == kMaxModsReadByName, "at most " + std::to_string(kMaxModsReadByName) + " are looked at by name: " + std::to_string(bounded.absent.size()));
  // A mod named that is a link or a file is a mod that is not valid, never followed.
  if (symlink("/etc", (config + "/mods/zz.link").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  Write(config + "/mods/zz.file", "x");
  ModsScan odd = ScanMods(config, staging, {"zz.link", "zz.file"});
  Check(Find(odd, "zz.link").kind == ScanKind::kInvalid && Has(Find(odd, "zz.link").reason, "link") && Find(odd, "zz.file").kind == ScanKind::kInvalid, "a link or a file named is not a mod, and the link is not followed");
}

// ---- The fingerprint of mods/ ----

void StampTests() {
  const std::string mods = g_root + "/stamp/mods";
  Check(ModsStamp(mods).empty(), "no mods/: an empty stamp");
  MakeDirs(mods);
  const std::string empty = ModsStamp(mods);
  Check(!empty.empty() && ModsStamp(mods) == empty, "an empty mods/ has a stamp, and the same one each time");
  Write(mods + "/alex.one/manifest.json", "{\"a\":1}");
  const std::string one = ModsStamp(mods);
  Check(one != empty && ModsStamp(mods) == one, "a mod added gives another stamp, the same each time");
  {
    // What cannot be looked at is said apart from the stamp, which is the same with and without it.
    fs::OpenResult opened = fs::OpenResult::kFailed;
    const fs::Folder folder = fs::Folder::Open(mods, &opened);
    ModsStampTrouble trouble{1, "x"};
    Check(ModsStampOf(folder, &trouble) == one && trouble.error == 0 && trouble.path.empty(), "nothing is in the way");
    Check(chmod((mods + "/alex.one").c_str(), 0) == 0, "chmod");
    const std::string denied = ModsStamp(mods);
    Check(ModsStampOf(folder) == denied && ModsStampOf(folder, &trouble) == denied && trouble.error == EACCES && trouble.path == "alex.one", "a folder that cannot be opened is named");
    Check(chmod((mods + "/alex.one").c_str(), 0755) == 0, "chmod");
  }
  Write(mods + "/alex.one/manifest.json", "{\"a\":2}");
  struct stat info;
  Check(stat((mods + "/alex.one/manifest.json").c_str(), &info) == 0, "stat");
  // The same size, the same file (so the same inode), a modification time a nanosecond apart: seen.
  struct timespec times[2] = {{0, UTIME_OMIT}, {0, 0}};
  times[1].tv_sec = 1700000000;
  times[1].tv_nsec = 100;
  utimensat(AT_FDCWD, (mods + "/alex.one/manifest.json").c_str(), times, 0);
  const std::string at_100 = ModsStamp(mods);
  times[1].tv_nsec = 101;
  utimensat(AT_FDCWD, (mods + "/alex.one/manifest.json").c_str(), times, 0);
  struct stat after;
  stat((mods + "/alex.one/manifest.json").c_str(), &after);
  const std::string at_101 = ModsStamp(mods);
  const bool nanoseconds_kept = fs::KindOf(mods + "/alex.one/manifest.json") == fs::PathKind::kFile &&
#if defined(__APPLE__)
                                after.st_mtimespec.tv_nsec == 101;
#else
                                after.st_mtim.tv_nsec == 101;
#endif
  Check(!nanoseconds_kept || at_100 != at_101, "an edit of the same size that is a nanosecond later is seen (where the file system keeps nanoseconds)");
  // The same size, the same file and the same modification time, written in place: only the change time moves, and it is seen.
  {
    const std::string file = mods + "/alex.one/manifest.json";
    struct timespec keep[2] = {{0, UTIME_OMIT}, {0, 0}};
    keep[1].tv_sec = 1700000000;
    keep[1].tv_nsec = 500;
    utimensat(AT_FDCWD, file.c_str(), keep, 0);
    const std::string before_write = ModsStamp(mods);
    usleep(20000);
    const int fd = open(file.c_str(), O_WRONLY);
    const ssize_t put = fd >= 0 ? write(fd, "{\"a\":4}", 7) : -1;
    if (fd >= 0) close(fd);
    utimensat(AT_FDCWD, file.c_str(), keep, 0);
    Check(put == 7 && ModsStamp(mods) != before_write, "a file written in place with its modification time put back is seen: its change time moved");
  }
  // A file with the same size, name and times, but another inode (a rename over it): seen.
  Write(mods + "/alex.one/other", "{\"a\":3}");
  times[1].tv_nsec = 101;
  utimensat(AT_FDCWD, (mods + "/alex.one/other").c_str(), times, 0);
  const std::string before_swap = ModsStamp(mods);
  rename((mods + "/alex.one/other").c_str(), (mods + "/alex.one/manifest.json").c_str());
  utimensat(AT_FDCWD, (mods + "/alex.one/manifest.json").c_str(), times, 0);
  Check(ModsStamp(mods) != before_swap, "a file replaced by another of the same size and times is seen");
  Remove(mods + "/alex.one");
  Check(ModsStamp(mods) == empty || ModsStamp(mods) != one, "a mod removed gives another stamp");
  // A mods/ that is a link or a file is told from a folder, and from each other.
  MakeDirs(g_root + "/stamp/elsewhere");
  if (symlink((g_root + "/stamp/elsewhere").c_str(), (g_root + "/stamp/linked").c_str()) != 0) std::fprintf(stderr, "could not make a link\n");
  Write(g_root + "/stamp/plain", "x");
  Check(ModsStamp(g_root + "/stamp/linked") == "link" && ModsStamp(g_root + "/stamp/plain") == "file", "a link is a link and a file is a file: never followed");
  // Deeper than a mod is: bounded, no matter how deep.
  std::string deep = g_root + "/stamp/deepmods";
  MakeDirs(deep);
  std::string nested = deep;
  for (int i = 0; i < kModsStampMaxDepth + 10; ++i) {
    nested += "/d";
    mkdir(nested.c_str(), 0755);
  }
  const std::string deep_stamp = ModsStamp(deep);
  Check(!deep_stamp.empty() && deep_stamp.find(':') != std::string::npos, "a folder deeper than the walk goes is stamped, not followed to its end: " + deep_stamp);
  // Many entries: the stamp says there were more, and the walk lists no more than it may.
  const std::string crowded = g_root + "/stamp/crowded";
  MakeDirs(crowded);
  const size_t entries = kModsStampMaxEntries + 150;
  for (size_t i = 0; i < entries; ++i) {
    const int made = open((crowded + "/e" + std::to_string(i)).c_str(), O_CREAT | O_WRONLY, 0644);
    if (made >= 0) close(made);
  }
  size_t reads = 0;
  const fs::FaultHook count = [&](const std::string& op, const std::string& path) {
    if (op == "readdir" && path == crowded) ++reads;
    return 0;
  };
  std::string crowded_stamp;
  {
    const fs::ScopedFaults faults(&count);
    crowded_stamp = ModsStamp(crowded);
  }
  Check(crowded_stamp.rfind(std::to_string(kModsStampMaxEntries + 1) + ":", 0) == 0, "more entries than the walk may hold: the stamp has the cap and a line that says there were more: " + crowded_stamp);
  if (fs::FaultsAvailable()) Check(reads <= kModsStampMaxEntries + 5, "and the folder was read no further than the cap, the two dot entries and one more: " + std::to_string(reads) + " reads");
  // A stamp of a folder that was not looked at whole says so, because it cannot say that nothing changed: an edit past the budget leaves it as it was.
  Check(ModsStampIsPartial(crowded_stamp), "a crowded folder's stamp is partial");
  Check(ModsStampIsPartial(deep_stamp), "a folder deeper than the walk goes has a partial stamp");
  Check(!ModsStampIsPartial(empty) && !ModsStampIsPartial(one) && !ModsStampIsPartial(std::string()) && !ModsStampIsPartial("link") && !ModsStampIsPartial("file"),
        "a folder looked at whole, an absent one, a link and a file are not partial");
  {
    // An edit in place of a file the walk never reached: the stamp is the same, and it is partial, which is what makes the caller look at its mods by name.
    const std::string file = crowded + "/e" + std::to_string(entries - 1);
    const int fd = open(file.c_str(), O_WRONLY | O_TRUNC);
    const ssize_t put = fd >= 0 ? write(fd, "edited", 6) : -1;
    if (fd >= 0) close(fd);
    const std::string after_edit = ModsStamp(crowded);
    Check(put == 6 && ModsStampIsPartial(after_edit), "an edit beyond the budget: the stamp is partial");
  }
}

// ---- The decisions ----

ModRead Valid(const std::string& hash, bool staged = true) {
  ModRead read;
  read.kind = ModReadKind::kValid;
  read.hash = hash;
  read.permissions_hash = "p-" + hash;
  read.staged_ok = staged;
  if (!staged) read.stage_error = "the disk is full";
  return read;
}
ModRecord On(const std::string& hash) {
  ModRecord record;
  record.on = true;
  record.approved = hash;
  record.grant = "p-" + hash;
  return record;
}

void DecideModTests() {
  const ModEnvironment normal;
  // A mod that was never turned on is listed off, and nothing of it is kept.
  ModDecision d = DecideMod(nullptr, Valid("h1"), normal);
  Check(d.state == ModState::kOff && !d.want_loaded && d.unload && !d.keep_record && !d.turned_off && d.status == kModOffStatus, "a new valid mod is off, not loaded, and nothing of it is kept");
  Check(!d.record.on && d.record.approved.empty(), "and no record says it is on");
  // On, and the folder is what was approved: it runs.
  ModRecord on = On("h1");
  d = DecideMod(&on, Valid("h1"), normal);
  Check(d.state == ModState::kOn && d.want_loaded && !d.unload && d.record.on && d.record.approved == "h1" && d.keep_record && d.status == kModOnStatus && !d.turned_off, "a mod that is on and unchanged runs");
  // The content hash is unchanged after a read: nothing is decided differently (the same answer twice, and the record is not touched).
  ModDecision twice = DecideMod(&d.record, Valid("h1"), normal);
  Check(twice.record == d.record && twice.want_loaded && !twice.turned_off, "reading an unchanged mod again changes nothing");
  // On, and the folder changed: off, recorded as changed, needs approval.
  d = DecideMod(&on, Valid("h2"), normal);
  Check(!d.want_loaded && d.unload && d.turned_off && !d.record.on && d.record.approved == "h1" && d.record.changed == "h2" && d.state == ModState::kChanged && d.status == kModChangedStatus && d.keep_record,
        "a mod that is on and changed is turned off and recorded as changed, with what was approved kept");
  Check(Has(d.status, "Changed") && Has(d.status, "turn it on again"), "and says in words what the person sees");
  // Whatever turns it off takes what was allowed at run time.
  ModRecord allowed = on;
  allowed.granted = {"history.visited"};
  allowed.granted_for = "h1";
  d = DecideMod(&allowed, Valid("h2"), normal);
  Check(!d.record.on && d.record.granted.empty() && d.record.granted_for.empty(), "a change takes the grant away");
  ModRead broken = Valid("h2");
  broken.kind = ModReadKind::kInvalid;
  d = DecideMod(&allowed, broken, normal);
  Check(!d.record.on && d.record.granted.empty() && d.record.granted_for.empty(), "and so does a folder that cannot run");
  // Off, was approved before, changed since.
  ModRecord off_changed;
  off_changed.approved = "h1";
  off_changed.grant = "p-h1";
  d = DecideMod(&off_changed, Valid("h2"), normal);
  Check(d.state == ModState::kChanged && d.record.changed == "h2" && !d.record.on && !d.turned_off && d.unload && !d.want_loaded, "an off mod that changed since it was approved says so, and was not turned off now");
  d = DecideMod(&off_changed, Valid("h1"), normal);
  Check(d.state == ModState::kOff && d.record.changed.empty() && !d.want_loaded && d.unload, "an off mod back to what was approved is off, and says nothing of a change");
  // Nothing in the folder turns a mod on, whatever it says or holds: an approved but off mod stays off.
  d = DecideMod(&off_changed, Valid("h1"), normal);
  Check(!d.record.on && !d.want_loaded, "a mod that was approved once and is off stays off, whatever the folder holds");
  // A changed mod that came back to the approved hash while it was off is not turned on.
  ModRecord back = d.record;
  d = DecideMod(&back, Valid("h1"), normal);
  Check(!d.record.on && !d.want_loaded, "and again");
  // On, folder now invalid: turned off.
  ModRead invalid;
  invalid.kind = ModReadKind::kInvalid;
  invalid.reason = "FILES: a link";
  d = DecideMod(&on, invalid, normal);
  Check(!d.want_loaded && d.unload && d.turned_off && !d.record.on && d.record.approved == "h1" && d.state == ModState::kCannotLoad && Has(d.status, "a link"), "a mod that is on and now breaks a rule is turned off, with the reason");
  d = DecideMod(nullptr, invalid, normal);
  Check(d.state == ModState::kCannotLoad && !d.want_loaded && !d.keep_record && !d.turned_off, "a new mod that breaks a rule is listed so, and nothing of it is kept");
  ModRead newer;
  newer.kind = ModReadKind::kNeedsNewer;
  d = DecideMod(&on, newer, normal);
  Check(d.state == ModState::kNeedsNewer && d.status == kModNeedsNewerStatus && d.turned_off && !d.want_loaded && d.unload, "a mod that needs a newer Crescent is turned off and says so");
  // Unreadable: nothing is known, so nothing is changed.
  ModRead unreadable;
  unreadable.kind = ModReadKind::kUnreadable;
  unreadable.reason = "alex.x could not be opened";
  ModEnvironment running = normal;
  running.running = true;
  d = DecideMod(&on, unreadable, running);
  Check(d.record == on && d.want_loaded && !d.unload && !d.turned_off && !d.uninstall && !d.remove_staged && d.state == ModState::kCannotLoad && Has(d.status, "nothing was changed"), "a folder that could not be read changes nothing, and a mod that runs goes on running");
  d = DecideMod(&on, unreadable, normal);
  Check(d.record == on && !d.want_loaded && !d.unload && !d.uninstall, "a mod that was not running is not started by a read that failed, and not removed");
  // Gone: unloaded, removed and cleaned up, even when it was off.
  ModRead gone;
  gone.kind = ModReadKind::kGone;
  d = DecideMod(&on, gone, normal);
  Check(d.uninstall && d.remove_staged && d.unload && !d.want_loaded && !d.keep_record && d.record.Empty(), "a folder that is gone unloads the mod, removes it and its staged copies, and forgets its record");
  d = DecideMod(nullptr, gone, normal);
  Check(d.uninstall && d.remove_staged && !d.keep_record, "and the same for a mod that never had a record");
  // Staged copy not made: an approved mod does not run.
  d = DecideMod(&on, Valid("h1", /*staged=*/false), normal);
  Check(!d.want_loaded && d.unload && d.state == ModState::kCannotLoad && d.record.on && Has(d.status, "the disk is full"), "a mod whose copy could not be made does not run, and the person's choice is kept");
  // Safe mode and private Profiles load none, and change no record.
  ModEnvironment safe = normal;
  safe.safe_mode = true;
  d = DecideMod(&on, Valid("h1"), safe);
  Check(!d.want_loaded && d.unload && d.record == on && d.state == ModState::kHeldBack && d.status == kModHeldBackStatus && !d.turned_off, "safe mode loads no mod, and keeps what the person chose");
  ModEnvironment priv = normal;
  priv.regular_profile = false;
  d = DecideMod(&on, Valid("h1"), priv);
  Check(!d.want_loaded && d.unload && d.record == on, "a private or Guest Profile never loads a mod");
  d = DecideMod(nullptr, Valid("h1"), priv);
  Check(!d.want_loaded && d.unload, "not even one that was never turned on");
  // A record that is empty is not kept.
  ModRecord empty;
  d = DecideMod(&empty, Valid("h1"), normal);
  Check(!d.keep_record, "an empty record is not kept");
}

void TurnOnTests() {
  const ModEnvironment normal;
  TurnOnDecision d = DecideTurnOn(nullptr, Valid("h1"), "h1", normal);
  Check(d.ok && d.record.on && d.record.approved == "h1" && d.record.grant == "p-h1" && d.record.changed.empty(), "the click for the content shown turns the mod on, and records what was approved");
  ModRecord changed;
  changed.approved = "h1";
  changed.changed = "h2";
  d = DecideTurnOn(&changed, Valid("h2"), "h2", normal);
  Check(d.ok && d.record.approved == "h2" && d.record.grant == "p-h2" && d.record.changed.empty() && d.record.on, "approving a changed mod replaces what was approved, and clears the change");
  d = DecideTurnOn(nullptr, Valid("h2"), "h1", normal);
  Check(!d.ok && Has(d.refusal, "changed after it was shown"), "the folder changed after the prompt was shown: not turned on");
  d = DecideTurnOn(nullptr, Valid("h1"), "", normal);
  Check(!d.ok, "a click that names no content is refused");
  ModRead invalid;
  invalid.kind = ModReadKind::kInvalid;
  invalid.reason = "FILES: a link";
  d = DecideTurnOn(nullptr, invalid, "h1", normal);
  Check(!d.ok && Has(d.refusal, "can't be loaded") && Has(d.refusal, "a link"), "a mod that breaks a rule is not turned on");
  ModRead newer;
  newer.kind = ModReadKind::kNeedsNewer;
  Check(!DecideTurnOn(nullptr, newer, "h1", normal).ok, "nor one that needs a newer Crescent");
  ModRead unreadable;
  unreadable.kind = ModReadKind::kUnreadable;
  Check(!DecideTurnOn(nullptr, unreadable, "h1", normal).ok, "nor one that could not be read");
  ModRead gone;
  gone.kind = ModReadKind::kGone;
  Check(!DecideTurnOn(nullptr, gone, "h1", normal).ok, "nor one that is gone");
  d = DecideTurnOn(nullptr, Valid("h1", false), "h1", normal);
  Check(!d.ok && Has(d.refusal, "copy could not be made"), "nor one whose copy was not made");
  ModEnvironment priv = normal;
  priv.regular_profile = false;
  Check(!DecideTurnOn(nullptr, Valid("h1"), "h1", priv).ok, "no mod is turned on in a private or Guest Profile");
  ModEnvironment safe = normal;
  safe.safe_mode = true;
  Check(DecideTurnOn(nullptr, Valid("h1"), "h1", safe).ok, "safe mode lets the click be recorded (the mod is held back, not refused)");
  ModRecord on = On("h1");
  Check(!DecideTurnOff(&on).on && DecideTurnOff(&on).approved == "h1" && DecideTurnOff(&on).grant == "p-h1", "turning off keeps what was approved");
  Check(!DecideTurnOff(nullptr).on, "and turning off a mod with no record is off");
}

void OutsideTests() {
  ModRecord on = On("h1");
  ModRecord off = On("h1");
  off.on = false;
  OutsideDecision d = DecideOutside(&on, OutsideEvent::kDisabled, true, false);
  Check(d.record_off && !d.disable_again && !d.verify, "turned off in the extensions page: the person's choice is kept as off");
  d = DecideOutside(&on, OutsideEvent::kUninstalled, true, false);
  Check(d.record_off && !d.disable_again, "removed in the extensions page: off");
  d = DecideOutside(&off, OutsideEvent::kDisabled, true, false);
  Check(!d.record_off, "disabling a mod that is off changes nothing");
  d = DecideOutside(nullptr, OutsideEvent::kDisabled, true, false);
  Check(!d.record_off && !d.disable_again, "a mod with no record: nothing to keep");
  for (const OutsideEvent event : {OutsideEvent::kEnabled, OutsideEvent::kLoaded, OutsideEvent::kReloaded}) {
    d = DecideOutside(&off, event, true, false);
    Check(d.disable_again && !d.verify && !d.record_off, "on in the extensions page without the person's click in Crescent: turned off again");
    d = DecideOutside(nullptr, event, true, false);
    Check(d.disable_again, "a mod with no record that is turned on there is turned off again");
    d = DecideOutside(&on, event, false, false);
    Check(d.disable_again && !d.verify, "a copy that is not the approved one is turned off");
    d = DecideOutside(&on, event, true, true);
    Check(d.disable_again, "in safe mode no mod runs");
    d = DecideOutside(&on, event, true, false);
    Check(!d.disable_again && d.verify && !d.record_off, "a mod that is on, from the approved copy: it runs, and its copy is read back");
  }
}

}  // namespace

int main() {
  const char* tmp = std::getenv("TMPDIR");
  std::string pattern = std::string(tmp && *tmp ? tmp : "/tmp") + "/crescent-mods-load-XXXXXX";
  const char* made = mkdtemp(pattern.data());
  if (!made) return 2;
  g_root = made;
  IdentityTests();
  StagedPathRuleTests();
  StagingPathTests();
  StagedManifestLimitTests();
  ReadAndStageTests();
  RefusalTests();
  HistoryModTests();
  ScanFolderTests();
  IncompleteScanTests();
  SweepTests();
  AncestorSwapTests();
  ReadOnlyTests();
  ReadByNameTests();
  StampTests();
  DecideModTests();
  TurnOnTests();
  OutsideTests();
  Remove(g_root);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
