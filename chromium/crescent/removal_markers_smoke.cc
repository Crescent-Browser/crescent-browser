// Copyright 2026 Crescent Authors. MIT License.
// The rules of the record of deletions (crescent/removal_markers.h): which markers a send may use, when one ends, what the file of finished markers keeps, and the check that every id that leaves a
// list has a marker or a named reason. Synthetic values only; each rule has its own check and the opposite case.
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "crescent/removal_file.h"
#include "crescent/removal_markers.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::cout << "FAIL " << what << std::endl;
}

using crescent::removals::Marker;

Marker M(const std::string& id, const std::string& type, const std::string& thing, const std::string& vault = "", const std::string& hub = "") {
  Marker m;
  m.id = id;
  m.type = type;
  m.thing = thing;
  m.vault = vault;
  m.hub = hub;
  return m;
}

std::string HubOf(const std::string&, const std::string& thing) { return "p_" + thing; }

void Ids() {
  using namespace crescent::removals;
  Check(ValidMarkerId("a1B_-9"), "an id of letters, digits, _ and - is valid");
  Check(!ValidMarkerId(""), "an empty id is not valid");
  Check(ValidMarkerId(std::string(29, 'a')), "29 characters is valid");
  Check(!ValidMarkerId(std::string(30, 'a')), "30 characters is not valid");
  Check(!ValidMarkerId("a b"), "a space is not valid");
  Check(!ValidMarkerId("a/b"), "a slash is not valid");
  Check(MarkerIsWhole(M("a", kPin, "x")), "a marker with no vault and no Hub id is whole");
  Check(MarkerIsWhole(M("a", kSpace, "x", "v", "h")), "a marker with both is whole");
  Check(!MarkerIsWhole(M("a", kPin, "x", "v", "")), "a vault with no Hub id is not whole");
  Check(!MarkerIsWhole(M("a", kPin, "x", "", "h")), "a Hub id with no vault is not whole");
  Check(!MarkerIsWhole(M("a", "tab", "x")), "a tab is no type of marker");
  Check(!MarkerIsWhole(M("a", kPin, "")), "a marker of no thing is not whole");
}

void Adding() {
  using namespace crescent::removals;
  std::vector<Marker> list;
  Check(AddMarker(&list, M("a", kPin, "x")), "a marker is added");
  Check(!AddMarker(&list, M("b", kPin, "x")), "a second marker for the same thing is not");
  Check(AddMarker(&list, M("c", kFolder, "x")), "a folder of the same id as a pin is another thing");
  Check(list.size() == 2 && list[0].id == "a", "the older marker stays");
  Check(!AddMarker(&list, M("bad id", kPin, "y")), "a marker whose id cannot be carried is not added");
}

void Withdrawn() {
  using namespace crescent::removals;
  std::vector<Marker> list = {M("a", kPin, "x"), M("b", kFolder, "f"), M("c", kSpace, "s")};
  Present present;
  present.pins = {"x"};
  present.spaces = {"s"};
  std::set<std::string> withdrawn;
  Check(DropPresent(&list, present, true, true, true, &withdrawn) == 2 && list.size() == 1 && list[0].id == "b", "the markers of things that are here again are dropped");
  Check(withdrawn == std::set<std::string>({"a", "c"}), "and told");
  list = {M("a", kPin, "x"), M("c", kSpace, "s")};
  Check(DropPresent(&list, present, false, true, false) == 0 && list.size() == 2, "a list that could not be read leaves its markers alone");
  Present other;
  other.folders = {"x"};
  Check(DropPresent(&list, other, true, true, true) == 0, "a folder of the id of a pin is not the pin");
}

void Using() {
  using namespace crescent::removals;
  File file;
  file.vault = "v";
  file.finished = {"done"};
  std::vector<Marker> list = {M("done", kPin, "x"), M("new", kPin, "y"), M("old", kSpace, "s", "other", "p_s"), M("ok", kFolder, "f", "v", "p_f"), M("moved", kFolder, "g", "v", "phone-id")};
  const Use use = UseMarkers(list, "v", file, HubOf);
  Check(use.removals.size() == 2 && use.removals.at("p_y") == "new" && use.removals.at("p_f") == "ok", "an unfinished marker of this vault is used, by the Hub id of the thing");
  Check(use.finished == std::set<std::string>({"done"}), "a finished marker does nothing and is for dropping");
  Check(use.other_vault == std::set<std::string>({"old"}), "a marker of another vault does nothing");
  Check(use.contradicted == std::set<std::string>({"moved"}), "a marker whose Hub id the ids do not give now is never used");
  Check(!use.removals.count("p_g"), "and trashes nothing");
  Check(UseMarkers(list, "", file, HubOf).removals.empty(), "with no vault known none is used");
  Check(UseMarkers(list, "v", File(), HubOf).removals.count("p_x") == 1, "a file that is missing finishes nothing: the marker stands");
  Check(UseMarkers(list, "v", File(), [](const std::string&, const std::string&) { return std::string(); }).removals.empty(), "a thing that has no Hub id gives no marker");
}

