// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/archive_request.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "native/core/sync/apply.h"
#include "native/core/sync/bytes.h"

namespace crescent::sync {

namespace {

constexpr int64_t kTimeEnd = 4102444800000LL;  // 2100
constexpr std::string_view kRefused = "refused:";

std::string Str(const Json& object, const char* name) {
  const Json* value = object.is_object() ? object.Get(name) : nullptr;
  return value && value->is_string() ? value->as_string() : std::string();
}
int64_t Int(const Json& object, const char* name) {
  const Json* value = object.is_object() ? object.Get(name) : nullptr;
  return value && value->is_int() ? value->as_int() : 0;
}
bool Flag(const Json& object, const char* name) {
  const Json* value = object.is_object() ? object.Get(name) : nullptr;
  return value && value->is_bool() && value->as_bool();
}

bool IsTime(int64_t at) { return at > 0 && at < kTimeEnd; }
bool IsIdText(std::string_view id) {
  return !id.empty() && id.size() <= 128 && std::all_of(id.begin(), id.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-';
  });
}
bool IsHex(std::string_view text, size_t digits) {
  return text.size() == digits && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
bool IsAnswer(std::string_view answer) {
  if (answer == "done") return true;
  if (!answer.starts_with(kRefused)) return false;
  const std::string_view why = answer.substr(kRefused.size());
  return !why.empty() && why.size() <= 16 && std::all_of(why.begin(), why.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}
bool KnownAnswer(std::string_view answer) {
  if (answer == "done") return true;
  for (const std::string_view why : {"gone", "moved", "pinned", "split", "twice", "unsaved", "busy", "loaded", "used", "kept"}) {
    if (answer.substr(kRefused.size()) == why) return true;
  }
  return false;
}

std::string HashOf(const Crypto& crypto, std::string_view text) {
  try {
    return Hex(crypto.Sha256(ToBytes(std::string(text))));
  } catch (...) {
    return std::string();
  }
}

// The device of a `closetab.can.<device>` key, "" for another key.
std::string CanDevice(std::string_view key) {
  constexpr std::string_view prefix = kArchiveCanPrefix;
  if (!key.starts_with(prefix) || key.size() > 64) return std::string();
  const std::string_view device = key.substr(prefix.size());
  return IsIdText(device) ? std::string(device) : std::string();
}

Json ValueOf(const ArchiveRequest& request, int64_t answered_at) {
  Json value = Json::MakeObject();
  value.Set("v", 1);
  value.Set("tab", request.tab);
  value.Set("holder", request.holder);
  value.Set("url_hash", request.url_hash);
  value.Set("asked_by", request.asked_by);
  value.Set("at", request.at);
  if (!request.answer.empty()) {
    value.Set("answer", request.answer);
    value.Set("answered_at", answered_at);
  }
  return value;
}

std::string CommandArgs(Json ops, const std::string& id = std::string()) {
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", kArchiveRequestActor);
  Json command = Json::MakeObject();
  if (!id.empty()) command.Set("id", id);
  command.Set("actor", std::move(actor));
  command.Set("ops", std::move(ops));
  Json args = Json::MakeObject();
  args.Set("command", std::move(command));
  return CanonicalJson(args);
}
Json PutOp(const std::string& key, Json value) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.put");
  op.Set("collection", "settings");
  op.Set("key", key);
  op.Set("scope", "all");
  op.Set("value", std::move(value));
  return op;
}

Json DeleteOp(const std::string& key) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.delete");
  op.Set("collection", "settings");
  op.Set("key", key);
  return op;
}
// The id of the command that makes a request.
std::string AskId(const ArchiveRequest& request) { return "archive-" + request.key.substr(sizeof(kArchiveRequestPrefix) - 1); }

// Where the tab `id` is in the state: nothing when there is no such node.
std::optional<ArchiveRow> RowOfTab(const State& state, const std::string& id) {
  const auto node = state.nodes.find(id);
  if (node == state.nodes.end()) return std::nullopt;
  if (node->second.type != "tab" || !node->second.parent.starts_with("today:") || !node->second.held) return ArchiveRow();
  const auto space = state.nodes.find(node->second.parent.substr(6));
  if (space == state.nodes.end() || space->second.type != "space") return ArchiveRow();
  return ArchiveRow{space->second.parent, Str(*node->second.held, "device")};
}

bool ByAge(const ArchiveRequest& a, const ArchiveRequest& b) { return a.at != b.at ? a.at < b.at : a.key < b.key; }

// Whether both computers of a request are in the vault. One that was removed is back as another device: nothing will ever be done for the one it was, whose rows may still be there.
bool BothHere(const ArchiveRecords& records, const ArchiveRequest& request) {
  const auto here = [&](const std::string& device) { return device == records.self || records.members.contains(device); };
  return here(request.asked_by) && here(request.holder);
}

// Whether this computer took the request back, or has its answer already.
bool Settled(const ArchiveMemory& memory, const std::string& key) {
  const auto asked = memory.asked.find(key);
  return asked != memory.asked.end() && (asked->second.undone || !asked->second.request.answer.empty());
}

}  // namespace

