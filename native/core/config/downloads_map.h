// Copyright 2026 Crescent Authors. MIT License.
// downloads.toml: the person's rules for downloads. The portable half: reading the `[download.<id>]` tables, choosing the rule for a download, checking a folder,
// filling a name, deciding whether a finished file may be opened and whether an old one is due for the Trash. The browser half starts downloads, looks at the disk,
// opens files and moves them. Every fact that only the file system or Chromium knows (identities, real paths, the extension) is an input here, and a missing one
// refuses. Design: docs/plans/v0.2/files-and-rules.md, (g) downloads.toml.
//
//   [download.bank]
//   site = "mybank.com"                # or a list of up to 10: the page the download started on, or where the file came from
//   type = "pdf"                       # an extension or a kind, or a list of up to 20: image, video, audio, archive, document, installer
//   folder = "{path:finance}"          # ~/..., {home}, {downloads}, {documents}, {desktop}, {path:name} or a full path
//   name = "{date}-{name}"             # {name}, {date}, {time}, {site}, {host}; the extension is always the one the browser gave
//   open_with = "default"              # or "{path:name}", an app of local/paths.toml
//   clean_after_days = 7               # 1 to 365
//   order = -10                        # lower is looked at first; default 0
//   profile = "Personal"               # optional: only this Profile
//
// The id is the table's name ([a-z0-9][a-z0-9_-]{0,47}, entry_id.h). A rule needs `site` or `type`, and at least one of `folder`, `name`, `open_with` and
// `clean_after_days`. A table that is wrong in any way is ignored on its own, with one warning ("download.bank: needs site or type"; the status line and Settings put
// "downloads.toml: " in front), and every other table still applies. The file as a whole never fails. The first kMaxDownloadRules tables that read cleanly, in the
// file's order, are used; they are looked at by `order`, then by their place in the file. local/downloads.toml is laid over the shared file by id (OverlayEntries,
// "download": a local table replaces the shared one with the same id as a whole, and local tables come after the shared ones).
//
// The first matching rule wins as a whole: rules do not combine. A rule that wins and cannot be used (its folder is unknown or refused) does nothing, and no later
// rule takes its place: the download goes where it would without rules.
//
// Rules run before Chromium's checks and change only the folder and the name. Nothing here can change what Chromium or Safe Browsing decides about a file: a plan
// (DownloadPlan) holds no danger state at all, and opening a file is a separate question (DecideDownloadOpen), asked after the download is complete and its verdict is
// final. Every input of that question starts at the answer that refuses.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/config/entry_id.h"
#include "native/core/config/links_map.h"  // PatternNormalizer
#include "native/core/config/loader.h"    // Os
#include "native/core/config/places.h"
#include "native/core/config/toml.h"

