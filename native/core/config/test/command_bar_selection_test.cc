// Copyright 2026 Crescent Authors. MIT License.
// Tests for chromium/crescent/command_bar_selection.h: which row of an open command bar is selected after its rows were made again. A row put ahead of the selected one,
// one that is gone or runs something else now, late results of the typed text, results and a changed file together, a new text, a lost selection, a deleted row, a chosen
// row that keeps its place, the pointer, one row twice, the address of a search, and what an entry of commands.jsonc does as one text.
#include <cstddef>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crescent/command_bar_selection.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"

using namespace crescent;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

using Rows = std::vector<std::string>;

BarSelection At(int index, bool chosen) {
  BarSelection selection;
  selection.index = index;
  selection.chosen = chosen;
  return selection;
}
BarSelection Lost() {
  BarSelection selection;
  selection.lost = true;
  return selection;
}
std::string Said(const BarSelection& s) { return std::to_string(s.index) + (s.chosen ? " chosen" : "") + (s.lost ? " lost" : "") + (s.fresh ? " fresh" : ""); }
void CheckIs(const BarSelection& got, const BarSelection& want, const std::string& what) { Check(got == want, what + ": got " + Said(got) + ", want " + Said(want)); }

BarSelection Fresh() {
  BarSelection selection;
  selection.fresh = true;
  return selection;
}
// A list in which `row` is the selected one.
Rows ListWith(const BarSelection& selection, const std::string& row) {
  Rows rows;
  for (int i = 0; i < selection.index; ++i) rows.push_back("above " + std::to_string(i));
  rows.push_back(row);
  return rows;
}

void AFileChanged() {
  const auto after = [](const BarSelection& before, const char* row, const Rows& rows) {
    return BarSelectionAfter(BarRefresh::kElsewhere, before, ListWith(before, row), rows, rows.empty() ? -1 : 0);
  };
  CheckIs(after(At(0, false), "a", {"new", "a", "b"}), At(1, true), "a row put ahead of the first one, which nobody chose");
  CheckIs(after(At(1, true), "b", {"new", "a", "b"}), At(2, true), "a row put ahead of a chosen one");
  CheckIs(after(At(1, true), "b", {"b", "a"}), At(0, true), "a chosen row that is the first now is still chosen");
  CheckIs(after(At(0, false), "a", {"a", "new"}), At(0, false), "a row that stays where it was");
  CheckIs(after(At(1, true), "b", {"a", "other", "c"}), Lost(), "a chosen row whose place has another now");
  CheckIs(after(At(0, false), "a", {"other", "b"}), Lost(), "the first row, not chosen, whose place has another now");
  CheckIs(after(At(0, false), "a", {}), Lost(), "no row is left");
  CheckIs(after(At(-1, false), "", {"a", "b"}), At(-1, false), "nothing was selected (the page's own address): nothing is, and nothing was lost");
}

void OneRowTwice() {
  const auto after = [](int before, const Rows& rows) { return BarSelectionAfter(BarRefresh::kElsewhere, At(before, true), ListWith(At(before, true), "a"), rows, 0).index; };
  Check(after(3, {"a", "x", "y", "z", "a"}) == 4, "the nearest one is below");
  Check(after(1, {"a", "x", "y", "a"}) == 0, "the nearest one is above");
  Check(after(2, {"a", "x", "a", "a"}) == 2, "the one in its place");
  Check(after(0, {"x", "a", "a"}) == 1, "both are below");
}

void ResultsOfTheText() {
  const auto after = [](const BarSelection& before, const char* row, const Rows& rows, int first) {
    return BarSelectionAfter(BarRefresh::kResults, before, ListWith(before, row), rows, first);
  };
  CheckIs(after(At(-1, false), "", {"a", "b"}, 0), At(0, false), "the first rows for a text");
  CheckIs(after(At(0, false), "a", {"better", "a"}, 0), At(0, false), "a better first result takes the place of a first row nobody chose");
  CheckIs(after(At(0, false), "a", {"a"}, -1), At(-1, false), "the page's own address: no row");
  CheckIs(after(At(1, true), "b", {"new", "a", "b"}, 0), At(2, true), "a chosen row is kept where it goes");
  CheckIs(after(At(1, true), "b", {"a", "c"}, 0), Lost(), "a chosen row that is gone");
}