std::string ArchiveUrlHash(const Crypto& crypto, std::string_view url) { return HashOf(crypto, url); }

std::string ArchiveRequestKey(const Crypto& crypto, const ArchiveRequest& request) {
  const std::string hash = HashOf(crypto, request.tab + "\n" + request.holder + "\n" + request.url_hash + "\n" + request.asked_by + "\n" + std::to_string(request.at));
  return hash.empty() ? hash : kArchiveRequestPrefix + hash.substr(0, 32);
}

ArchiveRequest MakeArchiveRequest(const Crypto& crypto, const std::string& tab, const std::string& holder, const std::string& url, const std::string& asked_by, int64_t at) {
  ArchiveRequest request;
  request.tab = tab;
  request.holder = holder;
  request.url_hash = ArchiveUrlHash(crypto, url);
  request.asked_by = asked_by;
  request.at = at;
  request.key = ArchiveRequestKey(crypto, request);
  return request;
}

bool IsArchiveRequestKey(std::string_view key) {
  constexpr std::string_view prefix = kArchiveRequestPrefix;
  return key.starts_with(prefix) && IsHex(key.substr(prefix.size()), 32);
}
std::string ArchiveCanKey(std::string_view device) { return kArchiveCanPrefix + std::string(device); }

ArchiveRead ReadArchiveRequest(const Crypto& crypto, const std::string& key, const Json& value, ArchiveRequest* out) {
  const Json* version = value.is_object() ? value.Get("v") : nullptr;
  if (!version || !version->is_int()) return ArchiveRead::kBroken;
  if (version->as_int() != 1) return ArchiveRead::kNewer;
  const bool answered = value.Has("answer");
  ArchiveRequest read{key, Str(value, "tab"), Str(value, "holder"), Str(value, "url_hash"), Str(value, "asked_by"), Int(value, "at"), Str(value, "answer")};
  // Exactly the members of its form: every one of them is there (checked by its value), and no other.
  if (value.members().size() != (answered ? 8u : 6u)) return ArchiveRead::kBroken;
  if (!IsIdText(read.tab) || !IsIdText(read.holder) || !IsIdText(read.asked_by) || read.holder == read.asked_by || !IsHex(read.url_hash, 64) || !IsTime(read.at)) return ArchiveRead::kBroken;
  if (answered && (!IsAnswer(read.answer) || !IsTime(Int(value, "answered_at")))) return ArchiveRead::kBroken;
  if (!IsArchiveRequestKey(key) || ArchiveRequestKey(crypto, read) != key) return ArchiveRead::kBroken;
  if (answered && !KnownAnswer(read.answer)) read.answer = "refused:kept";
  *out = std::move(read);
  return answered ? ArchiveRead::kAnswered : ArchiveRead::kOpen;
}

