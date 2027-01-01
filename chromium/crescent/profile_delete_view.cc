// Copyright 2026 Crescent Authors. MIT License.
// Deleting a Profile: the dialog and what follows a yes (docs/plans/profile-settings-parity.md, decisions A1 to A3; docs/plans/profile-delete-and-snooze-integration.md). The rules that are
// pure (the typed name, the sentence, the choice for Spaces, what to do when the send before the delete keeps failing) are profile_delete_policy.h.
#include "crescent/profile_delete.h"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_metrics.h"
#include "chrome/browser/profiles/profile_statistics.h"
#include "chrome/browser/profiles/profile_statistics_common.h"
#include "chrome/browser/profiles/profile_statistics_factory.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/profiles/profiles_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/webui/profile_helper.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "crescent/folder_registry.h"
#include "crescent/mac_sync.h"
#include "crescent/move_to_policy.h"
#include "crescent/phone_sync.h"
#include "crescent/removal_ledger.h"
#include "crescent/removal_markers.h"
#include "crescent/removal_prefs.h"
#include "crescent/window_pins.h"
#include "chrome/browser/sessions/session_restore.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include <set>
#include "crescent/phone_sync_collector.h"
#include "crescent/profile_delete_policy.h"
#include "crescent/settings_profile_counts.h"
#include "crescent/space_menu.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_registry.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/ui_util.h"
#include "ui/base/models/combobox_model.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/models/simple_combobox_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/mojom/ui_base_types.mojom-shared.h"
#include "ui/gfx/color_palette.h"
#include "ui/base/base_window.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/combobox/combobox.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/window/dialog_delegate.h"
#include "url/gurl.h"
#if defined(USE_AURA)
#include "ui/aura/window_tracker.h"
#endif

namespace crescent {
namespace {

constexpr int kDialogWidth = 480;
constexpr int kDialogInset = 20;
constexpr base::TimeDelta kStatisticsWait = base::Seconds(4);
constexpr base::TimeDelta kHubWait = base::Seconds(30);  // for the Hub to let go of what was moved out of the Profile
constexpr base::TimeDelta kMoveWait = base::Seconds(45);  // the watchdog of a move (space_menu.cc) is shorter: it rolls the move back first

// The window a deletion was started from, kept while the deletion runs and for minutes after it. On Aura a gfx::NativeWindow is a plain pointer that dangles when the window closes, so the window
// is tracked there and this is null from then on.
class StartedFrom {
 public:
  explicit StartedFrom(gfx::NativeWindow window) {
#if defined(USE_AURA)
    if (window) tracker_->Add(window);
#else
    window_ = window;
#endif
  }
  gfx::NativeWindow get() const {
#if defined(USE_AURA)
    return tracker_->windows().empty() ? nullptr : tracker_->windows().front().get();
#else
    return window_;
#endif
  }

 private:
#if defined(USE_AURA)
  std::shared_ptr<aura::WindowTracker> tracker_ = std::make_shared<aura::WindowTracker>();
#else
  gfx::NativeWindow window_;
#endif
};

// The window a note is shown on. The one the dialog came from, while it is still there and showing: a hand-over may have hidden it (the Spaces moved to another Profile's window and the person
// is looking at that one), and a window of a Profile that was unloaded or deleted since has no view to show a dialog in (asking one for its view is a fatal check). Then the window that is
// showing; none when there is none.
gfx::NativeWindow UsableParent(gfx::NativeWindow parent) {
  bool is_browser_window = false, parent_usable = false;
  gfx::NativeWindow visible = gfx::NativeWindow();  // (a plain pointer on Aura: it has no value of its own)
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    ui::BaseWindow* base_window = window->GetWindow();
    if (!base_window) return true;
    if (parent && base_window->GetNativeWindow() == parent) {
      is_browser_window = true;
      parent_usable = !window->IsDeleteScheduled() && base_window->IsVisible();
    } else if (!visible && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->IsDeleteScheduled() && base_window->IsVisible()) {
      visible = base_window->GetNativeWindow();
    }
    return true;
  });
  if (parent_usable) return parent;
  if (!is_browser_window && parent) {
    // Not a browser window (the Profile picker, a dialog): usable while its widget is open and showing.
    views::Widget* widget = views::Widget::GetWidgetForNativeWindow(parent);
    if (widget && !widget->IsClosed() && widget->IsVisible()) return parent;
  }
  return visible;
}

void ShowNote(gfx::NativeWindow parent, const std::u16string& title, const std::u16string& message) {
  parent = UsableParent(parent);
  if (!parent) return;
  auto model = ui::DialogModel::Builder()
                   .SetTitle(title)
                   .AddParagraph(ui::DialogModelLabel(message))
                   .AddOkButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"OK"))
                   .Build();
  constrained_window::ShowBrowserModal(std::move(model), parent);
}

}  // namespace

void ShowProfileNote(gfx::NativeWindow parent, const std::u16string& title, const std::u16string& message) {
  ShowNote(parent, title, message);
}

namespace {

Profile* LoadedAt(const base::FilePath& path) {
  auto* manager = g_browser_process->profile_manager();
  return manager ? manager->GetProfileByPath(path) : nullptr;
}

std::vector<BrowserWindowInterface*> NormalWindowsOf(Profile* profile) {
  std::vector<BrowserWindowInterface*> windows;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetProfile() == profile && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->IsDeleteScheduled() && window->GetTabStripModel()) {
      windows.push_back(window);
    }
    return true;
  });
  return windows;
}

std::vector<ui::SimpleComboboxModel::Item> ComboItems(const std::vector<std::u16string>& labels) {
  std::vector<ui::SimpleComboboxModel::Item> items;
  for (const std::u16string& label : labels) items.emplace_back(label);
  return items;
}

// Whether the Profile's registry of Spaces and its folders can be read and written (what a move into it needs).
bool CanTakeSpaces(Profile* profile) {
  if (!profile || profile->IsOffTheRecord()) return false;
  PrefService* prefs = profile->GetPrefs();
  return HasWritableWorkspaceRegistry(prefs) && HasWritableSidebarFolders(prefs);
}