namespace crescent::config {

// The file this reads (loader.h's kKnownFiles has it too).
inline constexpr char kDownloadsFileName[] = "downloads.toml";
// The same file for this computer only, laid over it by id (CombineDownloadFiles).
inline constexpr char kLocalDownloadsFileName[] = "local/downloads.toml";

inline constexpr size_t kMaxDownloadRules = 100;
inline constexpr size_t kMaxDownloadsWarnings = 20;
inline constexpr size_t kMaxDownloadSites = 10;
inline constexpr size_t kMaxDownloadTypes = 20;
inline constexpr size_t kMaxDownloadTypeBytes = 20;
inline constexpr size_t kMaxDownloadNameTemplateBytes = 200;
inline constexpr size_t kMaxDownloadNameBytes = 200;  // of a filled file name, its extension included
inline constexpr int kMinCleanAfterDays = 1;
inline constexpr int kMaxCleanAfterDays = 365;
inline constexpr size_t kMaxCleanupRecords = 5000;
inline constexpr size_t kMaxCleanupPerPass = 100;
inline constexpr int kMaxCleanupAttempts = 3;  // moves to the Trash that failed, a day or more apart, before a record is given up
inline constexpr int64_t kMaxCleanupSweepGapMs = 48LL * 60 * 60 * 1000;  // a sweep that comes later than this after the one before moves nothing
inline constexpr char kDownloadRuleKeys[] = "site, type, folder, name, open_with, clean_after_days, order and profile";
inline constexpr char kOpenWithDefault[] = "default";
// Why a rule does not open a file: said about the addresses, never about the file.
inline constexpr char kDownloadAddressesNotLookedUp[] = "the addresses it came from could not be looked up in Safe Browsing's malware list, or may be on it";
inline constexpr char kDownloadNotOnLocalVolume[] = "it is not on a disk of this computer";
inline constexpr size_t kDownloadHeadBytes = 64 * 1024;  // of a finished file that is not text: what DownloadContentCheck looks at
inline constexpr size_t kMaxDownloadsOpened = 3;  // files that rules ask to open in any kDownloadOpenWindowMs, in the whole browser, with those that are being read
inline constexpr int64_t kDownloadOpenWindowMs = 60 * 1000;

// ---- The file ----

struct DownloadRule {
  std::string id;
  std::vector<std::string> sites;  // normalized; empty: any site
  std::vector<std::string> types;  // lower case: extensions without the dot, or kind words; empty: any type
  std::string folder;              // as written; empty: not set
  std::string name;                // the template; empty: not set
  std::string open_with;           // "default" or "{path:name}"; empty: not set
  int clean_after_days = 0;        // 0: not set
  int64_t order = 0;
  std::string profile;             // a Profile's name, trimmed, as written; empty: every Profile
  bool local_only = false;         // the folder is written as a full path: it works on this computer only
  std::string file = kDownloadsFileName;  // the file that declares it: this one, or kLocalDownloadsFileName
  bool operator==(const DownloadRule&) const = default;
};

struct DownloadsResolved {
  std::vector<DownloadRule> rules;    // the tables that read cleanly, in the order they are looked at
  std::vector<std::string> warnings;  // one line per problem, at most kMaxDownloadsWarnings
  size_t more_warnings = 0;
  std::vector<std::string> dropped;  // the ids of the good tables past the first kMaxDownloadRules, in the file's order
  const DownloadRule* Find(std::string_view id) const;
  bool operator==(const DownloadsResolved&) const = default;
};

// The warning about the rules past the cap.
std::string DownloadsCapWarning(size_t ignored);

// Reads the merged downloads.toml. Never fails. `normalizer` is the browser's rule for a site (links_map.h). Without one (the command-line tool has no URL parser) a
// site is held to a stricter rule than the browser's: a host name or address, with an http or https address around it allowed. With `places` (this computer's folders and
// local/paths.toml), an unknown {path:name} and a folder that would be refused as it is written are warnings too; the rule is kept either way, since the answer
// can change. A folder word whose folder `places` does not give (the command-line tool knows no Downloads folder) is not looked at.
DownloadsResolved ResolveDownloads(const Value& merged, const PatternNormalizer& normalizer = PatternNormalizer(), const PlaceInputs* places = nullptr);

// downloads.toml and local/downloads.toml read together, by the one rule the browser and `crescent config check` share. `resolved` is the shared file with the local one
// laid over it by id (OverlayEntries); each rule says which file declares it. Each file says what is wrong with its own tables, also a shared table that is replaced
// (another computer reads it). What the cap on rules does to the two together can differ from what it does to either one (a local table with a new id is one more, and
// one that replaces a shared table moves to the end). A file whose ignored rules differ, and a local file with an ignored table that replaces a shared one, has its own
// count of them taken back and is told their ids, first.
struct DownloadsFileWarnings {
  std::vector<std::string> warnings;  // at most kMaxDownloadsWarnings
  size_t more_warnings = 0;
};
struct CombinedDownloads {
  DownloadsResolved resolved;
  DownloadsFileWarnings shared;
  DownloadsFileWarnings local;
};
CombinedDownloads CombineDownloadFiles(const Value& shared, const Value& local, const PatternNormalizer& normalizer = PatternNormalizer(), const PlaceInputs* places = nullptr);

// ---- Kinds and names of files ----

// Whether `type` (lower case) is one of the kind words: image, video, audio, archive, document, installer.
bool IsDownloadKind(std::string_view type);
// Whether the file named `file_name` is of `type`: a kind word, or an extension ("pdf", "gz" and "tar.gz" all match "a.tar.gz" but the last only there).
bool DownloadTypeMatches(std::string_view type, std::string_view file_name);

// ---- A name from a template ----

struct NameValues {
  std::string name;  // the name Chromium chose, without its extension
  std::string date;  // "2026-12-13", local time
  std::string time;  // "141502"
  std::string site;  // of the page the download started on
  std::string host;  // where the file came from
};

// The name without its extension: the template filled in one pass, then made safe whatever the values held. Separators (/ and \), control and direction characters
// and bytes that are not UTF-8 are taken out; < > : " | ? * become _; spaces at both ends and dots at the end go; a leading . becomes _; a name Windows reserves (CON,
// NUL, COM1 and the rest, with or without an extension) gets _ in front; at most kMaxDownloadNameBytes, cut between characters. Empty when nothing is left: keep the
// name Chromium chose. The browser still passes the result through Chromium's own cleaning.
std::string FillDownloadName(std::string_view name_template, const NameValues& values);

// ---- One download ----

struct DownloadSubject {
  std::string page_host;  // the host of the page the download started on; empty when there is none
  std::string file_host;  // the host the file came from; empty for blob:, data: and the like
  std::string site;       // the site (registrable domain) of the page, as the browser computes it; empty: the host without "www."
  // The name Chromium chose, without folders, in the two parts Chromium itself sees: the extension is its base::FilePath::Extension() (with the dot; ".cpio.gz" and
  // ".tar.gz" are one; empty when there is none) and the stem is the rest. The two together are the whole name.
  std::string file_stem;
  std::string file_extension;
  std::string profile;    // the Profile's name
  std::string date;       // "2026-12-13", local time
  std::string time;       // "141502"
  bool off_the_record = true;  // a private or guest window: no rule applies. A caller that does not say gets no rules
};

// ---- What the file system says ----

// What the system calls one file or folder, whatever its path: the device and inode, or on Windows the volume serial number and the 128-bit file id. No file number:
// not known, which refuses wherever an identity is needed.
struct FileIdentity {
  uint64_t volume = 0;
  uint64_t high = 0;
  uint64_t low = 0;
  bool Known() const { return high != 0 || low != 0; }
  bool operator==(const FileIdentity&) const = default;
};

// A folder that exists, as the browser finds it at one moment: its path with every link followed, and its identity.
struct ResolvedFolder {
  std::string real_path;
  FileIdentity identity{};
  bool operator==(const ResolvedFolder&) const = default;
};

// ---- The plan ----

// What the rule changes about one download. There is no field for a danger state, a warning, a conflict action or a choice of the download's row: a rule cannot
// change them.
struct DownloadPlan {
  std::string rule_id;
  std::string rule_file = kDownloadsFileName;  // the file that declares the rule (DownloadRule::file)
  std::string skipped;           // why the rule does nothing for this download ("choose a folder for `finance` on this computer"); everything below is then empty
  std::string requested_folder;  // the full path as the rule writes it: what to make, resolve and check. Never where to write. Empty: the rule names no folder
  bool named_place = false;      // the folder is written as {path:name}, so it may be outside the home folder
  ResolvedFolder destination{};   // the checked folder, set by CheckDownloadFolder alone: the only path to create and reserve the file in. Empty until then
  std::string file_name;    // the whole new name, with Chromium's extension; empty: the name Chromium chose
  std::string open_with;    // as the rule writes it; ask DecideDownloadOpen when the download is complete
  int clean_after_days = 0; // 0: the file is never cleaned up
  bool operator==(const DownloadPlan&) const = default;
};

// The plan of the first rule that matches, or none (no rule matches, or a private or guest window): then nothing about the download changes. `places` resolves the
// rule's folder; `requested_folder` is still to be checked against the disk with CheckDownloadFolder, which gives the folder to write in.
std::optional<DownloadPlan> PlanDownload(const DownloadsResolved& rules, const DownloadSubject& subject, const PlaceInputs& places);

// ---- Folders ----

// What the refusals of a folder are judged against. Every path is a real one (links followed); an empty one is not known and is not looked at, except `home`,
// without which every folder is refused.
struct DownloadFolderInputs {
  Os os = Os::kLinux;
  std::string home;
  std::string config_folder;
  std::string data_folder;  // the browser's data folder
  std::string appdata;      // %APPDATA% (Windows)
  std::vector<std::string> system_folders;  // Windows: %SystemRoot%, %ProgramFiles%, %ProgramFiles(x86)% and %ProgramData%; the usual ones are refused without them
  bool named_place = false;  // written as {path:name}: may be outside the home folder
};

// Why a download may not be saved in `real_path` (an absolute path with every link followed), or empty when it may. Pure: it looks only at the text. Refused in every
// case: the home folder itself; a part that starts with "."; ~/Library (macOS); AppData and %APPDATA% (Windows); the config folder, the browser's data folder and what
// is in them; anything in an app bundle (macOS); /, /System, /Library, /usr, /bin, /sbin, /etc, /private/etc, a drive's root and the Windows system folders. Without
// `named_place` the folder must also be inside the home folder. Names are compared without case on macOS and Windows, except for "inside the home folder", where the
// home must be written exactly as given: a folder that differs only in case is another folder on a disk that keeps case apart, Windows folders among them. So the
// browser passes `home` and `real_path` as the same resolver writes them. Ask this of a folder before making it, too.
std::string FolderRefusal(std::string_view real_path, const DownloadFolderInputs& inputs);

// Checks the plan's requested folder once it exists: `folder` is that path with every link followed, and its identity; `inputs.named_place` is taken from the plan.
// A good folder becomes `plan->destination`: true. A refused one, or one without a path or an identity, empties the whole plan and says why in `skipped`
// ("the folder is not used: it is your home folder"), so nothing of the rule applies: false. A plan that names no folder passes, with no destination.
bool CheckDownloadFolder(DownloadPlan* plan, const ResolvedFolder& folder, DownloadFolderInputs inputs);

// The second look at a checked folder: `folder` is, just before the file is reserved, the destination resolved again, and after the download completes, the folder
// the finished file is in. The same path and identity as plan->destination: true. Anything else, or a requested folder that was never checked, empties the plan and
// says why in `skipped`, so that the file is not opened, gets no cleanup record and stays where it is: false. A plan that names no folder passes.
bool ConfirmDownloadFolder(DownloadPlan* plan, const ResolvedFolder& folder);

// ---- Opening a finished file ----

// Chromium's verdict on the file, once it is final. kNotDangerous is for a file Chromium has no warning for at all; a file the person chose to keep despite a warning
// is kWarned, and so is every state that is not clean.
enum class DownloadDanger { kUnknown, kNotDangerous, kWarned };
// Whether the download's way here was secure. A download the person chose to keep despite an insecure warning is kInsecure.
enum class DownloadSecurity { kUnknown, kSecure, kInsecure };

struct DownloadOpenFacts {
  bool off_the_record = true;
  bool completed = false;
  DownloadDanger danger = DownloadDanger::kUnknown;
  DownloadSecurity security = DownloadSecurity::kUnknown;
  // Chromium's two answers above can read clean when nothing was looked at (Safe Browsing off) or when a setting let an insecure step through, so both of these are
  // asked for too.
  // The addresses of the download were really looked up in the malware list of Safe Browsing that this browser has, and none is on it. The list may be a general one
  // and not one made for downloads (Crescent's own server has no other). It says nothing about the file itself.
  bool url_check_passed = false;
  bool every_hop_secure = false;  // every address of the redirect chain is https, or a local file
  bool type_opens_by_itself = false;  // Chromium would open this type of file by itself (FileTypePolicies::IsAllowedToOpenAutomatically)
  bool executable = true;             // the file on disk has an execute bit
  // A page can start a download without any click, and make one that a rule matches. So the download must have come from a click or a key press of the person's.
  bool user_gesture = false;
  bool by_program = true;        // an extension, a script or a debugger started it, or may have
  // No debugger and no script has been on a page for so long that the click cannot well be theirs (DownloadProgramWatch).
  bool programs_quiet = false;
  bool interrupted = true;       // it stopped on its way and went on later, by itself or by hand: the click was for the first request only
  bool local_volume = false;     // the file is on a disk of this computer: reading from a server that does not answer never ends
  // A service worker of the site answered for the server, or may have. It can hand over bytes from any address, and none of those is in the redirect chain.
  bool from_service_worker = true;
  bool content_matches = false;  // what is in the file is what its name says (DownloadContentCheck)
  bool quarantined = false;      // macOS: the file on disk has the quarantine mark. Not asked for on other systems, which have none
  bool programs_allowed = false;      // Run my programs is on
  // The verdicts above are about the file the browser wrote, and something else can be put at its path afterwards. So that file and what is at the path now must be
  // one plain file.
  FileIdentity written{};  // of the file the browser wrote, taken from its own handle, as for AddCleanupRecord
  FileIdentity at_path{};  // of what is at file_path, read with one look that follows no link
  bool regular = false;  // what that look found is a plain file
  std::string file_path;              // the finished file's full path, as it is on disk: its final name is what is judged
};

struct DownloadOpenDecision {
  bool open = false;
  std::string program;  // with `open`: the full path of the app or program to open the file with; empty: the system's default for the file
  std::string refusal;  // why the file is not opened; empty when `open`, and when the rule asked for nothing
};

// Whether a finished download may be opened as a rule's `open_with` says. Refused: a private or guest window; a download that is not complete; a warning of any
// kind, or none known yet; an address check that did not run; an insecure download, or one with a step that was not secure; a file at the path that is not known to
// be the plain file the browser wrote; outside Windows, a name that ends in a dot or a space; on Windows, a path with a stream or a device name, or one that starts
// with \\?\ or \\.\ (a device or long-path form); a file with an execute bit, or with no extension; any type that is not on the list of DownloadTypeOpens; a type Chromium would not open by itself; a program
// that is not to be had here (Run my programs off, Windows, an unknown {path:name}). Refused too: a download no click of the person's started, or one that an
// extension or a script may have started, or a service worker answered; one that was interrupted; a file on a network volume; content that is not what the name says; on macOS a file without the quarantine mark, and a {path:name} that is not an app:
// an app is asked by the system to show one file, while a program would get a path, which can name another file by the time it reads it. The browser asks once, when
// the download completes, and still holds the app to the ownership rules of program_rules.h before it uses it.
DownloadOpenDecision DecideDownloadOpen(std::string_view open_with, const DownloadOpenFacts& facts, const PlaceInputs& places);
// The same question before the file is read, so that no file is read, and no address looked up, for one that is refused anyway: the refusal that can be given already,
// or empty. The facts only the file on disk gives are left out, and url_check_passed and local_volume too until `looked_up`. Empty is no leave to open.
std::string EarlyDownloadOpenRefusal(std::string_view open_with, DownloadOpenFacts facts, const PlaceInputs& places, bool looked_up);

// What is asked once more right before the file is handed to its app: reading a large file takes a while. As it is, everything refuses.
struct DownloadOpenLastFacts {
  bool in_downloads = false;     // the download is still there, complete, with the same path and no warning, and its file was not removed
  bool opened = true;            // the person, or Chromium, opened it meanwhile
  bool list_in_force = false;    // Safe Browsing is on for the Profile, and the list the addresses were looked up in is still the one that counts
  bool programs_allowed = false;  // Run my programs is on; asked for only with an app the rule names
};
// Why the file is not opened after all, or empty.
std::string LateDownloadOpenRefusal(const DownloadOpenLastFacts& facts, bool in_named_app);

// Whether `open_with` may open a file of this name, by its last extension, in two lists. The system's app ("default") opens only passive files: images and plain
// text. An app the rule names, which is the person's choice of viewer, also opens PDF and some audio and video. Everything else, an unknown extension too, is not
// opened. The name is judged as it is given.
bool DownloadTypeOpens(std::string_view file_name, bool in_named_app);

// Whether the content is of the type the name says, by the last extension, for the types of DownloadTypeOpens and no other. The file is given whole, in parts of any size
// and in order. A file that is not text must start as its format does: its signature, and what its first header must hold where that is cheap to see (the size and
// kind of a PNG, say). The rest of it is not looked at: a broken or hostile picture is for the viewer to withstand. Text is looked at to its last byte: UTF-8 with no
// control characters but tab, line ends and form feed, and it must not start as HTML, RTF, a PDF or a script does, since a viewer may go by the content whatever the
// name (TextEdit has shown a .txt that starts as HTML as a page). An empty file is of no type.
class DownloadContentCheck {
 public:
  explicit DownloadContentCheck(std::string_view file_name);
  void Add(std::string_view part);
  // After the last part.
  bool Matches() const;

