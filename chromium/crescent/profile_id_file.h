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
// The marker a folder reserved for a Hub Profile carries (mac_sync.cc): its Profile takes that Hub Profile's id from the join, so the id is never made for it before.
inline constexpr char kReservationFile[] = ".crescent-first-pull";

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

// What the one place that settles a Profile's id (profile_id_service.cc) knows when it looks at a Profile that has none.
struct IdFacts {
  std::optional<std::string> from_file;  // the id its folder's file holds (nullopt: missing, unreadable, not an id)
  std::set<std::string> used_by_others;  // the ids the other loaded Profiles hold and the other folders claim
  bool new_profile = false;              // made in this run (its Preferences did not exist): it never had an id to lose
  bool pairing_on_disk = false;          // this computer has joined a Hub (a client folder exists): a Profile that was linked has its id in the link
  bool links_known = false;              // the links of that pairing have been read
  std::optional<std::string> linked_id;  // the Hub Profile this folder is linked to (only when links_known)
};
enum class IdChoice { kTakeFile, kTakeLink, kWait, kMake };
// The id a Profile with none gets, in this order: the file's (when no other Profile has it: a copied folder carries the same file and gets a new id); the Hub Profile its folder is linked to, on a computer that
// joined (the file is gone too); else a new one. A Profile that is not new, on a computer that joined, waits until the links are read: a made-up id would make it another Profile than the Hub's.
inline IdChoice ChooseProfileId(const IdFacts& facts) {
  if (MayTakeProfileId(facts.from_file, facts.used_by_others)) return IdChoice::kTakeFile;
  if (!facts.new_profile && facts.pairing_on_disk) {
    if (!facts.links_known) return IdChoice::kWait;
    if (facts.linked_id && base::Uuid::ParseLowercase(*facts.linked_id).is_valid() && !facts.used_by_others.contains(*facts.linked_id)) return IdChoice::kTakeLink;
  }
  return IdChoice::kMake;
}

}  // namespace crescent

#endif  // CRESCENT_PROFILE_ID_FILE_H_