// The Profile's id for the Hub as it stands: nothing for one that was never read for it (nothing to tell the core of).
std::string SyncIdOf(Profile* profile) {
  const std::string id = profile ? profile->GetPrefs()->GetString(kProfileSyncIdPref) : std::string();
  return base::Uuid::ParseLowercase(id).is_valid() ? id : std::string();
}

// ---------------------------------------------------------- deletions in progress --

// The Profiles whose deletion has been confirmed, from the yes until it is certain or called off, by folder. No Space moves into one (it would be deleted with it), and none counts toward
// "is this the last Profile" (profile_delete_policy.h).
InProgress& Deletions() {
  static base::NoDestructor<InProgress> deletions;
  return *deletions;
}

// Holds one Profile's place in Deletions() for as long as it is alive: the flow and the deletion hand it on, and the last one to let go ends it, however the deletion ended.
class DeletionToken {
 public:
  explicit DeletionToken(std::string folder) : folder_(std::move(folder)) {}
  ~DeletionToken() { Deletions().End(folder_); }
  DeletionToken(const DeletionToken&) = delete;
  DeletionToken& operator=(const DeletionToken&) = delete;

 private:
  std::string folder_;
};

std::shared_ptr<DeletionToken> BeginDeletion(const base::FilePath& path) {
  const std::string folder = path.BaseName().AsUTF8Unsafe();
  return Deletions().Begin(folder) ? std::make_shared<DeletionToken>(folder) : nullptr;
}

// Whether the Profile may be deleted as far as the others go: the Profiles that could still be used, not counting those being deleted, include another one.
bool OthersRemain() {
  auto* manager = g_browser_process->profile_manager();
  if (!manager) return false;
  std::vector<ProfileFacts> facts;
  for (ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    const base::FilePath path = entry->GetPath();
    facts.push_back({path.BaseName().AsUTF8Unsafe(), entry->IsOmitted(), entry->IsEphemeral(), IsProfileDirectoryMarkedForDeletion(path)});
  }
  return CanDeleteProfile(ProfilesThatCount(facts, Deletions()));
}

// ------------------------------------------------------------------ after the yes --

// The send before the delete (step 0), then the delete, handed to phone sync so that it is forgotten in the record once it is certain.
class Deleting : public std::enable_shared_from_this<Deleting> {
 public:
  // `token`: the Profile's place among the deletions in progress, kept until the deletion is certain or called off. `unchanged`, when given, says whether the Profile still holds what the person
  // confirmed (nothing arrived since): asked after the send, immediately before the delete, of the Profile as it is loaded then (it may have been unloaded and loaded again since the yes: the
  // windows that kept it loaded are gone once its Spaces have moved). `moved`: the dialog has moved its Spaces.
  Deleting(gfx::NativeWindow parent, base::FilePath path, std::shared_ptr<DeletionToken> token, std::function<bool(Profile*)> unchanged, bool moved, base::OnceCallback<void(bool)> done)
      : parent_(parent), path_(std::move(path)), token_(std::move(token)), unchanged_(std::move(unchanged)), moved_(moved), done_(std::move(done)) {}

  void Start() {
    mac_sync::WhenLibraryIsKnown(base::BindOnce(&Deleting::AfterLibrary, shared_from_this()));
  }

 private:
  // One rule, whoever holds the Hub, connected or not, signed in or not: a Profile stays while something that was moved out of it is not over (removal_markers.h: HoldsMovedThings), by this dialog or before. Not one that is
  // only on this computer: nobody waits to hear of it.
  void AfterLibrary(mac_sync::Library library) {
    library_ = library;
    if (!library_.syncs || library_.Has(path_.BaseName().AsUTF8Unsafe()) == false) {
      Send();
      return;
    }
    profiles::LoadProfileAsync(path_, base::BindOnce([](std::shared_ptr<Deleting> self, Profile* profile) {
      // (Its windows may have gone with its Spaces: it stays loaded until the deletion begins.)
      self->keep_alive_ = profile ? ScopedProfileKeepAlive::TryAcquire(profile, ProfileKeepAliveOrigin::kProfileCreationFlow) : nullptr;
      if (!self->keep_alive_) {
        self->Finish(false);
        return;
      }
      FlushPinSync();  // (a pin that left a moment ago has its marker)
      if (!self->library_.hub) mac_sync::MacSync::Get()->SyncNow();
      self->Send();
    }, shared_from_this()));
  }

  bool HoldsMoves() const {
    return keep_alive_ && removals::HoldsMovedThings(ReadRemovalMarkers(keep_alive_->profile()->GetPrefs()), [](const std::string& id) { return RemovalLedger::Get()->IsEnded(id); });
  }

  void Send() {
    // Sent first, so that a page moved into the Profile a moment ago, and never sent, is not left to the Profile that is deleted.
    phone_sync::PhoneSync::Get()->SendBeforeDeletion(path_, base::BindOnce(&Deleting::AfterSend, shared_from_this()));
  }

  void AfterSend(BeforeDelete what, const std::string& error) {
    // A send that keeps failing does not stop the delete (docs/plans/profile-delete-and-snooze-integration.md, step 0): it goes on, and the person is told that phone sync is behind once the
    // Profile is gone.
    behind_ = what == BeforeDelete::kGoOnBehind;
    WaitForMoves(base::TimeTicks::Now() + kHubWait);
  }

