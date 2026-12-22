// Copyright 2026 Crescent Authors. MIT License.
// The page service (crescent/pages_service.h) of a Profile: one for a regular Profile, none for a Private or Guest window, which is shown nothing of the person's pages.
// UI thread.
#ifndef CRESCENT_PAGES_PROFILE_H_
#define CRESCENT_PAGES_PROFILE_H_

class Profile;

namespace crescent {

class PagesService;

// Made at the first ask, and it goes with the Profile. Null for a Profile that is not a regular one.
PagesService* PagesServiceFor(Profile* profile);
// The one that was made, else null: for what has nothing to say to a Profile that never used a page.
PagesService* PagesServiceIfExists(Profile* profile);

}  // namespace crescent

#endif  // CRESCENT_PAGES_PROFILE_H_
