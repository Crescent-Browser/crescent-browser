// Copyright 2026 Crescent Authors. MIT License.
// The folders a Hub keeps out of what it collects, applies, links and sends the deletion of (mac_sync_policy.h: "A folder that holds a Hub Profile's id and is not linked"): the Profiles a joined
// Mac made for Hub Profiles and had not linked yet (pending-links.json) and the pairs a rejoin kept (relink-profiles.json). The kept-apart list (kept-apart.json) travels with them but keeps nothing out
// by itself (owner decision D4: a kept-apart folder "will sync once this computer is your Hub"); it is there for one guard (GuardedKeptFolders). While this computer is a joined Mac the lists are in
// its client folder (MacSync); when it becomes the Hub they go into the Hub's own folder ("Crescent Sync"), under the same names and in the same shapes, and the pending and rejoin pairs come back to
// the new client folder when the Hub moves away again (hub_move.cc). Header only; base types, no browser types.
#ifndef CRESCENT_HELD_FOLDERS_H_
#define CRESCENT_HELD_FOLDERS_H_

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "crescent/mac_sync_policy.h"

namespace crescent::mac_sync {

struct HeldFolders {
  std::vector<LinkPair> pending;   // pending-links.json: folder -> the Hub Profile's id it holds
  std::vector<LinkPair> relink;    // relink-profiles.json: the pairs a rejoin kept (they are judged again, live and taken, when they go back to a client)
  std::vector<std::string> kept;   // kept-apart.json
  bool operator==(const HeldFolders&) const = default;
  bool empty() const { return pending.empty() && relink.empty() && kept.empty(); }
  // The folders a Hub keeps out: the pending and rejoin pairs' (the kept-apart ones only when they are guarded: GuardedKeptOnDisk, phone_sync.cc).
  std::set<std::string> Folders() const { return HeldFolderNames(pending, relink); }
  std::set<std::string> Remotes() const { return HeldRemotes(pending, relink); }
};

// {"links":[{"folder","remote"}]}: an entry without both is dropped; nullopt for text that is not a dictionary. Extra keys (relink-profiles.json's counts) are ignored.
inline std::optional<std::vector<LinkPair>> ParsePairs(std::string_view text) {
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!parsed) return std::nullopt;
  std::vector<LinkPair> out;
  if (const base::ListValue* list = parsed->FindList("links")) {
    for (const base::Value& value : *list) {
      const base::DictValue* one = value.GetIfDict();
      const std::string* folder = one ? one->FindString("folder") : nullptr;
      const std::string* remote = one ? one->FindString("remote") : nullptr;
      if (folder && remote && !folder->empty() && !remote->empty()) out.push_back({*folder, *remote});
    }
  }
  return out;
}
// {"folders":[...]}.
inline std::optional<std::vector<std::string>> ParseFolderList(std::string_view text) {
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!parsed) return std::nullopt;
  std::vector<std::string> out;
  if (const base::ListValue* list = parsed->FindList("folders")) {
    for (const base::Value& value : *list) {
      if (value.is_string() && !value.GetString().empty()) out.push_back(value.GetString());
    }
  }
  return out;
}
inline std::string SerializePairs(const std::vector<LinkPair>& pairs) {
  base::ListValue list;
  for (const LinkPair& pair : pairs) list.Append(base::DictValue().Set("folder", pair.folder).Set("remote", pair.remote));
  return base::WriteJson(base::DictValue().Set("links", std::move(list))).value_or("{}");
}
inline std::string SerializeFolderList(const std::vector<std::string>& folders) {
  base::ListValue list;
  for (const std::string& folder : folders) list.Append(folder);
  return base::WriteJson(base::DictValue().Set("folders", std::move(list))).value_or("{}");
}