  void WaitForMoves(base::TimeTicks until) {
    if (!HoldsMoves()) {
      Delete();
      return;
    }
    // (Nothing to wait for while nobody can be told.)
    if (Kept() == ProfileKept::kSignedOut || Kept() == ProfileKept::kSyncOff || base::TimeTicks::Now() > until) {
      Keep();
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&Deleting::WaitForMoves, shared_from_this(), until), base::Milliseconds(250));
  }

  ProfileKept Kept() const {
    if (library_.hub) return phone_sync::PhoneSync::Get()->view().kind == phone_sync::View::Kind::kOff ? ProfileKept::kSyncOff : ProfileKept::kNotYet;
    const auto* sync = mac_sync::MacSync::Get();
    return sync->SignedOut() ? ProfileKept::kSignedOut : sync->HubAnswers() ? ProfileKept::kNotYet : ProfileKept::kHubSilent;
  }

  void Keep() {
    ShowNote(parent_.get(), u"The Profile was not deleted", ProfileKeptNote(moved_, Kept(), library_.Name()));
    Finish(false);
  }

  void Delete() {
    Profile* profile = LoadedAt(path_);
    if (!profile) {
      profiles::LoadProfileAsync(path_, base::BindOnce(
                                            [](std::shared_ptr<Deleting> self, Profile* loaded) {
                                              if (!loaded) {
                                                self->Finish(false);
                                                return;
                                              }
                                              self->DeleteLoaded(loaded);
                                            },
                                            shared_from_this()));
      return;
    }
    DeleteLoaded(profile);
  }

  void DeleteLoaded(Profile* profile) {
    phone_sync::PhoneSync::Deletion deletion;
    deletion.path = path_;
    deletion.id = SyncIdOf(profile);
    deletion.folder = path_.BaseName().AsUTF8Unsafe();
    // The Profile goes on the host's list of deleted ones, on disk, first; only then does Chromium start closing its windows and (when they have closed) record the deletion. If the list cannot be
    // written the deletion does not start. The write is asynchronous, so what the Profile holds is read again in its reply, immediately before the delete (below), and not before the write.
    phone_sync::PhoneSync::Get()->NoteDeletionBeforeIt(
        deletion, base::BindOnce(
                      [](std::shared_ptr<Deleting> self, phone_sync::PhoneSync::Deletion deletion, bool listed) {
                        // The Profile is read again here, in this very task, and the delete is started in it: a Space, a folder or a pin that arrived since the person confirmed (a phone's apply round
                        // made it, a Space was moved in by a path that does not know of the deletion, a pin was made while the list was being written) is something they have not seen, so nothing
                        // is deleted. And nothing is deleted when the list could not be saved.
                        Profile* loaded = LoadedAt(self->path_);
                        const bool unchanged = !self->unchanged_ || (loaded && self->unchanged_(loaded));
                        const StartDelete may = MayStartDelete(listed, unchanged);
                        if (may != StartDelete::kYes) {
                          ShowNote(self->parent_.get(), u"The Profile was not deleted",
                                   may == StartDelete::kListNotSaved ? u"The list of deleted Profiles could not be saved, so nothing was deleted and nothing was changed. Check that this computer's disk is not full and try again."
                                                                      : u"Something was added to the Profile after you confirmed (a Space, a folder, a pin, an open page, a saved page or an imported page), so nothing was deleted. Open the dialog again to see what it holds now.");
                          phone_sync::PhoneSync::Get()->AbandonDeletion(deletion);
                          self->Finish(false);
                          return;
                        }
                        if (self->HoldsMoves()) {  // (something was moved out of it while it was waited for)
                          phone_sync::PhoneSync::Get()->AbandonDeletion(deletion);
                          self->Keep();
                          return;
                        }
                        self->keep_alive_.reset();
                        phone_sync::PhoneSync::Get()->ExpectDeletion(std::move(deletion), base::BindOnce(&Deleting::Outcome, self));
                        // Chromium closes the Profile's windows (a page whose "Leave site?" is answered Stay stops the delete), then marks the folder for deletion: the point at which phone sync is told.
                        webui::DeleteProfileAtPath(self->path_, ProfileMetrics::DELETE_PROFILE_SETTINGS);
                      },
                      shared_from_this(), deletion));
  }

  void Outcome(bool deleted) {
    if (!deleted) {
      ShowNote(parent_.get(), u"The Profile was not deleted", u"A page asked to stay open, so nothing was deleted. Any Spaces that were moved stay in the Profile they were moved to.");
    } else if (behind_) {
      // The window the delete was started from may be closing with the Profile. The person is told on the phone sync card in Settings, where it stays until they dismiss it, and in a window
      // they will see: the one the delete started from if it stays (the Profile picker, another Profile's window), else the first that opens.
      phone_sync::PhoneSync::Get()->SetNotice(BehindTitle() + u". " + BehindNote());
      TellBehind(parent_, path_, 0);
    }
    Finish(deleted);
  }

  // The window the delete started from, when it is not one that goes with the deleted Profile (a window of that Profile is closing; the picker and other Profiles' windows stay).
  static bool Survives(gfx::NativeWindow parent, const base::FilePath& deleted) {
    if (!parent) return false;
    for (BrowserWindowInterface* window : GetAllBrowserWindowInterfaces()) {
      if (window->GetWindow() && window->GetWindow()->GetNativeWindow() == parent) {
        return window->GetProfile()->GetPath() != deleted && !IsProfileDirectoryMarkedForDeletion(window->GetProfile()->GetPath());
      }
    }
    return views::Widget::GetWidgetForNativeWindow(parent) != nullptr;
  }

  // Tells the person in a window they will see, trying every two seconds for ten minutes: a delete from the picker alone has no browser window to show it on until one opens.
  static void TellBehind(StartedFrom parent, base::FilePath deleted, int attempt) {
    if (Survives(parent.get(), deleted)) {
      ShowNote(parent.get(), BehindTitle(), BehindNote());
      return;
    }
    for (BrowserWindowInterface* window : GetAllBrowserWindowInterfaces()) {
      if (window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->IsDeleteScheduled() && window->GetProfile()->GetPath() != deleted &&
          !IsProfileDirectoryMarkedForDeletion(window->GetProfile()->GetPath()) && window->GetWindow() && window->GetWindow()->IsVisible()) {
        ShowNote(window->GetWindow()->GetNativeWindow(), BehindTitle(), BehindNote());
        return;
      }
    }
    if (attempt < 300) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&Deleting::TellBehind, parent, std::move(deleted), attempt + 1), base::Seconds(2));
    }
  }

  void Finish(bool deleted) {
    token_.reset();  // certain or called off: no longer a deletion in progress
    if (done_) std::move(done_).Run(deleted);
  }

  StartedFrom parent_;
  base::FilePath path_;
  std::shared_ptr<DeletionToken> token_;
  std::function<bool(Profile*)> unchanged_;
  const bool moved_;
  base::OnceCallback<void(bool)> done_;
  mac_sync::Library library_;
  std::unique_ptr<ScopedProfileKeepAlive> keep_alive_;  // of a Profile that syncs, until its deletion begins
  bool behind_ = false;  // phone sync could not send before the delete
};