int64_t ReadArchiveCan(const Json& value) {
  if (!value.is_object() || value.members().size() != 2 || Int(value, "v") != 1) return 0;
  const int64_t at = Int(value, "at");
  return IsTime(at) ? at : 0;
}

bool ArchiveRequestInDate(int64_t at, int64_t now) { return at > now - kArchiveRequestAgeMs && at <= now + kArchiveSkewMs; }
bool ArchiveMayBeAsked(int64_t can_at, int64_t now) { return can_at > 0 && can_at > now - kArchiveSilentMs && can_at <= now + kArchiveSkewMs; }

Json ArchiveRecordsAnswer(const State& confirmed, const std::vector<Replica::Pending>& waiting, const std::string& vault, const std::string& self, Json members) {
  Json records = Json::MakeObject(), tabs = Json::MakeArray(), names = Json::MakeObject();
  if (const auto settings = confirmed.collections.find("settings"); settings != confirmed.collections.end()) {
    for (auto row = settings->second.lower_bound(kArchiveRequestPrefix); row != settings->second.end() && row->first.starts_with(kArchiveRequestPrefix); ++row) {
      records.Set(row->first, row->second.value);
      const std::string tab = IsArchiveRequestKey(row->first) ? Str(row->second.value, "tab") : std::string();
      if (const std::optional<ArchiveRow> row_of_tab = IsIdText(tab) ? RowOfTab(confirmed, tab) : std::nullopt) {
        Json one = Json::MakeArray();  // (a node id can be longer than a member name may be, SPEC 2.1)
        one.Push(tab);
        one.Push(row_of_tab->profile);
        one.Push(row_of_tab->holder);
        tabs.Push(std::move(one));
      }
    }
  }
  if (const auto devices = confirmed.collections.find("devices"); devices != confirmed.collections.end()) {
    for (const auto& [device, row] : devices->second) names.Set(device, Str(row.value, "name"));
  }
  std::map<std::string, bool> queued;  // key -> whether its last op is a delete
  for (const Replica::Pending& pending : waiting) {
    const Json* ops = pending.command.Get("ops");
    if (!ops || !ops->is_array()) continue;
    for (const Json& op : ops->items()) {
      if (Str(op, "collection") == "settings" && Str(op, "key").starts_with(kArchiveRequestPrefix)) queued[Str(op, "key")] = Str(op, "op") == "collection.delete";
    }
  }
  Json keys = Json::MakeArray(), deleting = Json::MakeArray();
  for (const auto& [key, deleted] : queued) {
    keys.Push(key);
    if (deleted) deleting.Push(key);
  }
  Json answer = Json::MakeObject();
  answer.Set("ok", true);
  answer.Set("vault", vault);
  answer.Set("device", self);
  answer.Set("members", std::move(members));
  answer.Set("records", std::move(records));
  answer.Set("queued", std::move(keys));
  answer.Set("deleting", std::move(deleting));
  answer.Set("tabs", std::move(tabs));
  answer.Set("names", std::move(names));
  return answer;
}

bool ArchiveOpsAllowed(const Crypto& crypto, const Json& ops, const std::string& self) {
  if (!ops.is_array() || ops.items().empty() || ops.items().size() > kMaxArchiveCommandOps || !IsIdText(self)) return false;
  for (const Json& op : ops.items()) {
    const std::string name = Str(op, "op"), key = Str(op, "key"), can = CanDevice(key);
    if (Str(op, "collection") != "settings" || (!IsArchiveRequestKey(key) && can.empty())) return false;
    if (name == "collection.delete") {
      if (op.members().size() != 3) return false;
      continue;
    }
    const Json* value = op.Get("value");
    if (name != "collection.put" || op.members().size() != 5 || Str(op, "scope") != "all" || !value || !value->is_object()) return false;
    if (!can.empty()) {
      if (can != self || ReadArchiveCan(*value) == 0) return false;
      continue;
    }
    ArchiveRequest request;
    const ArchiveRead read = ReadArchiveRequest(crypto, key, *value, &request);
    if (!(read == ArchiveRead::kOpen && request.asked_by == self) && !(read == ArchiveRead::kAnswered && request.holder == self)) return false;
  }
  return true;
}

