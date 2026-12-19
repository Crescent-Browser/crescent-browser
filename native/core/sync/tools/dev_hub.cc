// Copyright 2026 Crescent Authors. MIT License.
// A headless desktop Hub for joint tests: the same Hub, pairing and transport the desktop browser will run (HubServer over the sync core), served from a
// terminal so a phone can pair with it and sync before the browser has a Hub host. State lives in a directory, so a restart keeps the vault and the paired
// devices. POSIX only; the crypto is OpenSSL. Not the production desktop: the browser serves the same HubServer from Chromium's network stack.
//
//   crescent_dev_hub --state DIR [--host IP] [--port N] [--auto-approve] [--no-bonjour] [--files-limit-mb N] [--hub-mac-profile ID --hub-mac-name NAME] [--code-file FILE]
//   (the Hub's files, SPEC 8.8, are kept in DIR/files; --files-limit-mb is the room for them, so a phone can be shown STORAGE_FULL)
//   Sweeping the files no node names (SPEC 8.8, issue #345): savepin <url> [title] pins a page with a saved copy, unsave <pin id prefix> takes the copy off, sweep runs the Hub's sweep once
//   (as the desktop Hub does every 6 hours), files lists the files with how long each has been seen put and unnamed, run <days> lets days pass with a sweep every 6 hours (the desktop's schedule), and clock <days> jumps the Hub's own clock (a sweep counts at most 12 hours of a jump).
//   crescent_dev_hub --self-test            # a fake phone pairs and syncs with a Hub on 127.0.0.1, and a restart keeps everything
//
// Commands on standard input: y / n (approve or deny the pairing request waiting), pair (a new pairing code), pin <url> [title] (a pin made on the desktop),
// tree (the replicated tree this desktop holds), command <json> (any command, as the Hub Mac's own browser would make it), dump <file> (the whole tree as JSON), status, revoke <device id prefix>, quit.
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <set>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "native/core/sync/core.h"
#include "native/core/sync/desktop.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/hub_server.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/store.h"
#include "native/core/sync/tools/file_blob_store.h"
#include "native/core/sync/tools/http.h"
#include "native/core/sync/transport.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;
using crescent::sync::tools::FileBlobStore;
using crescent::sync::tools::HttpCall;
using crescent::sync::tools::HttpServer;

namespace {

// The Hub's clock: the system's, plus whatever the `clock` command has moved it on (to try what happens after 30 days without waiting for them).
std::atomic<int64_t> g_clock_offset_ms{0};
int64_t Now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count() + g_clock_offset_ms.load(); }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
Json Arr(std::initializer_list<Json> items) { Json a = Json::MakeArray(); for (const Json& i : items) a.Push(i); return a; }
int64_t IntOf(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_int() ? v->as_int() : 0; }
Json Cmd(const char* id, Json ops) {
  Json c = Json::MakeObject();
  c.Set("id", id);
  Json a = Json::MakeObject(); a.Set("type", "user");
  c.Set("actor", a); c.Set("ops", std::move(ops));
  return c;
}
Json Op(const char* kind, std::initializer_list<std::pair<const char*, Json>> fields) { Json o = Json::MakeObject(); o.Set("op", kind); for (const auto& f : fields) o.Set(f.first, f.second); return o; }


void Log(const std::string& line) {
  const std::time_t t = std::time(nullptr);
  char stamp[16];
  std::strftime(stamp, sizeof stamp, "%H:%M:%S", std::localtime(&t));
  std::printf("[%s] %s\n", stamp, line.c_str());
  std::fflush(stdout);
}

// ---- files ----
bool ReadFile(const std::string& path, std::string* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::stringstream buffer;
  buffer << in.rdbuf();
  *out = buffer.str();
  return true;
}
// Writes the whole file or reports that it could not: the new text goes to a temporary file that is flushed and closed before it replaces the old one.
bool WriteFile(const std::string& path, const std::string& text, mode_t mode) {
  const std::string tmp = path + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << text;
    out.flush();
    if (!out.good()) return false;
  }
  if (chmod(tmp.c_str(), mode) != 0) return false;
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}
// A store's dump has one object per space, keyed by the hex of each row's key; canonical JSON allows an object key at most 64 characters, which a node id of 33 bytes or more (a Profile's
// UUID and the id of something in it) is past. So a file holds each space as a list of [key, value] pairs; a file of the older form (objects) is still read.
Json ToPairs(const Json& dump) {
  Json out = Json::MakeObject();
  for (const auto& space : dump.members()) {
    Json rows = Json::MakeArray();
    for (const auto& row : space.second.members()) { Json pair = Json::MakeArray(); pair.Push(Json(row.first)); pair.Push(row.second); rows.Push(std::move(pair)); }
    out.Set(space.first, std::move(rows));
  }
  return out;
}
Json FromPairs(const Json& file) {
  Json out = Json::MakeObject();
  for (const auto& space : file.members()) {
    if (!space.second.is_array()) { out.Set(space.first, space.second); continue; }
    Json rows = Json::MakeObject();
    for (const Json& pair : space.second.items()) rows.Set(pair.items().at(0).as_string(), pair.items().at(1));
    out.Set(space.first, std::move(rows));
  }
  return out;
}
// The Hub's two stores (the device's and the Hub's own) are one file, so a crash can never leave one newer than the other.
bool LoadState(MemoryStore* device, MemoryStore* hub, const std::string& path) {
  std::string text;
  if (!ReadFile(path, &text)) return true;  // a new state directory
  ParseOptions options;
  options.strict_keys = false;
  options.max_depth = 128;
  const Json state = ParseJson(text, options);
  const Json* d = state.Get("device");
  const Json* h = state.Get("hub");
  if (!d || !h) return false;
  device->Load(FromPairs(*d));
  hub->Load(FromPairs(*h));
  return true;
}
bool SaveState(const MemoryStore& device, const MemoryStore& hub, const std::string& path) {
  Json state = Json::MakeObject();
  state.Set("device", ToPairs(device.Dump()));
  state.Set("hub", ToPairs(hub.Dump()));
  return WriteFile(path, CanonicalJson(state, 128), 0600);
}

