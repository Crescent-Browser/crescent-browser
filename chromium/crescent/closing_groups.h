// Copyright 2026 Crescent Authors. MIT License.
// What the browser notes of a saved tab group while its close is under way (crescent/archive_views.cc NoteSavedGroupClosing, KeepStoppedGroup): which saved tab each of its tabs was, in case
// a page asks to stay and the group is taken up again. A note is for one close, so it ends with it: taken up when the close stops, forgotten when the group closes for good or is removed.
// Pure; tested in closing_groups_smoke.
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <utility>

#include "url/gurl.h"

namespace crescent {

// The address a tab that stays when its saved group's close stops, and has no saved tab of its own, is saved at: the page's own, as upstream's
// CreateSavedTabGroupTabFromWebContents saves a tab (a page with no address, the new tab page). An address saved groups cannot sync (a file, an extension's page) is kept here all the
// same and made an unsupported one only when sent; the group is not given another address for the tab, which reconnecting would then take the tab to.
inline GURL StayingTabAddress(const GURL& visible, const GURL& new_tab_page) { return visible.is_empty() ? new_tab_page : visible; }

template <typename Group, typename Note>
class ClosingGroups {
 public:
  // The close of `group` begins: what it was is kept (an earlier note of the same group is replaced).
  void Begin(const Group& group, Note note) { notes_.insert_or_assign(group, std::move(note)); }
  // The close stopped: the note, once; nothing for a group not being closed.
  std::optional<Note> Stopped(const Group& group) {
    const auto found = notes_.find(group);
    if (found == notes_.end()) return std::nullopt;
    Note note = std::move(found->second);
    notes_.erase(found);
    return note;
  }
  // The group closed for good, or was removed from its window: its note has no more use.
  void Gone(const Group& group) { notes_.erase(group); }
  size_t size() const { return notes_.size(); }

 private:
  std::map<Group, Note> notes_;
};

}  // namespace crescent
