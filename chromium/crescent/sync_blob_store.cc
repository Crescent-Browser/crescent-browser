// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_blob_store.h"

#include <algorithm>

#include "base/containers/span.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "build/build_config.h"
#include <native/core/sync/json.h>

#if BUILDFLAG(IS_WIN)
#include <windows.h>
#else
#include <unistd.h>

#include "base/posix/eintr_wrapper.h"
#endif

namespace crescent {
namespace {

// Only the names the Hub gives a file (64 lower-case hex digits), so that nothing else ever becomes a path.
bool IsHash(const std::string& hash) {
  return hash.size() == 64 && std::all_of(hash.begin(), hash.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// The folder, for this person only. On Windows it is under their own app data, whose access list already says so.
bool CreatePrivateFolder(const base::FilePath& folder) {
  if (!base::CreateDirectory(folder)) return false;
#if BUILDFLAG(IS_POSIX)
  base::SetPosixFilePermissions(folder, base::FILE_PERMISSION_USER_MASK);
#endif
  return true;
}

// A second name for the same file; false where the disk cannot make one.
bool HardLink(const base::FilePath& file, const base::FilePath& name) {
#if BUILDFLAG(IS_WIN)
  return ::CreateHardLinkW(name.value().c_str(), file.value().c_str(), nullptr);
#else
  return HANDLE_EINTR(link(file.value().c_str(), name.value().c_str())) == 0;
#endif
}

}  // namespace

SyncBlobStore::SyncBlobStore(base::FilePath directory) : directory_(std::move(directory)) {}
SyncBlobStore::~SyncBlobStore() = default;

base::FilePath SyncBlobStore::PathOf(const std::string& hash) const {
  return IsHash(hash) ? directory_.AppendASCII(hash) : base::FilePath();
}

// A file of its own: a link under a hash's name is not one (it would serve whatever it points to).
bool SyncBlobStore::Has(const std::string& hash) {
  const base::FilePath path = PathOf(hash);
  return !path.empty() && !base::IsLink(path) && base::PathExists(path) && !base::DirectoryExists(path);
}

bool SyncBlobStore::Put(const std::string& hash, const sync::Bytes& sealed) {
  const base::FilePath path = PathOf(hash);
  if (path.empty()) return false;
  if (!CreatePrivateFolder(directory_)) return false;
  // A link left under the name is replaced, not followed: the rename of the temporary file takes its place.
  return base::ImportantFileWriter::WriteFileAtomically(path, std::string_view(reinterpret_cast<const char*>(sealed.data()), sealed.size()), "CrescentSyncBlob");
}

std::optional<sync::Bytes> SyncBlobStore::Get(const std::string& hash) {
  if (!Has(hash)) return std::nullopt;
  std::optional<std::vector<uint8_t>> bytes = base::ReadFileToBytes(PathOf(hash));
  if (!bytes) throw sync::ProtocolError("STORAGE", "cannot read the file");  // a file that is there and cannot be read is never an absent one
  return sync::Bytes(bytes->begin(), bytes->end());
}

bool SyncBlobStore::Delete(const std::string& hash) {
  if (!Has(hash)) return false;
  if (!base::DeleteFile(PathOf(hash))) throw sync::ProtocolError("STORAGE", "cannot delete the file");
  return true;
}

std::vector<std::pair<std::string, int64_t>> SyncBlobStore::List() {
  std::vector<std::pair<std::string, int64_t>> out;
  base::FileEnumerator files(directory_, /*recursive=*/false, base::FileEnumerator::FILES);
  for (base::FilePath path = files.Next(); !path.empty(); path = files.Next()) {
    const std::string name = path.BaseName().AsUTF8Unsafe();
    if (!IsHash(name) || base::IsLink(path)) continue;  // a temporary file left by a crash, or a link, is not one
    out.emplace_back(name, files.GetInfo().GetSize());
  }
  std::sort(out.begin(), out.end());
  return out;
}

bool SyncBlobStore::LinkFiles(const base::FilePath& from, const base::FilePath& to) {
  if (!CreatePrivateFolder(to)) return false;
  SyncBlobStore source(from);
  for (const auto& [hash, size] : source.List()) {  // files under a hash's name only: no link, no half-written file
    const base::FilePath file = source.PathOf(hash), target = to.AppendASCII(hash);
    // The name is taken away first: a copy onto a name already linked would write into the file the other folder holds.
    if (!base::DeleteFile(target)) return false;
    if (!HardLink(file, target) && !base::CopyFile(file, target)) return false;
  }
  return true;
}

}  // namespace crescent
