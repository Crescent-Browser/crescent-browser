// Copyright 2026 Crescent Authors. MIT License.
// "On your other computers": the rules that need nothing but the standard library (so that other_computers_smoke checks them, and they can be mutation-checked without a browser):
//  - when the computer that HOSTS the Hub may show a section at all, and which Profile folder each Hub Profile is bound to (HostLinks, HostLinksOnceScanned, ReprojectOnClaims), with what makes a
//    folder's claim on an id known or not (ClaimRead, ReadClaimAgain, AddFolderClaim, ClaimsKnown);
//  - which hosts an address may have (IsPlainHost);
//  - how many row menus are open (MenuTally), so that the section is never left hidden for a menu that never opened.
// crescent/other_computers_policy.h includes this and has the rules that read the Hub's tree.
#ifndef CRESCENT_OTHER_COMPUTERS_RULES_H_
#define CRESCENT_OTHER_COMPUTERS_RULES_H_

#include <stdint.h>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace crescent::other_computers {

// Hub Profile id -> the folders (names of Profile folders under the user data folder) its sections show in.
using LinkedFolders = std::map<std::string, std::set<std::string>>;
// Who claims each Hub Profile id: id -> the folders of the browser's Profiles that carry it in their crescent.profile_id.
using IdClaims = std::map<std::string, std::set<std::string>>;
// Whether another folder holds a Profile id, as far as is known: kYes (one does: deleting `folder` is not deleting the Profile), kUnknown (none is known to, but another folder's Preferences have not been read yet or cannot be read just now:
// it may), kNo (every other folder is read, and none holds it). A deletion is sent only on kNo. One function for the press, the moment a deletion is certain, and the recovery at the start.
enum class IdHeld { kNo, kYes, kUnknown };
inline IdHeld HeldByAnotherFolder(const std::map<std::string, std::set<std::string>>& claims, const std::set<std::string>& unknown, const std::string& id, const std::string& folder) {
  const auto found = claims.find(id);
  if (found != claims.end())
    for (const std::string& other : found->second)
      if (other != folder) return IdHeld::kYes;
  for (const std::string& other : unknown)
    if (other != folder) return IdHeld::kUnknown;
  return IdHeld::kNo;
}
// Whether a folder OTHER than `folder` claims the Profile id `id` (a copy of a Profile folder that is registered as a Profile holds the id of the original): deleting `folder` must not delete the Hub's Profile then,
// since the Profile lives on in the other folder.
inline bool ClaimedByAnotherFolder(const std::map<std::string, std::set<std::string>>& claims, const std::string& id, const std::string& folder) {
  const auto found = claims.find(id);
  if (found == claims.end()) return false;
  for (const std::string& other : found->second)
    if (other != folder) return true;
  return false;
}

// The Profile folders the computer that HOSTS the Hub shows a Hub Profile's sections in: the one folder that is that Profile (an id read in two folders is not any one's). `known` is what the host
// last read, Hub Profile id -> the folder it read it in (kept between runs); `claims` is who claims each id now, id -> the folders of the browser's Profiles that carry it (a restored copy of a
// Profile carries the same id, and Spaces, as the original). An id with exactly one folder between the two is bound to it; an id that two or more folders claim is bound to none, and shows
// nothing, since nothing says which of them the Hub's Profile is. (A joined computer has the links it made; see OtherComputersMapping.)
inline LinkedFolders HostLinks(const std::map<std::string, std::string>& known, const IdClaims& claims) {
  IdClaims all = claims;
  for (const auto& [id, folder] : known) {
    if (!id.empty() && !folder.empty()) all[id].insert(folder);
  }
  LinkedFolders out;
  for (auto& [id, folders] : all) {
    if (!id.empty() && folders.size() == 1) out.emplace(id, std::move(folders));
  }
  return out;
}

// What reading one Profile folder's Preferences file gave, for the folder's claim on a Hub Profile id:
//  - kNotRead: not read yet;
//  - kNoFile: there is no Preferences file (a folder not yet used), so the folder claims nothing, and that is KNOWN;
//  - kRead: the file was read and is a Preferences document: it claims the id it carries, or none, and that is KNOWN;
//  - kUnreadable: the file exists but could not be opened, read or parsed (a restored copy still being written, a permission that has not been given back): the folder MAY claim an id, and it is
//    not known which. A read that failed is never taken for "no claim".
enum class ClaimRead { kNotRead, kNoFile, kRead, kUnreadable };
inline bool ClaimIsKnown(ClaimRead read) { return read == ClaimRead::kNoFile || read == ClaimRead::kRead; }

// What a scan saw of a Preferences file when it read it: enough to tell the SAME file, unchanged, from one put in its place. A modification time and a size alone cannot: a file that is
// atomically replaced by another (a copy restored over it, a rename) can keep both, and with them an old claim. The file's identity (the device and file number; on Windows the volume serial
// number and file index) names the file itself, so a replacement is a different file even when everything else matches; `changed_s` (the status change time, POSIX only) catches a rewrite in
// place that put the modification time back. `has_identity` is false when the system gave no identity for the file, and such a stamp is never taken for unchanged.
// The scan reads the file's contents through the same open handle the stamp was taken from, so the stamp and the claim are always of one file.
// Accepted limits (the owner's decision, not fixed): a rewrite IN PLACE of the same length, within the same second, that puts the modification time back (the status change time has one-second
// resolution); and, on Windows, two files whose 64-bit file index is the same (possible on ReFS, whose file ids are 128 bits).
struct FileStamp {
  bool valid = false;  // false for a file never stamped
  int64_t modified_us = 0;
  int64_t changed_s = 0;
  int64_t size = 0;
  uint64_t device = 0;
  uint64_t file_number = 0;
  bool has_identity = false;
  bool operator==(const FileStamp&) const = default;
};