// `base` and then every pair of `more` whose folder `base` does not have already (a folder is listed once).
inline std::vector<LinkPair> MergePairs(std::vector<LinkPair> base_pairs, const std::vector<LinkPair>& more) {
  for (const LinkPair& pair : more) {
    const bool there = std::any_of(base_pairs.begin(), base_pairs.end(), [&](const LinkPair& have) { return have.folder == pair.folder; });
    if (!there) base_pairs.push_back(pair);
  }
  return base_pairs;
}
inline std::vector<std::string> MergeFolders(std::vector<std::string> base_folders, const std::vector<std::string>& more) {
  for (const std::string& folder : more) {
    if (std::find(base_folders.begin(), base_folders.end(), folder) == base_folders.end()) base_folders.push_back(folder);
  }
  return base_folders;
}

// A folder name a list may name: plain ASCII, no separator, not "." or ".." (it is joined to the user data folder).
inline bool IsPlainHeldFolderName(std::string_view name) {
  if (name.empty() || name == "." || name == "..") return false;
  for (const char c : name) {
    if (c == '/' || c == '\\' || c == '\0' || static_cast<unsigned char>(c) >= 0x80 || static_cast<unsigned char>(c) < 0x20) return false;
  }
  return true;
}

// What a folder of lists holds. A file that is not there is none. nullopt: a file that is there and cannot be read (a read fault), OR is not what this code wrote (empty, or not a dictionary: it was
// written whole by this code, and never empty). Nothing is judged on such a list: the caller holds back what it cannot judge (a Hub: every folder it does not know) and tries again. Blocks.
inline std::optional<HeldFolders> ReadHeldFolders(const base::FilePath& dir) {
  HeldFolders out;
  struct One {
    const char* name;
    int kind;  // 0 pending, 1 relink, 2 kept
  };
  for (const One one : {One{kPendingFile, 0}, One{kRelinkFile, 1}, One{kKeptFile, 2}}) {
    const base::FilePath file = dir.AppendASCII(one.name);
    if (!base::PathExists(file)) continue;
    std::string text;
    if (!base::ReadFileToString(file, &text)) return std::nullopt;
    if (one.kind == 2) {
      auto parsed = ParseFolderList(text);
      if (!parsed) return std::nullopt;
      out.kept = std::move(*parsed);
    } else {
      auto parsed = ParsePairs(text);
      if (!parsed) return std::nullopt;
      (one.kind == 0 ? out.pending : out.relink) = std::move(*parsed);
    }
  }
  return out;
}

// Writes the lists that are not empty into `dir` (made when needed), whole, one file at a time. False when one could not be written.
inline bool WriteHeldFolders(const base::FilePath& dir, const HeldFolders& held) {
  if (held.empty()) return true;
  if (!base::CreateDirectory(dir)) return false;
  if (!held.pending.empty() && !base::ImportantFileWriter::WriteFileAtomically(dir.AppendASCII(kPendingFile), SerializePairs(held.pending), "CrescentHeldFolders")) return false;
  if (!held.relink.empty() && !base::ImportantFileWriter::WriteFileAtomically(dir.AppendASCII(kRelinkFile), SerializePairs(held.relink), "CrescentHeldFolders")) return false;
  if (!held.kept.empty() && !base::ImportantFileWriter::WriteFileAtomically(dir.AppendASCII(kKeptFile), SerializeFolderList(held.kept), "CrescentHeldFolders")) return false;
  return true;
}

// `there` and then what `more` adds (a folder is listed once in each list).
inline HeldFolders MergeHeld(HeldFolders there, const HeldFolders& more) {
  there.pending = MergePairs(std::move(there.pending), more.pending);
  there.relink = MergePairs(std::move(there.relink), more.relink);
  there.kept = MergeFolders(std::move(there.kept), more.kept);
  return there;
}

