// Copyright 2026 Crescent Authors. MIT License.
// A phone for testing the desktop without one: it takes a pairing code, asks to join, waits for the person to approve on the desktop, syncs, and can pin a page or check that the
// desktop's pins arrived. It speaks the same transport v2 as the iOS app (HubClient on the core) and keeps nothing on disk: one run is one phone.
//
//   crescent_fake_phone --url 'crescent-pair://v2?d=...' [--host 127.0.0.1] [--port N] [--name "QA phone"] [--wait 120]
//                       [--pin URL TITLE] [--expect TEXT] [--script FILE]
//
// --script FILE runs steps after pairing, one command each, as a person on a phone would change things: a JSON array of {"ops": [...], "wait": SECONDS, "expect": [TEXT...],
// "expectNot": [TEXT...]}. In the ops, "@space:NAME", "@folder:NAME", "@profile:NAME" (by name), "@pin:TITLE" and "@tab:TITLE" (an open tab of a computer; by title) and "@today:NAME" (a Space's Today) are the ids of the nodes the phone sees, "@profile" is the first
// Profile and "@fav" its Favorites, "@new:LABEL" is a new id of the phone's (an uppercase UUID, the same for one label all run long), and a "pos" of "@end" or "@start" is a place at the end or start
// of the op's parent; "@today:NAME" is "today:<that Space's id>" (where a device holds its open tabs, SPEC 6.10) and "@self" is this phone's own device id (the key of its `devices` label). A step may
// also give "daysAgo": N (or "at": MILLISECONDS), the time the step's command carries as its `at` (a held tab's "last heard from", so that a device silent for 14 or 90 days can be made). After the ops are sent the phone waits, syncs again and looks for each expected text in its tree (exit 4 when one is missing, or one not expected is there).
//
// One JSON object per line on stdout: {"event":"pending","checkNumber":"482 913"}, {"event":"paired"}, {"event":"synced",...}, {"event":"tree",...}. Exit 0 on success; 2 for a
// bad command line; 3 when pairing did not finish (refused, expired, no answer); 4 when --expect text is not in the tree after syncing; 5 when a sync, or the pin, did not
// complete (the run is not a pass if the change never reached the Hub).
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <thread>

#include "native/core/sync/bytes.h"
#include "native/core/sync/core.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/store.h"
#include "native/core/sync/tools/http.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;
using crescent::sync::tools::HttpCall;

namespace {

int64_t Now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
void Say(const char* event, Json fields = Json::MakeObject()) {
  fields.Set("event", event);
  std::printf("%s\n", CanonicalJson(fields).c_str());
  std::fflush(stdout);
}
Json Op(const char* kind, std::initializer_list<std::pair<const char*, Json>> fields) { Json o = Json::MakeObject(); o.Set("op", kind); for (const auto& f : fields) o.Set(f.first, f.second); return o; }

struct Options {
  std::string url, host, name = "QA phone", pin_url, pin_title, expect, script;
  int port = 0, wait_seconds = 120;
};

bool Parse(int argc, char** argv, Options* o) {
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
    if (a == "--url" || a == "--host" || a == "--name" || a == "--expect" || a == "--port" || a == "--wait" || a == "--script") {
      const char* v = next();
      if (!v) return false;
      if (a == "--url") o->url = v;
      else if (a == "--host") o->host = v;
      else if (a == "--name") o->name = v;
      else if (a == "--expect") o->expect = v;
      else if (a == "--script") o->script = v;
      else if (a == "--port") o->port = std::atoi(v);
      else o->wait_seconds = std::atoi(v);
    } else if (a == "--pin") {
      const char* u = next();
      const char* t = next();
      if (!u || !t) return false;
      o->pin_url = u;
      o->pin_title = t;
    } else {
      return false;
    }
  }
  return !o->url.empty() && o->wait_seconds >= 0;
}

// The first ip route of the pairing code (the code is crescent-pair://v2?d=<base64url JSON>), unless the command line names one.
bool Route(const Options& o, std::string* host, int* port) {
  const size_t d = o.url.find("d=");
  if (d == std::string::npos) return false;
  try {
    const Bytes decoded = DecodeBase64Url(o.url.substr(d + 2));
    const Json body = ParseJson(std::string(decoded.begin(), decoded.end()));
    const Json* routes = body.Get("routes");
    if (routes) {
      for (const Json& r : routes->items()) {
        if (S(r, "k") == "ip" && r.Get("port") && r.Get("port")->is_int()) {
          *host = S(r, "host");
          *port = static_cast<int>(r.Get("port")->as_int());
          break;
        }
      }
    }
  } catch (...) {
    return false;
  }
  if (!o.host.empty()) *host = o.host;
  if (o.port > 0) *port = o.port;
  return !host->empty() && *port > 0;
}

