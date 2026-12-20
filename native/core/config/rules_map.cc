// Copyright 2026 Crescent Authors. MIT License.
// rules.toml: see rules_map.h.
#include "native/core/config/rules_map.h"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "native/core/config/commands_map.h"  // ShownText, TrimTitleText
#include "native/core/config/loader.h"        // OverlayEntries

namespace crescent::config {

namespace {

constexpr char kRuleTable[] = "rule";
constexpr char kRuleKeys[] = "site, contains, title, tagged, profile, space, pin_to, peek, archive_after, keep_loaded, tag and order";

std::string Quoted(std::string_view text) { return "\"" + ShownText(text) + "\""; }

// One problem, before any cap. `id` is the key of the [rule.<id>] table it is about (empty: the file). `among` is a problem that depends on the other rules,
// which only the effective list can tell (CombineRuleFiles).
struct Problem {
  // What is wrong. A rule has at most one problem of each kind, so the id and the kind name one.
  enum class Kind {
    kFile,            // the file's shape, not one rule
    kRule,            // the rule is ignored
    kTitleNotKnown,
    // From here on a problem depends on the other rules.
    kLimit,
    kSpace,
    kPinTo,
    kPeek,
    kArchiveAfter,
    kKeepLoaded,
  };
  std::string id;  // the rule it is about, as the file writes it
  Kind kind;
  std::string text;
  bool among() const { return kind >= Kind::kLimit; }
};

std::string AsciiLower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return out;
}

// A text value, trimmed: false (with `problem` set) when it is not text, is empty or is longer than `max_bytes`.
bool ReadText(const Value& value, const char* key, size_t max_bytes, std::string* out, std::string* problem) {
  if (!value.IsString()) {
    *problem = std::string(key) + " must be text in quotes";
    return false;
  }
  const std::string_view trimmed = TrimTitleText(value.string_value());
  if (trimmed.empty()) {
    *problem = std::string(key) + " is empty";
    return false;
  }
  if (trimmed.size() > max_bytes) {
    *problem = std::string(key) + " is longer than " + std::to_string(max_bytes) + " bytes";
    return false;
  }
  *out = std::string(trimmed);
  return true;
}

bool ReadBool(const Value& value, const char* key, std::optional<bool>* out, std::string* problem) {
  if (!value.IsBool()) {
    *problem = std::string(key) + " must be true or false, without quotes";
    return false;
  }
  *out = value.bool_value();
  return true;
}

// `site`: one site, or a list of 1 to kMaxRuleSites.
bool ReadSites(const Value& value, const PatternNormalizer& normalizer, std::vector<std::string>* out, std::string* problem) {
  const bool list = value.IsArray();
  if (!list && !value.IsString()) {
    *problem = "site must be a website or a list of websites, in quotes";
    return false;
  }
  if (list && value.size() == 0) {
    *problem = "site is empty";
    return false;
  }
  if (list && value.size() > kMaxRuleSites) {
    *problem = "has " + std::to_string(value.size()) + " sites; at most " + std::to_string(kMaxRuleSites) + " are allowed";
    return false;
  }
  const size_t count = list ? value.size() : 1;
  for (size_t i = 0; i < count; ++i) {
    const Value& item = list ? value.item(i) : value;
    if (!item.IsString()) {
      *problem = "site must be a website or a list of websites, in quotes";
      return false;
    }
    const std::string_view raw = TrimTitleText(item.string_value());
    if (raw.empty()) {
      *problem = "site is empty";
      return false;
    }
    std::optional<std::string> site = normalizer(LinkMatch::kSite, raw);
    if (!site || site->empty() || site->size() > kMaxFileRoutePatternBytes) {
      *problem = Quoted(raw) + " isn't a site; write a domain such as github.com";
      return false;
    }
    if (std::find(out->begin(), out->end(), *site) == out->end()) out->push_back(std::move(*site));
  }
  return true;
}

bool ReadTags(const Value& value, std::vector<TagChange>* out, std::string* problem) {
  constexpr char kShape[] = "tag must be a list such as [\"+work\"]";
  if (!value.IsArray()) {
    *problem = kShape;
    return false;
  }
  if (value.size() == 0) {
    *problem = "tag is empty";
    return false;
  }
  for (size_t i = 0; i < value.size(); ++i) {
    if (!value.item(i).IsString()) {
      *problem = kShape;
      return false;
    }
    const std::string& text = value.item(i).string_value();
    const bool sign = !text.empty() && (text.front() == '+' || text.front() == '-');
    const std::string name = sign ? text.substr(1) : text;
    if (!IsTagName(name)) {
      *problem = Quoted(text) + " isn't a tag; write + or - and then lowercase letters, digits, - or _, starting with a letter or digit, at most " +
                 std::to_string(kMaxTagBytes) + " bytes";
      return false;
    }
    if (!sign) {
      *problem = "write +" + name + " to add the tag, or tagged = \"" + name + "\" to match it";
      return false;
    }
    out->push_back({text.front() == '+', name});
  }
  return true;
}

bool ReadArchive(const Value& value, std::optional<int>* out, std::string* problem) {
  if (value.IsString()) {
    const std::string& text = value.string_value();
    if (text == "never") *out = 0;
    if (text == "12h") *out = 12;
    if (text == "24h") *out = 24;
    if (text == "7d") *out = 168;
    if (text == "30d") *out = 720;
    if (out->has_value()) return true;
  }
  *problem = "archive_after must be \"never\", \"12h\", \"24h\", \"7d\" or \"30d\"";
  return false;
}

// The fields of one [rule.<id>] table; false with `problem` for the first thing wrong with it.
bool ReadRule(const Value& table, const PatternNormalizer& normalizer, Rule* rule, std::string* problem) {
  // An unknown key: the whole rule is ignored (a misspelled "sites" would otherwise leave a rule that matches more pages than was meant).
  for (size_t i = 0; i < table.size(); ++i) {
    const std::string& key = table.key(i);
    if (key != "site" && key != "contains" && key != "title" && key != "tagged" && key != "profile" && key != "space" && key != "pin_to" && key != "peek" &&
        key != "archive_after" && key != "keep_loaded" && key != "tag" && key != "order") {
      *problem = "unknown key " + Quoted(key) + "; use " + kRuleKeys;
      return false;
    }
  }
  if (const Value* value = table.Find("order")) {
    if (!value->IsInteger()) {
      *problem = "order must be a whole number";
      return false;
    }
    rule->order = value->integer_value();
  }
  if (const Value* value = table.Find("site"); value && !ReadSites(*value, normalizer, &rule->sites, problem)) return false;
  if (const Value* value = table.Find("contains")) {
    std::string text;
    if (!ReadText(*value, "contains", kMaxRuleContainsBytes, &text, problem)) return false;
    std::optional<std::string> pattern = normalizer(LinkMatch::kContains, text);
    if (!pattern || pattern->empty() || pattern->size() > kMaxRuleContainsBytes) {
      *problem = Quoted(text) + " can't be used as text to look for";
      return false;
    }
    rule->contains = std::move(*pattern);
  }
  if (const Value* value = table.Find("title")) {
    std::string text;
    if (!ReadText(*value, "title", kMaxRuleTitleBytes, &text, problem)) return false;
    rule->title = FoldText(text);
  }
  if (const Value* value = table.Find("tagged")) {
    if (!value->IsString() || !IsTagName(value->string_value())) {
      *problem = "tagged must be a tag's name, without + or -, such as \"work\"";
      return false;
    }
    rule->tagged = value->string_value();
  }
  if (const Value* value = table.Find("profile"); value && !ReadText(*value, "profile", kMaxFileNameBytes, &rule->profile, problem)) return false;
  if (const Value* value = table.Find("space")) {
    std::string name;
    if (!ReadText(*value, "space", kMaxFileNameBytes, &name, problem)) return false;
    rule->space = std::move(name);
  }
  if (const Value* value = table.Find("pin_to")) {
    PinTarget target = ParsePinTarget(*value);
    if (!target.ok()) {
      *problem = target.problem;
      return false;
    }
    rule->pin_to = std::move(target);
  }
  if (const Value* value = table.Find("peek"); value && !ReadBool(*value, "peek", &rule->peek, problem)) return false;
  if (const Value* value = table.Find("archive_after"); value && !ReadArchive(*value, &rule->archive_hours, problem)) return false;
  if (const Value* value = table.Find("keep_loaded"); value && !ReadBool(*value, "keep_loaded", &rule->keep_loaded, problem)) return false;
  if (const Value* value = table.Find("tag"); value && !ReadTags(*value, &rule->tags, problem)) return false;

  if (rule->sites.empty() && rule->contains.empty() && rule->title.empty() && rule->tagged.empty() && rule->profile.empty()) {
    *problem = "needs a condition: site, contains, title, tagged or profile";
    return false;
  }
  if (!rule->space && !rule->pin_to && !rule->peek && !rule->archive_hours && !rule->keep_loaded && rule->tags.empty()) {
    *problem = "needs an action: space, pin_to, peek, archive_after, keep_loaded or tag";
    return false;
  }
  return true;
}

bool SameConditions(const Rule& a, const Rule& b) {
  return std::is_permutation(a.sites.begin(), a.sites.end(), b.sites.begin(), b.sites.end()) && a.contains == b.contains && a.title == b.title &&
         a.tagged == b.tagged && FoldName(a.profile) == FoldName(b.profile);
}

bool SamePin(const PinTarget& a, const PinTarget& b) {
  return SameName(a.space, b.space) && std::equal(a.folder.begin(), a.folder.end(), b.folder.begin(), b.folder.end(),
                                                  [](const std::string& x, const std::string& y) { return SameName(x, y); });
}

// Whether every page `narrow` matches, `wide` matches too, as far as what they write tells. A `wide` with `tagged` is never taken to.
bool Covers(const Rule& wide, const Rule& narrow) {
  if (!wide.tagged.empty()) return false;
  const bool sites = wide.sites.empty() || (!narrow.sites.empty() && std::all_of(narrow.sites.begin(), narrow.sites.end(), [&](const std::string& host) {
    return std::any_of(wide.sites.begin(), wide.sites.end(), [&](const std::string& site) { return SiteMatches(site, host); });
  }));
  return sites && (wide.contains.empty() || narrow.contains.find(wide.contains) != std::string::npos) &&
         (wide.title.empty() || narrow.title.find(wide.title) != std::string::npos) && (wide.profile.empty() || SameName(wide.profile, narrow.profile));
}

// Whether no page matches both, because of their Profiles or their sites.
bool Apart(const Rule& a, const Rule& b) {
  if (!a.profile.empty() && !b.profile.empty() && !SameName(a.profile, b.profile)) return true;
  if (a.sites.empty() || b.sites.empty()) return false;
  return std::none_of(a.sites.begin(), a.sites.end(), [&](const std::string& x) {
    return std::any_of(b.sites.begin(), b.sites.end(), [&](const std::string& y) { return SiteMatches(x, y) || SiteMatches(y, x); });
  });
}

// What a rule does to each tag it names: true it adds it, false it removes it. Its last word counts, so a list that names a tag many times is read once.
using TagWords = std::map<std::string_view, bool>;

std::optional<bool> WordOn(const TagWords& words, std::string_view tag) {
  const auto found = words.find(tag);
  return found == words.end() ? std::nullopt : std::optional<bool>(found->second);
}

// The first rule that may find a tab's tags full: it and the rules before it add more than kMaxTabTags different tags. No rule from it on is sure to add a tag.
// rules.size() when there is none.
size_t FirstThatMayFindTagsFull(const std::vector<Rule>& rules) {
  std::set<std::string_view> added;
  for (size_t i = 0; i < rules.size(); ++i) {
    for (const TagChange& change : rules[i].tags) {
      if (change.add) added.insert(change.name);
    }
    if (added.size() > kMaxTabTags) return i;
  }
  return rules.size();
}

// `question` about two rules, by their places, asked once for each pair.
template <typename Question>
auto AskedOnce(size_t count, Question question) {
  return [count, question, known = std::vector<std::optional<bool>>(count * count)](size_t a, size_t b) mutable {
    std::optional<bool>& answer = known[a * count + b];
    if (!answer) answer = question(a, b);
    return *answer;
  };
}

// For each rule, the first rule after it that might give `tag` to a page it would match but for the tag, so that a later rule with its conditions may match pages
// it does not; rules.size() where there is none. A rule does not count only when that is certain: it does not add the tag, it needs the tag itself, no page matches
// both, or all its pages have the tag already when the earlier rule is read, from a rule that covers them, that the limit of tags cannot stop (one before
// `sure_before`), with nothing that may have taken it away.
template <typename ApartAt, typename CoversAt>
std::vector<size_t> FirstAnew(const std::vector<Rule>& rules, const std::vector<TagWords>& words, size_t sure_before, std::string_view tag, ApartAt& apart,
                              CoversAt& covers) {
  const size_t count = rules.size();
  std::vector<std::optional<bool>> word;
  word.reserve(count);
  for (const TagWords& rule_words : words) word.push_back(WordOn(rule_words, tag));
  std::vector<size_t> first(count, count);
  for (size_t anew = 0; anew < count; ++anew) {
    if (word[anew] != std::optional<bool>(true) || rules[anew].tagged == tag) continue;
    // Whether every page of `anew` is sure to have the tag by now.
    bool had = false;
    for (size_t i = 0; i < anew; ++i) {
      if (!had && first[i] == count && !apart(i, anew)) first[i] = anew;
      if (word[i] == std::optional<bool>(false) && !apart(i, anew)) had = false;
      if (word[i] == std::optional<bool>(true) && i < sure_before && covers(i, anew)) had = true;
    }
  }
  return first;
}

// Says which actions of the rules, in the order they are evaluated, an earlier rule with the same conditions decides differently. `tags` are not first-wins. It
// says nothing where it cannot be sure: a later rule with `tagged` is left alone when a rule between the two may give the tag anew.
void FindConflicts(const std::vector<Rule>& rules, std::vector<Problem>* problems) {
  // What `tagged` needs, each worked out once: a file may name one tag many thousands of times.
  std::vector<TagWords> words(rules.size());
  for (size_t i = 0; i < rules.size(); ++i) {
    for (const TagChange& change : rules[i].tags) words[i][change.name] = change.add;
  }
  const size_t sure_before = FirstThatMayFindTagsFull(rules);
  auto apart = AskedOnce(rules.size(), [&rules](size_t a, size_t b) { return Apart(rules[a], rules[b]); });
  auto covers = AskedOnce(rules.size(), [&rules](size_t wide, size_t narrow) { return Covers(rules[wide], rules[narrow]); });
  std::map<std::string_view, std::vector<size_t>> first_anew;
  for (size_t later = 1; later < rules.size(); ++later) {
    const Rule& b = rules[later];
    const auto check = [&](Problem::Kind kind, auto&& sets, auto&& same, auto&& sentence) {
      if (!sets(b)) return;
      for (size_t earlier = 0; earlier < later; ++earlier) {
        const Rule& a = rules[earlier];
        if (!sets(a) || !SameConditions(a, b)) continue;
        if (!b.tagged.empty()) {
          auto found = first_anew.find(b.tagged);
          if (found == first_anew.end()) found = first_anew.emplace(b.tagged, FirstAnew(rules, words, sure_before, b.tagged, apart, covers)).first;
          if (found->second[earlier] < later) continue;  // a rule between the two may give the tag anew
        }
        if (!same(a, b)) problems->push_back({b.id, kind, sentence(a)});
        return;
      }
    };
    const auto never = [&](const char* action) {
      return [&b, action](const Rule& a) { return "rule " + b.id + " never sets " + action + ": rule " + a.id + " matches the same pages first"; };
    };
    // A rule whose Space the Profile lacks is passed over, so for `space` the later rule is used where the earlier one's is missing.
    check(Problem::Kind::kSpace, [](const Rule& r) { return r.space.has_value(); }, [](const Rule& a, const Rule& c) { return SameName(*a.space, *c.space); },
          [&](const Rule& a) {
            return "rule " + b.id + " sets space only when the Space " + ShownText(*a.space) + " is missing: rule " + a.id + " matches the same pages first";
          });
    check(Problem::Kind::kPinTo, [](const Rule& r) { return r.pin_to.has_value(); }, [](const Rule& a, const Rule& c) { return SamePin(*a.pin_to, *c.pin_to); },
          never("pin_to"));
    check(Problem::Kind::kPeek, [](const Rule& r) { return r.peek.has_value(); }, [](const Rule& a, const Rule& c) { return a.peek == c.peek; }, never("peek"));
    check(Problem::Kind::kArchiveAfter, [](const Rule& r) { return r.archive_hours.has_value(); },
          [](const Rule& a, const Rule& c) { return a.archive_hours == c.archive_hours; }, never("archive_after"));
    check(Problem::Kind::kKeepLoaded, [](const Rule& r) { return r.keep_loaded.has_value(); },
          [](const Rule& a, const Rule& c) { return a.keep_loaded == c.keep_loaded; }, never("keep_loaded"));
  }
}

struct Read {
  std::vector<Rule> rules;
  std::vector<Problem> problems;
};

Read ReadRules(const Value& merged, const PatternNormalizer& normalizer) {
  Read out;
  const auto file_problem = [&](std::string text) { out.problems.push_back({std::string(), Problem::Kind::kFile, std::move(text)}); };
  if (!merged.IsTable()) return out;
  for (size_t i = 0; i < merged.size(); ++i) {
    if (merged.key(i) != kRuleTable) file_problem("unknown key " + Quoted(merged.key(i)) + "; rules.toml has [rule.<id>] tables only");
  }
  const Value* tables = merged.Find(kRuleTable);
  if (!tables) return out;
  if (!tables->IsTable()) {
    file_problem("rule must be a table of rules, such as [rule.work]");
    return out;
  }
  const PatternNormalizer normalize = [&](LinkMatch match, std::string_view text) -> std::optional<std::string> {
    if (normalizer) return normalizer(match, text);
    if (match == LinkMatch::kContains) return AsciiLower(text);
    std::string site = FoldName(text);
    if (site.find_first_of(" \t\r\n") != std::string::npos) return std::nullopt;
    return site;
  };
  for (size_t i = 0; i < tables->size(); ++i) {
    const std::string& id = tables->key(i);
    const std::string where = "rule " + ShownText(id) + ": ";
    const auto warn = [&](const std::string& text, Problem::Kind kind = Problem::Kind::kRule) { out.problems.push_back({id, kind, where + text}); };
    const Value& table = tables->item(i);
    if (!IsEntryId(id)) {
      warn("an id has a-z, 0-9, _ and - only, starts with a letter or a digit, and is at most " + std::to_string(kMaxEntryIdBytes) + " bytes");
      continue;
    }
    if (!table.IsTable()) {
      warn("must be a table, such as [rule." + id + "]");
      continue;
    }
    Rule rule;
    rule.id = id;
    std::string problem;
    if (!ReadRule(table, normalize, &rule, &problem)) {
      warn(problem);
      continue;
    }
    if (out.rules.size() >= kMaxRules) {
      out.problems.push_back({id, Problem::Kind::kLimit,
                              "only the first " + std::to_string(kMaxRules) + " rules are used; the other " + std::to_string(tables->size() - i) +
                                  " are ignored"});
      break;
    }
    if ((!rule.title.empty() || !rule.tagged.empty()) && rule.space && !rule.pin_to && !rule.peek && !rule.archive_hours && !rule.keep_loaded &&
        rule.tags.empty()) {
      warn("the title is not known when a link arrives", Problem::Kind::kTitleNotKnown);
    }
    out.rules.push_back(std::move(rule));
  }
  std::stable_sort(out.rules.begin(), out.rules.end(), [](const Rule& a, const Rule& b) { return a.order < b.order; });
  FindConflicts(out.rules, &out.problems);
  return out;
}

RuleFileWarnings Said(const std::vector<Problem>& problems) {
  RuleFileWarnings said;
  for (const Problem& problem : problems) {
    if (said.warnings.size() < kMaxRulesWarnings) {
      said.warnings.push_back(problem.text);
    } else {
      ++said.more_warnings;
    }
  }
  return said;
}

RulesResolved Resolved(Read read) {
  RuleFileWarnings said = Said(read.problems);
  return {std::move(read.rules), std::move(said.warnings), said.more_warnings};
}

// One name of a `pin_to`: trimmed, not empty, at most kMaxFileNameBytes.
bool KeepName(std::string_view text, std::string* out, std::string* problem) {
  const std::string_view trimmed = TrimTitleText(text);
  if (trimmed.empty()) {
    *problem = "pin_to has an empty name; write it as \"Space/Folder\"";
    return false;
  }
  if (trimmed.size() > kMaxFileNameBytes) {
    *problem = "pin_to has a name longer than " + std::to_string(kMaxFileNameBytes) + " bytes";
    return false;
  }
  *out = std::string(trimmed);
  return true;
}

// The names of a folder path as `pin_to` writes them: a "/" inside a name is "\/".
std::string WrittenPath(const std::vector<std::string>& names, size_t count) {
  std::string path;
  for (size_t i = 0; i < count; ++i) {
    if (i != 0) path += '/';
    for (const char c : names[i]) {
      if (c == '/') path += '\\';
      path += c;
    }
  }
  return path;
}

}  // namespace