void RunDeletion(gfx::NativeWindow parent, const base::FilePath& path, std::shared_ptr<DeletionToken> token, std::function<bool(Profile*)> unchanged, bool moved, base::OnceCallback<void(bool)> done);

// ------------------------------------------------------------------ the dialog --

struct OtherProfile {
  base::FilePath path;
  std::u16string name;
};

// What the dialog shows and what a move would carry, read from the Profile. Read when the dialog opens and again when the person says yes: what changed in between (a Space a phone's apply
// round made, a pin) is shown again, never deleted unseen.
struct State {
  std::vector<std::string> spaces;
  size_t folders = 0;
  bool offers_choice = false;
  SpacesStay stay = SpacesStay::kNo;  // they hold something to move, and cannot be moved now (Flow::LookAtSync)
  TypedPages typed;  // the pages of its Spaces with typed text that would not go along
  ProfileCounts counts;
  Content content;  // what a move would carry and a delete would remove unseen: Spaces, folders and pins (Favorites are counted apart)
  bool operator==(const State&) const = default;
};

// The identities of the pins the browser keeps for the Profile, and of the pinned tabs its open windows hold.
std::set<std::string> KeptPins(Profile* profile) {
  std::set<std::string> kept;
  if (const std::optional<std::vector<RetainedPin>> pins = RetainedProfilePins(profile)) {
    for (const RetainedPin& pin : *pins) kept.insert(pin.identity);
  }
  return kept;
}
std::set<std::string> HeldPins(Profile* profile) {
  std::set<std::string> held;
  for (BrowserWindowInterface* window : NormalWindowsOf(profile)) {
    TabStripModel* model = window->GetTabStripModel();
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) held.insert(TabArchiveIdentity(model->GetWebContentsAt(i)));
  }
  return held;
}

State ReadState(Profile* profile) {
  State state;
  PrefService* prefs = profile->GetPrefs();
  const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
  if (!registry.empty() && IsValidWorkspaceRegistry(registry)) {
    for (const base::Value& value : *registry.FindList("spaces")) state.spaces.push_back(*value.GetDict().FindString("id"));
  }
  for (const std::string& space : state.spaces) state.typed.merge(TypedPagesOfSpace(profile, space));
  state.folders = prefs->GetDict(kSidebarFoldersPref).FindList("folders") ? prefs->GetDict(kSidebarFoldersPref).FindList("folders")->size() : 0;
  ProfileCounts& counts = state.counts;
  counts.spaces = state.spaces.empty() ? 1 : state.spaces.size();
  // Favorites are per Profile: no move carries them, so they are counted apart, said to be removed with the Profile, and never taken for something a move left behind.
  std::set<std::string> pin_ids;
  if (const std::optional<phone_sync::PinCounts> pins = phone_sync::CountProfilePins(profile)) {
    counts.pins = pins->pins;
    counts.favorites = pins->favorites;
    pin_ids = pins->pin_ids;
  }
  const std::vector<BrowserWindowInterface*> windows = NormalWindowsOf(profile);
  counts.windows_open = !windows.empty();
  bool real_tab = false;
  if (counts.windows_open) {
    // Today tabs, each once: a pinned tab is a copy of the Profile's pin in every window, and the pins are counted above.
    size_t today = 0;
    for (BrowserWindowInterface* window : windows) {
      TabStripModel* model = window->GetTabStripModel();
      for (int i = model->IndexOfFirstNonPinnedTab(); i < model->count(); ++i) {
        ++today;
        const GURL url = model->GetWebContentsAt(i)->GetLastCommittedURL();
        real_tab = real_tab || (url.is_valid() && !(url.SchemeIs("chrome") && url.host() == "newtab") && !url.is_empty());
      }
    }
    counts.open_tabs = today;
  }
  // A Profile with only an empty Home is not asked about its Spaces; anything in one (a pin, a folder, a page open) is, and so is a Profile whose pins are not known.
  // A Profile that holds a saved page (snapshot) cannot have its Spaces moved: a pin cannot be separated from its file, which stays in this Profile's folder. They are deleted with it, or the person
  // cancels and removes the saved pages first. Read again when the person says yes (the state is compared), so one taken meanwhile stops the move too.
  // The same for an imported page never opened: it is in the Profile's list of imported pages only, and a move would retire that list's records of the Space.
  state.content.snapshots = SnapshotIdsHeldBy(profile);
  state.content.imported = UnopenedImportedIdsHeldBy(profile);
  counts.snapshots = state.content.snapshots.size();
  counts.imported = state.content.imported.size();
  state.offers_choice = OffersToMoveSpaces(counts.spaces, SpacesHoldContent(counts.pins, state.folders, real_tab), counts.snapshots, counts.imported);
  // By identity, not by count: a pin replaced by another while the delete waits is something new.
  state.content.spaces.insert(state.spaces.begin(), state.spaces.end());
  if (state.spaces.empty()) state.content.spaces.insert("(an empty Home)");
  if (const base::ListValue* records = prefs->GetDict(kSidebarFoldersPref).FindList("folders")) {
    for (const base::Value& value : *records) {
      const base::DictValue* record = value.GetIfDict();
      if (const std::string* id = record ? record->FindString("id") : nullptr) state.content.folders.insert(*id);
    }
  }
  state.content.pins = std::move(pin_ids);
  // The pages open in the Profile's windows of every kind (a popup, an app window too), a Today page too: what the final check before the delete, and the check at the start of a move, compare (a Favorite is
  // the Profile's and counted apart; a New Tab page shows nothing).
  state.content.tabs = OpenPageIdentitiesHeldBy(profile, /*normal_windows_only=*/false);
  state.content.space_tabs = OpenPageIdentitiesHeldBy(profile, /*normal_windows_only=*/true);
  for (const auto& ext : extensions::ExtensionRegistry::Get(profile)->GenerateInstalledExtensionsSet()) {
    if (extensions::ui_util::ShouldDisplayInExtensionSettings(*ext)) ++counts.extensions;
  }
  return state;
}

