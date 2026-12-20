// Copyright 2026 Crescent Authors. MIT License.
// links.toml (issue #279, PR 5a): link-routing rules a person writes in a file. The portable half: reading the entries, checking each one on its own, the cap,
// and the rules for matching a Space's or a Profile's name. The browser half (chromium/crescent/link_file_routes.*) normalizes the patterns with GURL, looks the
// names up in each Profile's Spaces, and puts the file's rules in front of the Profile's own.
//
//   [[route]]
//   site = "github.com"        # or: contains = "jira"   (exactly one of the two)
//   space = "Work"             # a Space's name, as the sidebar shows it
//   profile = "Personal"       # optional: only this Profile (its name as Profiles shows it)
//   id = "github-work"         # optional: the route's name for sync (entry_id.h); a route without one works the same and is never synced
//
// An entry that is wrong in any way (both site and contains, neither, an empty or too long `contains` or name, a `site` that is not a site, a key that does not exist, a value of the wrong type, an empty
// Space, an `id` that is not an id or that an earlier route already has) is ignored on its own and reported as one warning ("route 3: ..."; the status line and Settings put "links.toml: " in front, as the file's name goes in front of
// the other files' warnings); every other entry still applies. The file holds at most kMaxFileRoutes
// routes that read cleanly; the rest are ignored with one warning. The order of the file is the order of matching.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/toml.h"