// Whether the file is the very file, in the very state, that `last` stamped. Whatever is not known (a file never stamped, an identity the system did not give) is NOT unchanged: it is read again.
inline bool FileUnchanged(const FileStamp& last, const FileStamp& now) {
  return last.valid && now.valid && last.has_identity && now.has_identity && last == now;
}

// Whether a scan reads a folder's Preferences again. Only a read whose answer is KNOWN may be skipped, and only while the file is as it was (FileUnchanged: the same file, with the same
// modification time and size): a read that failed is retried by every scan, because giving the read permission back, or finishing a copy, changes nothing about the file that the scan could see.
inline bool ReadClaimAgain(ClaimRead last, bool file_unchanged) { return !(ClaimIsKnown(last) && file_unchanged); }

// Adds one UNLOADED folder's claim to who claims each id (`claims`), or, when the folder's claim is not known (not read, or unreadable), to the folders whose claim is not (`unknown`). `id` is the
// id the Preferences carried ("" when it carried none).
inline void AddFolderClaim(const std::string& folder, ClaimRead read, const std::string& id, IdClaims* claims, std::set<std::string>* unknown) {
  if (!ClaimIsKnown(read)) {
    unknown->insert(folder);
    return;
  }
  if (read == ClaimRead::kRead && !id.empty()) (*claims)[id].insert(folder);
}

// Whether who claims every Hub Profile id is known: the first read of every unloaded Profile's Preferences (RefreshWindowlessProfiles) has completed (`scanned`), and no folder is left whose
// claim could not be read. Until then a folder may be a second claimant of any id (a restored copy of the loaded Profile carries its id), and the loaded one would be taken as the only owner.
inline bool ClaimsKnown(bool scanned, const std::set<std::string>& unknown_folders) { return scanned && unknown_folders.empty(); }

// The host's links, or nullopt (show NOTHING) unless the claims are known (ClaimsKnown).
inline std::optional<LinkedFolders> HostLinksOnceScanned(bool claims_known, const std::map<std::string, std::string>& known, const IdClaims& claims) {
  if (!claims_known) return std::nullopt;
  return HostLinks(known, claims);
}

// Whether the host projects its rows again after looking at the claims: when whether they are known has changed (the first scan finished, or a folder became unreadable again and the section must
// be hidden), and, while they are known, whenever who claims an id has changed (a Profile restored from a copy appears, a folder is deleted, a Profile gets its id). While they are not known there is
// nothing to show, and nothing to redo that the change in knowing has not done.
inline bool ReprojectOnClaims(bool known_before, bool known_now, const IdClaims& before, const IdClaims& after) {
  if (known_before != known_now) return true;
  return known_now && before != after;
}

// Whether a host, as the browser spells it canonically (lower case, an international name in punycode), has only the characters a real host has: letters, digits, "-", "_" and ".", or an IPv6
// address in brackets (hex digits, ":" and "."). The parser may let other characters through (an escaped space, a control character, "<", a quote): such an address is never listed, because the
// view would refuse it and no row may be offered that a click or menu would then refuse.
inline bool IsPlainHost(std::string_view host) {
  if (host.empty()) return false;
  const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); };
  if (host.front() == '[') {
    if (host.size() < 3 || host.back() != ']') return false;
    for (const char c : host.substr(1, host.size() - 2)) {
      if (!hex(c) && c != ':' && c != '.') return false;
    }
    return true;
  }
  for (const char c : host) {
    const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
    if (!plain) return false;
  }
  return true;
}

// The row menus that are open, each by a token that is given once and balanced once. The section is hidden and rebuilt around an open menu (RefreshOf), so it must know whether one is REALLY
// open: Chromium may decline to start a menu (it cancels one that is already active and returns, and a runner that is reset while it runs never says it closed), and a counter that only counted
// "asked to open" would wait for a close that cannot come. A token is never reused, and closing one that is not open (a second close for the same menu, a late callback of a reset runner) changes
// nothing: each open is balanced exactly once, whichever way it ends.
class MenuTally {
 public:
  // Out of line (other_computers_rules.cc): a class with a container member needs an explicit constructor and destructor (chromium-style). Never copied: the views share one through a shared_ptr.
  MenuTally();
  ~MenuTally();
  MenuTally(const MenuTally&) = delete;
  MenuTally& operator=(const MenuTally&) = delete;

  // A menu is about to be started: the token that stands for it (never 0).
  uint64_t Opened();
  // The menu with this token has ended, or never started. True when it was open (it is now balanced); false for a token that is not open (0, one already balanced, one never given).
  bool Closed(uint64_t token);
  bool AnyOpen() const { return !open_.empty(); }
  size_t count() const { return open_.size(); }

 private:
  uint64_t last_ = 0;
  std::set<uint64_t> open_;
};

}  // namespace crescent::other_computers

#endif  // CRESCENT_OTHER_COMPUTERS_RULES_H_
