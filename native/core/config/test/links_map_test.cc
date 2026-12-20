// Copyright 2026 Crescent Authors. MIT License.
// Tests for links.toml's portable half (links_map.h): each entry is checked on its own and a bad one is ignored with one warning while the others apply, the cap, the
// rules for matching Space and Profile names, how a file's rules apply to one Profile, and that the shipped default file parses and sets nothing.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "native/core/config/entry_id.h"
#include "native/core/config/links_map.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\"");
}

Value ParseOrDie(const std::string& text) {
  ParseResult result = Parse(text);
  if (!result.ok) {
    std::fprintf(stderr, "test document does not parse: %s\n", result.error.message.c_str());
    ++g_failures;
  }
  return result.value;
}

LinksResolved Resolve(const std::string& text) { return ResolveLinks(ParseOrDie(text)); }

bool HasWarning(const LinksResolved& r, const std::string& exact) {
  for (const std::string& w : r.warnings)
    if (w == exact) return true;
  return false;
}

void Entries() {
  g_section = "entries";
  LinksResolved r = Resolve(
      "[[route]]\nsite = \"GitHub.com\"\nspace = \"Work\"\n"
      "[[route]]\ncontains = \"  Jira \"\nspace = \" Work \"\nprofile = \"Personal\"\n"
      "[[route]]\nsite = \"example.org\"\nspace = \"Home\"\n");
  Check(r.warnings.empty(), "a good file has no warnings");
  Check(r.routes.size() == 3, "three routes");
  if (r.routes.size() != 3) return;
  Check(r.routes[0].match == LinkMatch::kSite && r.routes[0].pattern == "github.com" && r.routes[0].space == "Work" && r.routes[0].profile.empty() && r.routes[0].number == 1,
        "first route: site, lowercase, every Profile");
  Check(r.routes[1].match == LinkMatch::kContains && r.routes[1].pattern == "jira" && r.routes[1].space == "Work" && r.routes[1].profile == "Personal" && r.routes[1].number == 2,
        "second route: contains, trimmed, one Profile");
  Check(r.routes[2].number == 3 && r.routes[2].pattern == "example.org", "file order is kept");

  // Nothing at all is fine; so is a file with only comments.
  Check(Resolve("").routes.empty() && Resolve("").warnings.empty(), "empty file");
  Check(Resolve("# nothing here\n").routes.empty() && Resolve("# nothing here\n").warnings.empty(), "comments only");
  // The inline form of the same list.
  r = Resolve("route = [ { site = \"a.com\", space = \"Work\" }, { contains = \"b\", space = \"Home\" } ]\n");
  Check(r.routes.size() == 2 && r.warnings.empty(), "an inline list of tables is the same list");
}

// The optional `id` (entry_id.h): it is kept as written, a route without one is unchanged, and a wrong or repeated one ignores that route with one warning.
bool IsEntryIdLimit() {
  const std::string id(kMaxEntryIdBytes, 'a');
  const LinksResolved r = Resolve("[[route]]\nsite = \"a.com\"\nspace = \"Work\"\nid = \"" + id + "\"\n");
  return r.warnings.empty() && r.routes.size() == 1 && r.routes[0].id == id;
}