PinTarget ParsePinTarget(const Value& value) {
  constexpr char kShape[] = "pin_to must be text such as \"Work/Reviews\", or { space = \"Work\", folder = [\"Reviews\"] }";
  PinTarget target;
  const auto refuse = [](std::string problem) {
    PinTarget refused;
    refused.problem = std::move(problem);
    return refused;
  };
  std::vector<std::string> parts;
  if (value.IsString()) {
    const std::string& text = value.string_value();
    if (TrimTitleText(text).empty()) return refuse("pin_to is empty");
    std::string part;
    for (size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '/') {
        part += '/';
        ++i;
      } else if (text[i] == '/') {
        parts.push_back(std::move(part));
        part.clear();
      } else {
        part += text[i];
      }
    }
    parts.push_back(std::move(part));
  } else if (value.IsTable()) {
    for (size_t i = 0; i < value.size(); ++i) {
      if (value.key(i) != "space" && value.key(i) != "folder") return refuse("pin_to has an unknown key " + Quoted(value.key(i)) + "; use space and folder");
    }
    const Value* space = value.Find("space");
    if (!space || !space->IsString()) return refuse(kShape);
    parts.push_back(space->string_value());
    if (const Value* folder = value.Find("folder")) {
      if (!folder->IsArray()) return refuse(kShape);
      for (size_t i = 0; i < folder->size(); ++i) {
        if (!folder->item(i).IsString()) return refuse(kShape);
        parts.push_back(folder->item(i).string_value());
      }
    }
  } else {
    return refuse(kShape);
  }
  std::string problem;
  for (size_t i = 0; i < parts.size(); ++i) {
    std::string name;
    if (!KeepName(parts[i], &name, &problem)) return refuse(problem);
    if (i == 0) {
      target.space = std::move(name);
    } else {
      target.folder.push_back(std::move(name));
    }
  }
  return target;
}

