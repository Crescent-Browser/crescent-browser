// Copyright 2026 Crescent Authors. MIT License.
// What a script may do (docs/plans/v0.2/cli-and-agents.md, section 2.6): the capabilities and their defaults, the per-site ones, what is never allowed, the
// shape of the table of grants, and the rule that only the person edits it. No storage here: the sealed store is the browser's.
//
// This table stands beside the command layer's (native/core/command/policy.h), which grants sync ops; it uses the same actor types.
#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/command/command.h"  // ActorType and Actor: nothing of the command layer's code is needed

namespace crescent::control {

// ---- Capabilities ----

enum class CapabilityDefault {
  kGranted,  // nobody is asked
  kPrompt,   // the browser asks the person
};
struct CapabilityInfo {
  std::string_view name;
  CapabilityDefault fallback = CapabilityDefault::kPrompt;  // without a grant
  bool per_site = false;                                    // granted as "<name>:<site>", per Profile
  std::string_view covers;
};
std::span<const CapabilityInfo> Capabilities();
// By the plain name ("page.read", not "page.read:<site>"), or null.
const CapabilityInfo* FindCapability(std::string_view name);

// The capability that is about one tab: a page session being handed a tab the person has open ("tabs.adopt:<the tab's id>"). It is never held longer than the
// request that asked.
inline constexpr std::string_view kAdoptCapability = "tabs.adopt";
inline constexpr size_t kMaxCapabilityTab = 128;

// A capability as a grant names it: "tabs.read", "page.read:https://github.com", or "tabs.adopt:<id>".
struct Capability {
  std::string name;
  std::string site;  // empty unless per_site
  std::string tab;   // empty unless the name is kAdoptCapability
};
// nullopt for an unknown name, a site or a tab where none belongs, a per-site name or kAdoptCapability without one, or a site that is not written the way
// NormalizeSite writes it.
std::optional<Capability> ParseCapability(std::string_view text);

// The site of an address: "scheme://host", with ":port" only when it is not the scheme's own. http and https only, so never a chrome:, file: or
// chrome-extension: page. The host is lowercased; an address with a host this cannot read as a browser would (not ASCII, percent-encoded) has no site. The path,
// the query, the fragment and any user name are dropped.
std::optional<std::string> NormalizeSite(std::string_view address);

// ---- Never ----

struct NeverItem {
  std::string_view id;
  std::string_view reason;
};
// What no grant gives (never_allowed).
std::span<const NeverItem> NeverList();
bool IsNeverAllowed(std::string_view id);
// agent-browser's words that stay `unsupported`: they read secrets or open the raw protocol.
std::span<const std::string_view> UnsupportedPageWords();

// ---- Grants ----

// How long an Allow lasts.
enum class GrantScope {
  // One connection (the id the browser gave it in the hello, protocol.h), which is one run of the tool; or one chat, the one whose secret the hello proved.
  // For a site, a page session, for a caller that shows the secret the browser made for it (section 2.6, grants.h); one without it gets its connection. Never a
  // request's `cause`: the client chooses that and the script log shows it, so another script could copy it.
  kThisTime,
  kUntilQuit,  // until this launch of the browser ends
  kAlways,     // stored in the table
};
// Which scopes the prompt offers: a site is never allowed "always" (an open question of the design), and a tab is handed over for the one request alone.
bool ScopeOffered(const Capability& capability, GrantScope scope);

// Both are compiled into the browser, whose style check wants a class with members like these to declare its special members and define them out of line.
struct Grant {
  Grant();
  Grant(std::string actor, std::string cap, std::string profile, std::string since);
  Grant(const Grant&);
  Grant& operator=(const Grant&);
  Grant(Grant&&);
  Grant& operator=(Grant&&);
  ~Grant();

  std::string actor;    // "script:cli", "script:chat", "script:applescript"
  std::string cap;      // as ParseCapability reads it
  std::string profile;  // a Profile's id: part of the format for per-site grants, none of which is stored (ScopeOffered)
  std::string since;    // ISO 8601, for the person to read
};

// Only the person edits the table: a script, an agent, an import and sync are refused.
bool MayEditGrants(const command::Actor& by);

// The stored table: {"v":1,"grants":[{"actor","cap","profile"?,"since"}]}. It holds the "always" grants alone: "this time" and "until I quit" are never written,
// and a capability that cannot be allowed "always" (a site's) is refused when the table is read as when it is added to.
class GrantTable {
 public:
  GrantTable();
  GrantTable(const GrantTable&);
  GrantTable& operator=(const GrantTable&);
  GrantTable(GrantTable&&);
  GrantTable& operator=(GrantTable&&);
  ~GrantTable();

  // nullopt when anything in it is not as above: a table that cannot be read whole is treated as empty by the caller, not read in part.
  static std::optional<GrantTable> Parse(std::string_view text);
  std::string Serialize() const;
  const std::vector<Grant>& grants() const { return grants_; }

  // False, and nothing changes, when `by` may not edit the table, the grant is not well formed, or its capability cannot be allowed "always".
  bool Add(const command::Actor& by, const Grant& grant);
  // False when `by` may not edit the table, or there is no such grant.
  bool Remove(const command::Actor& by, std::string_view actor, std::string_view cap, std::string_view profile);

 private:
  std::vector<Grant> grants_;
};

}  // namespace crescent::control