// What is asked and shown, gathered before the dialog opens.
class Flow : public std::enable_shared_from_this<Flow> {
 public:
  Flow(gfx::NativeWindow parent, base::FilePath path, std::u16string intro) : parent_(parent), path_(std::move(path)), intro_(std::move(intro)) {}

  void Start() {
    self_ = shared_from_this();
    mac_sync::WhenLibraryIsKnown(base::BindOnce([](std::shared_ptr<Flow> self, mac_sync::Library library) {
      self->library_ = library;
      profiles::LoadProfileAsync(self->path_, base::BindOnce(&Flow::OnLoaded, self));
    }, self_));
  }

  const std::u16string& name() const { return name_; }
  const std::u16string& intro() const { return intro_; }
  const State& state() const { return state_; }
  const mac_sync::Library& library() const { return library_; }
  const std::vector<OtherProfile>& others() const { return others_; }
  size_t space_count() const { return state_.counts.spaces; }

  // The person typed the name and said yes. What the Profile holds now is read again: if it is not what the dialog showed, the dialog is shown again with what is there.
  // Who holds the Hub is read from the disk again first: this computer may have become it since.
  void Confirmed(const SpaceChoice& choice) {
    mac_sync::WhenLibraryIsKnown(base::BindOnce(&Flow::OnConfirmed, shared_from_this(), choice));
  }

 private:
  void OnConfirmed(const SpaceChoice& choice, mac_sync::Library library) {
    Profile* profile = profile_.get();
    if (!profile) return;
    library_ = library;
    State fresh = ReadState(profile);
    fresh.counts.passwords = state_.counts.passwords;
    LookAtSync(&fresh);
    if (!(fresh == state_)) {
      state_ = fresh;
      shown_ = false;
      self_ = shared_from_this();
      Show();
      return;
    }
    if (state_.offers_choice && choice.move && choice.profile < others_.size()) {
      target_ = others_[choice.profile].path;
      move_ids_ = state_.spaces;
      const std::optional<bool> there = library_.Has(target_.BaseName().AsUTF8Unsafe());
      if (there != true && library_.Has(path_.BaseName().AsUTF8Unsafe()) != false) {
        if (!parent_.get()) return;  // (no window to ask in any more)
        // Asked for itself: the dialog is about what is deleted, and this is about what is kept, and where.
        const std::u16string& to = others_[choice.profile].name;
        constrained_window::ShowBrowserModal(ui::DialogModel::Builder()
                                                 .SetTitle((space_count() == 1 ? u"Move the Space to " : u"Move the Spaces to ") + to + u"?")
                                                 .AddParagraph(ui::DialogModelLabel(LeavesTheLibrary(space_count() == 1 ? u"the Space" : u"the Spaces", to, /*made=*/false, there.has_value(), library_.Name())))
                                                 .AddOkButton(base::BindOnce(&Flow::Begin, shared_from_this()), ui::DialogModel::Button::Params().SetLabel(u"Move"))
                                                 .AddCancelButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Cancel"))
                                                 .OverrideDefaultButton(ui::mojom::DialogButton::kCancel)
                                                 .Build(),
                                             parent_.get());
        return;
      }
    }
    Begin();
  }

  void Begin() {
    // The last Profile is counted now, when the person says yes, and not when the dialog opened: two dialogs on the last two Profiles must not both pass, and a Profile an import is still
    // making is not one to stay with. A Profile the person is about to move Spaces into must not be one whose deletion has been confirmed since.
    if (!OthersRemain()) {
      Fail(LastProfileNote());
      return;
    }
    if (!target_.empty() && IsProfileBeingDeleted(target_)) {
      target_.clear();
      move_ids_.clear();
      Fail(u"The Profile the Spaces were to move to is being deleted, so nothing was deleted. Open the dialog again and choose another.");
      return;
    }
    token_ = BeginDeletion(path_);
    if (!token_) {
      Fail(u"This Profile is already being deleted.");
      return;
    }
    next_ = 0;
    MoveNext();
  }

  // A joined computer that cannot tell the Hub now: the Spaces are not moved (SpacesStay).
  void LookAtSync(State* state) const {
    const auto* sync = mac_sync::MacSync::Get();
    if (!state->offers_choice || !library_.syncs || library_.hub || library_.Has(path_.BaseName().AsUTF8Unsafe()) == false || sync->HubAnswers()) return;
    state->stay = sync->SignedOut() ? SpacesStay::kSignedOut : SpacesStay::kHubSilent;
    state->offers_choice = false;
  }