bool ReadArchiveRecords(const Crypto& crypto, const std::string& answer, ArchiveRecords* out) {
  try {
    ArchiveRecords read;
    const std::optional<std::set<std::string>> members = OtherWritersOfStatus(answer, &read.self);
    if (!members || read.self.empty()) return false;
    read.members = *members;
    const Json parsed = ParseJson(answer);
    read.vault = Str(parsed, "vault");
    const Json* records = parsed.Get("records");
    const Json* queued = parsed.Get("queued");
    const Json* deleting = parsed.Get("deleting");
    const Json* tabs = parsed.Get("tabs");
    const Json* names = parsed.Get("names");
    if (!records || !records->is_object() || !queued || !queued->is_array() || !deleting || !deleting->is_array() || !tabs || !tabs->is_array() || !names || !names->is_object()) return false;
    for (const auto& [key, value] : records->members()) {
      if (IsArchiveRequestKey(key)) {
        ArchiveRequest request;
        const ArchiveRead kind = ReadArchiveRequest(crypto, key, value, &request);
        if (kind == ArchiveRead::kOpen || kind == ArchiveRead::kAnswered) read.requests[key] = std::move(request);
        else if (kind == ArchiveRead::kBroken) read.broken.insert(key);
      } else if (const std::string device = CanDevice(key); !device.empty()) {
        const Json* version = value.is_object() ? value.Get("v") : nullptr;
        if (const int64_t at = ReadArchiveCan(value)) read.can[device] = at;
        else if (!version || !version->is_int() || version->as_int() == 1) read.broken.insert(key);
      }
    }
    for (const Json& key : queued->items()) {
      if (key.is_string()) read.queued.insert(key.as_string());
    }
    for (const Json& key : deleting->items()) {
      if (key.is_string()) read.deleting.insert(key.as_string());
    }
    for (const Json& one : tabs->items()) {
      const auto text = [&](size_t at) { return one.items()[at].is_string() ? one.items()[at].as_string() : std::string(); };
      if (one.is_array() && one.items().size() == 3 && !text(0).empty()) read.tabs[text(0)] = {text(1), text(2)};
    }
    for (const auto& [device, name] : names->members()) {
      if (name.is_string() && !name.as_string().empty()) read.names[device] = name.as_string();
    }
    *out = std::move(read);
    return true;
  } catch (...) {
    return false;
  }
}

std::string ArchiveHolderStep(const Crypto& crypto, const ArchiveRequest& request, const ArchiveRecords& records, int64_t now, bool handled, bool fresh, const ArchiveTab& tab, const ArchiveRules& rules) {
  if (!request.answer.empty() || request.holder != records.self) return std::string();
  if (rules.member && !records.members.contains(request.asked_by)) return std::string();
  if (rules.handled && handled) return std::string();
  if (rules.age && !ArchiveRequestInDate(request.at, now)) return std::string();
  if ((rules.fresh && !fresh) || (rules.ready && !tab.ready)) return "wait";
  if (tab.count == 0) return "refused:gone";
  if (rules.one && tab.count > 1) return "refused:twice";
  if (rules.pin && tab.pinned) return "refused:pinned";
  if (rules.split && tab.split) return "refused:split";
  if (rules.pin && !tab.today) return "refused:kept";
  if (const std::string hash = ArchiveUrlHash(crypto, tab.url); rules.address && (hash.empty() || hash != request.url_hash)) return "refused:moved";
  if (rules.lose && !tab.lose.empty()) return "refused:" + tab.lose;
  // `at` is the other computer's clock: what may have been after it by this one's counts as after it, and a request from further ahead than two clocks can be says nothing.
  if ((rules.used && tab.used_lately) || (rules.since && (tab.used_at > request.at - kArchiveClockMs || request.at > now + kArchiveClockMs))) return "refused:used";
  return tab.archivable ? "archive" : "refused:kept";
}

