// Copyright 2026 Crescent Authors. MIT License.
// Tests for rules.toml's portable half (rules_map.h): each condition and action, the order and local/rules.toml, the first rule that sets an action, tags through
// several rules, every warning word for word, pin_to and where it points, the limits, links.toml turned into rules, and that the shipped default parses, sets
// nothing and shows a good example. The argument is the shipped default file.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "native/core/config/loader.h"
#include "native/core/config/reset.h"
#include "native/core/config/rules_map.h"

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

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += line + " | ";
  return out;
}
void CheckLines(const std::vector<std::string>& got, const std::vector<std::string>& want, const std::string& what) {
  Check(got == want, what + ": got " + Joined(got) + ", want " + Joined(want));
}

Value ParseOrDie(const std::string& text) {
  ParseResult result = Parse(text);
  if (!result.ok) {
    std::fprintf(stderr, "test document does not parse: %s\n%s\n", result.error.message.c_str(), text.c_str());
    ++g_failures;
  }
  return result.value;
}

RulesResolved Resolve(const std::string& text) { return ResolveRules(ParseOrDie(text)); }

const Rule* Find(const RulesResolved& rules, const std::string& id) {
  for (const Rule& rule : rules.rules)
    if (rule.id == id) return &rule;
  return nullptr;
}

std::string Ids(const RulesResolved& rules) {
  std::string out;
  for (const Rule& rule : rules.rules) out += rule.id + " ";
  return out;
}

// One rule named "a" with the given lines, and the one warning it gets.
void Refused(const std::string& body, const std::string& warning) {
  const RulesResolved r = Resolve("[rule.a]\n" + body);
  Check(r.rules.empty(), "refused: " + warning);
  CheckLines(r.warnings, {"rule a: " + warning}, "the sentence for " + body);
}

RuleSubject Page(const std::string& host, const std::string& address, const std::string& title = "", const std::string& profile = "Personal") {
  RuleSubject subject;
  subject.host = host;
  subject.address = address.empty() ? host : address;
  subject.title = title;
  subject.profile = profile;
  subject.spaces = {"Work", "Home", "My \"Own\" Space", "."};
  return subject;
}

template <typename T>
std::string By(const std::optional<Decided<T>>& decided) {
  return decided ? decided->rule : std::string("-");
}

void Reading() {
  g_section = "reading";
  const RulesResolved r = Resolve(
      "[rule.gh-prs]\nsite = \"GitHub.com\"\ncontains = \"  /Pull/ \"\npin_to = \"Work/Reviews\"\ntag = [\"+work\", \"-later\"]\n"
      "[rule.figma]\nsite = [\"figma.com\", \"figjam.com\", \"FIGMA.com\"]\narchive_after = \"never\"\nkeep_loaded = true\n"
      "[rule.docs-peek]\ntitle = \" RFC \"\ntagged = \"work\"\npeek = false\n"
      "[rule.jira-links]\ncontains = \"jira\"\nspace = \" Work \"\nprofile = \" Personal \"\n");
  CheckLines(r.warnings, {}, "a good file has no warnings");
  Check(r.more_warnings == 0 && r.rules.size() == 4, "four rules");
  CheckEq(Ids(r), "gh-prs figma docs-peek jira-links ", "in the file's order");
  const Rule* gh = Find(r, "gh-prs");
  Check(gh && gh->sites == std::vector<std::string>{"github.com"} && gh->contains == "/pull/" && gh->order == 0, "site and contains, normalized");
  Check(gh && gh->pin_to && gh->pin_to->space == "Work" && gh->pin_to->folder == std::vector<std::string>{"Reviews"}, "pin_to");
  Check(gh && gh->tags == std::vector<TagChange>{{true, "work"}, {false, "later"}}, "tags, in the order written");
  Check(gh && !gh->space && !gh->peek && !gh->keep_loaded && !gh->archive_hours, "nothing else is set");
  const Rule* figma = Find(r, "figma");
  Check(figma && figma->sites == std::vector<std::string>{"figma.com", "figjam.com"}, "a list of sites, without the repeat");
  Check(figma && figma->archive_hours == std::optional<int>(0) && figma->keep_loaded == std::optional<bool>(true), "never and keep_loaded");
  const Rule* docs = Find(r, "docs-peek");
  Check(docs && docs->title == "rfc" && docs->tagged == "work" && docs->peek == std::optional<bool>(false), "title folded, tagged, peek");
  const Rule* jira = Find(r, "jira-links");
  Check(jira && jira->space == std::optional<std::string>("Work") && jira->profile == "Personal", "space and profile, trimmed");

  const struct {
    const char* text;
    int hours;
  } kArchive[] = {{"never", 0}, {"12h", 12}, {"24h", 24}, {"7d", 168}, {"30d", 720}};
  for (const auto& choice : kArchive) {
    const RulesResolved a = Resolve("[rule.a]\nsite = \"a.com\"\narchive_after = \"" + std::string(choice.text) + "\"\n");
    Check(a.warnings.empty() && a.rules.size() == 1 && a.rules[0].archive_hours == std::optional<int>(choice.hours), std::string("archive_after ") + choice.text);
  }

  Check(Resolve("").rules.empty() && Resolve("").warnings.empty(), "an empty file");
  Check(Resolve("[rule]\n").rules.empty() && Resolve("[rule]\n").warnings.empty(), "an empty rule table");
  // Every single condition is enough, and every single action.
  for (const char* condition : {"site = \"a.com\"", "contains = \"a\"", "title = \"a\"", "tagged = \"a\"", "profile = \"Work\""}) {
    const RulesResolved one = Resolve("[rule.a]\n" + std::string(condition) + "\npeek = true\n");
    Check(one.rules.size() == 1 && one.warnings.empty(), std::string("one condition: ") + condition);
  }
  for (const char* action : {"space = \"Work\"", "pin_to = \".\"", "peek = true", "archive_after = \"7d\"", "keep_loaded = false", "tag = [\"+a\"]"}) {
    const RulesResolved one = Resolve("[rule.a]\nsite = \"a.com\"\n" + std::string(action) + "\n");
    Check(one.rules.size() == 1 && one.warnings.empty(), std::string("one action: ") + action);
  }

  // The browser's rule for a site and a contains text is used when it is given.
  const RulesResolved normalized = ResolveRules(ParseOrDie("[rule.a]\nsite = \"x\"\ncontains = \"Y\"\npeek = true\n[rule.b]\nsite = \"bad\"\npeek = true\n"),
                                                [](LinkMatch match, std::string_view text) -> std::optional<std::string> {
                                                  if (text == "bad") return std::nullopt;
                                                  return std::string(match == LinkMatch::kSite ? "site:" : "text:") + std::string(text);
                                                });
  Check(normalized.rules.size() == 1 && normalized.rules[0].sites == std::vector<std::string>{"site:x"} && normalized.rules[0].contains == "text:Y",
        "the normalizer is used");
  CheckLines(normalized.warnings, {"rule b: \"bad\" isn't a site; write a domain such as github.com"}, "and it can refuse");
  const RulesResolved refused_text = ResolveRules(ParseOrDie("[rule.a]\ncontains = \"q\"\npeek = true\n"),
                                                  [](LinkMatch, std::string_view) -> std::optional<std::string> { return std::nullopt; });
  CheckLines(refused_text.warnings, {"rule a: \"q\" can't be used as text to look for"}, "a text it refuses");
  // Without one, only ASCII capitals are made small in `contains`.
  const RulesResolved accents = Resolve("[rule.a]\ncontains = \"Caf\xC3\x89\"\npeek = true\n");
  Check(accents.rules.size() == 1 && accents.rules[0].contains == "caf\xC3\x89", "contains keeps a capital that is not ASCII");
}

