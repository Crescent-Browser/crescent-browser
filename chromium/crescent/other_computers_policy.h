// Copyright 2026 Crescent Authors. MIT License.
// "On your other computers": the open tabs of the other computers and phones, shown read-only in a collapsed section under Today in each Space's sidebar (owner decision 2026-12-09,
// docs/desktop-open-tabs-handoff.md section 4). The rules are pure and have a smoke (other_computers_smoke.cc); the views are crescent/other_computers.cc.
//
// The Hub's tree gives, per Hub Space, the tabs each other device holds there (native/core/sync/publisher.h: OtherDevicesTabs). Here those become, per LOCAL Space, the groups a
// person sees: a device that is not an active member is hidden, one silent for 14 days shows "last updated <date>", one silent for 90 days is hidden, the computers and phones are told
// apart by the label each wrote for itself (and by the platform's word when it wrote none), and two devices with one label are numbered. Nothing here changes a tab on any device.
#ifndef CRESCENT_OTHER_COMPUTERS_POLICY_H_
#define CRESCENT_OTHER_COMPUTERS_POLICY_H_

#include <stdint.h>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <native/core/sync/publisher.h>

#include "crescent/other_computers_rules.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/url_display.h"
#include "url/gurl.h"

namespace crescent::other_computers {

inline constexpr int64_t kDayMs = 24 * 60 * 60 * 1000;
// A device whose newest change is this old shows "last updated <date>" (docs/device-open-tabs.md section 6), and one this old is hidden (the dormant rule of SPEC 8.4).
inline constexpr int64_t kStaleAfterDays = 14;
inline constexpr int64_t kHiddenAfterDays = 90;
// The most a label shows: the protocol's limit for a device name (64 bytes).
inline constexpr size_t kMaxLabelBytes = 64;
// The most an address may be, as given and as spelled canonically (the protocol's limit for an address).
inline constexpr size_t kMaxUrlBytes = 8192;
// How strongly a row is greyed: they are another device's tabs, not this one's.
inline constexpr float kRowOpacity = 0.6f;
// How many rows the open section shows before it scrolls.
inline constexpr int kMaxVisibleRows = 8;

struct Row {
  std::string id;
  std::string url;
  std::string title;  // as the device has it; "" when it has none (the row then shows the page's site)
  std::string vault_url;  // the address as the vault has it: what a request to archive the tab names (SPEC 6.14)
  bool operator==(const Row&) const = default;
};

struct Group {
  std::string device;
  std::string label;  // what the header says; unique among the groups of one result
  bool phone = false;
  // "last updated <date>": the device has been silent for kStaleAfterDays or more. `updated_at` is its newest change in milliseconds since the epoch (0 when not known).
  bool stale = false;
  int64_t updated_at = 0;
  std::vector<Row> rows;
  bool operator==(const Group&) const = default;
};

struct Section {
  std::vector<Group> groups;
  // The folders (names of Profile folders under the user data folder) whose window may show and act on this section: the local Profiles this computer linked to the Hub's Profile, when it
  // joined another computer's Hub. Empty = any Profile that has the id (the computer that hosts the Hub: it has no links). A Profile that only has the same prefs and Spaces, in a folder
  // that is not linked (a copy, a restore), shows nothing and opens nothing.
  std::set<std::string> folders;
  bool operator==(const Section&) const = default;
  size_t count() const {
    size_t total = 0;
    for (const Group& group : groups) total += group.rows.size();
    return total;
  }
};

// A Space of this computer: the Profile's `crescent.profile_id` and the Space's id in it.
using SpaceKey = std::pair<std::string, std::string>;
using Sections = std::map<SpaceKey, Section>;

inline bool IsPhonePlatform(std::string_view platform) { return platform == "ios" || platform == "android"; }

// The words the section says when a device wrote no label: a phone's own word, "Computer" for a desktop platform the protocol knows (macos, windows, linux), else "Another computer" (a
// platform that is not known). App text says "computer", never "Mac" or "device".
inline std::string PlatformWord(std::string_view platform) {
  if (platform == "ios") return "iPhone or iPad";
  if (platform == "android") return "Android phone";
  if (platform == "macos" || platform == "windows" || platform == "linux") return "Computer";
  return "Another computer";
}

// Text as a person is shown it: tabs, line breaks and other control characters become spaces, runs of spaces become one, the ends are trimmed, and it is cut at a character before
// `max_bytes`. "" when nothing is left.
inline std::string CleanText(std::string_view name, size_t max_bytes) {
  std::string out;
  bool space = false;
  for (const char c : name) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f) {
      space = !out.empty();
      continue;
    }
    if (c == ' ') {
      space = !out.empty();
      continue;
    }
    if (space) out += ' ';
    space = false;
    out += c;
  }
  if (out.size() > max_bytes) {
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;  // never in the middle of a character
    out.resize(cut);
    while (!out.empty() && out.back() == ' ') out.pop_back();
  }
  return out;
}

