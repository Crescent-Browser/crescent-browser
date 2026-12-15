// Copyright 2026 Crescent Authors. MIT License.
// Site icon records (icon_sync.h, SPEC 6.12): addresses and keys, the shape of the records and how they are read, the `iconRecords` answer with waiting commands, what a joined computer
// may send, the plan that decides which pages are written (limits, batches, only what is missing or broken), the Hub computer's clean-up and the pages a state keeps. The bytes of the
// records are held by vectors/icon-records.json (vectors_more.cc); the guard in place is desktop_replica_test.cc.
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/icon_sync.h"
#include "native/core/sync/model.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/test/icon_test_support.h"

using namespace crescent::sync;
using namespace crescent::sync::testing;
using crescent::sync::providers::OpenSslCrypto;

namespace {

int g_failures = 0, g_checks = 0;
std::string g_section;
void Section(const std::string& name) { g_section = name; }
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section.c_str(), what.c_str());
  }
}

OpenSslCrypto g_provider;
const Crypto g_crypto(g_provider.table());

std::string Key(const Bytes& png) { return IconImageKey(g_crypto, png); }
std::string PageOf(const char* profile, const std::string& url) { return IconPageKey(g_crypto, profile, url); }

// A state the commands are applied to, one seq each.
// A command as the replica keeps it while it waits: with its envelope fields.
Json Full(Json command, const char* id) {
  command.Set("v", 2);
  command.Set("id", id);
  command.Set("cause", id);
  if (!command.Has("actor")) {
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    command.Set("actor", actor);
  }
  return command;
}

struct Vault {
  State state;
  int64_t seq = 0;
  void Apply(Json command) {
    const std::string id = "c" + std::to_string(++seq);
    command.Set("v", 2);
    command.Set("id", id);
    command.Set("cause", id);
    ApplyContext context;
    context.seq = seq;
    context.device = "d";
    ApplyCommand(&state, command, context);
  }
  void ApplyOps(const char* ops_json) {
    Json command = Json::MakeObject();
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    command.Set("actor", actor);
    command.Set("ops", ParseJson(ops_json));
    Apply(command);
  }
  bool Has(const std::string& key) const {
    const auto settings = state.collections.find("settings");
    return settings != state.collections.end() && settings->second.count(key);
  }
  IconAnswer Read(const std::vector<Replica::Pending>& waiting = {}, bool held = false) const {
    IconAnswer answer;
    Check(ReadIconRecords(g_provider.table(), CanonicalJson(IconRecordsAnswer(g_crypto, state, waiting, held)), &answer), "the answer is read");
    return answer;
  }
};

IconSource Source(std::vector<std::string> keys, const Bytes& png) {
  IconSource source;
  source.keys = std::move(keys);
  source.png = png;
  return source;
}

// Applies every command of a plan, and says whether the reducer took every op.
void ApplyPlan(Vault* vault, const IconPublishPlan& plan) {
  for (const Json& command : plan.commands) vault->Apply(command);
}

bool OnlyPuts(const Json& command) {
  for (const Json& op : command.Get("ops")->items()) {
    if (op.Get("op")->as_string() != "collection.put") return false;
  }
  return true;
}

void Addresses() {
  Section("addresses");
  Check(!CanonicalIconUrl("https://example.com/\xc0\x80"), "an overlong UTF-8 sequence");
  Check(!CanonicalIconUrl("https://example.com/\xff"), "a byte that is not UTF-8");
  Check(!CanonicalIconUrl("https://example.com/\xed\xa0\x80"), "an encoded surrogate");
  Check(CanonicalIconUrl("https://example.com/\xf0\x9f\x8c\x99") == std::optional<std::string>("https://example.com/\xf0\x9f\x8c\x99"), "an astral character stays");
  Check(CanonicalIconUrl("HTTP://EXAMPLE.com:80/A?B#C") == std::optional<std::string>("http://example.com/A?B"), "scheme, host, port, fragment");
  Check(CanonicalIconUrl("https://a@b@example.com:8443") == std::optional<std::string>("https://example.com:8443/"), "the last @ ends the user name; no path is /");
  const std::string longest = "https://example.com/" + std::string(kMaxIconUrlBytes - 20, 'a');
  Check(CanonicalIconUrl(longest).has_value() && !CanonicalIconUrl(longest + "a"), "8192 bytes is the most");
  Check(!CanonicalIconUrl(std::string_view("https://example.com/a\0b", 23)), "a NUL byte");
  // The same page, written four ways, has one key; a Profile or a path makes another.
  const std::string key = PageOf("profile-one", "https://example.com/docs");
  Check(key.size() == 32 && key == PageOf("profile-one", "HTTPS://example.COM:443/docs#top") && key == PageOf("profile-one", "https://u:p@example.com/docs"), "one page, one key");
  Check(key != PageOf("profile-two", "https://example.com/docs") && key != PageOf("profile-one", "https://example.com/docs/") && key != PageOf("profile-one", "https://example.com/docs?x"), "another Profile, path or query");
  for (const char* bad : {"", "root", "trash", "has space", "new\nline", "p/q"}) Check(PageOf(bad, "https://example.com/").empty(), std::string("a Profile id of \"") + bad + "\"");
  Check(PageOf(std::string(128, 'p').c_str(), "https://example.com/").size() == 32 && PageOf(std::string(129, 'p').c_str(), "https://example.com/").empty(), "128 characters of Profile id");
  Check(PageOf("profile-one", "ftp://example.com/").empty(), "not a page");
  Check(ParseIconKey("icon." + std::string(32, 'a')).has_value() && ParseIconKey("icon." + std::string(32, 'a'))->image && !ParseIconKey("iconpage." + std::string(32, 'a'))->image, "keys");
  for (const std::string& bad : std::vector<std::string>{"icon.", "icon." + std::string(31, 'a'), "icon." + std::string(33, 'a'), "icon." + std::string(32, 'A'), "icons." + std::string(32, 'a'), "theme.harbor", ""}) {
    Check(!ParseIconKey(bad), "not a key: " + bad);
  }
}

