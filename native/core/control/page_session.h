// Copyright 2026 Crescent Authors. MIT License.
// Page sessions as plain state (docs/plans/v0.2/cli-and-agents.md, section 4.2): a session is named within one Profile, holds the tabs it opened or was handed,
// gives each an id t1, t2, … from a counter that never goes back, and ends on `close`, after an hour without a call, or with the browser. A tab is held by at
// most one session. Nothing here is stored. No clock: the caller passes the time.
//
// A session holds a live tab, not an archive id: the id the browser gives a tab for as long as it exists, never used again, kept when the tab moves between
// windows or is unloaded. A tab that closes is gone; one restored later is another tab. The copies of a pin are separate tabs.
//
// C++20, standard library only. Nothing here throws.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/control/snapshot_text.h"

namespace crescent::control {

// Sessions of one Profile at once.
inline constexpr size_t kMaxSessionsPerProfile = 4;
// A page that a script's act opened joins its session while the session has fewer tabs than this (AddOpened), so that a page that opens another one each time it
// is pressed does not fill the window with a script's tabs. What a script opens itself (`open`, `tab new`) is not counted against it.
inline constexpr size_t kMaxTabsToJoin = 20;
// A session that had no call for this long ends.
inline constexpr int64_t kSessionIdleMs = int64_t{60} * 60 * 1000;
inline constexpr size_t kMaxSessionName = 64;
inline constexpr size_t kMaxTabLabel = 64;

// 1 to 64 ASCII letters, digits, ".", "-" and "_": what --session takes.
bool IsSessionName(std::string_view name);
// Starts with a letter; letters, digits, "-" and "_" (ASCII); never the form of a tab id, "t<N>".
bool IsTabLabel(std::string_view label);
// The number of "t<N>", N from 1 with no leading zero. Nothing for any other word.
std::optional<uint64_t> ParseTabNumber(std::string_view text);
std::string TabIdOf(uint64_t number);

// ---- Throwaway sessions (section 4.3) ----
//
// A session started with `--isolated` has a browser context of its own. Everything of it (its tabs, its windows, its pages) is named by its place, which stands
// where a Profile's directory does: "Default/isolated-3". A directory's name has no "/", so no Profile, and no `--profile`, is ever called that. A session's
// place never changes, and a tab cannot go from one place to another, so what is found in a place is of that throwaway context and of nothing else.
bool IsIsolatedPlace(std::string_view place);
// The directory of the Profile a place belongs to; of any other word, the word.
std::string OwnerOf(std::string_view place);

struct SessionTab {
  uint64_t number = 0;
  std::string live;      // the live tab's id (TabFacts::live)
  std::string identity;  // its archive id, which the actions take and which other copies of a pin share
  std::string label;     // may be empty
  bool opened = false;   // the session opened it; else the person handed it over
  // The refs of the tab's last snapshot (docs/plans/v0.2/cli-and-agents.md, section 4.2). They end, all of them, with the document: a new one in the tab's main
  // frame, a navigation that brings back a cached one included (DropRefs). A new snapshot replaces them. Their numbers are never given twice in the run of the
  // browser, to this tab or any other (PageSessions::next_ref), so a ref of another tab or session is not in this tab's list.
  std::vector<SnapshotRef> refs;
  // Which document the tab has, as far as refs go: it changes whenever they end. A read that began under one does not keep its refs under another.
  uint64_t document = 1;
};

// Why a session let go of a tab, which a later call that names it by its number is told.
enum class LetGo {
  kClosed,     // it closed
  kTakenBack,  // the person took it back (Stop)
  kStayed,     // it did not close: it is in a split view, pinned or asking, or the session is ending without closing it
};

struct PageSession {
  PageSession();
  PageSession(const PageSession&);
  PageSession& operator=(const PageSession&);
  PageSession(PageSession&&);
  PageSession& operator=(PageSession&&);
  ~PageSession();

  std::string profile_dir;  // or its place, for a throwaway session
  std::string name;
  uint64_t serial = 0;  // never used again in this launch: what a grant for this session is held by
  std::string key;      // the secret the browser made for it
  std::vector<SessionTab> tabs;
  uint64_t next = 1;    // the next tab's number; never goes back
  std::string active;   // the live id of the active tab; empty with none
  int64_t used_ms = 0;  // of the last call
  bool ending = false;  // `close` was asked: it ends once it has no tab left
  std::map<uint64_t, LetGo> let_go;  // by number, those it let go of that did not close

  // What a grant of this session is held by (grants.h).
  std::string holder() const { return "session:" + std::to_string(serial); }
  // By "t<N>" or label; null when the session has no such tab.
  const SessionTab* Find(std::string_view word) const;
  const SessionTab* ByLive(std::string_view live) const;
  // A tab of the session with this archive id.
  const SessionTab* ByIdentity(std::string_view identity) const;
  const SessionTab* Active() const { return ByLive(active); }
  bool isolated() const { return IsIsolatedPlace(profile_dir); }
};

// A tab a script holds.
struct HeldTab {
  std::string profile_dir;
  std::string live;
};

class PageSessions {
 public:
  PageSessions();
  PageSessions(const PageSessions&) = delete;
  PageSessions& operator=(const PageSessions&) = delete;
  ~PageSessions();