  void OnLoaded(Profile* profile) {
    auto* manager = g_browser_process->profile_manager();
    ProfileAttributesEntry* entry = manager && profile ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path_) : nullptr;
    if (!profile || !entry) {
      return;
    }
    keep_alive_ = ScopedProfileKeepAlive::TryAcquire(profile, ProfileKeepAliveOrigin::kProfileCreationFlow);
    profile_ = profile->GetWeakPtr();
    name_ = ProfileDisplayName(entry->GetLocalProfileName());
    state_ = ReadState(profile);
    LookAtSync(&state_);
    // The Profiles that can take Spaces: not this one, not one still being made or being deleted, and one whose registry can be read (a loaded one that can be edited, else the
    // Preferences file read: a registry that cannot be read means the move is not offered to that Profile).
    std::vector<OtherProfile> candidates;
    std::vector<base::FilePath> to_read;
    for (ProfileAttributesEntry* other : manager->GetProfileAttributesStorage().GetAllProfilesAttributesSortedForDisplay()) {
      const base::FilePath other_path = other->GetPath();
      if (other_path == path_ || other->IsOmitted() || other->IsEphemeral() || IsProfileDirectoryMarkedForDeletion(other_path) || IsProfileBeingDeleted(other_path)) continue;
      if (Profile* loaded = manager->GetProfileByPath(other_path)) {
        if (loaded->IsRegularProfile() && CanTakeSpaces(loaded)) candidates.push_back({other_path, ProfileDisplayName(other->GetLocalProfileName())});
      } else {
        candidates.push_back({other_path, ProfileDisplayName(other->GetLocalProfileName())});
        to_read.push_back(other_path);
      }
    }
    pending_others_ = std::move(candidates);
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
        base::BindOnce(
            [](std::vector<base::FilePath> paths) {
              std::vector<base::FilePath> readable;
              for (const base::FilePath& p : paths) {
                if (ReadProfileSpaceCount(p)) readable.push_back(p);
              }
              return readable;
            },
            std::move(to_read)),
        base::BindOnce(&Flow::OnOthersRead, shared_from_this()));
  }

  void OnOthersRead(std::vector<base::FilePath> readable) {
    for (OtherProfile& other : pending_others_) {
      const bool unloaded = !LoadedAt(other.path);
      if (!unloaded || std::find(readable.begin(), readable.end(), other.path) != readable.end()) others_.push_back(std::move(other));
    }
    pending_others_.clear();
    // The first is chosen when the dialog opens: for a Profile that syncs one that does too, so that its Spaces stay on the other computers.
    if (library_.Has(path_.BaseName().AsUTF8Unsafe()) != false)
      std::ranges::stable_partition(others_, [this](const OtherProfile& other) { return library_.Has(other.path.BaseName().AsUTF8Unsafe()) == true; });
    // The password store answers on its own time: the dialog waits for it a few seconds, and says so when it did not answer.
    if (Profile* profile = profile_.get()) {
      if (auto* statistics = ProfileStatisticsFactory::GetForProfile(profile)) {
        statistics->GatherStatistics(base::BindRepeating(&Flow::OnStatistics, weak_factory_.GetWeakPtr()));
      }
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&Flow::Show, weak_factory_.GetWeakPtr()), kStatisticsWait);
  }

  void OnStatistics(profiles::ProfileCategoryStats stats) {
    for (const profiles::ProfileCategoryStat& stat : stats) {
      if (stat.category == profiles::kProfileStatisticsPasswords && stat.count >= 0) {
        state_.counts.passwords = static_cast<size_t>(stat.count);
        Show();
        return;
      }
    }
  }

  void Show();
  void MoveNext();
  void Ready(size_t index, int polls, size_t last_held);
  void Move(size_t index);
  void OnMoved(size_t index, bool ok, const std::u16string& why);
  void Fail(const std::u16string& message) {
    token_.reset();  // called off: no longer a deletion in progress
    ShowNote(parent_.get(), u"The Profile was not deleted", message);
  }

  StartedFrom parent_;
  base::FilePath path_;
  std::u16string intro_;
  base::WeakPtr<Profile> profile_;
  std::unique_ptr<ScopedProfileKeepAlive> keep_alive_;
  std::u16string name_;
  State state_;
  mac_sync::Library library_;
  std::vector<OtherProfile> pending_others_, others_;
  bool shown_ = false;
  base::FilePath target_;           // where the Spaces go; empty: they are deleted with the Profile
  std::vector<std::string> move_ids_;
  size_t next_ = 0;
  bool stopped_ = false;
  bool page_arrived_ = false;  // a move was stopped because a page was opened after the person confirmed
  bool asked_for_window_ = false;
  std::shared_ptr<DeletionToken> token_;  // this Profile's place among the deletions in progress, from the yes until the deletion is certain or called off
  std::shared_ptr<Flow> self_;  // keeps the flow alive until the dialog (which holds it) is up
  base::WeakPtrFactory<Flow> weak_factory_{this};
};

class DeleteView : public views::View, public views::TextfieldController {
 public:
  DeleteView(std::shared_ptr<Flow> flow, views::DialogDelegate* dialog) : flow_(std::move(flow)), dialog_(dialog) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(4, kDialogInset, 8, kDialogInset), 10));
    layout->set_minimum_cross_axis_size(kDialogWidth);
    if (!flow_->intro().empty()) {
      auto* intro = AddChildView(std::make_unique<views::Label>(flow_->intro()));
      intro->SetMultiLine(true);
      intro->SetMaximumWidth(kDialogWidth - 2 * kDialogInset);
      intro->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    }
    if (flow_->state().offers_choice) {
      auto* question = AddChildView(std::make_unique<views::Label>(SpacesQuestion(flow_->space_count())));
      question->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      std::vector<std::u16string> others;
      for (const OtherProfile& other : flow_->others()) others.push_back(other.name);
      choice_ = AddChildView(std::make_unique<views::Combobox>(std::make_unique<ui::SimpleComboboxModel>(ComboItems(SpaceChoiceLabels(others)))));
      choice_->GetViewAccessibility().SetName(u"What happens to its Spaces");
      choice_->SetSelectedIndex(0);
      if (!flow_->state().typed.empty()) {
        auto* typed = AddChildView(std::make_unique<views::Label>(TypedTextNote(flow_->state().typed.size())));
        typed->SetMultiLine(true);
        typed->SetMaximumWidth(kDialogWidth - 2 * kDialogInset);
        typed->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      }
    }
    const bool cannot = !MayMoveSpaces(flow_->state().counts.snapshots, flow_->state().counts.imported);
    if (cannot || flow_->state().stay != SpacesStay::kNo) {
      auto* refusal = AddChildView(std::make_unique<views::Label>(cannot ? SpacesCannotMoveNote(flow_->state().counts.snapshots, flow_->state().counts.imported, /*deleting_a_profile=*/true)
                                                                         : SpacesStayNote(flow_->state().stay, flow_->library().Name())));
      refusal->SetMultiLine(true);
      refusal->SetMaximumWidth(kDialogWidth - 2 * kDialogInset);
      refusal->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    }
    auto* sentence = AddChildView(std::make_unique<views::Label>(ConfirmationText(flow_->state().counts)));
    sentence->SetMultiLine(true);
    sentence->SetMaximumWidth(kDialogWidth - 2 * kDialogInset);
    sentence->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    auto* ask = AddChildView(std::make_unique<views::Label>(u"Type “" + flow_->name() + u"” to confirm"));
    ask->SetMultiLine(true);
    ask->SetMaximumWidth(kDialogWidth - 2 * kDialogInset);
    ask->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    field_ = AddChildView(std::make_unique<views::Textfield>());
    field_->SetController(this);
    field_->GetViewAccessibility().SetName(u"Type the Profile’s name to confirm");
    field_->SetPlaceholderText(flow_->name());
  }

  views::View* InitiallyFocused() { return field_; }
  void Accept() {
    // The button is only enabled for the exact name; checked again here for a click that raced the typing.
    if (!TypedNameMatches(field_->GetText(), flow_->name())) return;
    const size_t index = choice_ ? choice_->GetSelectedIndex().value_or(flow_->others().size()) : flow_->others().size();
    flow_->Confirmed(DecodeSpaceChoice(flow_->state().offers_choice ? index : flow_->others().size(), flow_->others().size()));
  }

  // views::TextfieldController
  void ContentsChanged(views::Textfield*, const std::u16string& text) override {
    dialog_->SetButtonEnabled(ui::mojom::DialogButton::kOk, TypedNameMatches(text, flow_->name()));
  }

 private:
  std::shared_ptr<Flow> flow_;
  raw_ptr<views::DialogDelegate> dialog_;
  raw_ptr<views::Combobox> choice_ = nullptr;
  raw_ptr<views::Textfield> field_ = nullptr;
};