void Pictures() {
  Section("pictures");
  const Bytes fits = MakePng(1, 32, 32, kMaxIconPngBytes);
  Check(fits.size() == kMaxIconPngBytes && IconPngProblem(fits).empty(), "a PNG of the largest size");
  const std::optional<Json> value = IconImageValue(fits);
  Check(value && CanonicalJson(*value).size() <= kMaxIconValueBytes, "its value is at most 4096 bytes");
  Check(value && CanonicalJson(*value).size() == kMaxIconValueBytes - 2, "...and the limit is the one it comes to (a PNG of 3051 bytes makes 4094)");
  Check(!IconImageValue(MakePng(1, 32, 32, kMaxIconPngBytes + 1)), "one byte more does not fit");
  Check(!IconImageValue(MakePng(2, 32, 32, 0, 6)), "a picture of 4 KiB");
  Check(IconPngProblem(MakePng(3, 16, 16)) == "WRONG_SIZE" && IconPngProblem(MakePng(3, 32, 33)) == "WRONG_SIZE" && IconPngProblem(MakePng(3, 33, 32)) == "WRONG_SIZE", "other sizes");
  Bytes broken = MakePng(4);
  broken[1] = 'X';
  Check(IconPngProblem(broken) == "NOT_PNG" && IconPngProblem(Bytes(40, 0)) == "NOT_PNG" && IconPngProblem(Bytes()) == "NOT_PNG", "not a PNG");
  broken = MakePng(4);
  broken[12] = 'X';
  Check(IconPngProblem(broken) == "NOT_PNG", "no IHDR");
  Check(Key(MakePng(5)) != Key(MakePng(6)) && Key(MakePng(5)) == Key(MakePng(5)) && Key(MakePng(5)).size() == 32, "image keys");
}

void Records() {
  Section("records");
  const Bytes one = MakePng(1), two = MakePng(2);
  Vault vault;
  {
    IconPublishInput input;
    input.pages = {Source({PageOf("p", "https://example.com/a")}, one), Source({PageOf("p", "https://example.com/b")}, one), Source({PageOf("p", "https://example.com/c")}, two)};
    vault.Apply(PlanIconPublish(g_crypto, input).commands.at(0));
  }
  const IconAnswer answer = vault.Read();
  Check(answer.records.images.size() == 2 && answer.records.pages.size() == 3 && !answer.has_held && answer.records.queued.empty(), "two images, three pages");
  Check(answer.records.payload_bytes == static_cast<int64_t>(one.size() + two.size()), "the picture budget in use");
  Check(answer.records.state_bytes >= vault.state.bytes && answer.records.state_budget == kStateBudget, "the state's size");
  std::string img;
  const IconImageRecord* found = IconFor(answer.records, {PageOf("p", "https://example.com/zzz"), PageOf("p", "https://example.com/c")}, &img);
  Check(found && found->png == two && img == Key(two), "a page is found under any of its keys");
  Check(!IconFor(answer.records, {PageOf("p", "https://example.com/zzz")}), "a page without a record has none");

  // Waiting commands: a put shows in the view and is said to be waiting; a delete takes the row out of the view and is said to be waiting too; the confirmed rows are untouched.
  Json put = Json::MakeObject();
  Json delete_command = Json::MakeObject();
  {
    IconPublishInput input;
    input.pages = {Source({PageOf("p", "https://example.com/new")}, MakePng(9))};
    put = PlanIconPublish(g_crypto, input).commands.at(0);
    Json ops = Json::MakeArray();
    Json op = Json::MakeObject();
    op.Set("op", "collection.delete");
    op.Set("collection", "settings");
    op.Set("key", IconPageRecordKey(PageOf("p", "https://example.com/a")));
    ops.Push(op);
    delete_command.Set("ops", ops);
    put = Full(put, "w1");
    delete_command = Full(delete_command, "w2");
  }
  const int64_t before = vault.state.bytes;
  const IconAnswer view = vault.Read({{put, 0}, {delete_command, 0}});
  Check(view.records.pages.size() == 3 && view.records.images.size() == 3, "the view: one page added, one taken away");
  Check(view.records.queued.count(IconPageRecordKey(PageOf("p", "https://example.com/new"))) && view.records.queued.count(IconImageRecordKey(Key(MakePng(9)))) &&
            view.records.queued.count(IconPageRecordKey(PageOf("p", "https://example.com/a"))) && view.records.queued.size() == 3,
        "what waits");
  Check(view.records.state_bytes > before && vault.state.bytes == before, "the size counts the waiting commands, and nothing was applied to the state");
  Check(vault.Read().records.pages.size() == 3, "the confirmed state still has its three pages");

  // Not an answer.
  IconAnswer none;
  Check(!ReadIconRecords(g_provider.table(), "not json", &none) && !ReadIconRecords(g_provider.table(), "{\"ok\":false,\"error\":\"NOT_READY\"}", &none) &&
            !ReadIconRecords(g_provider.table(), "{\"ok\":true,\"records\":{}}", &none) && none.records.pages.empty(),
        "answers that are not one");
}