void Refusals() {
  g_section = "refusals";
  const std::string action = "peek = true\n";
  const std::string condition = "site = \"a.com\"\n";
  Refused(condition + "colour = 1\n" + action,
          "unknown key \"colour\"; use site, contains, title, tagged, profile, space, pin_to, peek, archive_after, keep_loaded, tag and order");
  Refused(action, "needs a condition: site, contains, title, tagged or profile");
  Refused(condition, "needs an action: space, pin_to, peek, archive_after, keep_loaded or tag");
  Refused(condition + action + "order = \"1\"\n", "order must be a whole number");
  Refused(condition + action + "order = 1.5\n", "order must be a whole number");
  Refused("site = 1\n" + action, "site must be a website or a list of websites, in quotes");
  Refused("site = [\"a.com\", 1]\n" + action, "site must be a website or a list of websites, in quotes");
  Refused("site = []\n" + action, "site is empty");
  Refused("site = \"  \"\n" + action, "site is empty");
  Refused("site = [\"a.com\", \"\"]\n" + action, "site is empty");
  Refused("site = \"a b\"\n" + action, "\"a b\" isn't a site; write a domain such as github.com");
  Refused("site = \"" + std::string(201, 'a') + "\"\n" + action, "\"" + std::string(40, 'a') + "\xE2\x80\xA6\" isn't a site; write a domain such as github.com");
  Refused("contains = 1\n" + action, "contains must be text in quotes");
  Refused("contains = \" \"\n" + action, "contains is empty");
  Refused("contains = \"" + std::string(201, 'a') + "\"\n" + action, "contains is longer than 200 bytes");
  Refused("title = [\"a\"]\n" + action, "title must be text in quotes");
  Refused("title = \"\"\n" + action, "title is empty");
  Refused("title = \"" + std::string(201, 'a') + "\"\n" + action, "title is longer than 200 bytes");
  for (const char* tagged : {"1", "\"+work\"", "\"-work\"", "\"Work\"", "\"\"", "\"a b\""}) {
    Refused("tagged = " + std::string(tagged) + "\n" + action, "tagged must be a tag's name, without + or -, such as \"work\"");
  }
  Refused("profile = 1\n" + action, "profile must be text in quotes");
  Refused("profile = \" \"\n" + action, "profile is empty");
  Refused("profile = \"" + std::string(769, 'a') + "\"\n" + action, "profile is longer than 768 bytes");
  Refused(condition + "space = 1\n", "space must be text in quotes");
  Refused(condition + "space = \"\"\n", "space is empty");
  Refused(condition + "space = \"" + std::string(769, 'a') + "\"\n", "space is longer than 768 bytes");
  Refused(condition + "pin_to = \"\"\n", "pin_to is empty");
  Refused(condition + "pin_to = 1\n", "pin_to must be text such as \"Work/Reviews\", or { space = \"Work\", folder = [\"Reviews\"] }");
  Refused(condition + "peek = \"false\"\n", "peek must be true or false, without quotes");
  Refused(condition + "keep_loaded = 1\n", "keep_loaded must be true or false, without quotes");
  for (const char* after : {"\"1d\"", "\"7D\"", "12", "\"\""}) {
    Refused(condition + "archive_after = " + std::string(after) + "\n", "archive_after must be \"never\", \"12h\", \"24h\", \"7d\" or \"30d\"");
  }
  // The tag sentences, the first of which the design gives word for word.
  Refused(condition + "tag = [\"work\"]\n", "write +work to add the tag, or tagged = \"work\" to match it");
  Refused(condition + "tag = [\"+a\", \"later\"]\n", "write +later to add the tag, or tagged = \"later\" to match it");
  Refused(condition + "tag = \"+work\"\n", "tag must be a list such as [\"+work\"]");
  Refused(condition + "tag = [1]\n", "tag must be a list such as [\"+work\"]");
  Refused(condition + "tag = []\n", "tag is empty");
  const std::string name_rule = " isn't a tag; write + or - and then lowercase letters, digits, - or _, starting with a letter or digit, at most 32 bytes";
  Refused(condition + "tag = [\"+My Tag\"]\n", "\"+My Tag\"" + name_rule);
  Refused(condition + "tag = [\"Work\"]\n", "\"Work\"" + name_rule);
  Refused(condition + "tag = [\"+\"]\n", "\"+\"" + name_rule);
  Refused(condition + "tag = [\"+_a\"]\n", "\"+_a\"" + name_rule);
  Refused(condition + "tag = [\"+" + std::string(33, 'a') + "\"]\n", "\"+" + std::string(33, 'a') + "\"" + name_rule);

  // The lengths at the limit are kept.
  const RulesResolved at_limit = Resolve("[rule." + std::string(48, 'a') + "]\ncontains = \"" + std::string(200, 'c') + "\"\ntitle = \"" + std::string(200, 't') +
                                         "\"\ntagged = \"" + std::string(32, 'g') + "\"\nprofile = \"" + std::string(768, 'p') + "\"\ntag = [\"-" +
                                         std::string(32, 'h') + "\"]\n");
  Check(at_limit.rules.size() == 1 && at_limit.warnings.empty(), "lengths at the limit: " + Joined(at_limit.warnings));

  std::string sites = "site = [";
  for (int i = 0; i < 10; ++i) sites += "\"s" + std::to_string(i) + ".com\",";
  Check(Resolve("[rule.a]\n" + sites + "]\npeek = true\n").rules.size() == 1, "10 sites");
  Refused(sites + "\"s10.com\"]\n" + action, "has 11 sites; at most 10 are allowed");

  // Ids and shapes; the other rules still apply.
  const RulesResolved r = Resolve("[rule.\"A b\"]\nsite = \"a.com\"\npeek = true\n[rule]\nplain = 1\n[rule.good]\nsite = \"a.com\"\npeek = true\n");
  CheckEq(Ids(r), "good ", "the good rule stays");
  CheckLines(r.warnings,
             {"rule A b: an id has a-z, 0-9, _ and - only, starts with a letter or a digit, and is at most 48 bytes", "rule plain: must be a table, such as [rule.plain]"},
             "a bad id and a plain key");
  Check(Resolve("[rule." + std::string(49, 'a') + "]\nsite = \"a.com\"\npeek = true\n").rules.empty(), "an id of 49 bytes");
  CheckLines(Resolve("[[rule]]\nsite = \"a.com\"\n").warnings, {"rule must be a table of rules, such as [rule.work]"}, "[[rule]] is not the form");
  CheckLines(Resolve("[rules.a]\nsite = \"a.com\"\npeek = true\n").warnings, {"unknown key \"rules\"; rules.toml has [rule.<id>] tables only"}, "a misspelled table");
  // Controls and bidirectional marks a person wrote do not reach a warning.
  const RulesResolved marked = Resolve("[rule.\"x\\u202Ey\"]\npeek = true\n");
  Check(marked.warnings.size() == 1 && marked.warnings[0].find("\xE2\x80\xAE") == std::string::npos, "a bidirectional mark is taken out");
}

void Order() {
  g_section = "order";
  const RulesResolved r = Resolve(
      "[rule.last]\nsite = \"a.com\"\npeek = true\norder = 5\n"
      "[rule.zed]\nsite = \"a.com\"\nkeep_loaded = true\n"
      "[rule.first]\nsite = \"a.com\"\npeek = false\norder = -10\n"
      "[rule.apple]\nsite = \"a.com\"\nkeep_loaded = true\n");
  CheckEq(Ids(r), "first zed apple last ", "by order, then by place in the file, not by id");
  const RuleOutcome out = EvaluateRules(r, Page("a.com", ""));
  CheckEq(By(out.peek), "first", "the lower order wins");
  CheckEq(By(out.keep_loaded), "zed", "and then the file's order");
}

void FirstWins() {
  g_section = "first wins";
  const RulesResolved r = Resolve(
      "[rule.one]\nsite = \"a.com\"\nspace = \"Work\"\npeek = false\n"
      "[rule.two]\ncontains = \"a.com\"\nspace = \"Home\"\npin_to = \"Home/X\"\npeek = true\narchive_after = \"7d\"\n"
      "[rule.three]\nsite = \"a.com\"\npin_to = \"Work\"\narchive_after = \"24h\"\nkeep_loaded = false\n"
      "[rule.four]\nsite = \"a.com\"\nkeep_loaded = true\n");
  const RuleOutcome out = EvaluateRules(r, Page("a.com", ""));
  Check(out.space && out.space->value == "Work" && out.space->rule == "one", "space: the first");
  Check(out.peek && !out.peek->value && out.peek->rule == "one", "peek: the first, and false is a value");
  Check(out.pin_to && out.pin_to->value.space == "Home" && out.pin_to->rule == "two", "pin_to: the first that sets it");
  Check(out.archive_hours && out.archive_hours->value == 168 && out.archive_hours->rule == "two", "archive_after");
  Check(out.keep_loaded && !out.keep_loaded->value && out.keep_loaded->rule == "three", "keep_loaded");
  Check(out.tags.empty(), "no tags");
  const RuleOutcome other = EvaluateRules(r, Page("b.com", ""));
  Check(!other.space && !other.pin_to && !other.peek && !other.archive_hours && !other.keep_loaded && other.tags.empty(), "another page: nothing");
}

// A Space the Profile does not have is passed over, as links.toml passes over such a route.
void Spaces() {
  g_section = "spaces";
  const RulesResolved r = Resolve(
      "[rule.gone]\nsite = \"a.com\"\nspace = \"Gone\"\ntag = [\"+seen\"]\npeek = true\n"
      "[rule.there]\nsite = \"a.com\"\nspace = \"home\"\npeek = false\n"
      "[rule.after]\ntagged = \"seen\"\nspace = \"Work\"\nkeep_loaded = true\n");
  RuleSubject page = Page("a.com", "");
  page.spaces = {"Work", " HOME "};
  const RuleOutcome out = EvaluateRules(r, page);
  Check(out.space && out.space->rule == "there" && out.space->value == "home", "the first rule whose Space the Profile has, compared as names are");
  Check(By(out.peek) == "gone" && out.tags == std::set<std::string>{"seen"} && By(out.keep_loaded) == "after", "the rest of the rule passed over still applies");
  page.spaces = {"Work"};
  CheckEq(By(EvaluateRules(r, page).space), "after", "and a later one still");
  page.spaces = {"Other"};
  Check(!EvaluateRules(r, page).space && EvaluateRules(r, page).peek, "none there: no Space");
  page.spaces.clear();
  Check(!EvaluateRules(r, page).space, "no Spaces given");
  // A Space's name is compared as links.toml compares it: two that differ by an accented capital are two.
  const RulesResolved greek = Resolve("[rule.a]\nsite = \"a.com\"\nspace = \"\xCE\xAC\xCE\xBB\"\n");
  page.spaces = {"\xCE\x86\xCE\xBB"};
  Check(!EvaluateRules(greek, page).space, "not the other one");
  page.spaces = {"\xCE\x86\xCE\xBB", "\xCE\xAC\xCE\xBB"};
  CheckEq(By(EvaluateRules(greek, page).space), "a", "the one it names");
  // "." is a name here, not the tab's own Space.
  const RulesResolved dot = Resolve("[rule.a]\nsite = \"a.com\"\nspace = \".\"\n");
  page.spaces = {"Work"};
  Check(!EvaluateRules(dot, page).space, "no Space is named .");
  page.spaces = {"Work", "."};
  CheckEq(By(EvaluateRules(dot, page).space), "a", "one is");
}