 private:
  std::string file_name_;
  bool text_ = false;
  std::string head_;     // up to kDownloadHeadBytes, of a file that is not text
  std::string start_;    // of a text: its first characters that are neither white space nor a byte order mark
  std::string pending_;  // of a text: a character whose end has not come yet
  bool empty_ = true;
  bool bad_text_ = false;
};

// When a debugger or a script last was on a page, for the whole browser. It can click as a person does and be gone when the download is asked about, which is only once
// the server has answered: so a download counts as the person's only when none was seen for kDownloadProgramQuietMs. An answer that takes a server longer than that is
// not covered. What was before the watch began counts as seen, unless it began with the browser. `now_ms` is a clock that does not go back; one that stands still while the computer
// sleeps refuses longer.
inline constexpr int64_t kDownloadProgramQuietMs = 5 * 60 * 1000;
class DownloadProgramWatch {
 public:
  // Nothing when it runs already. `nothing_before`: no page has been there before now, as when the browser starts.
  void Start(int64_t now_ms, bool nothing_before = false);
  void Stop() { since_ms_.reset(); }
  bool running() const { return since_ms_.has_value(); }
  // One is there now, or was until now.
  void Seen(int64_t now_ms);
  bool Quiet(int64_t now_ms, int64_t quiet_ms = kDownloadProgramQuietMs) const;

