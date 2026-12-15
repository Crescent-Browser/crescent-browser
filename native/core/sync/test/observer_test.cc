// Copyright 2026 Crescent Authors. MIT License.
// The reducer's observer (model.h: ApplyObserver) is a complete record of what happens to nodes: every accepted op that changes a node's place, type, meta, content, layout, capture or holder
// reports it, and so does the reducer's own split normalization; an op the reducer refuses, or one that leaves the node as it was, reports nothing. Pure: no crypto, no stores.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "native/core/sync/json.h"
#include "native/core/sync/model.h"

using namespace crescent::sync;

namespace {
int g_failures = 0, g_checks = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_failures; std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str()); } }

using Change = ApplyObserver::Change;
const std::string kHash(64, 'a');
const std::string kHash2(64, 'b');
const std::string kKey = std::string(43, 'A') + "=";

struct World {
  State state;
  int64_t seq = 0;
  std::vector<Change> seen;
  // Applies one command (its ops as JSON text) as device `device`, and returns what the observer was told.
  std::vector<Change> Run(const std::string& ops, const std::string& device = "d1", int64_t at = 1000) {
    ++seq;
    const std::string id = "c" + std::to_string(seq);
    const Json command = ParseJson("{\"v\":2,\"id\":\"" + id + "\",\"actor\":{\"type\":\"user\"},\"cause\":\"" + id + "\",\"at\":" + std::to_string(at) + ",\"ops\":[" + ops + "]}");
    ApplyContext context;
    context.seq = seq;
    context.device = device;
    context.base_seq = seq - 1;
    context.min_reader_version = 4;
    ApplyObserver observer;
    std::vector<Change> told;
    observer.changed = [&told](const State&, const Change& change) { told.push_back(change); };
    ApplyCommand(&state, command, context, &observer);
    return told;
  }
};
std::string Page(const char* id, const char* type, const char* parent, const char* url, const char* title, const char* extra = "") {
  return std::string("{\"op\":\"node.create\",\"id\":\"") + id + "\",\"type\":\"" + type + "\",\"parent\":\"" + parent + "\",\"pos\":\"i\",\"content\":{\"url\":\"" + url + "\",\"title\":\"" + title + "\"}" + extra + "}";
}
std::string Capture(const std::string& hash) { return "{\"hash\":\"" + hash + "\",\"bytes\":10,\"key\":\"" + kKey + "\",\"capturedAt\":5,\"mode\":\"reader\"}"; }

// What a change says, as text, so a test names exactly the flags it expects: c created, r removed, p placement, t type, m meta, n content, l layout, k capture, h became/stopped being held, o holder.
std::string Flags(const Change& c) {
  std::string out;
  if (c.created) out += "c";
  if (c.removed) out += "r";
  if (c.placement) out += "p";
  if (c.type) out += "t";
  if (c.meta) out += "m";
  if (c.content) out += "n";
  if (c.layout) out += "l";
  if (c.capture) out += "k";
  if (c.held) out += "h";
  if (c.holder) out += "o";
  return out;
}
std::string Told(const std::vector<Change>& told) {
  std::string out;
  for (const Change& c : told) out += (out.empty() ? "" : " ") + c.id + ":" + Flags(c);
  return out;
}
void Expect(const std::vector<Change>& told, const std::string& want, const std::string& what) { Check(Told(told) == want, what + ": told \"" + Told(told) + "\", want \"" + want + "\""); }

World Base() {
  World w;
  w.Run("{\"op\":\"node.create\",\"id\":\"prof\",\"type\":\"profile\",\"parent\":\"root\",\"pos\":\"i\",\"meta\":{\"name\":\"Work\"}},"
        "{\"op\":\"node.create\",\"id\":\"spc\",\"type\":\"space\",\"parent\":\"prof\",\"pos\":\"i\",\"meta\":{\"name\":\"Home\"}},"
        "{\"op\":\"node.create\",\"id\":\"fld\",\"type\":\"folder\",\"parent\":\"spc\",\"pos\":\"j\",\"meta\":{\"name\":\"Docs\"}}");
  return w;
}

void Creating() {
  g_scenario = "making nodes";
  World w;
  Expect(w.Run("{\"op\":\"node.create\",\"id\":\"prof\",\"type\":\"profile\",\"parent\":\"root\",\"pos\":\"i\",\"meta\":{\"name\":\"Work\"}},"
               "{\"op\":\"node.create\",\"id\":\"spc\",\"type\":\"space\",\"parent\":\"prof\",\"pos\":\"i\",\"meta\":{\"name\":\"Home\"}}"),
         "prof:cptm spc:cptm", "a Profile and a Space");
  Expect(w.Run(Page("pin1", "pin", "spc", "https://a.example/", "A") + "," + Page("tab1", "tab", "today:spc", "https://b.example/", "B", ",\"hold\":true")), "pin1:cptn tab1:cptnh", "a pin and an open tab");
  Expect(w.Run(Page("pin1", "pin", "spc", "https://a.example/", "A")), "", "a refused op (the id exists) reports nothing");
}