void Conditions() {
  g_section = "conditions";
  const RulesResolved site = Resolve("[rule.a]\nsite = [\"github.com\", \"example.org\"]\npeek = true\n");
  const auto matches = [](const RulesResolved& rules, const RuleSubject& subject) { return EvaluateRules(rules, subject).peek.has_value(); };
  Check(matches(site, Page("github.com", "")), "the site");
  Check(matches(site, Page("gist.github.com", "")), "a subdomain");
  Check(matches(site, Page("www.example.org", "")), "the second site of the list");
  Check(!matches(site, Page("notgithub.com", "")), "not a longer name");
  Check(!matches(site, Page("github.com.evil.test", "")), "not a suffix of another site");
  Check(!matches(site, Page("", "")), "not a page with no host");

  const RulesResolved text = Resolve("[rule.a]\ncontains = \"/Pull/\"\npeek = true\n");
  Check(matches(text, Page("github.com", "github.com/o/r/PULL/1")), "contains, whatever the ASCII capitals");
  Check(!matches(text, Page("github.com", "github.com/o/r/pulls")), "contains");

  const RulesResolved title = Resolve("[rule.a]\ntitle = \"r\xC3\xA9sum\xC3\xA9 RFC\"\npeek = true\n");
  Check(matches(title, Page("a.com", "", "My R\xC3\x89SUM\xC3\x89 rfc draft")), "title, whatever the capitals");
  Check(!matches(title, Page("a.com", "", "resume rfc")), "an accent is a letter");
  // A title of the longest length, 200 bytes, in letters of two and of four bytes, and one whose small letters take more bytes than it does.
  const auto repeated = [](const std::string& letter, int count) {
    std::string out;
    for (int i = 0; i < count; ++i) out += letter;
    return out;
  };
  for (const auto& [capital, small, count] : {std::tuple<std::string, std::string, int>{"\xC3\x89", "\xC3\xA9", 100},
                                              {"\xF0\x90\x90\x80", "\xF0\x90\x90\xA8", 50},
                                              {"\xC8\xBA", "\xE2\xB1\xA5", 100}}) {
    const RulesResolved longest = Resolve("[rule.a]\ntitle = \"" + repeated(capital, count) + "\"\npeek = true\n");
    CheckLines(longest.warnings, {}, "200 bytes as written");
    Check(longest.rules.size() == 1 && longest.rules[0].title == repeated(small, count), "every letter of a long title is folded");
    Check(matches(longest, Page("a.com", "", "x " + repeated(small, count) + " y")) && matches(longest, Page("a.com", "", repeated(capital, count))),
          "and matches either case");
    Check(!matches(longest, Page("a.com", "", repeated(small, count - 1))), "but not one letter less");
    CheckLines(Resolve("[rule.a]\ntitle = \"a" + repeated(capital, count) + "\"\npeek = true\n").warnings, {"rule a: title is longer than 200 bytes"},
               "201 bytes");
  }
  // A page's own title may be far longer.
  Check(matches(title, Page("a.com", "", repeated("\xC3\x89", 100000) + "R\xC3\x89SUM\xC3\x89 RFC")), "at the end of a very long page title");
  // Bytes that are not UTF-8 match no letter, and what follows them is still folded.
  const RulesResolved letter_a = Resolve("[rule.a]\ntitle = \"a\"\npeek = true\n");
  for (const char* overlong : {"\xC1\x81", "\xE0\x81\x81", "\xF0\x80\x81\x81", "\xC1\xA1"}) {
    Check(!matches(letter_a, Page("x.com", "x.com", overlong)), "an overlong form is not the letter");
  }
  const RulesResolved accented = Resolve("[rule.a]\ntitle = \"\xC3\xA9t\"\npeek = true\n");
  for (const char* truncated : {"\xC3", "\xE2\x84", "\xF0\x90\x90"}) {
    Check(matches(accented, Page("a.com", "", std::string(truncated) + "\xC3\x89T")), "a cut sequence before the letters");
    Check(!matches(accented, Page("a.com", "", std::string("\xC3\x89") + truncated)), "a cut sequence at the end is not a letter");
  }

  // A title ignores capitals in every script, where `contains` does so for A to Z only.
  const RulesResolved cafe = Resolve("[rule.a]\ntitle = \"caf\xC3\xA9\"\npeek = true\n");
  Check(matches(cafe, Page("a.com", "", "CAF\xC3\x89")) && matches(cafe, Page("a.com", "", "Caf\xC3\xA9")), "caf\xC3\xA9 in a title, in capitals too");
  const RulesResolved greek = Resolve("[rule.a]\ntitle = \"\xCE\x86\xCE\xBB\xCF\x86\xCE\xB1\"\npeek = true\n");
  Check(matches(greek, Page("a.com", "", "\xCE\xAC\xCE\xBB\xCF\x86\xCE\xB1")) && matches(greek, Page("a.com", "", "\xCE\x86\xCE\x9B\xCE\xA6\xCE\x91")),
        "an accented Greek capital");
  // A Profile's name is compared as links.toml compares it, not as text is.
  const RulesResolved named = Resolve("[rule.a]\nprofile = \"\xCE\x86\xCE\xBB\"\npeek = true\n");
  Check(matches(named, Page("a.com", "", "", "\xCE\x86\xCE\xBB")) && !matches(named, Page("a.com", "", "", "\xCE\xAC\xCE\xBB")),
        "an accented capital makes another Profile's name");
  Check(!matches(title, Page("a.com", "", "")), "no title yet");

  const RulesResolved profile = Resolve("[rule.a]\nprofile = \"Personal\"\npeek = true\n");
  Check(matches(profile, Page("a.com", "", "", " PERSONAL ")), "the Profile's name, as SameName compares it");
  Check(!matches(profile, Page("a.com", "", "", "Work")), "another Profile");
  Check(!matches(profile, Page("a.com", "", "", "")), "a Profile with no name");

  const RulesResolved all = Resolve("[rule.a]\nsite = \"a.com\"\ncontains = \"x\"\ntitle = \"t\"\ntagged = \"g\"\nprofile = \"P\"\npeek = true\n"
                                    "[rule.tagger]\norder = -1\nsite = [\"a.com\", \"b.com\"]\ncontains = \"y\"\ntag = [\"+g\"]\n");
  Check(matches(all, Page("a.com", "a.com/xy", "t", "P")), "every condition holds");
  Check(!matches(all, Page("b.com", "b.com/xy", "t", "P")), "site does not");
  Check(!matches(all, Page("a.com", "a.com/y", "t", "P")), "contains does not");
  Check(!matches(all, Page("a.com", "a.com/xy", "u", "P")), "title does not");
  Check(!matches(all, Page("a.com", "a.com/x", "t", "P")), "tagged does not");
  Check(!matches(all, Page("a.com", "a.com/xy", "t", "Q")), "profile does not");
}

void Tags() {
  g_section = "tags";
  // Through three rules: the first adds, the second sees it and swaps it, the third sees the swap.
  const RulesResolved r = Resolve(
      "[rule.one]\nsite = \"a.com\"\ntag = [\"+work\", \"+draft\"]\n"
      "[rule.two]\ntagged = \"work\"\ntag = [\"+review\", \"-draft\"]\n"
      "[rule.three]\ntagged = \"review\"\npeek = false\n"
      "[rule.gone]\ntagged = \"draft\"\nkeep_loaded = true\n");
  const RuleOutcome out = EvaluateRules(r, Page("a.com", ""));
  Check(out.tags == std::set<std::string>{"review", "work"}, "added and removed at once");
  CheckEq(By(out.peek), "three", "a later rule sees an earlier tag");
  CheckEq(By(out.keep_loaded), "-", "and does not see a removed one");
  // Only an earlier rule: the order of evaluation decides.
  const RulesResolved later = Resolve("[rule.reads]\ntagged = \"work\"\npeek = false\n[rule.adds]\nsite = \"a.com\"\ntag = [\"+work\"]\n");
  Check(!EvaluateRules(later, Page("a.com", "")).peek, "a tag added later is not seen");
  const RulesResolved ordered = Resolve("[rule.reads]\ntagged = \"work\"\npeek = false\n[rule.adds]\nsite = \"a.com\"\ntag = [\"+work\"]\norder = -1\n");
  Check(EvaluateRules(ordered, Page("a.com", "")).peek.has_value(), "unless `order` puts it first");
  // A rule's own tags are not seen by its own condition, and a rule that does not match adds nothing.
  const RulesResolved self = Resolve("[rule.self]\ntagged = \"x\"\ntag = [\"+x\"]\npeek = false\n[rule.other]\nsite = \"b.com\"\ntag = [\"+x\"]\n");
  const RuleOutcome none = EvaluateRules(self, Page("a.com", ""));
  Check(none.tags.empty() && !none.peek, "nothing from either");
  // Add then remove in one rule, in the order written.
  const RulesResolved both = Resolve("[rule.a]\nsite = \"a.com\"\ntag = [\"+x\", \"-x\", \"-y\", \"+y\"]\n");
  Check(EvaluateRules(both, Page("a.com", "")).tags == std::set<std::string>{"y"}, "in the order written");

  // At most 16 tags on one tab; a removal makes room again.
  std::string many = "[rule.a]\nsite = \"a.com\"\ntag = [";
  for (int i = 0; i < 17; ++i) many += "\"+t" + std::to_string(10 + i) + "\",";
  many += "]\n";
  const RuleOutcome full = EvaluateRules(Resolve(many), Page("a.com", ""));
  Check(full.tags.size() == 16 && full.tags.contains("t25") && !full.tags.contains("t26"), "the seventeenth is not added");
  const RuleOutcome room = EvaluateRules(Resolve(many + "[rule.b]\nsite = \"a.com\"\ntag = [\"+t10\", \"-t10\", \"+z\"]\n"), Page("a.com", ""));
  Check(room.tags.size() == 16 && room.tags.contains("z") && !room.tags.contains("t10"), "a removal makes room");
}