void Ids() {
  g_section = "ids";
  LinksResolved r = Resolve(
      "[[route]]\nsite = \"a.com\"\nspace = \"Work\"\nid = \"github-work\"\n"
      "[[route]]\nsite = \"b.com\"\nspace = \"Work\"\n"
      "[[route]]\nid = \"0_jira\"\ncontains = \"jira\"\nspace = \"Home\"\nprofile = \"Personal\"\n");
  Check(r.warnings.empty() && r.routes.size() == 3, "routes with and without an id read cleanly");
  if (r.routes.size() != 3) return;
  Check(r.routes[0].id == "github-work" && r.routes[1].id.empty() && r.routes[2].id == "0_jira", "each route keeps its own id, or none");
  Check(r.routes[1].number == 2 && r.routes[1].pattern == "b.com" && r.routes[1].space == "Work", "a route without an id is what it was");

  // The same routes without any id are equal apart from the id.
  const LinksResolved plain = Resolve("[[route]]\nsite = \"a.com\"\nspace = \"Work\"\n[[route]]\nsite = \"b.com\"\nspace = \"Work\"\n");
  Check(plain.routes.size() == 2 && plain.warnings.empty() && plain.routes[0].id.empty() && plain.routes[1].id.empty(), "no id anywhere: no id, no warning");
  FileRoute stripped = r.routes[0];
  stripped.id.clear();
  Check(stripped == plain.routes[0], "a route with an id differs from the same route without one only in its id");

  // An id is never trimmed, folded or made up.
  const std::string good1 = "[[route]]\nsite = \"first.com\"\nspace = \"Work\"\n";
  const std::string good2 = "[[route]]\nsite = \"last.com\"\nspace = \"Home\"\n";
  struct Case {
    const char* name;
    std::string id_line;
    std::string warning;  // "" : a prefix check is used below
  };
  const std::string rule = "isn't an id; use lowercase letters, digits, - and _, starting with a letter or digit, at most 48 bytes";
  const std::vector<Case> bad = {
      {"capital", "id = \"Work\"", "route 2: id \"Work\" " + rule},
      {"space", "id = \"my route\"", "route 2: id \"my route\" " + rule},
      {"surrounding space", "id = \" work\"", "route 2: id \" work\" " + rule},
      {"empty", "id = \"\"", "route 2: id \"\" " + rule},
      {"starts with a dash", "id = \"-work\"", "route 2: id \"-work\" " + rule},
      {"starts with an underscore", "id = \"_work\"", "route 2: id \"_work\" " + rule},
      {"a dot", "id = \"a.b\"", "route 2: id \"a.b\" " + rule},
      {"non-ASCII", "id = \"caf\xC3\xA9\"", "route 2: id \"caf\xC3\xA9\" " + rule},
      {"49 bytes", "id = \"" + std::string(49, 'a') + "\"", "route 2: id \"" + std::string(40, 'a') + "…\" " + rule},
      {"a number", "id = 7", "route 2: id must be text in quotes"},
      {"a list", "id = [\"a\"]", "route 2: id must be text in quotes"},
  };
  for (const Case& c : bad) {
    r = Resolve(good1 + "[[route]]\nsite = \"bad.com\"\nspace = \"Work\"\n" + c.id_line + "\n" + good2);
    Check(r.routes.size() == 2 && r.routes[0].pattern == "first.com" && r.routes[1].pattern == "last.com" && r.routes[1].number == 3, std::string(c.name) + ": the bad route alone is ignored");
    Check(r.warnings.size() == 1 && r.warnings[0] == c.warning, std::string(c.name) + ": one warning: " + (r.warnings.empty() ? "(none)" : r.warnings[0]));
  }
  Check(IsEntryIdLimit(), "an id of exactly 48 bytes is accepted");

  // A repeated id: the later route is ignored and the warning names the earlier one. The earlier one is untouched.
  r = Resolve(
      "[[route]]\nsite = \"a.com\"\nspace = \"Work\"\nid = \"work\"\n"
      "[[route]]\nsite = \"b.com\"\nspace = \"Home\"\nid = \"home\"\n"
      "[[route]]\nsite = \"c.com\"\nspace = \"Home\"\nid = \"work\"\n"
      "[[route]]\nsite = \"d.com\"\nspace = \"Home\"\nid = \"home\"\n"
      "[[route]]\nsite = \"e.com\"\nspace = \"Home\"\nid = \"work\"\n");
  Check(r.routes.size() == 2 && r.routes[0].pattern == "a.com" && r.routes[1].pattern == "b.com", "only the first route of each id applies");
  Check(r.warnings.size() == 3 && r.warnings[0] == "route 3: id \"work\" is already used by route 1" && r.warnings[1] == "route 4: id \"home\" is already used by route 2" &&
            r.warnings[2] == "route 5: id \"work\" is already used by route 1",
        "each repeat names the first route that has the id");

  // Ids are case-exact and not folded: "work" and "Work" are different texts, and "Work" is not an id at all.
  r = Resolve("[[route]]\nsite = \"a.com\"\nspace = \"Work\"\nid = \"work\"\n[[route]]\nsite = \"b.com\"\nspace = \"Work\"\nid = \"work-2\"\n");
  Check(r.routes.size() == 2 && r.warnings.empty(), "different ids do not clash");

  // A route that is ignored for another reason does not hold its id: a later route may use it.
  r = Resolve(
      "[[route]]\nsite = \"a.com\"\nid = \"work\"\n"                                   // 1: no space, ignored
      "[[route]]\nsite = \"b.com\"\nspace = \"Work\"\nid = \"work\"\n");              // 2
  Check(r.routes.size() == 1 && r.routes[0].number == 2 && r.routes[0].id == "work" && r.warnings.size() == 1 && r.warnings[0] == "route 1: needs space (the name of a Space)",
        "an ignored route does not hold its id");

  // One warning for a route with a bad id and another problem: the first problem found (the id), not two lines.
  r = Resolve("[[route]]\nsite = \"a.com\"\nid = \"Bad!\"\n");
  Check(r.routes.empty() && r.warnings.size() == 1 && r.warnings[0].starts_with("route 1: id \"Bad!\" isn't an id;"), "one warning for a route with several problems");

  // The unknown-key warning names id among the keys, and a route with the id key is not "unknown".
  r = Resolve("[[route]]\nsite = \"a.com\"\nspace = \"Work\"\nidd = \"x\"\n");
  Check(r.routes.empty() && r.warnings.size() == 1 && r.warnings[0] == "route 1: unknown key \"idd\"; use site, contains, space, profile and id", "the unknown-key warning lists id");

  // An id inside the 50-route cap: the repeat check does not depend on the cap.
  std::string many;
  for (int i = 0; i < 52; ++i) many += "[[route]]\nsite = \"s" + std::to_string(i) + ".com\"\nspace = \"Work\"\nid = \"r" + std::to_string(i) + "\"\n";
  r = Resolve(many);
  Check(r.routes.size() == kMaxFileRoutes && r.routes.back().id == "r49" && r.warnings.size() == 1, "ids and the cap together: the cap is the only warning");
}