 private:
  std::optional<int64_t> since_ms_;  // the watch runs and has seen none since then
};

// The bound on files that rules open: kMaxDownloadsOpened in any kDownloadOpenWindowMs, and as many that are being read. The rest are not opened, now or later: nothing
// waits. One for the whole browser. `now_ms` is a clock that does not go back; a time before an earlier one frees nothing.
class DownloadOpenLimit {
 public:
  // Whether one more file may be looked up, read and opened. True takes a place, which ends with one call of Release (the file is not opened) or Opened.
  bool Reserve(int64_t now_ms);
  void Release();
  // The file is handed to its app now, which counts for kDownloadOpenWindowMs.
  void Opened(int64_t now_ms);

 private:
  size_t reserved_ = 0;
  std::vector<int64_t> opened_ms_;
};

// What Settings says of the last file a rule was to open. Reading and opening take a while and end in any order, so each download has a number, and an answer about an
// older one changes nothing that was said of a newer one.
class DownloadOpenStatus {
 public:
  int64_t Start() { return ++started_; }
  void Opened(int64_t number) { Say(number, std::string()); }
  void Refused(int64_t number, std::string text) { Say(number, std::move(text)); }
  const std::string& text() const { return text_; }  // empty: nothing to say

 private:
  void Say(int64_t number, std::string text);

