// Copyright 2026 Crescent Authors. MIT License.
// A Space moved into another Profile (space_menu.cc), and what a start makes of a move the browser stopped in, in Chromium's interactive_ui_tests (--gtest_filter=SpaceMoveTest.*).
// profile_delete_smoke walks the states on disk; this is whether the Profiles, windows and sessions of a browser go through them. A PRE_ test leaves its state for the next start, and a move is
// left waiting on the way by HoldSpaceMovesForTesting.
#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/strings/strcat.h"
#include "base/test/test_future.h"
#include "base/threading/thread_restrictions.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/prefs/session_startup_pref.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_test_util.h"
#include "chrome/browser/sessions/session_restore.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/ui/startup/startup_tab.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/common/chrome_constants.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/prefs/pref_service.h"
#include "crescent/folder_registry.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/profile_delete.h"
#include "crescent/profile_delete_policy.h"
#include "crescent/profile_handoff.h"
#include "crescent/sidebar_interactive_test.h"
#include "crescent/space_menu.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_registry.h"
#include "ui/base/base_window.h"

namespace crescent {
namespace {

// The folders of the other Profiles, the same at every start of a test. The old Profile is the first one, except where both are to be deleted.
constexpr char kTarget[] = "Move target";
constexpr char kSource[] = "Move source";
// The pages, by the identity each keeps in whichever Profile has it.
constexpr char kPin[] = "10000000-0000-4000-8000-000000000001";
constexpr char kFolderPin[] = "10000000-0000-4000-8000-000000000002";
constexpr char kFavorite[] = "10000000-0000-4000-8000-000000000003";
constexpr char kToday[] = "10000000-0000-4000-8000-000000000004";
constexpr char kOtherToday[] = "10000000-0000-4000-8000-000000000005";
constexpr char kTheirPin[] = "10000000-0000-4000-8000-000000000006";  // made in the receiving Profile while the move was under way
constexpr char kTheirPage[] = "10000000-0000-4000-8000-000000000007";
constexpr char kLatePin[] = "10000000-0000-4000-8000-000000000008";  // made in the old Profile after the mark: not copied

// What goes on from where the move waits (never destroyed: a move that is destroyed takes itself back), and what the move reported.
base::OnceClosure& Held() {
  static base::NoDestructor<base::OnceClosure> held;
  return *held;
}
std::optional<bool>& Moved() {
  static std::optional<bool> moved;
  return moved;
}

SpaceTabSpec Page(const char* identity, bool pinned, const std::string& folder = std::string()) {
  SpaceTabSpec page;
  page.identity = identity;
  page.url = base::StrCat({"https://", identity, ".test/"});
  page.title = identity;
  page.folder = folder;
  page.pinned = pinned;
  return page;
}

class SpaceMoveTest : public SidebarInteractiveTest {
 public:
  // The start after a file named "break-target" finds the receiving Profile's Preferences broken; the one after that finds them as they were.
  bool SetUpUserDataDirectory() override {
    base::FilePath dir;
    if (!base::PathService::Get(chrome::DIR_USER_DATA, &dir)) return false;
    const base::FilePath preferences = dir.AppendASCII(kTarget).AppendASCII("Preferences");
    const base::FilePath kept = dir.AppendASCII("target-preferences"), asked = dir.AppendASCII("break-target");
    if (base::PathExists(kept)) {
      if (!base::Move(kept, preferences)) return false;
    } else if (base::PathExists(asked)) {
      if (!base::DeleteFile(asked) || !base::CopyFile(preferences, kept) || !base::WriteFile(preferences, "{ broken")) return false;
    }
    return SidebarInteractiveTest::SetUpUserDataDirectory();
  }
  void SetUpOnMainThread() override {
    SidebarInteractiveTest::SetUpOnMainThread();
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  }

 protected:
  bool Soon(base::FunctionRef<bool()> condition) {
    return base::test::RunUntil([&] { return condition(); });
  }
  void Pause(base::TimeDelta time) {
    const base::TimeTicks start = base::TimeTicks::Now();
    EXPECT_TRUE(Soon([&] { return base::TimeTicks::Now() - start > time; }));
  }