// ---- Scripted steps ----

std::string NewPhoneId() {
  static std::mt19937_64 random{std::random_device{}()};
  char text[37];
  const uint64_t a = random(), b = random();
  std::snprintf(text, sizeof text, "%08X-%04X-4%03X-%04X-%012llX", static_cast<unsigned>(a >> 32), static_cast<unsigned>((a >> 16) & 0xffff), static_cast<unsigned>(a & 0xfff),
                static_cast<unsigned>(0x8000 | ((b >> 48) & 0x3fff)), static_cast<unsigned long long>(b & 0xffffffffffffull));
  return text;
}

// Resolves the references of one value (see the top of this file) against the phone's view; "" when one names nothing.
bool Resolve(Json* value, const Json& view, std::map<std::string, std::string>* labels, std::string* missing) {
  if (value->is_array()) {
    for (Json& item : value->items()) if (!Resolve(&item, view, labels, missing)) return false;
    return true;
  }
  if (value->is_object()) {
    Json out = Json::MakeObject();
    // Json has no mutable member iteration: the object is rebuilt.
    for (const auto& [key, member] : value->members()) {
      Json copy = member;
      if (!Resolve(&copy, view, labels, missing)) return false;
      out.Set(key, std::move(copy));
    }
    *value = std::move(out);
    return true;
  }
  if (!value->is_string() || value->as_string().rfind("@", 0) != 0) return true;
  const std::string ref = value->as_string();
  if (ref == "@end" || ref == "@start") return true;  // a place: worked out with the op's parent
  if (ref == "@self") {                                // this phone's own device id (seeded by RunScript)
    *value = Json((*labels)["@self"]);
    return true;
  }
  if (ref.rfind("@new:", 0) == 0) {
    std::string& id = (*labels)[ref.substr(5)];
    if (id.empty()) id = NewPhoneId();
    *value = Json(id);
    return true;
  }
  const Json* nodes = view.Get("state") ? view.Get("state")->Get("nodes") : nullptr;
  auto find = [&](const char* type, const char* group, const char* field, const std::string& text) -> std::string {
    if (!nodes) return std::string();
    for (const Json& n : nodes->items()) {
      if (S(n, "type") != type || S(n, "parent") == "trash") continue;
      const Json* g = n.Get(group);
      if (g && S(*g, field) == text) return S(n, "id");
    }
    return std::string();
  };
  std::string id;
  const std::string first_profile = nodes ? [&]() { for (const Json& n : nodes->items()) if (S(n, "type") == "profile" && S(n, "parent") == "root") return S(n, "id"); return std::string(); }() : std::string();
  if (ref == "@fav") {
    id = first_profile.empty() ? std::string() : "fav:" + first_profile;
  } else if (ref == "@profile") {
    id = first_profile;
  } else if (ref.rfind("@space:", 0) == 0) id = find("space", "meta", "name", ref.substr(7));
  else if (ref.rfind("@folder:", 0) == 0) id = find("folder", "meta", "name", ref.substr(8));
  else if (ref.rfind("@profile:", 0) == 0) id = find("profile", "meta", "name", ref.substr(9));
  else if (ref.rfind("@pin:", 0) == 0) id = find("pin", "content", "title", ref.substr(5));
  else if (ref.rfind("@tab:", 0) == 0) id = find("tab", "content", "title", ref.substr(5));  // an open tab (SPEC 6.10) of some computer, by its title
  else if (ref.rfind("@today:", 0) == 0) { id = find("space", "meta", "name", ref.substr(7)); if (!id.empty()) id = "today:" + id; }
  if (id.empty()) {
    *missing = ref;
    return false;
  }
  *value = Json(id);
  return true;
}

// A place at the start or end of `parent`'s children (in the view, and after the places this step already gave out there).
std::string PlaceIn(const Json& view, const std::string& parent, bool start, std::map<std::string, std::string>* last) {
  std::string first, end;
  for (const Json& n : view.Get("state")->Get("nodes")->items()) {
    if (S(n, "parent") != parent) continue;
    const std::string pos = S(n, "pos");
    if (first.empty() || pos < first) first = pos;
    if (pos > end) end = pos;
  }
  if (start) {
    return PosBetween(nullptr, first.empty() ? nullptr : &first, "fakeph1");
  }
  std::string& after = (*last)[parent];
  if (after.empty() || after < end) after = end;
  after = PosBetween(after.empty() ? nullptr : &after, nullptr, "fakeph1");
  return after;
}