std::string WriteArchiveMemory(const ArchiveMemory& memory) {
  try {
    if (memory.damaged) return "damaged";  // (stays one until it has been dealt with)
    if (memory.handled.empty() && memory.asked.empty() && memory.broken.empty() && memory.missing.empty()) return std::string();
    Json handled = Json::MakeArray(), asked = Json::MakeArray(), broken = Json::MakeObject(), missing = Json::MakeObject();
    for (const auto& [key, seen] : memory.broken) broken.Set(key, seen);
    for (const auto& [key, since] : memory.missing) missing.Set(key, since);
    for (const auto& [key, one] : memory.handled) {
      Json item = Json::MakeObject();
      item.Set("request", ValueOf(one.request, 0));
      item.Set("began", one.began);
      item.Set("sent", one.sent);
      handled.Push(std::move(item));
    }
    for (const auto& [key, one] : memory.asked) {
      Json item = Json::MakeObject();
      item.Set("request", ValueOf(one.request, 0));
      item.Set("title", one.title);
      item.Set("url", one.url);
      item.Set("name", one.name);
      item.Set("folder", one.folder);
      item.Set("space", one.space);
      item.Set("undone", one.undone);
      item.Set("sent", one.sent);
      asked.Push(std::move(item));
    }
    Json out = Json::MakeObject();
    out.Set("v", 1);
    out.Set("handled", std::move(handled));
    out.Set("asked", std::move(asked));
    out.Set("broken", std::move(broken));
    out.Set("missing", std::move(missing));
    return CanonicalJson(out);
  } catch (...) {
    return "damaged";
  }
}

ArchiveMemory ReadArchiveMemory(const Crypto& crypto, const std::string& text) {
  ArchiveMemory memory;
  if (text.empty()) return memory;
  ArchiveMemory damaged;
  damaged.damaged = true;
  try {
    const Json parsed = ParseJson(text);
    const Json* handled = parsed.Get("handled");
    const Json* asked = parsed.Get("asked");
    if (Int(parsed, "v") != 1 || !handled || !handled->is_array() || !asked || !asked->is_array()) return damaged;
    const auto request_of = [&](const Json& item, ArchiveRequest* out) {
      const Json* value = item.is_object() ? item.Get("request") : nullptr;
      if (!value) return false;
      *out = {std::string(), Str(*value, "tab"), Str(*value, "holder"), Str(*value, "url_hash"), Str(*value, "asked_by"), Int(*value, "at"), Str(*value, "answer")};
      out->key = ArchiveRequestKey(crypto, *out);
      return IsIdText(out->tab) && IsIdText(out->holder) && IsHex(out->url_hash, 64) && IsIdText(out->asked_by) && IsTime(out->at) && (out->answer.empty() || IsAnswer(out->answer)) && !out->key.empty();
    };
    for (const Json& item : handled->items()) {
      ArchiveHandled one;
      if (!request_of(item, &one.request)) return damaged;
      one.began = Int(item, "began");
      one.sent = Flag(item, "sent");
      memory.handled[one.request.key] = std::move(one);
    }
    for (const Json& item : asked->items()) {
      ArchiveAsked one;
      if (!request_of(item, &one.request)) return damaged;
      one.title = Str(item, "title");
      one.url = Str(item, "url");
      one.name = Str(item, "name");
      one.folder = Str(item, "folder");
      one.space = Str(item, "space");
      one.undone = Flag(item, "undone");
      one.sent = Flag(item, "sent");
      memory.asked[one.request.key] = std::move(one);
    }
    for (const auto& [name, times] : {std::pair("broken", &memory.broken), std::pair("missing", &memory.missing)}) {
      const Json* kept = parsed.Get(name);
      if (!kept || !kept->is_object()) continue;
      for (const auto& [key, at] : kept->members()) {
        if (at.is_int()) (*times)[key] = at.as_int();
      }
    }
    return memory;
  } catch (...) {
    return damaged;
  }
}

