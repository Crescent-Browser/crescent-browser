// Copyright 2026 Crescent Authors. MIT License.
// Live Folders that a program fills: see live_script_state.h.
#include "crescent/live_script_state.h"

#include <algorithm>
#include <utility>

#include "base/i18n/time_formatting.h"
#include "base/json/values_util.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "components/prefs/pref_service.h"
#include "crescent/folder_registry.h"
#include "crescent/link_file_routes.h"
#include "crescent/workspace_registry.h"
#include "url/gurl.h"
#include <native/core/config/links_map.h>

namespace crescent {

const std::string* LiveScriptIdOf(const base::DictValue& record) {
  const std::string* id = record.FindString(kLiveScriptKey);
  return id && !id->empty() ? id : nullptr;
}

std::string FolderOfLiveScript(const base::DictValue& folders, std::string_view entry_id) {
  const base::ListValue* list = folders.FindList("folders");
  if (!list) return std::string();
  for (const base::Value& value : *list) {
    const base::DictValue* record = value.GetIfDict();
    if (!record) continue;
    const std::string* script = LiveScriptIdOf(*record);
    const std::string* folder = record->FindString("id");
    if (script && folder && *script == entry_id) return *folder;
  }
  return std::string();
}

std::vector<std::string> LiveScriptIdsOfFolders(const base::DictValue& folders, const std::set<std::string>& folder_ids) {
  std::vector<std::string> ids;
  const base::ListValue* list = folders.FindList("folders");
  if (!list) return ids;
  for (const base::Value& value : *list) {
    const base::DictValue* record = value.GetIfDict();
    if (!record) continue;
    const std::string* script = LiveScriptIdOf(*record);
    const std::string* folder = record->FindString("id");
    if (script && folder && folder_ids.contains(*folder) && std::ranges::find(ids, *script) == ids.end()) ids.push_back(*script);
  }
  return ids;
}

bool IsLiveScriptDismissed(const base::ListValue& dismissed, std::string_view entry_id) {
  for (const base::Value& value : dismissed) {
    if (value.is_string() && value.GetString() == entry_id) return true;
  }
  return false;
}

bool DismissLiveScript(base::ListValue& dismissed, std::string_view entry_id) {
  if (entry_id.empty() || IsLiveScriptDismissed(dismissed, entry_id)) return false;
  dismissed.Append(std::string(entry_id));
  if (dismissed.size() > kMaxDismissedLiveScripts) {
    base::ListValue kept;
    const size_t drop = dismissed.size() - kMaxDismissedLiveScripts;
    size_t index = 0;
    for (base::Value& value : dismissed) {
      if (index++ >= drop) kept.Append(std::move(value));
    }
    dismissed = std::move(kept);
  }
  return true;
}

bool UndismissLiveScript(base::ListValue& dismissed, std::string_view entry_id) {
  const size_t before = dismissed.size();
  dismissed.EraseIf([&](const base::Value& value) { return value.is_string() && value.GetString() == entry_id; });
  return dismissed.size() != before;
}

std::vector<std::string> LiveScriptIdsOfSpace(const base::DictValue& folders, std::string_view space_id) {
  std::set<std::string> in_space;
  if (const base::ListValue* list = folders.FindList("folders")) {
    for (const base::Value& value : *list) {
      const base::DictValue* record = value.GetIfDict();
      const std::string* id = record ? record->FindString("id") : nullptr;
      const std::string* space = record ? record->FindString("space_id") : nullptr;
      if (id && space && *space == space_id) in_space.insert(*id);
    }
  }
  return LiveScriptIdsOfFolders(folders, in_space);
}

void DismissLiveScripts(PrefService* prefs, const std::vector<std::string>& entry_ids) {
  if (entry_ids.empty()) return;
  base::ListValue dismissed = prefs->GetList(kLiveScriptDismissedPref).Clone();
  bool changed = false;
  for (const std::string& entry_id : entry_ids) changed = DismissLiveScript(dismissed, entry_id) || changed;
  if (changed) prefs->SetList(kLiveScriptDismissedPref, std::move(dismissed));
}

bool LiveEntryIsForProfile(const config::LiveFolderEntry& entry, std::string_view profile_name) {
  return entry.profile.empty() || config::SameName(entry.profile, profile_name);
}

std::string LiveSpaceIdOf(const base::DictValue& registry, std::string_view space_name) {
  for (const config::SpaceName& space : SpaceNamesFromRegistry(registry)) {
    if (!space.id.empty() && HasRealSpaceID(registry, space.id) && config::SameName(space.name, space_name)) return space.id;
  }
  return std::string();
}

bool OffersLiveEntry(const config::LiveFolderEntry& entry, std::string_view profile_name, const base::DictValue& registry, const base::DictValue& folders,
                     std::string_view space_id) {
  return !entry.inert && LiveEntryIsForProfile(entry, profile_name) && FolderOfLiveScript(folders, entry.id).empty() && !space_id.empty() &&
         LiveSpaceIdOf(registry, entry.space) == space_id;
}

LiveFoldersEnsured EnsureLiveScriptFolders(const std::vector<config::LiveFolderEntry>& entries, std::string_view profile_name, const base::ListValue& dismissed,
                                           const base::DictValue& registry, base::DictValue& folders, bool* changed) {
  LiveFoldersEnsured out;
  if (changed) *changed = false;
  for (const config::LiveFolderEntry& entry : entries) {
    if (!LiveEntryIsForProfile(entry, profile_name)) continue;
    // One folder for an id: one that is there is the entry's (it follows the entry whatever the person called it), and one the person deleted is not made again.
    if (!FolderOfLiveScript(folders, entry.id).empty() || IsLiveScriptDismissed(dismissed, entry.id)) continue;
    const std::string where = "live." + entry.id + ": ";
    if (entry.inert) {
      out.problems[entry.id] = where + entry.status;
      continue;
    }
    const std::string space_id = LiveSpaceIdOf(registry, entry.space);
    if (space_id.empty()) {
      out.problems[entry.id] = where + "no Space named " + entry.space + " in this Profile";
      continue;
    }
    base::DictValue draft = folders.Clone();
    const std::optional<std::string> made = CreateSidebarFolder(draft, registry, space_id, base::UTF8ToUTF16(entry.name));
    if (!made) {
      out.problems[entry.id] = where + "the folder could not be made";
      continue;
    }
    for (base::Value& value : *draft.FindList("folders")) {
      base::DictValue* record = value.GetIfDict();
      const std::string* id = record ? record->FindString("id") : nullptr;
      if (!id || *id != *made) continue;
      record->Set(kLiveScriptKey, entry.id);
      record->Set(kLiveItemsKey, base::ListValue());
    }
    folders = std::move(draft);
    out.made.push_back(entry.id);
    if (changed) *changed = true;
  }
  return out;
}

std::vector<config::LiveStoredItem> LiveStoredItemsOf(const base::DictValue& record) {
  std::vector<config::LiveStoredItem> items;
  const base::ListValue* list = record.FindList(kLiveItemsKey);
  if (!list) return items;
  for (const base::Value& value : *list) {
    config::LiveStoredItem item;
    if (value.is_string()) {
      item.identity = value.GetString();  // early builds stored identities only
    } else if (const base::DictValue* dict = value.GetIfDict()) {
      const std::string* identity = dict->FindString("id");
      const std::string* url = dict->FindString("url");
      const std::string* title = dict->FindString("title");
      if (!identity || !url) continue;
      item.identity = *identity;
      item.url = *url;
      if (title) item.title = *title;
    } else {
      continue;
    }
    items.push_back(std::move(item));
  }
  return items;
}

std::vector<config::LiveItem> LiveItemsToShow(const std::vector<config::LiveItem>& items) {
  std::vector<config::LiveItem> shown;
  for (const config::LiveItem& item : items) {
    const GURL url(item.url);
    if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.has_username() || url.has_password()) continue;
    config::LiveItem next;
    next.url = url.spec();
    const std::string title = item.title.empty() ? std::string(url.host()) : item.title;
    next.title = std::string(base::TruncateUTF8ToByteSize(title, config::kMaxLiveItemTitleBytes));
    shown.push_back(std::move(next));
  }
  return shown;
}

