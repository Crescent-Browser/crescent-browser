// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/fs/publish.h"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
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

// Nothing has it (the file is made exclusively, so a clash only costs another try).
std::string PublishTempName() {
  static std::atomic<unsigned> counter{0};
  std::random_device device;
  const unsigned long long random = (static_cast<unsigned long long>(device()) << 32) ^ device() ^ (static_cast<unsigned long long>(getpid()) << 16) ^ ++counter;
  char buffer[40];
  std::snprintf(buffer, sizeof(buffer), ".crescent-tmp-%016llx", random);
  return buffer;
}

namespace {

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
  if (request.refuse_read_only && (found.mode & S_IWUSR) == 0) {
    result->verdict = PublishVerdict::kRefused;
    result->why = PublishWhy::kReadOnly;
    return false;
  }
  return true;
}

}  // namespace

PublishResult PublishFile(const Folder& folder, const PublishRequest& request) { return PublishFile(folder, request, folder); }

PublishResult PublishFile(const Folder& folder, const PublishRequest& request, const Folder& side) {
  const bool apart = &side != &folder;
  PublishResult result;
  if (apart && !request.exchange) {
    result.error = EINVAL;
    result.detail = "a file is only exchanged across two folders";
    return result;
  }
  Existing before = LookAtEntry(folder, request.name, request.max_old_bytes);
  if (!Judge(before, request, &result)) return result;
  // A backup that would have to be made over another is refused before a byte is written.
  if (request.back_up && request.exchange && before.present && side.Kind(request.backup_name) != PathKind::kAbsent) {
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
    temp = PublishTempName();
    why = side.WriteNewFileWithMode(temp, mode, request.text, &made, request.flush_to_drive);
  }
  if (why != 0) {
    if (made) side.Unlink(temp);
    result.verdict = PublishVerdict::kFailed;
    result.error = why;
    result.detail = "the temporary file could not be written";
    return result;
  }
  EntryStat made_stat;
  const bool known = side.StatOfEntry(temp, &made_stat) == PathKind::kFile;
  const Identity ours{made_stat.device, made_stat.inode};
  // Takes the new file away again. Only that one: a call that failed may still have been made, and then a person's file has the name.
  auto remove_new = [&](PublishResult* answer) {  // `detail` is set before
    EntryStat stat;
    const PathKind there = side.StatOfEntry(temp, &stat);
    if (there == PathKind::kAbsent) return;
    if (known && there == PathKind::kFile && Identity{stat.device, stat.inode} == ours && side.Unlink(temp) == 0) return;
    answer->cleanup_failed = true;
    answer->leftover = temp;
    answer->detail += ", and " + temp + " is left in the same folder";
  };
  auto fail = [&](PublishVerdict verdict, int error, const char* detail) {
    result.verdict = verdict;
    result.error = error;
    result.detail = detail;
    if (!result.displaced) remove_new(&result);
    return result;
  };
  if (before.present) {
    bool copied = false;
    folder.CopyAttributesTo(request.name, side, temp, &copied);  // best effort: the bytes and the bits matter more than a Finder tag
    result.attributes_copied = copied;
  }
  if (request.before_rename && !request.before_rename(temp)) return fail(PublishVerdict::kFailed, 0, "stopped before the rename");

  // The look that decides whether to go on (the exchange below is what makes it safe).
  const Existing now = LookAtEntry(folder, request.name, request.max_old_bytes);
  PublishResult judged;
  if (!Judge(now, request, &judged)) {
    remove_new(&judged);
    judged.attributes_copied = false;
    return judged;
  }
  if (now.present && request.keep_mode && (now.mode & 0777) != (before.mode & 0777)) return fail(PublishVerdict::kChanged, 0, "the file's permissions changed");

  if (!now.present) {
    // Nothing there: put the file in its place only if nothing is there still.
    if (request.before_publish && !request.before_publish(temp)) return fail(PublishVerdict::kFailed, 0, "stopped before the publish");
    bool both = false;
    const int moved = request.may_link && !apart ? folder.RenameEntryNoReplace(temp, request.name, &both) : side.MoveEntryTo(temp, folder, request.name);
    if ((!request.may_link || apart) && moved == ENOTSUP) return fail(PublishVerdict::kNoExchange, ENOTSUP, "this file system cannot rename a file without replacing another");
    if (moved == EEXIST) return fail(PublishVerdict::kChanged, EEXIST, "a file appeared");
    if (moved != 0) return fail(PublishVerdict::kFailed, moved, "the file could not be put in place");
    result.verdict = PublishVerdict::kWritten;
    if (both) {
      result.second_name = result.cleanup_failed = true;
      result.leftover = temp;
      result.detail = "the new file is in place, and still has the name " + temp + " too";
    }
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
  const int swapped = side.ExchangeWith(temp, folder, request.name);
  if (swapped == ENOTSUP) return fail(PublishVerdict::kNoExchange, ENOTSUP, "this file system cannot swap two files at once");
  if (swapped == ENOENT) return fail(PublishVerdict::kChanged, ENOENT, "the file is gone");
  if (swapped != 0) return fail(PublishVerdict::kFailed, swapped, "the file could not be put in place");
  if (request.keep_displaced) {
    result.displaced = true;
    result.leftover = temp;
  }
  // `temp` is now the file that was there. It must be the one that was judged: the same file, the same bits, the same bytes.
  const Existing displaced = LookAtEntry(side, temp, request.max_old_bytes);
  const bool as_judged = displaced.present && displaced.why == PublishWhy::kNone && displaced.readable && displaced.identity == now.identity && displaced.mode == now.mode &&
                         request.expects && request.expects(displaced.bytes);
  auto put_back = [&](PublishVerdict verdict, int error, const char* detail) {
    if (side.ExchangeWith(temp, folder, request.name) != 0) {
      // Could not swap back: the person's file is under the temporary name. Say so, exactly, and leave it there.
      result.verdict = PublishVerdict::kFailed;
      result.error = error;
      result.cleanup_failed = result.done_anyway = true;
      result.leftover = temp;
      result.detail = "the file that was there is kept as " + temp + " in the same folder and could not be put back";
      return result;
    }
    // What comes back under `temp` has to be the new file. If it is not, a program saved once more while the new file had the name: that save is a person's too, and is not removed.
    const Existing back = LookAtEntry(side, temp, request.text.size());
    if (!back.present || (back.why == PublishWhy::kNone && back.readable && back.bytes == request.text && (!known || back.identity == ours))) {
      if (!request.keep_withdrawn || !back.present) return fail(verdict, error, detail);
      result.verdict = verdict;
      result.error = error;
      result.detail = detail;
      result.withdrawn = true;
      result.leftover = temp;
      return result;
    }
    if (back.why == PublishWhy::kNone && (back.readable || back.too_large)) side.ExchangeWith(temp, folder, request.name);  // the later save keeps the name, and the one before it is kept beside
    result.verdict = verdict;
    result.error = error;
    result.cleanup_failed = true;
    result.leftover = temp;
    result.detail = "the file was saved twice at the last moment, so the other one is kept as " + temp + " in the same folder";
    return result;
  };
  if (!as_judged) return put_back(PublishVerdict::kChanged, 0, "the file changed at the last moment, so it was put back");
  if (request.back_up) {
    bool both = false;
    const int kept = apart ? side.RenameEntryExclusive(temp, request.backup_name) : side.RenameEntryNoReplace(temp, request.backup_name, &both);
    if (kept == EEXIST) return put_back(PublishVerdict::kBackupExists, EEXIST, "a backup is there already");
    if (kept != 0) return put_back(PublishVerdict::kFailed, kept, "the old file could not be kept");
    if (apart) {
      temp = request.backup_name;  // the name it has now, for putting it back
      if (const int flushed = side.Flush(); flushed != 0) return put_back(PublishVerdict::kFailed, flushed, "the old file could not be kept for certain");
    }
    result.backed_up = true;
    if (both) {
      result.cleanup_failed = true;
      result.leftover = temp;
      result.detail = "the backup still has the name " + temp + " too";
    }
  } else if (const int removed = request.keep_displaced ? 0 : side.Unlink(temp); removed != 0) {
    result.cleanup_failed = true;
    result.leftover = temp;
    result.error = removed;
    result.detail = "the old file could not be removed from " + temp;
  }
  result.verdict = PublishVerdict::kWritten;
  return result;
}

PublishResult TakeFileAway(const Folder& folder, const PublishRequest& request, const Folder& side) {
  PublishResult result;
  const Existing before = LookAtEntry(folder, request.name, request.max_old_bytes);
  if (!Judge(before, request, &result)) return result;
  if (!before.present) {
    result.verdict = PublishVerdict::kChanged;
    result.detail = "the file is gone";
    return result;
  }
  if (request.before_rename && !request.before_rename(request.backup_name)) {
    result.detail = "stopped before the rename";
    return result;
  }
  const Existing now = LookAtEntry(folder, request.name, request.max_old_bytes);
  if (!Judge(now, request, &result)) return result;
  if (request.before_publish && !request.before_publish(request.backup_name)) {
    result.detail = "stopped before the rename";
    return result;
  }
  const int moved = folder.MoveEntryTo(request.name, side, request.backup_name);
  if (moved != 0) {
    result.verdict = moved == EEXIST ? PublishVerdict::kBackupExists : moved == ENOTSUP ? PublishVerdict::kNoExchange : moved == ENOENT ? PublishVerdict::kChanged : PublishVerdict::kFailed;
    result.error = moved;
    result.detail = "the file could not be moved";
    return result;
  }
  const Existing taken = LookAtEntry(side, request.backup_name, request.max_old_bytes);
  const bool as_judged = taken.present && taken.why == PublishWhy::kNone && taken.readable && taken.identity == now.identity && taken.mode == now.mode && request.expects && request.expects(taken.bytes);
  const int flushed = as_judged ? side.Flush() : 0;
  if (as_judged && flushed == 0) {
    result.verdict = PublishVerdict::kWritten;
    result.backed_up = true;
    return result;
  }
  result.verdict = as_judged ? PublishVerdict::kFailed : PublishVerdict::kChanged;
  result.error = flushed;
  result.detail = as_judged ? "the file could not be kept for certain" : "the file changed at the last moment";
  if (const int back = side.MoveEntryTo(request.backup_name, folder, request.name); back != 0) {
    result.cleanup_failed = true;
    result.done_anyway = folder.Kind(request.name) == PathKind::kAbsent;
    result.leftover = request.backup_name;
    result.detail += ", and could not be put back";
  }
  return result;
}

bool IsPublishTempName(const std::string& name) {
  const std::string start = ".crescent-tmp-";
  return name.size() == start.size() + 16 && name.compare(0, start.size(), start) == 0 && name.find_first_not_of("0123456789abcdef", start.size()) == std::string::npos;
}

bool DropSecondName(const Folder& folder, const std::string& name, const std::string& second) {
  if (!IsPublishTempName(second)) return true;
  EntryStat named, beside;
  const PathKind there = folder.StatOfEntry(second, &beside);
  if (there == PathKind::kInaccessible) return false;
  if (there != PathKind::kFile) return true;
  const PathKind file = folder.StatOfEntry(name, &named);
  if (file == PathKind::kInaccessible) return false;
  if (file != PathKind::kFile || named.device != beside.device || named.inode != beside.inode) return true;
  return folder.Unlink(second) == 0;
}

}  // namespace crescent::fs
