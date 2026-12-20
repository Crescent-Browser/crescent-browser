// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/server_files.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <exception>
#include <optional>

#include "native/core/fs/fs.h"

namespace crescent::control {

namespace {

namespace fs = crescent::fs;

// How many log files there are.
constexpr int kLogFiles = 3;

std::string Failed(const std::string& what, const std::string& path, int error) { return what + " " + fs::ShownName(path) + " (" + fs::ErrnoText(error) + ")"; }

// Unlinks `name` in a folder that is the person's own and private; anywhere else nothing is touched.
void RemoveFrom(const std::string& folder_path, const std::string& name, unsigned long uid) {
  fs::Folder folder;
  std::string why;
  if (OpenPrivateFolder(folder_path, uid, &folder, &why) == Safety::kSafe) folder.Unlink(name);
}

// The endpoint in `folder`, however its file's mode is: a link or anything but a file with one name gives nothing.
std::optional<Endpoint> ReadOwnEndpoint(const fs::Folder& folder) {
  std::string text;
  std::string why;
  int error = 0;
  fs::Ownership owned;
  if (folder.ReadOwnFile(kEndpointFileName, kMaxEndpointFile, &text, &error, &owned) != fs::ReadOutcome::kOk) return std::nullopt;
  return ParseEndpoint(text, &why);
}

}  // namespace

bool MakePrivateFolder(const std::string& path, unsigned long uid, std::string* why) {
  if (mkdir(path.c_str(), 0700) == 0) {
    // mkdir takes the umask off the mode.
    if (chmod(path.c_str(), 0700) != 0) {
      *why = Failed("cannot set the mode of", path, errno);
      return false;
    }
  } else if (errno != EEXIST) {
    *why = Failed("cannot make the folder", path, errno);
    return false;
  }
  std::string refused;
  if (CheckPrivateFolder(path, uid, &refused) == Safety::kSafe) return true;
  *why = "the folder " + fs::ShownName(path) + " is not used: " + (refused.empty() ? std::string("it is gone") : refused);
  return false;
}

bool WritePrivateFile(const std::string& path, const std::string& text, std::string* why) {
  const std::string temporary = path + ".tmp-" + std::to_string(getpid());
  unlink(temporary.c_str());  // left by an earlier write of a process with this id
  bool made = false;
  int error = fs::WriteNewFile(temporary, 0600, text, &made);
  if (!error && chmod(temporary.c_str(), 0600) != 0) error = errno;  // whatever the umask was
  if (!error) error = fs::Rename(temporary, path);
  if (!error) return true;
  if (made) unlink(temporary.c_str());
  *why = Failed("cannot write", path, error);
  return false;
}

PrivateRead ReadPrivateFile(const std::string& folder, const std::string& name, unsigned long uid, size_t max_bytes, std::string* text) {
  text->clear();
  fs::Folder opened;
  std::string why;
  switch (OpenPrivateFolder(folder, uid, &opened, &why)) {
    case Safety::kAbsent:
      return PrivateRead::kAbsent;
    case Safety::kRefused:
      return PrivateRead::kRefused;
    case Safety::kSafe:
      break;
  }
  int error = 0;
  fs::Ownership ownership;
  std::string read;
  switch (opened.ReadOwnFile(name, max_bytes, &read, &error, &ownership)) {
    case fs::ReadOutcome::kAbsent:
      return PrivateRead::kAbsent;
    case fs::ReadOutcome::kOk:
      break;
    default:
      return PrivateRead::kRefused;
  }
  if (ownership.owner != uid) return PrivateRead::kRefused;
  *text = std::move(read);
  return PrivateRead::kOk;
}

std::string ControlPaths::SocketPath() const { return fs::Join(run_dir, std::to_string(pid) + ".sock"); }
std::string ControlPaths::InstancePath() const { return fs::Join(run_dir, std::to_string(pid) + ".json"); }
std::string ControlPaths::ControlFolder() const { return fs::Join(user_data_dir, kControlFolderName); }
std::string ControlPaths::EndpointPath() const { return fs::Join(ControlFolder(), kEndpointFileName); }

bool PrepareControlFiles(const ControlPaths& paths, unsigned long uid, std::string* why) {
  if (!MakePrivateFolder(paths.run_dir, uid, why) || !MakePrivateFolder(paths.ControlFolder(), uid, why)) return false;
  if (paths.SocketPath().size() > kMaxSocketPath) {
    *why = "the socket's path " + fs::ShownName(paths.SocketPath()) + " is too long for a Unix socket";
    return false;
  }
  RemoveFrom(paths.run_dir, std::to_string(paths.pid) + ".sock", uid);
  RemoveFrom(paths.run_dir, std::to_string(paths.pid) + ".json", uid);
  return true;
}

bool PublishControlFiles(const ControlPaths& paths, const Instance& instance, const Endpoint& endpoint, std::string* why) {
  const std::string instance_text = SerializeInstance(instance);
  const std::string endpoint_text = SerializeEndpoint(endpoint);
  if (instance_text.empty() || endpoint_text.empty()) {
    *why = "a path is not valid UTF-8, so the control files cannot name it";
    return false;
  }
  return WritePrivateFile(paths.InstancePath(), instance_text + "\n", why) && WritePrivateFile(paths.EndpointPath(), endpoint_text + "\n", why);
}

void RemoveControlFiles(const ControlPaths& paths, unsigned long uid, const std::string& token) {
  RemoveFrom(paths.run_dir, std::to_string(paths.pid) + ".sock", uid);
  RemoveFrom(paths.run_dir, std::to_string(paths.pid) + ".json", uid);
  fs::Folder folder;
  std::string why;
  if (OpenPrivateFolder(paths.ControlFolder(), uid, &folder, &why) != Safety::kSafe) return;
  const std::optional<Endpoint> there = ReadOwnEndpoint(folder);
  if (there && there->pid == paths.pid && (token.empty() || there->token == token)) folder.Unlink(kEndpointFileName);
}

void RemoveStaleControlFiles(const ControlPaths& paths, unsigned long uid) {
  fs::Folder control;
  std::string why;
  if (OpenPrivateFolder(paths.ControlFolder(), uid, &control, &why) != Safety::kSafe) return;
  const std::optional<Endpoint> left = ReadOwnEndpoint(control);
  if (!left) return;
  const std::string name = std::to_string(left->pid);
  fs::Folder run;
  const bool run_safe = OpenPrivateFolder(paths.run_dir, uid, &run, &why) == Safety::kSafe;
  // This runs once, before this launch writes anything: files that name this process are an earlier launch's that had the same id.
  if (left->pid == paths.pid) {
    if (run_safe) {
      run.Unlink(name + ".sock");
      run.Unlink(name + ".json");
    }
    control.Unlink(kEndpointFileName);
    return;
  }
  // Whose <pid>.json is. With none, only endpoint.json goes: the tool never uses a socket that has no <pid>.json, the process that has the id now may be
  // binding it this moment, and whoever has the id next clears it.
  bool ours_to_remove = false;
  bool anothers = false;
  if (run_safe) {
    std::string text;
    const Safety safety = ReadPrivateFile(run, name + ".json", uid, kMaxEndpointFile, &text, &why);
    if (safety == Safety::kAbsent) {
      control.Unlink(kEndpointFileName);
      return;
    }
    if (safety == Safety::kSafe) {
      if (const std::optional<Instance> instance = ParseInstance(text, &why)) {
        ours_to_remove = SameFolder(instance->user_data_dir, paths.user_data_dir);
        anothers = !ours_to_remove;
      }
    }
  }
  if (!anothers && SocketAccepts(fs::Join(paths.run_dir, name + ".sock"))) return;  // something answers there
  if (ours_to_remove) {
    run.Unlink(name + ".sock");
    run.Unlink(name + ".json");
  }
  control.Unlink(kEndpointFileName);
}

ScriptLogFile::ScriptLogFile(std::string folder, unsigned long uid, size_t max_bytes) : folder_(std::move(folder)), uid_(uid), max_bytes_(max_bytes) {}

std::string ScriptLogFile::Path(int index) const {
  return fs::Join(folder_, index == 0 ? std::string(kScriptLogName) : "script-log." + std::to_string(index) + ".jsonl");
}

int64_t ScriptLogFile::LastSeq() const {
  for (int index = 0; index < kLogFiles; ++index) {
    std::string text;
    if (fs::ReadOwnRegularFile(Path(index), max_bytes_ * 2, &text) != fs::ReadOutcome::kOk) continue;
    // From the end: the last line may have been cut short.
    size_t end = text.size();
    while (end > 0) {
      const size_t newline = text.rfind('\n', end - 1);
      const size_t start = newline == std::string::npos ? 0 : newline + 1;
      if (start < end) {
        try {
          crescent::sync::ParseOptions options;
          options.strict_keys = false;
          const Json line = crescent::sync::ParseJson(text.substr(start, end - start), options);
          const Json* seq = line.is_object() ? line.Get("seq") : nullptr;
          if (seq && seq->is_int()) return seq->as_int();
        } catch (const std::exception&) {
        }
      }
      end = start == 0 ? 0 : start - 1;
    }
  }
  return 0;
}

std::vector<std::string> ScriptLogFile::Recent(size_t max) const {
  std::vector<std::string> lines;
  for (int index = kLogFiles - 1; index >= 0; --index) {
    std::string text;
    if (fs::ReadOwnRegularFile(Path(index), max_bytes_ * 2, &text) != fs::ReadOutcome::kOk) continue;
    size_t start = 0;
    while (start < text.size()) {
      size_t end = text.find('\n', start);
      if (end == std::string::npos) end = text.size();
      if (end > start) lines.push_back(text.substr(start, end - start));
      start = end + 1;
    }
  }
  if (lines.size() > max) lines.erase(lines.begin(), lines.end() - static_cast<std::ptrdiff_t>(max));
  return lines;
}

int ScriptLogFile::OpenForAppend(std::string* why) const {
  const std::string path = Path(0);
  const int fd = open(path.c_str(), O_RDWR | O_APPEND | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
  if (fd < 0) {
    *why = Failed("cannot open", path, errno);
    return -1;
  }
  struct stat info {};
  if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != uid_ || info.st_nlink != 1) {
    *why = fs::ShownName(path) + " is not a file of yours with one name";
  } else if (fchmod(fd, 0600) != 0) {
    *why = Failed("cannot set the mode of", path, errno);
  } else {
    return fd;
  }
  close(fd);
  return -1;
}

bool ScriptLogFile::Append(LogContext context, const Request& request, std::string* why) {
  if (!MakePrivateFolder(folder_, uid_, why)) return false;
  if (seq_ < 0) seq_ = LastSeq();
  context.seq = seq_ + 1;
  std::string line = LogLine(context, request) + "\n";
  if (line.size() < 2 || line.size() > max_bytes_) {
    *why = "the line cannot be written";
    return false;
  }
  int fd = OpenForAppend(why);
  if (fd < 0) return false;
  struct stat info {};
  if (fstat(fd, &info) != 0) {
    *why = Failed("cannot look at", Path(0), errno);
    close(fd);
    return false;
  }
  // A line that a crash cut short gets its end, so that it spoils no other.
  char last = '\n';
  if (info.st_size > 0 && pread(fd, &last, 1, info.st_size - 1) == 1 && last != '\n') line.insert(0, "\n");
  if (static_cast<size_t>(info.st_size) + line.size() > max_bytes_) {
    close(fd);
    for (int index = kLogFiles - 1; index > 0; --index) {
      const int error = fs::Rename(Path(index - 1), Path(index));
      if (error && error != ENOENT) {
        *why = Failed("cannot rotate", Path(index - 1), error);
        return false;
      }
    }
    if (line.front() == '\n') line.erase(0, 1);
    fd = OpenForAppend(why);
    if (fd < 0) return false;
  }
  size_t written = 0;
  while (written < line.size()) {
    const ssize_t n = write(fd, line.data() + written, line.size() - written);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      *why = Failed("cannot write", Path(0), n < 0 ? errno : EIO);
      close(fd);
      return false;
    }
    written += static_cast<size_t>(n);
  }
  close(fd);
  seq_ = context.seq;
  return true;
}

}  // namespace crescent::control