std::vector<std::string> LiveClosedOf(const base::DictValue& record) {
  std::vector<std::string> closed;
  if (const base::ListValue* list = record.FindList(kLiveClosedKey)) {
    for (const base::Value& value : *list) {
      if (value.is_string()) closed.push_back(value.GetString());
    }
  }
  return closed;
}

std::vector<std::string> LiveRowsOf(const base::DictValue& record) {
  std::vector<std::string> rows;
  if (!LiveScriptIdOf(record)) return rows;
  for (const config::LiveStoredItem& item : config::LiveItemsNotClosed(LiveStoredItemsOf(record), LiveClosedOf(record))) rows.push_back(item.identity);
  return rows;
}

std::vector<std::string> LiveRowsOfFolder(const base::DictValue& folders, std::string_view folder_id) {
  const base::DictValue* record = folder_id.empty() ? nullptr : FindSidebarFolder(folders, folder_id);
  return record ? LiveRowsOf(*record) : std::vector<std::string>();
}

bool CloseLiveItem(base::DictValue& folders, const std::string& identity) {
  base::ListValue* list = folders.FindList("folders");
  if (!list || identity.empty()) return false;
  bool changed = false;
  for (base::Value& value : *list) {
    base::DictValue* record = value.GetIfDict();
    if (!record || (!record->FindString(kLiveFeedKey) && !record->FindString(kLiveScriptKey))) continue;
    const std::vector<config::LiveStoredItem> items = LiveStoredItemsOf(*record);
    if (std::ranges::find(items, identity, &config::LiveStoredItem::identity) == items.end()) continue;
    const std::vector<std::string> closed = LiveClosedOf(*record);
    if (std::ranges::find(closed, identity) != closed.end()) continue;
    base::ListValue next;
    for (const std::string& each : closed) next.Append(each);
    next.Append(identity);
    record->Set(kLiveClosedKey, std::move(next));
    changed = true;
  }
  return changed;
}