  static base::FilePath PathOf(const char* folder) { return g_browser_process->profile_manager()->user_data_dir().AppendASCII(folder); }
  static Profile& Load(const char* folder) { return profiles::testing::CreateProfileSync(g_browser_process->profile_manager(), PathOf(folder)); }
  static const base::ListValue& Journal() { return g_browser_process->local_state()->GetList(kPendingSpaceMovesPref); }

  static std::vector<BrowserWindowInterface*> WindowsOf(Profile* profile) {
    std::vector<BrowserWindowInterface*> windows;
    for (BrowserWindowInterface* window : GetAllBrowserWindowInterfaces())
      if (window->GetProfile() == profile) windows.push_back(window);
    return windows;
  }
  static std::vector<content::WebContents*> TabsOf(Profile* profile) {
    std::vector<content::WebContents*> tabs;
    for (BrowserWindowInterface* window : WindowsOf(profile)) {
      TabStripModel* strip = window->GetTabStripModel();
      for (int i = 0; i < strip->count(); ++i) tabs.push_back(strip->GetWebContentsAt(i));
    }
    return tabs;
  }
  // How many tabs the Profile's windows have of a page.
  static int Tabs(Profile* profile, const char* identity) {
    int count = 0;
    for (content::WebContents* tab : TabsOf(profile)) count += TabArchiveIdentity(tab) == identity;
    return count;
  }
  // The Spaces the Profile has a page in: its tabs' and the pin it keeps. None when the Profile has nothing of it.
  static std::set<std::string> SpacesOf(Profile* profile, const char* identity) {
    FlushPinSync();
    std::set<std::string> spaces;
    for (content::WebContents* tab : TabsOf(profile))
      if (TabArchiveIdentity(tab) == identity) spaces.insert(TabSpace(tab));
    for (const RetainedPin& pin : SavedProfilePins(profile))
      if (pin.identity == identity) spaces.insert(pin.space);
    return spaces;
  }
  // What the Profile has of a page, for a failure's message.
  static std::string Where(Profile* profile, const char* identity) {
    std::string where = base::StrCat({identity, ", Home ", HomeOf(profile), ":"});
    for (BrowserWindowInterface* window : WindowsOf(profile)) {
      TabStripModel* strip = window->GetTabStripModel();
      for (int i = 0; i < strip->count(); ++i) {
        if (content::WebContents* const tab = strip->GetWebContentsAt(i); TabArchiveIdentity(tab) == identity)
          base::StrAppend(&where, {strip->IsTabPinned(i) ? " a pin in " : " a tab in ", TabSpace(tab), ";"});
      }
    }
    for (const RetainedPin& pin : SavedProfilePins(profile))
      if (pin.identity == identity) base::StrAppend(&where, {" saved in ", pin.space, ";"});
    return where;
  }
  static std::vector<std::string> SpacesNamed(Profile* profile, std::string_view name) {
    std::vector<std::string> ids;
    if (const base::ListValue* spaces = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces")) {
      for (const base::Value& space : *spaces) {
        const std::string* named = space.GetDict().FindString("name");
        if (named && *named == name) ids.push_back(*space.GetDict().FindString("id"));
      }
    }
    return ids;
  }
  static std::string HomeOf(Profile* profile) {
    const std::vector<std::string> home = SpacesNamed(profile, "Home");
    EXPECT_EQ(home.size(), 1u);
    return home.empty() ? std::string() : home[0];
  }
  static std::vector<std::string> FoldersOf(Profile* profile, const std::string& space) {
    std::vector<std::string> names;
    if (const base::ListValue* folders = profile->GetPrefs()->GetDict(kSidebarFoldersPref).FindList("folders")) {
      for (const base::Value& folder : *folders) {
        const std::string* in = folder.GetDict().FindString("space_id");
        if (in && *in == space) names.push_back(*folder.GetDict().FindString("name"));
      }
    }
    return names;
  }
  static std::vector<std::string> DeadSpacesOf(Profile* profile) {
    std::vector<std::string> ids;
    for (const base::Value& id : profile->GetPrefs()->GetList(kDeadSpacesPref)) ids.push_back(id.GetString());
    return ids;
  }