RulesResolved ResolveRules(const Value& merged, const PatternNormalizer& normalizer) { return Resolved(ReadRules(merged, normalizer)); }

CombinedRules CombineRuleFiles(const Value& shared, const Value& local, const PatternNormalizer& normalizer) {
  const Read effective = ReadRules(OverlayEntries(shared, local, kRuleTable).merged, normalizer);
  const Value* local_tables = local.IsTable() ? local.Find(kRuleTable) : nullptr;
  std::vector<Problem> shared_problems;
  std::vector<Problem> local_problems;
  // One rule's problem is told once, by the rule's own id and what is wrong: two rules can have the same words, where a long id is cut.
  std::set<std::pair<std::string, Problem::Kind>> shared_said;
  std::set<std::pair<std::string, Problem::Kind>> local_said;
  for (Problem& problem : ReadRules(shared, normalizer).problems) {
    if (problem.among()) continue;
    shared_said.emplace(problem.id, problem.kind);
    shared_problems.push_back(std::move(problem));
  }
  for (Problem& problem : ReadRules(local, normalizer).problems) {
    if (problem.among()) continue;
    local_said.emplace(problem.id, problem.kind);
    local_problems.push_back(std::move(problem));
  }
  // What the two together say of a rule goes to the file that holds it, once. A file read alone stops at its own 200th rule, so a rule's own problem can be one
  // only the two together reach.
  for (const Problem& problem : effective.problems) {
    if (problem.kind == Problem::Kind::kFile) continue;
    const bool in_local = local_tables && local_tables->IsTable() && local_tables->Find(problem.id);
    if (!(in_local ? local_said : shared_said).emplace(problem.id, problem.kind).second) continue;
    (in_local ? local_problems : shared_problems).push_back(problem);
  }
  CombinedRules combined;
  combined.shared = Said(shared_problems);
  combined.local = Said(local_problems);
  combined.resolved = Resolved(effective);
  return combined;
}

