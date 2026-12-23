// Copyright 2026 Crescent Authors. MIT License.
// A Profile's sync id is kept in a small file in the Profile's folder as well as in its preferences (docs/plans/removals-without-questions.md, 7.5), so that a Preferences file that lost it (damaged, rolled back,
// rewritten) does not make the Profile a new one, and the Hub's Profile of the old id trashed with it. The id comes back from the file when no other Profile of this browser uses it, and is never made before the
// file has been asked. A folder that was copied (to another place, to another computer) carries the same file: the id is then used by the original already, and the copy gets an id of its own.
#ifndef CRESCENT_PROFILE_ID_FILE_H_
#define CRESCENT_PROFILE_ID_FILE_H_

#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "base/uuid.h"

namespace crescent {

inline constexpr char kProfileIdFile[] = "crescent-profile-id.txt";

// The file's text for `id` (one line).
inline std::string SerializeProfileId(const std::string& id) { return id + "\n"; }
// The id the text holds: a lowercase UUID alone on a line, nothing else; nullopt for any other text.
inline std::optional<std::string> ParseProfileId(std::string_view text) {
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.remove_suffix(1);
  const std::string id(text);
  return base::Uuid::ParseLowercase(id).is_valid() ? std::optional<std::string>(id) : std::nullopt;
}
// Whether the Profile whose preference lacks its id takes `from_file`: it is one, and no other Profile of this browser holds it (`used_by_others`: the ids the other loaded Profiles have and the other folders claim).
inline bool MayTakeProfileId(const std::optional<std::string>& from_file, const std::set<std::string>& used_by_others) {
  return from_file && !used_by_others.contains(*from_file);
}
// Whether the file has to be written for a Profile whose id is `id`: it is missing, unreadable, or says another.
inline bool ProfileIdFileNeedsWriting(const std::optional<std::string>& on_disk, const std::string& id) { return !on_disk || *on_disk != id; }

}  // namespace crescent

#endif  // CRESCENT_PROFILE_ID_FILE_H_