  PageSession* Find(std::string_view profile_dir, std::string_view name);
  const PageSession* Find(std::string_view profile_dir, std::string_view name) const;
  // The place of the throwaway session of this name that the Profile has, or empty.
  std::string IsolatedPlaceOf(const std::string& owner, const std::string& name) const;
  // The throwaway session in this place, or null: a place holds one.
  PageSession* InPlace(std::string_view place);
  // Where the Profile's next throwaway session will be. It is that place until a session has started there, and never again after.
  std::string NextIsolatedPlace(const std::string& owner) const;
  // Every place a throwaway session is in now.
  std::vector<std::string> IsolatedPlaces() const;
  // Whether a throwaway session of this name ended by something else than `close`: its script may not know, and would go on in the person's own Profile.
  // Until `close` (Forget) or another throwaway session of that name.
  bool EndedIsolated(const std::string& owner, const std::string& name) const { return ended_.contains(Key(owner, name)); }
  // Whether the name is of a throwaway session of the Profile's, one that goes on or one that ended so. Without an owner, of any Profile's.
  bool IsThrowaway(const std::string& owner, const std::string& name) const;
  bool Forget(const std::string& owner, const std::string& name) { return ended_.erase(Key(owner, name)) > 0; }
  // How many sessions this Profile has, throwaway ones included.
  size_t CountOf(std::string_view profile_dir) const;
  // The session that holds this tab, or null.
  const PageSession* HolderOf(std::string_view live) const;
  // The session with this PageSession::holder(), or null.
  const PageSession* ByHolder(std::string_view holder) const;
  // The session of this Profile and name, started when there is none. Null when the Profile has kMaxSessionsPerProfile others.
  PageSession* Start(const std::string& profile_dir, const std::string& name, const std::string& key, int64_t now_ms);
  // The new tab's number; it is the active one when the session had none. 0 when a session holds the tab already.
  uint64_t Add(PageSession& session, const std::string& live, const std::string& identity, const std::string& label, bool opened);
  // Whether a page that a script's act opened from this tab may join the session that holds it: one of a Profile that goes on, with fewer than kMaxTabsToJoin
  // tabs. Not a throwaway one, whose tabs are found by their place.
  bool MayAddOpened(std::string_view from) const;
  // Adds that page's tab as one the session opened itself, and leaves the active tab as it is. Its number, or 0 when it did not join.
  uint64_t AddOpened(std::string_view from, const std::string& live, const std::string& identity);
  // False when the session does not hold it.
  bool Activate(PageSession& session, std::string_view live);
  // Takes the tab out of the session that holds it. The active tab is then the newest left.
  bool Remove(std::string_view live, LetGo why = LetGo::kClosed);
  // Remove, for a tab that was closed: a session that `close` was asked for ends with its last tab, and so does a throwaway one, always. The holder of one that ended, else empty.
  std::string Release(std::string_view live, LetGo why);
  // Ends the session. The holder of its grants, or empty when there was none.
  std::string End(std::string_view profile_dir, std::string_view name);
  // Ends every session with no call for kSessionIdleMs. Their holders.
  std::vector<std::string> Expire(int64_t now_ms);
  // Ends every session. Their holders.
  std::vector<std::string> EndAll();
  // `present` is every tab of the Profile there is now, live id to archive id. Drops the others from its sessions: they were closed. The holders of the sessions
  // that ended with their last tab.
  std::vector<std::string> Prune(std::string_view profile_dir, const std::map<std::string, std::string>& present);

  size_t size() const { return sessions_.size(); }
  // Every tab any session holds: the ones a script is using.
  std::vector<HeldTab> Controlled() const;
  // The tab a session holds with this live id, or null.
  SessionTab* TabOf(std::string_view live);
  const SessionTab* TabOf(std::string_view live) const;
  // The tab has a new document: its refs end. False when no session holds it.
  bool DropRefs(std::string_view live);
  // The number of the next ref any snapshot gives. One count for the whole run of the browser: no number is given twice, to any tab of any session.
  uint64_t next_ref() const { return next_ref_; }
  void SkipRefs(uint64_t count) { next_ref_ += count; }
  // Whether this session still holds the tab, and the tab still has this document.
  bool Holds(std::string_view live, uint64_t session, uint64_t document) const;

 private:
  using Key = std::pair<std::string, std::string>;  // Profile directory or place, name
  // Notes a throwaway session that is about to go.
  void Ended(const PageSession& session);
  std::map<Key, PageSession> sessions_;
  std::set<Key> ended_;  // by the owner's directory
  uint64_t last_place_ = 0;
  uint64_t last_serial_ = 0;
  uint64_t next_ref_ = 1;
};

}  // namespace crescent::control
