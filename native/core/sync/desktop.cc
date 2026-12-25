// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/desktop.h"
#include "native/core/sync/desktop_replica.h"

#include "native/core/sync/membership.h"
#include "native/core/sync/model.h"
#include "native/core/sync/store.h"
#include "native/core/sync/dev_record.h"
#include "native/core/sync/icon_sync.h"
#include "native/core/sync/look_sync.h"
#include "native/core/sync/theme_sync.h"
#include "native/core/sync/transport.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <vector>

namespace crescent::sync {
namespace {

bool IsOk(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
std::string StrOf(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_string() ? v->as_string() : std::string(); }
Json Failure(const std::string& code, const std::string& message = std::string()) {
  Json r = Json::MakeObject();
  r.Set("ok", false);
  r.Set("error", code);
  if (!message.empty()) r.Set("message", message);
  return r;
}
Json Success() { Json r = Json::MakeObject(); r.Set("ok", true); return r; }
Json ArgsOf(const Json& args) { return args.is_object() ? args : Json::MakeObject(); }
int64_t IntOf(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_int() ? v->as_int() : 0; }
Json List(const std::set<std::string>& values) {
  Json out = Json::MakeArray();
  for (const std::string& v : values) out.Push(v);
  return out;
}
std::set<std::string> SetOf(const Json* list) {
  std::set<std::string> out;
  if (!list || !list->is_array()) return out;
  for (const Json& v : list->items()) {
    if (v.is_string()) out.insert(v.as_string());
  }
  return out;
}

// ---- the history a purge needs (publisher.h: PurgeNow) ----
// The journal says what the tree does not: which Profile a node in the Trash was thrown away in, and which saved pages' files a node has named. It is read again from the start, or from
// where it was last kept: this desktop keeps what it has learnt, with its own copy of the snapshot it read up to (sealed as on the Hub), before it compacts the journal.
constexpr char kHistorySpace[] = "desktop.history";  // the device store: "base" (what was kept) and "files" (noted for deleting); ids, hashes and a sealed snapshot

struct Origin { std::string profile, parent, pos; };
struct History {
  State state;
  int64_t cursor = 0;
  std::map<std::string, Origin> origins;              // nodes in the Trash (or under something that is) and where each was last live
  std::map<std::string, std::set<std::string>> files;  // node -> every saved page's file it has named, as the tree has shown it after a command (a node that was removed has none)
  std::set<std::string> held_files;                     // every capture's file an open tab has ever had: no purge ever deletes one of them (kept in the store, so it outlives compactions and purges)
  bool keep_files = false;                              // a Hub that was staged from a move: it cannot know which files earlier, closed open tabs named, so no purge of it deletes any file
  // For the sweep of unused files (SPEC 8.8; SweepFiles): what the tree named between two sweeps, which a look at the tree at the sweep cannot tell (a tab restored from the Archive and closed
  // again within six hours leaves nothing in the tree). Kept in the store ("sweep"), so it outlives compactions and restarts, until a sweep that read the journal past it has used it.
  int64_t sweep_head = 0;               // the journal head at the last successful sweep
  std::set<std::string> touched;        // every capture's file any node has named in an entry after sweep_head
  bool touched_all = false;             // the journal was read from the Hub's snapshot past sweep_head: what was named in between is unknown, so every file counts as named at the next sweep
  int64_t reading = 0;                  // the entry being read
};

std::string OwnerKey(const std::string& parent) {
  for (const char* prefix : {"fav:", "today:", "archive:"}) {
    const std::string p(prefix);
    if (parent.compare(0, p.size(), p) == 0) return parent.substr(p.size());
  }
  return parent;
}
// The Profile a live node is in ("" when it is in the Trash, or under something that is, or not there).
std::string ProfileIn(const State& state, const std::string& id) {
  std::string at = id;
  for (size_t step = 0; step <= state.nodes.size(); ++step) {
    const auto n = state.nodes.find(at);
    if (n == state.nodes.end() || n->second.parent == "trash") return std::string();
    if (n->second.parent == "root") return at;
    at = OwnerKey(n->second.parent);
  }
  return std::string();
}
bool InTrash(const State& state, const std::string& id) {
  std::string at = id;
  for (size_t step = 0; step <= state.nodes.size(); ++step) {
    const auto n = state.nodes.find(at);
    if (n == state.nodes.end()) return false;
    if (n->second.parent == "trash") return true;
    at = OwnerKey(n->second.parent);
  }
  return false;
}
// `ids`, and everything inside those of them that hold things.
std::set<std::string> WithInside(const State& state, const std::set<std::string>& ids) {
  std::set<std::string> out = ids;
  const bool holds = std::any_of(ids.begin(), ids.end(), [&state](const std::string& id) {
    const auto n = state.nodes.find(id);
    return n != state.nodes.end() && n->second.type != "pin" && n->second.type != "tab";
  });
  if (!holds) return out;
  std::map<std::string, std::vector<std::string>> kids;
  for (const auto& [id, node] : state.nodes) kids[OwnerKey(node.parent)].push_back(id);
  std::vector<std::string> stack(ids.begin(), ids.end());
  while (!stack.empty()) {
    const std::string id = stack.back();
    stack.pop_back();
    for (const std::string& kid : kids[id]) {
      if (out.insert(kid).second) stack.push_back(kid);
    }
  }
  return out;
}
// What the reducer's own report of one change (model.h: ApplyObserver) teaches the history. Nothing here looks at the ops of a command, or works out again what the reducer did: an op it
// refused was never reported, a split it dissolved is reported as the node it moved, and the order of the ops cannot change it. `state` is the tree as the reducer had it at that moment.
//  - the files: a node names the hash of the capture it has; a node an open tab holds names one for good (`held_files`), as of the moment the reducer made it (so a tab that sets a capture and
//    is closed in the same command has named it);
//  - a node that left the tree (a purge, `tab.close`, `tab.forget`) leaves nothing behind: origin and files go, and an id used again by a later command starts from nothing;
//  - the origin of a node that moved: live, it has none (nor has what is inside it); put into the Trash from a live place, it (and what is inside it) was last live in the Profile that
//    place was in, where the reducer had put it up to then; moved within the Trash, it keeps what it had; made in the Trash, it has the origin of what it was made in.
void Learn(History* history, const State& state, const ApplyObserver::Change& change) {
  const std::string& id = change.id;
  if (change.removed) {
    history->origins.erase(id);
    history->files.erase(id);
    return;
  }
  const auto at = state.nodes.find(id);
  if (at == state.nodes.end()) return;
  const Node& node = at->second;
  const std::string hash = NamedFile(node);
  // Only a change that can make a node name a file teaches the files: its making, a new capture, or becoming (or ceasing to be) an open tab. A rename, a move, a new title or a new
  // layout leaves them as they were: after a compaction the history kept nothing of, a node it has no files for would otherwise start naming a capture it had before the compaction
  // (and shared with a tab closed since, whose file the history no longer knows), and a purge of it delete that file.
  if (!hash.empty() && history->reading > history->sweep_head) history->touched.insert(hash);  // (whatever the change: the node named its file at that entry)
  if (!hash.empty() && (change.created || change.capture || change.held)) {
    history->files[id].insert(hash);
    if (node.held) history->held_files.insert(hash);
  }
  if (!change.placement) return;
  if (!InTrash(state, id)) {  // live: nothing about it, or what is inside it, is remembered
    for (const std::string& live : WithInside(state, {id})) history->origins.erase(live);
    return;
  }
  if (change.created) {  // made in the Trash: of the Profile what it was made in came from
    const std::string in = OwnerKey(node.parent);
    if (const auto above = history->origins.find(in); above != history->origins.end()) history->origins[id] = {above->second.profile, "", ""};
    return;
  }
  // Put into the Trash (or moved within it): the Profile it was in just before, as the reducer had it; from the Trash, nothing is learnt.
  std::string was_profile;
  if (change.was_parent == "root") was_profile = id;  // a Profile
  else if (change.was_parent != "trash") was_profile = ProfileIn(state, OwnerKey(change.was_parent));
  if (was_profile.empty()) return;
  for (const std::string& inside : WithInside(state, {id})) {
    const Node& n = state.nodes.at(inside);
    history->origins[inside] = inside == id ? Origin{was_profile, change.was_parent, change.was_pos} : Origin{was_profile, n.parent, n.pos};
  }
}

// One command of the journal, applied by the reducer's own ApplyCommand, with what it teaches: the reducer reports each node an accepted op or its split normalization changed, with its
// resulting place (model.h: ApplyObserver), and the history is built from those reports as they come, never from the ops of the command (an op the reducer refuses, a split that dissolves, a
// node moved and thrown away in one command, a capture set on an open tab that is closed in the same command). A node the reducer removed with no tombstone (`tab.close`, `tab.forget`) may not
// be made again under its id in the same command (REMOVED_IN_COMMAND, SPEC 6.10).
void ReadCommand(History* history, const Json& command, const ApplyContext& context) {
  ApplyObserver observer;
  observer.changed = [history](const State& state, const ApplyObserver::Change& change) { Learn(history, state, change); };
  ApplyCommand(&history->state, command, context, &observer);
}

// Node ids are values here, never keys: a key ends at 64 characters (SPEC 2.1) and an id at 128, and the browser's own are 73.
Json OriginsJson(const std::map<std::string, Origin>& origins) {
  Json out = Json::MakeArray();
  for (const auto& [id, o] : origins) {
    Json item = Json::MakeObject();
    item.Set("id", id);
    item.Set("profile", o.profile);
    item.Set("parent", o.parent);
    item.Set("pos", o.pos);
    out.Push(std::move(item));
  }
  return out;
}
void ReadOrigins(const Json* list, std::map<std::string, Origin>* out) {
  if (!list || !list->is_array()) return;
  for (const Json& o : list->items()) (*out)[StrOf(o, "id")] = {StrOf(o, "profile"), StrOf(o, "parent"), StrOf(o, "pos")};
}
Json FilesJson(const std::map<std::string, std::set<std::string>>& files) {
  Json out = Json::MakeArray();
  for (const auto& [id, hashes] : files) {
    Json item = Json::MakeObject();
    item.Set("id", id);
    item.Set("files", List(hashes));
    out.Push(std::move(item));
  }
  return out;
}
void ReadFiles(const Json* list, std::map<std::string, std::set<std::string>>* out) {
  if (!list || !list->is_array()) return;
  for (const Json& item : list->items()) (*out)[StrOf(item, "id")] = SetOf(item.Get("files"));
}

void Keep(const Store& store, const char* key, const Json& value);

// The hashes of every capture's file an open tab has had, as kept in the store: the set only grows (a hash is added the moment a held tab is seen to name it, and never removed), it holds only
// hashes, and no purge's file set ever has one of them.
std::set<std::string> KeptHeldFiles(const Store& store) {
  const std::optional<Json> kept = store.GetJson(kHistorySpace, "held");
  return kept && kept->is_array() ? SetOf(&*kept) : std::set<std::string>();
}
// Whether this Hub was made by a move (StageFromReplica wrote the flag in the staging transaction): its purges delete no file, ever. The old Hub's journal alone knew which files earlier open tabs
// (since closed) named, and nothing carries that over, so the new Hub keeps every file. Never cleared, whatever is compacted or moved later.
bool KeepsFiles(const Store& store) {
  const std::optional<Json> kept = store.GetJson(kHistorySpace, "keepFiles");
  return kept && kept->is_bool() && kept->as_bool();
}
// What the sweep of unused files keeps in the device store ("sweep"): the journal head of the last successful sweep, and what any node named after it (see History).
void ReadSweepState(const Store& store, History* out) {
  const std::optional<Json> kept = store.GetJson(kHistorySpace, "sweep");
  if (!kept || !kept->is_object()) return;
  out->sweep_head = IntOf(*kept, "head");
  const std::set<std::string> touched = SetOf(kept->Get("touched"));
  out->touched.insert(touched.begin(), touched.end());
  const Json* all = kept->Get("all");
  out->touched_all = all && all->is_bool() && all->as_bool();
}
Json SweepStateJson(int64_t head, const std::set<std::string>& touched, bool all) {
  Json o = Json::MakeObject();
  o.Set("head", head);
  o.Set("touched", List(touched));
  o.Set("all", all);
  return o;
}
// The hash of every capture's file any node of the tree names right now (a node in the Trash included: it names its file until it is purged).
void NoteNamedFiles(const State& state, std::set<std::string>* out) {
  for (const auto& [id, node] : state.nodes) {
    if (const std::string hash = NamedFile(node); !hash.empty()) out->insert(hash);
  }
}
// What a tree has of open tabs' files right now.
void NoteHeldFiles(const State& state, std::set<std::string>* out) {
  for (const auto& [id, node] : state.nodes) {
    if (node.held && !NamedFile(node).empty()) out->insert(NamedFile(node));
  }
}

// The journal read up to the Hub's head: from what was kept, while the journal still goes on from there, else from the start, else (compacted by something else) from the Hub's
// snapshot, knowing nothing of what was in the Trash by then. "" or why not.
std::string ReadHistory(const DeviceCore& core, PersistentHub* hub, const Store& store, int64_t now, History* out) {
  Json me = Json::MakeArray();
  me.Push(core.device_id());
  const Json boot = hub->Call("bootstrap", me, now);
  if (!IsOk(boot)) return StrOf(boot, "error");
  const int64_t compacted = IntOf(boot, "compactedThrough");
  const std::optional<Json> base = store.GetJson(kHistorySpace, "base");
  out->held_files = KeptHeldFiles(store);
  out->keep_files = KeepsFiles(store);
  ReadSweepState(store, out);
  const std::set<std::string> kept_touched = out->touched;
  const bool kept_all = out->touched_all;
  const Json* snapshot = nullptr;
  bool from_hub = false;
  if (base && IntOf(*base, "upTo") >= compacted) snapshot = base->Get("snapshot");
  else if (compacted > 0) { snapshot = boot.Get("snapshot"); from_hub = true; }
  if (snapshot && snapshot->is_object()) {
    const Json opened = core.OpenCheckpoint(*snapshot);
    if (!IsOk(opened)) return StrOf(opened, "error");
    out->cursor = IntOf(opened, "upTo");
    out->state = LoadState(*opened.Get("state"), out->cursor);
    NoteHeldFiles(out->state, &out->held_files);  // (what was open when the snapshot was made, and closed since)
    // Read from the Hub's snapshot (this computer's own notes lost, or the journal compacted past them), the history cannot know which open tabs closed before it, nor what they named,
    // nor which files other nodes named then: from now on this Hub deletes no file in a purge, for good, as a Hub made by a move (KeepsFiles). Kept before anything is done with the read.
    if (from_hub) {
      out->keep_files = true;
      if (!KeepsFiles(store)) Keep(store, "keepFiles", Json(true));
      if (out->sweep_head < out->cursor) out->touched_all = true;  // what was named between the last sweep and the snapshot cannot be known: the next sweep takes every file as named
    }
    if (base && snapshot == base->Get("snapshot")) {
      ReadOrigins(base->Get("origins"), &out->origins);
      ReadFiles(base->Get("files"), &out->files);
      const std::set<std::string> held = SetOf(base->Get("held"));  // the set as it was at the compaction, kept with the rest of what the journal told (whatever becomes of the "held" note)
      out->held_files.insert(held.begin(), held.end());
      if (const Json* keep = base->Get("keepFiles"); keep && keep->is_bool() && keep->as_bool()) {  // (kept there too: whatever becomes of the "keepFiles" note)
        out->keep_files = true;
        if (!KeepsFiles(store)) Keep(store, "keepFiles", Json(true));
      }
    }
  } else if (compacted > 0) {
    return "NO_SNAPSHOT";
  }
  while (out->cursor < hub->hub().head()) {
    Json args = Json::MakeArray();
    args.Push(core.device_id());
    args.Push(out->cursor);
    args.Push(Json(static_cast<int64_t>(1000)));
    const Json pulled = hub->Call("pull", args, now);
    if (!IsOk(pulled)) return StrOf(pulled, "error");
    const Json* entries = pulled.Get("entries");
    if (!entries || entries->items().empty()) return "NOT_SYNCED";
    for (const Json& e : entries->items()) {
      const int64_t seq = IntOf(e, "seq");
      if (const Json* envelope = e.Get("envelope"); envelope && StrOf(e, "kind") == "op") {
        const Json opened = core.OpenEntry(*envelope);
        if (IsOk(opened)) {
          ApplyContext context;
          context.seq = seq;
          context.device = StrOf(*envelope, "device");
          context.base_seq = IntOf(*envelope, "baseSeq");
          context.min_reader_version = IntOf(*envelope, "minReaderVersion");
          context.track = false;
          out->reading = seq;
          ReadCommand(out, *opened.Get("command"), context);
        } else if (StrOf(opened, "error") != "INVALID_COMMAND") {  // (one that is not a command applies nothing, as on every device)
          return StrOf(opened, "error");
        }
      }
      out->cursor = seq;
    }
  }
  // What a node names now counts too.
  for (const auto& [id, node] : out->state.nodes) {
    if (const std::string hash = NamedFile(node); !hash.empty()) out->files[id].insert(hash);
  }
  NoteHeldFiles(out->state, &out->held_files);
  // The set is kept before anything is done with what this read found, and grows only.
  if (out->held_files != KeptHeldFiles(store)) Keep(store, "held", List(out->held_files));
  // So is what the tree named since the last sweep (grows until a sweep that has used it).
  if (out->touched != kept_touched || out->touched_all != kept_all) Keep(store, "sweep", SweepStateJson(out->sweep_head, out->touched, out->touched_all));
  return std::string();
}

// The files noted for deleting, per Profile: [{"profile","nodes":[..],"files":[..]}..] in the store.
struct Noted {
  std::set<std::string> nodes, files;
};
std::map<std::string, Noted> NotedFiles(const Store& store) {
  std::map<std::string, Noted> out;
  const std::optional<Json> noted = store.GetJson(kHistorySpace, "files");
  if (!noted || !noted->is_array()) return out;
  for (const Json& item : noted->items()) out[StrOf(item, "profile")] = {SetOf(item.Get("nodes")), SetOf(item.Get("files"))};
  return out;
}
Json NotedJson(const std::map<std::string, Noted>& noted) {
  Json out = Json::MakeArray();
  for (const auto& [profile, of] : noted) {
    Json item = Json::MakeObject();
    item.Set("profile", profile);
    item.Set("nodes", List(of.nodes));
    item.Set("files", List(of.files));
    out.Push(std::move(item));
  }
  return out;
}
void Keep(const Store& store, const char* key, const Json& value) {
  store.Begin();
  try {
    store.PutJson(kHistorySpace, key, value);
    store.Commit();
  } catch (...) {
    store.Rollback();
    throw;
  }
}
// The answer of "compact": how far the journal is compacted, and how many of the Profile's noted files are still there.
Json CompactAnswer(const Store& store, const std::string& profile, int64_t compacted_through) {
  std::map<std::string, Noted> noted = NotedFiles(store);
  Json r = Success();
  r.Set("compactedThrough", compacted_through);
  r.Set("pending", static_cast<int64_t>(noted[profile].files.size()));
  return r;
}
// Deletes each noted file that nothing names any more. One a purged node still names waits for the purge; one another node names stays for good; one an open tab has ever named is
// never deleted (`held`: see History::held_files) and is no longer noted; one that cannot be deleted is tried again.
void DeleteNotedFiles(const DeviceCore& core, PersistentHub* hub, const Store& store, int64_t now, const std::set<std::string>& held) {
  const std::map<std::string, Noted> noted = NotedFiles(store);
  if (noted.empty()) return;
  // A Hub that keeps every file (KeepsFiles) deletes none, and what was noted before it came to keep them is let go of, untouched: a purge must not wait on a file that will never go.
  if (KeepsFiles(store)) {
    Keep(store, "files", NotedJson({}));
    return;
  }
  std::map<std::string, std::set<std::string>> named;  // file -> the nodes that name it
  const Json view = core.ViewJson();
  const Json* state = view.Get("state");
  const Json* nodes = state ? state->Get("nodes") : nullptr;
  if (!nodes) return;
  for (const Json& n : nodes->items()) {
    if (const Json* capture = n.Get("capture"); capture && capture->is_object()) named[StrOf(*capture, "hash")].insert(StrOf(n, "id"));
  }
  std::map<std::string, Noted> left;
  for (const auto& [profile, of] : noted) {
    const std::set<std::string>& purged = of.nodes;
    std::set<std::string> files;
    for (const std::string& hash : of.files) {
      if (held.count(hash)) continue;
      if (const auto by = named.find(hash); by != named.end()) {
        if (std::any_of(by->second.begin(), by->second.end(), [&purged](const std::string& id) { return purged.count(id) > 0; })) files.insert(hash);
        continue;
      }
      Json args = Json::MakeArray();
      args.Push(core.device_id());
      args.Push(hash);
      const Json deleted = hub->Call("deleteBlob", args, now);
      if (!IsOk(deleted) && StrOf(deleted, "error") != "UNAVAILABLE") files.insert(hash);  // UNAVAILABLE: a Hub that keeps no files
    }
    if (!files.empty()) left[profile] = {purged, files};
  }
  const Json kept = NotedJson(left);
  if (CanonicalJson(kept) != CanonicalJson(NotedJson(noted))) Keep(store, "files", kept);
}

// Whether a folder `command` trashes holds, in `view`, something that is not among `held` (publisher.cc: FoldersHold).
bool FolderHoldsMore(const State& view, const Json& command, const Json& held) {
  std::set<std::string> known;
  for (const Json& id : held.items()) {
    if (id.is_string()) known.insert(id.as_string());
  }
  std::set<std::string> folders;
  const Json* ops = command.Get("ops");
  if (!ops || !ops->is_array()) return false;
  for (const Json& op : ops->items()) {
    if (StrOf(op, "op") != "node.trash") continue;
    if (const auto node = view.nodes.find(StrOf(op, "id")); node != view.nodes.end() && node->second.type == "folder") folders.insert(node->first);
  }
  if (folders.empty()) return false;
  for (const auto& [id, node] : view.nodes) {
    if (known.count(id)) continue;
    std::string at = node.parent;
    for (size_t step = 0; step <= view.nodes.size(); ++step) {
      if (folders.count(at)) return true;
      const auto up = view.nodes.find(at);
      if (up == view.nodes.end()) break;
      at = up->second.parent;
    }
  }
  return false;
}

}  // namespace

// A P-256 private key: 32 bytes, from 1 to one less than the order of the group, whatever the crypto provider would accept.
bool DesktopHub::ValidScalar(const Bytes& scalar) {
  static const uint8_t kOrder[32] = {0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                     0xBC, 0xE6, 0xFA, 0xAD, 0xA7, 0x17, 0x9E, 0x84, 0xF3, 0xB9, 0xCA, 0xC2, 0xFC, 0x63, 0x25, 0x51};
  if (scalar.size() != 32) return false;
  if (std::all_of(scalar.begin(), scalar.end(), [](uint8_t b) { return b == 0; })) return false;
  for (size_t i = 0; i < 32; ++i) {
    if (scalar[i] != kOrder[i]) return scalar[i] < kOrder[i];
  }
  return false;  // equal to the order
}

DesktopHub::DesktopHub(Config config) : config_(std::move(config)) {}
DesktopHub::~DesktopHub() = default;

int64_t DesktopHub::Now() const {
  if (config_.now) return config_.now();
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

Json DesktopHub::Open(const Bytes& scalar) {
  if (opened_) return Failure("ALREADY_OPEN");
  if (!config_.crypto || !config_.device_store || !config_.hub_store) return Failure("BAD_CONFIG", "crypto and both stores are required");
  try {
    // The stores are read here: a corrupt one is a refusal, not a crash.
    auto crypto = std::make_unique<Crypto>(config_.crypto);
    auto core = std::make_unique<DeviceCore>(config_.crypto, config_.device_store);
    auto hub = std::make_unique<PersistentHub>(crypto.get(), config_.hub_store, config_.blobs);
    // Only stores that are both new may found a vault: founding writes the first vault key, the founding record and the state over whatever is there. If part of a device
    // store survived (the metadata is gone, the keys are not) or the Hub already has a vault, the stores disagree about what exists: refuse before anything is written
    // (not even the device's own key).
    if (core->vault().empty() && (DeviceStoreHoldsRows() || hub->hub().has_vault() || hub->hub().hosting() || hub->hub().HostedHistory())) {
      return Failure("STORES_INCONSISTENT", "one of the stores holds a vault's data and the other does not: nothing was changed");
    }
    KeyPair key;
    try {
      if (!DesktopHub::ValidScalar(scalar)) return Failure("BAD_KEY", "the device key is not a valid P-256 scalar");
      key = crypto->ImportScalar(scalar);
    } catch (const ProtocolError&) {
      return Failure("BAD_KEY", "the device key is not a valid P-256 scalar");
    }
    const Json set = core->SetDeviceKey(key.handle, key.public_key);
    if (!IsOk(set)) {
      crypto->Release(key.handle);
      return set;  // KEY_MISMATCH: these stores belong to another key; the host decides what to do, the core never replaces it
    }
    crypto_ = std::move(crypto);
    core_ = std::move(core);
    core_->set_rows(&entry_rows_);
    hub_ = std::move(hub);
    server_ = std::make_unique<HubServer>(crypto_.get(), hub_.get(), core_.get(), config_.software, config_.events);

    Json result = Success();
    result.Set("recoveryKitSaved", false);
    if (core_->vault().empty()) {
      const Json created = core_->CreateVault();
      if (!IsOk(created)) return Failure("FOUND_FAILED", CanonicalJson(created));
      const Json journaled = hub_->Call("createVault", [&] { Json a = Json::MakeArray(); a.Push(*created.Get("record")); return a; }(), Now());
      if (!IsOk(journaled)) return Failure("FOUND_FAILED", CanonicalJson(journaled));
      server_->Sync(Now());
      const Json kit = server_->CreateRecoveryKit(Now());
      if (!IsOk(kit)) return Failure("KIT_FAILED", CanonicalJson(kit));
      result.Set("state", "founded");
      result.Set("kit", StrOf(kit, "code"));
    } else {
      // The Hub's journal must be the one this device's vault is in, and this is checked BEFORE anything is resumed: resuming against a Hub that was lost or replaced would
      // cancel the pending membership work (and with it a Recovery Kit nobody has seen yet), which cannot be undone by restoring the file. The one case where the Hub may
      // legitimately lack the vault is a founding record a crash kept from being journaled: that is what Resume re-sends. Everything else the device holds was read from
      // the journal, so the Hub must know every member. If hub.sqlite was lost or replaced, refuse, and leave the decision to the host.
      const Json before = core_->PendingMembership();
      const Json* pending_record = before.Get("record");
      const bool founding_pending = pending_record && pending_record->is_object() && StrOf(*pending_record, "type") == "vault.create";
      if (!founding_pending) {
        if (!hub_->hub().has_vault()) return Unopen(Failure("HUB_MISMATCH", "the Hub's journal does not hold this device's vault"));
        // The Hub may be ahead of the device (a revocation or a command the Hub took and the device has not applied yet: Resume and Sync replay them), never behind it.
        if (hub_->hub().head() < core_->cursor()) return Unopen(Failure("HUB_MISMATCH", "the Hub's journal is older than this device's"));
        const Json known = Members();
        for (const Json& m : known.items()) {
          if (!hub_->hub().MemberOf(StrOf(m, "device"))) return Unopen(Failure("HUB_MISMATCH", "the Hub's journal does not know a member of this device's vault"));
        }
      }
      // A crash may have left a founding record, a membership record or an approval unfinished: this finishes it. If it cannot be finished now (the Hub's store refuses),
      // the work is kept, nothing else is decided, and the host is told.
      const Json resumed = server_->Resume(Now());
      if (!IsOk(resumed)) return Unopen(Failure("RESUME_FAILED", CanonicalJson(resumed)));
      // Resume does not report whether the journal could be brought up to date (a Hub that is ahead of the device, a store that refuses writes): check it here, so a stale
      // tree is never served as a current one. An entry this version cannot read is reported in the answer ("blocked"), not refused: the Hub must still serve the others.
      const Json synced = server_->Sync(Now());
      if (!IsOk(synced)) return Unopen(Failure("RESUME_FAILED", CanonicalJson(synced)));
      result.Set("state", "opened");
      result.Set("resume", resumed);
      result.Set("sync", synced);
      // A vault needs a Recovery Kit before a second device can join. One the person has not confirmed is shown again, unless its key was revoked since (then it can no
      // longer recover this vault: it is dropped); a Kit whose key is not in the chain yet is still waiting to be journaled and is kept. When there is no Kit and no
      // recovery member, because a crash kept the vault from getting one or because it was revoked, a new one is made.
      const Json pending = core_->PendingMembership();
      const Json* pending_kit = pending.Get("kit");
      bool kit_shown = false;
      if (pending_kit && pending_kit->is_object()) {
        if (KitIsRevoked(*pending_kit)) {
          core_->ConfirmKitSaved();
        } else {
          result.Set("kit", StrOf(*pending_kit, "code"));
          kit_shown = true;
        }
      }
      if (!kit_shown) {
        bool has_recovery = false;
        const Json members = Members();
        for (const Json& m : members.items()) has_recovery = has_recovery || StrOf(m, "role") == "recovery";
        result.Set("recoveryKitSaved", has_recovery);
        // A new Kit is signed on top of the whole journal: while the replica is stopped at an entry it cannot read, the Hub opens without one, and the first start that
        // can read it makes it.
        const Json* blocked = synced.Get("blocked");
        // (Not on a Hub whose vault is moving to Crescent Cloud, or has moved: it takes no record.)
        if (!has_recovery && !(blocked && !blocked->is_null()) && hub_->hub().HostingFence().empty()) {
          const Json kit = server_->CreateRecoveryKit(Now());
          if (!IsOk(kit)) return Unopen(Failure("KIT_FAILED", CanonicalJson(kit)));
          result.Set("kit", StrOf(kit, "code"));
        }
      }
    }
    opened_ = true;
    return result;
  } catch (const ProtocolError& e) {
    return Failure(e.code(), e.what());
  } catch (const std::exception& e) {
    return Failure("INTERNAL", e.what());
  } catch (...) {
    return Failure("INTERNAL");
  }
}

// ---- moving the Hub to a joined computer ----
namespace {
bool SpacesEmpty(const Store& store, std::initializer_list<const char*> spaces) {
  for (const char* space : spaces) if (!store.Scan(space).empty()) return false;
  return true;
}
}  // namespace

// The sweep of the files no node names (SPEC 8.8), as DesktopHub's "sweepFiles" and the dev Hub run it.
Json SweepFiles(DeviceCore& core, HubServer& server, PersistentHub& hub, BlobStore* blobs, const crescent_store* device_store, int64_t now) {
  try {
    // A Hub that keeps no files (the host gave it no BlobStore) has nothing to sweep, and says so: not a failure, so the host does not ask again soon. Looked at first: it needs no journal.
    if (!blobs) {
      Json none = Success();
      none.Set("files", false);
      for (const char* key : {"stored", "named", "unnamed", "deleted", "stuck"}) none.Set(key, static_cast<int64_t>(0));
      return none;
    }
    // Not while any move of the Hub is under way, frozen or not: the new Hub is made from this one's state and files. A preparation that expired is none (the
    // sweep drops it). Nor while the vault moves to Crescent Cloud, or has moved: the move commits to the files as they are.
    if (hub.hub().LiveMove(now)) return Failure("MOVING", "the Hub is being moved to another computer");
    if (const std::string fence = hub.hub().HostingFence(); !fence.empty()) return Failure(fence, "the vault is moving to or from Crescent Cloud");
    const Json synced = server.Sync(now);
    const Json* complete = synced.Get("complete");
    if (!IsOk(synced) || !complete || !complete->is_bool() || !complete->as_bool()) return Failure("NOT_SYNCED");
    const Store store(device_store);
    // The files the tree names are read from the Hub's own journal (what the purge reads: ReadHistory replays it to its head, the same head the Hub is at now), never from this computer's replica,
    // which may be behind. A node anywhere names its file: a Space, a folder, Today, Favorites, the Archive, a split, the Trash (until it is purged), an open tab. So does a node that named it
    // at any entry after the last sweep (`touched`): a file named and let go between two sweeps was named, and starts over.
    History seen;
    const std::string error = ReadHistory(core, &hub, store, now, &seen);
    if (!error.empty()) return Failure(error);
    if (seen.cursor != hub.hub().head()) return Failure("CHANGED", "the journal has moved on since it was looked at");
    std::set<std::string> named = seen.touched;
    NoteNamedFiles(seen.state, &named);
    if (seen.touched_all) {
      for (const auto& f : blobs->List()) named.insert(f.first);
    }
    Json swept = hub.SweepBlobs(named, now, kUnusedFileGraceMs);
    if (IsOk(swept)) {
      // Kept after the Hub's own notes: a crash between the two leaves the older head with what was touched since, which only makes the next sweep slower to delete.
      Keep(store, "sweep", SweepStateJson(seen.cursor, std::set<std::string>(), false));
      swept.Set("head", seen.cursor);
    }
    return swept;
  } catch (const ProtocolError& e) {
    return Failure(e.code(), e.what());
  } catch (const std::exception& e) {
    return Failure("INTERNAL", e.what());
  } catch (...) {
    return Failure("INTERNAL");
  }
}

Json DesktopHub::StageFromReplica(const crescent_crypto* crypto_table, const crescent_store* replica_store, const crescent_store* device_store, const crescent_store* hub_store,
                                  const Json& bootstrap, const std::vector<Json>& moves, int64_t now) {
  try {
    if (!crypto_table || !replica_store || !device_store || !hub_store) return Failure("BAD_CONFIG");
    const Crypto crypto(crypto_table);
    const Store replica(replica_store), device(device_store), hub_rows(hub_store);
    if (!SpacesEmpty(device, {"core.meta", "core.state", "core.keys", "core.chain", "core.pending", "core.ids", "core.pairings", "core.snapshot", kHistorySpace}) ||
        !SpacesEmpty(hub_rows, {"hub.meta", "hub.records", "hub.journal", "hub.snapshot", "hub.nonces", "hub.move", "hub.moves", "hub.blobs", "hub.hosting"}))
      return Failure("STORES_NOT_EMPTY", "the stores of the new Hub are not empty");
    const std::optional<Json> relationship = replica.GetJson("desktop.client", "relationship");
    if (!relationship || StrOf(*relationship, "scalar").empty() || !relationship->Has("enrolled")) return Failure("NOT_READY", "this computer is not joined to a Hub");
    // A vault that has been on Crescent Cloud never moves between computers directly again (SPEC 8.9).
    const Json* hosted = relationship->Get("hosted");
    if ((hosted && hosted->is_bool() && hosted->as_bool()) || replica.GetJson(DesktopReplica::kSealedSpace, DesktopReplica::kHostingKey)) {
      Json r = Failure("NOT_READY", "this vault has been on Crescent Cloud: it moves between computers only through it");
      r.Set("reason", "hosted");
      return r;
    }
    DeviceCore core(crypto_table, replica_store);
    if (core.vault().empty() || core.hub_public_key().empty()) return Failure("NOT_READY", "this computer has no vault it follows a Hub of");
    const Json status = core.Status();
    const Json* blocked = status.Get("blocked");
    if (StrOf(status, "role") != "member" || (blocked && !blocked->is_null()) || (status.Get("needsBootstrap") && status.Get("needsBootstrap")->as_bool())) return Failure("NOT_READY", "this computer is not level with its Hub");
    if (IntOf(status, "pending") != 0 || IntOf(status, "outbox") != 0) return Failure("UNSENT_CHANGES", "this computer has changes the Hub has not taken");
    if (status.Get("memberInFlight")->as_bool() || status.Get("kitUnconfirmed")->as_bool()) return Failure("NOT_READY", "membership work is waiting");
    if (Base64(core.hub_public_key()) != StrOf(*relationship, "hubKey") || core.device_id() != StrOf(*relationship, "device")) return Failure("NOT_READY", "the stores disagree about who the Hub is");

    const Json* membership_json = bootstrap.Get("membership");
    const Json* snapshot = bootstrap.Get("snapshot");
    if (!membership_json || !membership_json->is_array() || !snapshot || !snapshot->is_object()) return Failure("BAD_SNAPSHOT", "the Hub gave no checkpoint");
    const std::vector<Json>& membership = membership_json->items();
    HubMoveAccepted accepted;
    try {
      accepted = VerifyHubMoves(crypto, membership, core.hub_public_key(), core.hub_move_index(), core.hub_move_hash(), moves);
    } catch (const ProtocolError& e) {
      if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
      return Failure(e.code(), e.what());
    }
    if (accepted.to != core.device_id()) return Failure("BAD_HUB_MOVE", "the record hands the Hub to another device");
    const Json& record = moves.back();
    const Chain chain = VerifyChain(crypto, membership);
    if (IntOf(record, "membershipIndex") != chain.index || StrOf(record, "membershipHead") != chain.head) return Failure("BAD_HUB_MOVE", "the record is for another chain");
    if (IntOf(*snapshot, "upTo") != IntOf(record, "upTo") || IntOf(*snapshot, "membershipIndex") != chain.index) return Failure("BAD_SNAPSHOT", "the checkpoint is not the one the record names");
    if (core.cursor() != IntOf(record, "upTo")) return Failure("NOT_LEVEL", "this computer has not applied the whole journal");
    const Json opened = core.OpenCheckpoint(*snapshot);
    if (!IsOk(opened)) return Failure("BAD_SNAPSHOT", StrOf(opened, "error"));
    if (Hex(crypto.Sha256(ToBytes(CanonicalJson(*opened.Get("state"))))) != StrOf(core.StateHash(false), "hash")) return Failure("NOT_LEVEL", "this computer's tree is not the checkpoint's");
    // The Hub's rows first: a checkpoint that does not seed is refused before the device's rows are written (and, if it comes to it, the host discards both).
    {
      Crypto hub_crypto(crypto_table);
      PersistentHub hub(&hub_crypto, hub_store);
      Json seed = Json::MakeObject();
      seed.Set("membership", *membership_json); seed.Set("snapshot", *snapshot);
      Json args = Json::MakeArray();
      args.Push(std::move(seed));
      const Json seeded = hub.Call("seed", args, now);
      if (!IsOk(seeded)) return Failure(StrOf(seeded, "error").empty() ? "BAD_SNAPSHOT" : StrOf(seeded, "error"), StrOf(seeded, "message"));
      for (const Json& m : moves) {
        const Json added = hub.AddMove(m);
        if (!IsOk(added)) return added;
      }
    }
    device.Begin();
    try {
      for (const char* space : {"core.state", "core.chain", "core.keys", "core.ids", "core.pending"}) {
        for (const auto& kv : replica.Scan(space)) device.Put(space, kv.first, kv.second);
      }
      std::optional<Json> meta = replica.GetJson("core.meta", "state");
      if (!meta) throw ProtocolError("STORAGE", "no core.meta");
      meta->Set("hubKey", "");
      meta->Set("hubMoveIndex", accepted.index);
      meta->Set("hubMoveHash", accepted.hash);
      meta->Set("rebaseAfterMove", false);
      meta->Set("phonePairing", Json());
      device.PutJson("core.meta", "state", *meta);
      // A Hub made by a move deletes no file in a purge, for good (SPEC 6.10): nothing of the old Hub's journal comes with it, so it cannot tell which files earlier open tabs named.
      device.PutJson(kHistorySpace, "keepFiles", Json(true));
      device.Commit();
    } catch (...) {
      device.Rollback();
      throw;
    }
    Json r = Success();
    r.Set("scalar", StrOf(*relationship, "scalar")); r.Set("device", core.device_id()); r.Set("head", IntOf(record, "upTo")); r.Set("index", accepted.index);
    return r;
  } catch (const ProtocolError& e) {
    return Failure(e.code(), e.what());
  } catch (const std::exception& e) {
    return Failure("INTERNAL", e.what());
  } catch (...) {
    return Failure("INTERNAL");
  }
}

Json DesktopHub::StageFromHosted(const crescent_crypto* crypto_table, const crescent_store* replica_store, const crescent_store* device_store, const crescent_store* hub_store) {
  try {
    if (!crypto_table || !replica_store || !device_store || !hub_store) return Failure("BAD_CONFIG");
    const Crypto crypto(crypto_table);
    const Store replica(replica_store), device(device_store), hub_rows(hub_store);
    if (!SpacesEmpty(device, {"core.meta", "core.state", "core.keys", "core.chain", "core.pending", "core.ids", "core.pairings", "core.snapshot", kHistorySpace}))
      return Failure("STORES_NOT_EMPTY", "the device store of the new Hub is not empty");
    const std::optional<Json> relationship = replica.GetJson(DesktopReplica::kSealedSpace, "relationship");
    const Json* hosted = relationship ? relationship->Get("hosted") : nullptr;
    const Json* founder = relationship ? relationship->Get("founder") : nullptr;
    const Json* enrolled = relationship ? relationship->Get("enrolled") : nullptr;
    if (!hosted || !hosted->is_bool() || !hosted->as_bool() || !enrolled || !enrolled->is_bool() || !enrolled->as_bool() || StrOf(*relationship, "scalar").empty())
      return Failure("NOT_READY", "this computer is not joined to a hosted vault");

    // The move home this Hub store installed, or has opened since.
    Hub hub = Hub::FromStore(&crypto, hub_rows);
    const std::optional<Json>& state = hub.hosting();
    const std::string phase = state ? StrOf(*state, "phase") : std::string();
    const Json* intent = state && (phase == "ready" || phase == "active") ? state->Get("intent") : nullptr;
    const Json* payload = intent ? intent->Get("payload") : nullptr;
    if (!payload || !hub.has_vault() || !hub.snapshot()) return Failure("NOT_READY", "no move home is installed here");

    DeviceCore core(crypto_table, replica_store);
    const Json status = core.Status();
    const Json* blocked = status.Get("blocked");
    const Json* bootstrap = status.Get("needsBootstrap");
    const bool founded = founder && founder->is_bool() && founder->as_bool();
    if (core.vault().empty() || StrOf(status, "role") != "member" || (blocked && !blocked->is_null()) || (bootstrap && bootstrap->as_bool()))
      return Failure("NOT_READY", "this computer is not level with its vault");
    if (status.Get("memberInFlight")->as_bool() || status.Get("kitUnconfirmed")->as_bool()) return Failure("NOT_READY", "membership work is waiting");
    // The move was made for this computer's key, by the service its replica follows.
    KeyPair key = crypto.ImportScalar(DecodeBase64(StrOf(*relationship, "scalar"), 32, 32));
    const bool own = Base64(key.public_key) == StrOf(*payload, "destination") && DeviceIdOf(crypto, key.public_key) == core.device_id();
    crypto.Release(key.handle);
    const bool follows = founded ? core.hub_public_key().empty() : Base64(core.hub_public_key()) == StrOf(*relationship, "hubKey");
    if (!own || !follows || StrOf(*payload, "vault") != core.vault() || StrOf(*payload, "member") != core.device_id() || StrOf(*payload, "source") != StrOf(*relationship, "hubKey"))
      return Failure("NOT_READY", "the installed move is not of this computer's vault");

    const Json& snapshot = *hub.snapshot();
    const std::vector<Json>& records = core.chain_records();
    if (core.cursor() != hub.head() || IntOf(snapshot, "upTo") != hub.head() || records.size() != hub.records().size() ||
        RecordHash(crypto, records.back()) != RecordHash(crypto, hub.records().back()))
      return Failure("NOT_LEVEL", "this computer has not applied the whole journal");
    const Json opened = core.OpenCheckpoint(snapshot);
    if (!IsOk(opened)) return Failure("BAD_SNAPSHOT", StrOf(opened, "error"));
    if (Hex(crypto.Sha256(ToBytes(CanonicalJson(*opened.Get("state"))))) != StrOf(core.StateHash(false), "hash")) return Failure("NOT_LEVEL", "this computer's tree is not the checkpoint's");

    device.Begin();
    try {
      for (const char* space : {"core.state", "core.chain", "core.keys", "core.ids", "core.pending"}) {
        for (const auto& kv : replica.Scan(space)) device.Put(space, kv.first, kv.second);
      }
      std::optional<Json> meta = replica.GetJson("core.meta", "state");
      if (!meta) throw ProtocolError("STORAGE", "no core.meta");
      meta->Set("hubKey", "");  // this device is the Hub now
      meta->Erase("hostedHub");
      meta->Set("rebaseAfterMove", false);
      meta->Set("phonePairing", Json());
      device.PutJson("core.meta", "state", *meta);
      device.PutJson(kHistorySpace, "keepFiles", Json(true));  // as after any move: this Hub never knew which files earlier open tabs named (SPEC 6.10)
      device.Commit();
    } catch (...) {
      device.Rollback();
      throw;
    }
    Json r = Success();
    r.Set("scalar", StrOf(*relationship, "scalar")); r.Set("device", core.device_id()); r.Set("head", hub.head());
    return r;
  } catch (const ProtocolError& e) {
    return Failure(e.code(), e.what());
  } catch (const std::exception& e) {
    return Failure("INTERNAL", e.what());
  } catch (...) {
    return Failure("INTERNAL");
  }
}

Json DesktopHub::HostedHistoryOf(const crescent_crypto* crypto_table, const crescent_store* store) {
  try {
    if (!crypto_table || !store) return Failure("BAD_CONFIG");
    const Crypto crypto(crypto_table);
    const Store rows(store);
    const std::optional<Json> relationship = rows.GetJson(DesktopReplica::kSealedSpace, "relationship");
    const Json* hosted = relationship ? relationship->Get("hosted") : nullptr;
    const Hub hub = Hub::FromStore(&crypto, rows);
    const Json* of = relationship ? relationship->Get("vault") : nullptr;
    Json r = Success();
    r.Set("hosted", (hosted && hosted->is_bool() && hosted->as_bool()) || rows.GetJson(DesktopReplica::kSealedSpace, DesktopReplica::kHostingKey).has_value() ||
                        hub.HostedHistory());
    r.Set("vault", of && of->is_string() ? of->as_string() : hub.vault_id());
    r.Set("hubVault", hub.has_vault());
    r.Set("hosting", hub.hosting().has_value());
    return r;
  } catch (const ProtocolError& e) {
    return Failure(e.code(), e.what());
  } catch (const std::exception& e) {
    return Failure("INTERNAL", e.what());
  } catch (...) {
    return Failure("INTERNAL");
  }
}

std::string DesktopHub::OpenText(const Bytes& scalar) {
  try {
    return CanonicalJson(Open(scalar));
  } catch (...) {
    return CanonicalJson(Failure("INTERNAL"));
  }
}

Json DesktopHub::Unopen(Json failure) {
  server_.reset();
  hub_.reset();
  core_.reset();
  crypto_.reset();
  opened_ = false;
  return failure;
}

// Whether the key in a pending Recovery Kit was added to the vault and revoked since. A key that is not in the chain yet (its record is waiting to be journaled) is not
// revoked.
bool DesktopHub::KitIsRevoked(const Json& kit) const {
  const Json* file = kit.Get("file");
  if (!file || !file->is_object()) return false;
  std::string device;
  try {
    KeyPair key = crypto_->ImportScalar(DecodeBase64(StrOf(*file, "recoveryKey"), 32, 32));
    device = DeviceIdOf(*crypto_, key.public_key);
    crypto_->Release(key.handle);
  } catch (...) {
    return false;
  }
  bool added = false, revoked = false;
  for (const Json& r : core_->chain_records()) {
    if (StrOf(r, "device") != device) continue;
    const std::string type = StrOf(r, "type");
    added = added || type == "member.add";
    revoked = revoked || type == "member.revoke";
  }
  return added && revoked;
}

// Whether the device store holds a vault's data: any row of the core's spaces other than core.meta, which a new device has too (it holds the device's own key, written when
// the key was set).
bool DesktopHub::DeviceStoreHoldsRows() const {
  static const char* const kSpaces[] = {"core.keys", "core.state", "core.chain", "core.ids", "core.pending", "core.pairings", "core.snapshot"};
  const crescent_store* store = config_.device_store;
  for (const char* space : kSpaces) {
    bool found = false;
    store->scan(store->user, space, reinterpret_cast<const uint8_t*>(""), 0,
                [](void* ctx, const uint8_t*, size_t, const uint8_t*, size_t) {
                  *static_cast<bool*>(ctx) = true;
                  return 1;  // one row is enough
                },
                &found);
    if (found) return true;
  }
  return false;
}

HttpResponse DesktopHub::Handle(const HttpRequest& request, bool continuation) {
  HttpResponse refusal;
  refusal.status = 503;
  refusal.headers["Content-Type"] = "application/json";
  refusal.body = "{\"ok\":false,\"error\":\"NOT_READY\"}";
  if (!opened_) return refusal;
  try {
    return server_->Handle(request, Now(), continuation);
  } catch (...) {
    refusal.status = 500;
    refusal.body = "{\"ok\":false,\"error\":\"INTERNAL\"}";
    return refusal;
  }
}

// The devices that can still write, in the order they joined: the founding record or a member.add, less the ones a member.revoke named. The one rule both a Hub and a joined computer
// read the chain by (the sidebar's "On your other computers" counts the active founder and ordinary members, not a Recovery Kit's key, and never a revoked device).
Json ActiveMembers(const std::vector<Json>& chain_records) {
  std::vector<std::pair<std::string, std::string>> members;
  for (const Json& r : chain_records) {
    const std::string type = StrOf(r, "type"), device = StrOf(r, "device");
    if (type == "vault.create") {
      members.emplace_back(device, "founder");
    } else if (type == "member.add") {
      members.emplace_back(device, StrOf(r, "role"));
    } else if (type == "member.revoke") {
      members.erase(std::remove_if(members.begin(), members.end(), [&](const auto& m) { return m.first == device; }), members.end());
    }
  }
  Json list = Json::MakeArray();
  for (const auto& m : members) {
    Json item = Json::MakeObject();
    item.Set("device", m.first);
    item.Set("role", m.second);
    list.Push(std::move(item));
  }
  return list;
}

Json DesktopHub::Members() const { return ActiveMembers(core_->chain_records()); }
Json DesktopHub::MembersOf(const std::vector<Json>& records) { return ActiveMembers(records); }

// docs/plans/v0.2/entry-sync.md 1.4, on the Hub's own computer: the Hub is in this process, so being level with it takes the place of the pull. Nothing is sent before
// the look: what waits is QUEUE_BUSY, whether or not the Hub would take it.
Json DesktopHub::MakeEntry(const Json& args, const std::function<bool()>& still_wanted) {
  EntryOrder order;
  if (const std::string refused = ReadEntryOrder(args, &order); !refused.empty()) return Failure(refused);
  if (order.vault != core_->vault()) return Failure("WRONG_VAULT", "the command was planned for another vault");
  const auto complete = [](const Json& synced) {
    const Json* all = synced.Get("complete");
    return IsOk(synced) && all && all->is_bool() && all->as_bool();
  };
  const Json level = server_->Pull(Now());
  const Json* caught_up = level.Get("caughtUp");
  if (!IsOk(level) || !caught_up || !caught_up->as_bool()) return Failure("NOT_CONNECTED", StrOf(level, "error"));
  if (still_wanted && !still_wanted()) return Failure(kEntryNotWanted, "the caller gave this command up");
  Json made = MakeEntryCommand(order, core_.get(), &entry_rows_);
  if (!IsOk(made)) return made;
  // It is durable from here on, so whatever becomes of the sync, the answer says that it was made.
  entry_rows_.HoldTo(StrOf(made, "commandId"), still_wanted);  // the sync pulls once more before the Hub takes it
  bool confirmed = false;
  try {
    confirmed = complete(server_->Sync(Now()));
  } catch (...) {
    confirmed = false;
  }
  entry_rows_.Release();
  if (const std::string why = entry_rows_.WhyTakenBack(StrOf(made, "commandId")); !why.empty()) return Failure(why, "the command was taken back before the Hub had it");
  made.Set("state", confirmed ? "confirmed" : "waiting");
  return made;
}

Json DesktopHub::Call(const std::string& action, const Json& raw_args) { return CallWhile(action, raw_args, nullptr); }

Json DesktopHub::CallWhile(const std::string& action, const Json& raw_args, const std::function<bool()>& still_wanted) {
  if (!opened_) return Failure("NOT_READY");
  const Json args = ArgsOf(raw_args);
  try {
    if (action == "sweepFiles") return SweepFiles(*core_, *server_, *hub_, config_.blobs, config_.device_store, Now());  // (it refuses while any move is under way, frozen or not)
    // While a move has frozen the Hub (SPEC 8.9) nothing that adds a device, removes one, makes a Recovery Kit or writes the journal from this computer is done: the new Hub is
    // seeded from the checkpoint made at the freeze and would not have it.
    const bool writes_vault = action == "pairingCode" || action == "approve" || action == "revoke" || action == "recoveryKit" || action == "command" || action == "entryCommand" || action == "purge" || action == "compact";
    if (hub_->hub().frozen() && writes_vault) return Failure("MOVING", "the Hub is being moved to another computer");
    // The same while the vault moves to Crescent Cloud, and after it has moved: HUB_MOVED or MOVE_IN_PROGRESS.
    if (const std::string fence = hub_->hub().HostingFence(); !fence.empty() && writes_vault) return Failure(fence, "the vault is moving to or from Crescent Cloud");
    if (action == "moveStatus") {
      Json r = Success();
      const std::optional<Json> move = hub_->hub().LiveMove(Now());
      r.Set("move", move ? *move : Json());
      r.Set("frozen", hub_->hub().frozen());
      r.Set("head", hub_->hub().head());
      r.Set("compactedThrough", hub_->hub().compacted_through());  // (where the last compaction got to: the host keeps its schedule from it across a restart)
      // What the host's half of the rules between the two kinds of move needs (SPEC 8.9). A record that is signed and kept may already have been offered, whatever
      // the host's own notes say: only the account service ends such a move.
      const Json* record = move ? move->Get("record") : nullptr;
      r.Set("offerMayHaveBeenSent", record && record->is_object());  // (an offered or moved row always keeps its record)
      r.Set("hostedHistory", hub_->hub().HostedHistory());
      r.Set("hosting", hub_->hub().HostingFence());
      return r;
    }
    // Moving the whole Hub to Crescent Cloud, this computer the source (hub_server.h).
    if (action == "hostingStatus") return hub_->hub().HostingStatus();
    if (action == "hostingUploadCopy") return hub_->hub().HostingCopy();
    if (action.rfind("hosting", 0) == 0) {
      const std::string key = StrOf(args, "destination");
      if (key.empty()) return Failure("BAD_ARGS", "destination is required");
      const Bytes destination = DecodeBase64(key, 65, 65);
      const Json* intent = args.Get("intent");
      const Json* receipt = args.Get("receipt");
      const Json* refusal = args.Get("refusal");
      if (action == "hostingUploadIntent") return server_->HostingUploadIntent(StrOf(args, "moveId"), destination, Now());
      if (action == "hostingFreeze") return intent ? server_->HostingFreeze(*intent, destination, Now()) : Failure("BAD_ARGS", "intent is required");
      if (action == "hostingComplete") return receipt ? server_->HostingComplete(*receipt, destination) : Failure("BAD_ARGS", "receipt is required");
      if (action == "hostingAbort") return refusal ? server_->HostingAbort(*refusal, destination) : Failure("BAD_ARGS", "refusal is required");
    }
    if (action == "moveFreeze") return server_->MoveFreeze(Now());
    if (action == "moveOffered" || action == "moveAbort" || action == "moveDone") {
      const std::optional<Json> move = hub_->hub().move();
      if (!move || StrOf(*move, "moveId") != StrOf(args, "moveId")) return Failure("NO_SUCH_MOVE", "no such move");
      const std::string state = StrOf(*move, "state");
      if (action == "moveAbort") {
        if (state == "moved") return Failure("MOVED", "the Hub was handed over");
        const Json cleared = hub_->ClearMove();
        if (!IsOk(cleared)) return cleared;
        return Success();
      }
      const Json* record = move->Get("record");
      if (!record || !record->is_object()) return Failure("NOT_READY", "the move has no record yet");
      if (action == "moveOffered") {
        if (state != "frozen" && state != "offered") return Failure("NOT_READY", "the Hub is not frozen for this move");
        Json next = *move;
        next.Set("state", "offered");
        if (const Json* host = args.Get("host")) next.Set("host", *host);
        const Json stored = hub_->SetMove(next);
        return IsOk(stored) ? Success() : stored;
      }
      // moveDone: the account service says the other computer is the Hub. The record joins the ones this Hub keeps and the move stays, frozen for good.
      if (state != "offered" && state != "moved") return Failure("NOT_READY", "the move was not offered");
      if (state == "offered") {
        const Json added = hub_->AddMove(*record);
        if (!IsOk(added)) return added;
        Json next = *move;
        next.Set("state", "moved");
        const Json stored = hub_->SetMove(next);
        if (!IsOk(stored)) return stored;
      }
      return Success();
    }
    if (action == "status") {
      Json r = Success();
      r.Set("device", core_->device_id());
      r.Set("vault", core_->vault());
      r.Set("core", core_->Status());
      r.Set("pendingMembership", core_->PendingMembership());
      r.Set("members", Members());
      return r;
    }
    if (action == "pairingCode") {
      const Json* routes = args.Get("routes");
      if (!routes || !routes->is_array()) return Failure("BAD_ARGS", "routes is required");
      return server_->NewPairingCode(*routes, Now());
    }
    if (action == "cancelPairing") return core_->PairingCancel();
    if (action == "approve" || action == "deny") {
      const std::string id = StrOf(args, "pairingId");
      if (id.empty()) return Failure("BAD_ARGS", "pairingId is required");
      return action == "approve" ? server_->Approve(id, Now()) : server_->Deny(id, Now());
    }
    if (action == "revoke") {
      const std::string prefix = StrOf(args, "device");
      if (prefix.empty()) return Failure("BAD_ARGS", "device is required");
      std::vector<std::string> matches;
      const Json members = Members();  // kept in a variable: a range-for over a temporary's member would read freed memory
      for (const Json& m : members.items()) {
        const std::string device = StrOf(m, "device");
        if (device.rfind(prefix, 0) == 0 && device != core_->device_id()) matches.push_back(device);
      }
      if (matches.empty()) return Failure("NO_SUCH_DEVICE", "no other active device starts with that");
      if (matches.size() > 1) return Failure("AMBIGUOUS_DEVICE", "more than one device starts with that: give more of the id");
      return server_->Revoke(matches[0], Now());
    }
    if (action == "command") {
      const Json* command = args.Get("command");
      if (!command || !command->is_object()) return Failure("BAD_ARGS", "command is required");
      // A caller that planned its command from one vault's records says so; a command for another vault is never queued here.
      if (const Json* vault = args.Get("vault")) {
        if (!vault->is_string()) return Failure("BAD_ARGS", "vault must be a string");
        if (vault->as_string() != core_->vault()) return Failure("WRONG_VAULT", "the command was planned for another vault");
      }
      const Json* ops = command->Get("ops");
      if (ops && TouchesEntryRows(*ops)) return Failure("UNSAFE_OP", "an entry row is written with entryCommand");
      if (ops && ops->is_array() && args.Get("seen")) {
        const Replica* replica = core_->replica();
        if (!replica) return Failure("NOT_READY");
        const std::string guard = DevGuardRefusal(args, *ops, core_->device_id(), replica->confirmed(), replica->pending());
        if (guard == "BAD_ARGS") return Failure("BAD_ARGS", "seen is not a row");
        if (!guard.empty()) return Failure(guard, "the computer record changed");
      }
      // A condition of the one who asks, on this computer only: it is no part of the command, and the journal and its readers never see it. What a phone sent is in the view
      // already, since the Hub applies it as it takes it.
      if (const Json* held = args.Get("foldersHold"); held && held->is_array() && core_->replica() && FolderHoldsMore(core_->replica()->View(), *command, *held))
        return Failure("CHANGED", "a folder holds more than when it was looked at");
      Json result = core_->Command(*command);
      if (IsOk(result)) {
        // The change is durable in the core's outbox whatever happens next, so the answer keeps its result (and the command id the core may have made) even if the sync
        // fails or throws; the sync delivers the change, and the next one does if this one cannot.
        try {
          const Json synced = server_->Sync(Now());
          if (!IsOk(synced)) result.Set("syncError", StrOf(synced, "error"));
        } catch (const ProtocolError& e) {
          result.Set("syncError", e.code());
        } catch (...) {
          result.Set("syncError", "INTERNAL");
        }
      }
      return result;
    }
    if (action == "tree") {
      const std::string parent = StrOf(args, "parent");
      if (!parent.empty()) return core_->ChildrenJson(parent);
      Json view = core_->ViewJson();
      // What the confirmed state shows of removals (removals.h): the host's apply round removes something only on this, never on its absence from the view alone.
      if (IsOk(view) && core_->replica()) view.Set("evidence", core_->RemovalEvidenceJson());
      return view;
    }
    if (action == "confirmedTree") return core_->ConfirmedViewJson();  // what the Hub has accepted, without this computer's own commands still waiting (publisher.h: RepairRemovals)
    if (action == "themeRecords") {
      // The records of the vault the caller planned for, or none.
      if (const Json* vault = args.Get("vault")) {
        if (!vault->is_string()) return Failure("BAD_ARGS", "vault must be a string");
        if (vault->as_string() != core_->vault()) return Failure("WRONG_VAULT", "the records asked for are of another vault");
      }
      const Json status = core_->Status();
      const Json* blocked = status.Get("blocked");
      const Json* bootstrap = status.Get("needsBootstrap");
      const Replica* replica = core_->replica();
      if (!replica || core_->vault().empty() || (blocked && !blocked->is_null()) || (bootstrap && bootstrap->as_bool())) return Failure("NOT_READY");
      return ThemeRecordsAnswer(replica->confirmed(), replica->pending());
    }
    if (action == "configRecords") {
      // The computer records (SPEC 6.14) of the vault the caller planned for, or none.
      if (const Json* vault = args.Get("vault")) {
        if (!vault->is_string()) return Failure("BAD_ARGS", "vault must be a string");
        if (vault->as_string() != core_->vault()) return Failure("WRONG_VAULT", "the records asked for are of another vault");
      }
      const Json status = core_->Status();
      const Json* blocked = status.Get("blocked");
      const Json* bootstrap = status.Get("needsBootstrap");
      const Replica* replica = core_->replica();
      if (!replica || core_->vault().empty() || (blocked && !blocked->is_null()) || (bootstrap && bootstrap->as_bool())) return Failure("NOT_READY");
      return DevRecordsAnswer(replica->confirmed(), replica->pending());
    }
    if (action == "entryRecords") {
      if (const Json* vault = args.Get("vault")) {
        if (!vault->is_string()) return Failure("BAD_ARGS", "vault must be a string");
        if (vault->as_string() != core_->vault()) return Failure("WRONG_VAULT", "the records asked for are of another vault");
      }
      const Json status = core_->Status();
      const Json* blocked = status.Get("blocked");
      const Json* bootstrap = status.Get("needsBootstrap");
      const Replica* replica = core_->replica();
      if (!replica || core_->vault().empty() || (blocked && !blocked->is_null()) || (bootstrap && bootstrap->as_bool())) return Failure("NOT_READY");
      return EntryRecordsAnswer(*crypto_, core_->vault(), *replica, entry_rows_);
    }
    if (action == "entryCommand") return MakeEntry(args, still_wanted);
    if (action == "iconRecords") {
      const Json status = core_->Status();
      const Json* blocked = status.Get("blocked");
      const Json* bootstrap = status.Get("needsBootstrap");
      const Replica* replica = core_->replica();
      if (!replica || core_->vault().empty() || (blocked && !blocked->is_null()) || (bootstrap && bootstrap->as_bool())) return Failure("NOT_READY");
      const Json* held = args.Get("held");
      return IconRecordsAnswer(*crypto_, replica->confirmed(), replica->pending(), held && held->is_bool() && held->as_bool());
    }
    if (action == "lookRecords") {
      const Json status = core_->Status();
      const Json* blocked = status.Get("blocked");
      const Json* bootstrap = status.Get("needsBootstrap");
      const Replica* replica = core_->replica();
      if (!replica || core_->vault().empty() || (blocked && !blocked->is_null()) || (bootstrap && bootstrap->as_bool())) return Failure("NOT_READY");
      return LookRecordsAnswer(replica->confirmed(), replica->pending());
    }
    if (action == "placedBy") {
      const Json* ids = args.Get("ids");
      if (!ids || !ids->is_array()) return Failure("BAD_ARGS", "ids is required");
      std::vector<std::string> list;
      for (const Json& item : ids->items()) {
        if (item.is_string() && list.size() < 500) list.push_back(item.as_string());
      }
      return core_->PlacedByJson(list);
    }
    if (action == "devices") {
      // The head is the Hub's, so the members are the Hub's too: the membership records it has journaled, which are of exactly that head. (This computer's replica reads them as it reads the
      // journal; after a failed write to its own store it can be behind: a phone that is a member of the Hub, with an open tab in the history, would be missing from a list of the replica's
      // under the Hub's newer head, and a purge trusting that list would take the phone's tab for a non-member's and purge it with its Space.)
      Json list = Json::MakeArray();
      const Json members = MembersOf(hub_->hub().records());  // kept in a variable: a range-for over a temporary's member would read freed memory
      for (const Json& m : members.items()) {
        const std::string device = StrOf(m, "device");
        const std::optional<Hub::MemberView> view = hub_->hub().MemberOf(device);
        if (!view || !view->active) continue;
        Json item = Json::MakeObject();
        item.Set("device", device);
        item.Set("role", view->role);
        item.Set("acked", hub_->hub().AckOf(device));
        item.Set("seen", hub_->hub().LastSeenOf(device));
        list.Push(std::move(item));
      }
      Json r = Success();
      r.Set("head", hub_->hub().head());
      r.Set("self", core_->device_id());
      r.Set("devices", std::move(list));
      return r;
    }
    if (action == "history" || action == "purge" || action == "compact") {
      const Json synced = server_->Sync(Now());
      const Json* complete = synced.Get("complete");
      if (!IsOk(synced) || !complete || !complete->is_bool() || !complete->as_bool()) return Failure("NOT_SYNCED");
      const Store store(config_.device_store);
      if (action == "history") {
        History history;
        const std::string error = ReadHistory(*core_, hub_.get(), store, Now(), &history);
        if (!error.empty()) return Failure(error);
        Json nodes = Json::MakeArray();
        for (const auto& [id, node] : history.state.nodes) {
          Json item = Json::MakeObject();
          item.Set("id", id);
          item.Set("type", node.type);
          item.Set("parent", node.parent);
          if (node.held) item.Set("held", StrOf(*node.held, "device"));  // an open tab (SPEC 6.10): only its device may write it
          nodes.Push(std::move(item));
        }
        Json r = Success();
        r.Set("head", history.cursor);
        r.Set("self", core_->device_id());
        r.Set("nodes", std::move(nodes));
        r.Set("origins", OriginsJson(history.origins));
        r.Set("files", FilesJson(history.files));
        r.Set("heldFiles", List(history.held_files));
        r.Set("keepFiles", history.keep_files);
        return r;
      }
      // A purge names its Profile; the host's own compaction schedule (no purge behind it) names none, and is told no `pending` (0).
      const std::string profile = StrOf(args, "profile");
      if (profile.empty() && action == "purge") return Failure("BAD_ARGS", "profile is required");
      if (action == "purge") {
        const Json* head = args.Get("head");
        const Json* commands = args.Get("commands");
        if (!head || !head->is_int() || !commands || !commands->is_array()) return Failure("BAD_ARGS", "head and commands are required");
        if (head->as_int() != hub_->hub().head()) return Failure("CHANGED", "the journal has moved on since it was looked at");
        // No file an open tab has ever named is deleted by a purge, whoever else names it and whether or not the tab is still open (SPEC 6.10): the set is read at this very head.
        std::set<std::string> files = SetOf(args.Get("files"));
        {
          History seen;
          const std::string error = ReadHistory(*core_, hub_.get(), store, Now(), &seen);
          if (!error.empty()) return Failure(error);
          for (auto it = files.begin(); it != files.end();) it = seen.held_files.count(*it) ? files.erase(it) : std::next(it);
          if (seen.keep_files) files.clear();  // a Hub made by a move deletes no file (see KeepsFiles); the purge removes its nodes as ever
        }
        if (!files.empty()) {  // noted before anything is purged: afterwards nothing says which they were
          std::map<std::string, Noted> noted = NotedFiles(store);
          Noted& of = noted[profile];
          of.files.insert(files.begin(), files.end());
          const std::set<std::string> nodes = SetOf(args.Get("nodes"));
          of.nodes.insert(nodes.begin(), nodes.end());
          Keep(store, "files", NotedJson(noted));
        }
        for (const Json& command : commands->items()) {
          const Json made = core_->Command(command);
          if (!IsOk(made)) return made;
        }
        const Json sent = server_->Sync(Now());
        const Json* all = sent.Get("complete");
        if (!IsOk(sent) || !all || !all->is_bool() || !all->as_bool()) return Failure("NOT_SYNCED");
        {
          // (what a phone sent meanwhile counts too; if that cannot be read, the noted files wait for the next look)
          History after;
          if (ReadHistory(*core_, hub_.get(), store, Now(), &after).empty()) DeleteNotedFiles(*core_, hub_.get(), store, Now(), after.held_files);
        }
        Json r = Success();
        r.Set("head", hub_->hub().head());
        return r;
      }
      {
        // The files an open tab has named are looked at afresh first: if that cannot be read, the noted files wait.
        History seen;
        if (ReadHistory(*core_, hub_.get(), store, Now(), &seen).empty()) DeleteNotedFiles(*core_, hub_.get(), store, Now(), seen.held_files);
      }
      const Json* through = args.Get("through");
      if (!through || !through->is_int()) return Failure("BAD_ARGS", "through is required");
      // Nothing is written when there is nothing to gain: the journal is compacted that far already, or it cannot be yet (a device in use has still to read that far, SPEC 8.4) and the
      // Hub's snapshot holds nothing from before.
      const int64_t compacted_already = hub_->hub().compacted_through();
      bool behind = false;
      const Json members = Members();  // kept in a variable: a range-for over a temporary's member would read freed memory
      for (const Json& m : members.items()) {
        const std::string device = StrOf(m, "device");
        const std::optional<Hub::MemberView> view = hub_->hub().MemberOf(device);
        behind = behind || (view && view->active && view->role == "member" && Now() - hub_->hub().LastSeenOf(device) <= kStaleDays * 24 * 60 * 60 * 1000 && hub_->hub().AckOf(device) < through->as_int());
      }
      if (compacted_already >= through->as_int() || (behind && hub_->hub().SnapshotUpTo() >= through->as_int())) return CompactAnswer(store, profile, compacted_already);
      // A snapshot of the state now (it holds nothing that has been purged), in the place of the Hub's older one.
      const Json made = core_->Snapshot();
      if (!IsOk(made)) return made;
      Json put = Json::MakeArray();
      put.Push(*made.Get("snapshot"));
      const Json stored = hub_->Call("putSnapshot", put, Now());
      if (!IsOk(stored)) return stored;
      // What only the journal tells is kept before the journal goes.
      History history;
      const std::string error = ReadHistory(*core_, hub_.get(), store, Now(), &history);
      if (!error.empty()) return Failure(error);
      if (history.cursor != core_->cursor()) return Failure("NOT_SYNCED");
      // What a node the tree no longer has once named is of no use: a purge asks only for nodes that are there (what it noted to delete is kept apart).
      for (auto it = history.files.begin(); it != history.files.end();) it = history.state.nodes.count(it->first) ? std::next(it) : history.files.erase(it);
      Json base = Json::MakeObject();
      base.Set("upTo", history.cursor);
      base.Set("snapshot", *made.Get("snapshot"));
      base.Set("origins", OriginsJson(history.origins));
      base.Set("files", FilesJson(history.files));
      base.Set("held", List(history.held_files));
      base.Set("keepFiles", history.keep_files);
      Keep(store, "base", base);
      const Json compacted = hub_->Call("compact", Json::MakeArray(), Now());
      if (!IsOk(compacted)) return compacted;
      return CompactAnswer(store, profile, IntOf(compacted, "compactedThrough"));
    }
    if (action == "bonjour") {
      // The TXT record of the Hub's Bonjour advertisement (SPEC 10.4): versions, a hint only a paired device can check, and the Hub's device id; never the vault id.
      Json r = Success();
      r.Set("txt", BonjourTxt(*crypto_, core_->vault(), core_->device_id()));
      return r;
    }
    if (action == "confirmKit") return core_->ConfirmKitSaved();
    if (action == "recoveryKit") return server_->CreateRecoveryKit(Now());
    if (action == "checkpoint") return server_->Checkpoint(Now());
    if (action == "sync") return server_->Sync(Now());
    return Failure("UNKNOWN_ACTION", action);
  } catch (const ProtocolError& e) {
    return Failure(e.code(), e.what());
  } catch (const std::exception& e) {
    return Failure("INTERNAL", e.what());
  } catch (...) {
    return Failure("INTERNAL");
  }
}

std::string DesktopHub::CallText(const std::string& action, const std::string& args_json) { return CallTextWhile(action, args_json, nullptr); }

std::string DesktopHub::CallTextWhile(const std::string& action, const std::string& args_json, const std::function<bool()>& still_wanted) {
  Json args;
  try {
    ParseOptions options;
    options.strict_keys = false;
    options.max_depth = 64;
    args = args_json.empty() ? Json::MakeObject() : ParseJson(args_json, options);
  } catch (const ProtocolError&) {
    return CanonicalJson(Failure("BAD_ARGS", "the arguments are not JSON"));
  } catch (...) {
    return CanonicalJson(Failure("BAD_ARGS", "the arguments are not JSON"));
  }
  if (!args.is_object()) return CanonicalJson(Failure("BAD_ARGS", "the arguments are not an object"));
  try {
    return CanonicalJson(CallWhile(action, args, still_wanted));
  } catch (...) {
    return CanonicalJson(Failure("INTERNAL"));
  }
}

HubServerEvents DesktopHub::TextEvents(std::function<void(const std::string& kind, const std::string& json)> sink, std::function<void(const std::string& line)> log,
                                       std::function<std::string(const std::string& device)> label) {
  HubServerEvents events;
  events.move_changed = [sink](const Json& move) {
    try { if (sink) sink("move", CanonicalJson(move)); } catch (...) {}
  };
  if (label) {
    events.device_label = [label](const std::string& device) -> Json {
      try {
        const std::string text = label(device);
        return text.empty() ? Json() : ParseJson(text);
      } catch (...) { return Json(); }
    };
  }
  events.pairing_request = [sink](const Json& info) {
    try { if (sink) sink("pairing", CanonicalJson(info)); } catch (...) {}
  };
  events.state_changed = [sink](const std::vector<std::string>& changed, const Json& conflicts) {
    try {
      Json body = Json::MakeObject();
      Json ids = Json::MakeArray();
      for (const std::string& id : changed) ids.Push(id);
      body.Set("changed", std::move(ids));
      body.Set("conflicts", conflicts);
      if (sink) sink("changed", CanonicalJson(body));
    } catch (...) {}
  };
  events.log = [log](const std::string& line) {
    try { if (log) log(line); } catch (...) {}
  };
  return events;
}

}  // namespace crescent::sync