void Guard() {
  Section("what a joined computer may send");
  IconPublishInput input;
  input.pages = {Source({PageOf("p", "https://example.com/a")}, MakePng(1))};
  const Json command = PlanIconPublish(g_crypto, input).commands.at(0);
  const Json& ops = *command.Get("ops");
  Check(IconOpsAllowed(g_crypto, ops) && OnlyPuts(command), "the planned command");
  Json deletes = Json::MakeArray();
  for (const Json& op : ops.items()) {
    Json d = Json::MakeObject();
    d.Set("op", "collection.delete");
    d.Set("collection", "settings");
    d.Set("key", op.Get("key")->as_string());
    deletes.Push(d);
  }
  Check(!IconOpsAllowed(g_crypto, deletes), "only the Hub computer deletes");
  Json mixed = ops;
  mixed.Push(deletes.items()[0]);
  Check(!IconOpsAllowed(g_crypto, mixed), "a delete among puts");
  Json with_extra = ops;
  with_extra.items()[0].Set("at", 1);
  Check(!IconOpsAllowed(g_crypto, with_extra), "an extra member");
  Json phones = ops;
  phones.items()[0].Set("scope", "phones");
  Check(!IconOpsAllowed(g_crypto, phones), "the phones scope");
  Json wrong_hash = ops;
  wrong_hash.items()[0].Set("key", IconImageRecordKey(std::string(32, '0')));
  Check(!IconOpsAllowed(g_crypto, wrong_hash), "an image whose hash is not its key");
  Json node = Json::MakeObject();
  node.Set("op", "node.trash");
  node.Set("id", "x");
  Json with_node = ops;
  with_node.Push(node);
  Check(!IconOpsAllowed(g_crypto, with_node), "a node op beside the puts");
  Check(!IconOpsAllowed(g_crypto, Json::MakeArray()) && !IconOpsAllowed(g_crypto, Json()) && !IconOpsAllowed(g_crypto, Json::MakeObject()), "nothing at all");
}