// A device's label: at most kMaxLabelBytes.
inline std::string CleanLabel(std::string_view name) { return CleanText(name, kMaxLabelBytes); }

// The header of one device: its own label, else the platform's word.
inline std::string LabelFor(std::string_view name, std::string_view platform) {
  std::string clean = CleanLabel(name);
  return clean.empty() ? PlatformWord(platform) : clean;
}

// The one address a row has: parsed once, a valid web page (http or https, with a host), without a user name or password, in the canonical spelling. "" when the address is anything else
// (a malformed one, another scheme, no host, a host with a character no host has such as a space, or one that is more than kMaxUrlBytes once spelled canonically: escaping a character outside ASCII makes it longer): such a row is never listed.
// Navigation, Pin, Copy Link, the icon lookup and the fallback title all use this and nothing else, and a canonical address is its own canonical address (a row is listed only when the
// same check, made on what is listed, passes: nothing is listed that a click or a menu would then refuse).
inline std::string CanonicalUrl(std::string_view url) {
  if (url.empty() || url.size() > kMaxUrlBytes) return std::string();
  const GURL parsed{url};
  // The host is looked at as the parser spelled it: a parser may let an escaped space or another character no host has through (IsPlainHost), and such an address is no row.
  if (!parsed.is_valid() || !parsed.SchemeIsHTTPOrHTTPS() || parsed.host().empty() || !IsPlainHost(parsed.host())) return std::string();
  std::string canonical = crescent::DisplaySpec(parsed);
  return canonical.size() > kMaxUrlBytes ? std::string() : canonical;
}

// Only a web page is offered (the publisher publishes nothing else, and a row that came any other way is not opened here). The one predicate: Build lists a row only when it holds for the
// canonical address, and the menu and the click ask it again of that same address.
inline bool IsOpenable(std::string_view url) { return !CanonicalUrl(url).empty(); }

// What a row says: the page's title, else its site (of the canonical address, so never a user name or password).
inline std::string RowTitle(std::string_view title, std::string_view url) {
  const std::string clean = CleanText(title, 2048);  // the protocol's limit for a title
  if (!clean.empty()) return clean;
  const GURL parsed(CanonicalUrl(url));
  if (!parsed.is_valid()) return std::string();
  return std::string(parsed.host()) + (parsed.port().empty() ? std::string() : ":" + std::string(parsed.port()));
}

// The row's name for a screen reader: "<title>, on <computer name>", with when it was last heard of for a device that has been silent. `date` is "" for one that has not.
inline std::string StaleNote(std::string_view date) { return "last updated " + std::string(date); }
inline std::string RowAccessibleName(std::string_view title, std::string_view label, std::string_view date = "") {
  return std::string(title) + ", on " + std::string(label) + (date.empty() ? std::string() : ", " + StaleNote(date));
}
// The words of the device icon at the row's end (owner decision 2026-12-23: the icon says which computer, where a heading over its rows did): "Open on <computer name>".
inline std::string DeviceTooltip(std::string_view label, std::string_view date = "") {
  return "Open on " + std::string(label) + (date.empty() ? std::string() : ", " + StaleNote(date));
}