RuleOutcome EvaluateRules(const RulesResolved& rules, const RuleSubject& subject) {
  RuleOutcome out;
  const std::string title = FoldText(subject.title);
  for (const Rule& rule : rules.rules) {
    if (!rule.sites.empty() &&
        std::none_of(rule.sites.begin(), rule.sites.end(), [&](const std::string& site) { return SiteMatches(site, subject.host); })) {
      continue;
    }
    if (!rule.contains.empty() && !ContainsMatches(rule.contains, subject.address)) continue;
    if (!rule.title.empty() && title.find(rule.title) == std::string::npos) continue;
    if (!rule.tagged.empty() && !out.tags.contains(rule.tagged)) continue;
    if (!rule.profile.empty() && !SameName(rule.profile, subject.profile)) continue;

    // As links.toml does: a Space the Profile does not have is passed over, and a later rule can name another. The name is literal: "." is a name here.
    if (rule.space && !out.space &&
        std::any_of(subject.spaces.begin(), subject.spaces.end(), [&](const std::string& name) { return SameName(*rule.space, name); })) {
      out.space = {*rule.space, rule.id};
    }
    if (rule.pin_to && !out.pin_to) out.pin_to = {*rule.pin_to, rule.id};
    if (rule.peek && !out.peek) out.peek = {*rule.peek, rule.id};
    if (rule.keep_loaded && !out.keep_loaded) out.keep_loaded = {*rule.keep_loaded, rule.id};
    if (rule.archive_hours && !out.archive_hours) out.archive_hours = {*rule.archive_hours, rule.id};
    for (const TagChange& change : rule.tags) {
      if (!change.add) {
        out.tags.erase(change.name);
      } else if (out.tags.size() < kMaxTabTags) {
        out.tags.insert(change.name);
      }
    }
  }
  return out;
}