void Publishing() {
  Section("publish");
  const Bytes one = MakePng(1), two = MakePng(2), three = MakePng(3);
  const std::string a = PageOf("p", "https://example.com/a"), b = PageOf("p", "https://example.com/b"), c = PageOf("p", "https://example.com/c");
  // A first publish writes the image once however many pages show it, then the pages; the next plan has nothing to do.
  {
    Vault vault;
    IconPublishInput input;
    input.pages = {Source({a}, one), Source({b}, one), Source({c}, two), Source({a}, three)};
    const IconPublishPlan plan = PlanIconPublish(g_crypto, input);
    Check(plan.commands.size() == 1 && plan.pages == 3 && !plan.more && plan.skipped.empty(), "one command for three pages (a page named twice is written once)");
    Check(plan.commands[0].Get("ops")->items().size() == 5 && OnlyPuts(plan.commands[0]) && plan.commands[0].Get("actor")->Get("name")->as_string() == "icon-sync", "five ops: two images, three pages");
    Check(IconOpsAllowed(g_crypto, *plan.commands[0].Get("ops")), "a joined computer may send it");
    ApplyPlan(&vault, plan);
    const IconAnswer after = vault.Read();
    Check(after.records.images.size() == 2 && after.records.pages.size() == 3, "applied");
    for (const auto& [key, record] : after.records.images) Check(record.kind == IconImageRecord::Kind::kLive && Key(record.png) == key, "every image is live: " + key);
    input.records = after.records;
    Check(PlanIconPublish(g_crypto, input).commands.empty(), "nothing more to write");
    // No fresher artwork: this computer has another picture for a page that is mapped, and does not change the mapping.
    input.pages = {Source({a}, three)};
    Check(PlanIconPublish(g_crypto, input).commands.empty(), "a mapping that works is not changed");
    // A page with no picture, or a picture that cannot travel, is not written.
    input.pages = {Source({PageOf("p", "https://example.com/none")}, Bytes())};
    Check(PlanIconPublish(g_crypto, input).commands.empty(), "no picture");
  }
  // A mapping to an image the vault does not have (a STATE_FULL op, or a deleted image) is written again; so is a broken one; one of a later format is left.
  {
    Vault vault;
    vault.ApplyOps(("[{\"op\":\"collection.put\",\"collection\":\"settings\",\"key\":\"" + IconPageRecordKey(a) + "\",\"value\":{\"v\":1,\"img\":\"" + Key(one) + "\"},\"scope\":\"all\"},"
                    "{\"op\":\"collection.put\",\"collection\":\"settings\",\"key\":\"" + IconPageRecordKey(b) + "\",\"value\":{\"v\":1,\"img\":\"" + std::string(32, 'e') + "\",\"x\":1},\"scope\":\"all\"},"
                    "{\"op\":\"collection.put\",\"collection\":\"settings\",\"key\":\"" + IconPageRecordKey(c) + "\",\"value\":{\"v\":2,\"imgs\":[]},\"scope\":\"all\"}]").c_str());
    IconPublishInput input;
    input.records = vault.Read().records;
    input.pages = {Source({a}, one), Source({b}, two), Source({c}, three)};
    const IconPublishPlan plan = PlanIconPublish(g_crypto, input);
    Check(plan.pages == 2 && plan.skipped.size() == 1 && plan.skipped[0].page == c && plan.skipped[0].reason == "NEWER", "the later format is left, the others written");
    ApplyPlan(&vault, plan);
    const IconAnswer after = vault.Read();
    Check(IconFor(after.records, {a}) && IconFor(after.records, {b}) && !IconFor(after.records, {c}), "repaired: the image is back, the broken mapping replaced");
    Check(after.records.pages.at(c).kind == IconPageRecord::Kind::kUnknownVersion && after.records.pages.at(c).img.empty(), "the later format was not touched");
    // The mapping that named a missing image names this computer's own picture now (the page the sender repaired under another picture).
    Check(after.records.pages.at(b).img == Key(two), "a broken mapping is replaced by this computer's own picture");
    // An image of a later format is not overwritten, and no mapping is made to it.
    Vault newer;
    newer.ApplyOps(("[{\"op\":\"collection.put\",\"collection\":\"settings\",\"key\":\"" + IconImageRecordKey(Key(one)) + "\",\"value\":{\"v\":2},\"scope\":\"all\"}]").c_str());
    IconPublishInput again;
    again.records = newer.Read().records;
    again.pages = {Source({a}, one)};
    const IconPublishPlan skipped = PlanIconPublish(g_crypto, again);
    Check(skipped.commands.empty() && skipped.skipped.size() == 1 && skipped.skipped[0].reason == "NEWER", "an image of a later format");
  }
  // What this computer's own waiting commands write is not written twice; an image already waiting is not queued again.
  {
    Vault vault;
    IconPublishInput first;
    first.pages = {Source({a}, one)};
    const IconPublishPlan queued = PlanIconPublish(g_crypto, first);
    IconPublishInput input;
    input.records = vault.Read({{Full(queued.commands.at(0), "w1"), 0}}).records;
    input.pages = {Source({a}, one), Source({b}, one)};
    const IconPublishPlan plan = PlanIconPublish(g_crypto, input);
    Check(plan.commands.size() == 1 && plan.commands[0].Get("ops")->items().size() == 1 && plan.pages == 1, "the waiting page is skipped; the other page needs no image");
    // The page waits, and the picture it names has not come yet (the row is missing from a view that dropped it): still waiting.
    IconRecords waiting;
    waiting.queued.insert(IconPageRecordKey(a));
    input.records = waiting;
    input.pages = {Source({a}, one)};
    const IconPublishPlan held_back = PlanIconPublish(g_crypto, input);
    Check(held_back.commands.empty() && held_back.skipped.size() == 1 && held_back.skipped[0].reason == "WAITING", "a page whose own command is waiting");
  }
  // The page is written under its first key; a healthy mapping under the second counts.
  {
    Vault vault;
    IconPublishInput input;
    input.pages = {Source({a, b}, one)};
    ApplyPlan(&vault, PlanIconPublish(g_crypto, input));
    Check(vault.Has(IconPageRecordKey(a)) && !vault.Has(IconPageRecordKey(b)), "the first key");
    input.records = vault.Read().records;
    input.pages = {Source({c, a}, two)};
    Check(PlanIconPublish(g_crypto, input).commands.empty(), "a mapping under the second key is healthy");
    input.pages = {Source({}, one), Source({"not hex"}, one)};
    const IconPublishPlan bad = PlanIconPublish(g_crypto, input);
    Check(bad.commands.empty() && bad.skipped.size() == 2 && bad.skipped[0].reason == "NO_KEY" && bad.skipped[1].reason == "NO_KEY", "no key");
    input.pages = {Source({c}, MakePng(7, 16, 16)), Source({PageOf("p", "https://example.com/d")}, MakePng(8, 32, 32, 0, 6))};
    const IconPublishPlan not_icons = PlanIconPublish(g_crypto, input);
    Check(not_icons.commands.empty() && not_icons.skipped.size() == 2 && not_icons.skipped[0].reason == "NOT_ICON" && not_icons.skipped[1].reason == "TOO_LARGE", "a picture that cannot travel");
  }
}

