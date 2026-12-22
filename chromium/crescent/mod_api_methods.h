// Copyright 2026 Crescent Authors. MIT License.
// What each method of chrome.crescent, version 1, answers, and who gets each event (v0.2 step 7, PR 15; docs/plans/v0.2/themes-boosts-mods.md, B2). Pure: it works on values
// (base::Value) and an interface to what the browser knows (ModApiBackend), so the smoke can run every method, as every kind of caller, against a stand-in; the real backend is
// in mod_api_backend.cc and the extension functions that call this are mod_api_theme.h and mod_api_spaces.h.
//
// Every method asks the gate first (native/core/config/mod_api_gate.h) and does nothing else when it says no, so a caller that may not use the API never reaches the backend.
#ifndef CRESCENT_MOD_API_METHODS_H_
#define CRESCENT_MOD_API_METHODS_H_

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/values.h"
#include <native/core/config/mod_api_gate.h>
#include <native/core/config/mod_widgets.h>

namespace crescent {

// A tab of a listed window, with what the methods answer and decide from. The addresses are never answered to a mod by tabs.list: they are what pins.add is judged by.
struct ModTab {
  ModTab();
  ModTab(const ModTab&);
  ModTab& operator=(const ModTab&);
  ModTab(ModTab&&);
  ModTab& operator=(ModTab&&);
  ~ModTab();
  int tab_id = -1;  // chrome.tabs' id
  int window_id = -1;
  std::string space;  // empty for a Favorite, and in a window with no Spaces
  std::string folder;
  std::string split;
  std::string id;             // the id a pin of it has (pins.list's id)
  std::string url;            // the address the tab shows
  std::string committed_url;  // the address of the page that is loaded; empty when none is
  std::string saved_url;      // the address pinning it now would save with the pin (a tab that was a pin keeps its earlier one)
  bool pinned = false;
  bool favorite = false;
  bool grouped = false;  // in a tab group
};

struct ModPin {
  ModPin();
  ModPin(const ModPin&);
  ModPin& operator=(const ModPin&);
  ModPin(ModPin&&);
  ModPin& operator=(ModPin&&);
  ~ModPin();
  std::string id;
  std::string space;
  std::string folder;
  std::string url;    // saved with the pin; empty when nothing is
  std::string title;  // kept with that address; empty when none is
  std::string name;   // what the person called it; empty for the page's title
  bool favorite = false;
};

struct ModFolder {
  ModFolder();
  ModFolder(const ModFolder&);
  ModFolder& operator=(const ModFolder&);
  ModFolder(ModFolder&&);
  ModFolder& operator=(ModFolder&&);
  ~ModFolder();
  std::string id;
  std::string name;
  std::string space;
  std::string parent;
  // The name is a page's text (a Live Folder still called what its feed's title was): a mod is told "Live Folder".
  bool name_from_page = false;
};

// What the browser knows. The real one reads the Profile (mod_api_backend.cc), and the smoke's is a stand-in.
class ModApiBackend {
 public:
  // The answer of spaces.getActive.
  struct ActiveSpaceAnswer {
    enum class Kind {
      kSpace,     // `space` is the window's active Space
      kNoSpaces,  // the window has no Spaces (Private, Guest, or no registry): no value
      kNoWindow,  // there is no such window, or it is not a normal one of this Profile
    };
    Kind kind = Kind::kNoWindow;
    std::string space;
    int window_id = -1;  // the window that was meant
    // A Create a Space panel is open: the window really shows the Space being made, and `space` is the one it came from (none, when that is not known).
    bool draft = false;
  };

  virtual ~ModApiBackend() = default;
  // The look of the Profile's shown Space: {version, scheme, variables}.
  virtual base::DictValue ThemeGet() = 0;
  // The Profile's Spaces, as spaces.list says them.
  virtual base::ListValue SpacesList() = 0;
  // `window_id`: a window's number (kWindowIdCurrent: the most recently used normal window of the Profile).
  virtual ActiveSpaceAnswer SpacesGetActive(int window_id) = 0;

