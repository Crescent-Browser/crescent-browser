// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/run_dir.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <exception>
#include <limits>

#include "native/core/fs/fs.h"

namespace crescent::control {

namespace {

namespace fs = crescent::fs;

std::string ParentOf(const std::string& path) {
  size_t slash = path.find_last_of('/');
  if (slash == std::string::npos) return ".";
  while (slash > 0 && path[slash - 1] == '/') --slash;  // "a//b" is in "a"
  return slash == 0 ? "/" : path.substr(0, slash);
}

std::string FileNameOf(const std::string& path) { return path.substr(path.find_last_of('/') + 1); }

// Whether a part of the path is "." or "..". "link/." names what the link leads to, so such a path would get past the check that the folder is no link.
bool HasDotPart(const std::string& path) {
  size_t start = 0;
  while (start <= path.size()) {
    size_t slash = path.find('/', start);
    if (slash == std::string::npos) slash = path.size();
    const std::string part = path.substr(start, slash - start);
    if (part == "." || part == "..") return true;
    start = slash + 1;
  }
  return false;
}

std::string Octal(unsigned mode) {
  std::string digits;
  do {
    digits.insert(digits.begin(), static_cast<char>('0' + (mode & 7)));
    mode >>= 3;
  } while (mode);
  return "0" + digits;
}

bool FullPath(const std::string& path) { return !path.empty() && path.front() == '/'; }

std::string Trimmed(std::string path) {
  while (path.size() > 1 && path.back() == '/') path.pop_back();
  return path;
}

std::optional<Json> ReadObject(const std::string& text, std::string* why) {
  try {
    crescent::sync::ParseOptions options;
    options.strict_keys = false;  // fields are only ever added
    Json value = crescent::sync::ParseJson(text, options);
    if (value.is_object()) return value;
    *why = "it is not a JSON object";
  } catch (const std::exception& error) {
    *why = std::string("it is not JSON: ") + error.what();
  }
  return std::nullopt;
}

bool ReadText(const Json& object, const char* key, std::string* out) {
  const Json* value = object.Get(key);
  if (!value || !value->is_string()) return false;
  *out = value->as_string();
  return true;
}

bool ReadPid(const Json& object, long* out) {
  const Json* value = object.Get("pid");
  if (!value || !value->is_int() || value->as_int() < 1 || value->as_int() > std::numeric_limits<int>::max()) return false;
  *out = static_cast<long>(value->as_int());
  return true;
}

}  // namespace

std::string RunDirPath(const RunDirInputs& inputs) {
  if (inputs.mac && FullPath(inputs.darwin_temp_dir)) return Trimmed(inputs.darwin_temp_dir) + "/crescent-control";
  if (!inputs.mac && FullPath(inputs.xdg_runtime_dir)) return Trimmed(inputs.xdg_runtime_dir) + "/crescent";
  return "/tmp/crescent-" + std::to_string(inputs.uid);
}

Safety OpenPrivateFolder(const std::string& path, unsigned long uid, fs::Folder* folder, std::string* why) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  fs::Folder opened = fs::Folder::Open(path, &result, &error);
  fs::Ownership owned;
  if (result == fs::OpenResult::kMissing) return Safety::kAbsent;
  if (result == fs::OpenResult::kLink) {
    *why = "it is a link";
  } else if (result == fs::OpenResult::kNotFolder) {
    *why = "it is not a folder";
  } else if (result != fs::OpenResult::kOk || !opened.Own(&owned, &error)) {
    *why = "it cannot be looked at (" + fs::ErrnoText(error) + ")";
  } else if (owned.owner != uid) {
    *why = "it belongs to another user";
  } else if (owned.mode != 0700) {
    *why = "its mode is " + Octal(owned.mode) + ", not 0700";
  } else {
    *folder = std::move(opened);
    return Safety::kSafe;
  }
  return Safety::kRefused;
}

Safety CheckPrivateFolder(const std::string& path, unsigned long uid, std::string* why) {
  fs::Folder folder;
  return OpenPrivateFolder(path, uid, &folder, why);
}

Safety CheckSocket(const fs::Folder& folder, const std::string& name, unsigned long uid, std::string* why) {
  fs::Ownership owned;
  int error = 0;
  const fs::PathKind kind = folder.OwnershipOfEntry(name, &owned, &error);
  if (kind == fs::PathKind::kAbsent) return Safety::kAbsent;
  if (kind == fs::PathKind::kInaccessible) {
    *why = "it cannot be looked at (" + fs::ErrnoText(error) + ")";
  } else if (!owned.socket) {
    *why = "it is not a socket";
  } else if (owned.owner != uid) {
    *why = "it belongs to another user";
  } else if ((owned.mode & 077) != 0) {
    *why = "its mode is " + Octal(owned.mode) + ", which lets others connect";
  } else {
    return Safety::kSafe;
  }
  return Safety::kRefused;
}