void BadEntries() {
  g_section = "bad entries";
  const std::string good1 = "[[route]]\nsite = \"first.com\"\nspace = \"Work\"\n";
  const std::string good2 = "[[route]]\nsite = \"last.com\"\nspace = \"Home\"\n";
  struct Case {
    const char* name;
    std::string entry;
    std::string warning;
  };
  const std::vector<Case> cases = {
      {"both", "[[route]]\nsite = \"a.com\"\ncontains = \"a\"\nspace = \"Work\"\n", "route 2: has both site and contains; use one of them"},
      {"neither", "[[route]]\nspace = \"Work\"\n", "route 2: needs site or contains"},
      {"empty site", "[[route]]\nsite = \"   \"\nspace = \"Work\"\n", "route 2: site is empty"},
      {"empty contains", "[[route]]\ncontains = \"\"\nspace = \"Work\"\n", "route 2: contains is empty"},
      {"too long", "[[route]]\ncontains = \"" + std::string(201, 'a') + "\"\nspace = \"Work\"\n", "route 2: contains is longer than 200 bytes"},
      {"unknown key", "[[route]]\nsite = \"a.com\"\nspaec = \"Work\"\nspace = \"Work\"\n", "route 2: unknown key \"spaec\"; use site, contains, space, profile and id"},
      {"wrong type", "[[route]]\nsite = 5\nspace = \"Work\"\n", "route 2: site must be text in quotes"},
      {"wrong type space", "[[route]]\nsite = \"a.com\"\nspace = [\"Work\"]\n", "route 2: space must be text in quotes"},
      {"no space", "[[route]]\nsite = \"a.com\"\n", "route 2: needs space (the name of a Space)"},
      {"empty space", "[[route]]\nsite = \"a.com\"\nspace = \" \"\n", "route 2: space is empty"},
      {"empty profile", "[[route]]\nsite = \"a.com\"\nspace = \"Work\"\nprofile = \"\"\n", "route 2: profile is empty; leave it out to apply the rule to every Profile"},
      {"site with a space", "[[route]]\nsite = \"git hub.com\"\nspace = \"Work\"\n", "route 2: \"git hub.com\" isn't a site; write a domain such as github.com"},
  };
  for (const Case& c : cases) {
    g_section = c.name;
    const LinksResolved r = Resolve(good1 + c.entry + good2);
    Check(r.routes.size() == 2, std::string(c.name) + ": the bad entry alone is ignored");
    Check(r.routes.size() == 2 && r.routes[0].pattern == "first.com" && r.routes[1].pattern == "last.com" && r.routes[1].number == 3,
          std::string(c.name) + ": the others still apply, numbered by their place in the file");
    Check(r.warnings.size() == 1 && r.warnings[0] == c.warning, std::string(c.name) + ": one warning: " + (r.warnings.empty() ? "(none)" : r.warnings[0]));
  }

  g_section = "shape";
  LinksResolved r = Resolve("route = 5\n");
  Check(r.routes.empty() && r.warnings.size() == 1 && r.warnings[0] == "route must be written as [[route]] tables, one for each rule", "route is not a list");
  r = Resolve("[route]\nsite = \"a.com\"\n");
  Check(r.routes.empty() && r.warnings.size() == 1, "[route] as one table is not a list");
  r = Resolve("route = [1, { site = \"a.com\", space = \"Work\" }]\n");
  Check(r.routes.size() == 1 && r.routes[0].number == 2 && HasWarning(r, "route 1: isn't a table; write it as [[route]]"), "an entry that is not a table");
  r = Resolve("colour = \"red\"\n[[route]]\nsite = \"a.com\"\nspace = \"Work\"\n");
  Check(r.routes.size() == 1 && HasWarning(r, "\"colour\" isn't a links.toml key; write each rule as a [[route]] table"), "an unknown top-level key");
  // Control characters and long text in a warning are made safe to show.
  r = Resolve("[[route]]\nsite = \"a\\tb\\u0001" + std::string(80, 'x') + "\"\nspace = \"Work\"\n");
  Check(r.warnings.size() == 1 && r.warnings[0].find('\t') == std::string::npos && r.warnings[0].find('\x01') == std::string::npos && r.warnings[0].size() < 150, "a warning shows safe, short text");
  // The bidirectional controls (U+202A-U+202E, U+2066-U+2069) and the C1 controls (U+0080-U+009F) become spaces too; a letter next to them stays.
  const std::string hostile = "a\\u202Eb\\u2066c\\u2069d\\u0085e\\u009Ff\\u202Ag git.com";
  r = Resolve("[[route]]\nsite = \"" + hostile + "\"\nspace = \"Work\"\n");
  Check(r.warnings.size() == 1 && r.warnings[0] == "route 1: \"a b c d e f g git.com\" isn't a site; write a domain such as github.com", "bidirectional and C1 controls are shown as spaces: " + (r.warnings.empty() ? "(none)" : r.warnings[0]));
  r = Resolve("[[route]]\nsite = \"\xE2\x80\xAE" "x y\"\nspace = \"Work\"\n");  // a raw U+202E in the text, not an escape
  Check(r.warnings.size() == 1 && r.warnings[0].find("\xE2\x80\xAE") == std::string::npos, "a raw right-to-left override is not shown");
}