// The id a Profile folder holds in its own Preferences file (crescent.profile_id), as it is on disk. The folder is `root`/`folder`. `id` is "" for a Profile that has none (or has no Preferences file:
// it claims nothing); nullopt when the file is there and cannot be read or parsed. Blocks.
inline std::optional<std::string> ProfileIdOnDisk(const base::FilePath& root, const std::string& folder) {
  if (!IsPlainHeldFolderName(folder)) return std::nullopt;
  const base::FilePath file = root.AppendASCII(folder).AppendASCII("Preferences");
  if (!base::PathExists(file)) return std::string();
  std::string text;
  if (!base::ReadFileToString(file, &text)) return std::nullopt;
  const std::optional<base::DictValue> prefs = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!prefs) return std::nullopt;
  const std::string* id = prefs->FindStringByDottedPath("crescent.profile_id");
  return id ? *id : std::string();
}

// The kept-apart folders of `held` that a Hub keeps out of its own reading, judged from the Preferences files on disk (the demote's view: nothing is running): the ones whose id is one of the held
// pairs' (mac_sync_policy.h: GuardedKeptFolders). A folder that is not there is not guarded (nothing to keep out). Blocks.
inline std::set<std::string> GuardedKeptOnDisk(const base::FilePath& root, const HeldFolders& held) {
  const std::set<std::string> remotes = held.Remotes();
  if (remotes.empty() || held.kept.empty()) return {};
  std::map<std::string, std::set<std::string>> claims;
  std::set<std::string> unknown;
  for (const std::string& folder : held.kept) {
    if (!IsPlainHeldFolderName(folder) || !base::DirectoryExists(root.AppendASCII(folder))) continue;
    const std::optional<std::string> id = ProfileIdOnDisk(root, folder);
    if (!id) {
      unknown.insert(folder);
    } else if (!id->empty()) {
      claims[*id].insert(folder);
    }
  }
  return GuardedKeptFolders(held.kept, remotes, claims, unknown);
}

// PROMOTION (hub_move.cc, the swap's place-the-Hub step): moves the lists of the client folder `client_dir` that was set aside into `hub_dir` (the staged Hub folder), merged with what `hub_dir` has of
// them: pending-links.json, relink-profiles.json (the pairs a rejoin kept) and kept-apart.json, under the same names. A pending or rejoin pair whose folder is in `linked_folders` is left out (it is
// linked: not held). Nothing is deleted from `client_dir`. Safe to repeat (the result is the same). False when a file could not be read or written, or a list is damaged (the move does not go on
// on a guess: it holds nothing that would then be published); `hub_dir` is not made when there is nothing to carry. Blocks.
inline bool CarryToHub(const base::FilePath& client_dir, const base::FilePath& hub_dir, const std::set<std::string>& linked_folders) {
  if (!base::DirectoryExists(client_dir)) return true;
  std::optional<HeldFolders> carried = ReadHeldFolders(client_dir);
  if (!carried) return false;
  const auto linked = [&](const LinkPair& pair) { return linked_folders.contains(pair.folder); };
  carried->pending.erase(std::remove_if(carried->pending.begin(), carried->pending.end(), linked), carried->pending.end());
  carried->relink.erase(std::remove_if(carried->relink.begin(), carried->relink.end(), linked), carried->relink.end());
  if (carried->empty()) return true;
  const std::optional<HeldFolders> there = ReadHeldFolders(hub_dir);
  if (!there) return false;
  return WriteHeldFolders(hub_dir, MergeHeld(*there, *carried));
}