Safety ReadPrivateFile(const fs::Folder& folder, const std::string& name, unsigned long uid, size_t max_bytes, std::string* out, std::string* why) {
  out->clear();
  fs::Ownership owned;
  int error = 0;
  switch (folder.ReadOwnFile(name, max_bytes, out, &error, &owned)) {
    case fs::ReadOutcome::kOk:
      break;
    case fs::ReadOutcome::kAbsent:
      return Safety::kAbsent;
    case fs::ReadOutcome::kNotRegular:
      *why = "it is not a file with one name";
      return Safety::kRefused;
    case fs::ReadOutcome::kTooLarge:
      *why = "it is too large";
      return Safety::kRefused;
    case fs::ReadOutcome::kFailed:
      // O_NOFOLLOW refuses a link with ELOOP.
      *why = error == ELOOP ? std::string("it is a link") : "it cannot be read (" + fs::ErrnoText(error) + ")";
      return Safety::kRefused;
  }
  if (owned.owner != uid) {
    *why = "it belongs to another user";
  } else if (owned.mode != 0600) {
    *why = "its mode is " + Octal(owned.mode) + ", not 0600";
  } else {
    return Safety::kSafe;
  }
  out->clear();
  return Safety::kRefused;
}

// Each system builds one of these three. A Mac build compiles only the first. The Linux one is compiled only in CI. Nothing builds the third, which is there
// for other systems that have getpeereid.
std::optional<Peer> PeerOf(int fd) {
#if defined(__APPLE__)
  uid_t uid = 0;
  gid_t gid = 0;
  if (getpeereid(fd, &uid, &gid) != 0) return std::nullopt;
  // For a connection to a listening socket, the listening process. A connected socket always answers; one that does not is not trusted with the token.
  pid_t pid = 0;
  socklen_t length = sizeof(pid);
  if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &length) != 0 || length != sizeof(pid) || pid <= 0) return std::nullopt;
  return Peer{static_cast<unsigned long>(uid), static_cast<long>(pid)};
#elif defined(__linux__)
  ucred credentials{};
  socklen_t length = sizeof(credentials);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &length) != 0 || length != sizeof(credentials)) return std::nullopt;
  return Peer{static_cast<unsigned long>(credentials.uid), static_cast<long>(credentials.pid)};
#else
  uid_t uid = 0;
  gid_t gid = 0;
  if (getpeereid(fd, &uid, &gid) != 0) return std::nullopt;
  return Peer{static_cast<unsigned long>(uid), 0};
#endif
}

bool PeerAccepted(const std::optional<Peer>& peer, unsigned long uid, long endpoint_pid, std::string* why) {
  if (!peer) {
    *why = "the system does not say who is listening";
  } else if (peer->uid != uid) {
    *why = "another user's program is listening";
  } else if (peer->pid > 0 && endpoint_pid > 0 && peer->pid != endpoint_pid) {
    *why = "another process than the one endpoint.json names is listening";
  } else {
    return true;
  }
  return false;
}

std::optional<Endpoint> ParseEndpoint(const std::string& text, std::string* why) {
  const std::optional<Json> object = ReadObject(text, why);
  if (!object) return std::nullopt;
  Endpoint endpoint;
  const Json* v = object->Get("v");
  const Json* protocol = object->Get("protocol");
  const Json* min = protocol && protocol->is_object() ? protocol->Get("min") : nullptr;
  const Json* max = protocol && protocol->is_object() ? protocol->Get("max") : nullptr;
  if (!v || !v->is_int() || v->as_int() < 1 || v->as_int() > 1000 || !min || !min->is_int() || !max || !max->is_int() || min->as_int() < 1 ||
      max->as_int() < min->as_int() || max->as_int() > 1000) {
    *why = "its version or protocol range is missing or wrong";
    return std::nullopt;
  }
  endpoint.v = static_cast<int>(v->as_int());
  endpoint.protocol = {static_cast<int>(min->as_int()), static_cast<int>(max->as_int())};
  if (!ReadPid(*object, &endpoint.pid) || !ReadText(*object, "socket", &endpoint.socket) || !ReadText(*object, "token", &endpoint.token)) {
    *why = "\"pid\", \"socket\" or \"token\" is missing or wrong";
    return std::nullopt;
  }
  if (!FullPath(endpoint.socket) || endpoint.socket.size() > kMaxSocketPath || endpoint.socket.find('\0') != std::string::npos) {
    *why = "its socket is not a full path that a Unix socket can have";
    return std::nullopt;
  }
  if (endpoint.token.empty() || endpoint.token.size() > 256) {
    *why = "its token is empty or too long";
    return std::nullopt;
  }
  ReadText(*object, "browser", &endpoint.browser);
  ReadText(*object, "startedAt", &endpoint.started_at);
  return endpoint;
}