// How long the rules of `text` take to read and check, and what they warn of. The limit is many times what it takes, and a small part of what it took when the
// work grew with how often a file writes a tag, or with how often a pair of rules was compared.
void ReadsSoon(const std::string& text, const std::vector<std::string>& expected, const std::string& what) {
  Check(text.size() <= kMaxUserFileBytes, what + ": within the file's size limit");
  const Value parsed = ParseOrDie(text);
  const auto start = std::chrono::steady_clock::now();
  const RulesResolved r = ResolveRules(parsed);
  const auto taken = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  CheckLines(r.warnings, expected, what);
  Check(taken < 10000, what + ": checked in " + std::to_string(taken) + " ms");
}

void ManyTags() {
  // One rule names 17 tags, so that no tag is sure to fit after it, and then one of them very many times. Rules that ask for a tag alternate with rules that give it.
  std::string repeated = "[rule.many]\nsite = \"x.com\"\ntag = [";
  for (int i = 0; i < 17; ++i) repeated += "\"+t" + std::to_string(i) + "\",";
  for (int i = 0; i < 90000; ++i) repeated += "\"+t0\",";
  repeated += "]\n";
  for (int i = 0; i < 70; ++i) {
    const std::string n = std::to_string(i);
    repeated += "[rule.a" + n + "]\ntagged = \"g\"\npeek = true\n[rule.g" + n + "]\nsite = \"x.com\"\ntag = [\"+g\"]\n";
  }
  repeated += "[rule.p]\ntagged = \"g\"\narchive_after = \"7d\"\n[rule.q]\ntagged = \"g\"\narchive_after = \"30d\"\n";
  ReadsSoon(repeated, {"rule q never sets archive_after: rule p matches the same pages first"}, "one tag written very many times");

  // Two hundred rules that each give a hundred tags. Each asks for one of them on ten sites that it shares with one other rule, a hundred rules away.
  std::string tags = "tag = [";
  for (int t = 0; t < 100; ++t) tags += "\"+t" + std::to_string(t) + "\",";
  tags += "]\n";
  std::string paired;
  for (int i = 0; i < 200; ++i) {
    const std::string pair = std::to_string(i % 100);
    paired += "[rule.r" + std::to_string(i) + "]\ntagged = \"t" + pair + "\"\nsite = [";
    for (int s = 0; s < 10; ++s) paired += "\"s" + std::to_string(s) + ".p" + pair + ".com\",";
    paired += "]\npeek = true\n" + tags;
  }
  ReadsSoon(paired, {}, "very many tags on very many pairs of rules");
}

void Conflicts() {
  g_section = "conflicts";
  const std::string a = "[rule.a]\nsite = [\"x.com\", \"y.com\"]\ncontains = \"q\"\nprofile = \"Personal\"\n";
  const std::string b = "[rule.b]\nsite = [\"Y.com\", \"X.com\"]\ncontains = \"Q\"\nprofile = \"personal\"\n";
  const auto warnings = [](const std::string& text) { return Resolve(text).warnings; };
  CheckLines(warnings(a + "pin_to = \"Work\"\n" + b + "pin_to = \"Home\"\n"), {"rule b never sets pin_to: rule a matches the same pages first"}, "pin_to");
  CheckLines(warnings(a + "space = \"Work\"\n" + b + "space = \"Home\"\n"), {"rule b sets space only when the Space Work is missing: rule a matches the same pages first"}, "space");
  CheckLines(warnings(a + "peek = true\n" + b + "peek = false\n"), {"rule b never sets peek: rule a matches the same pages first"}, "peek");
  CheckLines(warnings(a + "archive_after = \"7d\"\n" + b + "archive_after = \"30d\"\n"), {"rule b never sets archive_after: rule a matches the same pages first"},
             "archive_after");
  CheckLines(warnings(a + "keep_loaded = true\n" + b + "keep_loaded = false\n"), {"rule b never sets keep_loaded: rule a matches the same pages first"},
             "keep_loaded");
  CheckLines(warnings(a + "peek = true\nkeep_loaded = true\n" + b + "keep_loaded = false\npeek = false\n"),
             {"rule b never sets peek: rule a matches the same pages first", "rule b never sets keep_loaded: rule a matches the same pages first"}, "two actions");
  Check(Resolve(a + "peek = true\n" + b + "peek = false\n").rules.size() == 2, "both rules are kept");

  // Not a conflict.
  CheckLines(warnings(a + "pin_to = \"Work/Reviews\"\npeek = true\n" + b + "pin_to = \"work/reviews\"\npeek = true\n"), {}, "the same value");
  CheckLines(warnings(a + "space = \"Work\"\n" + b + "space = \"work\"\n"), {}, "the same Space");
  CheckLines(warnings(a + "peek = true\n" + b + "keep_loaded = false\n"), {}, "different actions");
  CheckLines(warnings(a + "tag = [\"+a\"]\n" + b + "tag = [\"-a\"]\n"), {}, "tags add up");
  CheckLines(warnings(a + "peek = true\n[rule.b]\nsite = \"x.com\"\ncontains = \"q\"\nprofile = \"Personal\"\npeek = false\n"), {}, "fewer sites");
  CheckLines(warnings(a + "peek = true\n[rule.b]\nsite = [\"x.com\", \"y.com\"]\ncontains = \"r\"\nprofile = \"Personal\"\npeek = false\n"), {}, "another text");
  CheckLines(warnings(a + "peek = true\n[rule.b]\nsite = [\"x.com\", \"y.com\"]\ncontains = \"q\"\npeek = false\n"), {}, "another Profile");
  CheckLines(warnings("[rule.a]\ntitle = \"a\"\npeek = true\n[rule.b]\ntitle = \"b\"\npeek = false\n"), {}, "another title");
  CheckLines(warnings("[rule.a]\ntagged = \"a\"\npeek = true\n[rule.b]\ntagged = \"b\"\npeek = false\n"), {}, "another tag");

  // "Earlier" is the order of evaluation.
  CheckLines(warnings("[rule.a]\nsite = \"x.com\"\npeek = true\n[rule.b]\nsite = \"x.com\"\npeek = false\norder = -1\n"),
             {"rule a never sets peek: rule b matches the same pages first"}, "order decides which never wins");
  // Each later rule is told about the first.
  CheckLines(warnings("[rule.a]\nsite = \"x.com\"\npeek = true\n[rule.b]\nsite = \"x.com\"\npeek = true\n[rule.c]\nsite = \"x.com\"\npeek = false\n"),
             {"rule c never sets peek: rule a matches the same pages first"}, "the first one that sets it");
  // A rule between them that adds the tag lets the later one match where the earlier did not.
  const std::string tagged_a = "[rule.a]\ntagged = \"g\"\npeek = true\n";
  const std::string tagger = "[rule.t]\nsite = \"x.com\"\ntag = [\"+g\"]\n";
  const std::string tagged_b = "[rule.b]\ntagged = \"g\"\npeek = false\n";
  CheckLines(warnings(tagged_a + tagger + tagged_b), {}, "a tag added between the two");
  CheckLines(warnings(tagger + tagged_a + tagged_b), {"rule b never sets peek: rule a matches the same pages first"}, "a tag added before both");
  const std::vector<std::string> never = {"rule b never sets peek: rule a matches the same pages first"};
  const auto between = [&](const std::string& first, const std::string& middle) { return warnings(first + tagged_a + middle + tagged_b); };
  CheckLines(warnings(tagged_a + tagged_b + tagger), {"rule b never sets peek: rule a matches the same pages first"}, "a tag added after both");
  // A rule that needs the tag itself only gives it again.
  CheckLines(between(tagger, "[rule.m]\ntagged = \"g\"\ntag = [\"+g\"]\n"), never, "a rule that needs the tag");
  // So does one whose pages all had it already.
  CheckLines(between(tagger, "[rule.m]\nsite = \"x.com\"\ntag = [\"+g\"]\n"), never, "the same pages again");
  CheckLines(between(tagger, "[rule.m]\nsite = \"sub.x.com\"\ncontains = \"q\"\nprofile = \"Work\"\ntag = [\"+g\"]\n"), never, "fewer of the same pages");
  CheckLines(between(tagger, "[rule.m]\nsite = \"y.com\"\ntag = [\"+g\"]\n"), {}, "other pages");
  CheckLines(between(tagger, "[rule.m]\nsite = [\"x.com\", \"y.com\"]\ntag = [\"+g\"]\n"), {}, "more pages");
  CheckLines(between(tagger, "[rule.m]\ncontains = \"q\"\ntag = [\"+g\"]\n"), {}, "pages of any site");
  CheckLines(between("[rule.t]\ncontains = \"ab\"\ntag = [\"+g\"]\n", "[rule.m]\ncontains = \"xaby\"\ntag = [\"+g\"]\n"), never, "a longer text");
  CheckLines(between("[rule.t]\ncontains = \"ab\"\ntag = [\"+g\"]\n", "[rule.m]\ncontains = \"a\"\ntag = [\"+g\"]\n"), {}, "a shorter text");
  CheckLines(between("[rule.t]\ntitle = \"ab\"\ntag = [\"+g\"]\n", "[rule.m]\ntitle = \"a\"\ntag = [\"+g\"]\n"), {}, "a shorter title");
  CheckLines(between("[rule.t]\nprofile = \"Work\"\ntag = [\"+g\"]\n", "[rule.m]\nprofile = \"Home\"\ntag = [\"+g\"]\n"), {}, "another Profile");
  CheckLines(between("[rule.t]\ntagged = \"h\"\ntag = [\"+g\"]\n", "[rule.m]\ntagged = \"h\"\ntag = [\"+g\"]\n"), {},
             "what a tagged rule has given is not known");
  // Taken away before the earlier rule: it can be missing there.
  CheckLines(between(tagger + "[rule.r]\nsite = \"x.com\"\ntag = [\"-g\"]\n", "[rule.m]\nsite = \"x.com\"\ntag = [\"+g\"]\n"), {}, "removed, then given again");
  // A rule whose last word is to remove it gives nothing.
  CheckLines(between(tagger, "[rule.m]\nsite = \"y.com\"\ntag = [\"+g\", \"-g\"]\n"), never, "given and taken away");
  // A removal for other sites takes nothing from these pages.
  CheckLines(between(tagger + "[rule.r]\nsite = \"y.com\"\ntag = [\"-g\"]\n", "[rule.m]\nsite = \"x.com\"\ntag = [\"+g\"]\n"), never,
             "removed for another site");
  CheckLines(between(tagger + "[rule.r]\ncontains = \"q\"\ntag = [\"-g\"]\n", "[rule.m]\nsite = \"x.com\"\ntag = [\"+g\"]\n"), {},
             "a removal that can meet them");
  // A tab holds 16 tags. Where the earlier adder may find the tab full, the tag is not sure to be there.
  const auto full = [&](int others) {
    std::string many = "[rule.many]\nsite = \"x.com\"\ntag = [";
    for (int i = 0; i < others; ++i) many += (i ? std::string(", ") : std::string()) + "\"+t" + std::to_string(i) + "\"";
    return many + "]\n" + tagger + tagged_a + "[rule.room]\nsite = \"x.com\"\ntag = [\"-t0\"]\n[rule.m]\nsite = \"x.com\"\ntag = [\"+g\"]\n" + tagged_b;
  };
  CheckLines(warnings(full(16)), {}, "the tab can be full");
  CheckEq(By(EvaluateRules(Resolve(full(16)), Page("x.com", "")).peek), "b", "and then the later rule does win");
  CheckLines(warnings(full(15)), never, "16 tags fit");
  CheckEq(By(EvaluateRules(Resolve(full(15)), Page("x.com", "")).peek), "a", "and the earlier rule wins");
  // Only tags that are added count toward the 16.
  std::string removing = full(15);
  removing.insert(removing.find("\"+t0\""), "\"-zz\", ");
  CheckLines(warnings(removing), never, "a removed name takes no room");
  // Pages that no rule with these conditions meets.
  const std::string on_x = "[rule.a]\nsite = \"x.com\"\ntagged = \"g\"\nprofile = \"Work\"\npeek = true\n";
  const std::string on_x_again = "[rule.b]\nsite = \"x.com\"\ntagged = \"g\"\nprofile = \"Work\"\npeek = false\n";
  CheckLines(warnings(on_x + "[rule.m]\nsite = \"y.com\"\ntag = [\"+g\"]\n" + on_x_again), never, "a tag for another site");
  CheckLines(warnings(on_x + "[rule.m]\nprofile = \"Home\"\ntag = [\"+g\"]\n" + on_x_again), never, "a tag for another Profile");
  CheckLines(warnings(on_x + "[rule.m]\nsite = \"a.x.com\"\ntag = [\"+g\"]\n" + on_x_again), {}, "a tag for some of the pages");
  const std::string on_sub = "[rule.a]\nsite = \"a.x.com\"\ntagged = \"g\"\npeek = true\n";
  const std::string on_sub_again = "[rule.b]\nsite = \"a.x.com\"\ntagged = \"g\"\npeek = false\n";
  CheckLines(warnings(on_sub + "[rule.m]\nsite = \"x.com\"\ntag = [\"+g\"]\n" + on_sub_again), {}, "a tag for a wider site");
  ManyTags();
}