// DEMOTION (hub_move.cc, the demote's stage-the-client step): moves what the Hub's folder `hub_dir` holds into `client_dir` (the new client folder): the pending pairs as pending pairs and the pairs a
// rejoin kept as pairs a rejoin kept (so the client judges them again: RelinkablePairs, JudgeRelinks), merged with what `client_dir` has. A kept-apart folder is written back only when it is guarded
// (GuardedKeptOnDisk: it holds a held pair's id and the Hub never collected it); every other kept-apart folder was collected by the Hub like its own Profiles, may be a link, and is not written back. Held
// folders are never links (LinksOfHub). `root` is the user data folder. Nothing is deleted from `hub_dir`. Safe to repeat. False when a file could not be read or written or a list is damaged. Blocks.
inline bool CarryToClient(const base::FilePath& hub_dir, const base::FilePath& client_dir, const base::FilePath& root) {
  if (!base::DirectoryExists(hub_dir)) return true;
  std::optional<HeldFolders> carried = ReadHeldFolders(hub_dir);
  if (!carried) return false;
  const std::set<std::string> guarded = GuardedKeptOnDisk(root, *carried);
  carried->kept.erase(std::remove_if(carried->kept.begin(), carried->kept.end(), [&](const std::string& folder) { return !guarded.contains(folder); }), carried->kept.end());
  if (carried->empty()) return true;
  const std::optional<HeldFolders> there = ReadHeldFolders(client_dir);
  if (!there) return false;
  return WriteHeldFolders(client_dir, MergeHeld(*there, *carried));
}

// ---- A Hub that was promoted before the lists travelled ----
// Such a Hub's folder has no pending-links.json: the pairs its client folder held when it was set aside (`Crescent Retired Client <stamp>`, the newest one) were never carried. At the Hub's start, once,
// the pairs that still describe a held folder are carried: the folder exists, is not linked (not in profiles.json), and holds no id of its own yet, or the pair's own (`remote`). A folder that
// already holds ANOTHER id (an id an earlier build made up for it) is NOT held here: that is for the repair that comes later, and it is not touched. The kept-apart list is carried as it is (a folder
// that exists). A marker is written when it is done, so that it runs once.
//
// Only a Hub that came from a promotion carries: the staging of a move writes `staged.complete` into the Hub's folder as its last file (hub_move.cc: StageTask), the swap moves that folder whole to
// `Crescent Sync/`, and nothing deletes the file afterwards (a Hub that moves away is set aside whole, and the next promotion stages a new folder). A Hub that was set up on this computer has none, and
// never had a client folder of this browser's to carry from: it only gets the marker.
inline constexpr char kHeldCarriedMarker[] = "held-carried.json";
inline constexpr char kRetiredClientPrefix[] = "Crescent Retired Client ";  // replica_slots.h: RetiredClientFolder (checked in hub_move_smoke)
inline constexpr char kStagedCompleteFile[] = "staged.complete";            // hub_move.cc: written last into a staged Hub folder (the smoke checks the two agree)
inline constexpr char kLinkedProfilesFile[] = "profiles.json";              // phone_sync.cc: kProfilesFile

// The marker, written whole.
inline bool MarkHeldCarried(const base::FilePath& hub_dir) {
  return base::CreateDirectory(hub_dir) && base::ImportantFileWriter::WriteFileAtomically(hub_dir.AppendASCII(kHeldCarriedMarker), "{\"done\":true}", "CrescentHeldFolders");
}

// The folders the Hub's own profiles.json names (the Profiles linked to a Hub Profile), or nullopt when the file is not there, cannot be read, or is not what this code writes (a dictionary with a
// "profiles" dictionary: staging and the Hub both always write it). An empty set is a real answer: nothing is linked. Blocks.
inline std::optional<std::set<std::string>> ReadLinkedFolders(const base::FilePath& hub_dir) {
  std::string text;
  if (!base::ReadFileToString(hub_dir.AppendASCII(kLinkedProfilesFile), &text)) return std::nullopt;
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  const base::DictValue* profiles = parsed ? parsed->FindDict("profiles") : nullptr;
  if (!profiles) return std::nullopt;
  std::set<std::string> out;
  for (const auto [id, folder] : *profiles) {
    if (folder.is_string()) out.insert(folder.GetString());
  }
  return out;
}

