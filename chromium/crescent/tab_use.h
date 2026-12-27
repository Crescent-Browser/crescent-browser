// Copyright 2026 Crescent Authors. MIT License.
// When each tab was last used, for requests from another computer to archive it (crescent/archive_elsewhere.h): a request is about the page as it was when the person asked, so an old one never
// closes a page that was used since. "Used" is viewed, in front of somebody at this computer, pressed in, or taken back out of the Archive; a page that comes back with its window is not in use,
// and waking the computer is not a use (tab_use_policy.h). The times are kept in Local State for as long as a request lives, while this computer has a library, by the tabs' own ids: no address and no title. UI thread only.
#ifndef CRESCENT_TAB_USE_H_
#define CRESCENT_TAB_USE_H_

#include <stdint.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/no_destructor.h"
#include "base/time/time.h"
#include "base/values.h"

namespace content { class WebContents; }
namespace tabs { class TabInterface; }

namespace crescent {

class TabUse {
 public:
  static TabUse& Get();

  // Whether the times are followed (they are only while this computer archives a tab when asked). Off forgets them, here and on the disk.
  void Follow(bool on);
  // Whether they are, or were when the browser quit.
  bool Following() const;
  // Looks at the windows as they are now; cheap (one page per window), asked every few seconds.
  void Note();
  void NoteNow(content::WebContents* contents);

  // The last use that is known of. What was used before the times were followed is not known: then when that began.
  int64_t LastUse(tabs::TabInterface* tab) const;
  bool InUse(tabs::TabInterface* tab);

 private:
  friend class base::NoDestructor<TabUse>;
  class FrontPage;
  TabUse();
  ~TabUse();
  void Save();

  bool following_ = false;
  int64_t since_ = 0;                  // the times are known from here on
  std::map<std::string, int64_t> last_;
  std::vector<std::unique_ptr<FrontPage>> front_;  // the pages in front, for a press in them
  bool usable_ = true;                 // the screen was on and unlocked at the last look
  int64_t usable_since_ = 0, noted_ = 0;
  bool changed_ = false;
  base::TimeTicks saved_;
  base::CallbackListSubscription on_quit_;
};

// A tab came back that was closed (out of the Archive, or by Reopen Closed Tab): the person wants it (patch 0004, browser_tabrestore.cc).
void NoteTabTakenBack(content::WebContents* contents);

}  // namespace crescent

#endif  // CRESCENT_TAB_USE_H_