  // The tabs of the listed windows of the Profile (ModApiWindowListed), the most recently used window first, each in its strip's order.
  virtual std::vector<ModTab> Tabs() = 0;
  // The Profile's pins, in the sidebar's order, and its folders, in the order they are kept. Nothing read for a mod changes anything.
  virtual std::vector<ModPin> Pins() = 0;
  virtual std::vector<ModFolder> Folders() = 0;

  // Acting. Whether the address, as the browser reads it, is one a mod may have opened: http or https, no user name or password, not too long.
  virtual bool MayOpen(const std::string& url) = 0;
  // Whether the caller may change something now (ModActionLimit), and a change it made.
  virtual bool MayAct() = 0;
  virtual void Acted() = 0;
  // A window of the Profile is asking which page a split is to show, so nothing may be changed under it. Only listed windows are looked at.
  virtual bool Busy() = 0;
  // A new tab in the most recently used listed window: its number, or -1 when the browser would not load the address. `space` may be empty (a window with no Spaces).
  virtual int OpenTab(const std::string& url, const std::string& space, bool active) = 0;
  // Pins the tab into `folder` (empty: the top of its Space) of `space`. The pin's id when it is now pinned there; empty when it is not.
  virtual std::string PinTab(int tab_id, const std::string& space, const std::string& folder) = 0;
  // Shows the Space in a listed window.
  virtual bool SwitchSpace(int window_id, const std::string& space) = 0;

  // ---- pages ----
  // Whether pages/ has been read. Until it has, a call of pages is refused.
  virtual bool PagesReady() = 0;
  // The pages that have a section of the calling mod, and those sections only: [{name, title, sections: [{id}]}].
  virtual base::ListValue PagesList() = 0;
  // Fills one `mod` section of the calling mod. Empty when taken, else the error ("<CODE>: <sentence>").
  virtual std::string PagesSetSection(const std::string& page, const std::string& section, const base::DictValue& data) = 0;

  // ---- widgets ----
  // Fills one of the widgets the calling mod declares. Empty when taken, else the error ("<CODE>: <sentence>").
  virtual std::string WidgetsSet(const std::string& widget_id, config::ModWidgetContent content) = 0;
  // A widgets.set that is not one: counted against the mod's rate all the same. Empty, or the LIMIT error.
  virtual std::string WidgetsRefused() = 0;
};

// chrome.windows.WINDOW_ID_CURRENT, the value a missing windowId means.
inline constexpr int kModApiWindowIdCurrent = -2;

// What a method gave: `ok` with `values` (the arguments of the callback; empty for "no value"), or an error text (the refusal's own, "<CODE>: <sentence>").
struct ModApiResult {
  ModApiResult();
  ModApiResult(ModApiResult&&);
  ModApiResult& operator=(ModApiResult&&);
  ~ModApiResult();
  bool ok = false;
  base::ListValue values;
  std::string error;
};

// Runs `method` ("spaces.list": no "crescent.") with `args`, for `caller`. The gate answers first. A name that is not a method (an event, one of a later version) is
// "NOT_AVAILABLE: ..." even for a caller the gate allows. Wrong arguments are "BAD_ARGUMENTS: ...".
ModApiResult RunModApi(std::string_view method, const base::ListValue& args, const config::ModApiCaller& caller, ModApiBackend* backend);

// The Spaces of a registry (the Profile's `crescent.workspace_registry`) as spaces.list says them: [{id, name, icon, profile}], in the registry's order, leaving out a draft
// Space (the one being made, which the person has not saved) and giving nothing for a registry that is not valid. `profile_dir` is the Profile's folder name.
base::ListValue SpacesListValue(const base::DictValue& registry, std::string_view profile_dir);

// {windowId, spaceId}: what spaces.onActiveChanged carries.
base::DictValue SpacesActiveChangedValue(int window_id, std::string_view space_id);

// The Space a window is reported in, one rule for spaces.getActive and for spaces.onActiveChanged. A window's active Space is a draft while its Create a Space panel is
// open (the panel switches the window to the Space it is making, which spaces.list does not have). A draft is reported as the Space the window showed before (the last one
// this was told for that window), so neither answer ever names an id that spaces.list lacks and opening or cancelling the panel changes nothing a mod sees. When the Space
// before is not known, or is gone from the registry (it was deleted in another window while the panel was open), there is none to report. Creating the Space ends the draft: the window is then reported in the new Space, which is a change.
class ActiveSpaceMemory {
 public:
  ActiveSpaceMemory();
  ~ActiveSpaceMemory();
  ActiveSpaceMemory(const ActiveSpaceMemory&) = delete;
  ActiveSpaceMemory& operator=(const ActiveSpaceMemory&) = delete;