std::string Hex(const Bytes& b) {
  static const char* digits = "0123456789abcdef";
  std::string out;
  for (uint8_t c : b) { out.push_back(digits[c >> 4]); out.push_back(digits[c & 15]); }
  return out;
}
Bytes FromHex(const std::string& s) {
  Bytes out;
  for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back(static_cast<uint8_t>(std::stoi(s.substr(i, 2), nullptr, 16)));
  return out;
}

// The first private IPv4 address of an interface that is up (en0 first), for the route in the pairing code.
std::string LanAddress() {
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return "127.0.0.1";
  std::string best, fallback, any;
  for (ifaddrs* a = list; a; a = a->ifa_next) {
    if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK)) continue;
    char text[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr, text, sizeof text);
    const std::string name = a->ifa_name;
    if (name == "en0") best = text;
    else if (fallback.empty() && (name.rfind("en", 0) == 0 || name.rfind("eth", 0) == 0)) fallback = text;
    else if (any.empty()) any = text;  // wlan0, wlp2s0, a bridge: still a non-loopback address that is up
  }
  freeifaddrs(list);
  return !best.empty() ? best : !fallback.empty() ? fallback : !any.empty() ? any : "127.0.0.1";
}

// Every private IPv4 address of an up Wi-Fi or Ethernet interface (the Hub listens on all of them): what GET /v2/locate signs (SPEC 10.7). A tunnel, a VPN, a virtual bridge or a peer-to-peer link is
// not one (the same names chromium/crescent/hub_rediscovery_policy.h EligibleInterface refuses on the joined Mac), and only an address the interface has NOW counts: it is read for every question.
std::vector<std::string> PrivateAddresses() {
  // The same names chromium/crescent/sync_network.cc IsVirtualName refuses, plus a few macOS-only ones.
  static const char* const kNever[] = {"lo", "utun", "ipsec", "ppp", "tun", "tap", "gif", "stf", "awdl", "llw", "anpi", "bridge", "vmnet", "vmnic", "vnic", "vboxnet", "vnet",
                                       "veth", "docker", "virbr", "lxc", "lxd", "cni", "flannel", "cali", "zt", "ham", "wg", "tailscale", "ap", "XHC", "p2p"};
  std::vector<std::string> out;
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return out;
  for (ifaddrs* a = list; a; a = a->ifa_next) {
    if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK) || !a->ifa_name) continue;
    const std::string name = a->ifa_name;
    bool virtual_name = false;
    for (const char* prefix : kNever) virtual_name = virtual_name || name.rfind(prefix, 0) == 0;
    // Linux bridges: br0, br-1a2b3c.
    virtual_name = virtual_name || (name.size() > 2 && name[0] == 'b' && name[1] == 'r' && (name[2] == '-' || (name[2] >= '0' && name[2] <= '9')));
    if (virtual_name) continue;
    const uint32_t ip = ntohl(reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr);
    const bool is_private = (ip >> 24) == 10 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8;
    if (!is_private) continue;
    char text[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr, text, sizeof text);
    if (std::find(out.begin(), out.end(), text) == out.end()) out.push_back(text);
  }
  freeifaddrs(list);
  return out;
}

bool SafeForShell(const std::string& s) {
  for (unsigned char c : s) if (!(std::isalnum(c) || c == ':' || c == '/' || c == '?' || c == '=' || c == '-' || c == '_' || c == '.' || c == '&' || c == '%' || c == '+')) return false;
  return true;
}

struct Options {
  std::string state_dir, host;
  // A joined Mac's test (docs/design/mac-to-mac-sync.md): the Hub says which Profile hosts it and what this Mac is called (the `hub.mac` record), and the pairing code goes to a file.
  std::string hub_mac_profile, hub_mac_name, code_file;
  int port = 8787;
  bool auto_approve = false, bonjour = true, self_test = false;
  int64_t files_limit_mb = -1;  // no limit
};

class DevHub {
 public:
  explicit DevHub(Options options) : options_(std::move(options)), crypto_(provider_.table()) {}
  ~DevHub() { Stop(); }