void Flow::Show() {
  if (shown_) return;
  const gfx::NativeWindow parent = parent_.get();
  if (!profile_ || !parent) {
    self_.reset();  // no window to ask in any more: the flow, and the Profile it keeps loaded, end here
    return;
  }
  shown_ = true;
  auto self = shared_from_this();
  auto dialog = std::make_unique<views::DialogDelegate>();
  dialog->SetTitle(u"Delete the Profile “" + name_ + u"”?");
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetButtons(static_cast<int>(ui::mojom::DialogButton::kOk) | static_cast<int>(ui::mojom::DialogButton::kCancel));
  dialog->SetButtonLabel(ui::mojom::DialogButton::kOk, u"Delete Profile");
  dialog->SetButtonLabel(ui::mojom::DialogButton::kCancel, u"Cancel");
  dialog->SetButtonStyle(ui::mojom::DialogButton::kOk, ui::ButtonStyle::kProminent);
  dialog->SetButtonEnabled(ui::mojom::DialogButton::kOk, false);
  dialog->SetShowCloseButton(false);
  self_.reset();  // the dialog's view holds it from here
  auto* view = dialog->SetContentsView(std::make_unique<DeleteView>(self, dialog.get()));
  dialog->SetInitiallyFocusedView(view->InitiallyFocused());
  dialog->SetAcceptCallback(base::BindOnce(&DeleteView::Accept, base::Unretained(view)));
  views::DialogDelegate* raw = dialog.get();
  views::Widget* widget = constrained_window::CreateBrowserModalDialogViews(std::move(dialog), parent);
  // A red button: it erases things that cannot be brought back.
  if (views::MdTextButton* ok = static_cast<views::MdTextButton*>(raw->GetOkButton())) {
    ok->SetBgColorOverride(SkColorSetRGB(0xC6, 0x28, 0x28));
    ok->SetEnabledTextColors(SK_ColorWHITE);
  }
  widget->Show();
}

// Spaces first: each moves with the window handed to the receiving Profile and removed from this one, one after the other; then the send before the delete and the delete.
void Flow::MoveNext() {
  Profile* profile = profile_.get();
  if (!profile) return;
  if (target_.empty() || next_ >= move_ids_.size()) {
    // What the Profile holds at the delete is what the person confirmed: after the moves, an empty Home and nothing else (what a Space or a pin added meanwhile left in the Profile stops the
    // delete; Favorites are not among it: they are removed with the Profile, as the dialog said); with the Spaces deleted with it, what the dialog showed. Asked again immediately before the
    // delete, after the send.
    const bool moved = !target_.empty();
    const Content confirmed = state_.content;
    // The one empty Space the Profile has now is the one the last move left (its id was not known before): it is the only Space the final check accepts, so a Space made meanwhile that replaced it is
    // something that stayed, and is not deleted unseen.
    std::optional<std::string> left_space;
    if (moved) {
      const Content after = ReadState(profile).content;
      if (LeftAfterEveryMove(after, std::nullopt)) {
        Fail(u"Something was added to the Profile while its Spaces were being moved, so nothing was deleted. Spaces moved so far stay moved; delete the Profile again to move the rest.");
        return;
      }
      if (after.spaces.size() == 1) left_space = *after.spaces.begin();
    }
    RunDeletion(parent_.get(), path_, std::move(token_),
                [confirmed, moved, left_space](Profile* loaded) {
                  if (!loaded) return false;
                  const Content now = ReadState(loaded).content;
                  // After the moves: nothing of a Space is left (its pages were carried or closed), and no page of any window (a popup's too) is one the person had not confirmed. Without moves: nothing arrived.
                  return moved ? !LeftAfterEveryMove(now, left_space) && !PagesArrivedBeforeMove(confirmed, now.tabs) : !ContentArrived(confirmed, now);
                },
                moved, base::DoNothing());
    return;
  }
  Ready(next_, 0, 0);
}

// The pins the browser keeps for the Profile that no open window holds (no window open, or only a window of Today tabs) are brought into a window first, and waited for: a move carries what the
// windows hold, and what it did not carry is forgotten with the Space. Waits for the Profile's session to be restored and for its pins to stop arriving.
void Flow::Ready(size_t index, int polls, size_t last_held) {
  Profile* profile = profile_.get();
  if (!profile || stopped_ || index != next_) return;
  const std::set<std::string> kept = KeptPins(profile);
  const std::set<std::string> held = HeldPins(profile);
  const bool windows_open = !NormalWindowsOf(profile).empty();
  bool missing = false;
  for (const std::string& identity : kept) missing = missing || !held.contains(identity);
  const bool settled = windows_open && !SessionRestore::IsRestoring(profile) && !missing && (polls >= 2 || kept.empty()) && held.size() == last_held;
  if (settled) {
    Move(index);
    return;
  }
  if (polls * 300 > 20000) {
    stopped_ = true;
    Fail(u"The Profile's pins could not be brought into a window to be moved, so nothing was deleted. Spaces moved so far stay moved.");
    return;
  }
  if (!asked_for_window_ && (!windows_open || missing)) {
    asked_for_window_ = true;
    RequestWindowPins(profile);  // the new window is given the pins the Profile keeps (window_pins.h)
    profiles::OpenBrowserWindowForProfile(base::DoNothing(), /*always_create=*/missing, /*is_new_profile=*/false, /*open_command_line_urls=*/false, profile);
  }
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&Flow::Ready, shared_from_this(), index, polls + 1, held.size()), base::Milliseconds(300));  // owned by the poll: the dialog that held the flow is gone
}