void Limits() {
  Section("limits");
  const Bytes one = MakePng(1);
  const std::string a = PageOf("p", "https://example.com/a");
  auto plan_with = [&](IconRecords records) {
    IconPublishInput input;
    input.records = std::move(records);
    input.pages = {Source({a}, one)};
    return PlanIconPublish(g_crypto, input);
  };
  Check(plan_with({}).pages == 1, "an empty vault takes it");
  IconRecords pages;
  for (size_t i = 0; i < kMaxIconPageRecords; ++i) pages.pages["p" + std::to_string(i)] = IconPageRecord();
  IconPublishPlan plan = plan_with(pages);
  Check(plan.pages == 0 && plan.skipped.size() == 1 && plan.skipped[0].reason == "PAGES_FULL", "2048 pages");
  pages.pages.erase(pages.pages.begin());
  Check(plan_with(pages).pages == 1, "2047 pages");
  IconRecords images;
  for (size_t i = 0; i < kMaxIconImageRecords; ++i) images.images["i" + std::to_string(i)] = IconImageRecord();
  plan = plan_with(images);
  Check(plan.pages == 0 && plan.skipped.size() == 1 && plan.skipped[0].reason == "IMAGES_FULL", "1024 images");
  // ...but a page that needs no new image is still written.
  images.images.erase("i0");
  images.images[Key(one)] = IconImageRecord();
  images.images[Key(one)].kind = IconImageRecord::Kind::kLive;
  images.images["i1"] = IconImageRecord();
  Check(plan_with(images).pages == 1, "a page that names an image the vault has");
  IconRecords payload;
  payload.payload_bytes = static_cast<int64_t>(kMaxIconPayloadBytes - one.size() + 1);
  plan = plan_with(payload);
  Check(plan.pages == 0 && plan.skipped.size() == 1 && plan.skipped[0].reason == "PAYLOAD_FULL", "3 MiB of pictures");
  payload.payload_bytes -= 1;
  Check(plan_with(payload).pages == 1, "one byte less");
  IconRecords state;
  // Icons stop kIconStateHeadroomBytes (2 MiB) short of the state's budget (6.8): the last of it is for what a person does.
  const int64_t ceiling = state.state_budget - kIconStateHeadroomBytes;
  Check(kIconStateHeadroomBytes == 2 * 1024 * 1024 && ceiling == 14 * 1024 * 1024, "the headroom: icons may take the state to 14 MiB of 16");
  state.state_bytes = state.state_budget - 100;
  plan = plan_with(state);
  Check(plan.pages == 0 && plan.skipped.size() == 1 && plan.skipped[0].reason == "VAULT_FULL", "the state's budget (6.8): nothing near it");
  state.state_bytes = ceiling - 100;
  plan = plan_with(state);
  Check(plan.pages == 0 && plan.skipped.size() == 1 && plan.skipped[0].reason == "VAULT_FULL", "a state with 2 MiB of room left or less takes no icon");
  state.state_bytes = state.state_budget - kIconStateHeadroomBytes - 3000;
  Check(plan_with(state).pages == 1, "room for it");
  // The edge: the least room under the ceiling that takes the page is exactly what its rows add; one byte less refuses it.
  int64_t least_room = -1;
  for (int64_t room = 0; room <= 4096 && least_room < 0; ++room) {
    state.state_bytes = ceiling - room;
    if (plan_with(state).pages == 1) least_room = room;
  }
  state.state_bytes = ceiling - least_room;
  const bool takes_at_edge = least_room > 0 && plan_with(state).pages == 1;
  state.state_bytes = ceiling - least_room + 1;
  Check(takes_at_edge && plan_with(state).pages == 0, "the edge is the ceiling, to the byte: " + std::to_string(least_room));
  // The answer a client reads is the state's size, so a state that is nearly full takes no icon, and one with room does.
  state.state_bytes = 12 * 1024 * 1024;
  Check(plan_with(state).pages == 1, "a state at 12 MiB takes one");
  state.state_bytes = state.state_budget;
  Check(plan_with(state).pages == 0, "a full state takes none");
  // A smaller picture goes in where a larger one would not: every page is judged on its own.
  state.state_bytes = state.state_budget - kIconStateHeadroomBytes - 2500;
  IconPublishInput input;
  input.records = state;
  input.pages = {Source({a}, MakePng(1, 32, 32, 3000)), Source({PageOf("p", "https://example.com/b")}, MakePng(2))};
  plan = PlanIconPublish(g_crypto, input);
  Check(plan.pages == 1 && plan.skipped.size() == 1 && plan.skipped[0].page == a, "the big one is skipped, the small one written");
}