// Runs the script; the exit code (0 when every step went through and found what it expected).
int RunScript(const std::string& file, DeviceCore* core, HubClient* client) {
  std::ifstream in(file);
  std::stringstream text;
  text << in.rdbuf();
  Json steps;
  try {
    steps = ParseJson(text.str());
  } catch (...) {
    Say("script-failed", [] { Json f = Json::MakeObject(); f.Set("error", "the script is not JSON"); return f; }());
    return 2;
  }
  if (!steps.is_array()) return 2;
  std::map<std::string, std::string> labels;
  labels["@self"] = core->device_id();
  int index = 0;
  for (const Json& step : steps.items()) {
    ++index;
    Json view = core->ViewJson();
    Json ops = step.Get("ops") ? *step.Get("ops") : Json::MakeArray();
    std::string missing;
    if (!Resolve(&ops, view, &labels, &missing)) {
      Json f = Json::MakeObject(); f.Set("step", index); f.Set("missing", missing); Say("step-failed", f);
      return 4;
    }
    std::map<std::string, std::string> last;
    Json resolved = Json::MakeArray();
    for (const Json& op : ops.items()) {
      Json o = Json::MakeObject();
      for (const auto& [key, member] : op.members()) {
        if (key == "pos" && member.is_string() && (member.as_string() == "@end" || member.as_string() == "@start")) {
          o.Set("pos", PlaceIn(view, S(op, "parent"), member.as_string() == "@start", &last));
        } else {
          o.Set(key, member);
        }
      }
      resolved.Push(std::move(o));
    }
    if (!resolved.items().empty()) {
      Json command = Json::MakeObject();
      command.Set("id", NewPhoneId());
      Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "fake-phone");
      command.Set("actor", actor);
      command.Set("ops", resolved);
      if (const Json* days = step.Get("daysAgo"); days && days->is_int() && days->as_int() >= 0) command.Set("at", Now() - days->as_int() * 24 * 60 * 60 * 1000);
      else if (const Json* at = step.Get("at"); at && at->is_int() && at->as_int() >= 0) command.Set("at", at->as_int());
      const Json made = core->Command(command);
      const Json sent = client->Sync();
      const Json* c = sent.Get("complete");
      Json f = Json::MakeObject(); f.Set("step", index); f.Set("ok", Ok(made) && Ok(sent) && c && c->is_bool() && c->as_bool()); f.Set("ops", resolved);
      Say("step-sent", f);
      if (!Ok(made) || !Ok(sent)) return 5;
    }
    const Json* wait = step.Get("wait");
    const int64_t seconds = wait && wait->is_int() ? wait->as_int() : 0;
    // Synced again now and then while waiting, as the app does while it is open, so that what the desktop sends back arrives.
    for (int64_t waited = 0; waited < seconds; waited += 2) {
      std::this_thread::sleep_for(std::chrono::seconds(2));
      client->Sync();
    }
    client->Sync();
    const std::string tree = CanonicalJson(core->ViewJson());
    bool good = true;
    Json found = Json::MakeArray(), absent = Json::MakeArray();
    if (const Json* expect = step.Get("expect")) for (const Json& e : expect->items()) if (tree.find(e.as_string()) == std::string::npos) { good = false; absent.Push(e); }
    if (const Json* never = step.Get("expectNot")) for (const Json& e : never->items()) if (tree.find(e.as_string()) != std::string::npos) { good = false; found.Push(e); }
    Json f = Json::MakeObject(); f.Set("step", index); f.Set("ok", good); f.Set("missing", absent); f.Set("unexpected", found); f.Set("view", core->ViewJson());
    Say("step-checked", f);
    if (!good) return 4;
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  Options options;
  if (!Parse(argc, argv, &options)) {
    std::fprintf(stderr, "usage: crescent_fake_phone --url CODE [--host H] [--port N] [--name NAME] [--wait SECONDS] [--pin URL TITLE] [--expect TEXT] [--script FILE]\n");
    return 2;
  }
  std::string host;
  int port = 0;
  if (!Route(options, &host, &port)) {
    std::fprintf(stderr, "the pairing code has no ip route and none was given with --host and --port\n");
    return 2;
  }
  OpenSslCrypto provider;
  Crypto crypto(provider.table());
  MemoryStore store;
  DeviceCore core(provider.table(), store.table());
  const KeyPair key = crypto.Generate();
  core.SetDeviceKey(key.handle, key.public_key);
  HubClient client(&crypto, &core, [&](const HttpRequest& r) { return HttpCall(host, port, r); }, Now);

  const Json started = client.PairStart(options.url, options.name, "ios");
  if (!Ok(started)) {
    Json f = Json::MakeObject(); f.Set("error", S(started, "error")); f.Set("message", S(started, "message"));
    Say("pair-failed", f);
    return 3;
  }
  { Json f = Json::MakeObject(); f.Set("checkNumber", S(started, "checkNumber")); Say("pending", f); }
  bool paired = S(started, "state") == "approved";
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(options.wait_seconds);
  while (!paired && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const Json polled = client.PairPoll();
    if (!Ok(polled)) {
      Json f = Json::MakeObject(); f.Set("error", S(polled, "error")); f.Set("message", S(polled, "message"));
      Say("pair-failed", f);
      return 3;
    }
    paired = S(polled, "state") == "approved";
  }
  if (!paired) {
    Say("pair-timeout");
    return 3;
  }
  Say("paired");

  auto complete = [](const Json& r) { const Json* c = r.Get("complete"); return Ok(r) && c && c->is_bool() && c->as_bool(); };
  const Json synced = client.Sync();
  { Json f = Json::MakeObject(); f.Set("ok", Ok(synced)); f.Set("complete", complete(synced)); f.Set("applied", synced.Get("applied") ? *synced.Get("applied") : Json(0)); Say("synced", f); }
  if (!complete(synced)) return 5;

  if (!options.pin_url.empty()) {
    // A pin in the first Space; a Profile and a Space are made first when the vault has none.
    const Json view = core.ViewJson();
    std::string space, last_pos;
    for (const Json& n : view.Get("state")->Get("nodes")->items()) if (S(n, "type") == "space" && space.empty()) space = S(n, "id");
    const std::string stamp = std::to_string(Now());
    Json ops = Json::MakeArray();
    if (space.empty()) {
      Json prof = Json::MakeObject(); prof.Set("name", "Personal");
      Json home = Json::MakeObject(); home.Set("name", "Home");
      ops.Push(Op("node.create", {{"id", Json("phone-profile")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("i")}, {"meta", prof}}));
      ops.Push(Op("node.create", {{"id", Json("phone-space")}, {"type", Json("space")}, {"parent", Json("phone-profile")}, {"pos", Json("i")}, {"meta", home}}));
      space = "phone-space";
    } else {
      for (const Json& n : view.Get("state")->Get("nodes")->items()) if (S(n, "parent") == space && S(n, "pos") > last_pos) last_pos = S(n, "pos");
    }
    Json content = Json::MakeObject(); content.Set("url", options.pin_url); content.Set("title", options.pin_title);
    const std::string pos = PosBetween(last_pos.empty() ? nullptr : &last_pos, nullptr, "fakeph1");
    ops.Push(Op("node.create", {{"id", Json("pin-" + stamp)}, {"type", Json("pin")}, {"parent", Json(space)}, {"pos", Json(pos)}, {"content", content}}));
    Json command = Json::MakeObject();
    command.Set("id", "phone-pin-" + stamp);
    Json actor = Json::MakeObject(); actor.Set("type", "user");
    command.Set("actor", actor); command.Set("ops", std::move(ops));
    const Json made = core.Command(command);
    const Json sent = client.Sync();
    const bool delivered = Ok(made) && complete(sent);
    Json f = Json::MakeObject(); f.Set("ok", delivered); f.Set("space", space); Say("pinned", f);
    if (!delivered) return 5;
  }

  if (!options.script.empty()) {
    return RunScript(options.script, &core, &client);
  }

  const std::string tree = CanonicalJson(core.ViewJson());
  { Json f = Json::MakeObject(); f.Set("nodes", Json(static_cast<int64_t>(core.ViewJson().Get("state")->Get("nodes")->items().size()))); f.Set("view", core.ViewJson()); Say("tree", f); }
  if (!options.expect.empty() && tree.find(options.expect) == std::string::npos) {
    Say("expect-failed");
    return 4;
  }
  return 0;
}