ArchiveMemory PruneArchiveMemory(ArchiveMemory memory, int64_t now) {
  const auto old = [&](const auto& entry) { return entry.second.request.at < now - kArchiveForgetMs || entry.second.request.at > now + kArchiveForgetMs; };
  std::erase_if(memory.handled, old);
  std::erase_if(memory.asked, old);
  std::erase_if(memory.missing, [&](const auto& entry) { return entry.second < now - kArchiveForgetMs || entry.second > now + kArchiveForgetMs; });
  std::erase_if(memory.broken, [&](const auto& entry) { return entry.second < now - kArchiveDeadMs - kArchiveForgetMs; });  // (PlanArchiveDead deletes the record first)
  return memory;
}

ArchiveHolderPlan PlanArchiveHolder(const ArchiveRecords& records, const ArchiveMemory& memory, int64_t now, const ArchiveRules& rules) {
  ArchiveHolderPlan plan;
  for (const auto& [key, request] : records.requests) {
    if (request.holder != records.self || records.queued.contains(key)) continue;
    // Left over: whoever asked has not cleaned it up.
    if (request.at < now - kArchiveForgetMs || request.at > now + kArchiveForgetMs) {
      plan.remove.push_back(key);
      continue;
    }
    if (!request.answer.empty()) continue;
    const auto handled = memory.handled.find(key);
    if (handled == memory.handled.end()) {
      if ((!rules.age || ArchiveRequestInDate(request.at, now)) && (!rules.member || records.members.contains(request.asked_by))) plan.look.push_back(request);
      continue;
    }
    if (handled->second.request.answer.empty()) continue;
    if (!rules.handled) plan.look.push_back(request);
    // The vault still shows it open: the answer got lost, or the request was written again.
    else if (handled->second.sent) plan.answer.push_back(handled->second.request);
  }
  std::sort(plan.look.begin(), plan.look.end(), ByAge);
  // One request at a time for a tab, the oldest first, and none while the tab is being closed for another: it is closed once, and told once.
  std::set<std::string> taken;
  for (const auto& [key, handled] : memory.handled) {
    if (handled.request.answer.empty()) taken.insert(handled.request.tab);
  }
  std::erase_if(plan.look, [&](const ArchiveRequest& request) { return !taken.insert(request.tab).second; });
  if (plan.look.size() > kMaxOpenArchiveRequests) plan.look.resize(kMaxOpenArchiveRequests);
  for (const auto& [key, handled] : memory.handled) {
    if (handled.request.at < now - kArchiveForgetMs || handled.request.at > now + kArchiveForgetMs) plan.forget.push_back(key);
    else if (handled.request.answer.empty()) plan.unfinished.push_back(handled.request);
    // An answer is written also when the request was taken back while the tab closed; a refusal of a request that is gone has nobody to tell.
    else if (handled.sent || records.queued.contains(key)) continue;
    else if (handled.request.holder != records.self) plan.settled.push_back(key);  // (asked of the device this computer was before it was removed: no answer of this one's counts)
    else if (handled.request.answer == "done" || records.requests.contains(key)) plan.answer.push_back(handled.request);
    else plan.settled.push_back(key);
  }
  return plan;
}

ArchiveMemory RecoverArchiveMemory(const ArchiveRecords& records, int64_t now) {
  ArchiveMemory memory;
  for (const auto& [key, request] : records.requests) {
    if (request.holder != records.self || !request.answer.empty()) continue;
    ArchiveHandled one{request, now, false};
    one.request.answer = "refused:kept";
    memory.handled[key] = std::move(one);
  }
  return memory;
}

std::string ArchiveOutcome(const ArchiveTab& tab, int64_t began, int64_t now) {
  if (!tab.ready) return std::string();
  if (tab.count == 0) return "done";
  return now - began >= kArchiveClosingMs || now < began ? "refused:kept" : std::string();
}