std::string SerializeEndpoint(const Endpoint& endpoint) {
  Json protocol = Json::MakeObject();
  protocol.Set("min", endpoint.protocol.min);
  protocol.Set("max", endpoint.protocol.max);
  Json object = Json::MakeObject();
  object.Set("v", endpoint.v);
  object.Set("pid", static_cast<int64_t>(endpoint.pid));
  object.Set("socket", endpoint.socket);
  object.Set("token", endpoint.token);
  object.Set("protocol", std::move(protocol));
  object.Set("browser", endpoint.browser);
  object.Set("startedAt", endpoint.started_at);
  std::string out;
  if (!WriteJson(object, &out)) out.clear();
  return out;
}

std::optional<Instance> ParseInstance(const std::string& text, std::string* why) {
  const std::optional<Json> object = ReadObject(text, why);
  if (!object) return std::nullopt;
  Instance instance;
  if (!ReadPid(*object, &instance.pid) || !ReadText(*object, "userDataDir", &instance.user_data_dir)) {
    *why = "\"pid\" or \"userDataDir\" is missing or wrong";
    return std::nullopt;
  }
  ReadText(*object, "bundleId", &instance.bundle_id);
  ReadText(*object, "channel", &instance.channel);
  return instance;
}

std::string SerializeInstance(const Instance& instance) {
  Json object = Json::MakeObject();
  object.Set("pid", static_cast<int64_t>(instance.pid));
  object.Set("userDataDir", instance.user_data_dir);
  object.Set("bundleId", instance.bundle_id);
  object.Set("channel", instance.channel);
  std::string out;
  if (!WriteJson(object, &out)) out.clear();
  return out;
}

ProcessState StateOfProcess(long pid) {
  if (pid <= 0 || pid > std::numeric_limits<int>::max()) return ProcessState::kGone;
  // Signal 0 only asks.
  if (kill(static_cast<pid_t>(pid), 0) == 0) return ProcessState::kThere;
  return errno == ESRCH ? ProcessState::kGone : ProcessState::kNotKnown;
}

// EPERM is a process of another user, which is not the browser that wrote the person's file.
bool ProcessAlive(long pid) { return StateOfProcess(pid) == ProcessState::kThere; }

bool SameFolder(const std::string& a, const std::string& b) {
  if (!FullPath(a) || !FullPath(b)) return false;
  if (Trimmed(a) == Trimmed(b)) return true;
  const std::string one = fs::FolderIdentity(a);
  return !one.empty() && one == fs::FolderIdentity(b);
}

int ConnectUnix(const std::string& path, int* error) {
  if (error) *error = 0;
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  if (path.empty() || path.size() >= sizeof(address.sun_path)) {
    if (error) *error = ENAMETOOLONG;
    return -1;
  }
  std::memcpy(&address.sun_path, path.data(), path.size());
  const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) {
    if (error) *error = errno;
    return -1;
  }
  int why = 0;
  if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 || fcntl(fd, F_SETFL, O_NONBLOCK) != 0) why = errno;
#if defined(SO_NOSIGPIPE)
  const int on = 1;
  if (!why && setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) != 0) why = errno;
#endif
  // A Unix socket connects at once or not at all: there is nothing to wait for.
  if (!why && connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) why = errno;
  if (why) {
    close(fd);
    if (error) *error = why;
    return -1;
  }
  return fd;
}

bool SocketAccepts(const std::string& path) {
  int error = 0;
  const int fd = ConnectUnix(path, &error);
  if (fd >= 0) {
    close(fd);
    return true;
  }
  return error == EAGAIN || error == EINPROGRESS;  // there, and busy
}

