// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/fs/publish.h"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <random>
#include <utility>

namespace crescent::fs {

PublishRequest::PublishRequest() = default;
PublishRequest::PublishRequest(const PublishRequest&) = default;
PublishRequest::PublishRequest(PublishRequest&&) = default;
PublishRequest& PublishRequest::operator=(const PublishRequest&) = default;
PublishRequest& PublishRequest::operator=(PublishRequest&&) = default;
PublishRequest::~PublishRequest() = default;

PublishResult::PublishResult() = default;
PublishResult::PublishResult(const PublishResult&) = default;
PublishResult::PublishResult(PublishResult&&) = default;
PublishResult& PublishResult::operator=(const PublishResult&) = default;
PublishResult& PublishResult::operator=(PublishResult&&) = default;
PublishResult::~PublishResult() = default;

Existing::Existing() = default;
Existing::Existing(const Existing&) = default;
Existing::Existing(Existing&&) = default;
Existing& Existing::operator=(const Existing&) = default;
Existing& Existing::operator=(Existing&&) = default;
Existing::~Existing() = default;

Existing LookAtEntry(const Folder& folder, const std::string& name, size_t max_bytes) {
  Existing found;
  int error = 0;
  const PathKind kind = folder.Kind(name, &error);
  if (kind == PathKind::kAbsent) return found;
  found.present = true;
  if (kind == PathKind::kInaccessible) {
    found.why = PublishWhy::kUnknownType;
    found.readable = false;
    return found;
  }
  if (kind != PathKind::kFile) {
    found.why = PublishWhy::kNotRegular;
    found.readable = false;
    return found;
  }
  unsigned long links = 0;
  unsigned long long size = 0;
  Ownership own;
  const ReadOutcome outcome = folder.ReadEntryOwned(name, max_bytes, &found.bytes, &error, &links, &size, &own);
  if (outcome == ReadOutcome::kAbsent) {
    found.present = false;  // it went between the two looks
    return found;
  }
  found.mode = own.mode;
  EntryStat stat;
  if (folder.StatOfEntry(name, &stat, nullptr) == PathKind::kFile) found.identity = {stat.device, stat.inode};
  if (outcome == ReadOutcome::kNotRegular) {
    found.why = PublishWhy::kNotRegular;
    found.readable = false;
    return found;
  }
  if (own.owner != static_cast<unsigned long>(geteuid())) {
    found.why = PublishWhy::kOtherOwner;
  } else if ((own.mode & (S_ISUID | S_ISGID | S_ISVTX)) != 0) {
    found.why = PublishWhy::kSpecialBits;
  }
  if (outcome == ReadOutcome::kTooLarge) {
    found.too_large = true;
    found.readable = false;
  } else if (outcome != ReadOutcome::kOk) {
    found.readable = false;
  }
  return found;
}

namespace {

// A name for the temporary file that nothing has (it is made exclusively, so a clash only costs another try).
std::string TempName() {
  static std::atomic<unsigned> counter{0};
  std::random_device device;
  const unsigned long long random = (static_cast<unsigned long long>(device()) << 32) ^ device() ^ (static_cast<unsigned long long>(getpid()) << 16) ^ ++counter;
  char buffer[40];
  std::snprintf(buffer, sizeof(buffer), ".crescent-tmp-%016llx", random);
  return buffer;
}

// Steps 1 and 2: `ok` is true when the entry is as the caller judged it; else the result says why not.
bool Judge(const Existing& found, const PublishRequest& request, PublishResult* result) {
  if (found.present && found.why != PublishWhy::kNone) {
    result->verdict = PublishVerdict::kRefused;
    result->why = found.why;
    return false;
  }
  if (!found.present) {
    if (!request.expect_absent) {
      result->verdict = PublishVerdict::kChanged;
      result->detail = "the file is gone";
      return false;
    }
    return true;
  }
  if (request.expect_absent) {
    result->verdict = PublishVerdict::kChanged;
    result->detail = "a file appeared";
    return false;
  }
  if (!found.readable || !request.expects || !request.expects(found.bytes)) {
    result->verdict = PublishVerdict::kChanged;
    result->detail = "the file is not what was judged";
    return false;
  }
  return true;
}

}  // namespace

PublishResult PublishFile(const Folder& folder, const PublishRequest& request) {
  PublishResult result;
  Existing before = LookAtEntry(folder, request.name, request.max_old_bytes);
  if (!Judge(before, request, &result)) return result;
  // A backup that would have to be made over another is refused before a byte is written.
  if (request.back_up && request.exchange && before.present && folder.Kind(request.backup_name) != PathKind::kAbsent) {
    result.verdict = PublishVerdict::kBackupExists;
    result.error = EEXIST;
    result.detail = "a backup is there already";
    return result;
  }

  const unsigned mode = (before.present && request.keep_mode) ? (before.mode & 0777) : request.new_mode;
  std::string temp;
  bool made = false;
  int why = EEXIST;
  for (int attempt = 0; attempt < 8 && why == EEXIST; ++attempt) {
    temp = TempName();
    why = folder.WriteNewFileWithMode(temp, mode, request.text, &made);
  }
  if (why != 0) {
    if (made) folder.Unlink(temp);
    result.verdict = PublishVerdict::kFailed;
    result.error = why;
    result.detail = "the temporary file could not be written";
    return result;
  }
  auto fail = [&](PublishVerdict verdict, int error, const char* detail) {
    folder.Unlink(temp);
    result.verdict = verdict;
    result.error = error;
    result.detail = detail;
    return result;
  };
  if (before.present) {
    bool copied = false;
    folder.CopyAttributes(request.name, temp, &copied);  // best effort: the bytes and the bits matter more than a Finder tag
    result.attributes_copied = copied;
  }
  if (request.before_rename && !request.before_rename(temp)) return fail(PublishVerdict::kFailed, 0, "stopped before the rename");

  // The look that decides whether to go on (the exchange below is what makes it safe).
  const Existing now = LookAtEntry(folder, request.name, request.max_old_bytes);
  PublishResult judged;
  if (!Judge(now, request, &judged)) {
    folder.Unlink(temp);
    judged.attributes_copied = false;
    return judged;
  }
  if (now.present && request.keep_mode && (now.mode & 0777) != (before.mode & 0777)) return fail(PublishVerdict::kChanged, 0, "the file's permissions changed");

  if (!now.present) {
    // Nothing there: put the file in its place only if nothing is there still.
    if (request.before_publish && !request.before_publish(temp)) return fail(PublishVerdict::kFailed, 0, "stopped before the publish");
    const int moved = folder.RenameEntryNoReplace(temp, request.name);
    if (moved == EEXIST) return fail(PublishVerdict::kChanged, EEXIST, "a file appeared");
    if (moved != 0) return fail(PublishVerdict::kFailed, moved, "the file could not be put in place");
    result.verdict = PublishVerdict::kWritten;
    return result;
  }
  if (!request.exchange) {
    // A file of Crescent's own (its outputs): a plain rename.
    if (request.before_publish && !request.before_publish(temp)) return fail(PublishVerdict::kFailed, 0, "stopped before the publish");
    const int moved = folder.RenameEntry(temp, request.name);
    if (moved != 0) return fail(PublishVerdict::kFailed, moved, "the file could not be put in place");
    result.verdict = PublishVerdict::kWritten;
    return result;
  }

  // The file of a person: exchanged, not renamed over, so what was there is still there to look at, and to put back.
  if (request.before_publish && !request.before_publish(temp)) return fail(PublishVerdict::kFailed, 0, "stopped before the publish");
  const int swapped = folder.ExchangeEntries(temp, request.name);
  if (swapped == ENOTSUP) return fail(PublishVerdict::kNoExchange, ENOTSUP, "this file system cannot swap two files at once");
  if (swapped == ENOENT) return fail(PublishVerdict::kChanged, ENOENT, "the file is gone");
  if (swapped != 0) return fail(PublishVerdict::kFailed, swapped, "the file could not be put in place");
  // `temp` is now the file that was there. It must be the one that was judged: the same file, the same bits, the same bytes.
  const Existing displaced = LookAtEntry(folder, temp, request.max_old_bytes);
  const bool as_judged = displaced.present && displaced.why == PublishWhy::kNone && displaced.readable && displaced.identity == now.identity && displaced.mode == now.mode &&
                         request.expects && request.expects(displaced.bytes);
  auto put_back = [&](PublishVerdict verdict, int error, const char* detail) {
    if (folder.ExchangeEntries(temp, request.name) != 0) {
      // Could not swap back: the person's file is under the temporary name. Say so, exactly, and leave it there.
      result.verdict = PublishVerdict::kFailed;
      result.error = error;
      result.cleanup_failed = true;
      result.leftover = temp;
      result.detail = "the file that was there is kept as " + temp + " in the same folder and could not be put back";
      return result;
    }
    return fail(verdict, error, detail);
  };
  if (!as_judged) return put_back(PublishVerdict::kChanged, 0, "the file changed at the last moment, so it was put back");
  if (request.back_up) {
    const int kept = folder.RenameEntryNoReplace(temp, request.backup_name);
    if (kept == EEXIST) return put_back(PublishVerdict::kBackupExists, EEXIST, "a backup is there already");
    if (kept != 0) return put_back(PublishVerdict::kFailed, kept, "the old file could not be kept");
    result.backed_up = true;
  } else if (const int removed = folder.Unlink(temp); removed != 0) {
    result.cleanup_failed = true;
    result.leftover = temp;
    result.error = removed;
    result.detail = "the old file could not be removed from " + temp;
  }
  result.verdict = PublishVerdict::kWritten;
  return result;
}

}  // namespace crescent::fs