PinPlace FindPinPlace(const PinTarget& target, std::string_view current_space_id, const std::vector<NamedSpace>& spaces) {
  PinPlace out;
  if (!target.ok()) {
    out.problem = target.problem;
    return out;
  }
  const NamedSpace* space = nullptr;
  size_t same_name = 0;
  const bool current = target.space == PinTarget::kCurrentSpace;
  for (const NamedSpace& candidate : spaces) {
    if (current ? candidate.id != current_space_id : !SameName(target.space, candidate.name)) continue;
    if (!space) space = &candidate;
    ++same_name;
  }
  if (!space) {
    out.problem = current ? std::string("This tab is in no Space of this Profile")
                          : "No Space named " + ShownText(target.space) + " in this Profile";
    return out;
  }
  if (same_name > 1) out.notes.push_back("this Profile has " + std::to_string(same_name) + " Spaces named " + Quoted(target.space) + "; the first is used");
  std::string parent;
  for (size_t depth = 0; depth < target.folder.size(); ++depth) {
    const NamedFolder* folder = nullptr;
    size_t count = 0;
    for (const NamedFolder& candidate : space->folders) {
      if (candidate.parent != parent || !SameName(target.folder[depth], candidate.name)) continue;
      if (!folder) folder = &candidate;
      ++count;
    }
    if (!folder) {
      out.problem = ShownText(space->name) + " has no folder " + ShownText(WrittenPath(target.folder, depth + 1));
      out.notes.clear();
      return out;
    }
    if (count > 1) {
      out.notes.push_back(ShownText(space->name) + " has " + std::to_string(count) + " folders named " + Quoted(target.folder[depth]) + "; the first is used");
    }
    parent = folder->id;
  }
  out.ok = true;
  out.space_id = space->id;
  out.folder_id = std::move(parent);
  return out;
}

