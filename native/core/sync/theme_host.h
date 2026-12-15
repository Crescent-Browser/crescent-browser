// Copyright 2026 Crescent Authors. MIT License.
// What a computer that syncs themes keeps and decides around the plan (theme_sync.h, SPEC 6.11): the memory it saves between runs, the marker that says which
// themes folder the memory was made with, the quiet time, the person's answers to the question about deleting, and what to say of each theme. Pure: no file I/O
// and no clock. The browser half reads and writes the files and asks the vault (chromium/crescent/theme_sync_host.h).
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/theme_sync.h"

namespace crescent::sync {

// ---- The marker ----
// A small file in the themes folder: a random id of that folder and a generation that counts the passes that changed the memory.
inline constexpr char kThemeMarkerName[] = ".sync-marker";
struct ThemeMarker {
  std::string folder;  // 32 hex characters
  int64_t generation = 0;
  bool empty() const { return folder.empty(); }
  bool operator==(const ThemeMarker&) const = default;
};
std::string FormatThemeMarker(const ThemeMarker& marker);
std::optional<ThemeMarker> ParseThemeMarker(std::string_view text);

// ---- The memory ----
// A theme whose files are being replaced: saved before the first of them is, and dropped once the folder is whole again. One found here after a restart was
// interrupted: the host finishes it or puts the copy back before it reads the folder, and sends nothing of that folder meanwhile.
struct ThemeTaking {
  std::string from;    // the version being replaced (ThemeHash)
  std::string to;      // the version being written
  std::string backup;  // the name of the folder that holds `from`, under theme-backups/<id>
  bool operator==(const ThemeTaking&) const = default;
};
struct ThemeMemory {
  bool on = false;  // sync was on at the last look
  // Where the memory was made. Another vault, device or config folder remembers nothing of this one.
  std::string vault;
  std::string device;
  std::string config_folder;
  ThemeMarker marker;
  ThemeBase base;
  std::set<std::string> confirmed;  // themes whose deletion the person said yes to, until it is accepted or no longer asked for
  std::map<std::string, ThemeTaking> taking;  // by theme; they are of the config folder, whatever vault or device the rest is of
  bool operator==(const ThemeMemory&) const = default;
};
// Empty when it cannot be written (text that is not UTF-8).
std::string WriteThemeMemory(const ThemeMemory& memory);
// False for anything that is not a whole memory: then nothing is remembered, which deletes nothing.
bool ReadThemeMemory(std::string_view text, ThemeMemory* memory);
// Whether `now` must be written over `saved`, which is what the disk has. A send's size of the synced state that only grew is bookkeeping: an older value only makes
// the next send wait for more room.
bool ThemeMemoryNeedsSaving(const ThemeMemory& saved, const ThemeMemory& now);
// Whether a theme came or went, or its version or its right to delete changed: what the marker counts.
bool ThemeBaseMoved(const ThemeBase& before, const ThemeBase& after);
// Brings the memory to this computer's place before a pass. When sync has just been turned on, no remembered theme may delete anything (HoldThemeDeletions).
// True when it changed: the host saves it before it plans.
bool BindThemeMemory(ThemeMemory* memory, const std::string& vault, const std::string& device, const std::string& config_folder);
// Sync was switched off. True when it changed.
bool TurnOffThemeMemory(ThemeMemory* memory);

// ---- The person's answers to the question about deleting every synced theme ----
void ConfirmThemeDeletions(ThemeMemory* memory, const std::vector<std::string>& ids);  // "Delete everywhere"
void RefuseThemeDeletions(ThemeMemory* memory);                                        // "Bring them back"

// ---- A pass ----
// The themes folder is not the one the memory was made with: there is a memory, and the marker is missing, names another folder, or has a lower generation (an
// older copy of the folder was put back).
bool ThemesFolderChanged(const ThemeMemory& memory, const std::optional<ThemeMarker>& found);
// The marker to write after a pass that changed the base. `fresh_id`: 32 random hex characters, used when the folder has none.
ThemeMarker NextThemeMarker(const ThemeMemory& memory, const std::optional<ThemeMarker>& found, const std::string& fresh_id);

struct ThemePass {
  bool folder_changed = false;  // the base was forgotten and the marker renewed: save the memory and write the marker before any step
  std::vector<ThemeStep> steps;
};
// `input`: themes, folders, records, state_bytes and state_budget; the rest comes from the memory, which is brought up to date with what the plan says of it.
ThemePass PlanThemePass(const crescent_crypto* crypto, ThemeSyncInput input, const std::optional<ThemeMarker>& found, const std::string& fresh_id,
                        ThemeMemory* memory);
// The step is done (FinishThemeStep, and an accepted deletion is no longer waiting for anything).
void FinishThemePassStep(const ThemeStep& step, ThemeMemory* memory);

// ---- The quiet time ----
// A folder is sent only after kThemeQuietMillis without a change, and counts as removed only after that long gone.
class ThemeQuietTime {
 public:
  // `folders`: as they were read. `known`: the themes remembered. Holds those that changed too recently and adds a `gone` entry for those that went too recently.
  // Returns the themes held for that and nothing else. `now_ms`: a clock that never goes back.
  std::set<std::string> Apply(std::map<std::string, ThemeFolder>* folders, const std::set<std::string>& known, int64_t now_ms);
  // Sync wrote this theme itself, or removed it: neither is waited for.
  void Wrote(const std::string& id, const ThemeContent& content, int64_t now_ms);
  void Removed(const std::string& id);
  // How long until the next theme held by Apply has waited long enough; none while nothing waits.
  std::optional<int64_t> NextDue(int64_t now_ms) const;