void Batches() {
  Section("batches");
  // 300 pages with 300 pictures of 3000 bytes: far past the byte limit of one command, and 600 ops.
  IconPublishInput input;
  input.max_commands = 1000;
  for (int i = 0; i < 300; ++i) input.pages.push_back(Source({PageOf("p", "https://example.com/" + std::to_string(i))}, MakePng(i + 1, 32, 32, 3000)));
  const IconPublishPlan plan = PlanIconPublish(g_crypto, input);
  size_t pages = 0, ops = 0;
  for (const Json& command : plan.commands) {
    const size_t n = command.Get("ops")->items().size();
    ops += n;
    Check(n <= kMaxIconCommandOps && CanonicalJson(command).size() <= kMaxIconCommandBytes && OnlyPuts(command) && IconOpsAllowed(g_crypto, *command.Get("ops")), "a command within the limits");
    for (const Json& op : command.Get("ops")->items()) pages += op.Get("key")->as_string().rfind("iconpage.", 0) == 0;
    // each command is whole: a page's image is in its command or an earlier one
  }
  Check(plan.pages == 300 && pages == 300 && ops == 600 && !plan.more && plan.commands.size() > 5, "all of them, in several commands: " + std::to_string(plan.commands.size()));
  Vault vault;
  ApplyPlan(&vault, plan);
  Check(vault.Read().records.pages.size() == 300 && vault.Read().records.images.size() == 300, "applied: nothing was refused");
  // Cut by the op limit alone: small pictures shared by many pages.
  IconPublishInput small;
  small.max_commands = 1000;
  for (int i = 0; i < 600; ++i) small.pages.push_back(Source({PageOf("p", "https://example.com/s" + std::to_string(i))}, MakePng(1 + i % 3)));
  const IconPublishPlan cut = PlanIconPublish(g_crypto, small);
  size_t biggest = 0;
  for (const Json& command : cut.commands) biggest = std::max(biggest, command.Get("ops")->items().size());
  Check(cut.pages == 600 && biggest == kMaxIconCommandOps && cut.commands.size() == 3, "600 page ops and 3 images: three commands of at most 256 ops: " + std::to_string(cut.commands.size()));
  // At most `max_commands` in one plan; the rest is for the next.
  input.max_commands = 2;
  const IconPublishPlan few = PlanIconPublish(g_crypto, input);
  Check(few.commands.size() == 2 && few.more && few.pages > 0 && few.pages < 300, "two commands, and more to come");
  // The plan after those two, with what they wrote, carries on from there.
  Vault carried;
  ApplyPlan(&carried, few);
  input.records = carried.Read().records;
  input.max_commands = 1000;
  const IconPublishPlan rest = PlanIconPublish(g_crypto, input);
  Check(rest.pages + few.pages == 300 && !rest.more, "the rest follows");
}