// Long values that are fine: a whole pasted address in `site` (only its host is kept), and names in any script (limits are in bytes of UTF-8, as the sidebar allows a
// name of 256 UTF-16 units).
void Lengths() {
  g_section = "lengths";
  const PatternNormalizer host_only = [](LinkMatch match, std::string_view text) -> std::optional<std::string> {
    if (match == LinkMatch::kContains) return std::string(text);
    std::string_view t = text;
    if (const size_t scheme = t.find("://"); scheme != std::string_view::npos) t.remove_prefix(scheme + 3);
    t = t.substr(0, t.find_first_of("/?#"));
    if (t.empty() || t.size() > kMaxFileRoutePatternBytes) return std::nullopt;
    return std::string(t);
  };
  const std::string pasted = "https://www.example.com/" + std::string(600, 'p') + "?q=" + std::string(300, 'q');
  LinksResolved r = ResolveLinks(ParseOrDie("[[route]]\nsite = \"" + pasted + "\"\nspace = \"Work\"\n"), host_only);
  Check(r.routes.size() == 1 && r.warnings.empty() && r.routes[0].pattern == "www.example.com", "a long pasted address in site is accepted, and only its host is kept");
  // The same with the core's own normalizer: a long address is refused only because what is kept would be too long.
  r = Resolve("[[route]]\nsite = \"" + std::string(250, 'a') + "\"\nspace = \"Work\"\n");
  Check(r.routes.empty() && r.warnings.size() == 1 && r.warnings[0].find("isn't a site") != std::string::npos, "a site whose result is too long is refused as not a site");
  // `contains` keeps the raw limit, in bytes.
  r = Resolve("[[route]]\ncontains = \"" + std::string(200, 'a') + "\"\nspace = \"Work\"\n");
  Check(r.routes.size() == 1 && r.warnings.empty(), "a contains of 200 bytes is accepted");
  r = Resolve("[[route]]\ncontains = \"" + std::string(201, 'a') + "\"\nspace = \"Work\"\n");
  Check(r.routes.empty() && r.warnings.size() == 1 && r.warnings[0] == "route 1: contains is longer than 200 bytes", "a contains of 201 bytes is refused, in bytes");

  std::string japanese72;  // 72 characters, 216 bytes: over the old limit of 200
  for (int i = 0; i < 24; ++i) japanese72 += "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E";
  r = Resolve("[[route]]\nsite = \"a.com\"\nspace = \"" + japanese72 + "\"\nprofile = \"" + japanese72 + "\"\n");
  Check(r.routes.size() == 1 && r.warnings.empty() && r.routes[0].space == japanese72 && r.routes[0].profile == japanese72, "a 72-character Japanese Space and Profile name is accepted");
  std::string longest;  // 256 characters of 3 bytes: the sidebar's longest name
  for (int i = 0; i < 256; ++i) longest += "\xE6\x97\xA5";
  r = Resolve("[[route]]\nsite = \"a.com\"\nspace = \"" + longest + "\"\n");
  Check(r.routes.size() == 1 && r.warnings.empty(), "a Space name of 256 characters (768 bytes) is accepted");
  r = Resolve("[[route]]\nsite = \"a.com\"\nspace = \"" + longest + "x\"\n");
  Check(r.routes.empty() && r.warnings.size() == 1 && r.warnings[0] == "route 1: space is longer than 768 bytes", "a longer one is refused, and the warning says bytes");
  r = Resolve("[[route]]\nsite = \"a.com\"\nspace = \"Work\"\nprofile = \"" + longest + "x\"\n");
  Check(r.routes.empty() && r.warnings.size() == 1 && r.warnings[0] == "route 1: profile is longer than 768 bytes", "the same for a Profile name");
  Check(kMaxFileNameBytes == 768, "the name limit is 3 bytes for each of the sidebar's 256 units");
}