  // A window of the Profile in `folder`, once it has its first Space.
  BrowserWindowInterface* OpenWindow(const char* folder) {
    BrowserWindowInterface* const window = CreateBrowser(&Load(folder));
    EXPECT_TRUE(Soon([&] { return !ActiveSpace(window).empty(); }));
    return window;
  }
  // A Space "Work" in the window's Profile: a pin, a folder "Reading" with a pin, a Favorite and two Today pages.
  std::string MakeWork(BrowserWindowInterface* window) {
    PrefService* prefs = window->GetProfile()->GetPrefs();
    base::DictValue registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    const std::optional<std::string> work = CreateSpace(registry, u"Work");
    EXPECT_TRUE(work);
    prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
    base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    const std::optional<std::string> reading = CreateSidebarFolder(folders, prefs->GetDict(kWorkspaceRegistryPref), work.value_or(""), u"Reading");
    EXPECT_TRUE(reading);
    prefs->SetDict(kSidebarFoldersPref, std::move(folders));
    SpaceTabSpec favorite = Page(kFavorite, /*pinned=*/true);
    favorite.favorite = true;
    AddUnloadedSpaceTabs(window, {favorite, Page(kPin, true), Page(kFolderPin, true, reading.value_or("")), Page(kToday, false), Page(kOtherToday, false)}, work.value_or(""));
    return work.value_or("");
  }
  // Moves `space` of the window's Profile to the Profile in `folder` and leaves the move waiting at `at`.
  void MoveAndHold(BrowserWindowInterface* window, const std::string& space, const char* folder, MoveHold at) {
    HoldSpaceMovesForTesting(base::BindRepeating(
        [](MoveHold wanted, MoveHold now, base::OnceClosure go_on) {
          if (now == wanted) {
            Held() = std::move(go_on);
          } else {
            std::move(go_on).Run();
          }
        },
        at));
    MoveSpaceToProfile(window, space, PathOf(folder), base::BindOnce([](bool moved, const std::u16string&) { Moved() = moved; }));
    ASSERT_TRUE(Soon([&] { return !Held().is_null() || Moved().has_value(); }));
    ASSERT_FALSE(Held().is_null()) << "the move ended before it came to where it waits";
  }
  // The id the pending move gives the Space in the receiving Profile.
  static std::string AdoptedId() {
    const std::optional<MoveJournalEntry> entry = Journal().empty() ? std::nullopt : ParseMoveJournalEntry(Journal()[0]);
    EXPECT_TRUE(entry);
    return entry ? entry->adopted : std::string();
  }
  // Ends a start with the first Profile's window the only one, and so the last used: the next start opens that Profile, and loads another only if something asks for it. `restores`: whether its
  // session comes back by itself.
  void EndOnTheFirstProfile(bool restores = true) {
    Profile* const first = browser()->GetProfile();
    SessionStartupPref::SetStartupPref(first, SessionStartupPref(restores ? SessionStartupPref::LAST : SessionStartupPref::DEFAULT));
    ShowHandedOffWindow(browser());
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
    SessionServiceFactory::GetForProfile(first)->ResetFromCurrentBrowsers();
    for (BrowserWindowInterface* window : GetAllBrowserWindowInterfaces())
      if (window->GetProfile() != first) window->GetWindow()->Close();
    ASSERT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().size() == WindowsOf(first).size(); }));
  }
  static void RestoreSessionOf(Profile& profile) { SessionRestore::RestoreSession(&profile, nullptr, SessionRestore::SYNCHRONOUS | SessionRestore::RESTORE_BROWSER, {}); }

  // All of Work is in `to`, once. `from` has nothing of it, and keeps its Favorite in a Space it has.
  void ExpectMoved(Profile& from, Profile& to) {
    const std::vector<std::string> work = SpacesNamed(&to, "Work");
    ASSERT_EQ(work.size(), 1u);
    EXPECT_EQ(FoldersOf(&to, work[0]), std::vector<std::string>{"Reading"});
    const std::set<std::string> in_work{work[0]};
    for (const char* page : {kPin, kFolderPin, kToday, kOtherToday}) {
      EXPECT_TRUE(Soon([&] { return Tabs(&to, page) == 1 && SpacesOf(&to, page) == in_work && SpacesOf(&from, page).empty(); })) << page << " in the receiving Profile: " << Tabs(&to, page);
    }
    for (content::WebContents* tab : TabsOf(&to))
      if (TabArchiveIdentity(tab) == kFolderPin) EXPECT_FALSE(TabFolder(tab).empty());
    const std::set<std::string> home{HomeOf(&from)};
    EXPECT_TRUE(Soon([&] { return Tabs(&from, kFavorite) == 1 && SpacesOf(&from, kFavorite) == home; }));
    EXPECT_TRUE(SpacesOf(&to, kFavorite).empty());
    EXPECT_TRUE(SpacesNamed(&from, "Work").empty());
    const std::vector<std::string> dead = DeadSpacesOf(&from);
    ASSERT_EQ(dead.size(), 1u);
    for (content::WebContents* tab : TabsOf(&from)) EXPECT_NE(TabSpace(tab), dead[0]);
    for (const RetainedPin& pin : SavedProfilePins(&from)) EXPECT_NE(pin.space, dead[0]) << pin.identity;
    EXPECT_TRUE(Journal().empty());
  }
};

