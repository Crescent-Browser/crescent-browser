// Copyright 2026 Crescent Authors. MIT License.
// A code item (docs/plans/v0.2/themes-boosts-mods.md, B5): the manifest of a mod, a SuperBoost's code, a script or a hook, its canonical JSON, the content
// hash a person's approval names, and what the approval prompt says about it. The browser, the CLI and a later verifier all use these rules, so they agree.
//
// Everything here is pure. The caller lists the files and says what it found about each (their bytes or digests, sizes, exec bits, and whether each is an
// ordinary file or a link); nothing here reads a file, asks the time or starts a thread.
//
// The manifest, whose SHA-256 is the content hash, is canonical JSON (canonical_json.h):
//
//   {"files":[{"bytes":912,"exec":false,"path":"manifest.json","sha256":"…"}],"id":"alex.pomodoro","kind":"mod","match":null,"permissions":{…},"v":1}
//
//   `files` sorted bytewise by path. `match` is null but for a boost: {"exclude","frames","http","paths","run_at","sites","world"}. `permissions` is, for a
//   mod, {"chrome","crescent","history_hosts","hosts","optional"} and, only when they hold something, "content_scripts", "optional_chrome" and
//   "optional_hosts"; for a boost {"crescent"}; for a script or a hook {"secrets"}. Every list is sorted bytewise and names a thing once; the content scripts
//   are sorted by their own canonical text.
//
// WHO TRUSTS WHAT. A manifest that came from elsewhere proves nothing by itself: a sender can write one that names fewer permissions or sites than the files
// ask for. Whoever receives code builds the item again from the files it has, reading `match` and `permissions` from them (boost.toml, manifest.json), and
// approves the hash of that.
//
// PUTTING FILES ON DISK. These rules are about names; they cannot see the disk they are written to. Whoever writes an item (to quarantine or to the config
// folder) checks every folder above the destination, creates each file and folder with exclusive creation (never opening what is there), and fails when
// something at the destination is a link, a reparse point, or answers to the name only as its 8.3 alias (a Windows volume finds PROGRA~1 and the long name
// alike).
//
// C++20, standard library only, no exceptions.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/mod_permissions.h"

