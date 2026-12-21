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
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crescent::control {

// Sessions of one Profile at once.
inline constexpr size_t kMaxSessionsPerProfile = 4;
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

struct SessionTab {
  uint64_t number = 0;
  std::string live;      // the live tab's id (TabFacts::live)
  std::string identity;  // its archive id, which the actions take and which other copies of a pin share
  std::string label;     // may be empty
  bool opened = false;   // the session opened it; else the person handed it over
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

  std::string profile_dir;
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
  // How many sessions this Profile has.
  size_t CountOf(std::string_view profile_dir) const;
  // The session that holds this tab, or null.
  const PageSession* HolderOf(std::string_view live) const;
  // The session of this Profile and name, started when there is none. Null when the Profile has kMaxSessionsPerProfile others.
  PageSession* Start(const std::string& profile_dir, const std::string& name, const std::string& key, int64_t now_ms);
  // The new tab's number; it is the active one when the session had none. 0 when a session holds the tab already.
  uint64_t Add(PageSession& session, const std::string& live, const std::string& identity, const std::string& label, bool opened);
  // False when the session does not hold it.
  bool Activate(PageSession& session, std::string_view live);
  // Takes the tab out of the session that holds it. The active tab is then the newest left.
  bool Remove(std::string_view live, LetGo why = LetGo::kClosed);
  // Remove, for a tab that was closed: a session that `close` was asked for ends with its last tab. The holder of one that ended, else empty.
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

 private:
  using Key = std::pair<std::string, std::string>;  // Profile directory, name
  std::map<Key, PageSession> sessions_;
  uint64_t last_serial_ = 0;
};

}  // namespace crescent::control