IN_PROC_BROWSER_TEST_F(SpaceMoveTest, PRE_AMoveTakesTheSpaceOnce) {
  OpenWindow(kTarget);
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  const std::string work = MakeWork(browser());
  base::test::TestFuture<bool, const std::u16string&> moved;
  MoveSpaceToProfile(browser(), work, PathOf(kTarget), moved.GetCallback());
  ASSERT_TRUE(moved.Get<0>());
  ExpectMoved(*browser()->GetProfile(), Load(kTarget));
  EndOnTheFirstProfile();
}

IN_PROC_BROWSER_TEST_F(SpaceMoveTest, AMoveTakesTheSpaceOnce) {
  Profile& to = Load(kTarget);
  RestoreSessionOf(to);  // (its Today pages are in its session alone)
  ExpectMoved(Load(chrome::kInitialProfile), to);
}

// The browser stops with the receiving Profile's session written and no mark in the entry, after the person made a pin and a page in the Space there.
IN_PROC_BROWSER_TEST_F(SpaceMoveTest, PRE_AStartTakesBackAMoveWithoutItsMark) {
  OpenWindow(kTarget);
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  const std::string work = MakeWork(browser());
  ASSERT_NO_FATAL_FAILURE(MoveAndHold(browser(), work, kTarget, MoveHold::kSessionWritten));
  Profile& to = Load(kTarget);
  ASSERT_FALSE(WindowsOf(&to).empty());
  AddUnloadedSpaceTabs(WindowsOf(&to)[0], {Page(kTheirPin, true), Page(kTheirPage, false)}, AdoptedId());
  FlushPinSync();
  SessionServiceFactory::GetForProfile(&to)->ResetFromCurrentBrowsers();
  EndOnTheFirstProfile();
}

IN_PROC_BROWSER_TEST_F(SpaceMoveTest, AStartTakesBackAMoveWithoutItsMark) {
  Profile& from = Load(chrome::kInitialProfile);
  ASSERT_TRUE(Soon([&] { return Journal().empty(); }));
  Profile& to = Load(kTarget);
  RestoreSessionOf(to);  // the copies are in it too, under the id the start has marked dead
  EXPECT_TRUE(SpacesNamed(&to, "Work").empty());
  const std::set<std::string> their_home{HomeOf(&to)};
  for (const char* page : {kTheirPin, kTheirPage}) EXPECT_TRUE(Soon([&] { return Tabs(&to, page) == 1 && SpacesOf(&to, page) == their_home; })) << page;
  for (const char* page : {kPin, kFolderPin, kToday, kOtherToday}) EXPECT_TRUE(Soon([&] { return SpacesOf(&to, page).empty(); })) << Where(&to, page);
  const std::vector<std::string> work = SpacesNamed(&from, "Work");
  ASSERT_EQ(work.size(), 1u);
  EXPECT_EQ(FoldersOf(&from, work[0]), std::vector<std::string>{"Reading"});
  const std::set<std::string> in_work{work[0]};
  for (const char* page : {kPin, kFolderPin, kToday, kOtherToday}) EXPECT_TRUE(Soon([&] { return Tabs(&from, page) == 1 && SpacesOf(&from, page) == in_work; })) << page;
  EXPECT_EQ(Tabs(&from, kFavorite), 1);
}