ArchiveAskerPlan PlanArchiveAsker(const ArchiveRecords& records, const ArchiveMemory& memory, const std::set<std::string>& sending, bool fresh, int64_t now) {
  ArchiveAskerPlan plan;
  for (const auto& [key, request] : records.requests) {
    const auto asked = memory.asked.find(key);
    // (Also one this computer made as the device it was before it was removed. What another computer asked is remembered here only when it was taken back.)
    const bool mine = request.asked_by == records.self || (asked != memory.asked.end() && !asked->second.undone);
    if (!mine || records.queued.contains(key)) continue;
    if (!request.answer.empty() || !ArchiveRequestInDate(request.at, now)) {
      ArchiveRequest told = request;
      if (told.answer.empty()) told.answer = "refused:late";
      const bool say = asked != memory.asked.end() && asked->second.request.answer.empty() && !(asked->second.undone && told.answer != "done");
      if (say) plan.told.push_back(std::move(told));
      else plan.remove.push_back(key);
      continue;
    }
    if (asked != memory.asked.end() && asked->second.undone) continue;  // (being taken back: below)
    if (request.asked_by != records.self && !records.members.contains(request.asked_by)) {
      plan.remove.push_back(key);  // the holder never acts on it: the row offers it again
      continue;
    }
    const auto row = records.tabs.find(request.tab);
    if (row != records.tabs.end() && row->second.holder == request.holder && BothHere(records, request)) continue;
    // No row: it may be on its way back (a window that opens again, a computer that starts). Gone only when a complete read some minutes later says so too.
    const auto known = memory.missing.find(key);
    const int64_t since = known == memory.missing.end() || known->second > now ? 0 : known->second;
    const bool wait = since != 0 && now - since < kArchiveMissingMs;
    if (wait || !fresh) {
      if (since != 0) plan.missing[key] = since;
      plan.pull = plan.pull || !wait;
      continue;
    }
    if (since == 0) {
      plan.missing[key] = now;
      continue;
    }
    plan.withdraw.push_back(request);
    plan.withdraw.back().answer = "refused:unlisted";
  }
  for (const auto& [key, asked] : memory.asked) {
    const auto there = records.requests.find(key);
    const bool queued = records.queued.contains(key);
    if (!asked.sent && !asked.undone && (there != records.requests.end() || queued)) plan.seen.push_back(key);
    // Taken back, whoever asked, and still there: the browser quit before the deletion was even queued, or it could not be.
    if (asked.undone && asked.request.answer.empty() && !records.deleting.contains(key) && (queued || (there != records.requests.end() && there->second.answer.empty()))) plan.remove.push_back(key);
    if (records.requests.contains(key) || records.queued.contains(key) || sending.contains(key) || !asked.request.answer.empty()) continue;
    if (!asked.sent && !asked.undone && asked.request.asked_by == records.self && ArchiveRequestInDate(asked.request.at, now)) {
      plan.resend.push_back(asked.request);
      continue;
    }
    // Gone, with no answer seen: taken back, here or on another computer. It is kept a while: the one with the tab may have closed the page just before, and says so.
    if (asked.request.at < now - kArchiveForgetMs || (asked.request.asked_by != records.self && !asked.undone)) plan.forget.push_back(key);
    else if (!asked.undone) plan.taken_back.push_back(key);
  }
  return plan;
}

ArchiveDeadPlan PlanArchiveDead(const ArchiveRecords& records, const ArchiveMemory& memory, int64_t now) {
  ArchiveDeadPlan plan;
  const auto here = [&](const std::string& device) { return device == records.self || records.members.contains(device); };
  const auto dead = [&](int64_t at) { return at < now - kArchiveDeadMs; };
  for (const auto& [key, request] : records.requests) {
    if (!here(request.holder) && !here(request.asked_by) && dead(request.at)) plan.remove.push_back(key);
  }
  for (const auto& [device, at] : records.can) {
    if (!here(device) && dead(at)) plan.remove.push_back(ArchiveCanKey(device));
  }
  for (const std::string& key : records.broken) {
    if (const std::string device = CanDevice(key); !device.empty() && here(device)) continue;  // (its own computer writes it again)
    const auto seen = memory.broken.find(key);
    const int64_t first = seen == memory.broken.end() || seen->second > now ? now : seen->second;
    if (dead(first)) plan.remove.push_back(key);
    else plan.broken[key] = first;
  }
  return plan;
}