LinksConversion LinksAsRules(std::string_view links_toml, std::string_view rules_toml, std::string_view local_rules_toml, const PatternNormalizer& normalizer) {
  LinksConversion out;
  const auto refuse = [&](std::string why) {
    out.problem = std::move(why);
    return out;
  };
  // Without the browser's rule a pattern would be read another way, and a moved route could match other addresses.
  if (!normalizer) return refuse("links.toml cannot be moved without the browser's rule for reading a pattern");
  const ParseResult old = Parse(links_toml);
  if (!old.ok) return refuse("links.toml can't be read: line " + std::to_string(old.error.line) + ": " + old.error.message);
  const LinksResolved links = ResolveLinks(old.value, normalizer);
  // A route that links.toml reports is not among `routes`: it would be lost without a word.
  if (!links.warnings.empty()) return refuse("links.toml has a problem to fix first: " + links.warnings.front());
  if (links.routes.empty()) {
    out.ok = true;
    out.rules_toml = std::string(rules_toml);
    return out;
  }
  const ParseResult shared = Parse(rules_toml);
  if (!shared.ok) return refuse("rules.toml can't be read: line " + std::to_string(shared.error.line) + ": " + shared.error.message);
  const ParseResult local = Parse(local_rules_toml);
  if (!local.ok) return refuse("local/rules.toml can't be read: line " + std::to_string(local.error.line) + ": " + local.error.message);

  // Every route is a rule by the id link-<n>, so none may be taken.
  std::set<std::string> ids;
  for (const FileRoute& route : links.routes) ids.insert("link-" + std::to_string(route.number));
  for (const auto& [file, value] : {std::pair<const char*, const Value*>{"rules.toml", &shared.value}, {"local/rules.toml", &local.value}}) {
    const Value* tables = value->Find(kRuleTable);
    if (!tables) continue;
    if (!tables->IsTable()) return refuse(std::string(file) + ": rule must be a table of rules, such as [rule.work]");
    for (const std::string& id : ids) {
      if (tables->Find(id)) return refuse(std::string(file) + " already has rule." + id);
    }
  }
  // The new rules get the largest `order`: a lower one comes first, and equal ones follow the files' order, the shared file before local/.
  constexpr int64_t kLast = std::numeric_limits<int64_t>::max();
  std::string text(rules_toml);
  if (!text.empty() && text.back() != '\n') text += "\n";
  if (!text.empty()) text += "\n";
  text +=
      "# Moved from links.toml. A lower `order` comes first, and rules with the same `order` come in the file's order. Each of these has the largest `order`\n"
      "# there is, so every rule with a smaller one comes before them. Give one a smaller `order` to rank it higher.\n";
  bool first = true;
  const auto line = [&](const char* key, const std::string& value) {
    std::string quoted;
    // Text that was read from a TOML file is always valid UTF-8, which is all Serialize refuses a string for.
    if (Serialize(Value::MakeString(value), &quoted)) text += std::string(key) + " = " + quoted + "\n";
  };
  for (const FileRoute& route : links.routes) {
    if (!first) text += "\n";
    first = false;
    text += "[rule.link-" + std::to_string(route.number) + "]\n";
    line(route.match == LinkMatch::kSite ? "site" : "contains", route.pattern);
    line("space", route.space);
    if (!route.profile.empty()) line("profile", route.profile);
    text += "order = " + std::to_string(kLast) + "\n";
  }

  // Read back what would be written, the file alone (as another computer reads it) and with local/: no rule is left out for the limit, every route is there and
  // says the same, and no rule with `space` falls behind them. Nothing else can change what is in use: the ids are new, and the new rules add no tag.
  const ParseResult written = Parse(text);
  if (!written.ok) return refuse("rules.toml cannot take the new rules: " + written.error.message);
  const Value none;
  for (const Value* other : {&none, &local.value}) {
    const Read after = ReadRules(OverlayEntries(written.value, *other, kRuleTable).merged, normalizer);
    std::map<std::string_view, const Rule*> used;
    bool moved = false;
    for (const Rule& rule : after.rules) {
      used.emplace(rule.id, &rule);
      if (ids.contains(rule.id)) {
        moved = true;
      } else if (moved && rule.space) {
        // Only a local/ rule with the largest `order` can be here. It routes links today, and links.toml's would come before it.
        return refuse("local/rules.toml has a rule with space and the largest order there is; give it a smaller one");
      }
    }
    const bool full = std::any_of(after.problems.begin(), after.problems.end(), [](const Problem& p) { return p.kind == Problem::Kind::kLimit; });
    if (full) return refuse("rules.toml would hold more than " + std::to_string(kMaxRules) + " rules");
    for (const FileRoute& route : links.routes) {
      const auto found = used.find("link-" + std::to_string(route.number));
      const Rule* rule = found == used.end() ? nullptr : found->second;
      // A rule holds `contains` as links.toml normalized the route.
      const bool same_pattern = rule && (route.match == LinkMatch::kSite ? rule->sites == std::vector<std::string>{route.pattern}
                                                                         : rule->contains == route.pattern);
      if (!same_pattern || rule->space != std::optional<std::string>(route.space) || rule->profile != route.profile) {
        return refuse("links.toml route " + std::to_string(route.number) + " cannot be written as a rule that says the same");
      }
    }
  }
  out.ok = true;
  out.rules_toml = std::move(text);
  return out;
}

}  // namespace crescent::config