// The browser stops with the mark on disk and the old Profile untouched, after the person made a pin there that the move did not copy.
IN_PROC_BROWSER_TEST_F(SpaceMoveTest, PRE_AStartFinishesAMarkedMove) {
  OpenWindow(kTarget);
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  const std::string work = MakeWork(browser());
  ASSERT_NO_FATAL_FAILURE(MoveAndHold(browser(), work, kTarget, MoveHold::kMarkedFinal));
  AddUnloadedSpaceTabs(browser(), {Page(kLatePin, true)}, work);
  FlushPinSync();
  EndOnTheFirstProfile(/*restores=*/false);
}

IN_PROC_BROWSER_TEST_F(SpaceMoveTest, AStartFinishesAMarkedMove) {
  Profile& from = Load(chrome::kInitialProfile);
  ASSERT_TRUE(Soon([&] { return Journal().empty(); }));
  Profile& to = Load(kTarget);
  EXPECT_EQ(SpacesNamed(&to, "Work").size(), 1u);
  EXPECT_TRUE(SpacesNamed(&from, "Work").empty());
  const std::set<std::string> home{HomeOf(&from)};
  EXPECT_TRUE(Soon([&] { return SpacesOf(&from, kLatePin) == home; }));
  // The window of before comes back, its tabs under the dead id: they are swept, and the pin the move did not copy stays.
  const std::vector<std::string> dead = DeadSpacesOf(&from);
  ASSERT_EQ(dead.size(), 1u);
  const size_t windows = WindowsOf(&from).size();
  RestoreSessionOf(from);
  ASSERT_GT(WindowsOf(&from).size(), windows);
  EXPECT_TRUE(Soon([&] { return std::ranges::none_of(TabsOf(&from), [&](content::WebContents* tab) { return TabSpace(tab) == dead[0]; }); }));
  Pause(base::Seconds(1));
  EXPECT_EQ(SpacesOf(&from, kLatePin), home);
  EXPECT_EQ(SpacesOf(&from, kFavorite), home);
  for (const char* page : {kPin, kFolderPin, kToday, kOtherToday}) EXPECT_TRUE(Soon([&] { return SpacesOf(&from, page).empty(); })) << Where(&from, page);
  RestoreSessionOf(to);
  for (const char* page : {kPin, kFolderPin, kToday, kOtherToday}) EXPECT_TRUE(Soon([&] { return Tabs(&to, page) == 1; })) << page;
  EXPECT_TRUE(SpacesOf(&to, kLatePin).empty());
}

// The same stop. The window of before comes back, and its pins are looked at before its leftovers are swept: the old Profile does not keep them in Home.
IN_PROC_BROWSER_TEST_F(SpaceMoveTest, PRE_PinsSeenBeforeTheSweepAreNotKept) {
  OpenWindow(kTarget);
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  const std::string work = MakeWork(browser());
  ASSERT_NO_FATAL_FAILURE(MoveAndHold(browser(), work, kTarget, MoveHold::kMarkedFinal));
  AddUnloadedSpaceTabs(browser(), {Page(kLatePin, true)}, work);
  FlushPinSync();
  EndOnTheFirstProfile(/*restores=*/false);
}

IN_PROC_BROWSER_TEST_F(SpaceMoveTest, PinsSeenBeforeTheSweepAreNotKept) {
  Profile& from = Load(chrome::kInitialProfile);
  ASSERT_TRUE(Soon([&] { return Journal().empty(); }));
  const std::set<std::string> home{HomeOf(&from)};
  EXPECT_TRUE(Soon([&] { return SpacesOf(&from, kLatePin) == home; }));
  RestoreSessionOf(from);
  ASSERT_GT(Tabs(&from, kPin), 0);
  // Sync reading the Profile now: it has the late pin, in Home, and none of the moved ones.
  const std::vector<RetainedPin> kept = RetainedProfilePins(&from).value_or(std::vector<RetainedPin>());
  EXPECT_TRUE(std::ranges::any_of(kept, [&](const RetainedPin& pin) { return pin.identity == kLatePin && home.contains(pin.space); }));
  EXPECT_TRUE(std::ranges::none_of(kept, [](const RetainedPin& pin) { return pin.identity == kPin || pin.identity == kFolderPin; }));
  FlushPinSync();  // (before the sweep, which runs at the end of this turn)
  for (const char* page : {kPin, kFolderPin, kToday, kOtherToday}) EXPECT_TRUE(Soon([&] { return SpacesOf(&from, page).empty(); })) << Where(&from, page);
  Pause(base::Seconds(1));
  for (const char* page : {kPin, kFolderPin}) EXPECT_TRUE(SpacesOf(&from, page).empty()) << Where(&from, page);
  EXPECT_EQ(SpacesOf(&from, kLatePin), home) << Where(&from, kLatePin);
  EXPECT_EQ(SpacesOf(&from, kFavorite), home) << Where(&from, kFavorite);
}