// The newest retired client folder under `root` (the greatest name: the stamps sort), or an empty path. Blocks.
inline base::FilePath NewestRetiredClient(const base::FilePath& root) {
  std::string newest;
  base::FileEnumerator folders(root, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath dir = folders.Next(); !dir.empty(); dir = folders.Next()) {
    const std::string name = dir.BaseName().AsUTF8Unsafe();
    if (name.starts_with(kRetiredClientPrefix) && name > newest) newest = name;
  }
  return newest.empty() ? base::FilePath() : root.AppendASCII(newest);
}

// True: done (or nothing to do), the marker is written when there was something to look at. False only when the Hub's own files could not be judged (profiles.json is not there or is damaged on a Hub
// that came from a promotion, a list in the Hub's folder cannot be read or written): nothing is written, not even the marker, and it is tried again. Everything about the SET-ASIDE files is skipped,
// not waited for: an old list that cannot be read or is damaged holds nothing back, and a candidate folder whose id cannot be read is HELD (it is not linked: profiles.json said so, and a held folder
// is safe to leave out for a while), so a healthy Hub never stays unable to say what it holds because of an old file.
inline bool CarryFromRetiredClient(const base::FilePath& root, const base::FilePath& hub_dir) {
  if (!base::DirectoryExists(hub_dir)) return true;  // not a Hub here
  if (base::PathExists(hub_dir.AppendASCII(kHeldCarriedMarker)) || base::PathExists(hub_dir.AppendASCII(kPendingFile))) return true;  // done, or the lists travelled with the move
  if (!base::PathExists(hub_dir.AppendASCII(kStagedCompleteFile))) {
    MarkHeldCarried(hub_dir);  // a Hub that was not promoted: nothing to carry, and it is not looked at again (a marker that could not be written is only another look: it finds the same)
    return true;
  }
  const std::optional<std::set<std::string>> linked_folders = ReadLinkedFolders(hub_dir);
  if (!linked_folders) return false;  // a promoted Hub's profiles.json is always there: "nothing is linked" is not a guess to carry on
  const base::FilePath retired = NewestRetiredClient(root);
  HeldFolders carried;
  if (!retired.empty()) {
    for (const char* name : {kPendingFile, kRelinkFile, kKeptFile}) {
      const base::FilePath file = retired.AppendASCII(name);
      std::string text;
      if (!base::PathExists(file) || !base::ReadFileToString(file, &text)) continue;  // a set-aside file that cannot be read is skipped, like a damaged one
      if (std::string_view(name) == kKeptFile) {
        if (auto parsed = ParseFolderList(text)) carried.kept = std::move(*parsed);
      } else if (auto parsed = ParsePairs(text)) {
        (std::string_view(name) == kPendingFile ? carried.pending : carried.relink) = std::move(*parsed);
      }
    }
    for (std::vector<LinkPair>* pairs : {&carried.pending, &carried.relink}) {
      std::vector<LinkPair> held;
      for (const LinkPair& pair : *pairs) {
        if (!IsPlainHeldFolderName(pair.folder) || linked_folders->contains(pair.folder) || !base::DirectoryExists(root.AppendASCII(pair.folder))) continue;
        const std::optional<std::string> id = ProfileIdOnDisk(root, pair.folder);
        if (!id || id->empty() || *id == pair.remote) held.push_back(pair);  // (an id that cannot be read: held; the folder is not linked)
      }
      *pairs = std::move(held);
    }
    carried.kept.erase(std::remove_if(carried.kept.begin(), carried.kept.end(), [&](const std::string& folder) { return !IsPlainHeldFolderName(folder) || !base::DirectoryExists(root.AppendASCII(folder)); }),
                       carried.kept.end());
  }
  const std::optional<HeldFolders> there = ReadHeldFolders(hub_dir);
  if (!there) return false;
  if (!WriteHeldFolders(hub_dir, MergeHeld(*there, carried))) return false;
  return MarkHeldCarried(hub_dir);
}

}  // namespace crescent::mac_sync

#endif  // CRESCENT_HELD_FOLDERS_H_
