// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/tools/file_blob_store.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace crescent::sync::tools {
namespace {

namespace fs = std::filesystem;

// Only names the Hub would give a file: 64 lower-case hex digits (the Hub checks this before it asks; this keeps a path out of the directory regardless).
bool IsHash(const std::string& h) {
  return h.size() == 64 && std::all_of(h.begin(), h.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}  // namespace

std::string FileBlobStore::PathOf(const std::string& hash) const {
  if (!IsHash(hash)) throw ProtocolError("BAD_REQUEST", "hash");
  return (fs::path(dir_) / hash).string();
}

// A file of its own: a symbolic link under a hash's name is not one (it would serve, and keep, whatever it points to).
bool FileBlobStore::Has(const std::string& hash) {
  std::error_code ec;
  return fs::symlink_status(PathOf(hash), ec).type() == fs::file_type::regular;
}

bool FileBlobStore::Put(const std::string& hash, const Bytes& sealed) {
  const std::string path = PathOf(hash);
  std::error_code ec;
  fs::create_directories(dir_, ec);
  if (ec) throw ProtocolError("STORAGE", "cannot create the files directory");
  if (quota_ >= 0) {
    int64_t used = 0;
    for (const auto& f : List()) if (f.first != hash) used += f.second;  // what is under this hash now is replaced
    if (used + static_cast<int64_t>(sealed.size()) > quota_) return false;
  }
  // Written under a temporary name made new for this write (whatever is there, a link included, is removed first, and the file is created
  // exclusively without following a link), then renamed onto the hash.
  const std::string temporary = path + ".partial";
  fs::remove(temporary, ec);
  {
    const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) throw ProtocolError("STORAGE", "cannot write the file");
    size_t written = 0;
    while (written < sealed.size()) {
      const ssize_t n = write(fd, sealed.data() + written, sealed.size() - written);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) break;
      written += static_cast<size_t>(n);
    }
    const bool ok = written == sealed.size() && fsync(fd) == 0;
    close(fd);
    if (!ok) { fs::remove(temporary, ec); throw ProtocolError("STORAGE", "cannot write the file"); }
  }
  fs::rename(temporary, path, ec);  // replaces what is there (a damaged file, or a link: the link itself, not what it points to)
  if (ec) { fs::remove(temporary, ec); throw ProtocolError("STORAGE", "cannot keep the file"); }
  return true;
}

std::optional<Bytes> FileBlobStore::Get(const std::string& hash) {
  const std::string path = PathOf(hash);
  if (!Has(hash)) return std::nullopt;
  std::ifstream in(path, std::ios::binary);
  if (!in) throw ProtocolError("STORAGE", "cannot read the file");
  Bytes out((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return out;
}

bool FileBlobStore::Delete(const std::string& hash) {
  std::error_code ec;
  const bool removed = fs::remove(PathOf(hash), ec);
  if (ec) throw ProtocolError("STORAGE", "cannot delete the file");
  return removed;
}

std::vector<std::pair<std::string, int64_t>> FileBlobStore::List() {
  std::vector<std::pair<std::string, int64_t>> out;
  std::error_code ec;
  if (!fs::is_directory(dir_, ec)) return out;
  for (const auto& entry : fs::directory_iterator(dir_, ec)) {
    const std::string name = entry.path().filename().string();
    if (!IsHash(name) || entry.symlink_status(ec).type() != fs::file_type::regular) continue;  // a ".partial" left by a crash, or a link, is not one
    out.emplace_back(name, static_cast<int64_t>(entry.file_size(ec)));
  }
  if (ec) throw ProtocolError("STORAGE", "cannot list the files");
  std::sort(out.begin(), out.end());
  return out;
}

}  // namespace crescent::sync::tools
