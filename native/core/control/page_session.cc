// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/page_session.h"

#include <algorithm>

namespace crescent::control {

namespace {

bool IsLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
// The form "t<digits>", whatever the digits.
bool LooksLikeTabId(std::string_view text) { return text.size() > 1 && text.front() == 't' && std::all_of(text.begin() + 1, text.end(), IsDigit); }

constexpr std::string_view kIsolated = "/isolated-";

}  // namespace

bool IsIsolatedPlace(std::string_view place) { return place.find(kIsolated) != std::string_view::npos; }

std::string OwnerOf(std::string_view place) { return std::string(place.substr(0, place.find(kIsolated))); }

bool IsSessionName(std::string_view name) {
  if (name.empty() || name.size() > kMaxSessionName) return false;
  return std::all_of(name.begin(), name.end(), [](char c) { return IsLetter(c) || IsDigit(c) || c == '.' || c == '-' || c == '_'; });
}

bool IsTabLabel(std::string_view label) {
  if (label.empty() || label.size() > kMaxTabLabel || !IsLetter(label.front()) || LooksLikeTabId(label)) return false;
  return std::all_of(label.begin(), label.end(), [](char c) { return IsLetter(c) || IsDigit(c) || c == '-' || c == '_'; });
}

std::optional<uint64_t> ParseTabNumber(std::string_view text) {
  // Eighteen digits fit a uint64_t with room to spare.
  if (!LooksLikeTabId(text) || text[1] == '0' || text.size() > 19) return std::nullopt;
  uint64_t number = 0;
  for (const char c : text.substr(1)) number = number * 10 + static_cast<uint64_t>(c - '0');
  return number;
}

std::string TabIdOf(uint64_t number) { return "t" + std::to_string(number); }

PageSession::PageSession() = default;
PageSession::PageSession(const PageSession&) = default;
PageSession& PageSession::operator=(const PageSession&) = default;
PageSession::PageSession(PageSession&&) = default;
PageSession& PageSession::operator=(PageSession&&) = default;
PageSession::~PageSession() = default;

const SessionTab* PageSession::Find(std::string_view word) const {
  const std::optional<uint64_t> number = ParseTabNumber(word);
  for (const SessionTab& tab : tabs) {
    if (number ? tab.number == *number : !word.empty() && tab.label == word) return &tab;
  }
  return nullptr;
}

const SessionTab* PageSession::ByLive(std::string_view live) const {
  for (const SessionTab& tab : tabs) {
    if (tab.live == live) return &tab;
  }
  return nullptr;
}

const SessionTab* PageSession::ByIdentity(std::string_view identity) const {
  for (const SessionTab& tab : tabs) {
    if (tab.identity == identity) return &tab;
  }
  return nullptr;
}

PageSessions::PageSessions() = default;
PageSessions::~PageSessions() = default;

PageSession* PageSessions::Find(std::string_view profile_dir, std::string_view name) {
  const auto found = sessions_.find(Key(profile_dir, name));
  return found == sessions_.end() ? nullptr : &found->second;
}

const PageSession* PageSessions::Find(std::string_view profile_dir, std::string_view name) const {
  const auto found = sessions_.find(Key(profile_dir, name));
  return found == sessions_.end() ? nullptr : &found->second;
}

size_t PageSessions::CountOf(std::string_view profile_dir) const {
  const std::string owner = OwnerOf(profile_dir);
  return static_cast<size_t>(std::ranges::count_if(sessions_, [&owner](const auto& item) { return OwnerOf(item.first.first) == owner; }));
}

std::string PageSessions::IsolatedPlaceOf(const std::string& owner, const std::string& name) const {
  for (const auto& [key, session] : sessions_) {
    if (key.second == name && session.isolated() && OwnerOf(key.first) == owner) return key.first;
  }
  return std::string();
}

bool PageSessions::IsThrowaway(const std::string& owner, const std::string& name) const {
  const auto is = [&](std::string_view of, const std::string& called) { return called == name && (owner.empty() || of == owner); };
  return std::ranges::any_of(sessions_, [&is](const auto& item) { return item.second.isolated() && is(OwnerOf(item.first.first), item.first.second); }) ||
         std::ranges::any_of(ended_, [&is](const Key& ended) { return is(ended.first, ended.second); });
}

PageSession* PageSessions::InPlace(std::string_view place) {
  if (!IsIsolatedPlace(place)) return nullptr;
  for (auto& [key, session] : sessions_) {
    if (key.first == place) return &session;
  }
  return nullptr;
}

std::string PageSessions::NextIsolatedPlace(const std::string& owner) const {
  return OwnerOf(owner) + std::string(kIsolated) + std::to_string(last_place_ + 1);
}

std::vector<std::string> PageSessions::IsolatedPlaces() const {
  std::vector<std::string> places;
  for (const auto& [key, session] : sessions_) {
    if (session.isolated()) places.push_back(key.first);
  }
  return places;
}

void PageSessions::Ended(const PageSession& session) {
  if (session.isolated()) ended_.insert(Key(OwnerOf(session.profile_dir), session.name));
}

const PageSession* PageSessions::HolderOf(std::string_view live) const {
  for (const auto& [key, session] : sessions_) {
    if (session.ByLive(live)) return &session;
  }
  return nullptr;
}

const PageSession* PageSessions::ByHolder(std::string_view holder) const {
  for (const auto& [key, session] : sessions_) {
    if (session.holder() == holder) return &session;
  }
  return nullptr;
}

PageSession* PageSessions::Start(const std::string& profile_dir, const std::string& name, const std::string& key, int64_t now_ms) {
  if (PageSession* found = Find(profile_dir, name)) return found;
  if (CountOf(profile_dir) >= kMaxSessionsPerProfile) return nullptr;
  if (IsIsolatedPlace(profile_dir)) {
    // One session to a place, and a place once.
    if (profile_dir != NextIsolatedPlace(profile_dir)) return nullptr;
    ++last_place_;
    ended_.erase(Key(OwnerOf(profile_dir), name));
  }
  PageSession& session = sessions_[Key(profile_dir, name)];
  session.profile_dir = profile_dir;
  session.name = name;
  session.serial = ++last_serial_;
  session.key = key;
  session.used_ms = now_ms;
  return &session;
}

uint64_t PageSessions::Add(PageSession& session, const std::string& live, const std::string& identity, const std::string& label, bool opened) {
  if (live.empty() || HolderOf(live)) return 0;
  const uint64_t number = session.next++;
  SessionTab tab;
  tab.number = number;
  tab.live = live;
  tab.identity = identity;
  tab.label = label;
  tab.opened = opened;
  session.tabs.push_back(std::move(tab));
  session.ending = false;
  if (!session.Active()) session.active = live;
  return number;
}

bool PageSessions::MayAddOpened(std::string_view from) const {
  const PageSession* const session = HolderOf(from);
  return session && !session->isolated() && !session->ending && session->tabs.size() < kMaxTabsToJoin;
}

uint64_t PageSessions::AddOpened(std::string_view from, const std::string& live, const std::string& identity) {
  if (!MayAddOpened(from)) return 0;
  const PageSession* const holder = HolderOf(from);
  PageSession* const session = Find(holder->profile_dir, holder->name);
  return session ? Add(*session, live, identity, std::string(), /*opened=*/true) : 0;
}

bool PageSessions::Activate(PageSession& session, std::string_view live) {
  if (!session.ByLive(live)) return false;
  session.active = std::string(live);
  return true;
}

bool PageSessions::Remove(std::string_view live, LetGo why) {
  for (auto& [key, session] : sessions_) {
    if (const SessionTab* tab = session.ByLive(live); tab && why != LetGo::kClosed) session.let_go.emplace(tab->number, why);
    if (std::erase_if(session.tabs, [live](const SessionTab& tab) { return tab.live == live; }) == 0) continue;
    if (session.active == live) session.active = session.tabs.empty() ? std::string() : session.tabs.back().live;
    return true;
  }
  return false;
}

std::string PageSessions::Release(std::string_view live, LetGo why) {
  const PageSession* const holder = HolderOf(live);
  if (!holder) return std::string();
  const Key key(holder->profile_dir, holder->name);
  Remove(live, why);
  const PageSession& session = sessions_.at(key);
  return (session.ending || session.isolated()) && session.tabs.empty() ? End(key.first, key.second) : std::string();
}

std::string PageSessions::End(std::string_view profile_dir, std::string_view name) {
  const auto found = sessions_.find(Key(profile_dir, name));
  if (found == sessions_.end()) return std::string();
  std::string holder = found->second.holder();
  Ended(found->second);
  sessions_.erase(found);
  return holder;
}

std::vector<std::string> PageSessions::Expire(int64_t now_ms) {
  std::vector<std::string> ended;
  std::erase_if(sessions_, [&](const auto& item) {
    if (now_ms - item.second.used_ms < kSessionIdleMs) return false;
    Ended(item.second);
    ended.push_back(item.second.holder());
    return true;
  });
  return ended;
}

std::vector<std::string> PageSessions::EndAll() {
  std::vector<std::string> ended;
  for (const auto& [key, session] : sessions_) {
    ended.push_back(session.holder());
    Ended(session);
  }
  sessions_.clear();
  return ended;
}

std::vector<std::string> PageSessions::Prune(std::string_view profile_dir, const std::map<std::string, std::string>& present) {
  for (auto& [key, session] : sessions_) {
    if (key.first != profile_dir) continue;
    std::erase_if(session.tabs, [&present](const SessionTab& tab) { return !present.contains(tab.live); });
    for (SessionTab& tab : session.tabs) tab.identity = present.at(tab.live);
    if (!session.active.empty() && !session.Active()) session.active = session.tabs.empty() ? std::string() : session.tabs.back().live;
  }
  std::vector<std::string> ended;
  std::erase_if(sessions_, [&](const auto& item) {
    if (item.first.first != profile_dir || !(item.second.ending || item.second.isolated()) || !item.second.tabs.empty()) return false;
    Ended(item.second);
    ended.push_back(item.second.holder());
    return true;
  });
  return ended;
}

SessionTab* PageSessions::TabOf(std::string_view live) {
  for (auto& [key, session] : sessions_) {
    for (SessionTab& tab : session.tabs) {
      if (tab.live == live) return &tab;
    }
  }
  return nullptr;
}

const SessionTab* PageSessions::TabOf(std::string_view live) const {
  const PageSession* const holder = HolderOf(live);
  return holder ? holder->ByLive(live) : nullptr;
}

bool PageSessions::DropRefs(std::string_view live) {
  SessionTab* const tab = TabOf(live);
  if (!tab) return false;
  tab->refs.clear();
  ++tab->document;
  return true;
}

bool PageSessions::Holds(std::string_view live, uint64_t session, uint64_t document) const {
  const PageSession* const holder = HolderOf(live);
  const SessionTab* const tab = TabOf(live);
  return holder && tab && holder->serial == session && tab->document == document;
}

std::vector<HeldTab> PageSessions::Controlled() const {
  std::vector<HeldTab> held;
  for (const auto& [key, session] : sessions_) {
    for (const SessionTab& tab : session.tabs) held.push_back({key.first, tab.live});
  }
  return held;
}

}  // namespace crescent::control