void ALostSelectionStaysLost() {
  for (const BarRefresh why : {BarRefresh::kResults, BarRefresh::kElsewhere}) {
    CheckIs(BarSelectionAfter(why, Lost(), {"a"}, {"a", "b"}, 0), Lost(), "whatever arrives after it");
  }
}

// The bar makes the rows again as kElsewhere when a file changed and results came before the refresh of it.
void ResultsAndAChangedFileTogether() {
  const auto after = [](const BarSelection& before, const Rows& shown, const Rows& rows) { return BarSelectionAfter(BarRefresh::kElsewhere, before, shown, rows, 0); };
  CheckIs(after(At(0, false), {"run one", "b"}, {"run two", "late", "b"}), Lost(), "the first row runs another program now: it is not taken for the first result");
  CheckIs(after(At(0, false), {"a", "b"}, {"late", "a", "b"}), At(1, true), "a first row that did not change stays selected under a late result");
  CheckIs(after(Fresh(), {"a", "b"}, {"new", "a"}), At(0, false), "a new text typed meanwhile selects its first row");
}

void ANewText() {
  for (const BarRefresh why : {BarRefresh::kResults, BarRefresh::kElsewhere}) {
    CheckIs(BarSelectionAfter(why, Fresh(), {}, {"a"}, 0), At(0, false), "the first rows of the bar, or of a text");
    CheckIs(BarSelectionAfter(why, Fresh(), {}, {"a"}, -1), At(-1, false), "the page's own address");
    CheckIs(BarSelectionAfter(why, Fresh(), {"x"}, {}, -1), Fresh(), "a text that finds nothing yet is still new");
  }
  // An empty first list, then the first results while a file's refresh is waiting.
  CheckIs(BarSelectionAfter(BarRefresh::kElsewhere, BarSelectionAfter(BarRefresh::kResults, Fresh(), {}, {}, -1), {}, {"a", "b"}, 0), At(0, false), "the first row of the first list that has one");
  CheckIs(BarSelectionAfter(BarRefresh::kElsewhere, BarSelectionAfter(BarRefresh::kResults, At(0, false), {"x"}, {}, -1), {}, {"a"}, 0), At(0, false), "also after a list that emptied");
}

void ADeletedRow() {
  const Rows shown = {"a", "b", "c", "d"};
  const auto after = [&shown](int index, const Rows& rows) { return BarSelectionAfter(BarRefresh::kResults, At(index, true), shown, rows, rows.empty() ? -1 : 0, shown[static_cast<size_t>(index)]); };
  CheckIs(after(1, {"a", "c", "d"}), At(1, true), "the next row");
  CheckIs(after(1, {"new", "a", "d", "c"}), At(3, true), "the next row, wherever it is now");
  CheckIs(after(1, {"a", "d"}), At(1, true), "the one after it, when the next one went too");
  CheckIs(after(3, {"a", "b", "c", "new"}), At(2, true), "the last row: the one before it, not one nobody has seen");
  CheckIs(after(1, {"a", "b", "c", "d"}), At(1, true), "it is still there: it stays selected");
  CheckIs(after(0, {}), Fresh(), "an empty list is an ordinary one");
  CheckIs(BarSelectionAfter(BarRefresh::kResults, after(0, {}), {}, {"late"}, 0), At(0, false), "and the first row that comes then is selected");
  CheckIs(after(1, {"new"}), Lost(), "only rows nobody has seen");
  CheckIs(BarSelectionAfter(BarRefresh::kResults, At(2, true), shown, {"a", "d"}, 0, "b"), Lost(), "another row that is gone was not deleted");
  // The first row, which nobody chose.
  CheckIs(BarSelectionAfter(BarRefresh::kResults, At(0, false), shown, {"new", "b", "c"}, 0, "a"), At(1, true), "the default row: the next one is selected, and stays");
  CheckIs(BarSelectionAfter(BarRefresh::kResults, At(0, false), shown, {"new", "a", "b"}, 0, "a"), At(0, false), "the default row, not gone yet: as ever");
  CheckIs(BarSelectionAfter(BarRefresh::kResults, At(0, false), shown, {"new", "b"}, 0, "c"), At(0, false), "the default row, when another was deleted");
}

