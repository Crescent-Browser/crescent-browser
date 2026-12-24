// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_rules_files.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "base/files/file_util.h"
#include "base/containers/span.h"
#include "base/i18n/file_util_icu.h"
#include "base/strings/string_view_util.h"
#include "build/build_config.h"
#include "crypto/hash.h"

#if BUILDFLAG(IS_POSIX)
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#endif
#if BUILDFLAG(IS_APPLE)
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/xattr.h>
#endif

namespace crescent {
namespace {

#if BUILDFLAG(IS_POSIX)
int64_t Nanoseconds(const struct timespec& time) {
  return static_cast<int64_t>(time.tv_sec) * 1000000000 + time.tv_nsec;
}

config::FileIdentity IdentityOf(const struct stat& info) {
  config::FileIdentity identity;
  identity.volume = static_cast<uint64_t>(info.st_dev);
  identity.low = static_cast<uint64_t>(info.st_ino);
  return identity;
}

config::FileFacts FactsOf(const struct stat& info) {
  config::FileFacts facts;
  facts.exists = true;
  facts.regular = S_ISREG(info.st_mode);
  facts.identity = IdentityOf(info);
  facts.size = info.st_size;
#if BUILDFLAG(IS_APPLE)
  facts.modified_ns = Nanoseconds(info.st_mtimespec);
  facts.changed_ns = Nanoseconds(info.st_ctimespec);
#else
  facts.modified_ns = Nanoseconds(info.st_mtim);
  facts.changed_ns = Nanoseconds(info.st_ctim);
#endif
  return facts;
}

bool SameFile(const config::FileFacts& a, const config::FileFacts& b) {
  return a.regular && b.regular && a.identity == b.identity && a.size == b.size && a.modified_ns == b.modified_ns && a.changed_ns == b.changed_ns;
}

// The file at `path` if its content is `sha256`, and its facts, taken from the one handle that is open while it is read. Not a valid file otherwise. `content`, which
// may be null, sees the bytes.
base::File OpenDownloadedFile(const base::FilePath& path, const std::string& sha256, int64_t size, config::DownloadContentCheck* content, config::FileFacts* facts) {
  // Not through a link, and no wait on what is not a file.
  base::File file(base::ScopedPlatformFile(open(path.value().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  struct stat before;
  if (!file.IsValid() || fstat(file.GetPlatformFile(), &before) != 0 || !S_ISREG(before.st_mode) || before.st_size != size) return base::File();
  std::string digest;
  if (!ReadDownloadedBytes(&file, size, content, &digest) || digest != sha256) return base::File();
  struct stat after;
  if (fstat(file.GetPlatformFile(), &after) != 0 || !SameFile(FactsOf(before), FactsOf(after))) return base::File();
  *facts = FactsOf(after);
  return file;
}

std::optional<config::FileFacts> FactsOfDownloadedFile(const base::FilePath& path, const std::string& sha256, int64_t size) {
  config::FileFacts facts;
  if (!OpenDownloadedFile(path, sha256, size, /*content=*/nullptr, &facts).IsValid()) return std::nullopt;
  return facts;
}
#endif

// `path` with the links of every part that exists followed, and the missing names kept as written. False: a part is a dangling link, is not a folder or cannot be
// looked at.
bool ResolveAsFarAsItExists(const base::FilePath& path, base::FilePath* out) {
#if BUILDFLAG(IS_POSIX)
  if (!path.IsAbsolute()) return false;
  const std::vector<base::FilePath::StringType> parts = path.GetComponents();
  base::FilePath real(parts.front());
  bool missing = false;
  for (size_t i = 1; i < parts.size(); ++i) {
    if (parts[i] == "." || parts[i] == "..") return false;
    base::FilePath next = real.Append(parts[i]);
    if (!missing) {
      struct stat info;
      if (lstat(next.value().c_str(), &info) != 0) {
        if (errno != ENOENT) return false;
        missing = true;
      } else {
        if (S_ISLNK(info.st_mode)) {
          next = base::MakeAbsoluteFilePath(next);
          if (next.empty() || stat(next.value().c_str(), &info) != 0) return false;
        }
        if (!S_ISDIR(info.st_mode)) return false;
      }
    }
    real = std::move(next);
  }
  *out = std::move(real);
  return true;
#else
  return false;
#endif
}

std::string RealText(const std::string& written) {
  if (written.empty()) return written;
  base::FilePath real;
  if (!ResolveAsFarAsItExists(base::FilePath::FromUTF8Unsafe(written), &real)) return written;
  return real.AsUTF8Unsafe();
}

}  // namespace

DownloadTargetRequest::DownloadTargetRequest() = default;
DownloadTargetRequest::DownloadTargetRequest(DownloadTargetRequest&&) = default;
DownloadTargetRequest& DownloadTargetRequest::operator=(DownloadTargetRequest&&) = default;
DownloadTargetRequest::~DownloadTargetRequest() = default;
DownloadTarget::DownloadTarget() = default;
DownloadTarget::DownloadTarget(const DownloadTarget&) = default;
DownloadTarget::DownloadTarget(DownloadTarget&&) = default;
DownloadTarget& DownloadTarget::operator=(const DownloadTarget&) = default;
DownloadTarget& DownloadTarget::operator=(DownloadTarget&&) = default;
DownloadTarget::~DownloadTarget() = default;
FinishedDownload::FinishedDownload() = default;
FinishedDownload::FinishedDownload(const FinishedDownload&) = default;
FinishedDownload::FinishedDownload(FinishedDownload&&) = default;
FinishedDownload& FinishedDownload::operator=(const FinishedDownload&) = default;
FinishedDownload& FinishedDownload::operator=(FinishedDownload&&) = default;
FinishedDownload::~FinishedDownload() = default;
DownloadRecordLook::DownloadRecordLook() = default;
DownloadRecordLook::DownloadRecordLook(const DownloadRecordLook&) = default;
DownloadRecordLook::DownloadRecordLook(DownloadRecordLook&&) = default;
DownloadRecordLook& DownloadRecordLook::operator=(const DownloadRecordLook&) = default;
DownloadRecordLook& DownloadRecordLook::operator=(DownloadRecordLook&&) = default;
DownloadRecordLook::~DownloadRecordLook() = default;
DownloadToOpen::DownloadToOpen() = default;
DownloadToOpen::DownloadToOpen(DownloadToOpen&&) = default;
DownloadToOpen& DownloadToOpen::operator=(DownloadToOpen&&) = default;
DownloadToOpen::~DownloadToOpen() = default;

bool IsOnLocalVolume(const base::FilePath& file) {
#if BUILDFLAG(IS_MAC)
  struct statfs volume;
  return statfs(file.value().c_str(), &volume) == 0 && (volume.f_flags & MNT_LOCAL) != 0;
#else
  return false;
#endif
}

config::FileFacts LookAtDownloadFile(const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  struct stat info;
  if (lstat(path.value().c_str(), &info) == 0) return FactsOf(info);
#endif
  return config::FileFacts();
}

std::optional<config::ResolvedFolder> ResolveDownloadFolder(const base::FilePath& folder) {
#if BUILDFLAG(IS_POSIX)
  const base::FilePath real = base::MakeAbsoluteFilePath(folder);
  struct stat info;
  if (real.empty() || stat(real.value().c_str(), &info) != 0 || !S_ISDIR(info.st_mode)) return std::nullopt;
  return config::ResolvedFolder{real.AsUTF8Unsafe(), IdentityOf(info)};
#else
  return std::nullopt;
#endif
}

DownloadTarget DecideDownloadTarget(DownloadTargetRequest request) {
  DownloadTarget target;
  target.directory = request.directory;
  target.file_name = request.file_name;
  std::optional<config::DownloadPlan> plan = config::PlanDownload(request.rules, request.subject, request.places);
  if (!plan) return target;
  const auto say = [&](const std::string& why) {
    target.notice = "Download rule " + plan->rule_id + ": " + why;
    return target;
  };
  if (!plan->skipped.empty()) return say(plan->skipped);
  // A policy's folder stays: the rule's name, opening and cleaning up still apply.
  if (request.folder_managed) plan->requested_folder.clear();
  if (!plan->requested_folder.empty()) {
    config::DownloadFolderInputs inputs = request.folder_inputs;
    inputs.home = RealText(inputs.home);
    inputs.config_folder = RealText(inputs.config_folder);
    inputs.data_folder = RealText(inputs.data_folder);
    inputs.named_place = plan->named_place;
    base::FilePath wanted;
    if (!ResolveAsFarAsItExists(base::FilePath::FromUTF8Unsafe(plan->requested_folder), &wanted)) {
      return say("the folder is not used: it is a broken link, a file, or cannot be looked at");
    }
    // Before anything is made.
    if (const std::string refusal = config::FolderRefusal(wanted.AsUTF8Unsafe(), inputs); !refusal.empty()) {
      return say("the folder is not used: " + refusal);
    }
    if (!base::CreateDirectory(wanted)) return say("the folder is not used: it cannot be made");
    const std::optional<config::ResolvedFolder> made = ResolveDownloadFolder(wanted);
    if (!made) return say("the folder is not used: it cannot be looked at");
    if (!config::CheckDownloadFolder(&*plan, *made, inputs)) return say(plan->skipped);
    target.directory = base::FilePath::FromUTF8Unsafe(plan->destination.real_path);
    target.folder_set = true;
  }
  if (!plan->file_name.empty()) {
    base::FilePath::StringType name = base::FilePath::FromUTF8Unsafe(plan->file_name).value();
    base::i18n::ReplaceIllegalCharactersInPath(&name, '_');
    // The warning checks judge the final name: it keeps the extension Chromium judged.
    const base::FilePath renamed(name);
    if (!renamed.empty() && renamed == renamed.BaseName() && renamed.FinalExtension() == request.file_name.FinalExtension()) {
      target.file_name = renamed;
      target.name_set = true;
    }
  }
  target.plan = std::move(plan);
  return target;
}

bool RecheckDownloadFolder(config::DownloadPlan plan, std::string* notice) {
  const std::string rule = plan.rule_id;
  const std::optional<config::ResolvedFolder> now = ResolveDownloadFolder(base::FilePath::FromUTF8Unsafe(plan.destination.real_path));
  if (config::ConfirmDownloadFolder(&plan, now.value_or(config::ResolvedFolder()))) return true;
  *notice = "Download rule " + rule + ": " + plan.skipped;
  return false;
}

DownloadRecordLook LookAtFinishedDownload(const config::DownloadPlan& plan, const FinishedDownload& download) {
  DownloadRecordLook look;
#if BUILDFLAG(IS_POSIX)
  if (plan.clean_after_days <= 0 || download.sha256.size() != crypto::hash::kSha256Size || download.size < 0) return look;
  const std::string prefix = "Download rule " + plan.rule_id + ": ";
  if (download.size > kMaxRecordedDownloadBytes) {
    look.notice = prefix + "the file is larger than 2 GiB and will not be cleaned up";
    return look;
  }
  const std::optional<config::FileFacts> file = FactsOfDownloadedFile(download.file, download.sha256, download.size);
  if (!file) return look;
  const std::optional<config::ResolvedFolder> folder = ResolveDownloadFolder(download.file.DirName());
  const std::optional<config::ResolvedFolder> meant = ResolveDownloadFolder(download.folder);
  // Another folder: somebody else chose the place, and there is nothing to say.
  if (!folder || !meant || folder->real_path != meant->real_path) return look;
  if (!plan.destination.real_path.empty()) {
    config::DownloadPlan second = plan;
    if (!config::ConfirmDownloadFolder(&second, *folder)) {
      look.notice = prefix + second.skipped;
      return look;
    }
  }
  config::CleanupRecord record;
  record.path = base::FilePath::FromUTF8Unsafe(folder->real_path).Append(download.file.BaseName()).AsUTF8Unsafe();
  record.folder = *folder;
  record.file = file->identity;
  record.size = file->size;
  record.modified_ns = file->modified_ns;
  record.changed_ns = file->changed_ns;
  record.rule_id = plan.rule_id;
  record.clean_after_days = plan.clean_after_days;
  // The file that was read is still the one at the path.
  if (IsRecordedDownloadFile(record)) look.record = std::move(record);
#endif
  return look;
}

bool ReadDownloadedBytes(base::File* file, int64_t size, config::DownloadContentCheck* content, std::string* sha256) {
  constexpr size_t kPartBytes = 256 * 1024;
  std::vector<uint8_t> buffer(kPartBytes);
  crypto::hash::Hasher hasher(crypto::hash::kSha256);
  int64_t at = 0;
  while (at < size) {
    const base::span<uint8_t> wanted = base::span<uint8_t>(buffer).first(static_cast<size_t>(std::min<int64_t>(size - at, kPartBytes)));
    const std::optional<size_t> got = file->Read(at, wanted);
    if (!got || *got == 0) return false;
    const base::span<const uint8_t> part = wanted.first(*got);
    hasher.Update(part);
    if (content) content->Add(base::as_string_view(part));
    at += static_cast<int64_t>(*got);
  }
  if (file->Read(at, base::span<uint8_t>(buffer).first(size_t{1})) != std::optional<size_t>(0)) return false;
  sha256->assign(crypto::hash::kSha256Size, '\0');
  hasher.Finish(base::as_writable_byte_span(*sha256));
  return true;
}

DownloadToOpen LookAtDownloadToOpen(const config::DownloadPlan& plan, const FinishedDownload& download, const config::DownloadOpenFacts& facts) {
  DownloadToOpen look;
  look.facts = facts;
  look.facts.file_path = download.file.AsUTF8Unsafe();
#if BUILDFLAG(IS_POSIX)
  if (download.sha256.size() != crypto::hash::kSha256Size || download.size < 0) return look;
  if (download.size > kMaxRecordedDownloadBytes) {
    look.refusal = kDownloadTooLargeToOpen;
    return look;
  }
  config::FileFacts read;
  config::DownloadContentCheck content(download.file.BaseName().AsUTF8Unsafe());
  base::File file = OpenDownloadedFile(download.file, download.sha256, download.size, &content, &read);
  const std::optional<config::ResolvedFolder> folder = ResolveDownloadFolder(download.file.DirName());
  if (!file.IsValid() || !folder) return look;
  if (!download.folder.empty()) {
    const std::optional<config::ResolvedFolder> meant = ResolveDownloadFolder(download.folder);
    if (!meant || folder->real_path != meant->real_path) {
      look.refusal = "it is not in the folder it was to go to";
      return look;
    }
    config::DownloadPlan second = plan;
    if (!plan.destination.real_path.empty() && !config::ConfirmDownloadFolder(&second, *folder)) {
      look.refusal = second.skipped;
      return look;
    }
  }
  look.path = base::FilePath::FromUTF8Unsafe(folder->real_path).Append(download.file.BaseName());
  look.facts.file_path = look.path.AsUTF8Unsafe();
  struct stat info;
  if (fstat(file.GetPlatformFile(), &info) == 0) look.facts.executable = (info.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0;
#if BUILDFLAG(IS_APPLE)
  look.facts.quarantined = fgetxattr(file.GetPlatformFile(), "com.apple.quarantine", nullptr, 0, 0, 0) > 0;
#endif
  look.facts.content_matches = content.Matches();
  // Last: what is at the path is the file that was read, not changed since.
  const config::FileFacts now = LookAtDownloadFile(look.path);
  look.facts.written = read.identity;
  look.facts.regular = now.regular;
  if (SameFile(read, now)) look.facts.at_path = now.identity;
  look.file = base::ScopedPlatformFile(file.TakePlatformFile());
#endif
  return look;
}

bool HasRecordedFacts(const config::CleanupRecord& record, const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  const config::FileFacts recorded{true, true, record.file, record.size, record.modified_ns, record.changed_ns};
  const config::FileFacts now = LookAtDownloadFile(path);
  return now.exists && SameFile(recorded, now);
#else
  return false;
#endif
}

bool IsRecordedDownloadFile(const config::CleanupRecord& record) {
  const base::FilePath path = base::FilePath::FromUTF8Unsafe(record.path);
  return HasRecordedFacts(record, path) && ResolveDownloadFolder(path.DirName()) == record.folder;
}

}  // namespace crescent
