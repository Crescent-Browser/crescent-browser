// Copyright 2026 Crescent Authors. MIT License.
// What the person chose last for their recordings (crescent/record_page.h). Of this computer, not of a Profile: a microphone and a look belong to who sits here.
#ifndef CRESCENT_RECORD_PAGE_PREFS_H_
#define CRESCENT_RECORD_PAGE_PREFS_H_

#include <string>

#include "base/files/file_path.h"
#include "components/prefs/pref_registry_simple.h"

namespace crescent {

inline constexpr char kRecordBackgroundPref[] = "crescent.record.background";  // a name of RecordingBackground
inline constexpr char kRecordPicturePref[] = "crescent.record.picture";        // the file of the person's own picture, for "picture"
inline constexpr char kRecordMarginPref[] = "crescent.record.margin";  // a name of RecordingMargin
inline constexpr char kRecordBarPref[] = "crescent.record.bar";        // the window on the background has a title bar
inline constexpr char kRecordPageSoundPref[] = "crescent.record.page_sound";
inline constexpr char kRecordMicrophonePref[] = "crescent.record.microphone";

inline void RegisterRecordPagePrefs(PrefRegistrySimple* registry) {
  registry->RegisterStringPref(kRecordBackgroundPref, "none");
  registry->RegisterFilePathPref(kRecordPicturePref, base::FilePath());
  registry->RegisterStringPref(kRecordMarginPref, "medium");
  registry->RegisterBooleanPref(kRecordBarPref, true);
  registry->RegisterBooleanPref(kRecordPageSoundPref, true);
  registry->RegisterBooleanPref(kRecordMicrophonePref, false);
}

}  // namespace crescent

#endif  // CRESCENT_RECORD_PAGE_PREFS_H_
