// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/profile_delete_policy.h"

#include <algorithm>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/uuid.h"
#include "base/values.h"
#include "third_party/icu/source/common/unicode/normalizer2.h"
#include "third_party/icu/source/common/unicode/unistr.h"

namespace crescent {
namespace {

std::u16string Nfc(std::u16string_view text) {
  UErrorCode status = U_ZERO_ERROR;
  const icu::Normalizer2* normalizer = icu::Normalizer2::getNFCInstance(status);
  if (U_FAILURE(status) || !normalizer) {
    return std::u16string(text);  // without the tables the text is compared as it is: never a match that is not one
  }
  icu::UnicodeString input(false, text.data(), static_cast<int32_t>(text.size()));
  icu::UnicodeString output;
  normalizer->normalize(input, output, status);
  if (U_FAILURE(status)) {
    return std::u16string(text);
  }
  return std::u16string(reinterpret_cast<const char16_t*>(output.getBuffer()), static_cast<size_t>(output.length()));
}

std::u16string Count(size_t n, const char16_t* one, const char16_t* many) {
  return base::NumberToString16(n) + u" " + (n == 1 ? one : many);
}

}  // namespace

bool MoveNeedsRollBack(bool old_profile_has_it, bool receiving_profile_has_it) {
  return old_profile_has_it && receiving_profile_has_it;
}

MovePage PageInAMove(bool pinned, bool is_web_page, bool is_pin_address) {
  if (pinned) {
    return is_pin_address ? MovePage::kCarried : MovePage::kStops;
  }
  return is_web_page ? MovePage::kCarried : MovePage::kLeftBehind;
}

bool CommitHeld(MoveStep committed, const MoveDisk& disk) {
  switch (committed) {
    case MoveStep::kJournalCommitted:
      return disk.journal_present && disk.old_has_space;  // (an interrupted move is taken back to the old Profile's file: the Space is in it before the other takes anything)
    case MoveStep::kReceivingCommitted:
      return disk.journal_present && disk.receiving_has_adopted;
    case MoveStep::kFinalCommitted:  // (the entry read is compared whole, mark and all)
      return disk.journal_present && disk.receiving_has_adopted && disk.old_has_space;
    case MoveStep::kFinalUnmarkCommitted:
      return disk.journal_present && disk.old_has_space;
    case MoveStep::kOldCommitted:
      return disk.receiving_has_adopted && !disk.old_has_space && disk.old_marked_dead;
    case MoveStep::kUndoCommitted:
      return !disk.receiving_has_adopted;
    case MoveStep::kClearCommitted:
      return !disk.journal_present;
    default:
      return true;
  }
}

std::optional<MoveDisk> MoveDiskFrom(const MoveJournalEntry& entry, const MoveFile& local_state, const MoveFile& receiving, const MoveFile& old_profile) {
  const auto says = [](const MoveFile& file) { return file.text && IsJsonObjectText(*file.text); };
  const bool receiving_new = receiving.missing && !receiving.text;
  if (!says(local_state) || !says(old_profile) || (!receiving_new && !says(receiving))) return std::nullopt;
  MoveDisk disk;
  disk.journal_present = LocalStateHasEntry(*local_state.text, entry);
  disk.receiving_has_adopted = !receiving_new && PreferencesHaveSpace(*receiving.text, entry.adopted);
  disk.old_has_space = PreferencesHaveSpace(*old_profile.text, entry.space);
  disk.old_marked_dead = PreferencesHaveDeadSpace(*old_profile.text, entry.space);
  return disk;
}

std::vector<MoveStep> RecoveryAfterUnheldCommit(MoveStep failed) {
  using S = MoveStep;
  if (failed == S::kFinalUnmarkCommitted) return {};  // the mark stays: the next start finishes the move
  // The mark may be on disk and only not have been read back: it comes off there before the receiving Profile's copy goes.
  if (failed == S::kFinalCommitted) return {S::kFinalUnmarked, S::kFinalUnmarkCommitted, S::kReceivingUndone, S::kUndoCommitted, S::kJournalCleared, S::kClearCommitted};
  // What the move has written when the commit `failed` does not hold: everything before it in its steps (the commit itself is not taken: the move reads the file back and it is not there).
  MoveWrites writes;
  const bool undoing = failed == S::kUndoCommitted;
  for (S step : MoveSteps(!undoing)) {
    if (step == failed) break;
    writes.Take(step);
  }
  // The old Profile's loss, the undo and the clearing that did not reach the disk leave the entry for the next start.
  const bool keep_journal = failed == S::kOldCommitted || failed == S::kUndoCommitted || failed == S::kClearCommitted;
  return SettleSteps(writes, /*ok=*/false, keep_journal);
}

std::optional<MoveRepair> RepairAtStart(const MoveJournalEntry& entry, const MoveProfileFacts& old_profile, const MoveProfileFacts& receiving) {
  if (!old_profile.exists || !receiving.exists) return MoveRepair::kClear;
  if (old_profile.unreadable || receiving.unreadable) return std::nullopt;
  return RepairEntryOf(entry, old_profile.spaces, receiving.spaces);
}

bool IsUnreadableFile(const MoveFile& file) {
  return !file.missing && !(file.text && IsJsonObjectText(*file.text));
}

bool OldProfileMayLoseIt(bool receiving_has_space, bool receiving_being_deleted) {
  return receiving_has_space && !receiving_being_deleted;
}

std::set<std::string> PagesThatWent(const std::optional<std::vector<std::string>>& copied, const std::vector<MovePageSeen>& old_pages, const std::vector<MovePageSeen>& receiving_pages) {
  if (copied) return {copied->begin(), copied->end()};
  std::set<std::string> went;
  for (const MovePageSeen& page : old_pages) {
    if (std::ranges::any_of(receiving_pages, [&](const MovePageSeen& there) { return there.identity == page.identity || (there.address == page.address && there.title == page.title); }))
      went.insert(page.identity);
  }
  return went;
}

AfterIds AfterIdsTransfer(IdsTransfer result, bool can_give_back) {
  if (result == IdsTransfer::kSaved || result == IdsTransfer::kUnreadable) return AfterIds::kGoOn;
  return result == IdsTransfer::kNotSaved && can_give_back ? AfterIds::kGiveBack : AfterIds::kLeave;
}

std::set<std::string> PinsKeptInLivingSpaces(const std::vector<std::pair<std::string, std::string>>& pins, const std::set<std::string>& registry_ids) {
  std::set<std::string> kept;
  for (const auto& [identity, space] : pins) {
    if (registry_ids.count(space)) kept.insert(identity);
  }
  return kept;
}

bool LocalStateHasEntry(std::string_view local_state, const MoveJournalEntry& entry) {
  const std::optional<base::Value> root = base::JSONReader::Read(local_state, base::JSON_PARSE_RFC);
  const base::DictValue* dict = root ? root->GetIfDict() : nullptr;
  const base::ListValue* list = dict ? dict->FindListByDottedPath("crescent.pending_space_moves") : nullptr;
  if (!list) return false;
  // The whole entry as the start would read it (ParseMoveJournalEntry: the one reading, typed, an entry of an earlier build with no `adopted` holding the Space under the one id), not only its ids: the
  // Hub ids it carries are what a start acts on, and an entry with the same ids and another payload is not this one.
  for (const base::Value& value : *list) {
    if (const std::optional<MoveJournalEntry> written = ParseMoveJournalEntry(value); written && *written == entry) return true;
  }
  return false;
}

bool PreferencesHaveSpace(std::string_view preferences, std::string_view space_id) {
  const std::optional<base::Value> root = base::JSONReader::Read(preferences, base::JSON_PARSE_RFC);
  const base::DictValue* dict = root ? root->GetIfDict() : nullptr;
  const base::ListValue* spaces = dict ? dict->FindListByDottedPath("crescent.workspace_registry.spaces") : nullptr;
  if (!spaces) return false;
  for (const base::Value& value : *spaces) {
    const base::DictValue* space = value.GetIfDict();
    const std::string* id = space ? space->FindString("id") : nullptr;
    if (id && *id == space_id) return true;
  }
  return false;
}

bool PreferencesHaveDeadSpace(std::string_view preferences, std::string_view space_id) {
  const std::optional<base::Value> root = base::JSONReader::Read(preferences, base::JSON_PARSE_RFC);
  const base::DictValue* dict = root ? root->GetIfDict() : nullptr;
  const base::ListValue* dead = dict ? dict->FindListByDottedPath("crescent.dead_spaces") : nullptr;
  if (!dead) return false;
  return std::ranges::any_of(*dead, [&](const base::Value& id) { return id.is_string() && id.GetString() == space_id; });
}

std::set<std::string> StillAsCopied(const std::map<std::string, std::string>& copied, const std::map<std::string, std::string>& now) {
  std::set<std::string> same;
  for (const auto& [identity, address] : copied) {
    const auto found = now.find(identity);
    if (found == now.end() || found->second == address) same.insert(identity);  // (one with no tab now is as the Profile keeps it)
  }
  return same;
}

std::string PinFingerprint(const PinRecord& pin) {
  // Every member is bound by name: a member added to PinRecord changes the count and this stops compiling until it is taken here.
  const auto& [identity, address, title, folder, name, emoji, pinned, favorite, title_is_pages_own, snooze_until_ms, added_ms, position] = pin;
  std::string out;
  const auto field = [&out](const std::string& value) {
    out += base::NumberToString(value.size());  // length first: no value can run into the next
    out += ':';
    out += value;
    out += '\x1f';
  };
  field(identity);
  field(address);
  field(title_is_pages_own ? std::string() : title);
  field(folder);
  field(base::UTF16ToUTF8(name));
  field(base::UTF16ToUTF8(emoji));
  field(pinned ? "1" : "0");
  field(favorite ? "1" : "0");
  field(title_is_pages_own ? "1" : "0");
  field(base::NumberToString(snooze_until_ms));
  field(base::NumberToString(added_ms));
  field(base::NumberToString(position));
  return out;
}

bool ReceivingProfileCanTakeIt(bool window_alive, bool prefs_alive, bool being_deleted) {
  return window_alive && prefs_alive && !being_deleted;
}

MovePage RetainedPinInAMove(bool favorite, bool is_pin_address) {
  if (favorite) return MovePage::kLeftBehind;  // a Favorite stays with its Profile
  return is_pin_address ? MovePage::kCarried : MovePage::kStops;
}

std::vector<MoveStep> SettleSteps(const MoveWrites& writes, bool ok, bool keep_journal) {
  using S = MoveStep;
  if (keep_journal || writes.MarkedFinal()) return {};
  if (!ok && writes.ReceivingHoldsIt()) return {S::kReceivingUndone, S::kUndoCommitted, S::kJournalCleared, S::kClearCommitted};
  if (writes.JournalHeld()) return {S::kJournalCleared, S::kClearCommitted};
  return {};
}

bool IsValidMoveJournalEntry(const MoveJournalEntry& entry) {
  const auto is_id = [](const std::string& id) { return !id.empty() && id.size() <= 200; };
  return IsPlainFolderName(entry.source) && IsPlainFolderName(entry.target) && entry.source != entry.target && is_id(entry.space) && is_id(entry.adopted);
}

std::optional<MoveJournalEntry> ParseMoveJournalEntry(const base::Value& value) {
  const base::DictValue* dict = value.GetIfDict();
  if (!dict) return std::nullopt;
  const std::string* source = dict->FindString("source");
  const std::string* target = dict->FindString("target");
  const std::string* space = dict->FindString("space");
  if (!source || !target || !space) return std::nullopt;
  // An optional field is absent or text: one that is there and is not text is an error (an `adopted` that is a number must not be read as "the old Space's id").
  const auto optional_text = [&](std::string_view key, std::string fallback) -> std::optional<std::string> {
    const base::Value* raw = dict->Find(key);
    if (!raw) return fallback;
    if (!raw->is_string()) return std::nullopt;
    return raw->GetString();
  };
  const std::optional<std::string> adopted = optional_text("adopted", *space);
  const std::optional<std::string> binding = optional_text("binding", std::string());
  const base::Value* final = dict->Find("final");
  if (!adopted || !binding || (final && !final->is_bool())) return std::nullopt;
  MoveJournalEntry entry{*source, *target, *space, *adopted, *binding, final && final->GetBool()};
  if (const base::Value* list = dict->Find("copied")) {
    if (!list->is_list()) return std::nullopt;
    entry.copied.emplace();
    for (const base::Value& identity : list->GetList()) {
      if (!identity.is_string()) return std::nullopt;
      entry.copied->push_back(identity.GetString());
    }
  }
  if (!IsValidMoveJournalEntry(entry)) return std::nullopt;
  return entry;
}

base::DictValue MoveJournalDict(const MoveJournalEntry& entry) {
  base::DictValue written = base::DictValue().Set("source", entry.source).Set("target", entry.target).Set("space", entry.space).Set("adopted", entry.adopted);
  if (!entry.binding.empty()) written.Set("binding", entry.binding);
  if (entry.final) written.Set("final", true);
  if (entry.copied) {
    base::ListValue copied;
    for (const std::string& identity : *entry.copied) copied.Append(identity);
    written.Set("copied", std::move(copied));
  }
  return written;
}

bool MarkMoveEntry(base::ListValue& pending, const MoveJournalEntry& entry, bool final) {
  for (base::Value& value : pending) {
    std::optional<MoveJournalEntry> written = ParseMoveJournalEntry(value);
    if (!written || !(*written == entry)) continue;
    written->final = final;
    value = base::Value(MoveJournalDict(*written));
    return true;
  }
  return false;
}

bool SpaceIsMoving(const base::ListValue& pending, const std::string& profile, const std::string& space, const std::function<bool(const MoveJournalEntry&)>& under_way) {
  for (const base::Value& value : pending) {
    const std::optional<MoveJournalEntry> entry = ParseMoveJournalEntry(value);
    if (!entry || (under_way && !under_way(*entry))) continue;
    if ((entry->source == profile && (space.empty() || entry->space == space)) || (entry->target == profile && (space.empty() || entry->adopted == space))) return true;
  }
  return false;
}

std::u16string UnsettledMoveNote() {
  return u"This Space's move is not saved yet. Crescent will finish it the next time it starts. If this comes back, make sure the disk is not full.";
}

MoveRepair RepairOf(bool old_profile_has_space, bool receiving_profile_has_adopted, bool final) {
  if (MoveNeedsRollBack(old_profile_has_space, receiving_profile_has_adopted)) return final ? MoveRepair::kFinish : MoveRepair::kRollBack;
  return !old_profile_has_space && receiving_profile_has_adopted ? MoveRepair::kComplete : MoveRepair::kClear;
}

MoveRepair RepairEntryOf(const MoveJournalEntry& entry, const std::set<std::string>& old_profile_space_ids, const std::set<std::string>& receiving_profile_space_ids) {
  return RepairOf(old_profile_space_ids.count(entry.space) > 0, receiving_profile_space_ids.count(entry.adopted) > 0, entry.final);
}

std::string IdToTakeOut(const MoveJournalEntry& entry) {
  return entry.adopted;
}

std::vector<MoveStep> MoveSteps(bool completed) {
  using S = MoveStep;
  if (completed) return {S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kReceivingSessionWritten, S::kFinalMarked, S::kFinalCommitted, S::kHubIdsMoved,
                         S::kOldRemoved, S::kOldCommitted, S::kJournalCleared, S::kClearCommitted};
  return {S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kReceivingUndone, S::kUndoCommitted, S::kJournalCleared, S::kClearCommitted};
}

std::vector<MoveStep> RepairSteps(MoveRepair what) {
  using S = MoveStep;
  switch (what) {
    case MoveRepair::kRollBack:
      return {S::kReceivingUndone, S::kUndoCommitted, S::kJournalCleared, S::kClearCommitted};
    case MoveRepair::kFinish:
    case MoveRepair::kComplete:  // (the old Profile has lost the Space already: its loss is made sure of, with the dead id, and read back)
      return {S::kHubIdsMoved, S::kOldRemoved, S::kOldCommitted, S::kJournalCleared, S::kClearCommitted};
    case MoveRepair::kClear:
      return {S::kJournalCleared, S::kClearCommitted};
  }
}

bool MoveStepMayFollow(std::optional<MoveStep> last, MoveStep next) {
  using S = MoveStep;
  // (a repair starts at the undo, at the Hub ids when it finishes a move, or at the clear when there is nothing to do)
  if (!last) return next == S::kJournalWritten || next == S::kReceivingUndone || next == S::kHubIdsMoved || next == S::kJournalCleared;
  switch (*last) {
    case S::kJournalWritten:
      return next == S::kJournalCommitted || next == S::kJournalCleared;  // (stopped before the commit came back: the entry is cleared; a stale one on disk is cleared at the start)
    case S::kJournalCommitted:
      return next == S::kReceivingAdopted || next == S::kJournalCleared;
    case S::kReceivingAdopted:
      return next == S::kReceivingCommitted || next == S::kReceivingUndone;
    case S::kReceivingCommitted:
      return next == S::kReceivingSessionWritten || next == S::kReceivingUndone;  // (the old Profile loses the Space only after the pins are on disk)
    case S::kReceivingSessionWritten:
      return next == S::kFinalMarked || next == S::kReceivingUndone;
    case S::kFinalMarked:
      return next == S::kFinalCommitted || next == S::kFinalUnmarked;  // (a mark not seen on disk may be there all the same: it is taken off there before the receiving Profile's copy goes)
    case S::kFinalCommitted:
      return next == S::kHubIdsMoved || next == S::kFinalUnmarked;
    case S::kHubIdsMoved:
      return next == S::kOldRemoved || next == S::kKeptInOld;
    case S::kKeptInOld:
      return next == S::kJournalCleared;
    case S::kFinalUnmarked:
      return next == S::kFinalUnmarkCommitted;
    case S::kFinalUnmarkCommitted:
      return next == S::kReceivingUndone;
    case S::kOldRemoved:
      return next == S::kOldCommitted;
    case S::kOldCommitted:
      return next == S::kJournalCleared;
    case S::kReceivingUndone:
      return next == S::kUndoCommitted;
    case S::kUndoCommitted:
      return next == S::kJournalCleared;
    case S::kJournalCleared:
      return next == S::kClearCommitted;
    case S::kClearCommitted:
      return false;
  }
  return false;
}

InProgress::InProgress() = default;
InProgress::~InProgress() = default;

size_t ProfilesThatCount(const std::vector<ProfileFacts>& profiles, const InProgress& deleting) {
  size_t count = 0;
  for (const ProfileFacts& p : profiles) {
    if (!p.omitted && !p.ephemeral && !p.marked_for_deletion && !deleting.Contains(p.folder)) ++count;
  }
  return count;
}

bool MayReceiveSpaces(const std::string& folder, const InProgress& deleting, bool marked_for_deletion) {
  return !deleting.Contains(folder) && !marked_for_deletion;
}

bool ContentArrived(const Content& confirmed, const Content& now) {
  const auto has_new = [](const std::set<std::string>& before, const std::set<std::string>& after) {
    for (const std::string& id : after) {
      if (!before.count(id)) return true;
    }
    return false;
  };
  return has_new(confirmed.spaces, now.spaces) || has_new(confirmed.folders, now.folders) || has_new(confirmed.pins, now.pins) || has_new(confirmed.snapshots, now.snapshots) ||
         has_new(confirmed.imported, now.imported) || has_new(confirmed.tabs, now.tabs);
}

bool LeftAfterEveryMove(const Content& now, const std::optional<std::string>& left_space) {
  if (left_space && now.spaces != std::set<std::string>{*left_space}) return true;
  return now.spaces.size() > 1 || !now.folders.empty() || !now.pins.empty() || !now.snapshots.empty() || !now.imported.empty() || !now.space_tabs.empty();
}

std::set<std::string> OpenPageIdentities(const std::vector<OpenWindowFacts>& windows, WindowsCounted which) {
  std::set<std::string> identities;
  for (const OpenWindowFacts& window : windows) {
    if (which == WindowsCounted::kNormalOnly && window.kind != WindowKind::kNormal) continue;
    for (const OpenTabFacts& tab : window.tabs) {
      if (!tab.identity.empty() && !tab.favorite && !tab.shows_nothing) identities.insert(tab.identity);
    }
  }
  return identities;
}

bool PagesArrivedBeforeMove(const Content& confirmed, const std::set<std::string>& open_now) {
  for (const std::string& identity : open_now) {
    if (!confirmed.tabs.count(identity) && !confirmed.pins.count(identity)) return true;
  }
  return false;
}

std::u16string PageArrivedBeforeMoveNote() {
  return u"A page was opened in the Profile after you confirmed, so no more Spaces were moved and nothing was deleted. Spaces moved so far stay moved. Pages that are not web pages (a file on this computer, a PDF) are not carried when a Space moves, and close with it. Open the dialog again to see what the Profile holds now.";
}

bool SourceChangedSinceCopy(const MoveContent& copied, const MoveContent& now) {
  return !(copied == now);
}

std::u16string ProfileDisplayName(std::u16string_view name) {
  return name.empty() ? std::u16string(u"Profile") : std::u16string(name);
}

bool TypedNameMatches(std::u16string_view typed, std::u16string_view shown) {
  return Nfc(typed) == Nfc(shown);
}

std::u16string ConfirmationText(const ProfileCounts& c) {
  std::u16string list = Count(c.spaces, u"Space", u"Spaces");
  if (c.pins) list += u", " + (c.windows_open ? Count(*c.pins, u"pin", u"pins") : Count(*c.pins, u"pin kept", u"pins kept"));
  if (c.snapshots > 0) list += u", " + Count(c.snapshots, u"saved page (snapshot)", u"saved pages (snapshots)");
  if (c.imported > 0) list += u", " + Count(c.imported, u"imported page (never opened)", u"imported pages (never opened)");
  const bool favorites = c.favorites && *c.favorites > 0;
  if (favorites) list += u", " + Count(*c.favorites, u"Favorite", u"Favorites");
  if (c.open_tabs && c.windows_open) list += u", " + Count(*c.open_tabs, u"open tab", u"open tabs");
  list += u", " + (c.passwords ? Count(*c.passwords, u"saved password", u"saved passwords") : std::u16string(u"its saved passwords"));
  list += u", " + Count(c.extensions, u"extension", u"extensions");
  std::u16string text = u"This permanently erases this Profile’s cookies, history, saved passwords and extensions from this computer: " + list + u".";
  if (!c.windows_open) {
    text += c.pins ? u" It has no window open, so its open tabs are not counted." : u" It has no window open, so its pins and open tabs are not counted.";
  }
  if (favorites) {
    text += u" Favorites belong to their Profile and are not moved with its Spaces, so " + std::u16string(*c.favorites == 1 ? u"its Favorite is" : u"its Favorites are") + u" removed with it.";
  }
  return text + u" Nothing can bring it back.";
}

bool MayMoveSpaces(size_t snapshots, size_t imported) {
  return snapshots == 0 && imported == 0;
}

bool OffersToMoveSpaces(size_t space_count, bool any_space_has_content, size_t snapshots, size_t imported) {
  return MayMoveSpaces(snapshots, imported) && OffersSpaceChoice(space_count, any_space_has_content);
}

std::u16string SpacesCannotMoveNote(size_t snapshots, size_t imported, bool deleting_a_profile) {
  std::u16string what;
  if (snapshots > 0) what = snapshots == 1 ? u"1 saved page (a snapshot)" : base::NumberToString16(snapshots) + u" saved pages (snapshots)";
  if (imported > 0) {
    if (!what.empty()) what += u" and ";
    what += imported == 1 ? u"1 imported page that was never opened" : base::NumberToString16(imported) + u" imported pages that were never opened";
  }
  what += u" can’t be moved to another Profile yet";
  if (deleting_a_profile) return what + (imported > 0 ? u". Delete them with this Profile, or cancel and open or remove them first." : u". Delete them with this Profile, or cancel and remove them first.");
  if (imported == 0) return what + u": " + std::u16string(snapshots == 1 ? u"it is a file" : u"they are files") + u" kept on this computer in this Profile’s own folder. Remove " + std::u16string(snapshots == 1 ? u"it" : u"them") + u" from the Space first.";
  if (snapshots == 0) return what + u". Open " + std::u16string(imported == 1 ? u"it" : u"them") + u" in the Space, or remove " + std::u16string(imported == 1 ? u"it" : u"them") + u", first.";
  return what + u". Remove the saved pages from the Space, and open or remove the imported pages, first.";
}

bool SessionWaitsForCrashAnswer(bool profile_loaded, bool service_present, bool saving_enabled) {
  return profile_loaded && service_present && !saving_enabled;
}

std::u16string RestorePagesFirstNote() {
  return u"Restore or close “Restore pages?” first, then move the Space.";
}

std::optional<std::u16string> NoteForFailedSessionWrite(bool written, bool waits_for_crash_answer) {
  if (written || !waits_for_crash_answer) return std::nullopt;
  return RestorePagesFirstNote();
}

bool EmojiToGiveBack(std::string_view current, std::string_view set_by_move) {
  return !set_by_move.empty() && current == set_by_move;
}

bool GiveEmojiBackWhenMoveEnds(bool ok, bool persist_failed, bool old_profile_lost_it, bool emoji_lent) {
  return !ok && !persist_failed && !old_profile_lost_it && emoji_lent;
}

bool RefuseMoveForCrashAnswer(bool waits_for_crash_answer, bool receiving_has_window) {
  return waits_for_crash_answer && receiving_has_window;
}

std::u16string UncarriablePinNote() {
  return u"A pinned page of this Space has an address that can’t be moved to another Profile yet, so the Space stays where it is.";
}

std::set<std::string> UnopenedImportedPages(const base::DictValue& library, std::string_view space, const std::set<std::string>& live_ids,
                                            const std::set<std::string>* spaces) {
  std::set<std::string> ids;
  const base::ListValue* nodes = library.FindList("nodes");
  if (!nodes) return ids;
  for (const base::Value& value : *nodes) {
    const base::DictValue* node = value.GetIfDict();
    const std::string* id = node ? node->FindString("id") : nullptr;
    const std::string* kind = node ? node->FindString("kind") : nullptr;
    const std::string* category = node ? node->FindString("category") : nullptr;
    const std::string* node_space = node ? node->FindString("space_id") : nullptr;
    if (!id || !kind || !category || !node_space || *kind != "tab" || *category == "bookmark") continue;
    if (node->FindBool("removed").value_or(false) || node->FindBool("materialized").value_or(false) || live_ids.count(*id)) continue;
    if (!space.empty() && *node_space != space) continue;
    if (space.empty() && spaces && !spaces->contains(*node_space)) continue;
    ids.insert(*id);
  }
  return ids;
}

bool CanDeleteProfile(size_t profiles) {
  return profiles > 1;
}

std::u16string LastProfileNote() {
  return u"This is the only Profile, so it cannot be deleted. Make another Profile first.";
}

bool SpacesHoldContent(std::optional<size_t> pins_without_favorites, size_t folders, bool real_tab_open) {
  return !pins_without_favorites.has_value() || *pins_without_favorites > 0 || folders > 0 || real_tab_open;
}

bool OffersSpaceChoice(size_t space_count, bool any_space_has_content) {
  return space_count > 1 || (space_count == 1 && any_space_has_content);
}

std::u16string SpacesQuestion(size_t spaces) {
  return u"What happens to its " + Count(spaces, u"Space", u"Spaces") + u"?";
}

std::vector<std::u16string> SpaceChoiceLabels(const std::vector<std::u16string>& other_profiles) {
  std::vector<std::u16string> out;
  for (const std::u16string& name : other_profiles) {
    out.push_back(u"Move to “" + ProfileDisplayName(name) + u"”");
  }
  out.push_back(u"Delete them with the Profile");
  return out;
}

SpaceChoice DecodeSpaceChoice(size_t index, size_t other_profiles) {
  SpaceChoice choice;
  choice.move = index < other_profiles;
  choice.profile = choice.move ? index : 0;
  return choice;
}

BeforeDelete AfterSendBeforeDelete(bool sync_running, const std::string& error, int tries) {
  if (!sync_running || error.empty() || error == "RECORD_UNREADABLE") {
    return BeforeDelete::kGoOn;
  }
  return tries < kSendTries ? BeforeDelete::kTryAgain : BeforeDelete::kGoOnBehind;
}

SendWithNoWindowRule SendWithNoWindow() {
  return {BeforeDelete::kGoOnBehind, true};
}

SyncBeforeDelete SyncStateBeforeDelete(SyncView view, bool turned_on, int waits) {
  switch (view) {
    case SyncView::kOn:
      return SyncBeforeDelete::kSend;
    case SyncView::kError:
      return SyncBeforeDelete::kBehind;
    case SyncView::kStarting:
      return waits >= kStartWaits ? SyncBeforeDelete::kBehind : SyncBeforeDelete::kWait;
    case SyncView::kOff:
      break;
  }
  if (!turned_on) {
    return SyncBeforeDelete::kOff;
  }
  return waits >= kStartWaits ? SyncBeforeDelete::kBehind : SyncBeforeDelete::kWait;
}

std::u16string BehindTitle() {
  return u"Phone sync is behind";
}

std::u16string BehindNote() {
  return u"This computer could not send its latest changes to phone sync before the Profile was deleted, so the Profile was deleted without them. Two things are at risk. "
         u"A Space you moved to another Profile in the last few minutes, if it had not been sent yet, is lost with the deleted Profile 30 days from now unless phone sync sends it first; "
         u"the next good send does. And a page that phone sync still shows, which this computer had dropped, can keep the deleted Profile from being removed from phone sync: "
         u"delete it again after phone sync has sent successfully. Phone sync sends again as soon as it can. Nothing else is at risk.";
}

DeletedList UnlistedNukedProfiles(const std::vector<std::string>& chromium_folders, const std::map<std::string, std::string>& known_folders, const DeletedList& listed) {
  DeletedList out;
  for (const std::string& folder : chromium_folders) {
    if (!IsPlainFolderName(folder)) continue;
    for (const auto& [id, known] : known_folders) {
      if (known != folder || !base::Uuid::ParseLowercase(id).is_valid()) continue;
      const bool there = std::any_of(listed.begin(), listed.end(), [&](const DeletedProfile& p) { return p.id == id; }) ||
                         std::any_of(out.begin(), out.end(), [&](const DeletedProfile& p) { return p.id == id; });
      if (!there) out.push_back({id, folder});
    }
  }
  return out;
}

DeletedList DeletedByAbsence(const std::set<std::string>& record_profile_ids, const std::map<std::string, std::string>& known_folders, const std::set<std::string>& seen_present,
                             const DeletedList& listed, const std::function<bool(const std::string& folder)>& folder_is_gone) {
  DeletedList out;
  for (const std::string& id : record_profile_ids) {
    // A Profile this build never saw present was already gone when it first ran: deleted before it shipped, and left alone (it stays in the Hub's Trash, never purged).
    if (!seen_present.count(id)) continue;
    const auto folder = known_folders.find(id);
    if (folder == known_folders.end() || !IsPlainFolderName(folder->second) || !base::Uuid::ParseLowercase(id).is_valid()) continue;
    if (std::any_of(listed.begin(), listed.end(), [&](const DeletedProfile& p) { return p.id == id; })) continue;
    if (folder_is_gone(folder->second)) out.push_back({id, folder->second});
  }
  return out;
}

std::vector<std::string> DeadSpacesAfterRollback(std::vector<std::string> dead, const std::string& adopted) {
  if (adopted.empty()) return dead;
  std::erase(dead, adopted);
  dead.push_back(adopted);
  return dead;
}

std::string SpaceToRehomeInto(const std::vector<std::string>& registry_space_ids, const std::string& removed) {
  for (const std::string& id : registry_space_ids) {
    if (id != removed) return id;
  }
  return std::string();
}

std::vector<size_t> TabsAddedByAMove(const std::vector<std::string>& tab_identities, const std::set<std::string>& moved_identities) {
  std::vector<size_t> added;
  for (size_t i = 0; i < tab_identities.size(); ++i) {
    if (!tab_identities[i].empty() && moved_identities.count(tab_identities[i])) added.push_back(i);
  }
  return added;
}

bool RehomeKeptPin(const std::string& identity, const std::string& space, std::string_view from, const std::set<std::string>& moved_identities) {
  return space == from && !moved_identities.count(identity);
}

std::vector<size_t> TabsLeftByAMove(const std::vector<std::string>& tab_identities, const std::set<std::string>& moved_identities) {
  std::vector<size_t> left;
  for (size_t i = 0; i < tab_identities.size(); ++i) {
    if (tab_identities[i].empty() || !moved_identities.count(tab_identities[i])) left.push_back(i);
  }
  return left;
}

std::vector<std::string> PinsLeftByAMove(const std::vector<std::string>& kept_in_space, const std::set<std::string>& moved_identities) {
  std::vector<std::string> left;
  for (const std::string& identity : kept_in_space) {
    if (!moved_identities.count(identity)) left.push_back(identity);
  }
  return left;
}

std::vector<std::string> PinsToForgetOnTakeBack(const std::vector<std::string>& kept_in_space, const std::set<std::string>& moved_identities) {
  std::vector<std::string> forget;
  for (const std::string& identity : kept_in_space) {
    if (moved_identities.count(identity)) forget.push_back(identity);
  }
  return forget;
}

std::vector<std::string> DeadSpacesAfterAdoption(std::vector<std::string> dead, const std::string& adopted) {
  std::erase(dead, adopted);
  return dead;
}

std::vector<size_t> TabsOfDeadSpaces(const std::vector<std::string>& dead, const std::set<std::string>& registry_ids, const std::vector<std::string>& tab_spaces) {
  std::vector<size_t> out;
  for (size_t i = 0; i < tab_spaces.size(); ++i) {
    if (IsDeadSpace(dead, tab_spaces[i]) && !registry_ids.count(tab_spaces[i])) out.push_back(i);  // (a Space the registry has again is not dead)
  }
  return out;
}

bool DeadTabStays(const base::DictValue& copies, const std::string& space, const std::string& identity, bool favorite) {
  if (favorite) return true;
  const base::ListValue* copied = copies.FindList(space);
  if (!copied) return false;
  for (const base::Value& id : *copied) {
    if (id.is_string() && id.GetString() == identity) return false;
  }
  return true;
}

bool IsJsonObjectText(std::string_view text) {
  const std::optional<base::Value> root = base::JSONReader::Read(text, base::JSON_PARSE_RFC);
  return root && root->GetIfDict();
}

bool IsDeadSpace(const std::vector<std::string>& dead, const std::string& id) {
  return !id.empty() && std::find(dead.begin(), dead.end(), id) != dead.end();
}

bool SessionWriteHeld(bool backend_clean, bool append_waiting_for_encryptor) {
  return backend_clean && !append_waiting_for_encryptor;
}

KnownProfiles ParseKnownProfiles(std::string_view text) {
  KnownProfiles known;
  const std::optional<base::Value> root = base::JSONReader::Read(text, base::JSON_PARSE_RFC);
  const base::DictValue* dict = root ? root->GetIfDict() : nullptr;
  if (!dict) return known;
  if (const base::DictValue* profiles = dict->FindDict("profiles")) {
    for (const auto [id, folder] : *profiles) {
      if (folder.is_string()) known.folders[id] = folder.GetString();
    }
  }
  if (const base::ListValue* present = dict->FindList("present")) {
    for (const base::Value& id : *present) {
      if (id.is_string() && base::Uuid::ParseLowercase(id.GetString()).is_valid()) known.present.insert(id.GetString());
    }
  }
  return known;
}

std::string SerializeKnownProfiles(const KnownProfiles& known) {
  base::DictValue profiles;
  for (const auto& [id, folder] : known.folders) profiles.Set(id, folder);
  base::ListValue present;
  for (const std::string& id : known.present) present.Append(id);
  std::string text;
  base::JSONWriter::Write(base::DictValue().Set("profiles", std::move(profiles)).Set("present", std::move(present)), &text);
  return text;
}

bool NoteProfilesPresent(std::set<std::string>* present, const std::map<std::string, std::string>& folders, const std::function<bool(const std::string& folder)>& is_present_now) {
  bool changed = false;
  for (const auto& [id, folder] : folders) {
    if (!base::Uuid::ParseLowercase(id).is_valid() || !IsPlainFolderName(folder)) continue;
    if (is_present_now(folder)) changed = present->insert(id).second || changed;
  }
  return changed;
}

KnownProfiles KnownFromLinks(const std::vector<std::pair<std::string, std::string>>& links, const std::set<std::string>& gone) {
  KnownProfiles known;
  for (const auto& [folder, id] : links) {
    if (gone.count(folder)) continue;
    known.folders[id] = folder;
    known.present.insert(id);
  }
  return known;
}

StartDelete MayStartDelete(bool list_written, bool content_unchanged) {
  if (!list_written) return StartDelete::kListNotSaved;
  return content_unchanged ? StartDelete::kYes : StartDelete::kSomethingArrived;
}

ReconcileStart WhatAStartDoes(bool list_loaded, bool folders_loaded, bool folders_loading) {
  ReconcileStart start;
  start.settle_list = list_loaded;
  start.cover_lost = folders_loaded;
  start.load_folders = !folders_loaded && !folders_loading;
  start.try_again = !folders_loaded;
  return start;
}

std::vector<PurgeStep> PurgeWrites() {
  return {PurgeStep::kMarkerWritten, PurgeStep::kRecordWritten, PurgeStep::kLogsTruncated, PurgeStep::kMarkerCleared};
}

bool TruncateLogsNow(bool first_look_since_start, bool purged_waiting, bool purged_now, bool after_failure_wait) {
  return purged_now || ((first_look_since_start || purged_waiting) && after_failure_wait);
}

bool IsPlainFolderName(std::string_view folder) {
  if (folder.empty() || folder == "." || folder == "..") {
    return false;
  }
  for (char c : folder) {
    if (c == '/' || c == '\\' || c == '\0') {
      return false;
    }
  }
  return true;
}

std::string SerializeAsked(const std::vector<AskedDeletion>& asked) {
  base::ListValue list;
  for (const AskedDeletion& one : asked) list.Append(base::DictValue().Set("id", one.id).Set("folder", one.folder));
  return base::WriteJson(base::DictValue().Set("v", 1).Set("deletions", std::move(list))).value_or(std::string());
}

std::vector<AskedDeletion> ParseAsked(std::string_view text) {
  std::vector<AskedDeletion> out;
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  const base::ListValue* list = parsed ? parsed->FindList("deletions") : nullptr;
  if (!list) return out;
  for (const base::Value& value : *list) {
    const base::DictValue* entry = value.GetIfDict();
    const std::string* id = entry ? entry->FindString("id") : nullptr;
    const std::string* folder = entry ? entry->FindString("folder") : nullptr;
    if (!id || !folder || !base::Uuid::ParseLowercase(*id).is_valid() || !IsPlainFolderName(*folder)) continue;
    AskedDeletion one{*id, *folder};
    if (std::find(out.begin(), out.end(), one) == out.end()) out.push_back(std::move(one));
  }
  return out;
}

std::string VerifiedProfileId(const std::string& loaded, const std::string& preferences_file, const std::string& id_file) {
  std::string id;
  for (const std::string* source : {&loaded, &preferences_file, &id_file}) {
    if (!base::Uuid::ParseLowercase(*source).is_valid()) continue;
    if (!id.empty() && id != *source) return std::string();
    id = *source;
  }
  return id;
}

std::optional<AskedDeletion> AskedEntryFor(const std::vector<AskedDeletion>& asked, const std::string& id, const std::string& folder) {
  for (const AskedDeletion& one : asked) {
    if (!id.empty() && one.id == id && one.folder == folder) return one;
  }
  return std::nullopt;
}

bool AskedEntryIsSettled(const AskedDeletion& entry, bool folder_is_this_profile_now, bool folder_on_disk, bool record_readable, const std::map<std::string, std::string>& known_folders, const DeletedList& acknowledged) {
  if (std::any_of(acknowledged.begin(), acknowledged.end(), [&](const DeletedProfile& profile) { return profile.id == entry.id && !profile.waiting; })) return true;
  if (folder_is_this_profile_now) return true;
  if (!record_readable || folder_on_disk) return false;
  return !known_folders.contains(entry.id);
}

std::string SerializeDeletedList(const DeletedList& list) {
  base::ListValue profiles;
  for (const DeletedProfile& p : list) {
    base::DictValue entry = base::DictValue().Set("id", p.id).Set("folder", p.folder);
    if (p.purged) entry.Set("p", true);
    if (p.waiting) entry.Set("w", true);
    profiles.Append(std::move(entry));
  }
  return base::WriteJson(base::DictValue().Set("v", 1).Set("profiles", std::move(profiles))).value_or(std::string());
}

std::optional<DeletedList> ParseDeletedList(std::string_view text) {
  if (text.empty()) {
    return DeletedList();
  }
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  const base::ListValue* profiles = parsed && parsed->FindInt("v") == 1 ? parsed->FindList("profiles") : nullptr;
  if (!profiles) {
    return std::nullopt;
  }
  DeletedList out;
  for (const base::Value& value : *profiles) {
    const base::DictValue* entry = value.GetIfDict();
    const std::string* id = entry ? entry->FindString("id") : nullptr;
    const std::string* folder = entry ? entry->FindString("folder") : nullptr;
    if (!id || !folder || !base::Uuid::ParseLowercase(*id).is_valid() || !IsPlainFolderName(*folder)) {
      return std::nullopt;
    }
    AddDeleted(&out, {.id = *id, .folder = *folder, .purged = entry->FindBool("p").value_or(false), .waiting = entry->FindBool("w").value_or(false)});
  }
  return out;
}

bool AddDeleted(DeletedList* list, const DeletedProfile& profile) {
  for (DeletedProfile& existing : *list) {
    if (existing.id == profile.id) {
      // The deletion becoming certain (not waiting) clears the wait; a waiting entry never un-certain-ifies a certain one.
      const bool waiting = existing.waiting && profile.waiting;
      const bool changed = existing.folder != profile.folder || (profile.purged && !existing.purged) || waiting != existing.waiting;
      existing.folder = profile.folder;
      existing.purged = existing.purged || profile.purged;
      existing.waiting = waiting;
      return changed;
    }
  }
  list->push_back(profile);
  return true;
}

bool DropDeleted(DeletedList* list, std::string_view id) {
  const size_t before = list->size();
  std::erase_if(*list, [id](const DeletedProfile& p) { return p.id == id; });
  return list->size() != before;
}

FolderLink LinkOf(const DeletedProfile& listed, bool folders_read, const std::map<std::string, std::string>& id_to_folder) {
  if (!folders_read) return FolderLink::kNotRead;
  const auto found = id_to_folder.find(listed.id);
  return found != id_to_folder.end() && found->second == listed.folder ? FolderLink::kLinked : FolderLink::kUnlinked;
}

Existence ExistenceOf(const DeletedProfile& listed, bool folder_is_a_profile, const std::optional<std::string>& its_id, FolderLink link) {
  if (!folder_is_a_profile) {
    return Existence::kGone;
  }
  if (link == FolderLink::kNotRead) {
    return Existence::kUnknown;  // the Hub's list of folders is not read: whether this folder is that Profile's is not decided
  }
  if (link == FolderLink::kUnlinked) {
    return Existence::kGone;  // a folder of the same name that the Hub never linked to this id (kept apart, or a newer Profile): the deleted Profile is gone, and the folder is not it
  }
  if (!its_id) {
    return Existence::kUnknown;  // it exists and its id cannot be read: not decided, never guessed
  }
  return *its_id == listed.id ? Existence::kStillThere : Existence::kGone;  // another id in that folder: a new Profile reused the name
}

std::vector<std::string> CoverableDeletedIds(const DeletedList& list) {
  std::vector<std::string> ids;
  for (const DeletedProfile& p : list) {
    if (!p.waiting && !p.purged) ids.push_back(p.id);
  }
  return ids;
}

bool MarkPurged(DeletedList* list, const std::vector<std::string>& ids) {
  bool changed = false;
  for (DeletedProfile& p : *list) {
    if (!p.purged && std::find(ids.begin(), ids.end(), p.id) != ids.end()) {
      p.purged = true;
      changed = true;
    }
  }
  return changed;
}

bool CleanUpPurged(DeletedList* list, bool both_stores_truncated) {
  if (!both_stores_truncated) return false;
  const size_t before = list->size();
  list->erase(std::remove_if(list->begin(), list->end(), [](const DeletedProfile& p) { return p.purged; }), list->end());
  return list->size() != before;
}

bool AnyPurgedWaiting(const DeletedList& list) {
  return std::any_of(list.begin(), list.end(), [](const DeletedProfile& p) { return p.purged; });
}

ReconcilePlan PlanReconcile(const DeletedList& list, const std::function<Existence(const DeletedProfile&)>& existence) {
  ReconcilePlan plan;
  for (const DeletedProfile& p : list) {
    if (p.purged) continue;  // nothing of it is left on the Hub: only the stores' logs are owed a truncation
    switch (existence(p)) {
      case Existence::kStillThere:
        plan.unmark.push_back(p);
        break;
      case Existence::kGone:
        plan.forget.push_back(p);
        break;
      case Existence::kUnknown:
        plan.later.push_back(p);
        break;
    }
  }
  return plan;
}

}  // namespace crescent