// The section's header: "▸ On your other computers  3" while it is closed, "▾ ..." while it is open; the count is of the tabs in it.
// A label that names no device: the platform's word, for one that wrote no name of its own or an older version's default.
inline bool IsPlatformWord(std::string_view label) {
  for (const std::string_view platform : {"ios", "android", "macos", ""}) {
    if (label == PlatformWord(platform)) return true;
  }
  return false;
}
// What the header says: the device's name when the rows are all of one that has a name, else that they are of other computers.
inline std::string WhereText(const std::vector<Group>& groups) {
  if (groups.size() == 1 && !IsPlatformWord(groups.front().label)) return "On " + groups.front().label;
  return "On your other computers";
}
// The devices' names, for the pointer resting on the header.
inline std::string NamesText(const std::vector<Group>& groups) {
  std::string out;
  for (const Group& group : groups) out += (out.empty() ? "" : ", ") + group.label;
  return out;
}
// "1 tab", "2 tabs": with the word, so that the number is not read as part of a computer's name.
inline std::string CountText(size_t count) { return std::to_string(count) + (count == 1 ? " tab" : " tabs"); }
inline std::string HeaderText(bool open, std::string_view where) { return std::string(open ? "▾ " : "▸ ") + std::string(where); }
inline std::string SectionAccessibleName(bool open, std::string_view where, size_t count) {
  return std::string(where) + ", " + CountText(count) + ", " + (open ? "expanded" : "collapsed");
}

// How a device that has been silent is shown. `newest_at` 0 (the Hub shows no time) is shown as it is, never hidden.
enum class Silence { kActive, kStale, kHidden };
inline Silence SilenceOf(int64_t newest_at, int64_t now_ms) {
  if (newest_at <= 0) return Silence::kActive;
  const int64_t age = now_ms - newest_at;  // a time in the future (a clock that is off) is a negative age: not silent
  if (age >= kHiddenAfterDays * kDayMs) return Silence::kHidden;
  if (age >= kStaleAfterDays * kDayMs) return Silence::kStale;
  return Silence::kActive;
}

// The headers of the devices shown, each unique. A device's own label is used as it is when no other shown device has the same one; devices that share a label are numbered "<label> (1)",
// "<label> (2)" in order of device id, skipping any heading a device already has literally (two "Studio" and one "Studio (1)" become "Studio (2)", "Studio (3)" and "Studio (1)"): no two
// headings are the same. `devices` is (device id, label) and is ordered by id by the map.
inline std::map<std::string, std::string> UniqueLabels(const std::map<std::string, std::string>& devices) {
  std::map<std::string, int> uses;
  for (const auto& [device, label] : devices) ++uses[label];
  std::set<std::string> taken;  // the literal labels that stand as they are come first
  for (const auto& [label, count] : uses) {
    if (count == 1) taken.insert(label);
  }
  std::map<std::string, std::string> out;
  std::map<std::string, int> next;  // label -> the last number given
  for (const auto& [device, label] : devices) {
    if (uses[label] == 1) {
      out[device] = label;
      continue;
    }
    std::string candidate;
    do {
      candidate = label + " (" + std::to_string(++next[label]) + ")";
    } while (taken.count(candidate));
    taken.insert(candidate);
    out[device] = candidate;
  }
  return out;
}

// Whether the window whose Profile lives in `folder` may show and act on `section`: any when the section names no folder (the computer that hosts the Hub), else only a folder it names (a
// joined computer's linked Profile). The same rule for what is drawn and for what a click or a menu then does.
inline bool FolderMayShow(const Section& section, std::string_view folder) { return section.folders.empty() || section.folders.count(std::string(folder)) > 0; }

