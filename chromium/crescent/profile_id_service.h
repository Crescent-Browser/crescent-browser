// Copyright 2026 Crescent Authors. MIT License.
// The one place that gives a regular Profile its sync id (docs/plans/removals-without-questions.md, 7.5), and keeps the small file in its folder (profile_id_file.h) in step with it. Every regular Profile is
// looked at as soon as it is loaded: when its crescent.profile_id preference has no id, the file is read (off the UI thread) before anything is made, and the id comes from the file, else from the link of
// its folder on a computer that joined a Hub, else it is new. Nothing else makes or restores an id: phone_sync::ProfileSyncIdOf only reads, and says "" until the id is settled. UI thread only.
#ifndef CRESCENT_PROFILE_ID_SERVICE_H_
#define CRESCENT_PROFILE_ID_SERVICE_H_

#include <map>
#include <optional>
#include <string>

#include "base/functional/callback.h"

class PrefService;
class Profile;

namespace crescent::phone_sync {

// Starts looking at the Profiles that are loaded and at every one loaded later (a no-op after the first call).
void StartProfileIdService();

// Runs `then(true)` once the Profile has an id (at once when it has), or `then(false)` when the Profile goes away first. For what the person asked for, which needs the id before it can go on.
void WhenProfileHasId(Profile* profile, base::OnceCallback<void(bool)> then);

// Whether the Profile's folder already had its id file when the service first saw the Profile: it had an id once, so it is no new Profile even when its Preferences did not exist (they were wiped, a restored
// folder): the Space it gets with its first window waits for the id and is a stand-in, as for any Profile that lost its Spaces. A Profile made now has no file yet. UI thread only.
bool ProfileHadIdFile(Profile* profile);

// A joined computer's links (folder name -> the Hub Profile's id), as the last read of its pairing gave them; nullopt when they are not known (not read yet, or the pairing closed). A Profile of this
// computer that has no id and no file waits for them (profile_id_file.h: ChooseProfileId).
void NoteHubLinks(std::optional<std::map<std::string, std::string>> links);

// ---- The marks of a Profile's preferences (kSyncMarksPref; native/core/sync/publisher.h: ProfileStamp) ----
// The service counts every change of what sync reads of a loaded Profile (its Spaces, its folders, its kept pins, what an import brought), in the same write as the change.
// A record may be made with the mark `prefs` has now: the next change begins another.
void MarkMayBeRecorded(PrefService* prefs);
// A record was written, made with these marks, by Profile id (phone_sync_collect.h: RecordMarks): the preferences of the Profiles that are loaded remember theirs.
void NoteRecordWritten(const std::map<std::string, std::string>& made_with);

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PROFILE_ID_SERVICE_H_