namespace crescent::config {

// The file this reads (loader.h's kKnownFiles has it too).
inline constexpr const char kLinksFileName[] = "links.toml";

// The cap of the file's routes, and the longest pattern (in bytes of UTF-8, `contains` as written and any normalized pattern). The same numbers as Settings' own rules
// (kMaxLinkRoutes and kMaxLinkRoutePattern in chromium/crescent/link_routing.h; links_file_smoke checks that they agree).
inline constexpr size_t kMaxFileRoutes = 50;
inline constexpr size_t kMaxFileRoutePatternBytes = 200;
// The longest Space or Profile name, in bytes of UTF-8: the sidebar allows a Space name of 256 UTF-16 units (workspace_registry.h), which is at most 768 bytes.
inline constexpr size_t kMaxFileNameBytes = 768;
// How many warnings are kept for the file; the ones left out are counted (LinksResolved::more_warnings).
inline constexpr size_t kMaxLinksWarnings = 20;

enum class LinkMatch {
  kContains,  // `contains`: the link contains the text anywhere
  kSite,      // `site`: the link's site is the domain or one of its subdomains
};

// One route of the file that read cleanly.
struct FileRoute {
  size_t number = 0;  // 1-based place in the file's [[route]] list, counting the entries that were ignored ("route 3")
  LinkMatch match = LinkMatch::kContains;
  std::string pattern;  // normalized
  std::string space;    // the Space's name, trimmed, as written
  std::string profile;  // the Profile's name, trimmed, as written; empty: every Profile
  std::string id;       // the route's optional `id` (entry_id.h); empty: none. Never made up and never written into the file
  bool operator==(const FileRoute&) const = default;
};

// The browser's rule for turning what the file says into the pattern Settings would store ("https://www.GitHub.com/x" → "github.com"). Returns none when it is not a
// usable pattern. The text is trimmed and not empty. Without one, ResolveLinks only trims and lowercases (and refuses a site with a space in it).
using PatternNormalizer = std::function<std::optional<std::string>(LinkMatch match, std::string_view text)>;

// The pattern without a browser's normalizer: trimmed, folded (FoldName), and a site with a space in it is refused. Other maps that name sites use it too.
std::optional<std::string> DefaultPatternNormalize(LinkMatch match, std::string_view text);

struct LinksResolved {
  std::vector<FileRoute> routes;      // the routes that read cleanly, in the file's order, at most kMaxFileRoutes
  std::vector<std::string> warnings;  // one line per problem, at most kMaxLinksWarnings
  size_t more_warnings = 0;           // how many more problems there were than are listed
};

// Reads the merged links.toml (the shipped default overlaid by the user's file). Never fails: whatever is wrong becomes a warning, and the rest still applies.
// Warnings read: `route 3: needs site or contains`, `route 4: id "work" is already used by route 2` and `route 4: unknown key "colour"; use site, contains, space, profile and id`.
LinksResolved ResolveLinks(const Value& merged, const PatternNormalizer& normalizer = PatternNormalizer());

// ---- Matching ----

// How a route's (and a rules.toml rule's) pattern meets a page, as chromium/crescent/link_routing.h's LinkRouteMatches does for the same pattern. The caller gives
// the parts of an http or https address; any other page has none, and nothing matches an empty one.
//
// `site` is normalized. `host` is the address's host exactly as GURL::host() gives it: one trailing dot is dropped here, so a caller that has dropped one already
// (RouteHost) would have two dropped, and "example.com.." would match where LinkRouteMatches refuses it. The host is the site or one of its subdomains. An IP
// address matches only itself: a name that ends in a number is one, as Chromium reads it, and so is a name in [ ].
bool SiteMatches(std::string_view site, std::string_view host);
// `text` is normalized (ASCII lowercase). `address` is host + path + query with percent-escapes decoded; its ASCII capitals do not matter.
bool ContainsMatches(std::string_view text, std::string_view address);

// ---- Names ----

// How a Space's or a Profile's name is compared: without the ASCII white space and the no-break spaces at both ends, and without telling these capitals from small
// letters: A-Z, U+00C0-U+00DE (not U+00D7), the pairs of Latin Extended-A (U+0100-U+017E, but not U+0130 or U+0138; U+0178 folds to U+00FF), Greek U+0391-U+03A9
// (not U+03A2; U+03C2 final sigma folds to U+03C3) and Cyrillic U+0400-U+042F. Nothing else folds (an accented Greek capital, Armenian, Georgian, ...), and no Unicode
// normalization form is applied (a letter with a combining accent differs from the one letter). The empty text means "no name".
std::string FoldName(std::string_view name);
// Both fold to the same, non-empty name.
bool SameName(std::string_view a, std::string_view b);
// The text rules.toml's `title` is compared in: every code point by Unicode's simple case folding (case_fold.h), so capitals do not matter in any
// script. Nothing is trimmed, and bytes that are not UTF-8 are kept. Names are not compared with this: they keep FoldName.
std::string FoldText(std::string_view text);

// ---- One Profile ----

struct SpaceName {
  std::string id;
  std::string name;
};

// A file route as it applies to one Profile: its Space is resolved to that Profile's Space id.
struct AppliedRoute {
  FileRoute route;
  std::string space_id;
};

struct ProfileLinks {
  std::vector<AppliedRoute> applied;  // in the file's order
  std::vector<std::string> warnings;  // for this Profile, at most kMaxLinksWarnings
  size_t more_warnings = 0;
};

// The routes of `routes` that apply to the Profile named `profile_name`: the ones with no `profile` or with its name, whose Space name is one of `spaces` (the first
// Space of that name, in the order given; more than one gives a warning). `all_profile_names` is every Profile's name when known (empty: not known), for the warning about a rule whose `profile`
// names no Profile. A rule for another Profile is skipped without a word. Warnings (for this Profile):
//   route 2: this Profile has no Space named "Work"
//   route 3: this Profile has 2 Spaces named "Work"; the first is used
//   route 4: no Profile is named "Persnal"
ProfileLinks ApplyToProfile(const std::vector<FileRoute>& routes, std::string_view profile_name, const std::vector<SpaceName>& spaces,
                            const std::vector<std::string>& all_profile_names);

// The warnings that do not depend on which Profile is looked at: one per rule whose `profile` names no Profile of `all_profile_names` (config-status.json holds these).
// Empty when `all_profile_names` is empty (the names are not known).
std::vector<std::string> UnmatchedProfileWarnings(const std::vector<FileRoute>& routes, const std::vector<std::string>& all_profile_names);

}  // namespace crescent::config
