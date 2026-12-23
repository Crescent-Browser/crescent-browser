// Copyright 2026 Crescent Authors. MIT License.
// rules.toml (v0.2 step 5, PR 5.1): rules that say what Crescent does with a page. The portable half: reading the tables, checking each rule on its own, the
// limits, the order, which rule decides each action for one page, where `pin_to` points, and the text links.toml turns into. The browser half is
// chromium/crescent/rules_file.h and rules_browser.h. Design: docs/plans/v0.2/files-and-rules.md, (f) rules.toml.
//
//   [rule.gh-prs]                 # the rule's id (entry_id.h)
//   site = "github.com"           # conditions: site, contains, title, tagged, profile. A rule matches when every one it writes holds; it needs one.
//   contains = "/pull/"
//   pin_to = "Work/Reviews"       # actions: space, pin_to, peek, archive_after, keep_loaded, tag. A rule needs one.
//   tag = ["+work"]
//   order = -10                   # optional, lower first; rules with the same order keep the file's order
//
// Conditions:
//   site      a site or a list of up to kMaxRuleSites: the page's host is that domain or a subdomain (links.toml's rule, SiteMatches)
//   contains  text in the address's host, path or query; the ASCII capitals do not matter; at most kMaxRuleContainsBytes (ContainsMatches)
//   title     text in the tab's title; capitals do not matter, in any script (FoldText); at most kMaxRuleTitleBytes
//   tagged    a tag that an earlier rule added
//   profile   only this Profile, by its name (SameName)
// Actions:
//   space          a Space's name: a link that arrives from another app opens there
//   pin_to         "Space/Folder/Sub", "./Folder" for the tab's own Space, or { space = "Work", folder = ["Reviews"] } (ParsePinTarget)
//   peek           true or false
//   archive_after  "never", "12h", "24h", "7d" or "30d": the choices Settings has
//   keep_loaded    true or false
//   tag            a list of "+name" and "-name"; a name is [a-z0-9][a-z0-9_-]{0,31}
//
// Evaluation: the rules are walked once, in order. A rule that matches adds and removes its tags at once, so a later rule can use `tagged`. For every other
// action the first matching rule that sets it wins; for `space`, the first whose Space the Profile has, as links.toml does (a name two Spaces share is refused).
//
// A rule that is wrong in any way (a key that does not exist, a value of the wrong type or out of its range, no condition, no action) is ignored on its own,
// with one warning ("rule figma: ..."; the status line and Settings put "rules.toml: " in front); every other rule still applies. Two rules with the same
// conditions that set one action differently are not an error: the earlier wins, and the later is told ("rule b never sets pin_to: rule a matches the same
// pages first"; for `space`, "rule b sets space only when the Space Work is missing: rule a matches the same pages first"). A rule with `title` or `tagged`
// whose only action is `space` is kept and is told "the title is not known when a link arrives". The file holds at most kMaxRules rules that read cleanly,
// counted in the file's order.
//
// local/rules.toml is laid over the shared file by id (OverlayEntries, "rule"): a local rule replaces the shared rule as a whole, and the local file's rules
// come after the shared ones that remain. CombineRuleFiles says which file each warning belongs to.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/entry_id.h"
#include "native/core/config/links_map.h"  // PatternNormalizer, SiteMatches, ContainsMatches, FoldName, kMaxFileNameBytes
#include "native/core/config/toml.h"