// A read of the Hub belongs to the pairing it was asked under: when the active pairing has closed since (any path: the generation is bumped each time), its rows are not installed. Pure, so a
// closed pairing's late reply is refused the same way everywhere.
inline bool ReadIsCurrent(uint64_t asked_under, uint64_t current) { return asked_under == current; }

// What a completed read of the Hub does to the sidebar's rows, for the pairing that is open. The membership of EVERY such read is applied, whether or not the tree it came with can be: a read
// whose tree could not be read, one that arrives while a Space is being moved (its rows would be projected through ids that are changing), and a follow-up read of a multi-pass apply (which
// does not read the tabs again) all still say who the active members are, and a membership that could not be read (nullopt) hides the rows. A read of a pairing that has closed since is not
// applied at all.
enum class FeedUpdate { kNothing, kMembersOnly, kRowsAndMembers };
inline FeedUpdate FeedUpdateOf(bool pairing_is_current, bool tree_read, bool rows_may_change) {
  if (!pairing_is_current) return FeedUpdate::kNothing;
  return tree_read && rows_may_change ? FeedUpdate::kRowsAndMembers : FeedUpdate::kMembersOnly;
}

// A pull that ends short (the Hub's journal has an entry the replica cannot read, or the Hub stopped answering part way) may still have applied a revocation before the entry it stopped at, and
// the replica's status (the members of its verified chain) says so whether or not the pull was complete. The membership is therefore read after every pull that did not find this computer
// removed (a removed computer shows nothing of the others at all), and applied (FeedUpdateOf: members only) before the round is let go of: a revoked computer's rows must not stay shown, or
// be opened, because the same pull could not finish.
inline bool MembersReadAfterPull(bool this_computer_removed) { return !this_computer_removed; }

// What a change of what the section should show (a read, a revocation, the window's Space) does to a section whose row menu is open. A menu belongs to a row, and a row that is removed under
// its open menu would leave the menu a dead owner, so the rows stay until the menu has gone; but the TITLES of rows that are no longer to be shown (a revoked computer's, a closed pairing's)
// must not stay on screen behind it: the section is hidden at once and the menu dismissed, and it is built again after the menu's own callback has returned. `differs`: what the section would
// show now is not what it shows (or it is hidden and would show something, or it shows something and would be hidden).
enum class MenuRefresh { kNothing, kRedraw, kHideAndDismissMenu };
inline MenuRefresh RefreshOf(bool menu_open, bool differs) {
  if (!differs) return MenuRefresh::kNothing;
  return menu_open ? MenuRefresh::kHideAndDismissMenu : MenuRefresh::kRedraw;
}

