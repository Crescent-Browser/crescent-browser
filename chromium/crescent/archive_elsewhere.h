// Copyright 2026 Crescent Authors. MIT License.
// A tab that is open on another computer, archived from here (SPEC 6.14, docs/plans/all-profiles-sync.md step 8). A person asks; the computer that has the tab archives it, or says why not.
// The rules are native/core/sync/archive_request.h; this is the browser's part on both sides: it asks the vault, looks for the tab a request names among the windows, closes it into the
// Archive, tells the person the answer, and says what each row of "On your other computers" offers. UI thread only.
#ifndef CRESCENT_ARCHIVE_ELSEWHERE_H_
#define CRESCENT_ARCHIVE_ELSEWHERE_H_

#include <stdint.h>

#include <string>

#include "base/callback_list.h"
#include "base/feature_list.h"
#include "base/functional/callback_forward.h"

namespace crescent {

// On in test builds and off in the ones people get, until it has been tried on two computers. To turn it on for everyone, make it enabled by default in archive_elsewhere.cc; for one start:
// --enable-features=CrescentArchiveElsewhere (or --disable-features=).
BASE_DECLARE_FEATURE(kArchiveElsewhere);

// From the first window on (a no-op after the first call).
void StartArchiveElsewhere();
// A round of sync is over (the Hub computer's or a joined one's): the vault may hold a request for this computer, or an answer to one of its own.
void ArchiveElsewhereRoundApplied();

// What a row of another computer's tab offers now.
struct ArchiveElsewhereRow {
  enum class State { kPlain, kMayAsk, kWaiting };
  State state = State::kPlain;
  // The row's second line: how a request stands, or what its computer answered (why the page was kept, for a day; that it was archived, until the row goes). "" for none.
  std::string note;
  bool operator==(const ArchiveElsewhereRow&) const = default;
};
// `name`: what the row's computer is called here. `silent`: it is shown as not heard of for a while. `heard`: when it last changed something in the library.
ArchiveElsewhereRow ArchiveElsewhereRowOf(const std::string& device, const std::string& name, const std::string& tab, bool silent, int64_t heard);
base::CallbackListSubscription SubscribeArchiveElsewhere(base::RepeatingClosure changed);

// The person said yes: `url` is the page's address as the vault has it, `name` what its computer is called here, and `folder` and `space` where the row was (the page is listed in that Archive too).
struct ArchiveElsewhereAsk {
  std::string device, tab, url, title, name, folder, space;
};
void AskArchiveElsewhere(const ArchiveElsewhereAsk& ask);
// Takes back what waits for `tab`.
void UndoArchiveElsewhere(const std::string& tab);

}  // namespace crescent

#endif  // CRESCENT_ARCHIVE_ELSEWHERE_H_
