// Copyright 2026 Crescent Authors. MIT License.
// Command-bar ranking for Crescent rows; synthetic data only, no browser UI.
#include <iostream>
#include <limits>

#include "crescent/command_bar_scope.h"
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/check_op.h"
#include "base/i18n/icu_util.h"
#include "crescent/command_bar_rank.h"
#include "crescent/menu_bar.h"
#include "url/gurl.h"

int main() {
  base::AtExitManager at_exit;
  CHECK(base::i18n::InitializeICU());
  using namespace crescent;

  // Query folding: case-insensitive and trimmed.
  CHECK(CommandBarFold(u"  GitHub ") == u"github");
  CHECK(CommandBarURLText(GURL("https://www.example.com/")) == u"example.com");
  CHECK(CommandBarURLText(GURL("https://Docs.Example.com/a/B")) == u"docs.example.com/a/b");

  // Name start > word start > substring; single characters never substring.
  CHECK_EQ(CommandBarLabelScore(u"git", u"GitHub Issues", 3, 2, 1), 3);
  CHECK_EQ(CommandBarLabelScore(u"iss", u"GitHub Issues", 3, 2, 1), 2);
  CHECK_EQ(CommandBarLabelScore(u"hub", u"GitHub Issues", 3, 2, 1), 1);
  CHECK_EQ(CommandBarLabelScore(u"h", u"GitHub Issues", 3, 2, 1), 0);
  CHECK_EQ(CommandBarLabelScore(u"i", u"GitHub Issues", 3, 2, 1), 2);
  CHECK_EQ(CommandBarLabelScore(u"", u"GitHub", 3, 2, 1), 0);
  CHECK_EQ(CommandBarLabelScore(u"zz", u"GitHub", 3, 2, 1), 0);

  // Pins match the visible name and the saved URL (stashed pins have no
  // committed URL); the best of the two wins.
  const GURL saved("https://www.example.com/inbox");
  CHECK_EQ(CommandBarPageScore(u"mail", u"Mail", saved), kCommandBarNameStartScore);
  CHECK_EQ(CommandBarPageScore(u"exam", u"Mail", saved), kCommandBarSitePageScore);  // only somewhere on that site
  CHECK_EQ(CommandBarPageScore(u"exam", u"Mail", GURL("https://www.example.com/")), kCommandBarHostStartScore);  // the site's own page
  CHECK_EQ(CommandBarPageScore(u"example.com/in", u"Mail", saved), kCommandBarHostStartScore);  // an address typed into its path
  CHECK_LT(kCommandBarSitePageScore, 1300);
  CHECK_EQ(CommandBarPageScore(u"inbox", u"Mail", saved), kCommandBarURLSubstringScore);
  CHECK_EQ(CommandBarPageScore(u"in", u"Mail", saved), 0);
  CHECK_EQ(CommandBarPageScore(u"www", u"Mail", saved), 0);  // www. is ignored.
  CHECK_EQ(CommandBarPageScore(u"mail", u"Mail", GURL()), kCommandBarNameStartScore);

  // Actions only match typed text at a word start or through an alias.
  CHECK_EQ(CommandBarActionScore(u"", u"Add Right Split", {u"split right"}), 0);
  CHECK_EQ(CommandBarActionScore(u"add", u"Add Right Split", {u"split right"}),
           kCommandBarActionPrefixScore);
  CHECK_EQ(CommandBarActionScore(u"add right split", u"Add Right Split", {u"split right"}),
           kCommandBarNameStartScore);
  CHECK_LT(CommandBarActionScore(u"clea", u"Clear Today", {}), 1300);
  CHECK_EQ(CommandBarActionScore(u"split", u"Add Right Split", {u"split right"}),
           kCommandBarActionWordScore);
  CHECK_EQ(CommandBarActionScore(u"split r", u"Add Right Split", {u"split right"}),
           kCommandBarAliasScore);
  CHECK_EQ(CommandBarActionScore(u"settings", u"Settings", {u"preferences"}),
           kCommandBarNameStartScore);
  CHECK_EQ(CommandBarActionScore(u"pref", u"Settings", {u"preferences"}),
           kCommandBarAliasScore);
  CHECK_EQ(CommandBarActionScore(u"x", u"Settings", {u"preferences"}), 0);
  // Empty aliases never match (regression: "".starts_with matched anything).
  CHECK_EQ(CommandBarActionScore(u"zzz", u"Settings", {u"", u""}), 0);

  // Merge order: higher first, stable on ties, limited.
  const std::vector<int> scores = {1300, 1400, 1300, 900, 1400};
  CHECK((CommandBarMergeOrder(scores, 8) == std::vector<size_t>{1, 4, 0, 2, 3}));
  CHECK((CommandBarMergeOrder(scores, 2) == std::vector<size_t>{1, 4}));
  CHECK(CommandBarMergeOrder({}, 8).empty());

  // The owner's case (2026-12-26): ten pinned videos, "youtube" typed. The site comes first, the search second, then three of the videos; the others only where there is room.
  {
    using crescent::CommandBarIsSitePage, crescent::CommandBarKeepSearchNear, crescent::CommandBarSite, crescent::CommandBarSiteScore, crescent::CommandBarThinSites;
    const GURL video("https://www.youtube.com/watch?v=1");
    CHECK(CommandBarSite(u"youtube", video) == "youtube.com" && CommandBarSite(u"youtube.com", video) == "youtube.com" && CommandBarSite(u"you", video) == "youtube.com");
    CHECK(CommandBarSite(u"yo", video).empty() && CommandBarSite(u"tube", video).empty() && CommandBarSite(u"youtube music", video).empty() && CommandBarSite(u"youtube.com/w", video).empty());
    CHECK(CommandBarSite(u"127", GURL("http://127.0.0.1:3000/a")).empty() && CommandBarSite(u"localhost", GURL("http://localhost/a")).empty() && CommandBarSite(u"abc", GURL("file:///abc")).empty());
    CHECK(CommandBarSiteScore(u"youtube", "youtube.com") > kCommandBarNameStartScore && CommandBarSiteScore(u"youtube.com", "youtube.com") > kCommandBarNameStartScore);
    CHECK_LT(CommandBarSiteScore(u"youtu", "youtube.com"), 1300);  // still being typed: Return searches
    CHECK(CommandBarIsSitePage(GURL("https://www.youtube.com/"), "youtube.com") && !CommandBarIsSitePage(video, "youtube.com") && !CommandBarIsSitePage(GURL("https://youtube.com/?x=1"), "youtube.com"));
    CHECK(CommandBarSite(u"example", GURL("https://example.com:8443/a")).empty() && !CommandBarIsSitePage(GURL("https://youtube.com/#/a"), "youtube.com"));
    // Of several sites the one that fits best, then the one with the most pages; two that are as good as each other leave the search first.
    using crescent::CommandBarBestSite;
    CHECK(CommandBarBestSite(u"docs", {{"docs.google.com", 4}, {"docs.example.com", 1}, {"docsend.com", 9}}) == std::make_pair(std::string("docs.google.com"), crescent::kCommandBarSiteScore));
    CHECK_LT(CommandBarBestSite(u"docs", {{"docs.google.com", 2}, {"docs.example.com", 2}}).second, 1300);
    CHECK(CommandBarBestSite(u"docs", {}).first.empty());
    std::vector<int> found;
    std::vector<std::string> on;
    for (int i = 0; i < 10; ++i) {
      found.push_back(CommandBarPageScore(u"youtube", u"Interview", video));
      on.push_back(CommandBarSite(u"youtube", video));
    }
    found.push_back(1300);  // 10: the search for what was typed
    on.emplace_back();
    found.push_back(900);   // 11: a page of the history
    on.emplace_back();
    found.push_back(CommandBarSiteScore(u"youtube", "youtube.com"));  // 12
    on.emplace_back();
    CommandBarThinSites(&found, on);
    CHECK((CommandBarMergeOrderKeeping(found, 5, {10}) == std::vector<size_t>{12, 10, 0, 1, 2}));
    CHECK((CommandBarMergeOrderKeeping(found, 8, {10}) == std::vector<size_t>{12, 10, 0, 1, 2, 11, 3, 4}));
    // A video found by its own name still comes first, with the search right behind it.
    CHECK(CommandBarPageScore(u"parker", u"Parker Conrad Interview", video) == kCommandBarNameStartScore);
    std::vector<size_t> order = {4, 5, 6, 7, 3};
    CommandBarKeepSearchNear(&order, 3);
    CHECK((order == std::vector<size_t>{4, 3, 5, 6, 7}));
    CommandBarKeepSearchNear(&order, 4);
    CHECK((order == std::vector<size_t>{4, 3, 5, 6, 7}));
    CommandBarKeepSearchNear(&order, 9);
    CHECK((order == std::vector<size_t>{4, 3, 5, 6, 7}));
    // The rows of a provider the person asked for stay in front of it.
    order = {4, 5, 6, 7, 3};
    CommandBarKeepSearchNear(&order, 3, 2);
    CHECK((order == std::vector<size_t>{4, 5, 6, 3, 7}));
    CommandBarKeepSearchNear(&order, 3, 2);
    CHECK((order == std::vector<size_t>{4, 5, 6, 3, 7}));
    CommandBarKeepSearchNear(&order, 7, 5);
    CHECK((order == std::vector<size_t>{4, 5, 6, 3, 7}));
  }

  // Where an opened page goes (Navigate and the entries of commands.jsonc share it): only the default destination uses the bar's target tab.
  CHECK(CommandBarOpenPlaceFor(CommandBarDestination::kDefault, false, true) == CommandBarOpenPlace::kNewForegroundTab);  // Cmd+T
  CHECK(CommandBarOpenPlaceFor(CommandBarDestination::kDefault, true, true) == CommandBarOpenPlace::kTargetTab);          // blank window, Cmd+L
  CHECK(CommandBarOpenPlaceFor(CommandBarDestination::kDefault, true, false) == CommandBarOpenPlace::kNewForegroundTab);   // the target is gone
  CHECK(CommandBarOpenPlaceFor(CommandBarDestination::kBackgroundTab, true, true) == CommandBarOpenPlace::kBackgroundTab);
  CHECK(CommandBarOpenPlaceFor(CommandBarDestination::kNewTab, true, true) == CommandBarOpenPlace::kNewForegroundTab);
  CHECK(CommandBarOpenPlaceFor(CommandBarDestination::kSplitView, true, true) == CommandBarOpenPlace::kSplitView);

  std::cout << "COMMAND_BAR_RANKING_PASS\n";

  // A provider's rows lead, in its program's order: row i scores the template-with-text score less i, and every other result goes below the last row, however high an
  // autocomplete match says it is. The entry a key was bound to keeps the highest score there is.
  CHECK_EQ(kCommandBarProviderScore, kCommandBarNameStartScore + 100);
  CHECK_EQ(CommandBarScoreBelowProvider(2000, 0), 2000);
  CHECK_EQ(CommandBarScoreBelowProvider(2000, 1), kCommandBarProviderScore - 1);
  CHECK_EQ(CommandBarScoreBelowProvider(2000, 3), kCommandBarProviderScore - 3);
  CHECK_EQ(CommandBarScoreBelowProvider(900, 3), 900);
  CHECK_EQ(CommandBarScoreBelowProvider(std::numeric_limits<int>::max(), 3), std::numeric_limits<int>::max());
  {
    // Two history rows (one above any provider row), then three rows of a provider.
    std::vector<int> found = {2000, 1300};
    for (int& score : found) score = CommandBarScoreBelowProvider(score, 3);
    for (int row = 0; row < 3; ++row) found.push_back(kCommandBarProviderScore - row);
    CHECK((CommandBarMergeOrder(found, 8) == std::vector<size_t>{2, 3, 4, 0, 1}));
    CHECK((CommandBarMergeOrder(found, 2) == std::vector<size_t>{2, 3}));
  }
  // The bar's own merge (CommandBarMergeOrderLed): the best action and the best Space keep a row of their own, but never one of a provider's, however short the list is.
  {
    // An action and a Space (reserved), two suggestions, then six rows of a provider.
    std::vector<int> found = {1240, 1240, 1300, 1290};
    std::vector<size_t> leading;
    for (int row = 0; row < 6; ++row) {
      leading.push_back(found.size());
      found.push_back(kCommandBarProviderScore - row);
    }
    CHECK((CommandBarMergeOrderLed(found, 3, {0, 1}, leading) == std::vector<size_t>{4, 5, 6}));
    CHECK((CommandBarMergeOrderLed(found, 6, {0, 1}, leading) == std::vector<size_t>{4, 5, 6, 7, 8, 9}));
    CHECK((CommandBarMergeOrderLed(found, 8, {0, 1}, leading) == std::vector<size_t>{4, 5, 6, 7, 8, 9, 0, 1}));
    // With two rows of a provider and room for three, the reserved action takes the place of a suggestion and the Space is left out.
    CHECK((CommandBarMergeOrderLed({1240, 1240, 1300, 1290, 1500, 1499}, 3, {0, 1}, {4, 5}) == std::vector<size_t>{4, 5, 0}));
  }
  // The row that says why a provider cannot run leads in the same way: over a template that shares its alias, a typed address and a suggestion, but not over the entry a
  // key was bound to.
  {
    const int bound = std::numeric_limits<int>::max();
    const std::vector<int> found = {kCommandBarProviderScore, 2000, kCommandBarProviderScore, kCommandBarNameStartScore + 50, 1300};
    CHECK((CommandBarMergeOrderLed(found, 8, {0}, {2}) == std::vector<size_t>{2, 0, 1, 3, 4}));
    CHECK((CommandBarMergeOrderLed({bound, 2000, kCommandBarProviderScore}, 8, {0}, {2}) == std::vector<size_t>{0, 2, 1}));
    CHECK((CommandBarMergeOrderLed(found, 8, {0}, {}) == CommandBarMergeOrder(found, 8)));
  }

  // Catalog commands also match by the initials of their name.
  CHECK(CommandBarInitials(u"Show / Hide Sidebar") == u"shs");
  CHECK(CommandBarInitials(u"Switch to Split Pane 2") == u"stsp2");
  CHECK(CommandBarInitials(u"Copy URL as Markdown") == u"cuam");
  CHECK_EQ(CommandBarActionScore(u"shs", u"Show / Hide Sidebar", {}), kCommandBarActionWordScore);
  CHECK_EQ(CommandBarActionScore(u"cua", u"Copy URL as Markdown", {}), kCommandBarActionWordScore);
  CHECK_EQ(CommandBarActionScore(u"s", u"Show / Hide Sidebar", {}), kCommandBarActionPrefixScore);
  CHECK_EQ(CommandBarActionScore(u"h", u"Show / Hide Sidebar", {}), kCommandBarActionWordScore);
  CHECK_EQ(CommandBarActionScore(u"xq", u"Show / Hide Sidebar", {}), 0);
  CHECK_LT(CommandBarActionScore(u"fip", u"Find in Page", {}), 1300);
  // Spaces and folders: matched by name, always below the verbatim search.
  CHECK_EQ(CommandBarPlaceScore(u"work", u"Work"), kCommandBarActionPrefixScore);
  CHECK_EQ(CommandBarPlaceScore(u"proj", u"Side Projects"), kCommandBarActionWordScore);
  CHECK_EQ(CommandBarPlaceScore(u"oje", u"Side Projects"), kCommandBarURLSubstringScore);
  CHECK_EQ(CommandBarPlaceScore(u"oj", u"Side Projects"), 0);
  CHECK_EQ(CommandBarPlaceScore(u"", u"Work"), 0);
  CHECK_LT(CommandBarPlaceScore(u"work", u"Work"), 1300);
  // A matching command keeps a row even when suggestions outscore it.
  {
    const std::vector<int> mixed = {1300, 1290, 1280, 1270, 1150, 1240};
    CHECK((CommandBarMergeOrderKeeping(mixed, 3, {4}) == std::vector<size_t>{0, 1, 4}));
    CHECK((CommandBarMergeOrderKeeping(mixed, 3, {4, 5}) == std::vector<size_t>{0, 5, 4}));
    CHECK((CommandBarMergeOrderKeeping(mixed, 8, {4}) == CommandBarMergeOrder(mixed, 8)));
    CHECK((CommandBarMergeOrderKeeping(mixed, 3, {}) == CommandBarMergeOrder(mixed, 3)));
    CHECK((CommandBarMergeOrderKeeping(mixed, 3, {99}) == CommandBarMergeOrder(mixed, 3)));
  }
  std::cout << "COMMAND_BAR_CATALOG_MATCH_PASS\n";

  using D = CommandBarDestination;
  CHECK(CommandBarDestinationFor(false, false, false) == D::kDefault);
  CHECK(CommandBarDestinationFor(true, false, false) == D::kBackgroundTab);
  CHECK(CommandBarDestinationFor(true, true, false) == D::kNewTab);
  CHECK(CommandBarDestinationFor(false, true, false) == D::kSplitView);
  // Option (or Control on macOS) promises nothing: no Quick Window.
  CHECK(CommandBarDestinationFor(false, false, true) == D::kDefault);
  CHECK(CommandBarDestinationFor(true, true, true) == D::kDefault);
  CHECK(CommandBarDestinationHint(D::kDefault).empty());
  CHECK(CommandBarDestinationHint(D::kSplitView) == u"Open in Split View");
  std::cout << "COMMAND_BAR_DESTINATION_PASS\n";

  // Keyword search (command_bar_scope.h).
  {
    using crescent::SplitKeywordText;
    const auto yt = SplitKeywordText(u"yt cats and dogs");
    CHECK(yt.word == u"yt" && yt.rest == u"cats and dogs" && yt.spaced);
    const auto bare = SplitKeywordText(u"@tabs");
    CHECK(bare.word == u"@tabs" && bare.rest.empty() && !bare.spaced);
    CHECK(SplitKeywordText(u" yt").word.empty() && SplitKeywordText(u"").word.empty());
    CHECK(SplitKeywordText(u"yt ").spaced && SplitKeywordText(u"yt ").rest.empty());
    // The ideographic space ends a keyword too (full-width input).
    const auto wide = SplitKeywordText(u"yt\u3000cats");
    CHECK(wide.word == u"yt" && wide.spaced && wide.rest == u"cats");
    CHECK(SplitKeywordText(u"\u3000yt").word.empty());
    CHECK(crescent::IsKeywordSpace(u' ') && crescent::IsKeywordSpace(u'\u3000') &&
          !crescent::IsKeywordSpace(u'\t') && !crescent::IsKeywordSpace(u'\u00a0'));
    CHECK(crescent::BarScopeLabel(crescent::BarScope::kEngine, u"YouTube") == u"Search YouTube");
    CHECK(crescent::BarScopeLabel(crescent::BarScope::kSpaces, u"") == u"Spaces");
    // A group of the person's own menu (menus.toml) is a scope with its title as the pill and "Find in <title>" in the field.
    CHECK(crescent::BarScopeLabel(crescent::BarScope::kMenu, u"Work \u203a CI") == u"Work \u203a CI");
    CHECK(crescent::BarScopePlaceholder(crescent::BarScope::kMenu, u"Work") == u"Find in Work");
    CHECK(crescent::BarScopePlaceholder(crescent::BarScope::kMenu, u"") == u"Find in this menu");
    CHECK(crescent::BarScopePlaceholder(crescent::BarScope::kActions, u"") == u"Find an action");
    {
      // Enter a group, go in again, go up one level at a time (Backspace in an empty field), or leave at once (Escape).
      const auto parsed = crescent::config::Parse(
          "[menu.work]\ntitle = \"Work\"\naliases = [\"w\"]\n[menu.work.ci]\ntitle = \"CI\"\n[menu.work.ci.rerun]\ncommand = \"tab.archive\"\n"
          "[menu.work.block]\ncommand = \"site.toggle_blocking\"\ntitle = \"Blocking\"\n[menu.play]\ntitle = \"Play\"\n");
      CHECK(parsed.ok);
      const crescent::config::MenusResolved menus = crescent::config::ResolveMenus(parsed.value, {});
      CHECK(menus.warnings.empty());
      crescent::MenuGroupPath path;
      CHECK(path.empty() && path.depth() == 0 && path.current().empty());
      path.Enter("work");
      CHECK(!path.empty() && path.current() == "work" && path.Label(menus) == u"Work");
      path.Enter("work.ci");
      CHECK(path.depth() == 2 && path.current() == "work.ci" && path.Label(menus) == u"Work \u203a CI");
      CHECK(path.Up() && path.current() == "work");  // Backspace: one level up, still in the menu
      CHECK(!path.Up() && path.empty());              // and the next one leaves it
      path.Enter("work");
      path.Enter("work.ci");
      CHECK(path.Leave().scope == crescent::BarScope::kNone);  // Escape
      CHECK(path.empty());
      // Entered from @actions, Escape (or the last Backspace) gives @actions back.
      path.Enter("work", crescent::BarScope::kActions, u"@actions");
      path.Enter("work.ci");
      const crescent::MenuOrigin origin = path.Leave();
      CHECK(path.empty() && origin.scope == crescent::BarScope::kActions && origin.keyword == u"@actions");
      // A group whose table is gone from the file (it changed while the bar was open) is left.
      path.Enter("work");
      path.Enter("work.ci");
      CHECK(!path.Trim(menus));
      CHECK(path.Trim(crescent::config::ResolveMenus(crescent::config::Parse("[menu.play]\ntitle = \"Play\"\n").value, {})) && path.empty());

      // What a group lists: its rows and groups in the file's order, the rows whose command can run here, found by title or the command's own name.
      auto facts = [](const crescent::config::MenuNode& node) {
        crescent::MenuRowFacts known;
        known.own_name = node.command == "tab.archive" ? u"Archive Tab" : u"Toggle Blocking on This Site";
        known.available = node.command != "site.toggle_blocking";  // as when the page cannot be blocked
        return known;
      };
      auto ids = [&](std::string_view group, std::u16string_view query) {
        std::string out;
        for (const crescent::MenuListedRow& row : crescent::MenuGroupRows(menus, group, query, facts)) out += (out.empty() ? "" : " ") + row.node->id;
        return out;
      };
      CHECK(ids("", u"") == "work play");
      CHECK(ids("work", u"") == "work.ci");  // the Blocking row cannot run here
      CHECK(ids("work.ci", u"") == "work.ci.rerun");
      CHECK(ids("work.ci", u"archive") == "work.ci.rerun");  // found by the command's own name
      CHECK(ids("work.ci", u"zzz").empty() && ids("play", u"").empty() && ids("work", u"play").empty());
      CHECK(ids("", u"w") == "work" && ids("", u"pla") == "play");
      CHECK(crescent::MenuGroupForAlias(menus, u"W") != nullptr && crescent::MenuGroupForAlias(menus, u"W")->id == "work" && crescent::MenuGroupForAlias(menus, u"work") == nullptr);
    }
    using crescent::WithoutAiOverviews;
    using crescent::WithSafeSearch;
    auto spec = [](const char* url) { return WithoutAiOverviews(GURL(url)).spec(); };
    CHECK(spec("https://www.google.com/search?q=cats") == "https://www.google.com/search?q=cats&udm=14");
    CHECK(spec("https://www.google.co.uk/search?q=a&hl=en") == "https://www.google.co.uk/search?q=a&hl=en&udm=14");
    CHECK(spec("https://google.de/search?q=a") == "https://google.de/search?q=a&udm=14");
    CHECK(spec("https://www.google.com.au/search?q=a") == "https://www.google.com.au/search?q=a&udm=14");
    // Left alone: a kind already chosen, no query, not a search, not Google.
    CHECK(spec("https://www.google.com/search?q=cats&udm=2") == "https://www.google.com/search?q=cats&udm=2");
    CHECK(spec("https://www.google.com/search?tbm=isch") == "https://www.google.com/search?tbm=isch");
    CHECK(spec("https://www.google.com/search?q=cats&tbm=isch") == "https://www.google.com/search?q=cats&tbm=isch");
    CHECK(spec("https://www.google.com/maps?q=cats") == "https://www.google.com/maps?q=cats");
    CHECK(spec("https://google.example.com/search?q=a") == "https://google.example.com/search?q=a");
    CHECK(spec("https://notgoogle.com/search?q=a") == "https://notgoogle.com/search?q=a");
    CHECK(spec("https://www.google.evil.co.uk/search?q=a") == "https://www.google.evil.co.uk/search?q=a");
    using crescent::WithoutOtherEnginesAi;
    auto others = [](const char* url) { return WithoutOtherEnginesAi(GURL(url)).spec(); };
    // DuckDuckGo: its no-AI site, the same search with every AI feature off.
    CHECK(others("https://duckduckgo.com/?q=cats") == "https://noai.duckduckgo.com/?q=cats");
    CHECK(others("https://www.duckduckgo.com/?q=cats&t=h_&ia=web") == "https://noai.duckduckgo.com/?q=cats&t=h_&ia=web");
    CHECK(others("https://DuckDuckGo.com/?q=a%20b&kp=1") == "https://noai.duckduckgo.com/?q=a%20b&kp=1");
    // Left alone there: already the no-AI site, the AI chat, no query, another page of the site, look-alikes.
    CHECK(others("https://noai.duckduckgo.com/?q=cats") == "https://noai.duckduckgo.com/?q=cats");
    CHECK(others("https://duckduckgo.com/?q=cats&ia=chat") == "https://duckduckgo.com/?q=cats&ia=chat");
    CHECK(others("https://duckduckgo.com/?q=cats&duckai=1") == "https://duckduckgo.com/?q=cats&duckai=1");
    CHECK(others("https://duckduckgo.com/") == "https://duckduckgo.com/");
    CHECK(others("https://duckduckgo.com/html?q=cats") == "https://duckduckgo.com/html?q=cats");
    CHECK(others("https://html.duckduckgo.com/html?q=cats") == "https://html.duckduckgo.com/html?q=cats");
    CHECK(others("https://notduckduckgo.com/?q=cats") == "https://notduckduckgo.com/?q=cats");
    CHECK(others("https://duckduckgo.com.evil.example/?q=cats") == "https://duckduckgo.com.evil.example/?q=cats");
    CHECK(others("https://evil.example/duckduckgo.com/?q=cats") == "https://evil.example/duckduckgo.com/?q=cats");
    CHECK(others("ftp://duckduckgo.com/?q=cats") == "ftp://duckduckgo.com/?q=cats");
    // Brave Search: summary=0, unless the page already says.
    CHECK(others("https://search.brave.com/search?q=cats") == "https://search.brave.com/search?q=cats&summary=0");
    CHECK(others("https://search.brave.com/search?q=cats&source=web") == "https://search.brave.com/search?q=cats&source=web&summary=0");
    CHECK(others("https://search.brave.com/search?q=cats&summary=1") == "https://search.brave.com/search?q=cats&summary=1");
    CHECK(others("https://search.brave.com/images?q=cats") == "https://search.brave.com/images?q=cats");
    CHECK(others("https://search.brave.com/search") == "https://search.brave.com/search");
    CHECK(others("https://brave.com/search?q=cats") == "https://brave.com/search?q=cats");
    CHECK(others("https://search.brave.com.evil.example/search?q=cats") == "https://search.brave.com.evil.example/search?q=cats");
    // Bing has no switch in its address that Crescent can use; its pages are left as they are.
    CHECK(others("https://www.bing.com/search?q=cats") == "https://www.bing.com/search?q=cats");
    // An encoded selector counts the same: the engine reads "ia=%63hat" as chat.
    CHECK(others("https://duckduckgo.com/?q=cats&ia=%63hat") == "https://duckduckgo.com/?q=cats&ia=%63hat");
    CHECK(others("https://duckduckgo.com/?q=cats&ia=CHAT") == "https://duckduckgo.com/?q=cats&ia=CHAT");
    CHECK(others("https://duckduckgo.com/?q=cats&%64uckai=1") == "https://duckduckgo.com/?q=cats&%64uckai=1");
    CHECK(others("https://duckduckgo.com/?%71=cats") == "https://noai.duckduckgo.com/?%71=cats");  // "%71" is "q"
    CHECK(others("https://duckduckgo.com/?q=cats&ia=web%63hat") == "https://noai.duckduckgo.com/?q=cats&ia=web%63hat");
    // The Google rule leaves these engines alone, and this one leaves Google alone.
    CHECK(spec("https://duckduckgo.com/?q=cats") == "https://duckduckgo.com/?q=cats");
    CHECK(spec("https://search.brave.com/search?q=cats") == "https://search.brave.com/search?q=cats");
    CHECK(others("https://www.google.com/search?q=cats") == "https://www.google.com/search?q=cats");
    CHECK(crescent::QueryValue("a=1&ia=chat&b", "ia") == "chat" && crescent::QueryValue("ia", "ia").empty() &&
          crescent::QueryValue("a=1", "ia").empty() && crescent::QueryValue("xia=chat", "ia").empty());
    // SafeSearch still reaches DuckDuckGo's no-AI site (the order is no-AI first, then SafeSearch).
    CHECK(WithSafeSearch(WithoutOtherEnginesAi(GURL("https://duckduckgo.com/?q=cats"))).spec() ==
          "https://noai.duckduckgo.com/?q=cats&kp=1");
    // SafeSearch: Google, Bing and DuckDuckGo get their parameter once; others and look-alikes are left alone.
    auto safe = [](const char* url) { return WithSafeSearch(GURL(url)).spec(); };
    CHECK(safe("https://www.google.com/search?q=cats") == "https://www.google.com/search?q=cats&safe=active");
    CHECK(safe("https://www.google.co.uk/search?q=a&udm=14") == "https://www.google.co.uk/search?q=a&udm=14&safe=active");
    CHECK(safe("https://www.bing.com/search?q=cats") == "https://www.bing.com/search?q=cats&adlt=strict");
    CHECK(safe("https://bing.com/search?q=a&form=x") == "https://bing.com/search?q=a&form=x&adlt=strict");
    CHECK(safe("https://duckduckgo.com/?q=cats") == "https://duckduckgo.com/?q=cats&kp=1");
    CHECK(safe("https://www.duckduckgo.com/?q=cats&ia=web") == "https://www.duckduckgo.com/?q=cats&ia=web&kp=1");
    // The page already says: the person's choice stands.
    CHECK(safe("https://www.google.com/search?q=cats&safe=off") == "https://www.google.com/search?q=cats&safe=off");
    CHECK(safe("https://www.bing.com/search?q=cats&adlt=off") == "https://www.bing.com/search?q=cats&adlt=off");
    CHECK(safe("https://duckduckgo.com/?q=cats&kp=-2") == "https://duckduckgo.com/?q=cats&kp=-2");
    // Not a results page, no query, another engine, or a look-alike host.
    CHECK(safe("https://www.google.com/maps?q=cats") == "https://www.google.com/maps?q=cats");
    CHECK(safe("https://www.google.com/search?hl=en") == "https://www.google.com/search?hl=en");
    CHECK(safe("https://www.bing.com/images?q=cats") == "https://www.bing.com/images?q=cats");
    CHECK(safe("https://duckduckgo.com/html?q=cats") == "https://duckduckgo.com/html?q=cats");
    CHECK(safe("https://search.brave.com/search?q=cats") == "https://search.brave.com/search?q=cats");
    CHECK(safe("https://bing.com.evil.example/search?q=a") == "https://bing.com.evil.example/search?q=a");
    CHECK(safe("https://notduckduckgo.com/?q=a") == "https://notduckduckgo.com/?q=a");
    CHECK(safe("https://www.google.evil.co.uk/search?q=a") == "https://www.google.evil.co.uk/search?q=a");
    CHECK(safe("ftp://www.bing.com/search?q=a") == "ftp://www.bing.com/search?q=a");
    // A parameter whose name merely contains ours doesn't count as ours.
    CHECK(safe("https://www.google.com/search?q=a&unsafe=1") == "https://www.google.com/search?q=a&unsafe=1&safe=active");
    CHECK(crescent::QueryHasKey("a=1&safe=off", "safe") && !crescent::QueryHasKey("a=safe&b", "safe") &&
          !crescent::QueryHasKey("", "safe") && crescent::QueryHasKey("safe", "safe"));
    // A file on this computer is offered to a typed path only.
    const GURL preview("file:///private/var/folders/0b/bx5/T/preview/630c/index.html#camera=103.8500,1.5,11");
    for (const char16_t* typed : {u"8500 x 5", u"5", u"x", u"preview", u"index", u"private/var", u"", u"a:b"})
      CHECK(!crescent::CommandBarOffersAddress(typed, preview));
    for (const char16_t* typed : {u"file:///private", u"FILE:", u"/private/var", u"  /private", u"~/notes", u"C:\\notes", u"c:/notes", u"\\\\server\\share"})
      CHECK(crescent::CommandBarOffersAddress(typed, preview));
    CHECK(crescent::CommandBarOffersAddress(u"8500 x 5", GURL("https://example.com/8500x5")));
    std::cout << "COMMAND_BAR_SCOPE_PASS\n";
  }
  return 0;
}