// What each local Space shows. `members` are the ids of the devices the Hub says are active members other than this computer: a device that is not among them is hidden. nullopt (the
// membership could not be read) hides every device: rows are shown only for a device that is known to belong. `ids` maps a Hub Space to this computer's own Space; a Space it does not
// know (a phone made it and it has not been brought in yet) shows nothing. `links`, when given, are the Hub Profiles this computer has linked, each with the local Profile folders linked to it:
// a Space of any other Hub Profile shows nothing, and the section is for those folders only (Section::folders). A joined computer shows rows only in a Profile it linked; null = every Profile
// that has a mapping, with no folder asked for (the Hub computer's). A Space with nothing to show has no entry, so it has no section. Each row's address is the canonical one (CanonicalUrl),
// and one that has none is not listed.
inline Sections Build(const std::vector<crescent::sync::OtherSpaceTabs>& other, const crescent::phone_sync::NodeIds& ids, const std::optional<std::set<std::string>>& members, int64_t now_ms,
                      const LinkedFolders* links = nullptr) {
  Sections out;
  if (!members) return out;
  const auto rows_of = [](const crescent::sync::OtherDevice& device) {
    std::vector<Row> rows;
    for (const crescent::sync::OtherTab& tab : device.tabs) {
      std::string url = CanonicalUrl(tab.url);
      if (!url.empty() && IsOpenable(url)) rows.push_back({tab.id, std::move(url), tab.title, tab.url});
    }
    return rows;
  };
  const auto shown = [&](const crescent::sync::OtherSpaceTabs& space) {
    if (!links) return true;
    const auto found = links->find(space.profile);
    return found != links->end() && !found->second.empty();  // (a link with no folder is no link)
  };
  // A device's label is the same in every Space: two devices that wrote the same one are told apart by a number, in order of device id, over everything that is shown.
  std::map<std::string, std::string> labels;  // device -> its own label
  std::map<std::string, bool> phone;
  for (const crescent::sync::OtherSpaceTabs& space : other) {
    if (!shown(space)) continue;
    for (const crescent::sync::OtherDevice& device : space.devices) {
      if (!members->count(device.device) || SilenceOf(device.newest_at, now_ms) == Silence::kHidden) continue;
      if (rows_of(device).empty()) continue;
      labels.emplace(device.device, LabelFor(device.name, device.platform));
      phone.emplace(device.device, IsPhonePlatform(device.platform));
    }
  }
  const std::map<std::string, std::string> unique = UniqueLabels(labels);
  for (const crescent::sync::OtherSpaceTabs& space : other) {
    if (!shown(space)) continue;
    const std::optional<std::string> raw = ids.RawId(space.profile, space.space);
    if (!raw) continue;
    Section section;
    if (links) section.folders = links->at(space.profile);
    for (const crescent::sync::OtherDevice& device : space.devices) {
      const auto known = unique.find(device.device);
      if (known == unique.end()) continue;
      Group group;
      group.device = device.device;
      group.label = known->second;
      group.phone = phone[device.device];
      group.updated_at = device.newest_at;
      group.stale = SilenceOf(device.newest_at, now_ms) == Silence::kStale;
      group.rows = rows_of(device);
      if (!group.rows.empty()) section.groups.push_back(std::move(group));
    }
    if (section.groups.empty()) continue;
    // Computers first, then phones; by label inside each (the order does not change when a tab does).
    std::stable_sort(section.groups.begin(), section.groups.end(), [](const Group& a, const Group& b) {
      if (a.phone != b.phone) return !a.phone;
      return a.label != b.label ? a.label < b.label : a.device < b.device;
    });
    out[{space.profile, *raw}] = std::move(section);
  }
  return out;
}

// When Build's answer next changes by the passing of time alone: the nearest moment, after `now_ms`, when a device that can be shown turns "last updated" (14 days after its newest change) or
// is hidden (90 days). The time as milliseconds since the epoch; nullopt when no device has such a moment ahead (nothing is shown, or every device is hidden already, or has no time). A host
// that keeps the last verified rows sets a timer on a clock that runs through sleep for this moment (a computer that wakes late runs it at once), so that an idle computer's rows still age.
inline std::optional<int64_t> NextAgeChange(const std::vector<crescent::sync::OtherSpaceTabs>& other, const std::optional<std::set<std::string>>& members, int64_t now_ms) {
  if (!members) return std::nullopt;
  std::optional<int64_t> next;
  for (const crescent::sync::OtherSpaceTabs& space : other) {
    for (const crescent::sync::OtherDevice& device : space.devices) {
      if (!members->count(device.device) || device.newest_at <= 0) continue;
      for (const int64_t days : {kStaleAfterDays, kHiddenAfterDays}) {
        const int64_t at = device.newest_at + days * kDayMs;
        if (at > now_ms && (!next || at < *next)) next = at;
      }
    }
  }
  return next;
}

}  // namespace crescent::other_computers

#endif  // CRESCENT_OTHER_COMPUTERS_POLICY_H_