void TheNormalizer() {
  g_section = "normalizer";
  // The browser gives its own rule (GURL); a pattern it refuses is a warning for that entry only.
  const PatternNormalizer upper = [](LinkMatch match, std::string_view text) -> std::optional<std::string> {
    if (text == "bad") return std::nullopt;
    return std::string(match == LinkMatch::kSite ? "S:" : "C:") + std::string(text);
  };
  LinksResolved r = ResolveLinks(ParseOrDie("[[route]]\nsite = \"a.com\"\nspace = \"W\"\n[[route]]\ncontains = \"bad\"\nspace = \"W\"\n[[route]]\ncontains = \"x\"\nspace = \"W\"\n"), upper);
  Check(r.routes.size() == 2 && r.routes[0].pattern == "S:a.com" && r.routes[1].pattern == "C:x" && r.routes[1].number == 3, "the normalizer's text is the pattern");
  Check(r.warnings.size() == 1 && r.warnings[0] == "route 2: \"bad\" can't be used as text to look for", "a refused pattern is one warning");
  // A normalized pattern that is too long (a site can grow) is refused too.
  const PatternNormalizer grow = [](LinkMatch, std::string_view) -> std::optional<std::string> { return std::string(201, 'a'); };
  r = ResolveLinks(ParseOrDie("[[route]]\nsite = \"a.com\"\nspace = \"W\"\n"), grow);
  Check(r.routes.empty() && r.warnings.size() == 1, "a normalized pattern over the cap is refused");
}