  bool Start() {
    if (mkdir(options_.state_dir.c_str(), 0700) != 0 && errno != EEXIST) { Log("cannot create the state directory " + options_.state_dir + ": " + std::strerror(errno)); return false; }
    state_path_ = options_.state_dir + "/state.json";
    if (!LoadState(&device_store_, &hub_store_, state_path_)) { Log(state_path_ + " is not a Hub state file"); return false; }
    // the device key: a P-256 scalar kept in the state directory (a real desktop keeps it in the Keychain)
    const std::string key_path = options_.state_dir + "/device.key";
    std::string hex;
    Bytes scalar;
    KeyPair key;
    if (ReadFile(key_path, &hex)) {
      scalar = FromHex(hex);
      key = crypto_.ImportScalar(scalar);
    } else {
      for (int attempt = 0; attempt < 8 && !key.handle; ++attempt) {
        scalar = crypto_.Random(32);
        try { key = crypto_.ImportScalar(scalar); } catch (const ProtocolError&) { key = KeyPair(); }
      }
      if (!key.handle) { Log("could not make a device key"); return false; }
      if (!WriteFile(key_path, Hex(scalar), 0600)) { Log("cannot write " + key_path); return false; }
    }
    core_ = std::make_unique<DeviceCore>(provider_.table(), device_store_.table());
    const Json set = core_->SetDeviceKey(key.handle, key.public_key);
    if (!Ok(set)) { Log("the device key does not match this state directory: " + CanonicalJson(set)); return false; }
    files_ = std::make_unique<FileBlobStore>(options_.state_dir + "/files", options_.files_limit_mb < 0 ? -1 : options_.files_limit_mb * 1024 * 1024);
    hub_ = std::make_unique<PersistentHub>(&crypto_, hub_store_.table(), files_.get());
    HubServerEvents events;
    events.pairing_request = [this](const Json& info) {
      pending_ = S(info, "pairingId");
      Log("PAIRING REQUEST from " + S(info, "name") + " (" + S(info, "platform") + "): check number " + S(info, "checkNumber") + " - it must match the phone's. Type y to approve, n to deny.");
    };
    events.state_changed = [](const std::vector<std::string>& changed, const Json&) { Log("desktop tree changed through the journal: " + std::to_string(changed.size()) + " item(s)"); };
    events.log = [](const std::string& line) { Log(line); };
    events.listening_endpoints = [this]() {  // (SPEC 10.7: where it listens NOW. Its listener is on every address of this computer, so those of its Wi-Fi and Ethernet interfaces that exist at this moment; never the address it
                                             // started with if that is gone, never `--host` as typed, never a VPN's. A self test listens on loopback only, and says so.)
      std::vector<std::string> hosts = options_.self_test ? std::vector<std::string>{"127.0.0.1"} : PrivateAddresses();
      std::vector<std::string> endpoints;
      for (const std::string& h : hosts) endpoints.push_back(h + ":" + std::to_string(port_));
      return endpoints;
    };
    server_ = std::make_unique<HubServer>(&crypto_, hub_.get(), core_.get(), "Crescent dev Hub", events);
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (core_->vault().empty()) {
        const Json created = core_->CreateVault();
        if (!Ok(created)) { Log("could not create the vault: " + CanonicalJson(created)); return false; }
        const Json journaled = hub_->Call("createVault", Arr({*created.Get("record")}), Now());
        if (!Ok(journaled)) { Log("the Hub refused the founding record: " + CanonicalJson(journaled)); return false; }
        server_->Sync(Now());
        const Json kit = server_->CreateRecoveryKit(Now());
        if (Ok(kit)) {
          core_->ConfirmKitSaved();
          Log("A new vault. RECOVERY KIT (the only way back after losing every device; shown once): " + S(kit, "code"));
        }
        Persist();
      } else {
        const Json resumed = server_->Resume(Now());
        Log("vault " + core_->vault() + " opened from " + options_.state_dir + (Ok(resumed) ? "" : " (resume: " + CanonicalJson(resumed) + ")"));
      }
    }
    host_ = options_.host.empty() ? LanAddress() : options_.host;
    port_ = http_.Start(options_.self_test ? "127.0.0.1" : "0.0.0.0", options_.self_test ? 0 : options_.port,
                        [this](const HttpRequest& r, bool continuation) { std::lock_guard<std::mutex> lock(mu_); HttpResponse out = server_->Handle(r, Now(), continuation); Persist(); return out; });
    if (port_ < 0) { Log("could not listen on port " + std::to_string(options_.port)); return false; }
    if (options_.self_test) host_ = "127.0.0.1";
    Log("serving transport v2 on " + std::string(options_.self_test ? "127.0.0.1" : "0.0.0.0") + ":" + std::to_string(port_) + " (route " + host_ + ":" + std::to_string(port_) + ")");
    if (options_.bonjour && !options_.self_test) StartBonjour();
    return true;
  }

  void Stop() {
    http_.Stop();
    if (bonjour_pid_ > 0) { kill(bonjour_pid_, SIGTERM); waitpid(bonjour_pid_, nullptr, 0); bonjour_pid_ = 0; }
  }

  Json NewCode() {
    std::lock_guard<std::mutex> lock(mu_);
    Json routes = Json::MakeArray();
    Json ip = Json::MakeObject(); ip.Set("k", "ip"); ip.Set("host", host_); ip.Set("port", port_);
    routes.Push(ip);
    if (options_.bonjour && !options_.self_test) { Json b = Json::MakeObject(); b.Set("k", "bonjour"); routes.Push(b); }
    const Json code = server_->NewPairingCode(routes, Now());
    Persist();
    return code;
  }
  // A command a test makes as the Hub Mac's own browser would (any ops, as JSON): through the core, then the Hub, so a joined Mac gets it on its next pull.
  void Command(const std::string& json) {
    std::lock_guard<std::mutex> lock(mu_);
    Json command;
    try { command = ParseJson(json); } catch (...) { Log("command: not JSON"); return; }
    const Json r = core_->Command(command);
    server_->Sync(Now());
    Persist();
    Log(Ok(r) ? "command made" : "command refused: " + CanonicalJson(r));
  }
  // The whole replicated tree as one canonical JSON line in a file, for a test to read.
  void Dump(const std::string& file) {
    std::lock_guard<std::mutex> lock(mu_);
    std::ofstream out(file, std::ios::trunc);
    out << CanonicalJson(core_->ViewJson()) << "\n";
    Log("tree written to " + file);
  }
  void PutHubMac() {
    if (options_.hub_mac_profile.empty()) return;
    Json value = Json::MakeObject();
    value.Set("v", 1); value.Set("profile", options_.hub_mac_profile); value.Set("name", options_.hub_mac_name.empty() ? "Dev Hub" : options_.hub_mac_name);
    Json op = Json::MakeObject();
    op.Set("op", "collection.put"); op.Set("collection", "settings"); op.Set("key", "hub.mac"); op.Set("value", value); op.Set("scope", "all");
    Json command = Json::MakeObject();
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "hub-mac");
    command.Set("actor", actor);
    Json ops = Json::MakeArray(); ops.Push(op);
    command.Set("ops", ops);
    std::lock_guard<std::mutex> lock(mu_);
    const Json r = core_->Command(command);
    server_->Sync(Now());
    Persist();
    Log(Ok(r) ? "hub.mac written" : "hub.mac refused: " + CanonicalJson(r));
  }
  void ShowCode() {
    const Json code = NewCode();
    if (!Ok(code)) { Log("no pairing code: " + CanonicalJson(code)); return; }
    const std::string url = S(code, "url");
    if (!options_.code_file.empty()) { std::ofstream out(options_.code_file, std::ios::trunc); out << url << "\n"; }
    Log("PAIRING CODE (valid 10 minutes, one device): " + url);
    if (SafeForShell(url) && std::system("command -v qrencode >/dev/null 2>&1") == 0) {
      const std::string command = "qrencode -t ansiutf8 -m 1 '" + url + "'";
      if (std::system(command.c_str()) != 0) {
        Log("(qrencode failed; paste the code above into any QR generator)");
      }
    } else {
      Log("(install qrencode to see it as a QR code here: brew install qrencode; or paste the code into any QR generator)");
    }
  }

  // Approves or denies the request waiting. Returns false when there is none.
  bool Decide(bool approve) {
    std::string id;
    { std::lock_guard<std::mutex> lock(mu_); id = pending_; pending_.clear(); }
    if (id.empty()) return false;
    std::lock_guard<std::mutex> lock(mu_);
    const Json r = approve ? server_->Approve(id, Now()) : server_->Deny(id, Now());
    Persist();
    Log(std::string(approve ? "approve: " : "deny: ") + (Ok(r) ? "done" : CanonicalJson(r)));
    return true;
  }
  bool HasPending() { std::lock_guard<std::mutex> lock(mu_); return !pending_.empty(); }

  // The devices that can still write, in the order they joined (a member.add or the founding record, less the ones a member.revoke named).
  std::vector<std::pair<std::string, std::string>> ActiveMembers() {
    std::vector<std::pair<std::string, std::string>> members;
    for (const Json& r : core_->chain_records()) {
      const std::string type = S(r, "type"), device = S(r, "device");
      if (type == "vault.create") members.emplace_back(device, "founder");
      else if (type == "member.add") members.emplace_back(device, S(r, "role"));
      else if (type == "member.revoke") members.erase(std::remove_if(members.begin(), members.end(), [&](const auto& m) { return m.first == device; }), members.end());
    }
    return members;
  }
  void Status() {
    std::lock_guard<std::mutex> lock(mu_);
    Log("device " + core_->device_id() + ", vault " + core_->vault() + ", " + CanonicalJson(core_->Status()));
    for (const auto& m : ActiveMembers()) Log("  member " + m.first + " (" + m.second + ")");
  }
  void Revoke(const std::string& prefix) {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<std::string> matches;
    for (const auto& m : ActiveMembers()) if (!prefix.empty() && m.first.rfind(prefix, 0) == 0 && m.first != core_->device_id()) matches.push_back(m.first);
    if (matches.empty()) { Log("no other active device starts with '" + prefix + "' (see status)"); return; }
    if (matches.size() > 1) {
      std::string list;
      for (const std::string& d : matches) list += " " + d;
      Log("'" + prefix + "' matches more than one device:" + list + ": give more of the id");
      return;
    }
    const Json r = server_->Revoke(matches[0], Now());
    Persist();
    Log("revoke " + matches[0] + ": " + (Ok(r) ? "done; the vault key was rotated" : CanonicalJson(r)));
  }

  // Pins a page in the first Space (a Profile and a Space are made first when the vault has none), as the desktop would: a command through the core, then the
  // Hub, so the phone receives it on its next sync.
  std::string Pin(const std::string& url, const std::string& title, const Json* capture = nullptr) {
    std::lock_guard<std::mutex> lock(mu_);
    const Json view = core_->ViewJson();
    std::string space, last_pos;
    for (const Json& n : view.Get("state")->Get("nodes")->items()) if (S(n, "type") == "space" && space.empty()) space = S(n, "id");
    const std::string stamp = std::to_string(Now());
    Json ops = Json::MakeArray();
    if (space.empty()) {
      Json prof = Json::MakeObject(); prof.Set("name", "Personal");
      Json home = Json::MakeObject(); home.Set("name", "Home");
      ops.Push(Op("node.create", {{"id", Json("dev-profile")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("i")}, {"meta", prof}}));
      ops.Push(Op("node.create", {{"id", Json("dev-space")}, {"type", Json("space")}, {"parent", Json("dev-profile")}, {"pos", Json("i")}, {"meta", home}}));
      space = "dev-space";
    } else {
      for (const Json& n : view.Get("state")->Get("nodes")->items()) if (S(n, "parent") == space && S(n, "pos") > last_pos) last_pos = S(n, "pos");
    }
    Json content = Json::MakeObject(); content.Set("url", url); content.Set("title", title.empty() ? url : title);
    const std::string pos = PosBetween(last_pos.empty() ? nullptr : &last_pos, nullptr, "devhub1");
    Json create = Op("node.create", {{"id", Json("pin-" + stamp)}, {"type", Json("pin")}, {"parent", Json(space)}, {"pos", Json(pos)}, {"content", content}});
    if (capture) create.Set("capture", *capture);
    ops.Push(std::move(create));
    const Json r = core_->Command(Cmd(("dev-pin-" + stamp).c_str(), ops));
    server_->Sync(Now());
    Persist();
    Log(Ok(r) ? "pinned " + url + " in " + space + " (the phone gets it on its next sync)" : "could not pin: " + CanonicalJson(r));
    return Ok(r) ? "pin-" + stamp : std::string();
  }
  // Pins a page with a saved copy (SPEC 6.9): a sealed file straight into the Hub's files (this device is not a member-role device, so it is not put through the Hub's call, and the Hub keeps no
  // note of when: its first sweep counts as the put), and a pin that names it. Returns the pin's id.
  std::string SavePin(const std::string& url, const std::string& title) {
    const Bytes page = ToBytes("<!doctype html><html><head><meta charset=\"utf-8\"><title>Saved</title></head><body><p>A page saved on the desktop: " + url + "</p></body></html>");
    const SealedFile sealed = SealFile(crypto_, core_->vault(), page);
    if (!files_->Put(sealed.hash, sealed.sealed)) { Log("the Hub has no room for the file"); return std::string(); }
    Json capture = Json::MakeObject();
    capture.Set("hash", sealed.hash); capture.Set("bytes", sealed.bytes); capture.Set("key", sealed.key); capture.Set("capturedAt", Now()); capture.Set("mode", "page");
    const std::string id = Pin(url, title, &capture);
    if (!id.empty()) Log("its file is " + sealed.hash.substr(0, 12));
    return id;
  }
  // Takes the saved copy off a pin (the pin is the first whose id starts with `prefix`): its file is named by nothing from then on.
  void Unsave(const std::string& prefix) {
    std::lock_guard<std::mutex> lock(mu_);
    const Json view = core_->ViewJson();
    std::string id;
    for (const Json& n : view.Get("state")->Get("nodes")->items())
      if (!prefix.empty() && S(n, "type") == "pin" && S(n, "id").rfind(prefix, 0) == 0) { id = S(n, "id"); break; }
    if (id.empty()) { Log("no pin starts with " + prefix); return; }
    Json ops = Json::MakeArray();
    ops.Push(Op("node.setCapture", {{"id", Json(id)}, {"capture", Json()}}));
    const Json r = core_->Command(Cmd(("dev-unsave-" + std::to_string(Now())).c_str(), ops));
    server_->Sync(Now());
    Persist();
    Log(Ok(r) ? "took the saved copy off " + id : "could not: " + CanonicalJson(r));
  }
  // The sweep of the files no node names (SPEC 8.8): the very function the desktop Hub runs (desktop.h SweepFiles), on this Hub's journal, notes and files.
  Json Sweep(bool quiet = false) {
    std::lock_guard<std::mutex> lock(mu_);
    const Json r = SweepFiles(*core_, *server_, *hub_, files_.get(), device_store_.table(), Now());
    Persist();
    if (!quiet) Log("sweep: " + CanonicalJson(r));
    return r;
  }
  // Lets whole days pass the way the desktop Hub would see them: the clock runs on six hours at a time and the Hub sweeps at each step (the schedule of publisher.h). Returns the last answer.
  Json Pass(int64_t days) {
    Json last = Json::MakeObject();
    for (int64_t step = 0; step < days * 4; ++step) {
      g_clock_offset_ms.fetch_add(6LL * 3600 * 1000);
      last = Sweep(true);
    }
    Log("let " + std::to_string(days) + " day(s) pass, sweeping every 6 hours: " + CanonicalJson(last));
    return last;
  }
  // The files the Hub keeps, with what it has observed of each: how long since it was last put, and how long no node has named it (observed time, not dates).
  void Files() {
    std::lock_guard<std::mutex> lock(mu_);
    auto days = [](int64_t ms) { return std::to_string(ms / 86400000) + "d" + std::to_string(ms / 3600000 % 24) + "h"; };
    for (const auto& f : files_->List()) {
      const BlobNote note = hub_->hub().BlobNoteOf(f.first);
      Log("file " + f.first.substr(0, 12) + " " + std::to_string(f.second) + " bytes, last put " + days(note.age_ms) + " ago, " + (note.unnamed ? "no node has named it for " + days(note.unnamed_ms) : std::string("named, or not looked at yet")));
    }
  }
  // Moves the Hub's clock on by whole days in one jump, with no sweep on the way: the next sweep counts at most 12 hours of it (hub.h kFileSweepMaxStepMs).
  void Clock(int64_t days) {
    g_clock_offset_ms.fetch_add(days * 86400000LL);
    Log("the Hub's clock is " + std::to_string(g_clock_offset_ms.load() / 86400000) + " day(s) ahead of the system's");
  }
  // Snoozes a pin for some minutes (0: wakes it), as the desktop's Remind me does: its content again, with or without `snooze`
  // (SPEC 6.1). The pin is the first whose id starts with `prefix`.
  void Snooze(const std::string& prefix, int64_t minutes) {
    std::lock_guard<std::mutex> lock(mu_);
    const Json view = core_->ViewJson();
    const Json* pin = nullptr;
    for (const Json& n : view.Get("state")->Get("nodes")->items())
      if (!prefix.empty() && S(n, "type") == "pin" && S(n, "id").rfind(prefix, 0) == 0) { pin = &n; break; }
    if (!pin || !pin->Get("content")) { Log("no pin starts with " + prefix); return; }
    Json content = Json::MakeObject();
    for (const char* key : {"url", "title", "icon"}) if (const Json* v = pin->Get("content")->Get(key)) content.Set(key, *v);
    if (minutes > 0) content.Set("snooze", Json(Now() + minutes * 60000));
    const std::string stamp = std::to_string(Now());
    Json ops = Json::MakeArray();
    ops.Push(Op("node.setContent", {{"id", Json(S(*pin, "id"))}, {"content", content}}));
    const Json r = core_->Command(Cmd(("dev-snooze-" + stamp).c_str(), ops));
    server_->Sync(Now());
    Persist();
    Log(Ok(r) ? (minutes > 0 ? "snoozed " + S(*pin, "id") + " for " + std::to_string(minutes) + " min" : "woke " + S(*pin, "id")) : "could not snooze: " + CanonicalJson(r));
  }

  // The replicated tree as this desktop holds it: Profiles, Spaces, folders, pins, with their names, indented.
  void Tree() {
    std::lock_guard<std::mutex> lock(mu_);
    const Json view = core_->ViewJson();
    const Json::Array& nodes = view.Get("state")->Get("nodes")->items();
    std::function<void(const std::string&, int)> walk = [&](const std::string& parent, int depth) {
      std::vector<const Json*> kids;
      for (const Json& n : nodes) if (S(n, "parent") == parent) kids.push_back(&n);
      std::sort(kids.begin(), kids.end(), [](const Json* a, const Json* b) { return S(*a, "pos") < S(*b, "pos"); });
      for (const Json* n : kids) {
        const Json* meta = n->Get("meta");
        const Json* content = n->Get("content");
        std::string label = meta ? S(*meta, "name") : content ? S(*content, "title") + "  " + S(*content, "url") : std::string();
        if (const Json* snooze = content ? content->Get("snooze") : nullptr; snooze && snooze->is_int()) {
          const int64_t left = snooze->as_int() - Now();
          label += left > 0 ? "  [snoozed " + std::to_string((left + 59999) / 60000) + "m]" : "  [due]";
        }
        Log(std::string(static_cast<size_t>(depth) * 2 + 2, ' ') + S(*n, "type") + " " + S(*n, "id") + (label.empty() ? "" : "  " + label));
        walk(S(*n, "id"), depth + 1);
      }
    };
    Log("tree (cursor " + std::to_string(IntOf(core_->Status(), "cursor")) + "):");
    walk("root", 0);
  }

  // The tree the desktop holds, as a hash and a count, for the self-test.
  std::string Hash() { std::lock_guard<std::mutex> lock(mu_); return S(core_->StateHash(true), "hash"); }
  Json Command(const Json& command) { std::lock_guard<std::mutex> lock(mu_); const Json r = core_->Command(command); server_->Sync(Now()); Persist(); return r; }
  int port() const { return port_; }
  const std::string& host() const { return host_; }
  OpenSslCrypto* provider() { return &provider_; }
  const std::string& state_dir() const { return options_.state_dir; }
  DeviceCore* core() { return core_.get(); }
  Json NodeJson(const std::string& id) { std::lock_guard<std::mutex> lock(mu_); return core_->NodeJson(id); }
  FileBlobStore* files() { return files_.get(); }

 private:
  void Persist() {
    // a change that is not on disk is not acknowledged: stop rather than tell a phone something a restart would forget
    if (!SaveState(device_store_, hub_store_, state_path_)) { Log("CANNOT SAVE THE STATE to " + state_path_ + ": stopping, so nothing is acknowledged that a restart would lose"); std::fflush(stdout); std::_Exit(1); }
  }
  void StartBonjour() {
    const Json txt = BonjourTxt(crypto_, core_->vault(), core_->device_id());
    std::vector<std::string> args = {"dns-sd", "-R", "Crescent dev Hub", "_crescent-hub._tcp", "local", std::to_string(port_)};
    for (const auto& member : txt.members()) args.push_back(member.first + "=" + (member.second.is_string() ? member.second.as_string() : std::to_string(member.second.as_int())));
    std::vector<char*> argv;
    for (std::string& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    bonjour_pid_ = fork();
    if (bonjour_pid_ == 0) {
      if (freopen("/dev/null", "w", stdout) == nullptr) _exit(126);
      execvp("dns-sd", argv.data());
      _exit(127);
    }
    Log("Bonjour: advertising _crescent-hub._tcp (dns-sd pid " + std::to_string(bonjour_pid_) + "); macOS asks the phone, not this machine, for Local Network access");
  }

  Options options_;
  OpenSslCrypto provider_;
  Crypto crypto_;
  MemoryStore device_store_, hub_store_;
  std::string state_path_;
  std::unique_ptr<DeviceCore> core_;
  std::unique_ptr<FileBlobStore> files_;
  std::unique_ptr<PersistentHub> hub_;
  std::unique_ptr<HubServer> server_;
  HttpServer http_;
  std::mutex mu_;
  std::string pending_, host_;
  int port_ = -1;
  pid_t bonjour_pid_ = 0;
};