// The same stop, and at the next start the receiving Profile cannot be read: nothing is finished on that. The start after it, which can read it, finishes the move.
IN_PROC_BROWSER_TEST_F(SpaceMoveTest, PRE_PRE_AStartThatCannotReadTheTargetLeavesTheMove) {
  OpenWindow(kTarget);
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  const std::string work = MakeWork(browser());
  ASSERT_NO_FATAL_FAILURE(MoveAndHold(browser(), work, kTarget, MoveHold::kMarkedFinal));
  EndOnTheFirstProfile();
  base::ScopedAllowBlockingForTesting allow_blocking;
  ASSERT_TRUE(base::WriteFile(g_browser_process->profile_manager()->user_data_dir().AppendASCII("break-target"), ""));
}

IN_PROC_BROWSER_TEST_F(SpaceMoveTest, PRE_AStartThatCannotReadTheTargetLeavesTheMove) {
  Profile& from = Load(chrome::kInitialProfile);
  Pause(base::Seconds(3));  // the files are looked at off the UI thread
  EXPECT_EQ(Journal().size(), 1u);
  const std::vector<std::string> work = SpacesNamed(&from, "Work");
  ASSERT_EQ(work.size(), 1u);
  const std::set<std::string> in_work{work[0]};
  for (const char* page : {kPin, kFolderPin, kToday, kOtherToday}) EXPECT_TRUE(Soon([&] { return SpacesOf(&from, page) == in_work; })) << page;
  base::ScopedAllowBlockingForTesting allow_blocking;
  std::string preferences;
  ASSERT_TRUE(base::ReadFileToString(PathOf(kTarget).AppendASCII("Preferences"), &preferences));
  EXPECT_EQ(preferences, "{ broken");  // nothing loaded the Profile, which would have given it new ones
  // The next start takes this copy away: nothing is made a folder in it until then, nor is it made one.
  ExportSpaceForTesting(browser(), HomeOf(&from), work[0]);
  ExportSpaceForTesting(browser(), work[0], HomeOf(&from));
  EXPECT_FALSE(HomeOf(&from).empty());
  EXPECT_NE(HomeOf(&from), work[0]);
  EXPECT_EQ(FoldersOf(&from, work[0]), std::vector<std::string>{"Reading"});
  EXPECT_EQ(SpacesOf(&from, kPin), in_work);
}

IN_PROC_BROWSER_TEST_F(SpaceMoveTest, AStartThatCannotReadTheTargetLeavesTheMove) {
  Profile& from = Load(chrome::kInitialProfile);
  ASSERT_TRUE(Soon([&] { return Journal().empty(); }));
  Profile& to = Load(kTarget);
  RestoreSessionOf(to);
  ExpectMoved(from, to);
}

// This computer has joined a Hub, and nobody is signed in: phone sync, which is a Hub's, says so from its start on. The ids that go with the Space are the pairing's, and no Hub's are made here.
IN_PROC_BROWSER_TEST_F(SpaceMoveTest, PRE_AJoinedComputerMovesThePairingsIds) {
  OpenWindow(kTarget);
  const auto id_of = [](Profile* profile) { return phone_sync::ProfileSyncIdOf(profile->GetPrefs()); };
  ASSERT_TRUE(Soon([&] { return !id_of(browser()->GetProfile()).empty() && !id_of(&Load(kTarget)).empty(); }));
  phone_sync::NodeIds ids;
  ids.Keep(id_of(browser()->GetProfile()), kPin, "made-elsewhere");
  EndOnTheFirstProfile();
  base::ScopedAllowBlockingForTesting allow_blocking;
  const base::FilePath pairing = PathOf("Crescent Sync Client");
  ASSERT_TRUE(base::CreateDirectory(pairing));
  ASSERT_TRUE(base::WriteFile(pairing.AppendASCII("join-role"), "join\n"));
  ASSERT_TRUE(phone_sync::WriteIdsFile(pairing.AppendASCII("ids.json"), ids.Serialize()));
}

