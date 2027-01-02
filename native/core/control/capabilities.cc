// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/capabilities.h"

#include <algorithm>
#include <array>
#include <exception>
#include <utility>

#include "native/core/control/protocol.h"

namespace crescent::control {

namespace {

using enum CapabilityDefault;

constexpr auto kCapabilities = std::to_array<CapabilityInfo>({
    {"status", kGranted, false, "status, instances, commands list, mode list, log"},
    {"config.reload", kGranted, false, "config reload"},
    {"structure.read", kGranted, false, "Spaces, folders and pins by name and structure, without a pin's address or title"},
    {"open", kGranted, false, "open an address in a new tab; the tabs of a session, closing those it opened"},
    {"spaces.write", kGranted, false, "create a Space, switch Space"},
    {"pins.add", kGranted, false, "add a pin, create a folder"},
    {"commands.safe", kGranted, false, "commands run for ids of class safe; mode set"},
    {"tabs.read", kPrompt, false, "the addresses and titles of tabs and pins"},
    {"tabs.close", kPrompt, false, "close and archive tabs the person had open"},
    {"tabs.adopt", kPrompt, false, "hand one tab the person has open to a page session"},
    {"organize", kPrompt, false, "move tabs, pins and folders; mute"},
    {"commands.all", kPrompt, false, "commands run for ids of class ask"},
    {"mods.add", kPrompt, false, "mods add and mods update: put a mod where a person reviews it"},
    {"page.read", kPrompt, true, "see a site's pages and take pictures of them"},
    {"page.act", kPrompt, true, "also click, type and submit on a site's pages"},
    {"page.record", kPrompt, false, "record start: film pages into a video file"},
    {"record.control", kGranted, false, "pause, name a moment of, stop and finish a recording a script was allowed to start"},
    {"page.isolated", kGranted, false, "every page verb, and eval, in a throwaway session"},
});

constexpr auto kNever = std::to_array<NeverItem>({
    {"cookies", "cookies are never read or written"},
    {"passwords", "passwords are never read"},
    {"autofill", "autofill and payment data are never read"},
    {"sync_keys", "sync keys are never read"},
    {"recovery_kit", "the Recovery Kit is never read"},
    {"account", "account verbs do not exist on this channel"},
    {"sync", "sync verbs do not exist on this channel"},
    {"profile.create", "a Profile is created by the person"},
    {"profile.delete", "a Profile is deleted by the person"},
    {"extensions.install", "an extension is installed by the person"},
    {"history", "browsing history is never read"},
    {"grants", "only the person edits what a script may do"},
    {"approve_code", "code is approved by the person in Crescent's own window"},
    {"chrome_pages", "the browser's own pages are never read or driven"},
    {"raw_protocol", "no caller sends a protocol message of its own"},
});

constexpr auto kUnsupportedWords = std::to_array<std::string_view>({
    "cookies", "storage", "network", "set headers", "set credentials", "state", "auth", "clipboard", "--cdp", "--profile <path>", "connect", "trace", "stream",
    "chat",
});

constexpr size_t kMaxGrants = 4096;
constexpr size_t kMaxTableBytes = size_t{1} << 20;

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

bool IsLowerOrDigit(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

bool ValidHost(std::string_view host) {
  if (host.empty() || host.size() > 253 || host.front() == '.' || host.find("..") != std::string_view::npos) return false;
  return std::all_of(host.begin(), host.end(), [](char c) { return IsLowerOrDigit(c) || c == '-' || c == '.' || c == '_'; });
}

bool ValidIpv6(std::string_view inside) {
  if (inside.find(':') == std::string_view::npos) return false;
  return std::all_of(inside.begin(), inside.end(), [](char c) { return IsLowerOrDigit(c) || c == ':' || c == '.'; });
}

bool ValidActor(std::string_view actor) {
  constexpr std::string_view kPrefix = "script:";
  if (!actor.starts_with(kPrefix)) return false;
  const std::string_view name = actor.substr(kPrefix.size());
  return !name.empty() && name.size() <= 64 && std::all_of(name.begin(), name.end(), [](char c) { return IsLowerOrDigit(c) || c == '-' || c == '_'; });
}

bool ValidGrant(const Grant& grant) {
  const std::optional<Capability> capability = ParseCapability(grant.cap);
  if (!capability || !ValidActor(grant.actor)) return false;
  if (grant.profile.size() > 128 || grant.since.size() > 64) return false;
  // A stored grant is an "always" grant: a table that holds one the prompt never offers was not written by the browser.
  return ScopeOffered(*capability, GrantScope::kAlways);
}

}  // namespace

std::span<const CapabilityInfo> Capabilities() { return kCapabilities; }

const CapabilityInfo* FindCapability(std::string_view name) {
  for (const CapabilityInfo& capability : kCapabilities) {
    if (capability.name == name) return &capability;
  }
  return nullptr;
}

std::optional<Capability> ParseCapability(std::string_view text) {
  const size_t colon = text.find(':');
  const CapabilityInfo* info = FindCapability(text.substr(0, colon));
  const bool per_tab = info && info->name == kAdoptCapability;
  if (!info || (info->per_site || per_tab) != (colon != std::string_view::npos)) return std::nullopt;
  Capability capability{std::string(info->name), std::string(), std::string()};
  if (per_tab) {
    const std::string_view tab = text.substr(colon + 1);
    const auto plain = [](char c) { return IsLowerOrDigit(c) || (c >= 'A' && c <= 'Z') || c == '-' || c == '_'; };
    if (tab.empty() || tab.size() > kMaxCapabilityTab || !std::all_of(tab.begin(), tab.end(), plain)) return std::nullopt;
    capability.tab = std::string(tab);
  } else if (info->per_site) {
    const std::string_view site = text.substr(colon + 1);
    const std::optional<std::string> normalized = NormalizeSite(site);
    if (!normalized || *normalized != site) return std::nullopt;
    capability.site = *normalized;
  }
  return capability;
}

std::optional<std::string> NormalizeSite(std::string_view address) {
  const size_t colon = address.find("://");
  if (colon == std::string_view::npos) return std::nullopt;
  const std::string scheme = Lower(address.substr(0, colon));
  if (scheme != "http" && scheme != "https") return std::nullopt;
  std::string_view authority = address.substr(colon + 3);
  // A browser reads "\" as "/" in these addresses, so the host ends there too.
  authority = authority.substr(0, authority.find_first_of("/?#\\"));
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) authority.remove_prefix(at + 1);
  const std::string lowered = Lower(authority);
  std::string_view host = lowered;
  std::string_view port;
  if (host.starts_with('[')) {
    const size_t close = host.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    if (!ValidIpv6(host.substr(1, close - 1))) return std::nullopt;
    const std::string_view after = host.substr(close + 1);
    if (!after.empty() && after.front() != ':') return std::nullopt;
    host = host.substr(0, close + 1);
    if (!after.empty()) port = after.substr(1);
  } else {
    if (const size_t separator = host.find(':'); separator != std::string_view::npos) {
      port = host.substr(separator + 1);
      host = host.substr(0, separator);
    }
    if (!ValidHost(host)) return std::nullopt;
  }
  unsigned long number = 0;
  for (const char c : port) {
    if (c < '0' || c > '9') return std::nullopt;
    number = number * 10 + static_cast<unsigned long>(c - '0');
    if (number > 65535) return std::nullopt;
  }
  std::string site = scheme + "://" + std::string(host);
  const unsigned long usual = scheme == "http" ? 80 : 443;
  if (!port.empty() && number != usual) site += ":" + std::to_string(number);
  return site;
}

std::span<const NeverItem> NeverList() { return kNever; }

bool IsNeverAllowed(std::string_view id) {
  return std::any_of(kNever.begin(), kNever.end(), [id](const NeverItem& item) { return item.id == id; });
}

std::span<const std::string_view> UnsupportedPageWords() { return kUnsupportedWords; }

bool ScopeOffered(const Capability& capability, GrantScope scope) {
  if (!capability.tab.empty()) return scope == GrantScope::kThisTime;
  // A film shows whatever the person goes to while it runs.
  return scope != GrantScope::kAlways || (capability.site.empty() && capability.name != "page.record");
}

Grant::Grant() = default;
Grant::Grant(std::string actor, std::string cap, std::string profile, std::string since)
    : actor(std::move(actor)), cap(std::move(cap)), profile(std::move(profile)), since(std::move(since)) {}
Grant::Grant(const Grant&) = default;
Grant& Grant::operator=(const Grant&) = default;
Grant::Grant(Grant&&) = default;
Grant& Grant::operator=(Grant&&) = default;
Grant::~Grant() = default;

GrantTable::GrantTable() = default;
GrantTable::GrantTable(const GrantTable&) = default;
GrantTable& GrantTable::operator=(const GrantTable&) = default;
GrantTable::GrantTable(GrantTable&&) = default;
GrantTable& GrantTable::operator=(GrantTable&&) = default;
GrantTable::~GrantTable() = default;

bool MayEditGrants(const command::Actor& by) { return by.type == command::ActorType::kUser; }

std::optional<GrantTable> GrantTable::Parse(std::string_view text) {
  if (text.size() > kMaxTableBytes) return std::nullopt;
  Json value;
  try {
    crescent::sync::ParseOptions options;
    options.strict_keys = false;  // fields are only ever added
    value = crescent::sync::ParseJson(std::string(text), options);
  } catch (const std::exception&) {
    return std::nullopt;
  }
  if (!value.is_object()) return std::nullopt;
  const Json* v = value.Get("v");
  const Json* grants = value.Get("grants");
  if (!v || !v->is_int() || v->as_int() != 1 || !grants || !grants->is_array() || grants->items().size() > kMaxGrants) return std::nullopt;
  GrantTable table;
  for (const Json& item : grants->items()) {
    if (!item.is_object()) return std::nullopt;
    Grant grant;
    const Json* actor = item.Get("actor");
    const Json* cap = item.Get("cap");
    const Json* profile = item.Get("profile");
    const Json* since = item.Get("since");
    if (!actor || !actor->is_string() || !cap || !cap->is_string() || (profile && !profile->is_string()) || !since || !since->is_string()) return std::nullopt;
    grant.actor = actor->as_string();
    grant.cap = cap->as_string();
    if (profile) grant.profile = profile->as_string();
    grant.since = since->as_string();
    if (!ValidGrant(grant)) return std::nullopt;
    table.grants_.push_back(std::move(grant));
  }
  return table;
}

std::string GrantTable::Serialize() const {
  Json grants = Json::MakeArray();
  for (const Grant& grant : grants_) {
    Json item = Json::MakeObject();
    item.Set("actor", grant.actor);
    item.Set("cap", grant.cap);
    if (!grant.profile.empty()) item.Set("profile", grant.profile);
    item.Set("since", grant.since);
    grants.Push(std::move(item));
  }
  Json table = Json::MakeObject();
  table.Set("v", 1);
  table.Set("grants", std::move(grants));
  std::string out;
  if (!WriteJson(table, &out)) out.clear();
  return out;
}

bool GrantTable::Add(const command::Actor& by, const Grant& grant) {
  if (!MayEditGrants(by) || !ValidGrant(grant) || grants_.size() >= kMaxGrants) return false;
  for (const Grant& existing : grants_) {
    if (existing.actor == grant.actor && existing.cap == grant.cap && existing.profile == grant.profile) return true;
  }
  grants_.push_back(grant);
  return true;
}

bool GrantTable::Remove(const command::Actor& by, std::string_view actor, std::string_view cap, std::string_view profile) {
  if (!MayEditGrants(by)) return false;
  const auto last = std::remove_if(grants_.begin(), grants_.end(),
                                   [&](const Grant& grant) { return grant.actor == actor && grant.cap == cap && grant.profile == profile; });
  if (last == grants_.end()) return false;
  grants_.erase(last, grants_.end());
  return true;
}

}  // namespace crescent::control