 private:
  struct Seen {
    bool gone = false;
    bool held = false;
    bool loads = true;
    ThemeContent content;
    int64_t since = 0;
  };
  std::map<std::string, Seen> seen_;
};

// ---- A change here that failed ----
// A theme that could not be written is tried again after kThemeFirstRetryMillis, then twice as long each time up to kThemeLongestRetryMillis; a different change of it
// is tried at once.
inline constexpr int64_t kThemeFirstRetryMillis = 5 * 1000;
inline constexpr int64_t kThemeLongestRetryMillis = 5 * 60 * 1000;
class ThemeRetries {
 public:
  // `what`: says which change this is (its kind and the versions on both sides). `now_ms`: a clock that never goes back.
  bool May(const std::string& id, const std::string& what, int64_t now_ms) const;
  void Failed(const std::string& id, const std::string& what, int64_t now_ms);
  void Done(const std::string& id);
  void Keep(const std::set<std::string>& ids);  // forgets every other theme
  // How long until the next one may be tried again; none while nothing waits.
  std::optional<int64_t> NextDue(int64_t now_ms) const;

 private:
  struct Failure {
    std::string what;
    int64_t wait = 0;
    int64_t at = 0;
  };
  std::map<std::string, Failure> failed_;
};

// ---- A joined computer ----
// How theme sync asks the replica (`call`: DesktopReplica::CallText). A command is queued there and sent at once; one an earlier try left waiting is sent before
// the next look, since nothing else may send for a long while.
std::string AskReplicaForThemes(const std::function<std::string(const std::string&, const std::string&)>& call, const std::string& action,
                                const std::string& args);

// ---- What to say ----
struct ThemeStanding {
  std::string id;
  bool synced = false;
  std::string reason;  // ThemeStep::reason
  bool operator==(const ThemeStanding&) const = default;
};
using ThemeStandings = std::map<std::string, ThemeStanding>;
// Notes one step into `now`. `recent`: the theme is only waiting out the quiet time, so what was said before stands. `done`: the step was made (or asked nothing).
void NoteThemeStanding(const ThemeStep& step, bool recent, bool done, const ThemeStandings& before, ThemeStandings* now);
// The themes whose deletion waits for the person.
std::vector<std::string> ThemesAwaitingDeletion(const ThemeStandings& standings);
// The sentence the person sees for a reason; empty for one that is not said.
std::string ThemeReasonText(std::string_view reason, std::string_view id);

}  // namespace crescent::sync