void Cleanup() {
  Section("clean-up");
  constexpr int64_t kDay = 24LL * 3600 * 1000;
  const Bytes one = MakePng(1), two = MakePng(2), three = MakePng(3);
  const std::string a = PageOf("p", "https://example.com/a"), b = PageOf("p", "https://example.com/b"), c = PageOf("p", "https://example.com/c");
  Vault vault;
  {
    IconPublishInput input;
    input.pages = {Source({a}, one), Source({b}, one), Source({c}, two)};
    ApplyPlan(&vault, PlanIconPublish(g_crypto, input));
  }
  auto input_for = [&](std::set<std::string> held, int64_t now) {
    IconCleanupInput input;
    input.records = vault.Read().records;
    input.held = std::move(held);
    input.whole = true;
    input.now_ms = now;
    return input;
  };
  // Everything is held: nothing is remembered, nothing is deleted.
  IconCleanupPlan plan = PlanIconCleanup(input_for({a, b, c}, 1000));
  Check(plan.commands.empty() && plan.unreferenced_since.empty() && plan.deleted == 0, "all held");
  // Page b is not held: it is first seen now and waits for the grace period; its image is still named by a.
  IconCleanupInput input = input_for({a, c}, 1000);
  plan = PlanIconCleanup(input);
  Check(plan.commands.empty() && plan.unreferenced_since.size() == 1 && plan.unreferenced_since.at(IconPageRecordKey(b)) == 1000, "first seen unreferenced");
  input.unreferenced_since = plan.unreferenced_since;
  input.now_ms = 1000 + kIconGraceMillis - 1;
  plan = PlanIconCleanup(input);
  Check(plan.commands.empty() && plan.unreferenced_since.size() == 1, "a millisecond short of seven days");
  // Referenced again: forgotten.
  IconCleanupInput back = input_for({a, b, c}, input.now_ms);
  back.unreferenced_since = input.unreferenced_since;
  Check(PlanIconCleanup(back).unreferenced_since.empty(), "held again");
  input.now_ms = 1000 + kIconGraceMillis;
  plan = PlanIconCleanup(input);
  Check(plan.deleted == 1 && plan.commands.size() == 1 && plan.commands[0].Get("ops")->items().size() == 1 && plan.unreferenced_since.empty(), "after seven days the page record goes, its image stays (a names it)");
  Check(plan.commands[0].Get("actor")->Get("name")->as_string() == "icon-sync" && plan.commands[0].Get("ops")->items()[0].Get("op")->as_string() == "collection.delete" &&
            plan.commands[0].Get("ops")->items()[0].Get("key")->as_string() == IconPageRecordKey(b) && !IconOpsAllowed(g_crypto, *plan.commands[0].Get("ops")),
        "a delete, which a joined computer may not send");
  // Once a day at most.
  IconCleanupInput soon = input;
  soon.last_run_ms = input.now_ms - kDay + 1;
  plan = PlanIconCleanup(soon);
  Check(plan.commands.empty() && plan.unreferenced_since.size() == 1, "not twice in a day (and the memory is kept)");
  soon.last_run_ms = input.now_ms - kDay;
  Check(PlanIconCleanup(soon).deleted == 1, "after a day");
  // Not whole: nothing is deleted and the memory is as it was.
  IconCleanupInput partial = input;
  partial.whole = false;
  plan = PlanIconCleanup(partial);
  Check(plan.commands.empty() && plan.unreferenced_since == input.unreferenced_since, "a state that is not whole");
  // A page whose pages are all gone: the page records and the images they alone name go in the same run.
  IconCleanupInput gone = input_for({}, 1000);
  gone.unreferenced_since = {{IconPageRecordKey(a), 0}, {IconPageRecordKey(b), 0}, {IconPageRecordKey(c), 0}};
  gone.now_ms = kIconGraceMillis;
  plan = PlanIconCleanup(gone);
  Check(plan.deleted == 5 && plan.commands.size() == 1 && plan.unreferenced_since.empty(), "three pages and their two images");
  // Applied, the records are gone, and a joined computer's view of it is the same.
  Vault applied = vault;
  for (const Json& command : plan.commands) applied.Apply(command);
  Check(applied.Read().records.pages.empty() && applied.Read().records.images.empty(), "applied");
  // A page held by one and not by the other: the image stays while a held page names it.
  IconCleanupInput some = input_for({c}, kIconGraceMillis);
  some.unreferenced_since = {{IconPageRecordKey(a), 0}, {IconPageRecordKey(b), 0}};
  plan = PlanIconCleanup(some);
  Check(plan.deleted == 3, "two page records, and the image only they name; the image c names stays: " + std::to_string(plan.deleted));
  // Waiting commands, later formats and broken records.
  IconCleanupInput guarded = input_for({}, kIconGraceMillis);
  guarded.unreferenced_since = {{IconPageRecordKey(a), 0}, {IconPageRecordKey(b), 0}, {IconPageRecordKey(c), 0}};
  guarded.records.queued.insert(IconPageRecordKey(a));
  plan = PlanIconCleanup(guarded);
  Check(plan.deleted == 3 && plan.unreferenced_since.count(IconPageRecordKey(a)) == 1, "a page whose command waits is left (and remembered); b, c and the image only c names go, the image a names stays");
  guarded.records.pages[std::string(32, '7')].kind = IconPageRecord::Kind::kUnknownVersion;
  plan = PlanIconCleanup(guarded);
  Check(plan.deleted == 2 && !plan.unreferenced_since.count(IconPageRecordKey(std::string(32, '7'))), "a page of a later format: it stays, and no image is deleted (what it names is not known)");
  guarded.records.pages.erase(std::string(32, '7'));
  guarded.records.images[Key(three)].kind = IconImageRecord::Kind::kUnknownVersion;
  guarded.records.images.at(Key(three)).row_bytes = 100;
  plan = PlanIconCleanup(guarded);
  bool touched = false;
  for (const Json& command : plan.commands) {
    for (const Json& op : command.Get("ops")->items()) touched = touched || op.Get("key")->as_string() == IconImageRecordKey(Key(three));
  }
  Check(plan.deleted == 3 && !touched, "an image of a later format is never deleted");
  IconCleanupInput broken = input_for({a}, 500);
  broken.records.pages[std::string(32, '5')].kind = IconPageRecord::Kind::kBroken;
  broken.records.images[std::string(32, '6')].kind = IconImageRecord::Kind::kBroken;
  broken.unreferenced_since = {{IconPageRecordKey(std::string(32, '5')), 0}, {IconImageRecordKey(std::string(32, '6')), 0}};
  broken.now_ms = kIconGraceMillis;
  plan = PlanIconCleanup(broken);
  Check(plan.deleted == 2 && plan.unreferenced_since.count(IconPageRecordKey(b)) == 1, "broken records are deleted like unreferenced ones; b and c, first seen now, wait: " + std::to_string(plan.deleted));
  // More than 256 records: more than one command.
  IconCleanupInput many;
  many.whole = true;
  many.now_ms = kIconGraceMillis;
  for (int i = 0; i < 600; ++i) {
    std::string page = std::to_string(1000000 + i);
    page = std::string(32 - page.size(), '0') + page;
    many.records.pages[page].kind = IconPageRecord::Kind::kBroken;
    many.unreferenced_since[IconPageRecordKey(page)] = 0;
  }
  plan = PlanIconCleanup(many);
  Check(plan.deleted == 600 && plan.commands.size() == 3 && plan.commands[0].Get("ops")->items().size() == kMaxIconCommandOps, "600 deletes: three commands");
}