void Cap() {
  g_section = "cap";
  std::string text;
  for (int i = 0; i < 60; ++i) {
    if (i == 3) text += "[[route]]\nsite = 5\n";  // a bad one before the cap does not count towards it
    text += "[[route]]\nsite = \"s" + std::to_string(i) + ".com\"\nspace = \"Work\"\n";
  }
  const LinksResolved r = Resolve(text);
  Check(r.routes.size() == kMaxFileRoutes, "at most kMaxFileRoutes routes");
  Check(r.routes.size() == kMaxFileRoutes && r.routes.back().pattern == "s49.com", "the first ones are kept");
  bool cap_warning = false;
  for (const std::string& w : r.warnings) cap_warning = cap_warning || w.find("only the first 50 routes are used; the other ") != std::string::npos;
  Check(cap_warning && r.warnings.size() == 2, "one warning for the rest (and the bad entry's own)");
  Check(kMaxFileRoutes == 50 && kMaxFileRoutePatternBytes == 200, "the numbers Settings uses");

  // A hostile file of nothing but bad entries: the warnings are cut and counted.
  std::string bad;
  for (int i = 0; i < 100; ++i) bad += "[[route]]\nspace = \"x\"\n";
  const LinksResolved b = Resolve(bad);
  Check(b.routes.empty() && b.warnings.size() == kMaxLinksWarnings && b.more_warnings == 80, "warnings are cut at 20 and the rest counted");
}

void Names() {
  g_section = "names";
  CheckEq(FoldName("  Work  "), "work", "trim and fold");
  CheckEq(FoldName("\xC2\xA0Work\xC2\xA0"), "work", "no-break spaces are trimmed");
  CheckEq(FoldName("\xC3\x89" "cole"), "\xC3\xA9" "cole", "Latin-1 capitals fold");
  CheckEq(FoldName("\xC4\x80\xC5\xB8"), "\xC4\x81\xC3\xBF", "Latin Extended-A folds");
  CheckEq(FoldName("\xCE\x91\xCE\x99\xCE\xA3"), "\xCE\xB1\xCE\xB9\xCF\x83", "Greek folds");
  CheckEq(FoldName("\xD0\x94\xD0\x9E\xD0\x9C"), "\xD0\xB4\xD0\xBE\xD0\xBC", "Cyrillic folds");
  CheckEq(FoldName("\xE6\x97\xA5\xE6\x9C\xAC"), "\xE6\x97\xA5\xE6\x9C\xAC", "other scripts are kept as written");
  CheckEq(FoldName("a\xFF" "b"), "a\xFF" "b", "bytes that are not UTF-8 are kept");
  CheckEq(FoldName("   "), "", "nothing left is no name");
  // Names fold only the capitals listed in links_map.h, as they always have: a name or an alias a person has keeps meaning what it meant.
  CheckEq(FoldName("\xCE\x86"), "\xCE\x86", "an accented Greek capital is not folded in a name");
  CheckEq(FoldName("\xC2\xB5"), "\xC2\xB5", "the micro sign stays the micro sign");
  Check(!SameName("\xCE\x86\xCE\xBB\xCF\x86\xCE\xB1", "\xCE\xAC\xCE\xBB\xCF\x86\xCE\xB1"), "two Spaces that differ by such a capital are two");
  {
    const std::vector<SpaceName> spaces = {{"first", "\xCE\x86\xCE\xBB\xCF\x86\xCE\xB1"}, {"second", "\xCE\xAC\xCE\xBB\xCF\x86\xCE\xB1"}};
    const ProfileLinks applied = ApplyToProfile(ResolveLinks(Parse("[[route]]\nsite = \"a.com\"\nspace = \"\xCE\xAC\xCE\xBB\xCF\x86\xCE\xB1\"\n").value).routes,
                                                "Personal", spaces, {"Personal"});
    Check(applied.applied.size() == 1 && applied.applied[0].space_id == "second" && applied.warnings.empty(), "a route picks the Space it names");
  }
  // rules.toml's text: Unicode simple case folding (case_fold.h), in every script.
  CheckEq(FoldText("  A \xCE\x86\xCE\x8F"), "  a \xCE\xAC\xCF\x8E", "accented Greek capitals, nothing trimmed");
  CheckEq(FoldText("\xCF\x82\xCE\xA3\xC2\xB5"), "\xCF\x83\xCF\x83\xCE\xBC", "the final sigma and the micro sign");
  CheckEq(FoldText("\xD4\xB1\xE1\xB2\x90\xF0\x90\x90\x80"), "\xD5\xA1\xE1\x83\x90\xF0\x90\x90\xA8", "Armenian, Georgian, past the first 65536");
  CheckEq(FoldText("\xE1\xBF\x93\xE1\xBF\xA3\xEF\xAC\x85"), "\xCE\x90\xCE\xB0\xEF\xAC\x86", "the three that only an S row folds");
  CheckEq(FoldText("\xC3\x9F\xE1\xBA\x9E\xC4\xB0\xC4\xB1"), "\xC3\x9F\xC3\x9F\xC4\xB0\xC4\xB1", "sharp s is not ss, and the dotted and dotless i stay");
  CheckEq(FoldText("a\xFF" "B"), "a\xFF" "b", "bytes that are not UTF-8 are kept");
  for (const char* cut : {"\xC3", "\xE2\x84", "\xF0\x90\x90"}) {
    CheckEq(FoldText(std::string("A") + cut), std::string("a") + cut, "a sequence cut off at the end is kept");
    CheckEq(FoldText(std::string(cut) + "A"), std::string(cut) + "a", "and one cut off by the next letter");
  }
  for (const char* overlong : {"\xC1\x81", "\xE0\x81\x81", "\xF0\x80\x81\x81", "\xE0\x83\x89", "\xED\xA0\x80"}) {
    CheckEq(FoldText(overlong), overlong, "an overlong form or a surrogate is kept, not read as a letter");
  }
  Check(SameName("Work", " WORK "), "case and edges");
  Check(!SameName("Work", "Work 2"), "different names");
  Check(!SameName("", ""), "no name matches nothing, not even no name");
  Check(!SameName("  ", "x"), "blank is no name");
  Check(SameName("\xD0\xA0\xD0\xB0\xD0\xB1\xD0\xBE\xD1\x82\xD0\xB0", "\xD1\x80\xD0\xB0\xD0\xB1\xD0\xBE\xD1\x82\xD0\xB0"), "Cyrillic names match without case");
}