  // `active` is the window's active Space ("" when it has none), `registry` the Profile's. Returns the Space to report ("" for none) and remembers it.
  std::string Resolve(const base::DictValue& registry, int window_id, std::string_view active);
  // A window that is gone.
  void Forget(int window_id);
  size_t size() const { return by_window_.size(); }

 private:
  std::map<int, std::string> by_window_;
};

// One context of an extension that hears theme.onChanged, and the look it has now: a page (the look of its tab's Space, or of its window's active Space for a side panel) or the
// extension's service worker (the look of the Profile, taken from its regular windows). `key` names the context for as long as it lives.
struct ThemeContext {
  ThemeContext();
  // base::DictValue is not copyable: a copy of a context clones its look.
  ThemeContext(const ThemeContext& other);
  ThemeContext& operator=(const ThemeContext& other);
  ThemeContext(ThemeContext&&);
  ThemeContext& operator=(ThemeContext&&);
  ~ThemeContext();
  std::string key;
  base::DictValue look;
};

// Whether theme.onChanged is to be sent to an extension: true when the look of any of its contexts (`now`) is not the one that context was last given (`last`, updated to `now`; a
// context that is gone is forgotten). A context seen for the first time is only taken: it has asked for no look yet, and what `theme.get()` gives it is noted when it asks
// (ModApiEvents::NoteTheme), so a change after that is told and a page that opens is not. The event has no argument. It says only that
// the look of at least one context may have changed: one event reaches every page of an extension, and the pages may be in differently themed Spaces, so each page asks
// theme.get() and gets the look of its own. `baseline` only takes `now` as what was last given and says false.
bool ThemeChangedFor(std::map<std::string, base::DictValue>& last, const std::vector<ThemeContext>& now, bool baseline);

// Whether spaces.onActiveChanged is told of a window: `before` is the Space last seen for it ("" for none; null when the window was not seen), `now` the Space it is reported in
// now. A window that has gone from a Space to none (the Space it was in, and was reported in while a draft was open, was deleted) is told, with an empty spaceId; a window that is
// new and has no Space is not.
bool ActiveSpaceTold(const std::string* before, const std::string& now);

// What the browser tells of one window, for the rule of which windows a script may see (ModApiWindowListed).
struct ModApiWindowFacts {
  // The window is of this Profile itself: a Private or Guest window is of another one.
  bool in_this_profile = false;
  bool off_the_record = false;
  bool normal_type = false;
  bool delete_scheduled = false;
  bool closing_all = false;
};

// The windows a script may be told of, and that give the Profile its look: open normal windows of the regular Profile. Never a Private or Guest window, so that focusing one
// changes no answer and no event.
bool ModApiWindowListed(const ModApiWindowFacts& facts);

// The first listed window of `windows`, which are in the order most recently used first: its index, or -1.
int FirstListedWindow(const std::vector<ModApiWindowFacts>& windows);

// Which of `callers` (an extension id and what the gate sees of it) get `event` ("crescent.spaces.onChanged"): those the gate allows the event's method, in the order given.
std::vector<std::string> EventRecipients(std::string_view event, const std::vector<std::pair<std::string, config::ModApiCaller>>& callers);

}  // namespace crescent

#endif  // CRESCENT_MOD_API_METHODS_H_