std::vector<std::string> OpenArchiveRequests(const ArchiveRecords& records, const ArchiveMemory& memory, const std::string& tab, int64_t now) {
  std::set<std::string> keys;
  for (const auto& [key, request] : records.requests) {
    if (request.tab == tab && request.answer.empty() && ArchiveRequestInDate(request.at, now) && BothHere(records, request) && !Settled(memory, key)) keys.insert(key);
  }
  for (const auto& [key, asked] : memory.asked) {
    if (asked.request.tab == tab && ArchiveRequestInDate(asked.request.at, now) && BothHere(records, asked.request) && !Settled(memory, key)) keys.insert(key);
  }
  return {keys.begin(), keys.end()};
}

ArchiveOffer ArchiveOfferOf(const ArchiveRecords& records, const ArchiveMemory& memory, const std::string& holder, const std::string& tab, bool silent, int64_t now) {
  if (records.self.empty()) return ArchiveOffer::kNone;
  if (!OpenArchiveRequests(records, memory, tab, now).empty()) return ArchiveOffer::kWaiting;
  const auto can = records.can.find(holder);
  if (silent || holder == records.self || !records.members.contains(holder) || can == records.can.end() || !ArchiveMayBeAsked(can->second, now)) return ArchiveOffer::kNone;
  std::set<std::string> open;
  for (const auto& [key, request] : records.requests) {
    if (request.answer.empty() && ArchiveRequestInDate(request.at, now)) open.insert(key);
  }
  for (const auto& [key, asked] : memory.asked) {
    if (!Settled(memory, key)) open.insert(key);
  }
  return open.size() >= kMaxOpenArchiveRequests ? ArchiveOffer::kNone : ArchiveOffer::kAsk;
}

std::string ArchiveAskCommand(const ArchiveRequest& request) {
  try {
    Json ops = Json::MakeArray();
    ops.Push(PutOp(request.key, ValueOf(request, 0)));
    return CommandArgs(std::move(ops), AskId(request));
  } catch (...) {
    return std::string();
  }
}
std::string ArchiveNeverCommand(const ArchiveRequest& request) {
  try {
    Json ops = Json::MakeArray();
    ops.Push(DeleteOp(request.key));
    return CommandArgs(std::move(ops), AskId(request));
  } catch (...) {
    return std::string();
  }
}

std::string ArchivePutCommand(const std::vector<ArchiveRequest>& requests, int64_t now) {
  try {
    Json ops = Json::MakeArray();
    for (const ArchiveRequest& request : requests) {
      if (ops.items().size() < kMaxArchiveCommandOps) ops.Push(PutOp(request.key, ValueOf(request, now)));
    }
    return ops.items().empty() ? std::string() : CommandArgs(std::move(ops));
  } catch (...) {
    return std::string();
  }
}

std::string ArchiveCanCommand(const std::string& self, int64_t now) {
  try {
    Json value = Json::MakeObject();
    value.Set("v", 1);
    value.Set("at", now);
    Json ops = Json::MakeArray();
    ops.Push(PutOp(ArchiveCanKey(self), std::move(value)));
    return CommandArgs(std::move(ops));
  } catch (...) {
    return std::string();
  }
}

std::string ArchiveDeleteCommand(const std::vector<std::string>& keys) {
  try {
    Json ops = Json::MakeArray();
    for (const std::string& key : keys) {
      if (ops.items().size() >= kMaxArchiveCommandOps) break;
      ops.Push(DeleteOp(key));
    }
    return ops.items().empty() ? std::string() : CommandArgs(std::move(ops));
  } catch (...) {
    return std::string();
  }
}

}  // namespace crescent::sync