void Flow::Move(size_t index) {
  Profile* profile = profile_.get();
  if (!profile) return;
  // The window that holds the most pins carries the move.
  BrowserWindowInterface* best = nullptr;
  int most = -1;
  for (BrowserWindowInterface* window : NormalWindowsOf(profile)) {
    const int pins = window->GetTabStripModel()->IndexOfFirstNonPinnedTab();
    if (pins > most) {
      best = window;
      most = pins;
    }
  }
  if (!best) {
    stopped_ = true;
    Fail(u"A window for the Profile could not be opened to move its Spaces, so nothing was deleted. Spaces moved so far stay moved.");
    return;
  }
  auto self = shared_from_this();
  // A page opened in the Profile after the person confirmed is stopped for, before any move closes it (a page that is not a web page is not carried, and a move closes it with the Space).
  // (A Profile with no window open when the person confirmed has no pages to compare: the window this flow opens for its pins may restore the Profile's session, and those are not pages that arrived.)
  const Content confirmed = state_.content;
  const bool pages_known = state_.counts.windows_open;
  MoveSpaceToProfile(best, move_ids_[index], target_, base::BindOnce(&Flow::OnMoved, self, index),
                     base::BindRepeating(
                         [](std::weak_ptr<Flow> weak, base::WeakPtr<Profile> profile, Content confirmed, bool pages_known) {
                           std::shared_ptr<Flow> flow = weak.lock();
                           if (!flow || !profile) return false;
                           if (!pages_known || !PagesArrivedBeforeMove(confirmed, OpenPageIdentitiesHeldBy(profile.get(), /*normal_windows_only=*/false))) return true;
                           flow->page_arrived_ = true;
                           return false;
                         },
                         std::weak_ptr<Flow>(self), profile_, confirmed, pages_known),
                     state_.typed);
  // A move that never answers stops the delete instead of hanging it.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce([](std::weak_ptr<Flow> weak, size_t index) {
                   if (auto flow = weak.lock(); flow && flow->next_ == index) flow->OnMoved(index, false, std::u16string());
                 }, std::weak_ptr<Flow>(self), index),
      kMoveWait);
}

void Flow::OnMoved(size_t index, bool ok, const std::u16string& why) {
  if (index != next_ || stopped_) return;
  if (!ok) {
    stopped_ = true;
    Fail(page_arrived_ ? PageArrivedBeforeMoveNote() : (why.empty() ? u"A Space could not be moved." : u"A Space was not moved. " + why) + u" Nothing was deleted. Spaces moved so far stay moved.");
    return;
  }
  ++next_;
  asked_for_window_ = false;
  MoveNext();
}

// What follows the confirmation: the send before the delete, the check that nothing arrived, and the delete.
void RunDeletion(gfx::NativeWindow parent, const base::FilePath& path, std::shared_ptr<DeletionToken> token, std::function<bool(Profile*)> unchanged, bool moved, base::OnceCallback<void(bool)> done) {
  std::make_shared<Deleting>(parent, path, std::move(token), std::move(unchanged), moved, std::move(done))->Start();
}

}  // namespace

void ShowDeleteProfileDialog(gfx::NativeWindow parent, const base::FilePath& profile_path, const std::u16string& intro) {
  // The last Profile is never deleted, whoever asks (Settings, the picker, the undo of an import).
  if (!OthersRemain()) {
    ShowNote(parent, u"The Profile was not deleted", LastProfileNote());
    return;
  }
  if (IsProfileBeingDeleted(profile_path)) {
    ShowNote(parent, u"The Profile was not deleted", u"This Profile is already being deleted.");
    return;
  }
  auto flow = std::make_shared<Flow>(parent, profile_path, intro);
  flow->Start();
}

void DeleteProfileAfterConfirmation(gfx::NativeWindow parent, const base::FilePath& profile_path, base::OnceCallback<void(bool)> done) {
  const bool others = OthersRemain();  // (asked before this Profile has its place among the deletions: it counts itself)
  std::shared_ptr<DeletionToken> token = others ? BeginDeletion(profile_path) : nullptr;
  if (!token) {
    ShowNote(parent, u"The Profile was not deleted", others ? std::u16string(u"This Profile is already being deleted.") : LastProfileNote());
    if (done) std::move(done).Run(false);
    return;
  }
  RunDeletion(parent, profile_path, std::move(token), nullptr, /*moved=*/false, std::move(done));
}

bool IsProfileBeingDeleted(const base::FilePath& profile_path) {
  // The policy function the smoke checks (and breaks once) is the one every guard asks: the menu, the delete flow's list, and MoveSpaceToProfile. A Profile Chromium has marked for deletion is
  // being deleted too, whoever started it.
  return !MayReceiveSpaces(profile_path.BaseName().AsUTF8Unsafe(), Deletions(), IsProfileDirectoryMarkedForDeletion(profile_path));
}

namespace {
// The places Chromium's own scheduled deletions hold in Deletions(), by folder.
std::map<std::string, std::shared_ptr<DeletionToken>>& ChromiumDeletions() {
  static base::NoDestructor<std::map<std::string, std::shared_ptr<DeletionToken>>> held;
  return *held;
}
}  // namespace

void NoteChromiumDeletionScheduled(const base::FilePath& profile_path) {
  if (std::shared_ptr<DeletionToken> token = BeginDeletion(profile_path)) ChromiumDeletions()[profile_path.BaseName().AsUTF8Unsafe()] = std::move(token);
}

void NoteChromiumDeletionEnded(const base::FilePath& profile_path) {
  ChromiumDeletions().erase(profile_path.BaseName().AsUTF8Unsafe());
}

}  // namespace crescent