void TitleNotKnown() {
  g_section = "title not known";
  const std::string warning = "rule a: the title is not known when a link arrives";
  for (const char* condition : {"title = \"a\"\n", "tagged = \"a\"\n"}) {
    const RulesResolved r = Resolve("[rule.a]\n" + std::string(condition) + "space = \"Work\"\n");
    CheckLines(r.warnings, {warning}, "only space");
    Check(r.rules.size() == 1, "the rule is kept");
    for (const char* other : {"pin_to = \".\"", "peek = true", "keep_loaded = true", "archive_after = \"7d\"", "tag = [\"+x\"]"}) {
      CheckLines(Resolve("[rule.a]\n" + std::string(condition) + "space = \"Work\"\n" + other + "\n").warnings, {}, std::string("space and ") + other);
    }
  }
  CheckLines(Resolve("[rule.a]\nsite = \"a.com\"\nspace = \"Work\"\n").warnings, {}, "a site is known");
  CheckLines(Resolve("[rule.a]\ntitle = \"a\"\npeek = true\n").warnings, {}, "no space");
}

void Limits() {
  g_section = "limits";
  std::string text;
  for (int i = 0; i < 205; ++i) text += "[rule.r" + std::to_string(i) + "]\nsite = \"s" + std::to_string(i) + ".com\"\npeek = true\n";
  const RulesResolved r = Resolve("[rule.bad]\npeek = true\n" + text);
  Check(r.rules.size() == 200 && Find(r, "r199") && !Find(r, "r200"), "200 rules that read cleanly");
  CheckLines(r.warnings, {"rule bad: needs a condition: site, contains, title, tagged or profile", "only the first 200 rules are used; the other 5 are ignored"},
             "the rest are counted");
  // The limit is by place in the file, not by `order`.
  const RulesResolved late = Resolve(text.substr(0) + "[rule.early]\nsite = \"e.com\"\npeek = true\norder = -1\n");
  Check(!Find(late, "early"), "a low order does not get past the limit");

  std::string bad;
  for (int i = 0; i < 23; ++i) bad += "[rule.r" + std::to_string(10 + i) + "]\npeek = true\n";
  const RulesResolved many = Resolve(bad);
  Check(many.warnings.size() == 20 && many.more_warnings == 3, "20 warnings and the count of the rest");
  Check(kMaxRules == 200 && kMaxTabTags == 16 && kMaxRulesWarnings == 20, "the design's numbers");
}