std::optional<LiveApplied> ApplyLiveItems(base::DictValue& folders, std::string_view folder_id, const std::vector<config::LiveItem>& items, const std::set<std::string>& own_urls,
                                          base::Time now, const std::function<std::string(const std::string& url)>& identity_for, const std::set<std::string>& held) {
  base::ListValue* list = folders.FindList("folders");
  if (!list) return std::nullopt;
  for (base::Value& value : *list) {
    base::DictValue* record = value.GetIfDict();
    const std::string* id = record ? record->FindString("id") : nullptr;
    if (!id || *id != folder_id) continue;
    LiveApplied applied;
    if (const std::string* space = record->FindString("space_id")) applied.space_id = *space;
    applied.plan = config::PlanLiveAnswer(LiveStoredItemsOf(*record), items, own_urls, identity_for, held);
    base::ListValue stored;
    for (const config::LiveStoredItem& item : applied.plan.items) {
      stored.Append(base::DictValue().Set("id", item.identity).Set("url", item.url).Set("title", item.title));
    }
    record->Set(kLiveItemsKey, std::move(stored));
    applied.closed = LiveClosedOf(*record);
    base::ListValue still_closed;
    for (const std::string& identity : config::LiveClosedAfter(applied.closed, applied.plan)) still_closed.Append(identity);
    if (still_closed.empty()) {
      record->Remove(kLiveClosedKey);
    } else {
      record->Set(kLiveClosedKey, std::move(still_closed));
    }
    record->Set(kLiveUpdatedKey, base::TimeToValue(now));
    return applied;
  }
  return std::nullopt;
}

LiveRunAnswer ReadLiveRun(const ScriptResult& result, size_t max_items) {
  LiveRunAnswer answer;
  if (!result.started) {
    answer.started = false;
    answer.what = result.FailureText(ScriptKind::kLiveFolder);
    if (answer.what.empty()) answer.what = "did not start";
    return answer;
  }
  if (!result.ok()) {
    answer.what = result.FailureText(ScriptKind::kLiveFolder);
    if (answer.what.empty()) answer.what = "did not end well";
    return answer;
  }
  config::LiveOutput output = config::ReadLiveOutput(result.out, max_items);
  if (!output.ok) {
    answer.what = output.problem;
    return answer;
  }
  answer.ok = true;
  answer.output = std::move(output);
  return answer;
}

std::string LiveClockText(base::Time time) {
  const std::u16string clock = base::TimeFormatTimeOfDayWithHourClockType(time, base::k24HourClock, base::kDropAmPm);
  base::Time::Exploded then;
  base::Time::Exploded today;
  time.LocalExplode(&then);
  base::Time::Now().LocalExplode(&today);
  if (then.year == today.year && then.month == today.month && then.day_of_month == today.day_of_month) return base::UTF16ToUTF8(clock);
  return base::UTF16ToUTF8(base::TimeFormatShortDate(time)) + " " + base::UTF16ToUTF8(clock);
}

namespace {
std::map<std::string, LiveRunState>& States() {
  static base::NoDestructor<std::map<std::string, LiveRunState>> states;
  return *states;
}

// The clock of a schedule: milliseconds of TimeTicks.
int64_t ScheduleTime(base::TimeTicks ticks) { return (ticks - base::TimeTicks()).InMilliseconds(); }
}  // namespace

