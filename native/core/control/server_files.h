// Copyright 2026 Crescent Authors. MIT License.
// The files the running browser keeps for the control channel (docs/plans/v0.2/cli-and-agents.md, sections 2.2, 2.3 and 2.7), written so that the tool's checks
// (run_dir.h) accept them: the two private folders, endpoint.json and <pid>.json, what is removed at quit and after a crash, and the script log with its
// rotation. Their formats are run_dir.h's and script_log.h's; nothing here writes a format of its own.
//
// Every call blocks on the disk: the browser makes them on a background sequence, never on its UI or IO thread. POSIX only. Nothing here throws.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/control/run_dir.h"
#include "native/core/control/script_log.h"

namespace crescent::control {

inline constexpr char kScriptLogName[] = "script-log.jsonl";
inline constexpr size_t kMaxLogFile = size_t{1} << 20;  // of each of the three files

// Makes `path` (mode 0700) when it is not there, then checks it as the tool does: not a link, the person's own, mode 0700. False with why.
bool MakePrivateFolder(const std::string& path, unsigned long uid, std::string* why);

// Writes `text` to `path` whole or not at all: a new file beside it, mode 0600, renamed over it. A link at `path` is replaced, never followed.
bool WritePrivateFile(const std::string& path, const std::string& text, std::string* why);

// Reads the file `name` of a private folder into *text when it is a regular file of the person's own with one name, at most `max_bytes`: a link, a pipe, another
// user's file or a second name is refused, and nothing waits on any of them.
enum class PrivateRead { kOk, kAbsent, kRefused };
PrivateRead ReadPrivateFile(const std::string& folder, const std::string& name, unsigned long uid, size_t max_bytes, std::string* text);

// ---- What a browser publishes ----

struct ControlPaths {
  std::string run_dir;
  std::string user_data_dir;
  long pid = 0;
  std::string SocketPath() const;     // <run dir>/<pid>.sock
  std::string InstancePath() const;   // <run dir>/<pid>.json
  std::string ControlFolder() const;  // <data folder>/Crescent Control
  std::string EndpointPath() const;   // <data folder>/Crescent Control/endpoint.json
};

// Before the socket is made: both folders are there and private, the socket's path fits a Unix socket, and nothing is left under this process's own names. False
// with why, and then no listener starts. An endpoint.json that is already there is never a reason: Chromium lets one browser use a data folder, and only that
// browser calls this, so the file is an earlier one's and PublishControlFiles replaces it.
bool PrepareControlFiles(const ControlPaths& paths, unsigned long uid, std::string* why);
// After the socket listens: <pid>.json, then endpoint.json.
bool PublishControlFiles(const ControlPaths& paths, const Instance& instance, const Endpoint& endpoint, std::string* why);
// Removes this process's socket and <pid>.json, and endpoint.json when it is this process's: its pid and, unless `token` is empty, that token.
void RemoveControlFiles(const ControlPaths& paths, unsigned long uid, const std::string& token);

// Once at the browser's start, whether or not it is going to listen: what an earlier browser of this data folder left when it did not quit cleanly. When
// endpoint.json names another process than this one and nothing that could be that browser answers at <run dir>/<pid>.sock, it goes, with <pid>.sock and
// <pid>.json. Those two go only when <pid>.json names this data folder or is not there. When it names another one, that browser has the id now: only
// endpoint.json goes, whether or not the socket answers.
void RemoveStaleControlFiles(const ControlPaths& paths, unsigned long uid);

// ---- What a throwaway session has on disk ----

// A throwaway session's browser context is in memory. What its pages download is not: it goes to <data folder>/Crescent Control/sessions/<id>/downloads, which goes
// when the session does. Every id is in the record beside that folder before its own folder is made, and leaves it only once the folder is gone, so the next start
// removes what a crash left by the record alone, and nothing for looking like a session's.
inline constexpr char kSessionsFolderName[] = "sessions";
inline constexpr char kSessionsRecordName[] = "throwaway-sessions";
// 32 of 0-9 and a-f.
bool IsSessionFolderId(std::string_view id);
// Makes the folder of a new id. `control_folder` is ControlPaths::ControlFolder(). False with why, and then nothing may be downloaded there.
bool MakeSessionDownloads(const std::string& control_folder, unsigned long uid, const std::string& id, std::string* downloads, std::string* why);
// Removes the folder of this id with all that is in it, a link as the link it is. False when something of it is left: the record keeps it for the next start.
bool RemoveSessionFolder(const std::string& control_folder, unsigned long uid, const std::string& id);
// Once at the browser's start: the folders in the record.
void RemoveLeftSessionFolders(const std::string& control_folder, unsigned long uid);

// ---- The script log ----

// <folder>/script-log.jsonl, mode 0600, with script-log.1.jsonl and script-log.2.jsonl as the older ones. One per browser, used on one sequence.
class ScriptLogFile {
 public:
  ScriptLogFile(std::string folder, unsigned long uid, size_t max_bytes = kMaxLogFile);

  // Adds the line of one request. context.seq is set here, going on from the last line in the files. False with why when it could not be written.
  bool Append(LogContext context, const Request& request, std::string* why);
  // The last `max` lines of the files, the oldest first; a line a crash cut short is one of them.
  std::vector<std::string> Recent(size_t max) const;

 private:
  std::string Path(int index) const;  // 0 is the current file
  int64_t LastSeq() const;
  int OpenForAppend(std::string* why) const;

  std::string folder_;
  unsigned long uid_;
  size_t max_bytes_;
  int64_t seq_ = -1;  // -1: the files have not been read
};

}  // namespace crescent::control