void OneProfile() {
  g_section = "one profile";
  const LinksResolved r = Resolve(
      "[[route]]\nsite = \"a.com\"\nspace = \"work\"\n"                              // 1: every Profile
      "[[route]]\nsite = \"b.com\"\nspace = \"Home\"\nprofile = \"personal\"\n"       // 2: Personal only
      "[[route]]\nsite = \"c.com\"\nspace = \"Gone\"\n"                               // 3: a Space this Profile lacks
      "[[route]]\nsite = \"d.com\"\nspace = \"Work\"\nprofile = \"Persnal\"\n"        // 4: no such Profile
      "[[route]]\nsite = \"e.com\"\nspace = \"Home\"\nprofile = \"Work Profile\"\n"); // 5: the other Profile
  Check(r.routes.size() == 5 && r.warnings.empty(), "the file reads cleanly");
  const std::vector<SpaceName> personal = {{"id-work", "Work"}, {"id-home", "Home"}, {"id-home-2", "home"}};
  const std::vector<std::string> everyone = {"Personal", "Work Profile"};

  ProfileLinks p = ApplyToProfile(r.routes, "Personal", personal, everyone);
  Check(p.applied.size() == 2, "Personal gets routes 1 and 2");
  if (p.applied.size() == 2) {
    Check(p.applied[0].route.number == 1 && p.applied[0].space_id == "id-work", "route 1 resolves by name, case-insensitively");
    Check(p.applied[1].route.number == 2 && p.applied[1].space_id == "id-home", "route 2 takes the first Space of that name");
  }
  Check(p.warnings.size() == 3 && p.warnings[0] == "route 2: this Profile has 2 Spaces named \"Home\"; the first is used" &&
            p.warnings[1] == "route 3: this Profile has no Space named \"Gone\"" && p.warnings[2] == "route 4: no Profile is named \"Persnal\"",
        "two Spaces of one name, a missing Space and an unknown Profile are warnings here");

  // The other Profile has its own Spaces; route 2 (Personal's) is skipped there without a word, route 5 is its own.
  const std::vector<SpaceName> work_spaces = {{"w1", "Work"}, {"w2", "Home"}};
  p = ApplyToProfile(r.routes, "work profile", work_spaces, everyone);
  Check(p.applied.size() == 2 && p.applied[0].route.number == 1 && p.applied[0].space_id == "w1" && p.applied[1].route.number == 5 && p.applied[1].space_id == "w2",
        "the other Profile gets 1 and 5, with its own Space ids");
  Check(p.warnings.size() == 2, "and the same two warnings (3 and 4)");

  // Names of all Profiles not known: the unknown-Profile warning is not given.
  p = ApplyToProfile(r.routes, "Personal", personal, {});
  Check(p.warnings.size() == 2 && p.warnings[0].find("route 2") != std::string::npos && p.warnings[1].find("route 3") != std::string::npos,
        "without the list of Profiles there is no unknown-Profile warning");
  // A Profile without a name only gets the rules for every Profile.
  p = ApplyToProfile(r.routes, "", personal, everyone);
  Check(p.applied.size() == 1 && p.applied[0].route.number == 1, "a Profile with no name gets the rules that name no Profile");
  // No Spaces: nothing applies, each rule says so.
  p = ApplyToProfile(r.routes, "Personal", {}, everyone);
  Check(p.applied.empty() && p.warnings.size() == 4, "without Spaces nothing applies (routes 1 to 3 and the unknown Profile say so)");
  // Two Spaces of one name (any case, spaces at the ends): the first is used, once, and the warning counts them.
  p = ApplyToProfile(r.routes, "Personal", {{"a", "Work"}, {"b", " WORK "}, {"c", "work"}}, everyone);
  Check(!p.applied.empty() && p.applied[0].route.number == 1 && p.applied[0].space_id == "a" && p.warnings[0] == "route 1: this Profile has 3 Spaces named \"work\"; the first is used",
        "three Spaces of one name: the first applies and the warning says how many");

  const std::vector<std::string> unmatched = UnmatchedProfileWarnings(r.routes, everyone);
  Check(unmatched.size() == 1 && unmatched[0] == "route 4: no Profile is named \"Persnal\"", "only the Profile-independent warning");
  Check(UnmatchedProfileWarnings(r.routes, {}).empty(), "no list of Profiles, no warning");
}