void HeldPages() {
  Section("pages a state keeps");
  Vault vault;
  vault.ApplyOps(R"([
    {"op":"node.create","id":"prof","type":"profile","parent":"root","pos":"i","meta":{"name":"One"}},
    {"op":"node.create","id":"gone","type":"profile","parent":"root","pos":"j","meta":{"name":"Two"}},
    {"op":"node.create","id":"home","type":"space","parent":"prof","pos":"i","meta":{"name":"Home"}},
    {"op":"node.create","id":"work","type":"space","parent":"gone","pos":"i","meta":{"name":"Work"}},
    {"op":"node.create","id":"f","type":"folder","parent":"home","pos":"a","meta":{"name":"F"}},
    {"op":"node.create","id":"inf","type":"folder","parent":"f","pos":"a","meta":{"name":"Inner"}},
    {"op":"node.create","id":"p1","type":"pin","parent":"home","pos":"a","content":{"url":"https://example.com/space","title":"S"}},
    {"op":"node.create","id":"p2","type":"pin","parent":"inf","pos":"a","content":{"url":"https://example.com/folder","title":"F"}},
    {"op":"node.create","id":"p3","type":"pin","parent":"fav:prof","pos":"a","content":{"url":"https://example.com/favorite#frag","title":"V"}},
    {"op":"node.create","id":"p4","type":"pin","parent":"archive:home","pos":"a","content":{"url":"https://example.com/archived","title":"A"}},
    {"op":"node.create","id":"p5","type":"pin","parent":"trash","pos":"a","content":{"url":"https://example.com/trashed","title":"T"}},
    {"op":"node.create","id":"p6","type":"pin","parent":"work","pos":"a","content":{"url":"https://example.com/other-profile","title":"O"}},
    {"op":"node.create","id":"t1","type":"tab","parent":"today:home","pos":"a","content":{"url":"https://example.com/today","title":"Y"}},
    {"op":"node.create","id":"p7","type":"pin","parent":"home","pos":"b","content":{"url":"ftp://example.com/not-a-page","title":"X"}},
    {"op":"node.create","id":"sp1","type":"pin","parent":"home","pos":"c","content":{"url":"https://example.com/in-split-1","title":"1"}},
    {"op":"node.create","id":"sp2","type":"pin","parent":"home","pos":"d","content":{"url":"https://example.com/in-split-2","title":"2"}},
    {"op":"node.create","id":"split","type":"split","parent":"home","pos":"e","layout":{"orientation":"horizontal","children":["sp1","sp2"],"ratios":[1,1],"focus":"sp1"}},
    {"op":"node.move","id":"sp1","parent":"split","pos":"a"},
    {"op":"node.move","id":"sp2","parent":"split","pos":"b"},
    {"op":"node.create","id":"af","type":"folder","parent":"archive:home","pos":"a","meta":{"name":"Archived folder"}},
    {"op":"node.create","id":"p8","type":"pin","parent":"af","pos":"a","content":{"url":"https://example.com/in-archived-folder","title":"AF"}}
  ])");
  Check(vault.state.nodes.count("split") && vault.state.nodes.at("sp1").parent == "split", "the split stands");
  // Trash the second Profile: what is under it is not kept.
  vault.ApplyOps(R"([{"op":"node.trash","id":"gone"}])");
  const std::set<std::string> held = HeldIconPages(g_crypto, vault.state);
  auto key = [](const char* url) { return PageOf("prof", url); };
  std::set<std::string> expected = {key("https://example.com/space"), key("https://example.com/folder"), key("https://example.com/favorite"), key("https://example.com/in-split-1"),
                                    key("https://example.com/in-split-2")};
  Check(held == expected, "a Space, a folder in a folder, a Favorite (the fragment goes), the two pins of a split; not Archive, Trash, Today, a Profile in the Trash, a folder in the Archive or an address that is no page: " +
                              std::to_string(held.size()));
  Check(!held.count(PageOf("gone", "https://example.com/other-profile")) && !held.count(PageOf("prof", "https://example.com/other-profile")), "a Profile in the Trash keeps nothing");
  // The answer for the Hub computer carries them, with `whole`.
  const IconAnswer answer = vault.Read({}, true);
  Check(answer.has_held && answer.held == expected, "in the answer");
  // A Profile back from the Trash keeps its pages again.
  vault.ApplyOps(R"([{"op":"node.move","id":"gone","parent":"root","pos":"k"}])");
  Check(HeldIconPages(g_crypto, vault.state).count(PageOf("gone", "https://example.com/other-profile")) == 1, "a Profile out of the Trash");
}

void RoundTrip() {
  Section("snapshot and tail");
  IconPublishInput input;
  input.max_commands = 100;
  for (int i = 0; i < 40; ++i) input.pages.push_back(Source({PageOf("p", "https://example.com/rt" + std::to_string(i))}, MakePng(1 + i % 7, 32, 32, 2000 + 20 * i)));
  const IconPublishPlan plan = PlanIconPublish(g_crypto, input);
  Check(plan.commands.size() >= 2, "several commands");
  std::vector<Json> commands = plan.commands;
  Vault full;
  ApplyPlan(&full, plan);
  for (size_t cut = 0; cut <= commands.size(); ++cut) {
    Vault head;
    for (size_t i = 0; i < cut; ++i) head.Apply(commands[i]);
    Vault loaded;
    loaded.state = LoadState(SerializeState(head.state), static_cast<int64_t>(cut));
    loaded.seq = static_cast<int64_t>(cut);
    for (size_t i = cut; i < commands.size(); ++i) loaded.Apply(commands[i]);
    Check(CanonicalJson(SerializeState(loaded.state)) == CanonicalJson(SerializeState(full.state)), "cut at " + std::to_string(cut));
  }
}

}  // namespace

int main() {
  Addresses();
  Pictures();
  Records();
  Guard();
  Publishing();
  Limits();
  Batches();
  Cleanup();
  HeldPages();
  RoundTrip();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
