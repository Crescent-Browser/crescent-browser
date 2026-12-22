// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_methods.h"

#include <algorithm>
#include <initializer_list>
#include <string>

#include "crescent/mod_api_permissions.h"
#include "crescent/workspace_registry.h"
#include <native/core/config/mod_api_refusals.h>
#include <native/core/config/openable_address.h>

namespace crescent {

ActiveSpaceMemory::ActiveSpaceMemory() = default;
ActiveSpaceMemory::~ActiveSpaceMemory() = default;

ThemeContext::ThemeContext() = default;
ThemeContext::ThemeContext(const ThemeContext& other) : key(other.key), look(other.look.Clone()) {}
ThemeContext& ThemeContext::operator=(const ThemeContext& other) {
  if (this != &other) {
    key = other.key;
    look = other.look.Clone();
  }
  return *this;
}
ThemeContext::ThemeContext(ThemeContext&&) = default;
ThemeContext& ThemeContext::operator=(ThemeContext&&) = default;
ThemeContext::~ThemeContext() = default;

ModTab::ModTab() = default;
ModTab::ModTab(const ModTab&) = default;
ModTab& ModTab::operator=(const ModTab&) = default;
ModTab::ModTab(ModTab&&) = default;
ModTab& ModTab::operator=(ModTab&&) = default;
ModTab::~ModTab() = default;

ModPin::ModPin() = default;
ModPin::ModPin(const ModPin&) = default;
ModPin& ModPin::operator=(const ModPin&) = default;
ModPin::ModPin(ModPin&&) = default;
ModPin& ModPin::operator=(ModPin&&) = default;
ModPin::~ModPin() = default;

ModFolder::ModFolder() = default;
ModFolder::ModFolder(const ModFolder&) = default;
ModFolder& ModFolder::operator=(const ModFolder&) = default;
ModFolder::ModFolder(ModFolder&&) = default;
ModFolder& ModFolder::operator=(ModFolder&&) = default;
ModFolder::~ModFolder() = default;

ModApiResult::ModApiResult() = default;
ModApiResult::ModApiResult(ModApiResult&&) = default;
ModApiResult& ModApiResult::operator=(ModApiResult&&) = default;
ModApiResult::~ModApiResult() = default;

namespace {

ModApiResult Failed(std::string error) {
  ModApiResult result;
  result.error = std::move(error);
  return result;
}

ModApiResult Answer(base::Value value) {
  ModApiResult result;
  result.ok = true;
  result.values.Append(std::move(value));
  return result;
}

ModApiResult BadArguments(std::string_view method, std::string_view what) {
  return Failed("BAD_ARGUMENTS: crescent." + std::string(method) + " takes " + std::string(what));
}

// ---- tabs, pins, folders and switching Space (PR 16) ----

ModApiResult Nothing() {
  ModApiResult result;
  result.ok = true;
  return result;
}

ModApiResult NoSuch(const char* what) { return Failed(std::string("NOT_AVAILABLE: there is no such ") + what); }

// The Spaces a mod is told of. An id that is not one of them (a draft, the Space being made) is told as none.
std::vector<std::string> KnownSpaces(ModApiBackend* backend) {
  std::vector<std::string> ids;
  for (const base::Value& space : backend->SpacesList()) {
    if (const std::string* id = space.GetDict().FindString("id")) ids.push_back(*id);
  }
  return ids;
}

bool Has(const std::vector<std::string>& ids, const std::string& id) { return std::ranges::find(ids, id) != ids.end(); }

std::string Told(const std::vector<std::string>& ids, const std::string& id) { return Has(ids, id) ? id : std::string(); }

// The one optional object a method takes, with no key but `keys`. Null when none was given; false when the arguments are not that.
bool ReadObject(const base::ListValue& args, std::initializer_list<std::string_view> keys, const base::DictValue** object) {
  *object = nullptr;
  if (args.size() > 1) return false;
  if (args.empty() || args[0].is_none()) return true;
  if (!args[0].is_dict()) return false;
  *object = &args[0].GetDict();
  for (const auto [key, value] : **object) {
    if (std::ranges::find(keys, std::string_view(key)) == keys.end()) return false;
  }
  return true;
}

// A key of that object: absent or null leaves `out` as it was; false when it is of another type.
bool ReadText(const base::DictValue* object, std::string_view key, std::optional<std::string>* out) {
  const base::Value* value = object ? object->Find(key) : nullptr;
  if (!value || value->is_none()) return true;
  if (!value->is_string()) return false;
  *out = value->GetString();
  return true;
}

bool ReadNumber(const base::DictValue* object, std::string_view key, std::optional<int>* out) {
  const base::Value* value = object ? object->Find(key) : nullptr;
  if (!value || value->is_none()) return true;
  if (!value->is_int()) return false;
  *out = value->GetInt();
  return true;
}

bool ReadFlag(const base::DictValue* object, std::string_view key, std::optional<bool>* out) {
  const base::Value* value = object ? object->Find(key) : nullptr;
  if (!value || value->is_none()) return true;
  if (!value->is_bool()) return false;
  *out = value->GetBool();
  return true;
}

ModApiResult TabsList(std::string_view method, const base::ListValue& args, ModApiBackend* backend) {
  const base::DictValue* query = nullptr;
  std::optional<std::string> space;
  std::optional<int> window;
  if (!ReadObject(args, {"space", "windowId"}, &query) || !ReadText(query, "space", &space) || !ReadNumber(query, "windowId", &window)) {
    return BadArguments(method, "at most one argument, {space, windowId}");
  }
  const std::vector<std::string> spaces = KnownSpaces(backend);
  if (space && !Has(spaces, *space)) return NoSuch("Space");
  if (window) {
    // Which window is meant is settled before its tabs are looked at: one with nothing to list gives an empty list, never another's tabs.
    const ModApiBackend::ActiveSpaceAnswer meant = backend->SpacesGetActive(*window);
    if (meant.kind == ModApiBackend::ActiveSpaceAnswer::Kind::kNoWindow) return NoSuch("window");
    window = meant.window_id;
  }
  const std::vector<ModTab> tabs = backend->Tabs();
  base::ListValue list;
  for (const ModTab& tab : tabs) {
    if (window && tab.window_id != *window) continue;
    // A Favorite is in every Space.
    if (space && !tab.favorite && tab.space != *space) continue;
    list.Append(base::DictValue()
                    .Set("tabId", tab.tab_id)
                    .Set("windowId", tab.window_id)
                    .Set("spaceId", Told(spaces, tab.space))
                    .Set("pinned", tab.pinned || tab.favorite)
                    .Set("folderId", tab.folder)
                    .Set("split", tab.split));
  }
  return Answer(base::Value(std::move(list)));
}

ModApiResult TabsGetSpace(std::string_view method, const base::ListValue& args, ModApiBackend* backend) {
  if (args.size() != 1 || !args[0].is_int()) return BadArguments(method, "one argument, a tab's number");
  for (const ModTab& tab : backend->Tabs()) {
    if (tab.tab_id != args[0].GetInt()) continue;
    const std::string space = Told(KnownSpaces(backend), tab.space);
    return space.empty() ? Nothing() : Answer(base::Value(space));
  }
  return NoSuch("tab");
}

ModApiResult PinsList(std::string_view method, const base::ListValue& args, ModApiBackend* backend) {
  const base::DictValue* query = nullptr;
  std::optional<std::string> space;
  if (!ReadObject(args, {"space"}, &query) || !ReadText(query, "space", &space)) return BadArguments(method, "at most one argument, {space}");
  const std::vector<std::string> spaces = KnownSpaces(backend);
  if (space && !Has(spaces, *space)) return NoSuch("Space");
  const std::vector<ModPin> pins = backend->Pins();
  base::ListValue list;
  for (const bool favorites : {true, false}) {
    for (const ModPin& pin : pins) {
      if (pin.favorite != favorites) continue;
      if (space && !pin.favorite && pin.space != *space) continue;
      list.Append(base::DictValue()
                      .Set("id", pin.id)
                      .Set("title", pin.name.empty() ? pin.title : pin.name)
                      .Set("url", pin.url)
                      .Set("spaceId", Told(spaces, pin.space))
                      .Set("folderId", pin.folder)
                      .Set("favorite", pin.favorite));
    }
  }
  return Answer(base::Value(std::move(list)));
}

ModApiResult FoldersList(std::string_view method, const base::ListValue& args, ModApiBackend* backend) {
  const base::DictValue* query = nullptr;
  std::optional<std::string> space;
  if (!ReadObject(args, {"space"}, &query) || !ReadText(query, "space", &space)) return BadArguments(method, "at most one argument, {space}");
  const std::vector<std::string> spaces = KnownSpaces(backend);
  if (space && !Has(spaces, *space)) return NoSuch("Space");
  base::ListValue list;
  for (const ModFolder& folder : backend->Folders()) {
    if (space && folder.space != *space) continue;
    // A draft's folders are no one's yet.
    if (!Has(spaces, folder.space)) continue;
    list.Append(base::DictValue()
                    .Set("id", folder.id)
                    .Set("name", folder.name_from_page ? std::string("Live Folder") : folder.name)
                    .Set("spaceId", folder.space)
                    .Set("parentId", folder.parent));
  }
  return Answer(base::Value(std::move(list)));
}

// What stands between a mod and any change, after its arguments are known to be right and before anything they name is looked for.
std::optional<ModApiResult> MayNotAct(ModApiBackend* backend) {
  if (!backend->MayAct()) {
    return Failed("LIMIT: a mod may change at most " + std::to_string(config::kModActionsPerWindow) + " things in " + std::to_string(config::kModActionWindowMs / 1000) + " seconds");
  }
  if (backend->Busy()) return Failed("BUSY: a window is asking which page a split is to show; try again when it has its answer");
  return std::nullopt;
}

ModApiResult TabsOpen(std::string_view method, const base::ListValue& args, const config::ModApiCaller& caller, ModApiBackend* backend) {
  const base::DictValue* object = nullptr;
  std::optional<std::string> url;
  std::optional<std::string> space;
  std::optional<bool> active;
  if (!ReadObject(args, {"url", "space", "active"}, &object) || !ReadText(object, "url", &url) || !ReadText(object, "space", &space) || !ReadFlag(object, "active", &active) || !url) {
    return BadArguments(method, "one argument, {url, space, active}");
  }
  // Never a script, a file, a data address, a page of the browser or of an extension. The address is not repeated in the error.
  if (!config::IsOpenableAddress(*url) || !backend->MayOpen(*url)) return BadArguments(method, "an http or https address, with no user name or password, that is not too long");
  if (std::optional<ModApiResult> refused = MayNotAct(backend)) return std::move(*refused);
  const ModApiBackend::ActiveSpaceAnswer window = backend->SpacesGetActive(kModApiWindowIdCurrent);
  if (window.kind == ModApiBackend::ActiveSpaceAnswer::Kind::kNoWindow) return NoSuch("window");
  if (space && !Has(KnownSpaces(backend), *space)) return NoSuch("Space");
  // With a Create a Space panel open, nothing may be selected and nothing may go to the Space being made: the tab goes, behind, to the Space the panel was opened
  // from, or to the one asked for, and the window is left as it is.
  if (window.draft && (active.value_or(false) || (!space && window.space.empty()))) return Failed("BUSY: a window is making a Space; try again when it has");
  // Selecting a tab of another Space switches the window to it, which is spaces.switch's to allow.
  const bool elsewhere = space && *space != window.space;
  const bool activate = !window.draft && active.value_or(!elsewhere);
  if (elsewhere && activate) {
    const config::ModApiVerdict verdict = config::CheckModApiCall(caller, "spaces.switch");
    if (!verdict.allowed) return Failed(verdict.message);
  }
  const int tab_id = backend->OpenTab(*url, space.value_or(window.space), activate);
  if (tab_id < 0) return Failed("NOT_AVAILABLE: the browser would not open that address");
  backend->Acted();
  return Answer(base::Value(tab_id));
}

bool CanBePinned(const std::string& url) {
  if (!config::IsOpenableAddress(url) || url.size() > config::kMaxPinAddressBytes) return false;
  // No user name or password: what stands between "//" and the path has no "@".
  const size_t host_at = url.find("//") + 2;
  const size_t at = url.find('@', host_at);
  return at == std::string::npos || at > url.find_first_of("/?#\\", host_at);
}

ModApiResult PinsAdd(std::string_view method, const base::ListValue& args, ModApiBackend* backend) {
  const base::DictValue* object = nullptr;
  std::optional<int> tab_id;
  std::optional<std::string> folder;
  if (!ReadObject(args, {"tabId", "folder"}, &object) || !ReadNumber(object, "tabId", &tab_id) || !ReadText(object, "folder", &folder) || !tab_id) {
    return BadArguments(method, "one argument, {tabId, folder}");
  }
  if (std::optional<ModApiResult> refused = MayNotAct(backend)) return std::move(*refused);
  // One sentence for every tab that cannot be pinned, whatever the reason, so that pins.write alone tells nothing about a tab.
  const auto cannot = [] { return Failed("NOT_AVAILABLE: there is no tab that can be pinned under that number"); };
  const std::vector<ModTab> tabs = backend->Tabs();
  const auto found = std::ranges::find(tabs, *tab_id, &ModTab::tab_id);
  if (found == tabs.end()) return cannot();
  const ModTab& tab = *found;
  if (!tab.split.empty() || tab.grouped || tab.pinned || tab.favorite) return cannot();
  // A pin keeps an address and opens it again, so what tabs.open would not open is not kept either: what the tab shows, what is loaded in it and what would be saved.
  if (!CanBePinned(tab.url) || !CanBePinned(tab.saved_url) || (!tab.committed_url.empty() && !CanBePinned(tab.committed_url))) return cannot();
  if (!Has(KnownSpaces(backend), tab.space)) return cannot();
  if (folder) {
    const std::vector<ModFolder> folders = backend->Folders();
    const auto in = std::ranges::find(folders, *folder, &ModFolder::id);
    if (in == folders.end() || in->space != tab.space) return cannot();
  }
  const std::string pin = backend->PinTab(tab.tab_id, tab.space, folder.value_or(std::string()));
  if (pin.empty()) return cannot();
  backend->Acted();
  return Answer(base::Value(pin));
}

ModApiResult SpacesSwitch(std::string_view method, const base::ListValue& args, ModApiBackend* backend) {
  if (args.empty() || args.size() > 2 || !args[0].is_string()) return BadArguments(method, "a Space's id and, if wanted, a window's number");
  int window_id = kModApiWindowIdCurrent;
  if (args.size() == 2 && !args[1].is_none()) {
    if (!args[1].is_int()) return BadArguments(method, "a Space's id and, if wanted, a window's number");
    window_id = args[1].GetInt();
  }
  if (std::optional<ModApiResult> refused = MayNotAct(backend)) return std::move(*refused);
  const ModApiBackend::ActiveSpaceAnswer window = backend->SpacesGetActive(window_id);
  if (window.kind == ModApiBackend::ActiveSpaceAnswer::Kind::kNoWindow) return NoSuch("window");
  const std::string& space = args[0].GetString();
  if (!Has(KnownSpaces(backend), space)) return NoSuch("Space");
  // Already there: nothing to change, and nothing counted.
  if (!window.draft && window.space == space) return Nothing();
  if (!backend->SwitchSpace(window.window_id, space)) return Failed("NOT_AVAILABLE: the window cannot switch Space now");
  backend->Acted();
  return Nothing();
}

// widgets.set(id, {text, badge, tooltip, tone}): the shape is judged here; which widgets there are, the limits and the rate are the source's (mod_widgets.h).
// The arguments of widgets.set. Empty when they are some, else what the method takes. A size is asked before a string is copied.
std::string ReadWidgetArguments(const base::ListValue& args, config::ModWidgetContent* content) {
  constexpr char kShape[] = "a widget's id and {text, badge, tooltip, tone}";
  if (args.size() != 2 || !args[0].is_string() || args[0].GetString().size() > config::kMaxModWidgetIdBytes || !args[1].is_dict()) return kShape;
  bool has_text = false;
  for (const auto [key, value] : args[1].GetDict()) {
    const size_t most = config::ModWidgetFieldBytes(key);
    if (most == 0 || !value.is_string()) return kShape;
    if (value.GetString().size() > most) return "a shorter " + key;
    if (key == "text") {
      content->text = value.GetString();
      has_text = true;
    } else if (key == "badge") {
      content->badge = value.GetString();
    } else if (key == "tooltip") {
      content->tooltip = value.GetString();
    } else {
      const std::optional<config::WidgetTone> tone = config::WidgetToneFromName(value.GetString());
      if (!tone) return "a tone of \"normal\", \"accent\" or \"warn\"";
      content->tone = *tone;
    }
  }
  return has_text ? std::string() : std::string(kShape);
}

ModApiResult WidgetsSet(std::string_view method, const base::ListValue& args, ModApiBackend* backend) {
  config::ModWidgetContent content;
  if (const std::string wanted = ReadWidgetArguments(args, &content); !wanted.empty()) {
    std::string limit = backend->WidgetsRefused();
    return limit.empty() ? BadArguments(method, wanted) : Failed(std::move(limit));
  }
  std::string error = backend->WidgetsSet(args[0].GetString(), std::move(content));
  if (!error.empty()) return Failed(std::move(error));
  return Nothing();
}

// Nothing of a call is held while pages/ is read: the caller asks again.
constexpr char kPagesNotReady[] = "BUSY: your pages are still being read";

}  // namespace

base::ListValue SpacesListValue(const base::DictValue& registry, std::string_view profile_dir) {
  base::ListValue spaces;
  if (registry.empty() || !IsValidWorkspaceRegistry(registry)) return spaces;
  for (const base::Value& value : *registry.FindList("spaces")) {
    const base::DictValue& record = value.GetDict();
    if (IsDraftSpaceRecord(record)) continue;
    const auto text = [&record](const char* key) {
      const std::string* found = record.FindString(key);
      return found ? *found : std::string();
    };
    spaces.Append(base::DictValue().Set("id", text("id")).Set("name", text("name")).Set("icon", text("icon")).Set("profile", std::string(profile_dir)));
  }
  return spaces;
}

base::DictValue SpacesActiveChangedValue(int window_id, std::string_view space_id) {
  return base::DictValue().Set("windowId", window_id).Set("spaceId", std::string(space_id));
}

ModApiResult RunModApi(std::string_view method, const base::ListValue& args, const config::ModApiCaller& caller, ModApiBackend* backend) {
  // First, and for every method: a caller that may not use the API gets the refusal and nothing else is done.
  const config::ModApiVerdict verdict = config::CheckModApiCall(caller, method);
  if (!verdict.allowed) return Failed(verdict.message);

  if (method == "theme.get") {
    if (!args.empty()) return BadArguments(method, "no arguments");
    return Answer(base::Value(backend->ThemeGet()));
  }
  if (method == "spaces.list") {
    if (!args.empty()) return BadArguments(method, "no arguments");
    return Answer(base::Value(backend->SpacesList()));
  }
  if (method == "spaces.getActive") {
    if (args.size() > 1) return BadArguments(method, "at most one argument, a window's number");
    int window_id = kModApiWindowIdCurrent;
    if (!args.empty() && !args[0].is_none()) {
      if (!args[0].is_int()) return BadArguments(method, "a window's number");
      window_id = args[0].GetInt();
    }
    const ModApiBackend::ActiveSpaceAnswer answer = backend->SpacesGetActive(window_id);
    if (answer.kind == ModApiBackend::ActiveSpaceAnswer::Kind::kNoWindow) return Failed("NOT_AVAILABLE: there is no such window");
    if (answer.kind == ModApiBackend::ActiveSpaceAnswer::Kind::kNoSpaces) {
      ModApiResult result;
      result.ok = true;  // no value: a window that has no Spaces is not an error
      return result;
    }
    return Answer(base::Value(answer.space));
  }
  if (method == "tabs.list") return TabsList(method, args, backend);
  if (method == "tabs.getSpace") return TabsGetSpace(method, args, backend);
  if (method == "tabs.open") return TabsOpen(method, args, caller, backend);
  if (method == "pins.list") return PinsList(method, args, backend);
  if (method == "pins.add") return PinsAdd(method, args, backend);
  if (method == "folders.list") return FoldersList(method, args, backend);
  if (method == "spaces.switch") return SpacesSwitch(method, args, backend);
  // ---- pages ----
  if (method == "pages.list") {
    if (!args.empty()) return BadArguments(method, "no arguments");
    if (!backend->PagesReady()) return Failed(kPagesNotReady);
    return Answer(base::Value(backend->PagesList()));
  }
  if (method == "pages.setSection") {
    if (args.size() != 3 || !args[0].is_string() || !args[1].is_string() || !args[2].is_dict()) return BadArguments(method, "a page's name, a section's id and the data");
    if (!backend->PagesReady()) return Failed(kPagesNotReady);
    std::string error = backend->PagesSetSection(args[0].GetString(), args[1].GetString(), args[2].GetDict());
    if (!error.empty()) return Failed(std::move(error));
    ModApiResult result;
    result.ok = true;
    return result;
  }
  // ---- widgets ----
  if (method == "widgets.set") return WidgetsSet(method, args, backend);
  // An event, or a method of a version this Crescent does not have.
  return Failed("NOT_AVAILABLE: crescent." + std::string(method) + " is not a method of this version of chrome.crescent");
}

std::string ActiveSpaceMemory::Resolve(const base::DictValue& registry, int window_id, std::string_view active) {
  if (active.empty()) {
    Forget(window_id);
    return std::string();
  }
  if (!IsDraftSpaceId(registry, active)) {
    by_window_[window_id] = std::string(active);
    return std::string(active);
  }
  // A draft: the Space the window showed before it, when that is known.
  const auto before = by_window_.find(window_id);
  if (before == by_window_.end()) return std::string();
  if (!HasRealSpaceID(registry, before->second)) {
    by_window_.erase(before);  // deleted while the panel was open
    return std::string();
  }
  return before->second;
}

void ActiveSpaceMemory::Forget(int window_id) { by_window_.erase(window_id); }

bool ThemeChangedFor(std::map<std::string, base::DictValue>& last, const std::vector<ThemeContext>& now, bool baseline) {
  bool changed = false;
  for (const ThemeContext& context : now) {
    const auto before = last.find(context.key);
    if (before != last.end() && before->second != context.look) changed = true;
  }
  last.clear();
  for (const ThemeContext& context : now) last.emplace(context.key, context.look.Clone());
  return changed && !baseline;
}

bool ActiveSpaceTold(const std::string* before, const std::string& now) { return before ? *before != now : !now.empty(); }

bool ModApiWindowListed(const ModApiWindowFacts& facts) {
  return facts.in_this_profile && !facts.off_the_record && facts.normal_type && !facts.delete_scheduled && !facts.closing_all;
}

int FirstListedWindow(const std::vector<ModApiWindowFacts>& windows) {
  for (size_t i = 0; i < windows.size(); ++i) {
    if (ModApiWindowListed(windows[i])) return static_cast<int>(i);
  }
  return -1;
}

std::vector<std::string> EventRecipients(std::string_view event, const std::vector<std::pair<std::string, config::ModApiCaller>>& callers) {
  std::vector<std::string> recipients;
  const std::string_view method = ModApiMethodOfEvent(event);
  if (method.empty()) return recipients;
  for (const auto& [id, caller] : callers) {
    if (config::CheckModApiCall(caller, method).allowed) recipients.push_back(id);
  }
  return recipients;
}

}  // namespace crescent