void Meta() {
  g_scenario = "meta and content";
  World w = Base();
  Expect(w.Run("{\"op\":\"node.setMeta\",\"id\":\"prof\",\"meta\":{\"name\":\"Play\"}}"), "prof:m", "a Profile renamed");
  Expect(w.Run("{\"op\":\"node.setMeta\",\"id\":\"spc\",\"meta\":{\"name\":\"Home\",\"icon\":\"star\"}}"), "spc:m", "a Space given an icon");
  Expect(w.Run("{\"op\":\"node.setMeta\",\"id\":\"fld\",\"meta\":{\"name\":\"Docs\"}}"), "", "a folder written with what it has changes nothing");
  Expect(w.Run("{\"op\":\"node.setMeta\",\"id\":\"nope\",\"meta\":{\"name\":\"x\"}}"), "", "a node that is not there");
  w.Run(Page("pin1", "pin", "spc", "https://a.example/", "A"));
  Expect(w.Run("{\"op\":\"node.setContent\",\"id\":\"pin1\",\"content\":{\"url\":\"https://a.example/\",\"title\":\"A, renamed\"}}"), "pin1:n", "a pin's title changed");
  Expect(w.Run("{\"op\":\"node.setContent\",\"id\":\"pin1\",\"content\":{\"url\":\"https://a.example/\",\"title\":\"A, renamed\"}}"), "", "and again with the same");
  Expect(w.Run("{\"op\":\"node.setMeta\",\"id\":\"pin1\",\"meta\":{\"name\":\"x\"}}"), "", "meta on a pin is refused");
}

void HolderAndCapture() {
  g_scenario = "an open tab's holder and capture";
  World w = Base();
  Expect(w.Run(Page("tab1", "tab", "today:spc", "https://b.example/", "B", ",\"hold\":true"), "d1", 1000), "tab1:cptnh", "an open tab");
  // Its title changes and `held.at` advances with it: the content and the holder are both reported.
  Expect(w.Run("{\"op\":\"node.setContent\",\"id\":\"tab1\",\"content\":{\"url\":\"https://b.example/\",\"title\":\"B, new title\"}}", "d1", 2000), "tab1:no", "the title changes and `at` advances");
  // The same content again, at a later time: only the holder.
  Expect(w.Run("{\"op\":\"node.setContent\",\"id\":\"tab1\",\"content\":{\"url\":\"https://b.example/\",\"title\":\"B, new title\"}}", "d1", 3000), "tab1:o", "nothing but `at` advances");
  Expect(w.Run("{\"op\":\"node.setContent\",\"id\":\"tab1\",\"content\":{\"url\":\"https://b.example/\",\"title\":\"B, new title\"}}", "d1", 3000), "", "the very same at the very same time");
  // Another device may not write it.
  Expect(w.Run("{\"op\":\"node.setContent\",\"id\":\"tab1\",\"content\":{\"url\":\"https://b.example/\",\"title\":\"x\"}}", "d2", 4000), "", "another device's write is refused");
  Expect(w.Run("{\"op\":\"node.setCapture\",\"id\":\"tab1\",\"capture\":" + Capture(kHash) + "}", "d1", 4000), "tab1:ko", "a capture set, at a later time");
  Expect(w.Run("{\"op\":\"node.setCapture\",\"id\":\"tab1\",\"capture\":" + Capture(kHash) + "}", "d1", 4000), "", "the same capture at the same time");
  Expect(w.Run("{\"op\":\"node.setCapture\",\"id\":\"tab1\",\"capture\":" + Capture(kHash2) + "}", "d1", 4000), "tab1:k", "another capture");
  Expect(w.Run("{\"op\":\"node.setCapture\",\"id\":\"tab1\",\"capture\":null}", "d1", 4000), "tab1:k", "the capture dropped");
  // A pin: no holder.
  w.Run(Page("pin1", "pin", "spc", "https://a.example/", "A"));
  Expect(w.Run("{\"op\":\"node.setCapture\",\"id\":\"pin1\",\"capture\":" + Capture(kHash) + "}"), "pin1:k", "a pin's capture");
  // Closing it, or forgetting a device's tabs, reports each node removed.
  Expect(w.Run("{\"op\":\"tab.close\",\"id\":\"tab1\"}", "d1", 5000), "tab1:r", "an open tab closed");
  w.Run(Page("tab2", "tab", "today:spc", "https://c.example/", "C", ",\"hold\":true"), "d1", 6000);
  w.Run(Page("tab3", "tab", "today:spc", "https://d.example/", "D", ",\"hold\":true"), "d1", 6000);
  Expect(w.Run("{\"op\":\"tab.forget\",\"device\":\"d1\"}", "d3", 7000), "tab2:r tab3:r", "a device's tabs forgotten");
}