IN_PROC_BROWSER_TEST_F(SpaceMoveTest, AJoinedComputerMovesThePairingsIds) {
  ASSERT_TRUE(Soon([&] { return phone_sync::PhoneSync::Get()->view().kind == phone_sync::View::Kind::kError; }));
  EXPECT_EQ(phone_sync::PhoneSync::Get()->view().error, "CLIENT_DIRECTORY");
  OpenWindow(kTarget);
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  ASSERT_FALSE(phone_sync::ProfileSyncIdOf(browser()->GetProfile()->GetPrefs()).empty() || phone_sync::ProfileSyncIdOf(Load(kTarget).GetPrefs()).empty());
  const std::string work = MakeWork(browser());
  base::test::TestFuture<bool, const std::u16string&> moved;
  MoveSpaceToProfile(browser(), work, PathOf(kTarget), moved.GetCallback());
  ASSERT_TRUE(moved.Get<0>());
  base::ScopedAllowBlockingForTesting allow_blocking;
  const std::optional<std::string> text = phone_sync::ReadIdsFile(PathOf("Crescent Sync Client").AppendASCII("ids.json"));
  const std::optional<phone_sync::NodeIds> ids = text ? phone_sync::NodeIds::Read(*text) : std::nullopt;
  ASSERT_TRUE(ids);
  EXPECT_EQ(ids->HubId(phone_sync::ProfileSyncIdOf(Load(kTarget).GetPrefs()), kPin), "made-elsewhere");
  EXPECT_FALSE(base::PathExists(PathOf("Crescent Sync").AppendASCII("ids.json")));
}

// Both Profiles of the move are ones that can be deleted, and neither is the test's own.
IN_PROC_BROWSER_TEST_F(SpaceMoveTest, NothingOfAMoveUnderWayIsDeleted) {
  BrowserWindowInterface* const source = OpenWindow(kSource);
  BrowserWindowInterface* const target = OpenWindow(kTarget);
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(source));
  Profile* const from = source->GetProfile();
  Profile* const to = target->GetProfile();
  const std::string work = MakeWork(source);
  ASSERT_NO_FATAL_FAILURE(MoveAndHold(source, work, kTarget, MoveHold::kSessionWritten));
  const std::string adopted = AdoptedId();
  const auto delete_profile = [&](const char* folder) {
    base::test::TestFuture<bool> deleted;
    DeleteProfileAfterConfirmation(browser()->GetWindow()->GetNativeWindow(), PathOf(folder), deleted.GetCallback());
    return deleted.Get();
  };
  RemoveSpaceNow(source, work, removals::Why::kPersonDeleted, /*only_if_empty=*/false);
  RemoveSpaceNow(target, adopted, removals::Why::kPersonDeleted, /*only_if_empty=*/false);
  // Nor is it made a folder of another Space, on either side: its tabs would then stay behind and be in both Profiles.
  ExportSpaceForTesting(source, work, HomeOf(from));
  ExportSpaceForTesting(target, adopted, HomeOf(to));
  EXPECT_EQ(SpacesNamed(from, "Work").size(), 1u);
  EXPECT_EQ(SpacesNamed(to, "Work").size(), 1u);
  EXPECT_FALSE(delete_profile(kSource));
  EXPECT_FALSE(delete_profile(kTarget));
  std::move(Held()).Run();
  ASSERT_TRUE(Soon([&] { return Moved().has_value(); }));
  EXPECT_TRUE(*Moved());
  EXPECT_TRUE(Journal().empty());
  EXPECT_TRUE(SpacesOf(from, kPin).empty());
  EXPECT_EQ(SpacesOf(to, kPin), std::set<std::string>{adopted});
  ExportSpaceForTesting(target, adopted, HomeOf(to));
  EXPECT_TRUE(Soon([&] { return SpacesNamed(to, "Work").empty(); }));
  EXPECT_EQ(SpacesOf(to, kPin), std::set<std::string>{HomeOf(to)});
  EXPECT_TRUE(delete_profile(kSource));
  EXPECT_TRUE(delete_profile(kTarget));
}

}  // namespace
}  // namespace crescent