LiveRunState& LiveRunStateOf(const std::string& folder_id) { return States()[folder_id]; }

const LiveRunState* FindLiveRunState(const std::string& folder_id) {
  const auto found = States().find(folder_id);
  return found == States().end() ? nullptr : &found->second;
}

void ResetLiveRunStatesForTesting() { States().clear(); }

bool BeginLiveRun(const std::string& folder_id, bool force, base::TimeTicks now, base::TimeDelta every) {
  return config::BeginLiveSchedule(States()[folder_id].schedule, force, ScheduleTime(now), every.InMilliseconds());
}

void EndLiveRun(const std::string& folder_id, bool ok, base::TimeTicks now, base::TimeDelta every, base::Time at, const std::string& failure) {
  LiveRunState& state = States()[folder_id];
  config::EndLiveSchedule(state.schedule, ok, ScheduleTime(now), every.InMilliseconds());
  state.ran = at;
  if (ok) {
    state.failure.clear();
    state.ok = at;
    return;
  }
  state.failure = failure;
}

void AbandonLiveRun(const std::string& folder_id) { config::AbandonLiveSchedule(States()[folder_id].schedule); }

void MakeLiveRunDue(const std::string& folder_id) { config::MakeLiveScheduleDue(States()[folder_id].schedule); }

bool SetLiveRunInput(const std::string& folder_id, const std::string& input) {
  LiveRunState& state = States()[folder_id];
  if (!config::SetLiveScheduleInput(state.schedule, input)) return false;
  state.failure.clear();
  return true;
}

std::string LiveFailureSentence(const LiveRunAnswer& answer, const std::string& folder_name, const std::string& program, base::Time at, base::Time updated, const LiveClock& clock) {
  config::LiveFailure failure;
  failure.folder = folder_name;
  failure.program = program;
  failure.what = answer.what;
  failure.started = answer.started;
  failure.at = clock(at);
  if (!updated.is_null()) failure.updated = clock(updated);
  return config::LiveFailureText(failure);
}

LiveTaken TakeLiveRun(const std::string& folder_id, const std::string& folder_name, base::Time updated, const std::string& program, size_t max_items, base::TimeDelta every,
                      base::TimeTicks ticks, base::Time at, const ScriptResult& result, const LiveClock& clock) {
  LiveTaken taken;
  const LiveRunAnswer answer = ReadLiveRun(result, max_items);
  if (!answer.ok) {
    taken.words = LiveFailureSentence(answer, folder_name, program, at, updated, clock);
    EndLiveRun(folder_id, /*ok=*/false, ticks, every, at, taken.words);
    return taken;
  }
  taken.ok = true;
  taken.shown = LiveItemsToShow(answer.output.items);
  EndLiveRun(folder_id, /*ok=*/true, ticks, every, at, std::string());
  LiveRunState& state = LiveRunStateOf(folder_id);
  state.items = static_cast<int>(taken.shown.size());
  state.skipped = static_cast<int>(answer.output.skipped + (answer.output.items.size() - taken.shown.size()));
  return taken;
}

std::string LiveNotUpdatingText(const base::DictValue& record, const config::LiveFolderEntry* entry, std::string_view profile_name, std::string_view refusal) {
  const std::string* id = LiveScriptIdOf(record);
  if (!id) return std::string();
  if (!entry) return "Not updating: live-folders.toml has no [live." + *id + "]";
  if (!LiveEntryIsForProfile(*entry, profile_name)) return "Not updating: [live." + *id + "] is for the Profile " + entry->profile;
  if (entry->inert) return "Not updating: " + entry->status;
  if (!refusal.empty()) return "Not updating: " + std::string(refusal);
  return std::string();
}

LiveNotice NoticeOfLiveFolder(const base::DictValue& record, const config::LiveFolderEntry* entry, std::string_view profile_name, const LiveRunState* state,
                              std::string_view refusal) {
  LiveNotice notice;
  if (!LiveScriptIdOf(record)) return notice;
  notice.tooltip = LiveNotUpdatingText(record, entry, profile_name, refusal);
  if (!notice.tooltip.empty()) return notice;  // a folder that is not run has no failure to tell: what it says is why
  const bool ever_loaded = record.Find(kLiveUpdatedKey) != nullptr;
  if (state && !state->failure.empty() && config::ShowsLiveFailureMark(ever_loaded, state->schedule.failures)) {
    notice.mark = true;
    notice.tooltip = state->failure;
  }
  return notice;
}

}  // namespace crescent