void Moves() {
  g_scenario = "moves";
  World w = Base();
  w.Run(Page("pin1", "pin", "spc", "https://a.example/", "A"));
  Expect(w.Run("{\"op\":\"node.move\",\"id\":\"pin1\",\"parent\":\"spc\",\"pos\":\"k\"}"), "pin1:p", "a pin put elsewhere in its Space");
  Expect(w.Run("{\"op\":\"node.move\",\"id\":\"pin1\",\"parent\":\"spc\",\"pos\":\"k\"}"), "", "put where it is");
  Expect(w.Run("{\"op\":\"node.move\",\"id\":\"pin1\",\"parent\":\"fld\",\"pos\":\"i\"}"), "pin1:p", "a pin put into a folder");
  Expect(w.Run("{\"op\":\"node.move\",\"id\":\"pin1\",\"parent\":\"today:spc\",\"pos\":\"i\"}"), "pin1:pt", "a pin put into Today becomes a tab");
  Expect(w.Run("{\"op\":\"node.move\",\"id\":\"pin1\",\"parent\":\"fav:prof\",\"pos\":\"i\"}"), "pin1:pt", "and into Favorites a pin again");
  Expect(w.Run("{\"op\":\"node.trash\",\"id\":\"pin1\"}"), "pin1:p", "a pin trashed");
  Expect(w.Run("{\"op\":\"node.trash\",\"id\":\"pin1\"}"), "", "and again");
  Expect(w.Run("{\"op\":\"node.purge\",\"id\":\"pin1\"}"), "pin1:r", "and purged");
  // An open tab put into a Space stops being one.
  w.Run(Page("tab1", "tab", "today:spc", "https://b.example/", "B", ",\"hold\":true"), "d1", 1000);
  Expect(w.Run("{\"op\":\"node.move\",\"id\":\"tab1\",\"parent\":\"today:spc\",\"pos\":\"k\"}", "d1", 2000), "tab1:po", "an open tab put elsewhere under Today: its place and its `at`");
  Expect(w.Run("{\"op\":\"node.move\",\"id\":\"tab1\",\"parent\":\"spc\",\"pos\":\"m\"}", "d1", 3000), "tab1:pth", "an open tab put into a Space: a pin, no longer open");
  w.Run(Page("tab2", "tab", "today:spc", "https://c.example/", "C", ",\"hold\":true"), "d1", 1000);
  Expect(w.Run("{\"op\":\"node.trash\",\"id\":\"tab2\"}", "d1", 3000), "tab2:ph", "an open tab trashed");
}

std::string SplitOp(const char* id, const char* parent, const std::string& children, const char* ratios, const char* orientation = "horizontal") {
  return std::string("{\"op\":\"node.create\",\"id\":\"") + id + "\",\"type\":\"split\",\"parent\":\"" + parent + "\",\"pos\":\"i\",\"layout\":{\"orientation\":\"" + orientation + "\",\"children\":[" + children + "],\"ratios\":[" + ratios +
         "],\"focus\":null}}";
}

void Splits() {
  g_scenario = "splits";
  World w = Base();
  // A split made with a layout that lacks one member: the reducer's own normalization adds it, and that is reported (a layout, nothing else), after the nodes of the ops.
  Expect(w.Run(SplitOp("sp", "spc", "\"p1\"", "10000") + "," + Page("p1", "pin", "sp", "https://a.example/", "A") + "," + Page("p2", "pin", "sp", "https://b.example/", "B")), "sp:cptl p1:cptn p2:cptn sp:l",
         "a split's layout normalized");
  Expect(w.Run("{\"op\":\"split.setLayout\",\"id\":\"sp\",\"layout\":{\"orientation\":\"vertical\",\"children\":[\"p2\",\"p1\"],\"ratios\":[3000,7000],\"focus\":\"p1\"}}"), "sp:l", "a layout set");
  Expect(w.Run("{\"op\":\"split.setLayout\",\"id\":\"sp\",\"layout\":{\"orientation\":\"vertical\",\"children\":[\"p2\",\"p1\"],\"ratios\":[3000,7000],\"focus\":\"p1\"}}"), "", "and set again");
  // A layout that is not as the members are: the op reports what it wrote, then the normalization what it made of it.
  Expect(w.Run("{\"op\":\"split.setLayout\",\"id\":\"sp\",\"layout\":{\"orientation\":\"vertical\",\"children\":[\"p2\"],\"ratios\":[10000],\"focus\":\"p2\"}}"), "sp:l sp:l", "a layout that leaves a member out is put right");
  // The split moved with what it holds: reported alone for its place, and the pages that take another type for that.
  Expect(w.Run("{\"op\":\"node.move\",\"id\":\"sp\",\"parent\":\"today:spc\",\"pos\":\"k\"}"), "sp:p p1:t p2:t", "a split put into Today: its pages become tabs");
  Expect(w.Run("{\"op\":\"node.move\",\"id\":\"sp\",\"parent\":\"spc\",\"pos\":\"k\"}"), "sp:p p1:t p2:t", "and back into the Space: pins");
  // Normalization that dissolves a split reports the page it left behind and the split it threw away.
  Expect(w.Run("{\"op\":\"node.trash\",\"id\":\"p2\"}"), "p2:p sp:l p1:p sp:p", "a split down to one page is dissolved");
}

}  // namespace

int main() {
  Creating();
  Meta();
  HolderAndCapture();
  Moves();
  Splits();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