void Binding() {
  using namespace crescent::removals;
  std::vector<Marker> list = {M("a", kPin, "x"), M("b", kFolder, "f", "v", "p_f")};
  Check(BindMarkers(&list, "v", HubOf) == 1 && list[0].vault == "v" && list[0].hub == "p_x", "a marker gets the vault and the Hub id of the first round that reads it");
  Check(list[1].hub == "p_f", "one that has them keeps them");
  list[0].hub = "kept";
  BindMarkers(&list, "w", [](const std::string&, const std::string&) { return std::string("other"); });
  Check(list[0].hub == "kept" && list[0].vault == "v", "they never change after");
  std::vector<Marker> none = {M("a", kPin, "x")};
  Check(BindMarkers(&none, "", HubOf) == 0 && none[0].vault.empty(), "nothing is bound with no vault");
}

void Files() {
  using namespace crescent::removals;
  File file;
  file.vault = "v";
  Check(Finish(&file, {"a", "b"}) && file.finished.size() == 2, "markers are finished");
  Check(!Finish(&file, {"a"}), "a second time adds nothing");
  std::set<std::string> many;
  for (size_t i = 0; i < kFinishedKept + 10; ++i) many.insert("m" + std::to_string(1000000 + i));
  Finish(&file, many);
  Check(file.finished.size() == kFinishedKept, "only the newest 4096 are kept");
  Check(!file.IsFinished("a") && file.IsFinished("m" + std::to_string(1000000 + kFinishedKept + 9)), "the oldest go");

  File other = ForVault(file, "w");
  Check(other.vault == "w" && other.finished.empty() && other.watches.empty(), "a file of another vault is an empty one");
  Check(ForVault(file, "v").finished.size() == kFinishedKept, "a file of this vault is as it is");

  crescent::sync::RemovalWatch watch;
  watch.root = "r";
  watch.deletion = "d";
  watch.at = 1000;
  KeepWatches(&file, {watch});
  watch.in_trash = true;
  KeepWatches(&file, {watch});
  Check(file.watches.size() == 1 && file.watches[0].in_trash, "a watch for the same root and deletion is replaced");
  watch.deletion = "e";
  KeepWatches(&file, {watch});
  Check(file.watches.size() == 2, "another deletion of the same root is another watch");
  crescent::sync::RemovalWatch untimed;
  untimed.root = "u";
  untimed.deletion = "d";
  KeepWatches(&file, {untimed});
  Check(!ExpireWatches(&file, 1000 + kWatchKeptMs) && file.watches.size() == 3, "a watch is kept for 30 days");
  Check(ExpireWatches(&file, 1001 + kWatchKeptMs) && file.watches.size() == 1 && file.watches[0].root == "u", "and ends after them, one with no time not");
  // The watches do not depend on the finished markers: a delayed command outlives any number of later deletions.
  Finish(&file, many);
  Check(file.watches.size() == 1, "the watches are kept apart from the finished markers");
}

void Ends() {
  using namespace crescent::removals;
  std::vector<Marker> list = {M("a", kPin, "x"), M("b", kPin, "y"), M("c", kSpace, "s")};
  Check(DropEnded(&list, {"a", "c", "zz"}) == 2 && list.size() == 1 && list[0].id == "b", "a marker that ended is dropped, one that did not is not");
}

void Check_() {
  using namespace crescent::removals;
  const std::set<std::string> before = {"a", "b", "c"}, after = {"a"};
  Check(UndeclaredDrops(before, after, {}, false) == std::set<std::string>({"b", "c"}), "an id that left with no marker and no reason is told");
  Check(UndeclaredDrops(before, after, {"b"}, false) == std::set<std::string>({"c"}), "one with a marker is not");
  Check(UndeclaredDrops(before, after, {}, true).empty(), "one that went with a named reason is not");
  Check(UndeclaredDrops(after, before, {}, false).empty(), "an id that came is no drop");
  Check(WritesMarker(Why::kPersonDeleted), "the person's deletion writes a marker");
  for (const Why why : {Why::kApplied, Why::kSameIdElsewhere, Why::kMoveTakenBack, Why::kLinking, Why::kImported, Why::kDraft, Why::kRepaired})
    Check(!WritesMarker(why) && std::string(WhyName(why)) != "", std::string("no marker for ") + WhyName(why));
}

}  // namespace

int main() {
  Ids();
  Adding();
  Withdrawn();
  Using();
  Binding();
  Files();
  Ends();
  Check_();
  std::cout << g_checks << " checks, " << g_failures << " failures" << std::endl;
  if (g_failures) return 1;
  std::cout << "REMOVAL_MARKERS_PASS (" << g_checks << " checks)" << std::endl;
  return 0;
}
