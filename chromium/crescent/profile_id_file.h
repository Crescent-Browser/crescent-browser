// Copyright 2026 Crescent Authors. MIT License.
// A Profile's sync id is kept in a small file in the Profile's folder as well as in its preferences (docs/plans/removals-without-questions.md, 7.5), so that a Preferences file that lost it (damaged, rolled back,
// rewritten) does not make the Profile a new one, and the Hub's Profile of the old id trashed with it. The id comes back from the file when no other Profile of this browser uses it, and is never made before the
// file has been asked. A folder that was copied (to another place, to another computer) carries the same file: the id is then used by the original already, and the copy gets an id of its own.
#ifndef CRESCENT_PROFILE_ID_FILE_H_
#define CRESCENT_PROFILE_ID_FILE_H_

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "base/uuid.h"

namespace crescent {

inline constexpr char kProfileIdFile[] = "crescent-profile-id.txt";
// The marker a folder reserved for a Hub Profile carries (mac_sync.cc): its Profile takes that Hub Profile's id from the join, so the id is never made for it before. It says "reserved" only until the link is
// made (ChooseProfileId): the file stays in the folder, but from the link on the folder is an ordinary Profile that may recover its id.
inline constexpr char kReservationFile[] = ".crescent-first-pull";

// The file's text for `id` (one line).
inline std::string SerializeProfileId(const std::string& id) { return id + "\n"; }
// The id the text holds: a lowercase UUID alone on a line, nothing else; nullopt for any other text.
inline std::optional<std::string> ParseProfileId(std::string_view text) {
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.remove_suffix(1);
  const std::string id(text);
  return base::Uuid::ParseLowercase(id).is_valid() ? std::optional<std::string>(id) : std::nullopt;
}
// Whether the file has to be written for a Profile whose id is `id`: it is missing, unreadable, or says another.
inline bool ProfileIdFileNeedsWriting(const std::optional<std::string>& on_disk, const std::string& id) { return !on_disk || *on_disk != id; }

// Two loaded Profiles hold one id (a folder copied by hand together with its preference): one of them gets an id of its own. The Profile that a pairing links to a Hub Profile keeps it; else the one whose folder is
// older (`*_created`, milliseconds, 0 when it cannot be told); else the one whose folder name sorts first. True when THIS Profile is the one that gives way. Asked by both, it answers the opposite for each.
inline bool YieldsItsId(bool this_linked, bool other_linked, int64_t this_created, int64_t other_created, const std::string& this_folder, const std::string& other_folder) {
  if (this_linked != other_linked) return !this_linked;
  if (this_created != 0 && other_created != 0 && this_created != other_created) return this_created > other_created;
  return this_folder > other_folder;
}

// What the one place that settles a Profile's id (profile_id_service.cc) knows when it looks at a Profile that has none.
struct IdFacts {
  std::optional<std::string> from_file;  // the id its folder's file holds (nullopt: missing, unreadable, not an id)
  std::set<std::string> used_by_others;  // the ids the other loaded Profiles hold and the other folders claim (their Preferences files and their id files)
  bool others_unreadable = false;        // another folder's Preferences or id file is there and cannot be read: it may hold any id
  bool marker = false;                   // the folder carries the reservation marker (kReservationFile)
  bool new_profile = false;              // made in this run (its Preferences did not exist): it never had an id to lose
  bool pairing_on_disk = false;          // this computer has joined a Hub (a client folder exists): a Profile that was linked has its id in the link
  bool links_known = false;              // the links of that pairing have been read
  std::optional<std::string> linked_id;  // the Hub Profile this folder is linked to (only when links_known)
};
enum class IdChoice { kTakeFile, kTakeLink, kWait, kRetry, kMake };  // kWait: until the links are read or made; kRetry: look again soon (a file that could not be read)
// The id a Profile with none gets, in this order: the file's (when no other Profile has it: a copied folder carries the same file and gets a new id); the Hub Profile its folder is linked to, on a computer that
// joined (the file is gone too); else a new one. A Profile that is not new, on a computer that joined, waits until the links are read: a made-up id would make it another Profile than the Hub's.
// A folder reserved for a Hub Profile (the marker) waits for its join while this computer has a pairing, and until the link names it: from then it is an ordinary Profile. What cannot be read of the other
// folders counts as "may hold it": the id of the file or the link is not taken, and the Profile looks again soon.
inline bool IsReservedFolder(const IdFacts& facts) {
  return facts.marker && facts.pairing_on_disk && !(facts.links_known && facts.linked_id);
}
inline IdChoice ChooseProfileId(const IdFacts& facts) {
  if (IsReservedFolder(facts)) return IdChoice::kWait;
  if (facts.from_file && !facts.used_by_others.contains(*facts.from_file)) return facts.others_unreadable ? IdChoice::kRetry : IdChoice::kTakeFile;
  if (!facts.new_profile && facts.pairing_on_disk) {
    if (!facts.links_known) return IdChoice::kWait;
    if (facts.linked_id && base::Uuid::ParseLowercase(*facts.linked_id).is_valid() && !facts.used_by_others.contains(*facts.linked_id)) return facts.others_unreadable ? IdChoice::kRetry : IdChoice::kTakeLink;
  }
  return IdChoice::kMake;
}

}  // namespace crescent

#endif  // CRESCENT_PROFILE_ID_FILE_H_