namespace crescent::config {

inline constexpr int kCodeItemVersion = 1;

enum class CodeKind { kMod, kBoost, kScript, kHook };
std::string_view CodeKindName(CodeKind kind);  // "mod", "boost", "script", "hook"
std::optional<CodeKind> CodeKindFromName(std::string_view name);

// ---- Limits ----

inline constexpr size_t kMaxCodePathBytes = 512;
inline constexpr size_t kMaxCodeNameBytes = 255;  // one part of a path
inline constexpr size_t kMaxModFiles = 2000;
inline constexpr uint64_t kMaxModBytes = 20u * 1024u * 1024u;  // all of a mod's files together
inline constexpr uint64_t kMaxBoostTomlBytes = 64u * 1024u;
inline constexpr uint64_t kMaxCodeBoostCssBytes = 256u * 1024u;
inline constexpr uint64_t kMaxCodeBoostScriptBytes = 512u * 1024u;
inline constexpr uint64_t kMaxScriptBytes = 20u * 1024u * 1024u;  // a script or a hook
inline constexpr size_t kMaxScriptIdBytes = 128;                  // a script's name, and each name of a hook: "<kind>.<id>" is one folder name in quarantine
inline constexpr size_t kMaxContentScripts = 50;                  // the declarations of a mod's content_scripts
inline constexpr size_t kMaxCodeListItems = 500;                  // one list of permissions or sites
inline constexpr size_t kMaxCodeListItemBytes = 512;
inline constexpr size_t kMaxCodeProblems = 50;
inline constexpr size_t kMaxCodeManifestBytes = 8u * 1024u * 1024u;

// ---- What the caller found ----

enum class CodeFileType { kRegular, kSymbolicLink, kOther };  // kOther: a folder, a socket, a device

struct CodeFileInput {
  std::string path;  // from the item's folder, "/" separated, as the file system spells it
  CodeFileType type = CodeFileType::kRegular;
  bool hard_linked = false;  // the file system counts more than one link to it
  // Whether it may be run. A system without the bit (Windows), and a reader of quarantine (whose files are never executable), passes the value of the manifest
  // the file came with.
  bool exec = false;
  // The content, when the caller has read it: the digest, the size and `native_binary` are then taken from it. It has to stay alive during the call.
  std::optional<std::string_view> bytes;
  // Without `bytes`: the SHA-256 in 64 lowercase hex digits, the size, and IsNativeBinary of the file's first bytes.
  std::string sha256;
  uint64_t size = 0;
  bool native_binary = false;
};

// ---- The manifest ----

struct CodeFile {
  std::string path;
  std::string sha256;
  uint64_t bytes = 0;
  bool exec = false;
  bool operator==(const CodeFile&) const = default;
};

// Where a boost runs. A boost without `sites` in boost.toml runs on the site its folder is named after: the caller passes that name. `http` is boost.toml's
// `http = true`, which adds http to the https pages (the design's list of match keys does not name it; without it, adding it would not show in the prompt).
struct BoostMatch {
  std::vector<std::string> sites, paths, exclude;
  bool http = false;
  std::string frames = "top";      // "top" or "all"
  std::string world = "isolated";  // "isolated" or "main"
  std::string run_at = "idle";     // "start", "end" or "idle"
  bool operator==(const BoostMatch&) const = default;
};

// One declaration of a mod's content_scripts, with everything that says where and how its scripts run. A change to any of it is a change of what the mod can
// reach, so it is part of the permissions. (A host permission is another thing: it lets the mod's own pages and worker reach a whole site.) The words are
// Crescent's, as a boost's are: Chromium's "document_start", "document_end", "document_idle", "ISOLATED" and "MAIN" are start, end, idle, isolated and main.
struct ContentScript {
  std::vector<std::string> matches, exclude_matches, include_globs, exclude_globs;
  bool all_frames = false;                // manifest.json's all_frames: the scripts also run in the frames inside a page
  bool match_about_blank = false;         // and in about:blank frames
  // and in frames that take their parent's origin (about:blank, data:, blob:, ...). Whether it is written matters: left out, Chromium takes the mode from
  // match_about_blank, and written as false it is never. So the two are told apart, and what a script reaches is read from the mode Chromium ends up with.
  std::optional<bool> match_origin_as_fallback;
  std::string world = "isolated";         // "isolated" or "main"
  std::string run_at = "idle";            // "start", "end" or "idle": start comes first, idle last
  bool operator==(const ContentScript&) const = default;
};

// The lists a kind does not have stay empty.
struct CodePermissions {
  // A mod. `chrome` is manifest.json's permissions and `hosts` its host_permissions. `content_scripts` are the declarations of its content_scripts, each with
  // its whole scope. `crescent`, `optional` and `history_hosts` are the crescent key's permissions, optional_permissions and history_hosts, `optional_chrome`
  // and `optional_hosts` manifest.json's optional_permissions and optional_host_permissions.
  std::vector<std::string> chrome, hosts, crescent, optional, optional_chrome, optional_hosts, history_hosts;
  std::vector<ContentScript> content_scripts;
  // A boost has `crescent` (boost.toml's permissions). A script or a hook has the names of the secrets it declares.
  std::vector<std::string> secrets;
  bool operator==(const CodePermissions&) const = default;
};

struct CodeItem {
  CodeKind kind = CodeKind::kMod;
  std::string id;
  std::vector<CodeFile> files;      // sorted bytewise by path
  std::optional<BoostMatch> match;  // a boost has one, the others none
  CodePermissions permissions;      // every list sorted, without repeats
  bool operator==(const CodeItem&) const = default;
};

struct CodeItemInput {
  CodeKind kind = CodeKind::kMod;
  std::string id;
  std::vector<CodeFileInput> files;
  std::optional<BoostMatch> match;
  CodePermissions permissions;
};

// ---- Building ----

enum class CodeProblemArea { kId, kFiles, kMatch, kPermissions, kManifest };
struct CodeProblem {
  CodeProblemArea area = CodeProblemArea::kFiles;
  std::string path;     // the file it is about, made safe to show; empty when it is about none
  std::string message;  // a sentence without a full stop, which names the file
};

// Either an item and no problem, or no item and at least one. At most kMaxCodeProblems are listed; `more_problems` counts the rest.
struct CodeItemResult {
  std::optional<CodeItem> item;
  std::vector<CodeProblem> problems;
  size_t more_problems = 0;
};

// Every rule of the kind; an item that breaks one cannot be approved.
//   * id: a mod's "<user>.<name>", each 1 to 32 of a-z, 0-9 and "-", starting with a letter or digit; a boost's 1 to 64 of a-z, 0-9, "." and "-", starting
//     with a letter or digit; a script's file name in scripts/; a hook's "<event>" (hooks/<event>) or "<event>.d.<name>" (hooks/<event>.d/<name>). An id
//     is a folder's name, so it also passes CheckCodePath and is in small letters (its own case folding): no two ids are one folder anywhere.
//   * host grants and match patterns (hosts, optional_hosts, content_scripts matches and exclude_matches) must be patterns Chromium reads: a path, a lower-case
//     scheme it grants, an ASCII host name (an international name in its xn-- form; an IP address in [ ] is refused), a well-formed port that only http, https, ftp,
//     ws and wss patterns may have, and file patterns only as file:///path. Chromium drops the others without a word, and some it reads but Crescent does not
//     (those are restrictions, below), so a manifest with one is refused by name. A boost's sites that hold a character that shows nothing, or a host that is
//     not ASCII, are refused by name too.
//   * paths: CheckCodePath, and no two files that are one on a file system that ignores case (or how an accent is put together), folders included.
//   * files: ordinary files, no links; a mod has manifest.json and neither node_modules nor a native binary; a boost holds script.js, style.css, zap.css
//     and boost.toml only, and at least one of the first three; a script or a hook is exactly its one file.
//   * the limits above.
// It does not refuse "crescent." mod ids, which are those of the mods that ship with Crescent: whoever takes code from elsewhere refuses them.
CodeItemResult BuildCodeItem(const CodeItemInput& input);

// The canonical JSON of an item that BuildCodeItem or ParseCodeItem gave. Empty for one that canonical JSON cannot hold (text that is not UTF-8).
std::string CodeItemManifest(const CodeItem& item);
// SHA-256 of CodeItemManifest, in 64 lowercase hex digits: the content hash.
std::string CodeItemHash(const CodeItem& item);
// SHA-256 of the manifest's `permissions` object alone, for keeping what a person granted, with the host grants (`hosts` and `optional_hosts`) in the form
// NormalizeHostPermission gives, so two spellings of one grant are one hash. The content hash keeps the text as written.
std::string CodePermissionsHash(const CodeItem& item);
// A host permission as Chromium reads it: the scheme and the host in small letters, one trailing dot of the host dropped, and the path ignored ("/*"), as it is
// for a host permission. The path of a file: pattern is kept. Anything that is not a pattern is returned as it is. Internationalized names are not converted.
std::string NormalizeHostPermission(std::string_view pattern);
std::string CodeItemKey(const CodeItem& item);  // "<kind>.<id>": the name in quarantine and in the trust store

// Reads a manifest back. It must be exactly the canonical text of an item that passes every rule, so the hash of the text is the item's hash. (Whether a file is
// a native binary is not in a manifest, so that rule is BuildCodeItem's alone.)
CodeItemResult ParseCodeItem(std::string_view manifest);

// ---- Rules a loader or a validator shares ----

// Why `id` is not one of the kind's, or empty.
std::string CheckCodeItemId(CodeKind kind, std::string_view id);
// Why a path cannot be in a code item, as words that follow its name ("is a link"), or empty. A path is relative, "/" separated, valid UTF-8 in NFC, at most
// 512 bytes, no empty, "." or ".." part, no part that starts with a dot or is longer than 255 bytes, no control character, no invisible one (soft hyphen,
// joiners, bidirectional controls, variation selectors and the like: Unicode's Default_Ignorable_Code_Point; the refusal names the code point), and nothing
// Windows cannot hold (\ < > : " | ? *, a part ending in a dot or a space, a device name such as CON or COM1).
std::string CheckCodePath(std::string_view path);
// Whether a part of the path starts with a dot. A mod's loader leaves such files out before it builds the item.
bool IsHiddenCodePath(std::string_view path);
// Whether a file that starts with these bytes is a compiled program (ELF, Mach-O or PE). 64 bytes are enough.
bool IsNativeBinary(std::string_view head);
// `text` as it can be shown in one line: what is not plain text, and every invisible character, is written as \u{AD} or \x.., and a long text is cut with "…".
std::string PrintableCodeText(std::string_view text);
// The same, never cut: for what a person reads in full before agreeing (a file shown in the approval prompt, a name).
std::string WholeCodeText(std::string_view text);
// For the raw text of a file, never cut, in which two different texts never look the same: "\u{202E}" that somebody typed and the character it stands for do not. Where a
// backslash could be taken for the start of such a mark, or stands right before one, each backslash of the run is written twice: a mark is real when an odd number of them
// stands before its "u{" or "x". Every other backslash is as it is. Use it once, on the text itself: a sentence that quotes a text already has marks in it.
std::string ExactCodeText(std::string_view text);

// ---- What changed ----

struct CodeFileDelta {
  enum class Change { kAdded, kRemoved, kChanged };
  Change change = Change::kChanged;
  std::string path;
  uint64_t old_bytes = 0, new_bytes = 0;
  bool contents = false;  // the bytes differ (kChanged can be the exec bit alone)
  bool old_exec = false, new_exec = false;
  bool operator==(const CodeFileDelta&) const = default;
};

// The entries of a boost's match lists that one version has and the other lacks.
struct CodeMatchLists {
  std::vector<std::string> sites, paths, exclude;
  bool operator==(const CodeMatchLists&) const = default;
};

struct CodeChange {
  bool first = false;  // there was nothing to compare with
  bool same = false;   // the same content hash
  std::vector<CodeFileDelta> files;  // sorted by path; for `first`, every file, added
  // Every entry added and removed, list by list, each list sorted; all empty for `first`. The words of a boost's match (frames, world, run_at, http) are in
  // the two items' `match`.
  // Host grants are compared as NormalizeHostPermission reads them and listed as written. `content_scripts` holds the declarations a version has that the
  // other lacks as a whole.
  CodePermissions gained, lost;
  CodeMatchLists match_added, match_removed;
  // Sentences about a boost's paths, exclude, frames, world, run_at and http, and about each content script declaration that no earlier one covers: what
  // differs from the one it grew from (the one with the most patterns in common), in either direction.
  std::vector<std::string> match_changes;
  // What the code can do or reach grew, so it needs a person's approval again: a new declaration in any permission list, required or optional; a content
  // script that no earlier declaration covers (see below); a history permission left without named sites; for a boost a new site, a path pattern no earlier one covers, the end of such a limit, an
  // exclusion taken away, every frame, the page's own JavaScript world, an earlier start, http, or a script where there was none; for a script or a hook the
  // exec bit. A declaration is covered by an earlier one only if frames, the mode for frames that take their parent's origin (as Chromium ends up with it,
  // from match_origin_as_fallback and match_about_blank), the world, run_at and include_globs are all the same, its patterns are among the earlier ones' and its exclusions (patterns and globs) hold all of the earlier ones'. Chromium's rules for frames
  // and worlds are not modelled, so any other change, even a narrowing, asks again. A pattern is compared as written (a boost's path pattern as a plain prefix and
  // "*" covers longer ones), and two earlier declarations that together reach what one does do not cover it: that is the safe side.
  bool permissions_grew = false;
};
// `approved` is what the person agreed to last under the same key, or null for none (an item of another kind or id counts as none).
CodeChange CompareCodeItems(const CodeItem* approved, const CodeItem& next);

// ---- What the prompt says ----

// The permissions of chrome.crescent, their sentences and the rest of what is known about each (B2) are in mod_permissions.h: kCrescentPermissions, in the order
// the prompt lists them. The two history sentences name the mod's history_hosts where %s stands.

enum class CodeAskKind {
  kSite,      // a boost's site
  kScope,     // how far a boost, a script or a hook reaches
  kCrescent,  // a chrome.crescent permission
  kHost,      // a site a mod can read and change
  kMatch,     // pages a mod's content scripts run in
  kBrowser,   // a Chromium permission; `name` is it, so Chromium's own sentence can take the place of `text`
  kSecret,
  kHistory,  // history hosts named without a history permission
};
struct CodeAsk {
  CodeAskKind kind = CodeAskKind::kCrescent;
  std::string name;  // the permission, pattern, site or secret
  std::string text;  // names it in full
  bool is_new = false;  // the approved version did not declare it this way (required or optional); never set for a first version
  bool later = false;   // optional: asked for when it is first needed
  bool operator==(const CodeAsk&) const = default;
};
struct CodeFileLine {
  std::string path;
  std::string note;  // "1.2 KB", "new file, 912 bytes", "changed, 912 bytes to 1.0 KB", "removed"
  std::optional<CodeFileDelta::Change> change;  // none for a first version
  bool operator==(const CodeFileLine&) const = default;
};
struct CodePrompt {
  std::string kind_text;    // "A mod", "A SuperBoost", "A script", "A hook"
  std::string size_text;    // "6 files, 14 KB"
  std::string runs_inside;  // a boost with script.js: "Runs inside pages on mail.google.com while you are signed in there"
  std::vector<CodeAsk> asks;       // everything the new version asks for, one line for each declaration
  std::vector<CodeAsk> no_longer;  // what the approved version declared and this one does not
  std::vector<std::string> match_changes;
  std::vector<CodeFileLine> files;  // a first version: every file; a later one: the files that changed
};
CodePrompt DescribeCodeItem(const CodeItem* approved, const CodeItem& next);

}  // namespace crescent::config