Instances ListInstances(const std::string& run_dir, unsigned long uid) {
  Instances result;
  std::string why;
  fs::Folder folder;
  const Safety folder_safety = OpenPrivateFolder(run_dir, uid, &folder, &why);
  if (folder_safety == Safety::kAbsent) return result;  // no browser has made it
  if (folder_safety == Safety::kRefused) {
    result.error = "The run folder " + fs::ShownName(run_dir) + " is not safe: " + why + ".";
    return result;
  }
  int listed = 0;
  const std::vector<std::string> names = folder.Names(&listed);
  if (listed) {
    result.error = "The run folder " + fs::ShownName(run_dir) + " cannot be listed (" + fs::ErrnoText(listed) + ").";
    return result;
  }
  for (const std::string& name : names) {
    if (!name.ends_with(".json")) continue;
    const std::string stem = name.substr(0, name.size() - 5);
    if (stem.empty() || !std::all_of(stem.begin(), stem.end(), [](char c) { return c >= '0' && c <= '9'; })) continue;
    const std::string path = fs::Join(run_dir, name);
    std::string text;
    const Safety safety = ReadPrivateFile(folder, name, uid, kMaxEndpointFile, &text, &why);
    if (safety == Safety::kAbsent) continue;  // its browser quit while the folder was listed
    if (safety == Safety::kRefused) {
      result.skipped.push_back({path, why});
      continue;
    }
    const std::optional<Instance> instance = ParseInstance(text, &why);
    if (!instance) {
      result.skipped.push_back({path, why});
      continue;
    }
    if (std::to_string(instance->pid) != stem) {
      result.skipped.push_back({path, "it names another process than its file name"});
      continue;
    }
    if (!ProcessAlive(instance->pid)) continue;
    const std::string socket_path = fs::Join(run_dir, stem + ".sock");
    const Safety socket_safety = CheckSocket(folder, stem + ".sock", uid, &why);
    if (socket_safety == Safety::kRefused) {
      result.skipped.push_back({socket_path, why});
      continue;
    }
    if (socket_safety == Safety::kAbsent || !SocketAccepts(socket_path)) continue;
    result.alive.push_back(*instance);
  }
  return result;
}

std::string BundleDataDir(const std::string& home, const std::string& product_dir) {
  if (!FullPath(home) || product_dir.empty() || product_dir.front() == '/') return std::string();
  // A name may have a "/" inside (a company and a product), and no part of it may lead upwards or nowhere.
  size_t start = 0;
  while (start <= product_dir.size()) {
    size_t slash = product_dir.find('/', start);
    if (slash == std::string::npos) slash = product_dir.size();
    const std::string part = product_dir.substr(start, slash - start);
    if (part.empty() || part == "." || part == "..") return std::string();
    start = slash + 1;
  }
  return Trimmed(home) + "/Library/Application Support/" + product_dir;
}

Target ChooseTarget(const TargetInputs& inputs) {
  Target target;
  const auto from_data_dir = [&target](TargetSource source, const std::string& value, const char* name) {
    target.source = source;
    if (!FullPath(value)) {
      target.error = std::string(name) + " must be a full path of a data folder; it is \"" + fs::ShownName(value) + "\".";
      return;
    }
    target.user_data_dir = Trimmed(value);
    target.endpoint_path = fs::Join(fs::Join(target.user_data_dir, kControlFolderName), kEndpointFileName);
  };
  if (inputs.option_user_data_dir) {
    from_data_dir(TargetSource::kOption, *inputs.option_user_data_dir, "--user-data-dir");
  } else if (inputs.env_user_data_dir) {
    from_data_dir(TargetSource::kEnvDataDir, *inputs.env_user_data_dir, "CRESCENT_USER_DATA_DIR");
  } else if (inputs.env_endpoint) {
    target.source = TargetSource::kEnvEndpoint;
    if (!FullPath(*inputs.env_endpoint)) {
      target.error = "CRESCENT_CONTROL_ENDPOINT must be the full path of an endpoint.json; it is \"" + fs::ShownName(*inputs.env_endpoint) + "\".";
    } else {
      target.endpoint_path = *inputs.env_endpoint;
    }
  } else if (inputs.bundle_product_dir == kReleaseProductDir && inputs.bundle_id != kReleaseBundleId) {
    target.source = TargetSource::kBundle;
    target.unusable = "This app is not a Crescent release (its identifier is \"" + fs::ShownName(inputs.bundle_id) + "\") but names the release's data folder, \"" +
                      std::string(kReleaseProductDir) +
                      "\", as a build of an older source tree can, so crescent does not look there: build the app again from current source, or give --user-data-dir <folder>.";
  } else if (const std::string folder = BundleDataDir(inputs.home, inputs.bundle_product_dir); !folder.empty()) {
    from_data_dir(TargetSource::kBundle, folder, "the app's data folder");
  }
  return target;
}