void Local() {
  g_section = "local";
  const Value shared = ParseOrDie(
      "[rule.a]\nsite = \"a.com\"\npin_to = \"Work\"\n"
      "[rule.b]\nsite = \"a.com\"\npeek = true\n"
      "[rule.c]\nsite = \"a.com\"\nkeep_loaded = true\n");
  const Value local = ParseOrDie(
      "[rule.d]\nsite = \"a.com\"\nkeep_loaded = false\n"
      "[rule.a]\nsite = \"a.com\"\npeek = false\n");
  const CombinedRules combined = CombineRuleFiles(shared, local);
  CheckEq(Ids(combined.resolved), "b c d a ", "a replaced rule and the local file's rules come after the shared ones");
  const Rule* a = Find(combined.resolved, "a");
  Check(a && !a->pin_to && a->peek == std::optional<bool>(false), "a local rule replaces the shared one as a whole");
  const RuleOutcome out = EvaluateRules(combined.resolved, Page("a.com", ""));
  CheckEq(By(out.peek), "b", "the shared rule that is left wins over the replaced one");
  CheckEq(By(out.keep_loaded), "c", "and over a new local one");
  CheckLines(combined.shared.warnings, {}, "nothing to say of the shared file");
  CheckLines(combined.local.warnings, {"rule d never sets keep_loaded: rule c matches the same pages first", "rule a never sets peek: rule b matches the same pages first"},
             "a conflict across the files is the later rule's file's");
  Check(combined.resolved.warnings == combined.local.warnings, "the effective list has them too");

  // A local `order` moves a rule first; then the shared rule is the one that never wins.
  const CombinedRules first = CombineRuleFiles(shared, ParseOrDie("[rule.z]\nsite = \"a.com\"\npeek = false\norder = -1\n"));
  CheckLines(first.shared.warnings, {"rule b never sets peek: rule z matches the same pages first"}, "said by the shared file, which holds b");
  CheckLines(first.local.warnings, {}, "not by the local one");

  // Each file says what is wrong with its own rules, a replaced shared rule too.
  const CombinedRules own = CombineRuleFiles(ParseOrDie("[rule.a]\npeek = true\n[rule.s]\nsite = \"a.com\"\npeek = true\n"),
                                             ParseOrDie("[rule.a]\nsite = \"a.com\"\npeek = true\n[rule.l]\nsite = \"b.com\"\n"));
  CheckLines(own.shared.warnings, {"rule a: needs a condition: site, contains, title, tagged or profile"}, "the shared file's own");
  CheckLines(own.local.warnings, {"rule l: needs an action: space, pin_to, peek, archive_after, keep_loaded or tag"}, "the local file's own");
  CheckLines(own.resolved.warnings, {"rule l: needs an action: space, pin_to, peek, archive_after, keep_loaded or tag"}, "what is in effect");

  // A conflict inside the shared file that the local file takes away is not said.
  const CombinedRules fixed = CombineRuleFiles(ParseOrDie("[rule.a]\nsite = \"a.com\"\npeek = true\n[rule.b]\nsite = \"a.com\"\npeek = false\n"),
                                               ParseOrDie("[rule.a]\nsite = \"c.com\"\npeek = true\n"));
  CheckLines(fixed.shared.warnings, {}, "not said of the shared file");
  CheckLines(fixed.local.warnings, {}, "nor of the local one");

  // A conflict inside the local file is said once.
  const CombinedRules inside =
      CombineRuleFiles(ParseOrDie(""), ParseOrDie("[rule.a]\nsite = \"a.com\"\npeek = true\n[rule.b]\nsite = \"a.com\"\npeek = false\n"));
  CheckLines(inside.local.warnings, {"rule b never sets peek: rule a matches the same pages first"}, "once, in the local file");
  CheckLines(inside.shared.warnings, {}, "not in the shared one");

  // A rule past the shared file's own limit is reached when the local file takes a rule away; what is wrong with it is still said, once.
  std::string long_file;
  for (int i = 0; i < 201; ++i) long_file += "[rule.r" + std::to_string(i) + "]\nsite = \"s" + std::to_string(i) + ".com\"\npeek = true\n";
  const CombinedRules reached = CombineRuleFiles(ParseOrDie(long_file + "[rule.late]\nsite = \"z.com\"\n"), ParseOrDie("[rule.r0]\npeek = true\n"));
  CheckLines(reached.shared.warnings, {"rule late: needs an action: space, pin_to, peek, archive_after, keep_loaded or tag"},
             "the shared rule only the two together reach");
  CheckLines(reached.local.warnings, {"rule r0: needs a condition: site, contains, title, tagged or profile"}, "the local one's own, once");

  // Each action a rule never sets across the files is told, though the rule and the file are the same.
  const CombinedRules two = CombineRuleFiles(ParseOrDie("[rule.a]\nsite = \"a.com\"\npeek = true\nkeep_loaded = true\n"),
                                             ParseOrDie("[rule.b]\nsite = \"a.com\"\npeek = false\nkeep_loaded = false\n"));
  CheckLines(two.local.warnings, {"rule b never sets peek: rule a matches the same pages first", "rule b never sets keep_loaded: rule a matches the same pages first"},
             "both actions");

  // Two rules whose ids are cut to the same words are two problems.
  const std::string long_id(42, 'n');
  const CombinedRules alike = CombineRuleFiles(
      ParseOrDie("[rule." + long_id + "1]\nsite = \"a.com\"\n" + long_file + "[rule." + long_id + "2]\nsite = \"a.com\"\n"),
      ParseOrDie("[rule.r0]\npeek = true\n"));
  Check(alike.shared.warnings.size() == 2 && alike.shared.warnings[0] == alike.shared.warnings[1], "both rules are told of");

  // A shared rule's own problem, with a local file beside it, is said once.
  const CombinedRules mine = CombineRuleFiles(ParseOrDie("[rule.s]\nsite = \"a.com\"\n"), ParseOrDie("[rule.l]\nsite = \"b.com\"\npeek = true\n"));
  CheckLines(mine.shared.warnings, {"rule s: needs an action: space, pin_to, peek, archive_after, keep_loaded or tag"}, "once");
  // A conflict the local file would have alone, and does not have beside the shared one, is not said.
  const CombinedRules freed = CombineRuleFiles(
      ParseOrDie("[rule.m]\nsite = \"x.com\"\ntag = [\"+g\"]\norder = 2\n"),
      ParseOrDie("[rule.a]\ntagged = \"g\"\npeek = true\norder = 1\n[rule.b]\ntagged = \"g\"\npeek = false\norder = 3\n"));
  CheckLines(freed.local.warnings, {}, "the shared rule between them gives the tag");

  // A problem of the shared file's shape stays the shared file's, whatever the local ids.
  const CombinedRules shapes = CombineRuleFiles(ParseOrDie("[rlue]\n"), ParseOrDie("[rule.\"\"]\nsite = \"a.com\"\npeek = true\n"));
  CheckLines(shapes.shared.warnings, {"unknown key \"rlue\"; rules.toml has [rule.<id>] tables only"}, "said by the shared file");
  Check(shapes.local.warnings.size() == 1 && shapes.local.warnings[0].starts_with("rule "), "not by the local one, which has its own");

  // The limit is judged on both files together: the local file's rules are past it.
  std::string full;
  for (int i = 0; i < 200; ++i) full += "[rule.r" + std::to_string(i) + "]\nsite = \"s" + std::to_string(i) + ".com\"\npeek = true\n";
  const CombinedRules over = CombineRuleFiles(ParseOrDie(full), ParseOrDie("[rule.extra]\nsite = \"e.com\"\npeek = true\n"));
  Check(over.resolved.rules.size() == 200, "200 in effect");
  CheckLines(over.shared.warnings, {}, "not the shared file's");
  CheckLines(over.local.warnings, {"only the first 200 rules are used; the other 1 are ignored"}, "the local file's");

  // Wrong shapes and typos in the local file are its own, and leave the shared rules.
  const CombinedRules typo = CombineRuleFiles(shared, ParseOrDie("[rlue.x]\nsite = \"a.com\"\n"));
  CheckLines(typo.local.warnings, {"unknown key \"rlue\"; rules.toml has [rule.<id>] tables only"}, "a typo");
  Check(typo.resolved.rules.size() == 3, "the shared rules stay");
  const CombinedRules shape = CombineRuleFiles(shared, ParseOrDie("rule = 1\n"));
  CheckLines(shape.local.warnings, {"rule must be a table of rules, such as [rule.work]"}, "not a table");
  Check(shape.resolved.rules.size() == 3, "the shared rules stay");
  // Each file's warnings are cut at 20.
  std::string bad;
  for (int i = 0; i < 25; ++i) bad += "[rule.r" + std::to_string(10 + i) + "]\npeek = true\n";
  const CombinedRules capped = CombineRuleFiles(ParseOrDie(bad), ParseOrDie(bad));
  Check(capped.shared.warnings.size() == 20 && capped.shared.more_warnings == 5 && capped.local.warnings.size() == 20 && capped.local.more_warnings == 5,
        "20 for each file");
}

PinTarget Pin(const std::string& value) { return ParsePinTarget(*ParseOrDie("p = " + value).Find("p")); }

void CheckPin(const std::string& value, const std::string& space, const std::vector<std::string>& folder) {
  const PinTarget target = Pin(value);
  Check(target.ok() && target.space == space, value + ": space \"" + target.space + "\" " + target.problem);
  CheckLines(target.folder, folder, value);
}

void CheckPinRefused(const std::string& value, const std::string& problem) {
  const PinTarget target = Pin(value);
  CheckEq(target.problem, problem, value);
  Check(target.space.empty() && target.folder.empty(), value + ": nothing is kept");
}

void PinTargets() {
  g_section = "pin_to";
  CheckPin("\"Work\"", "Work", {});
  CheckPin("\"Work/Reviews\"", "Work", {"Reviews"});
  CheckPin("\" Work / Reviews / Mine \"", "Work", {"Reviews", "Mine"});
  CheckPin("\".\"", ".", {});
  CheckPin("\"./Reading\"", ".", {"Reading"});
  CheckPin("'Work/Input\\/Output'", "Work", {"Input/Output"});
  CheckPin("\"Work/Input\\\\/Output/x\"", "Work", {"Input/Output", "x"});
  CheckPin("'A\\/B'", "A/B", {});
  CheckPin("'Work/C:\\temp'", "Work", {"C:\\temp"});  // a backslash before anything else is part of the name
  CheckPin("'Work/end\\'", "Work", {"end\\"});
  CheckPin("{ space = \"Work\" }", "Work", {});
  CheckPin("{ space = \"Work\", folder = [] }", "Work", {});
  CheckPin("{ space = \" Work \", folder = [\"Reviews\", \"Mine\"] }", "Work", {"Reviews", "Mine"});
  CheckPin("{ space = \".\", folder = [\"In/Out\"] }", ".", {"In/Out"});
  CheckPin("{ folder = ['a\\/b'], space = \"Work\" }", "Work", {"a\\/b"});  // the table's names are as written
  Check(Pin("\"Work/Reviews\"") == Pin("{ space = \"Work\", folder = [\"Reviews\"] }"), "the two forms mean the same");

  const std::string empty_name = "pin_to has an empty name; write it as \"Space/Folder\"";
  const std::string shape = "pin_to must be text such as \"Work/Reviews\", or { space = \"Work\", folder = [\"Reviews\"] }";
  CheckPinRefused("\"\"", "pin_to is empty");
  CheckPinRefused("\"  \"", "pin_to is empty");
  CheckPinRefused("\"/Reviews\"", empty_name);
  CheckPinRefused("\"Work/\"", empty_name);
  CheckPinRefused("\"Work//x\"", empty_name);
  CheckPinRefused("{ space = \"\" }", empty_name);
  CheckPinRefused("{ space = \"Work\", folder = [\" \"] }", empty_name);
  CheckPinRefused("\"Work/" + std::string(769, 'a') + "\"", "pin_to has a name longer than 768 bytes");
  CheckPinRefused("true", shape);
  CheckPinRefused("[\"Work\"]", shape);
  CheckPinRefused("{ folder = [\"a\"] }", shape);
  CheckPinRefused("{ space = 1 }", shape);
  CheckPinRefused("{ space = \"Work\", folder = \"a\" }", shape);
  CheckPinRefused("{ space = \"Work\", folder = [1] }", shape);
  CheckPinRefused("{ space = \"Work\", folders = [\"a\"] }", "pin_to has an unknown key \"folders\"; use space and folder");
}