void AChosenRowKeepsAPlace() {
  using Order = std::vector<size_t>;
  Check(BarOrderKeeping({4, 0, 1, 2}, 3, 2) == Order({4, 0, 2}), "it takes the last place of a list that was too long");
  Check(BarOrderKeeping({4, 0, 1}, 3, 2) == Order({4, 0, 2}), "and of one that is cut already");
  Check(BarOrderKeeping({4, 0, 2}, 3, 2) == Order({4, 0, 2}), "it has a place");
  Check(BarOrderKeeping({4, 0}, 3, 2) == Order({4, 0, 2}), "there is room");
  Check(BarOrderKeeping({4, 0, 1, 2}, 3, std::nullopt) == Order({4, 0, 1}), "no row is chosen");
  Check(BarOrderKeeping({1, 0}, 0, 0).empty(), "a list with no room");
  // Eight rows, the last one chosen, and a provider's eight rows that arrive and lead.
  Rows shown;
  for (int i = 0; i < 8; ++i) shown.push_back("own " + std::to_string(i));
  Rows all;
  for (int i = 0; i < 8; ++i) all.push_back("provider " + std::to_string(i));
  all.insert(all.end(), shown.begin(), shown.end());
  Order order;
  for (size_t i = 0; i < all.size(); ++i) order.push_back(i);
  Rows rows;
  for (const size_t index : BarOrderKeeping(order, 8, 15)) rows.push_back(all[index]);
  Check(rows.size() == 8, "the list is no longer");
  CheckIs(BarSelectionAfter(BarRefresh::kResults, At(7, true), shown, rows, 0), At(7, true), "and the chosen row is still selected");
}

void ThePointer() {
  BarPointer pointer;
  Check(pointer.Moved(5, 5), "the first place is news");
  Check(!pointer.Moved(5, 5), "a list made again under a still pointer");
  Check(pointer.Moved(5, 6) && pointer.Moved(6, 6), "up or down, and sideways");
  Check(!pointer.Moved(6, 6), "and still again");
  // Pointing at the first row, which was selected by default, is a choice: a better result does not take its place.
  CheckIs(BarSelectionAfter(BarRefresh::kResults, At(0, true), {"a", "b"}, {"better", "a", "b"}, 0), At(1, true), "the row under the pointer stays selected");
}

void TheAddressOfASearch() {
  const std::string plain = "https://www.google.com/search?q=mercury&oq=merc&sourceid=chrome";
  Check(BarSearchAddress("https://www.google.com/search?q=mercury&oq=merc&gs_lcrp=EgZjaHJv&aqs=chrome..69&sourceid=chrome") == plain, "what the search box counts is left out");
  Check(BarSearchAddress("https://www.google.com/search?gs_lcrp=EgZ&q=mercury&oq=merc&sourceid=chrome") == plain, "also in the first place");
  Check(BarSearchAddress(plain) == plain, "the rest stays");
  Check(BarSearchAddress("https://www.google.com/search?q=mercury&stick=H4sIAAA") != BarSearchAddress("https://www.google.com/search?q=mercury&stick=H4sIBBB"), "the planet is not the metal");
  Check(BarSearchAddress("https://a.example/?q=a&oq=images") != BarSearchAddress("https://a.example/?q=a&oq=news"), "an engine can use oq as a filter");
  Check(BarSearchAddress("https://a.example/?aqsx=1&xaqs=2&aqs=3") == "https://a.example/?aqsx=1&xaqs=2", "whole names only");
  Check(BarSearchAddress("https://a.example/?aqs=3#aqs=4&b") == "https://a.example/#aqs=4&b" && BarSearchAddress("https://a.example/#x?aqs=1") == "https://a.example/#x?aqs=1", "a fragment stays");
  Check(BarSearchAddress("https://a.example/mercury") == "https://a.example/mercury" && BarSearchAddress("").empty() && BarSearchAddress("https://a.example/?") == "https://a.example/", "no parameter");
}

void Identities() {
  Check(BarRowIdentity({"a", "bc"}) != BarRowIdentity({"ab", "c"}), "parts do not run into each other");
  Check(BarRowIdentity({"a", ""}) != BarRowIdentity({"a"}), "an empty part is a part");
  Check(BarRowIdentity({"a:b"}) != BarRowIdentity({"a", "b"}) && BarRowIdentity({"a", "b"}) == BarRowIdentity({"a", "b"}), "and the same parts give the same text");
}