// A fake phone pairs with the Hub on 127.0.0.1 and the two sync both ways; then the Hub's files are read again and agree.
int SelfTest(DevHub* hub, std::atomic<bool>* quit) {
  int failures = 0;
  auto check = [&](bool ok, const std::string& what) { std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) ++failures; };
  OpenSslCrypto* provider = hub->provider();
  Crypto crypto(provider->table());
  MemoryStore phone_store;
  DeviceCore phone(provider->table(), phone_store.table());
  const KeyPair key = crypto.Generate();
  phone.SetDeviceKey(key.handle, key.public_key);
  const int port = hub->port();
  HubClient client(&crypto, &phone, [port](const HttpRequest& r) { return HttpCall("127.0.0.1", port, r); }, Now);
  const Json code = hub->NewCode();
  check(Ok(code), "the Hub shows a pairing code");
  const Json started = client.PairStart(S(code, "url"), "Self-test phone", "ios");
  check(Ok(started) && S(started, "state") == "pending", "the phone sends its request and is told to wait for the person");
  Json done;
  for (int i = 0; i < 100; ++i) {
    if (hub->HasPending()) hub->Decide(true);
    done = client.PairPoll();
    if (Ok(done) && S(done, "state") == "approved") break;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  check(Ok(done) && S(done, "state") == "approved" && S(phone.Status(), "role") == "member", "the desktop approves and the phone becomes a member");
  Json prof = Json::MakeObject(); prof.Set("name", "Personal");
  Json space = Json::MakeObject(); space.Set("name", "Home");
  const Json made = hub->Command(Cmd("dev-1", Arr({Op("node.create", {{"id", Json("prof")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("i")}, {"meta", prof}}),
                                                  Op("node.create", {{"id", Json("home")}, {"type", Json("space")}, {"parent", Json("prof")}, {"pos", Json("i")}, {"meta", space}})})));
  check(Ok(made), "the desktop makes a Profile and a Space");
  check(Ok(client.Sync()), "the phone syncs and receives them");
  Json content = Json::MakeObject(); content.Set("url", "https://example.com/"); content.Set("title", "From the phone");
  const Json pinned = phone.Command(Cmd("dev-2", Arr({Op("node.create", {{"id", Json("pin1")}, {"type", Json("pin")}, {"parent", Json("home")}, {"pos", Json("a")}, {"content", content}})})));
  check(Ok(pinned), "the phone pins a page");
  const Json sent = client.Sync();
  check(Ok(sent) && sent.Get("complete") && sent.Get("complete")->as_bool(), "and sends it");
  check(hub->Hash() == S(phone.StateHash(true), "hash"), "both hold the same tree");
  hub->Pin("https://example.com/from-desktop", "From the desktop");
  check(Ok(client.Sync()) && hub->Hash() == S(phone.StateHash(true), "hash"), "a pin made on the desktop reaches the phone");
  // a snapshot from the phone (SPEC 6.9, 8.8): the sealed file goes up first, then the pin that names it
  const Bytes page = ToBytes("<!doctype html><html><head><meta charset=\"utf-8\"><title>Saved</title></head><body><p>A page saved on the phone.</p></body></html>");
  const SealedFile sealed = SealFile(crypto, phone.vault(), page);
  const Json put = client.PutFile(sealed.hash, sealed.sealed);
  check(Ok(put) && put.Get("stored") && put.Get("stored")->as_bool(), "the phone puts a sealed file on the Hub");
  check(Ok(client.PutFile(sealed.hash, sealed.sealed)) && !client.PutFile(sealed.hash, sealed.sealed).Get("stored")->as_bool(), "putting it again is acknowledged, not stored twice");
  Bytes wrong = sealed.sealed; wrong.back() ^= 1;
  check(S(client.PutFile(sealed.hash, wrong), "error") == "BLOB_MISMATCH", "bytes that are not the hash are refused");
  Json capture = Json::MakeObject();
  capture.Set("hash", sealed.hash); capture.Set("bytes", sealed.bytes); capture.Set("key", sealed.key); capture.Set("capturedAt", Now()); capture.Set("mode", "page");
  Json saved = Json::MakeObject(); saved.Set("url", "https://example.com/saved"); saved.Set("title", "Saved");
  Json create = Op("node.create", {{"id", Json("snap1")}, {"type", Json("pin")}, {"parent", Json("home")}, {"pos", Json("b")}, {"content", saved}});
  create.Set("capture", capture);
  check(Ok(phone.Command(Cmd("dev-3", Arr({create})))) && Ok(client.Sync()), "the phone pins the snapshot");
  const Json arrived = hub->NodeJson("snap1");
  const Json* node = arrived.Get("node");
  check(node && node->Get("capture") && *node->Get("capture") == capture, "the desktop holds the pin with its capture");
  Bytes fetched;
  check(Ok(client.GetFile(sealed.hash, &fetched)) && OpenFile(crypto, phone.vault(), capture, fetched) == page, "the file comes back and opens to the page");
  const Json listed = client.ListFiles();
  check(Ok(listed) && listed.Get("blobs")->items().size() == 1 && hub->files()->Has(sealed.hash), "the Hub lists it, and keeps it in its files directory");
  check(hub->Hash() == S(phone.StateHash(true), "hash"), "both hold the same tree, capture included");
  // the sweep of files nothing names (SPEC 8.8), through the function the desktop Hub runs: kept while a node names the file, however long; 30 days of sweeps after nothing does, gone; a clock that
  // jumps shortens nothing; a device that still has the file puts it back
  {
    const Json named = hub->Sweep();
    check(Ok(named) && IntOf(named, "stored") == 1 && IntOf(named, "unnamed") == 0 && IntOf(named, "deleted") == 0, "the sweep keeps a file a node names");
    check(Ok(hub->Pass(60)) && hub->files()->Has(sealed.hash), "even two months later");
    hub->Unsave("snap1");
    {
      const Json after = hub->NodeJson("snap1");
      const Json* node = after.Get("node");
      const Json* capture = node ? node->Get("capture") : nullptr;
      check(node && (!capture || capture->is_null()), "the pin lost its saved copy");
    }
    const Json found = hub->Sweep();
    check(Ok(found) && IntOf(found, "unnamed") == 1 && IntOf(found, "deleted") == 0 && hub->files()->Has(sealed.hash), "an unnamed file is only noted at first");
    hub->Clock(40);
    check(Ok(hub->Sweep()) && hub->files()->Has(sealed.hash), "a clock that jumps 40 days forward deletes nothing");
    check(Ok(hub->Pass(29)) && hub->files()->Has(sealed.hash), "and 29 more days of sweeps keep it (29 and a half days seen)");
    const Json gone = hub->Pass(1);
    check(Ok(gone) && !hub->files()->Has(sealed.hash), "30 days seen: deleted");
    check(Ok(client.PutFile(sealed.hash, sealed.sealed)) && hub->files()->Has(sealed.hash), "a device that still has it puts it back");
    check(Ok(client.Sync()), "(and syncs on)");
  }
  // a file over 12 MiB is refused from its declared length, before its body is read
  {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    std::string answer;
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0) {
      const std::string head = "PUT /v2/blob/" + std::string(64, 'a') + " HTTP/1.1\r\nHost: x\r\nContent-Length: 20000000\r\n\r\n";
      (void)!write(fd, head.data(), head.size());
      char buffer[512];
      pollfd p{fd, POLLIN, 0};
      if (poll(&p, 1, 5000) > 0) {
        const ssize_t n = read(fd, buffer, sizeof buffer);
        if (n > 0) answer.assign(buffer, static_cast<size_t>(n));
      }
    }
    close(fd);
    check(answer.rfind("HTTP/1.1 413", 0) == 0, "a 20 MB file is refused (413) before its body is sent");
  }
  hub->Tree();
  // restart: read the files again
  hub->Stop();
  MemoryStore device_again, hub_again;
  const bool loaded = LoadState(&device_again, &hub_again, hub->state_dir() + "/state.json");
  DeviceCore reopened(provider->table(), device_again.table());
  reopened.SetDeviceKey(hub->core()->key_handle(), hub->core()->public_key());
  check(loaded && reopened.vault() == hub->core()->vault() && S(reopened.StateHash(true), "hash") == hub->Hash(), "a restart from the saved file keeps the vault and the tree");
  FileBlobStore files_again(hub->state_dir() + "/files");
  check(files_again.Has(sealed.hash) && files_again.Get(sealed.hash) == sealed.sealed, "and the file");
  // a link under a hash's name is not a file of the store's: not served, and replaced by the real file
  {
    namespace fs = std::filesystem;
    const fs::path dir = hub->state_dir() + "/files";
    const fs::path other = dir / "elsewhere.txt";
    { std::ofstream(other) << "some other file"; }
    fs::remove(dir / sealed.hash);
    fs::create_symlink(other, dir / sealed.hash);
    check(!files_again.Has(sealed.hash) && !files_again.Get(sealed.hash), "a link under a file's name is not the file");
    check(files_again.Put(sealed.hash, sealed.sealed) && fs::symlink_status(dir / sealed.hash).type() == fs::file_type::regular &&
              files_again.Get(sealed.hash) == sealed.sealed && std::ifstream(other).good(),
          "putting the file replaces the link, not what it points to");
    // a link planted at the temporary name: the write doesn't follow it
    fs::remove(dir / sealed.hash);
    fs::create_symlink(other, dir / (sealed.hash + ".partial"));
    std::string kept;
    check(files_again.Put(sealed.hash, sealed.sealed) && files_again.Get(sealed.hash) == sealed.sealed &&
              (std::getline(std::ifstream(other), kept), kept == "some other file"),
          "a link at the temporary name is neither written through nor kept");
    fs::remove(other);
  }
  quit->store(true);
  std::printf("%s\n", failures == 0 ? "SELF TEST OK" : "SELF TEST FAILED");
  return failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  Options options;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--state" && i + 1 < argc) options.state_dir = argv[++i];
    else if (a == "--host" && i + 1 < argc) options.host = argv[++i];
    else if (a == "--port" && i + 1 < argc) options.port = std::atoi(argv[++i]);
    else if (a == "--auto-approve") options.auto_approve = true;
    else if (a == "--hub-mac-profile" && i + 1 < argc) options.hub_mac_profile = argv[++i];
    else if (a == "--hub-mac-name" && i + 1 < argc) options.hub_mac_name = argv[++i];
    else if (a == "--code-file" && i + 1 < argc) options.code_file = argv[++i];
    else if (a == "--no-bonjour") options.bonjour = false;
    else if (a == "--self-test") options.self_test = true;
    else if (a == "--files-limit-mb" && i + 1 < argc) options.files_limit_mb = std::atoll(argv[++i]);
    else { std::fprintf(stderr, "usage: %s --state DIR [--host IP] [--port N] [--auto-approve] [--no-bonjour] [--files-limit-mb N] [--hub-mac-profile ID --hub-mac-name NAME] [--code-file FILE] | --self-test\n", argv[0]); return 2; }
  }
  signal(SIGPIPE, SIG_IGN);
  bool temporary_state = false;
  if (options.self_test && options.state_dir.empty()) {
    char tmpl[] = "/tmp/crescent-dev-hub-XXXXXX";
    if (!mkdtemp(tmpl)) { std::perror("mkdtemp"); return 1; }
    options.state_dir = tmpl;
    temporary_state = true;
  }
  if (options.state_dir.empty()) { std::fprintf(stderr, "--state DIR is required (the vault, the paired devices and the device key live there)\n"); return 2; }
  if (options.self_test) options.auto_approve = true;
  DevHub hub(options);
  if (!hub.Start()) return 1;
  std::atomic<bool> quit{false};
  if (options.self_test) {
    std::printf("self test, state in %s\n", options.state_dir.c_str());
    const int rc = SelfTest(&hub, &quit);
    hub.Stop();
    if (temporary_state) { std::error_code ignored; std::filesystem::remove_all(options.state_dir, ignored); }  // the directory this run made, and nothing else
    return rc;
  }
  hub.PutHubMac();
  hub.ShowCode();
  Log("Commands: y / n (pairing request), pair (new code), pin <url> [title], savepin <url> [title], unsave <pin id prefix>, sweep, files, run <days>, clock <days>, snooze <pin id prefix> <minutes>, wake <pin id prefix>, tree, status, revoke <device id prefix>, quit");
  std::string typed;
  while (!quit.load()) {
    if (options.auto_approve && hub.HasPending()) hub.Decide(true);
    // Read by hand: a line std::cin had already buffered would wait for the next input, because poll() does not see it.
    const size_t end = typed.find('\n');
    if (end == std::string::npos) {
      pollfd p{0, POLLIN, 0};
      if (poll(&p, 1, 200) <= 0) continue;
      char buffer[65536];
      const ssize_t n = read(0, buffer, sizeof buffer);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) break;  // end of input: stay up only while there is a terminal
      typed.append(buffer, static_cast<size_t>(n));
      continue;
    }
    const std::string line = typed.substr(0, end);
    typed.erase(0, end + 1);
    if (line == "y" || line == "approve") { if (!hub.Decide(true)) Log("no pairing request is waiting"); }
    else if (line == "n" || line == "deny") { if (!hub.Decide(false)) Log("no pairing request is waiting"); }
    else if (line == "pair") hub.ShowCode();
    else if (line == "status") hub.Status();
    else if (line == "tree") hub.Tree();
    else if (line == "sweep") hub.Sweep();
    else if (line == "files") hub.Files();
    else if (line.rfind("clock ", 0) == 0) hub.Clock(std::atoll(line.c_str() + 6));
    else if (line.rfind("run ", 0) == 0) hub.Pass(std::atoll(line.c_str() + 4));
    else if (line.rfind("unsave ", 0) == 0) hub.Unsave(line.substr(7));
    else if (line.rfind("savepin ", 0) == 0) {
      std::istringstream in(line.substr(8));
      std::string url, title;
      in >> url;
      std::getline(in, title);
      if (!title.empty() && title[0] == ' ') title.erase(0, 1);
      hub.SavePin(url, title);
    }
    else if (line.rfind("pin ", 0) == 0) {
      std::istringstream in(line.substr(4));
      std::string url, title;
      in >> url;
      std::getline(in, title);
      if (!title.empty() && title[0] == ' ') title.erase(0, 1);
      hub.Pin(url, title);
    }
    else if (line.rfind("command ", 0) == 0) hub.Command(line.substr(8));
    else if (line.rfind("dump ", 0) == 0) hub.Dump(line.substr(5));
    else if (line.rfind("revoke ", 0) == 0) hub.Revoke(line.substr(7));
    else if (line.rfind("snooze ", 0) == 0) {
      std::istringstream in(line.substr(7));
      std::string prefix; int64_t minutes = 0;
      in >> prefix >> minutes;
      if (prefix.empty() || minutes <= 0) Log("snooze <pin id prefix> <minutes>"); else hub.Snooze(prefix, minutes);
    }
    else if (line.rfind("wake ", 0) == 0) hub.Snooze(line.substr(5), 0);
    else if (line == "quit" || line == "exit") break;
    else if (!line.empty()) Log("commands: y, n, pair, pin <url> [title], savepin <url> [title], unsave <pin id prefix>, sweep, files, run <days>, clock <days>, snooze <pin id prefix> <minutes>, wake <pin id prefix>, tree, status, revoke <device id prefix>, quit");
  }
  hub.Stop();
  return 0;
}