void Places() {
  g_section = "pin places";
  const std::vector<NamedSpace> spaces = {
      {"s1", "Home", {}},
      {"s2", "Work", {{"f1", "Reviews", ""}, {"f2", "Mine", "f1"}, {"f3", "Mine", ""}, {"f4", "In/Out", ""}, {"f5", "Reviews", ""}, {"f6", "Deep", "f5"}}},
      {"s3", "work", {{"f7", "Other", ""}}},
  };
  const auto find = [&](const std::string& value, const std::string& current = "s1") { return FindPinPlace(Pin(value), current, spaces); };
  const PinPlace top = find("\"Home\"", "s2");
  Check(top.ok && top.space_id == "s1" && top.folder_id.empty() && top.notes.empty() && top.problem.empty(), "the top of a Space");
  const PinPlace nested = find("\"WORK/reviews/mine\"");
  Check(nested.ok && nested.space_id == "s2" && nested.folder_id == "f2", "names match whatever the capitals, and a folder in a folder");
  CheckLines(nested.notes, {"this Profile has 2 Spaces named \"WORK\"; the first is used", "Work has 2 folders named \"reviews\"; the first is used"}, "the notes");
  Check(find("\"Work/Mine\"").folder_id == "f3", "a folder is looked for at its own level");
  Check(find("'Work/In\\/Out'").folder_id == "f4", "a name with a slash");
  const PinPlace current = find("\".\"", "s3");
  Check(current.ok && current.space_id == "s3" && current.folder_id.empty() && current.notes.empty(), "the tab's own Space, not the first of its name");
  Check(find("\"./Other\"", "s3").folder_id == "f7", "a folder of the tab's own Space");

  const PinPlace no_space = find("\"Play/x\"");
  Check(!no_space.ok && no_space.space_id.empty(), "no such Space");
  CheckEq(no_space.problem, "No Space named Play in this Profile", "the sentence");
  const PinPlace no_folder = find("\"Work/Nope\"");
  Check(!no_folder.ok && no_folder.space_id.empty() && no_folder.folder_id.empty() && no_folder.notes.empty(), "no such folder: nothing is used");
  CheckEq(no_folder.problem, "Work has no folder Nope", "the sentence");
  CheckEq(find("\"Work/Reviews/Deep\"").problem, "Work has no folder Reviews/Deep", "the first folder of the name is followed");
  CheckEq(find("\"Home/Reviews\"").problem, "Home has no folder Reviews", "another Space's folder is not found");
  CheckEq(find("\"./Reviews\"").problem, "Home has no folder Reviews", "the tab's Space is named");
  CheckEq(find("\".\"", "gone").problem, "This tab is in no Space of this Profile", "a tab whose Space is not known");
  CheckEq(FindPinPlace(Pin("\"\""), "s1", spaces).problem, "pin_to is empty", "a target that was not read");
}

void Matching() {
  g_section = "matching";  // the cases sidebar_policy_smoke has for LinkRouteMatches, on the parts it takes from an address
  Check(SiteMatches("github.com", "github.com") && SiteMatches("github.com", "gist.github.com") && SiteMatches("github.com", "gist.GITHUB.com"), "the site");
  Check(SiteMatches("github.com", "github.com.") && SiteMatches("github.com", "www.github.com."), "one trailing dot");
  Check(!SiteMatches("github.com", "notgithub.com") && !SiteMatches("github.com", "github.com.evil.test") && !SiteMatches("github.com", "com"), "not these");
  Check(!SiteMatches("", "a.com") && !SiteMatches("a.com", "") && !SiteMatches("com", ""), "nothing matches nothing");
  Check(!SiteMatches("www.com", "example.com"), "www.com is its own site");
  Check(!SiteMatches("8.8", "8.8.8.8") && !SiteMatches("0.2.1", "192.0.2.1"), "an address is not a subdomain");
  Check(SiteMatches("192.0.2.1", "192.0.2.1") && SiteMatches("[2001:db8::1]", "[2001:db8::1]") && !SiteMatches("[2001:db8::1]", "[2001:db8::2]"),
        "an address matches itself");
  Check(!SiteMatches("0x1", "a.0x1") && !SiteMatches("1", "a.1"), "a name that ends in a number is an address");
  Check(SiteMatches("example.com", "1.example.com") && SiteMatches("a.0xg", "b.a.0xg") && SiteMatches("x1", "a.x1"), "a number elsewhere is not");
  Check(ContainsMatches("jira", "example.atlassian.net/JIRA/browse/X-1") && !ContainsMatches("jira", "example.com/") && ContainsMatches("jira", "evil.example/?x=JIRA"),
        "contains");
  Check(ContainsMatches("caf\xC3\xA9", "example.com/caf\xC3\xA9"), "a decoded letter");
  Check(!ContainsMatches("", "example.com"), "no text matches nothing");
  // The host is Chromium's own: one dot is dropped here and no more, as LinkRouteMatches drops one.
  Check(SiteMatches("example.com", "example.com.") && SiteMatches("example.com", "www.example.com."), "one trailing dot");
  Check(!SiteMatches("example.com", "example.com..") && !SiteMatches("example.com", "www.example.com.."), "two trailing dots");
  const RulesResolved dotted = Resolve("[rule.a]\nsite = \"example.com\"\npeek = true\n");
  Check(EvaluateRules(dotted, Page("example.com.", "")).peek && !EvaluateRules(dotted, Page("example.com..", "")).peek, "and through a rule");
}

std::string Route(const std::string& site, const std::string& space) { return "[[route]]\nsite = \"" + site + "\"\nspace = \"" + space + "\"\n"; }

// `count` rules with the ids <prefix>0, <prefix>1, ...
std::string ManyRules(const std::string& prefix, int count) {
  std::string out;
  for (int i = 0; i < count; ++i) out += "[rule." + prefix + std::to_string(i) + "]\nsite = \"" + prefix + std::to_string(i) + ".com\"\npeek = true\n";
  return out;
}

// The browser's rule for a site and a `contains` text as far as these tests need it: it makes A to Z small and keeps every other letter.
std::optional<std::string> Browser(LinkMatch, std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return out;
}

LinksConversion Convert(const std::string& links, const std::string& rules, const std::string& local) { return LinksAsRules(links, rules, local, Browser); }

// Nothing is converted, and this is why.
void Kept(const std::string& links, const std::string& rules, const std::string& local, const std::string& why) {
  const LinksConversion out = Convert(links, rules, local);
  Check(!out.ok && out.rules_toml.empty(), "refused: " + why);
  CheckEq(out.problem.substr(0, why.size()), why, "why");
}

