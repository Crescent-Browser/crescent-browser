// Copyright 2026 Crescent Authors. MIT License.
// What the import sheet and the welcome page say about a source's Safe
// Storage key (source_safe_storage.h): before macOS asks for it, and when the
// files or passwords it opens weren't read. One wording for both places.
#pragma once
#include <string>
#include <string_view>

#include "base/values.h"
#include "build/build_config.h"
#include "crescent/import_sources.h"
#include "crescent/source_safe_storage.h"

namespace crescent {

// "Chrome Safe Storage", as macOS's prompt and Keychain Access name it.
inline std::string KeychainItem(const ImportSourceInfo& source) {
  return std::string(source.safe_storage) + " Safe Storage";
}

// Said before macOS's prompt, when reading the source will ask for its key.
// Nothing asks on a PC (SourceSafeStorage::CanRead).
inline std::string KeychainNote(const ImportSourceInfo& source) {
#if BUILDFLAG(IS_WIN)
  return std::string();
#else
  const std::string name(source.name);
  return name + " keeps its bookmarks and tabs encrypted. When macOS asks, allow Crescent to use “" +
         KeychainItem(source) + "” to read them. Crescent reads " + name +
         "’s saved passwords only if you choose to import them, and never its cookies.";
#endif
}

// What a preview's issues say about the source's encrypted files.
struct EncryptedFiles {
  bool not_read = false;    // No copy could be read: they aren't listed.
  bool older_copy = false;  // An older plain copy was read instead.
};
inline EncryptedFiles FindEncryptedFiles(const base::ListValue* issues) {
  EncryptedFiles out;
  if (!issues) return out;
  for (const auto& issue : *issues) {
    const auto* reason = issue.is_dict() ? issue.GetDict().FindString("reason") : nullptr;
    if (!reason) continue;
    if (*reason == "encrypted-bookmarks-locked" || *reason == "encrypted-session-locked") out.not_read = true;
    if (*reason == "encrypted-bookmarks-older-copy-used" || *reason == "encrypted-session-older-copy-used")
      out.older_copy = true;
  }
  return out;
}

// Said after a preview whose encrypted files weren't (all) read; empty when
// they were. `retry` is how to try again where this is shown.
inline std::string EncryptedFilesNote(const ImportSourceInfo& source, SourceSafeStorage::State state,
                                      EncryptedFiles files, std::string_view retry) {
  if (!files.not_read && !files.older_copy) return std::string();
  const std::string name(source.name);
  const std::string result = files.not_read ? "they aren’t listed" : "Crescent listed an older copy of them";
#if BUILDFLAG(IS_WIN)
  return name + " keeps some bookmarks or tabs encrypted. Crescent doesn’t read encrypted files on a PC, so " +
         result + ".";
#else
  const std::string item = "“" + KeychainItem(source) + "”";
  switch (state) {
    case SourceSafeStorage::State::kMissing: {
      std::string note = "Crescent couldn’t find " + item + " in your Keychain, so " + name +
                         "’s encrypted bookmarks and tabs weren’t read and " + result + ".";
      // The generic entry: another browser's key has that browser's name.
      if (source.id == "chromium")
        note += " If this folder is another Chromium-based browser’s, its key has another name and Crescent can’t use it.";
      return note;
    }
    case SourceSafeStorage::State::kUnlocked:
      return "Some of " + name + "’s encrypted bookmarks or tabs couldn’t be decrypted with " + item + ", so " +
             result + ".";
    case SourceSafeStorage::State::kNotAsked:
    case SourceSafeStorage::State::kDenied:
      return name + " keeps some bookmarks or tabs encrypted, and macOS didn’t let Crescent read them, so " + result +
             ". " + std::string(retry) + " and allow " + item + " to include them.";
  }
  return std::string();
#endif
}

// Said in the import summary when the key for saved passwords wasn't given.
inline std::string PasswordsNotImportedNote(const ImportSourceInfo& source, SourceSafeStorage::State state) {
#if BUILDFLAG(IS_WIN)
  return "Saved passwords weren’t imported: Crescent doesn’t read another browser’s saved passwords on a PC.";
#else
  const std::string item = "“" + KeychainItem(source) + "”";
  if (state == SourceSafeStorage::State::kMissing)
    return "Saved passwords weren’t imported: Crescent couldn’t find " + item + " in your Keychain.";
  return "Saved passwords weren’t imported: macOS didn’t let Crescent use " + item + ".";
#endif
}

}  // namespace crescent
