// Copyright 2026 Crescent Authors. MIT License.
// Where the running browser is found (docs/plans/v0.2/cli-and-agents.md, sections 2.2 and 2.3): the run folder, the endpoint file of a data folder, the small
// file each running browser leaves in the run folder, the checks all of them get, and which browser a call is for.
//
// Nothing is believed that someone else could have written or read: the run folder and a data folder's "Crescent Control" folder must be the person's own,
// mode 0700 and no link; endpoint.json and <pid>.json mode 0600, the person's own, one name, no link; the socket a socket of the person's that no one else can
// use. A folder is opened first and checked on that descriptor, and its files are opened from it (openat), so what was checked is what is read. A socket has no
// such open, so the caller checks who is on the other end of the connection (PeerAccepted) before it sends anything. Files are read through native/core/fs.
// Nothing here starts a browser, and nothing is removed.
//
// POSIX only (macOS and Linux), like the tool.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/control/protocol.h"
#include "native/core/fs/fs.h"

namespace crescent::control {

// The longest path a Unix socket can have (sun_path on macOS, less its closing zero).
inline constexpr size_t kMaxSocketPath = 103;
inline constexpr size_t kMaxEndpointFile = size_t{64} << 10;
// The folder inside a data folder that holds endpoint.json.
inline constexpr char kControlFolderName[] = "Crescent Control";
inline constexpr char kEndpointFileName[] = "endpoint.json";

// ---- The run folder ----

struct RunDirInputs {
  bool mac = false;
  std::string darwin_temp_dir;  // confstr(_CS_DARWIN_USER_TEMP_DIR); macOS only
  std::string xdg_runtime_dir;  // $XDG_RUNTIME_DIR; used on Linux
  unsigned long uid = 0;
};
// macOS: <the user's own temporary folder>/crescent-control. Linux: $XDG_RUNTIME_DIR/crescent. Else /tmp/crescent-<uid>.
std::string RunDirPath(const RunDirInputs& inputs);

// ---- The checks ----

enum class Safety { kSafe, kAbsent, kRefused };
// Opens a folder that only `uid` can use: not a link, owned by `uid`, mode 0700, all checked on the descriptor that is handed back in *folder (when kSafe).
// *why says what is wrong when kRefused.
Safety OpenPrivateFolder(const std::string& path, unsigned long uid, crescent::fs::Folder* folder, std::string* why);
// The same check, for a caller that wants no descriptor.
Safety CheckPrivateFolder(const std::string& path, unsigned long uid, std::string* why);
// The entry `name` of a folder that passed: a socket of `uid`'s that no one else can connect to.
Safety CheckSocket(const crescent::fs::Folder& folder, const std::string& name, unsigned long uid, std::string* why);
// Reads the entry `name` of a folder that passed: a regular file of `uid`'s with one name, mode 0600, at most `max_bytes`. The check is made on the descriptor
// that was read, and a pipe is refused without waiting on it.
Safety ReadPrivateFile(const crescent::fs::Folder& folder, const std::string& name, unsigned long uid, size_t max_bytes, std::string* out, std::string* why);

// ---- Who is on the other end ----

// The process at the other end of a connected Unix socket, as the system reports it. `pid` is 0 where the system gives none.
struct Peer {
  unsigned long uid = 0;
  long pid = 0;
};
// getpeereid and LOCAL_PEERPID on macOS, SO_PEERCRED on Linux, getpeereid alone elsewhere; nullopt when the system will not say who the user is.
std::optional<Peer> PeerOf(int fd);
// Whether the token may be sent there: the peer is known, is `uid`'s, and, where its pid is known, is the process the endpoint names (when it names one).
bool PeerAccepted(const std::optional<Peer>& peer, unsigned long uid, long endpoint_pid, std::string* why);

// ---- The files ----

// <data folder>/Crescent Control/endpoint.json, written at each launch.
struct Endpoint {
  int v = 1;
  long pid = 0;
  std::string socket;
  std::string token;
  VersionRange protocol;
  std::string browser;
  std::string started_at;
};
std::optional<Endpoint> ParseEndpoint(const std::string& text, std::string* why);
std::string SerializeEndpoint(const Endpoint& endpoint);

// <run dir>/<pid>.json: which browsers are running. It has no token.
struct Instance {
  long pid = 0;
  std::string user_data_dir;
  std::string bundle_id;
  std::string channel;
};
std::optional<Instance> ParseInstance(const std::string& text, std::string* why);
std::string SerializeInstance(const Instance& instance);

// ---- Whether it is still there ----

// What is known of the process with this id: it is there; there is none (ESRCH, or no id that a process can have); or it could not be asked, because it is another user's (EPERM) say.
enum class ProcessState { kThere, kGone, kNotKnown };
ProcessState StateOfProcess(long pid);
// Whether a process of this user has this id.
bool ProcessAlive(long pid);
// Whether two full paths name one folder: written the same, or the same folder on the disk (through a link, or spelled another way).
bool SameFolder(const std::string& a, const std::string& b);
// A connected, non-blocking descriptor for the Unix socket at `path`, or -1 with the errno in *error. The caller closes it.
int ConnectUnix(const std::string& path, int* error);
// Whether something accepts a connection there: false when it refuses or is not there. Nothing is sent.
bool SocketAccepts(const std::string& path);

// The browsers in the run folder that are alive: their file passes the checks, its name is its pid, the process is there and <pid>.sock accepts.
struct Skipped {
  std::string path;
  std::string why;
};
struct Instances {
  std::vector<Instance> alive;
  std::vector<Skipped> skipped;  // files that were not believed; a stale one is not listed here
  std::string error;             // the run folder itself is unsafe or cannot be listed; then both lists are empty
};
Instances ListInstances(const std::string& run_dir, unsigned long uid);

// ---- Which browser a call is for ----

struct TargetInputs {
  std::optional<std::string> option_user_data_dir;  // --user-data-dir
  std::optional<std::string> env_user_data_dir;     // CRESCENT_USER_DATA_DIR
  std::optional<std::string> env_endpoint;          // CRESCENT_CONTROL_ENDPOINT
  std::string home;                                 // $HOME
  // CrProductDirName of the app the tool sits in, which names its data folder; empty when the tool is not inside an app that says.
  std::string bundle_product_dir;
  // CFBundleIdentifier of that app.
  std::string bundle_id;
};

// The release's data folder name, and the only app that may use it (docs/identifiers.md). A build of an older source tree names that folder under another
// identifier, and its tool must not reach the release's browser.
inline constexpr std::string_view kReleaseProductDir = "Crescent";
inline constexpr std::string_view kReleaseBundleId = "com.crescentbrowser.macos";
enum class TargetSource { kOption, kEnvDataDir, kEnvEndpoint, kBundle, kNone };
struct Target {
  TargetSource source = TargetSource::kNone;
  std::string user_data_dir;  // empty for kEnvEndpoint and kNone
  std::string endpoint_path;  // empty for kNone and on error
  std::string error;          // the chosen rule's value cannot be used: nothing else is tried
  std::string unusable;       // kBundle only: why the app's own folder is not looked at; reported as not_running
};
// The first of: --user-data-dir, CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT, the data folder of the app the tool is in. A value that is set but empty or
// not a full path is an error, never skipped for the next rule. There is no guessing: with none, kNone. The app's folder is not used (`unusable`) when it is
// the release's and the app is not the release.
Target ChooseTarget(const TargetInputs& inputs);
// The data folder of an app whose CrProductDirName is `product_dir`: <home>/Library/Application Support/<product_dir>. Empty when either cannot be used.
std::string BundleDataDir(const std::string& home, const std::string& product_dir);

enum class EndpointOutcome {
  kFound,
  kNotRunning,  // no endpoint file, or its browser is gone
  kRefused,     // a folder, file or socket failed its check, or the file cannot be read as an endpoint
};
struct EndpointResult {
  EndpointOutcome outcome = EndpointOutcome::kNotRunning;
  Endpoint endpoint;
  std::string why;
};
// Reads an endpoint file with every check: its folder, itself, the process it names and the socket. The socket must be called <that pid>.sock, in a folder that
// OpenPrivateFolder accepts (no "." or ".." in its path), and pass CheckSocket there. It need not be in this environment's run folder, which only
// ListInstances looks in. Beside the socket, <that pid>.json must name the data folder the endpoint file is in (the folder above its own): else the process id
// has gone to another data folder's browser since the file was written, and the answer is kNotRunning. It does not connect.
EndpointResult ReadEndpoint(const std::string& endpoint_path, unsigned long uid);

}  // namespace crescent::control