  int64_t started_ = 0;
  int64_t said_ = 0;
  std::string text_;
};

// ---- Cleaning up ----

// What the browser keeps about a file a rule with `clean_after_days` placed, read after Crescent's own last write to it (the quarantine mark included).
struct CleanupRecord {
  std::string path;       // the file's path inside folder.real_path
  ResolvedFolder folder{};  // the folder that holds it: resolved path and identity
  FileIdentity file{};
  int64_t size = -1;
  int64_t modified_ns = 0;  // the time of the last write, in nanoseconds since 1970
  // The time of the last change of the file or what is kept about it: st_ctime, which a program cannot set back. On Windows ChangeTime, which a program can set, so
  // there it is a hint only.
  int64_t changed_ns = 0;
  int64_t completed_ms = 0;  // the wall clock when the download completed, in milliseconds since 1970, as every time in milliseconds here
  std::string rule_id;
  int clean_after_days = 0;  // as the rule of rule_id says now (CleanAfterDaysOf), so that a rule that is gone or changed is obeyed; 0: never
  int64_t seen_ms = 0;       // the first sweep that could move files and saw this record (BeginCleanupSweep); 0: none yet
  int failed_attempts = 0;   // moves to the Trash that failed (NoteCleanupFailure)
  int64_t failed_ms = 0;     // when the last one did
};

// What the disk says about a record's path (lstat: a link is not a regular file). Read, with the folder, immediately before the file is moved to the Trash.
struct FileFacts {
  bool exists = false;
  bool regular = false;
  FileIdentity identity{};
  int64_t size = -1;
  int64_t modified_ns = 0;
  int64_t changed_ns = 0;
};

// The days of the rule with this id as it reads now; 0 when there is none or it does not clean up.
int CleanAfterDaysOf(const DownloadsResolved& rules, std::string_view rule_id);
// The file is not provably the one that was placed: it is gone or is not a plain file; its identity, size, write time or change time differs; or the folder that holds
// it resolves elsewhere or is another folder. Any of these that is not known, in the record or now, counts as different. Such a record is dropped and the file is
// never touched. `folder` is the file's parent folder, resolved now.
bool IsCleanupRecordStale(const CleanupRecord& record, const FileFacts& file, const ResolvedFolder& folder);
// One sweep's reading of the wall clock, made by BeginCleanupSweep. As it is, nothing is moved.
struct CleanupSweep {
  int64_t now_ms = 0;
  bool may_move = false;
};

// Starts a sweep. The wall clock is all there is to measure days by, and it can jump, so a sweep moves nothing when there was none before it, when the clock reads
// earlier than at the last one, or when the last one was more than kMaxCleanupSweepGapMs ago. Every sweep stores its time in *last_sweep_ms. One that may move also
// marks each record it sees for the first time (seen_ms), and marks again one whose mark is from before the download completed or after this sweep; a clock that went
// back takes the marks away. The records and *last_sweep_ms are kept between runs.
CleanupSweep BeginCleanupSweep(std::vector<CleanupRecord>* records, int64_t* last_sweep_ms, int64_t now_ms);

// Whether the file goes to the Trash in this sweep: a sweep that may move; a record that is not stale; at least `clean_after_days` whole days of wall clock since the
// download completed and since the first sweep saw the record, so that it takes two sweeps that far apart; and no failed move within a day. A clock that reads
// earlier than the completion or the last failure keeps the file, and so does a first sweep that is recorded as before the completion.
bool IsCleanupDue(const CleanupRecord& record, const FileFacts& file, const ResolvedFolder& folder, const CleanupSweep& sweep);

// What a sweep does with one record: drop it (stale, given up, or failures with no time), move its file to the Trash, or keep it for later.
enum class CleanupAction { kKeep, kTrash, kDrop };
CleanupAction DecideCleanup(const CleanupRecord& record, const FileFacts& file, const ResolvedFolder& folder, const CleanupSweep& sweep);

// Adds a record to the store. `record.file` is what is at the finished file's path, and `written` is the identity of the file the browser wrote, taken from its own
// handle: when the two are not the same, or any fact is missing, nothing is added: false. A record of the same path is replaced, and past kMaxCleanupRecords the one
// that completed longest ago is dropped.
bool AddCleanupRecord(std::vector<CleanupRecord>* records, CleanupRecord record, const FileIdentity& written);

// A move to the Trash failed. False when that was the last attempt, and the record is to be dropped.
bool NoteCleanupFailure(CleanupRecord* record, int64_t now_ms);

}  // namespace crescent::config