config::CommandContext Places(const std::string& reports) {
  config::CommandContext places;
  places.paths = {{"reports", reports}, {"other", "/other"}};
  return places;
}
// `local`: the entry that is of local/commands.jsonc.
std::string Runs(const std::string& id, const std::string& commands, const config::CommandContext& places = config::CommandContext(), const std::string& local = std::string()) {
  const config::ParseResult json = config::ParseJsonc("{\"commands\": [" + commands + "]}");
  Check(json.ok, "the entries parse: " + commands);
  config::CommandsResolved read = config::ResolveCommands(json.value);
  for (config::CommandEntry& entry : read.entries) entry.local = entry.id == local;
  for (const config::CommandEntry& entry : read.entries) {
    if (entry.id == id) return BarEntryRuns(entry, read.entries, places);
  }
  Check(false, "no entry " + id);
  return {};
}

void WhatAnEntryRuns() {
  const std::string page = R"({"id": "user.a", "title": "A", "url": "https://example.com/"})";
  Check(Runs("user.a", page) == Runs("user.a", R"({"id": "user.a", "title": "Another name", "aliases": ["x"], "url": "https://example.com/"})"), "another name is no other command");
  Check(Runs("user.a", page) != Runs("user.a", R"({"id": "user.a", "title": "A", "url": "https://example.com/other"})"), "another address is");
  const std::string run = R"({"id": "user.a", "title": "A", "run": ["scripts/one"]})";
  Check(Runs("user.a", page) != Runs("user.a", run), "so is a program");
  Check(Runs("user.a", run) != Runs("user.a", R"({"id": "user.a", "title": "A", "run": ["scripts/two"]})"), "and another program");
  Check(Runs("user.a", run) != Runs("user.a", run, {}, "user.a"), "and the same program declared in local/commands.jsonc");
  // A chain runs what its steps name, and one of those can change while the chain does not.
  const std::string chain = R"({"id": "user.c", "title": "C", "steps": ["user.a", "tab.new"]}, )";
  Check(Runs("user.c", chain + page) == Runs("user.c", chain + page), "a chain is what it was");
  Check(Runs("user.c", chain + page) != Runs("user.c", chain + run), "a chain whose step is a program now");
  Check(Runs("user.c", chain + run) != Runs("user.c", chain + run, {}, "user.a"), "or a program that the other file declares now");
  Check(Runs("user.c", chain + page + R"(, {"id": "user.z", "title": "Z", "url": "https://z.example/"})") == Runs("user.c", chain + page), "an entry it does not name changes nothing");
}

void WhereANamedPlaceIs() {
  const config::CommandContext here = Places("/here");
  const config::CommandContext there = Places("/there");
  config::CommandContext other = Places("/here");
  other.paths[1].second = "/elsewhere";
  const std::string open = R"({"id": "user.a", "title": "A", "open": {"path": "{path:reports}/week"}})";
  Check(Runs("user.a", open, here) == Runs("user.a", open, here), "the place is where it was");
  Check(Runs("user.a", open, here) != Runs("user.a", open, there), "the name leads elsewhere");
  Check(Runs("user.a", open, here) != Runs("user.a", open), "the name is gone");
  Check(Runs("user.a", open, here) == Runs("user.a", open, other), "another name changed");
  const std::string run = R"({"id": "user.a", "title": "A", "run": ["{path:reports}/make", "x"]})";
  Check(Runs("user.a", run, here) != Runs("user.a", run, there), "a program in the place");
  const std::string chain = R"({"id": "user.c", "title": "C", "steps": ["user.a"]}, )";
  Check(Runs("user.c", chain + open, here) != Runs("user.c", chain + open, there), "a chain whose step opens it");
  Check(Runs("user.a", R"({"id": "user.a", "title": "A", "url": "https://example.com/"})", here) == Runs("user.a", R"({"id": "user.a", "title": "A", "url": "https://example.com/"})", there),
        "an entry with no place");
}

}  // namespace

int main() {
  AFileChanged();
  OneRowTwice();
  ResultsOfTheText();
  ALostSelectionStaysLost();
  ResultsAndAChangedFileTogether();
  ANewText();
  ADeletedRow();
  AChosenRowKeepsAPlace();
  ThePointer();
  Identities();
  TheAddressOfASearch();
  WhatAnEntryRuns();
  WhereANamedPlaceIs();
  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