namespace crescent::config {

// The file this reads (loader.h's kKnownFiles has it too).
inline constexpr char kRulesFileName[] = "rules.toml";
inline constexpr char kLocalRulesFileName[] = "local/rules.toml";

inline constexpr size_t kMaxRules = 200;
inline constexpr size_t kMaxRuleSites = 10;
inline constexpr size_t kMaxRuleContainsBytes = kMaxFileRoutePatternBytes;  // 200, as a links.toml `contains`
inline constexpr size_t kMaxRuleTitleBytes = 200;
inline constexpr size_t kMaxTagBytes = 32;
// The most tags one tab holds. A tag added past it is not added.
inline constexpr size_t kMaxTabTags = 16;
inline constexpr size_t kMaxRulesWarnings = 20;

constexpr bool IsTagName(std::string_view name) { return name.size() <= kMaxTagBytes && IsEntryId(name); }

// Where `pin_to` points: a Space, then a path of folders in it.
struct PinTarget {
  static constexpr std::string_view kCurrentSpace = ".";
  std::string space;                // a Space's name, or "." for the Space the tab is in
  std::vector<std::string> folder;  // folder names from the top of the Space; empty: the top of the Space
  std::string problem;              // not empty when the value could not be read ("pin_to is empty"); space and folder are then empty
  bool ok() const { return problem.empty(); }
  bool operator==(const PinTarget&) const = default;
};

// Both forms of `pin_to`. In the text form the parts are separated by "/", and a "/" inside a name is written "\/" (a backslash before anything else is part of
// the name). TOML has no "\/" escape, so such a value is written in single quotes: pin_to = 'Work/Input\/Output'. In the table form, `space` and `folder` (a
// list, optional) are taken as written. Each name is trimmed, must not be empty and is at most kMaxFileNameBytes.
PinTarget ParsePinTarget(const Value& value);

struct TagChange {
  bool add = true;
  std::string name;
  bool operator==(const TagChange&) const = default;
};

// One rule that read cleanly.
struct Rule {
  std::string id;
  int64_t order = 0;
  // Conditions. An empty list or text is a condition the rule does not write.
  std::vector<std::string> sites;  // normalized, no repeats
  std::string contains;            // normalized; without a normalizer, trimmed and its ASCII capitals made small
  std::string title;               // folded (FoldText)
  std::string tagged;
  std::string profile;             // trimmed, as written
  // Actions.
  std::optional<std::string> space;  // a Space's name, trimmed, as written
  std::optional<PinTarget> pin_to;
  std::optional<bool> peek;
  std::optional<int> archive_hours;  // 0 is never, else 12, 24, 168 or 720
  std::optional<bool> keep_loaded;
  std::vector<TagChange> tags;       // in the order written
  bool operator==(const Rule&) const = default;
};

struct RulesResolved {
  std::vector<Rule> rules;            // in the order they are evaluated
  std::vector<std::string> warnings;  // at most kMaxRulesWarnings
  size_t more_warnings = 0;           // how many more problems there were than are listed
  bool operator==(const RulesResolved&) const = default;
};

// Reads the merged rules.toml (the shipped default overlaid by the person's file; local/rules.toml already laid over it where the caller reads it). Never
// fails: whatever is wrong becomes a warning, and the rest still applies. `normalizer` is the browser's rule for a site and a `contains` text (link_file_routes.h).
// Without one, a site is normalized as ResolveLinks does without one, and `contains` is trimmed and its ASCII capitals made small.
RulesResolved ResolveRules(const Value& merged, const PatternNormalizer& normalizer = PatternNormalizer());

// What one file says about itself.
struct RuleFileWarnings {
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
};

// rules.toml and local/rules.toml read together. `resolved` is the effective list. A problem of the file or of one rule judged on its own is said by the file
// that writes it (a shared rule that the local file replaces still says its own: another computer reads it). A problem that depends on the other rules (the same
// conditions twice, the limit of rules) is judged on the effective list and said by the file that holds the rule it is about. `shared` and `local` are the merged
// values of the two files (the local one has no shipped default).
struct CombinedRules {
  RulesResolved resolved;
  RuleFileWarnings shared;
  RuleFileWarnings local;
};
CombinedRules CombineRuleFiles(const Value& shared, const Value& local, const PatternNormalizer& normalizer = PatternNormalizer());

// ---- One page ----

// The page a rule is asked about.
struct RuleSubject {
  // The address's host exactly as GURL::host() gives it (not RouteHost: SiteMatches drops the one trailing dot itself), and the text links.toml's `contains`
  // searches (RouteSearchText): host + path + query, percent-escapes decoded, without the scheme, a login or the fragment. Both empty for a page that is not http
  // or https: `site` and `contains` then match nothing, as links.toml's rules do.
  std::string host;
  std::string address;
  std::string title;    // the tab's title; empty when it is not known yet (a link that is arriving)
  std::string profile;  // the Profile's name as Profiles shows it
  // The names of the Profile's Spaces. A rule's `space` that names none of them is passed over; with none given, no rule sets `space`.
  std::vector<std::string> spaces;
};

// A value, and the id of the rule that set it.
template <typename T>
struct Decided {
  T value;
  std::string rule;
  bool operator==(const Decided&) const = default;
};

struct RuleOutcome {
  std::optional<Decided<std::string>> space;
  std::optional<Decided<PinTarget>> pin_to;
  std::optional<Decided<bool>> peek;
  std::optional<Decided<bool>> keep_loaded;
  std::optional<Decided<int>> archive_hours;
  std::set<std::string> tags;  // at most kMaxTabTags
  bool operator==(const RuleOutcome&) const = default;
};

RuleOutcome EvaluateRules(const RulesResolved& rules, const RuleSubject& subject);

// ---- Names ----

// The Spaces and folders of one Profile, as `pin_to` is looked up in them.
struct NamedFolder {
  std::string id;
  std::string name;
  std::string parent;  // the id of the folder that holds it; empty at the top of its Space
};
struct NamedSpace {
  std::string id;
  std::string name;
  std::vector<NamedFolder> folders;  // in the order of the sidebar
};

struct PinPlace {
  bool ok = false;
  std::string space_id;
  std::string folder_id;           // empty: the top of the Space
  std::string problem;             // when !ok: "No Space named Work in this Profile", "Work has no folder Reviews"
  std::vector<std::string> notes;  // two Spaces or folders with one name: the first is used
};

// Where `target` is in the Profile whose Spaces are `spaces`, in the sidebar's order. `current_space_id` is the Space the tab is in, for ".". Names match as
// SameName says. A name that two Spaces share is refused. Where two folders have the name, the first is used, with a note. Nothing that is missing is made: the target is then not found, and the rule's action
// is skipped. A rule's `space` is not looked up here: "." is a name there, not the tab's own Space.
PinPlace FindPinPlace(const PinTarget& target, std::string_view current_space_id, const std::vector<NamedSpace>& spaces);

// What the rules name that is not there in one Profile, one line each ("rule jira: Profile Personal has no Space named Work"): a `space` or a `pin_to` Space or
// folder that the Profile does not have, a Space name two of its Spaces share, and a `profile` that names none of `all_profile_names` (none is said when they are
// not known). A rule that applies to another Profile is left to that Profile.
std::vector<std::string> CheckRuleNames(const RulesResolved& rules, std::string_view profile_name, const std::vector<NamedSpace>& spaces,
                                        const std::vector<std::string>& all_profile_names);

// ---- links.toml ----

struct LinksAsRulesText {
  bool ok = false;
  std::string text;     // when ok: TOML to paste at the end of rules.toml
  std::string problem;  // when !ok: why there is no text
};

// What links.toml's routes amount to, as rules: one [rule.link-<n>] for each route, n being the route's number in links.toml, in the routes' order, under a comment
// that says to take the routes out of links.toml after pasting. Nothing is read or written here. `normalizer` is the browser's own rule for a site and a `contains`
// text (FileRouteNormalizer, link_file_routes.h), and has no default: the text is read back with it, so that the rules match the addresses the routes matched. The
// rules have the largest `order` there is, so a rule with a smaller `order` comes before them. It gives everything or nothing: a route links.toml reports, no route,
// or a route that would not read back the same refuses, with `problem` saying why.
LinksAsRulesText LinksAsRules(const LinksResolved& links, const PatternNormalizer& normalizer);

}  // namespace crescent::config