void Links() {
  g_section = "links.toml as rules";
  const std::string links =
      "[[route]]\nsite = \"GitHub.com\"\nspace = \"Work\"\nid = \"gh\"\n"
      "[[route]]\ncontains = \"Jira\"\nspace = \"My \\\"Own\\\" Space\"\nprofile = \"Personal\"\n";
  const std::string why =
      "# Moved from links.toml. A lower `order` comes first, and rules with the same `order` come in the file's order. Each of these has the largest `order`\n"
      "# there is, so every rule with a smaller one comes before them. Give one a smaller `order` to rank it higher.\n";
  const std::string last = "order = 9223372036854775807\n";
  const LinksConversion empty = Convert(links, "", "");
  Check(empty.ok && empty.problem.empty(), "into no rules.toml");
  CheckEq(empty.rules_toml,
          why + "[rule.link-1]\nsite = \"github.com\"\nspace = \"Work\"\n" + last + "\n" +
              "[rule.link-2]\ncontains = \"jira\"\nspace = \"My \\\"Own\\\" Space\"\nprofile = \"Personal\"\n" + last,
          "one rule for each route");
  const RulesResolved rules = Resolve(empty.rules_toml);
  CheckLines(rules.warnings, {}, "the text reads without a warning");
  CheckEq(Ids(rules), "link-1 link-2 ", "in the routes' order");
  CheckEq(EvaluateRules(rules, Page("gist.github.com", "")).space->value, "Work", "a site route");
  CheckEq(EvaluateRules(rules, Page("a.com", "a.com/JIRA/1")).space->value, "My \"Own\" Space", "a contains route");
  Check(!EvaluateRules(rules, Page("a.com", "a.com/JIRA/1", "", "Work")).space, "for one Profile");

  // A rule with a smaller `order` comes before the moved ones, wherever it is written; the person's text is kept as it was.
  const std::string mine = "# mine\n[rule.late]\nsite = \"github.com\"\nspace = \"Home\"\norder = 10\n[rule.quiet]\nsite = \"a.com\"\npeek = true\norder = 99";
  const LinksConversion after = Convert(links, mine, "");
  Check(after.ok && after.rules_toml.starts_with(mine + "\n\n" + why + "[rule.link-1]\n"), "added after what is there");
  CheckEq(By(EvaluateRules(Resolve(after.rules_toml), Page("github.com", "")).space), "late", "a rule there was still wins over the route");
  const std::string moved = Convert(links, "", "").rules_toml;
  const std::string later = "[rule.later]\nsite = \"github.com\"\nspace = \"Home\"\n";
  CheckEq(By(EvaluateRules(Resolve(moved + later), Page("github.com", "")).space), "later", "a rule written later wins, with no order");
  CheckEq(By(EvaluateRules(Resolve(moved + later + "order = 1000000\n"), Page("github.com", "")).space), "later", "and with a large one");
  CheckEq(By(EvaluateRules(Resolve(moved + later + "order = 9223372036854775807\n"), Page("github.com", "")).space), "link-1",
          "with the same order it comes after them, as the file has it");
  const std::string local = "[rule.here]\nsite = \"github.com\"\nspace = \"Home\"\norder = 20\n";
  const LinksConversion with_local = Convert(links, "", local);
  Check(with_local.ok, "with a local file");
  CheckEq(By(EvaluateRules(CombineRuleFiles(ParseOrDie(with_local.rules_toml), ParseOrDie(local)).resolved, Page("github.com", "")).space), "here",
          "a local rule comes before them");
  // At the largest order the files' order decides: a shared rule stays before the moved ones, a local one would fall behind them.
  const std::string top = "[rule.top]\nsite = \"github.com\"\nspace = \"Home\"\norder = 9223372036854775807\n";
  const LinksConversion shared_top = Convert(links, top, "");
  Check(shared_top.ok, "a shared rule with the largest order");
  CheckEq(By(EvaluateRules(Resolve(shared_top.rules_toml), Page("github.com", "")).space), "top", "stays first");
  const std::string behind = "local/rules.toml has a rule with space and the largest order there is; give it a smaller one";
  Kept(links, "", top, behind);
  Kept(links, top, "[rule.top]\nsite = \"b.com\"\nspace = \"Home\"\norder = 9223372036854775807\n", behind);
  // Only a rule that is used and sets a Space counts.
  Check(Convert(links, "", "[rule.p]\nsite = \"a.com\"\npeek = true\norder = 9223372036854775807\n").ok, "only a rule with space counts");
  const std::string ignored = "[rule.off]\nsite = \"x.com\"\nspace = false\norder = 9223372036854775807\n";
  Check(Convert(links, "", ignored).ok, "a rule that is ignored routes nothing");

  // A pattern is read with the browser's rule, which keeps a capital outside ASCII: the moved rule matches the addresses the route matched, and no others.
  // The addresses are what /caf%C3%89 and /caf%C3%A9 read as.
  for (const auto& [written, kept, matched, other] :
       {std::tuple<std::string, std::string, std::string, std::string>{"CAF\xC3\x89", "caf\xC3\x89", "caf\xC3\x89", "caf\xC3\xA9"},
        {"Caf\xC3\xA9", "caf\xC3\xA9", "caf\xC3\xA9", "caf\xC3\x89"}}) {
    const LinksConversion cafe = Convert("[[route]]\ncontains = \"" + written + "\"\nspace = \"Work\"\n", "", "");
    const RulesResolved moved_cafe = ResolveRules(ParseOrDie(cafe.rules_toml), Browser);
    Check(cafe.ok && moved_cafe.rules.size() == 1 && moved_cafe.rules[0].contains == kept, "the pattern the browser stores: " + kept);
    for (const std::string& address : {"a.com/" + matched, "a.com/CAF" + matched.substr(3)}) {
      Check(ContainsMatches(kept, address) && EvaluateRules(moved_cafe, Page("a.com", address)).space.has_value(), "matched: " + address);
    }
    for (const std::string& address : {"a.com/" + other, "a.com/CAF" + other.substr(3)}) {
      Check(!ContainsMatches(kept, address) && !EvaluateRules(moved_cafe, Page("a.com", address)).space.has_value(), "not matched: " + address);
    }
  }
  const LinksConversion unread = LinksAsRules(links, "", "", PatternNormalizer());
  Check(!unread.ok && unread.rules_toml.empty(), "nothing is converted without the browser's rule");
  CheckEq(unread.problem, "links.toml cannot be moved without the browser's rule for reading a pattern", "why");
  // The written rules are read back with the same rule: one that reads its own pattern another way is refused.
  const LinksConversion twice = LinksAsRules(links, "", "", [](LinkMatch, std::string_view text) -> std::optional<std::string> {
    return "x" + *Browser(LinkMatch::kContains, text);
  });
  CheckEq(twice.problem, "links.toml route 1 cannot be written as a rule that says the same", "read back with the browser's rule");

  // Two routes where only the second's Space is in the Profile: the second is used, as links.toml uses it.
  const LinksConversion both = Convert(Route("a.com", "Gone") + Route("a.com", "Home"), "", "");
  CheckEq(By(EvaluateRules(Resolve(both.rules_toml), Page("a.com", "")).space), "link-2", "the fallback stays");
  CheckLines(Resolve(both.rules_toml).warnings, {"rule link-2 sets space only when the Space Gone is missing: rule link-1 matches the same pages first"},
             "a repeated route is said");

  // A links.toml with no routes changes nothing, whatever the rules hold.
  for (const std::string& rules_text : {std::string("# mine\n"), std::string("[rule.a\n"), top}) {
    const LinksConversion none = Convert("# nothing yet\n", rules_text, top);
    Check(none.ok && none.rules_toml == rules_text, "no routes, nothing added");
  }

  // All or nothing.
  Kept("[[route]\n", "", "", "links.toml can't be read: line 1: ");
  Kept("[[route]]\nspace = \"Home\"\n" + Route("a.com", "Work"), "", "", "links.toml has a problem to fix first: route 1: needs site or contains");
  Kept(links, "[rule.a\n", "", "rules.toml can't be read: line 1: ");
  Kept(links, "", "x =\n", "local/rules.toml can't be read: line 1: ");
  Kept(links, "[rule.link-2]\nsite = \"a.com\"\npeek = true\n", "", "rules.toml already has rule.link-2");
  Kept(links, "", "[rule.link-1]\n", "local/rules.toml already has rule.link-1");
  Kept(links, "rule = 1\n", "", "rules.toml: rule must be a table of rules, such as [rule.work]");
  Kept(links, "", "rule = []\n", "local/rules.toml: rule must be a table of rules, such as [rule.work]");
  Kept(links, "rule = {}\n", "", "rules.toml cannot take the new rules: ");

  // The limit of rules, of the file alone and with local/.
  const std::string full = "rules.toml would hold more than 200 rules";
  Check(Convert(links, ManyRules("r", 198), "").ok, "198 and two routes");
  Kept(links, ManyRules("r", 199), "", full);
  Kept(links, ManyRules("r", 200), "", full);
  Kept(links, ManyRules("r", 201), "", full);
  Kept(links, ManyRules("r", 100), ManyRules("l", 99), full);
  // The file alone is over, though local/ takes enough of it away: another computer reads the file alone.
  Kept(links, ManyRules("r", 199), "[rule.r0]\nsite = \"a.com\"\n[rule.r1]\nsite = \"a.com\"\n", full);

  // A route that cannot read back as it is written refuses too: links.toml keeps an em space at an end of a name, and a rule drops it.
  const std::string em = "\xE2\x80\x83";
  const std::string first_route = Route("a.com", "Work");
  Kept(first_route + Route("b.com", "Home" + em), "", "", "links.toml route 2 cannot be written as a rule that says the same");
  Kept(first_route + "[[route]]\ncontains = \"q" + em + "\"\nspace = \"Home\"\n", "", "", "links.toml route 2 cannot be written as a rule that says the same");
  Kept(first_route + Route("b.com", "Home") + "profile = \"Personal" + em + "\"\n", "", "", "links.toml route 2 cannot be written as a rule that says the same");
}

void Wiring() {
  g_section = "the loader";
  Check(IsKnownFile("rules.toml") && IsWritableFormat("rules.toml") && HasExample("rules.toml"), "a known TOML file with an example");
  Check(OverlayKindKey("rules.toml") == "rule" && HasLocalOverlay("rules.toml"), "with a local/ file");
  // links.toml stays third: config-status.json's readers count on the first files.
  CheckEq(kKnownFiles[2], "links.toml", "the first files keep their places");
  LayerInput in;
  in.name = kRulesFileName;
  in.defaults_text = "# shipped\n";
  in.user.kind = UserRead::Kind::kContent;
  in.user.text = "[rule.a]\nsite = \"a.com\"\npeek = true\n";
  LayerOutput out = LoadLayer(in);
  Check(out.status.state == FileState::kOk && ResolveRules(out.merged).rules.size() == 1, "a good file loads");
  const Value last_good = *out.user_layer;
  in.user.text = "[rule.a\n";
  in.last_good_user = &last_good;
  out = LoadLayer(in);
  Check(out.status.state == FileState::kError && ResolveRules(out.merged).rules.size() == 1, "a broken file keeps the last rules that read cleanly");
}

void ShippedDefault(const std::string& path) {
  g_section = "shipped default";
  std::ifstream in(path, std::ios::binary);
  Check(static_cast<bool>(in), "the shipped default can be read: " + path);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const ParseResult parsed = Parse(text);
  Check(parsed.ok, "the shipped default parses");
  if (!parsed.ok) return;
  const RulesResolved r = ResolveRules(parsed.value);
  Check(r.rules.empty() && r.warnings.empty(), "it sets nothing and has no warnings");
  Check(parsed.value.size() == 0, "every line is a comment");
  Check(UserExample(kRulesFileName, text).rfind("# Your own rules.toml for Crescent Browser.", 0) == 0, "Copy example gives it the person's header");
  Check(text.find("does not act on a rule yet") != std::string::npos, "it says that the browser does not act on it");
  // Uncommented, what the file shows is good: from the first "# [rule." on, each "# " line is a line of the example.
  const size_t start = text.find("\n# [rule.");
  Check(start != std::string::npos, "it shows the [rule.<id>] form");
  if (start == std::string::npos) return;
  std::string example;
  for (size_t at = start + 1; at < text.size();) {
    const size_t end = text.find('\n', at);
    const std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
    at = end == std::string::npos ? text.size() : end + 1;
    example += (line.rfind("# ", 0) == 0 ? line.substr(2) : std::string()) + "\n";
  }
  const RulesResolved shown = Resolve(example);
  CheckLines(shown.warnings, {}, "the example reads without a warning");
  CheckEq(Ids(shown), "jira-links gh-prs figma docs-peek ", "its four rules, in their order");
  const RuleOutcome out = EvaluateRules(shown, Page("github.com", "github.com/o/r/pull/1", "An RFC"));
  Check(out.pin_to && out.pin_to->value.space == "Work" && out.tags == std::set<std::string>{"work"} && out.peek && !out.peek->value,
        "and does what it says");
}

}  // namespace

int main(int argc, char** argv) {
  Reading();
  Refusals();
  Order();
  FirstWins();
  Spaces();
  Conditions();
  Tags();
  Conflicts();
  TitleNotKnown();
  Limits();
  Local();
  PinTargets();
  Places();
  Matching();
  Links();
  Wiring();
  if (argc > 1) {
    ShippedDefault(argv[1]);
  } else {
    Check(false, "no path to the shipped default was given");
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