EndpointResult ReadEndpoint(const std::string& endpoint_path, unsigned long uid) {
  EndpointResult result;
  std::string why;
  const auto refused = [&result, &why](const std::string& what) {
    result.outcome = EndpointOutcome::kRefused;
    result.why = what + ": " + why + ".";
    return result;
  };
  if (HasDotPart(endpoint_path)) {
    why = "its path has a \".\" or \"..\" part, which could pass through a link; give the path without them";
    return refused("The file " + fs::ShownName(endpoint_path) + " is not used");
  }
  const std::string folder_path = ParentOf(endpoint_path);
  fs::Folder folder;
  const Safety folder_safety = OpenPrivateFolder(folder_path, uid, &folder, &why);
  if (folder_safety == Safety::kAbsent) return result;
  if (folder_safety == Safety::kRefused) return refused("The folder " + fs::ShownName(folder_path) + " is not safe");
  std::string text;
  const Safety file_safety = ReadPrivateFile(folder, FileNameOf(endpoint_path), uid, kMaxEndpointFile, &text, &why);
  if (file_safety == Safety::kAbsent) return result;
  if (file_safety == Safety::kRefused) return refused("The file " + fs::ShownName(endpoint_path) + " is not safe");
  const std::optional<Endpoint> endpoint = ParseEndpoint(text, &why);
  if (!endpoint) return refused("The file " + fs::ShownName(endpoint_path) + " cannot be read");
  if (!ProcessAlive(endpoint->pid)) return result;  // left behind by a browser that did not quit cleanly
  // The file says where to connect. Only a socket named after that process, in a folder of the person's own, is looked at. The folder need not be this
  // environment's run folder: cron, su or ssh can give a script another XDG_RUNTIME_DIR than the browser has.
  const std::string socket_name = std::to_string(endpoint->pid) + ".sock";
  const std::string socket_in_file = "The socket " + fs::ShownName(endpoint->socket) + " named in " + fs::ShownName(endpoint_path);
  if (FileNameOf(endpoint->socket) != socket_name) {
    why = "its name is not " + socket_name + ", after the process the file names. Quit Crescent and open it again";
    return refused(socket_in_file + " is not used");
  }
  if (HasDotPart(endpoint->socket)) {
    why = "its path has a \".\" or \"..\" part. Quit Crescent and open it again";
    return refused(socket_in_file + " is not used");
  }
  const std::string socket_folder_path = ParentOf(endpoint->socket);
  fs::Folder socket_folder;
  const Safety socket_folder_safety = OpenPrivateFolder(socket_folder_path, uid, &socket_folder, &why);
  if (socket_folder_safety == Safety::kAbsent) {
    // The browser is running (its process is alive) but the folder of its socket is gone: on Linux the system removes XDG_RUNTIME_DIR when the person's last
    // login session ends, while the browser can keep running. Telling the caller to open Crescent would be wrong.
    why = "it is gone, though Crescent (process " + std::to_string(endpoint->pid) + ") is still running. Quit Crescent and open it again";
    return refused("The folder " + fs::ShownName(socket_folder_path) + " of Crescent's socket");
  }
  if (socket_folder_safety == Safety::kRefused) {
    why += ". It must be a folder of yours with mode 0700, and no link: put that right, then quit Crescent and open it again";
    return refused("The folder " + fs::ShownName(socket_folder_path) + " of Crescent's socket is not safe");
  }
  const Safety socket_safety = CheckSocket(socket_folder, socket_name, uid, &why);
  if (socket_safety == Safety::kAbsent) return result;
  if (socket_safety == Safety::kRefused) {
    why += ". Quit Crescent and open it again";
    return refused("The socket " + fs::ShownName(endpoint->socket) + " is not safe");
  }
  // After a crash the file stays, and its process id can go to a browser of another data folder, whose socket then has the same name. What that browser says
  // about itself, beside the socket, tells them apart. Without it the token would go to the wrong browser, which counts it as a wrong one.
  const std::string instance_path = fs::Join(socket_folder_path, std::to_string(endpoint->pid) + ".json");
  std::string instance_text;
  const Safety instance_safety =
      ReadPrivateFile(socket_folder, std::to_string(endpoint->pid) + ".json", uid, kMaxEndpointFile, &instance_text, &why);
  if (instance_safety == Safety::kAbsent) return result;
  if (instance_safety == Safety::kRefused) {
    why += ". Quit Crescent and open it again";
    return refused("The file " + fs::ShownName(instance_path) + " is not safe");
  }
  const std::optional<Instance> instance = ParseInstance(instance_text, &why);
  if (!instance) return refused("The file " + fs::ShownName(instance_path) + " cannot be read");
  if (instance->pid != endpoint->pid || !SameFolder(instance->user_data_dir, ParentOf(folder_path))) return result;
  result.outcome = EndpointOutcome::kFound;
  result.endpoint = *endpoint;
  return result;
}

}  // namespace crescent::control