void ShippedDefault(const std::string& path) {
  g_section = "shipped default";
  if (path.empty()) {
    Check(false, "no path to the shipped default was given");
    return;
  }
  std::ifstream in(path, std::ios::binary);
  Check(static_cast<bool>(in), "the shipped default can be read: " + path);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  ParseResult parsed = Parse(text);
  Check(parsed.ok, "the shipped default parses");
  if (!parsed.ok) return;
  const LinksResolved r = ResolveLinks(parsed.value);
  Check(r.routes.empty() && r.warnings.empty(), "the shipped default sets nothing and has no warnings");
  Check(parsed.value.size() == 0, "and holds no key at all (every line is a comment)");
  // The example the file shows, uncommented, is a good file: links_file_smoke takes the comment lines of the form "# [[route]]", "# site = ...", "# contains = ...",
  // "# space = ..." and "# profile = ..." out of the shipped file, removes the "# ", and checks that they read as two good rules.
  Check(text.find("[[route]]") != std::string::npos, "it shows the [[route]] form");
  // Uncommented, the example (including its `id` line) reads as two good routes, the first with the id it shows.
  std::string example;
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    if (line == "# [[route]]" || line.starts_with("# site = ") || line.starts_with("# contains = ") || line.starts_with("# space = ") || line.starts_with("# profile = ") || line.starts_with("# id = "))
      example += line.substr(2) + "\n";
  }
  const LinksResolved shown = Resolve(example);
  Check(shown.routes.size() == 2 && shown.warnings.empty(), "the commented example is two good routes");
  Check(shown.routes.size() == 2 && shown.routes[0].id == "github-work" && shown.routes[1].id.empty(), "…the first with the id the example shows");
  Check(text.find("never adds an id") != std::string::npos || text.find("never add") != std::string::npos, "the file says that Crescent never adds an id");
}

}  // namespace

int main(int argc, char** argv) {
  Entries();
  Ids();
  BadEntries();
  Lengths();
  TheNormalizer();
  Cap();
  Names();
  OneProfile();
  ShippedDefault(argc > 1 ? argv[1] : "");
  std::printf("links map: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
