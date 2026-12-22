// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_plan.h"

#include <algorithm>
#include <cstdint>
#include <utility>

#include <native/core/config/migrations.h>

namespace crescent {

SuperBoostStatus::SuperBoostStatus() = default;
SuperBoostStatus::SuperBoostStatus(const SuperBoostStatus&) = default;
SuperBoostStatus& SuperBoostStatus::operator=(const SuperBoostStatus&) = default;
SuperBoostStatus::SuperBoostStatus(SuperBoostStatus&&) = default;
SuperBoostStatus& SuperBoostStatus::operator=(SuperBoostStatus&&) = default;
SuperBoostStatus::~SuperBoostStatus() = default;

SuperBoostCss::SuperBoostCss() = default;
SuperBoostCss::SuperBoostCss(const SuperBoostCss&) = default;
SuperBoostCss& SuperBoostCss::operator=(const SuperBoostCss&) = default;
SuperBoostCss::SuperBoostCss(SuperBoostCss&&) = default;
SuperBoostCss& SuperBoostCss::operator=(SuperBoostCss&&) = default;
SuperBoostCss::~SuperBoostCss() = default;

SuperBoostEntry::SuperBoostEntry() = default;
SuperBoostEntry::SuperBoostEntry(const SuperBoostEntry&) = default;
SuperBoostEntry& SuperBoostEntry::operator=(const SuperBoostEntry&) = default;
SuperBoostEntry::SuperBoostEntry(SuperBoostEntry&&) = default;
SuperBoostEntry& SuperBoostEntry::operator=(SuperBoostEntry&&) = default;
SuperBoostEntry::~SuperBoostEntry() = default;

SuperBoostSnapshot::SuperBoostSnapshot() = default;
SuperBoostSnapshot::SuperBoostSnapshot(const SuperBoostSnapshot&) = default;
SuperBoostSnapshot& SuperBoostSnapshot::operator=(const SuperBoostSnapshot&) = default;
SuperBoostSnapshot::SuperBoostSnapshot(SuperBoostSnapshot&&) = default;
SuperBoostSnapshot& SuperBoostSnapshot::operator=(SuperBoostSnapshot&&) = default;
SuperBoostSnapshot::~SuperBoostSnapshot() = default;

SuperBoostFiles::SuperBoostFiles() = default;
SuperBoostFiles::SuperBoostFiles(const SuperBoostFiles&) = default;
SuperBoostFiles& SuperBoostFiles::operator=(const SuperBoostFiles&) = default;
SuperBoostFiles::~SuperBoostFiles() = default;

SuperBoostRegistration::SuperBoostRegistration() = default;
SuperBoostRegistration::SuperBoostRegistration(const SuperBoostRegistration&) = default;
SuperBoostRegistration& SuperBoostRegistration::operator=(const SuperBoostRegistration&) = default;
SuperBoostRegistration::SuperBoostRegistration(SuperBoostRegistration&&) = default;
SuperBoostRegistration& SuperBoostRegistration::operator=(SuperBoostRegistration&&) = default;
SuperBoostRegistration::~SuperBoostRegistration() = default;

SuperBoostUserScript::SuperBoostUserScript() = default;
SuperBoostUserScript::SuperBoostUserScript(const SuperBoostUserScript&) = default;
SuperBoostUserScript& SuperBoostUserScript::operator=(const SuperBoostUserScript&) = default;
SuperBoostUserScript::~SuperBoostUserScript() = default;

SuperBoostRegisteredSet::SuperBoostRegisteredSet() = default;
SuperBoostRegisteredSet::SuperBoostRegisteredSet(const SuperBoostRegisteredSet&) = default;
SuperBoostRegisteredSet& SuperBoostRegisteredSet::operator=(const SuperBoostRegisteredSet&) = default;
SuperBoostRegisteredSet::~SuperBoostRegisteredSet() = default;

SuperBoostTabState::SuperBoostTabState() = default;
SuperBoostTabState::SuperBoostTabState(const SuperBoostTabState&) = default;
SuperBoostTabState& SuperBoostTabState::operator=(const SuperBoostTabState&) = default;
SuperBoostTabState::~SuperBoostTabState() = default;

SuperBoostCssOp::SuperBoostCssOp() = default;
SuperBoostCssOp::SuperBoostCssOp(const SuperBoostCssOp&) = default;
SuperBoostCssOp& SuperBoostCssOp::operator=(const SuperBoostCssOp&) = default;
SuperBoostCssOp::SuperBoostCssOp(SuperBoostCssOp&&) = default;
SuperBoostCssOp& SuperBoostCssOp::operator=(SuperBoostCssOp&&) = default;
SuperBoostCssOp::~SuperBoostCssOp() = default;

SuperBoostTabPlan::SuperBoostTabPlan() = default;
SuperBoostTabPlan::SuperBoostTabPlan(const SuperBoostTabPlan&) = default;
SuperBoostTabPlan& SuperBoostTabPlan::operator=(const SuperBoostTabPlan&) = default;
SuperBoostTabPlan::~SuperBoostTabPlan() = default;

const SuperBoostEntry* SuperBoostSnapshot::Find(std::string_view id) const {
  for (const SuperBoostEntry& entry : boosts) {
    if (entry.file.id == id) return &entry;
  }
  return nullptr;
}

std::string SuperBoostContentHash(std::string_view text) {
  // FNV-1a, 64 bits. It names a version of a stylesheet; nothing depends on it being hard to find another text with the same value.
  uint64_t hash = 14695981039346656037ull;
  for (const char c : text) {
    hash ^= static_cast<uint8_t>(c);
    hash *= 1099511628211ull;
  }
  constexpr std::string_view kDigits = "0123456789abcdef";
  std::string out(16, '0');
  for (size_t i = 0; i < out.size(); ++i) {
    out[out.size() - 1 - i] = kDigits[static_cast<size_t>(hash & 0xf)];
    hash >>= 4;
  }
  return out;
}

namespace {

bool OnlyWhitespace(std::string_view text) {
  return std::ranges::all_of(text, [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; });
}

void AddCss(SuperBoostEntry* entry, std::string_view part, const std::string& css) {
  if (OnlyWhitespace(css)) return;
  SuperBoostCss one;
  one.part = std::string(part);
  one.css = css;
  one.url = std::string(kSuperBoostCssUrlBase) + entry->file.id + "/" + std::string(part) + "-" + SuperBoostContentHash(css) + ".css";
  entry->css.push_back(std::move(one));
}

// The script of an entry is what this read found, never an earlier one: what runs is what is on disk and was approved.
void SetScript(const SuperBoostFiles& files, SuperBoostEntry* entry) {
  entry->has_script = files.script.has_value() || !files.script_problem.empty();
  entry->script.clear();
  entry->script_hash.clear();
  entry->script_problem = files.script_problem;
  // Not a hash of any bytes: it differs from every approved one.
  if (files.script_too_large) entry->script_hash = "too-large";
  if (!files.script || !entry->script_problem.empty()) return;
  entry->script_hash = config::Sha256Hex(*files.script);
  entry->script_problem = config::BoostScriptProblem(*files.script);
  if (entry->script_problem.empty()) entry->script = *files.script;
}

// The entry of a boost whose files did not read cleanly: the last good one with a status that says why, or none loaded.
SuperBoostEntry Unclean(const SuperBoostFiles& files, const SuperBoostEntry* before, const std::string& reason) {
  if (before && before->file.ok) {
    SuperBoostEntry kept = *before;
    kept.status.state = SuperBoostState::kKept;
    kept.status.message = "Using the last version that read cleanly: " + reason + ".";
    SetScript(files, &kept);
    return kept;
  }
  SuperBoostEntry entry;
  entry.file.id = files.id;
  entry.file.name = files.id;
  entry.status.id = files.id;
  entry.status.name = files.id;
  entry.status.state = SuperBoostState::kNotLoaded;
  entry.status.message = "Not loaded: " + reason + ".";
  SetScript(files, &entry);
  return entry;
}

SuperBoostEntry ReadEntry(const SuperBoostFiles& files, config::Os os, config::BoostSuffixCheck is_public_suffix, const SuperBoostEntry* before) {
  if (!files.problem.empty()) return Unclean(files, before, files.problem);

  std::optional<std::string_view> toml;
  if (files.toml) toml = std::string_view(*files.toml);
  config::BoostFile file = config::ReadBoostFile(files.id, toml, os, is_public_suffix);
  if (!file.ok) return Unclean(files, before, "boost.toml: " + file.error);

  // Each stylesheet must read as UTF-8 text of a size that is allowed. One that does not is a stylesheet that stopped reading cleanly, not an empty one.
  // What the CSS would fetch is told from all of it: style.css, zap.css and the variables. Each can load from a host, and the person is told about each.
  config::BoostCssCheck loads_check;
  const auto note_hosts = [&loads_check](const std::vector<std::string>& hosts) {
    for (const std::string& host : hosts) {
      if (loads_check.hosts.size() < config::kMaxBoostCssLoads && std::ranges::find(loads_check.hosts, host) == loads_check.hosts.end()) loads_check.hosts.push_back(host);
    }
  };
  if (files.style) {
    const config::BoostCssCheck style_check = config::CheckBoostCss(*files.style);
    if (!style_check.problem.empty()) return Unclean(files, before, "style.css is " + style_check.problem);
    note_hosts(style_check.hosts);
  }
  if (files.zap) {
    const config::BoostCssCheck zap_check = config::CheckBoostCss(*files.zap);
    if (!zap_check.problem.empty()) return Unclean(files, before, "zap.css is " + zap_check.problem);
    note_hosts(zap_check.hosts);
  }

  SuperBoostEntry entry;
  entry.file = std::move(file);
  if (files.zap) {
    for (config::ZapRule& rule : config::ListZaps(*files.zap)) entry.zaps.push_back(std::move(rule.selector));
  }
  SetScript(files, &entry);
  // Variables first (the CSS may use them), then the person's CSS, then Zap's rules, which hide things and so come last.
  AddCss(&entry, "vars", config::BoostVarsCss(entry.file));
  if (files.style) AddCss(&entry, "style", *files.style);
  if (files.zap) AddCss(&entry, "zap", *files.zap);

  entry.status.id = files.id;
  entry.status.name = entry.file.name;
  entry.status.warnings = entry.file.warnings;
  // CSS that loads something is code, which applies here because the file is on this computer; the person is told where from.
  std::vector<std::string> var_hosts;
  for (const config::CssLoad& load : entry.file.var_loads) var_hosts.push_back(load.host);
  note_hosts(var_hosts);
  const std::string loads = config::BoostLoadsText(loads_check);
  const bool has_pages = !config::BoostMatchPatterns(entry.file).empty();
  const bool has_css = std::ranges::any_of(entry.css, [](const SuperBoostCss& css) { return css.part != "vars"; });
  if (!entry.file.enabled) {
    entry.status.state = SuperBoostState::kOff;
    entry.status.message = "Switched off in boost.toml.";
  } else if (!has_pages) {
    entry.status.state = SuperBoostState::kNoPage;
    entry.status.message = "It is for no page" + (entry.file.warnings.empty() ? std::string() : ": " + entry.file.warnings.front()) + ".";
  } else if (!has_css && !entry.has_script) {
    entry.status.state = SuperBoostState::kNoPage;
    entry.status.message = "It has no CSS and no script.";
  } else {
    entry.status.state = SuperBoostState::kOn;
    entry.status.message = loads.empty() ? std::string() : "Its CSS " + loads + ".";
    entry.applies = has_css;
  }
  return entry;
}

}  // namespace

SuperBoostEntry MakeSuperBoostEntry(const SuperBoostFiles& files, config::Os os, config::BoostSuffixCheck is_public_suffix, const SuperBoostEntry* before) {
  SuperBoostEntry entry = ReadEntry(files, os, is_public_suffix, before);
  entry.status.toml_seen = config::BoostFileSeen(files.toml);
  entry.status.zap_seen = config::BoostFileSeen(files.zap);
  return entry;
}

std::string SuperBoostSnapshotKey(const SuperBoostSnapshot& snapshot) {
  std::string key;
  auto put = [&key](std::string_view text) {
    key.append(text);
    key.push_back('\x1f');
  };
  auto put_all = [&put](const std::vector<std::string>& list) {
    put(std::to_string(list.size()));
    for (const std::string& item : list) put(item);
  };
  auto put_status = [&put, &put_all](const SuperBoostStatus& status) {
    put(status.id);
    put(status.name);
    put(std::to_string(static_cast<int>(status.state)));
    put(status.message);
    put_all(status.warnings);
    put(status.write_block);
    put(status.toml_seen);
  };
  put(snapshot.folder_error);
  for (const SuperBoostStatus& status : snapshot.statuses) put_status(status);
  put("boosts");
  for (const SuperBoostEntry& entry : snapshot.boosts) {
    const config::BoostFile& file = entry.file;
    put_status(entry.status);
    put(entry.applies ? "applies" : "no");
    put(entry.has_script ? "script" : "no-script");
    put(entry.script_hash);
    put(entry.script_problem);
    put(file.ok ? "ok" : "not-ok");
    put(file.enabled ? "on" : "off");
    put(file.http ? "http" : "https");
    for (const config::BoostSite& site : file.sites) put((site.subdomains ? "*." : "") + site.host);
    put_all(file.paths);
    put_all(file.exclude);
    put(file.all_frames ? "all" : "top");
    put(std::to_string(static_cast<int>(file.run_at)));
    put(std::to_string(static_cast<int>(file.world)));
    put_all(file.permissions);
    for (const config::BoostVar& var : file.vars) {
      put(var.name);
      put(var.value);
    }
    for (const config::BoostCommand& command : file.commands) {
      put(command.name);
      put(command.title);
      put(command.key ? std::to_string(command.key->modifiers) + command.key->key : std::string());
    }
    for (const SuperBoostCss& css : entry.css) put(css.url);
  }
  return key;
}

bool SuperBoostIsRegistered(const config::BoostFile& file) { return file.paths.empty() && file.exclude.empty() && !config::BoostSitesMayBeRefused(file); }

std::vector<SuperBoostRegistration> PlanRegistrations(const SuperBoostSnapshot& snapshot) {
  std::vector<SuperBoostRegistration> plan;
  for (const SuperBoostEntry& entry : snapshot.boosts) {
    if (!entry.applies || !SuperBoostIsRegistered(entry.file)) continue;
    SuperBoostRegistration registration;
    registration.patterns = config::BoostMatchPatterns(entry.file);
    if (registration.patterns.empty()) continue;
    registration.script_id = std::string(kSuperBoostCssScriptIdBase) + entry.file.id;
    registration.boost_id = entry.file.id;
    registration.all_frames = entry.file.all_frames;
    registration.css = entry.css;
    plan.push_back(std::move(registration));
  }
  return plan;
}

std::optional<SuperBoostUserScript> PlanUserScript(const config::BoostFile& file) {
  if (!file.ok || !file.enabled) return std::nullopt;
  SuperBoostUserScript script;
  script.patterns = config::BoostMatchPatterns(file);
  if (script.patterns.empty()) return std::nullopt;
  script.script_id = std::string(kSuperBoostUserScriptIdBase) + file.id;
  script.main_world = file.world == config::BoostWorld::kMain;
  if (!script.main_world) script.world_id = file.id;
  script.run_at = file.run_at;
  script.all_frames = file.all_frames;
  return script;
}

std::vector<const SuperBoostEntry*> SuperBoostsForPage(const SuperBoostSnapshot& snapshot, std::string_view scheme, std::string_view host,
                                                       std::string_view path_and_query) {
  return SuperBoostsForFrame(snapshot, scheme, host, path_and_query, /*main_frame=*/true);
}

std::vector<const SuperBoostEntry*> SuperBoostsForFrame(const SuperBoostSnapshot& snapshot, std::string_view scheme, std::string_view host,
                                                        std::string_view path_and_query, bool main_frame) {
  std::vector<const SuperBoostEntry*> boosts;
  for (const SuperBoostEntry& entry : snapshot.boosts) {
    if (!entry.applies || !(main_frame || entry.file.all_frames)) continue;
    // The core refuses the Web Store here too, whatever the boost's sites: the one place that does not depend on Chromium's patterns.
    if (config::BoostMatchesPage(entry.file, scheme, host, path_and_query)) boosts.push_back(&entry);
  }
  return boosts;
}

std::vector<const SuperBoostEntry*> SuperBoostsForDocument(const SuperBoostSnapshot& snapshot, std::string_view scheme, std::string_view host,
                                                           std::string_view path_and_query, bool main_frame, bool may_add) {
  if (!may_add) return {};
  return SuperBoostsForFrame(snapshot, scheme, host, path_and_query, main_frame);
}

std::vector<const SuperBoostCss*> SuperBoostCssForPage(const std::vector<const SuperBoostEntry*>& boosts) {
  std::vector<const SuperBoostCss*> css;
  for (const SuperBoostEntry* entry : boosts) {
    for (const SuperBoostCss& one : entry->css) css.push_back(&one);
  }
  return css;
}

namespace {

// Whether `pattern` ("https://example.com/*", "https://*.example.com/*") takes a page of this scheme and host.
bool PatternTakes(std::string_view pattern, std::string_view scheme, std::string_view host) {
  const size_t colon = pattern.find("://");
  if (colon == std::string_view::npos || pattern.substr(0, colon) != scheme) return false;
  const std::string_view rest = pattern.substr(colon + 3);
  const std::string_view pattern_host = rest.substr(0, rest.find('/'));
  if (!pattern_host.starts_with("*.")) return pattern_host == host;
  const std::string_view base = pattern_host.substr(2);
  return host == base || (host.size() > base.size() && host.ends_with(base) && host[host.size() - base.size() - 1] == '.');
}

std::string_view PathOf(std::string_view path_and_query) { return path_and_query.substr(0, path_and_query.find('?')); }

}  // namespace

bool SuperBoostRegistrationCovers(const SuperBoostRegistration& registration, std::string_view scheme, std::string_view host, std::string_view path_and_query,
                                  bool main_frame) {
  if (!main_frame && !registration.all_frames) return false;
  if (config::BoostPageRefused(host, PathOf(path_and_query))) return false;
  return std::ranges::any_of(registration.patterns, [&](const std::string& pattern) { return PatternTakes(pattern, scheme, host); });
}

SuperBoostTabState SuperBoostTabStateAtCommit(const SuperBoostRegisteredSet& at_start, const SuperBoostRegisteredSet& now, std::string_view scheme, std::string_view host,
                                              std::string_view path_and_query, bool main_frame) {
  SuperBoostTabState state;
  // What Chromium put on the document: what was registered, for certain, when the navigation began, and was then for the frame.
  for (const SuperBoostRegistration& registration : at_start.confirmed) {
    if (!SuperBoostRegistrationCovers(registration, scheme, host, path_and_query, main_frame)) continue;
    for (const SuperBoostCss& css : registration.css) state.applied.insert(css.url);
  }
  // What may or may not be on it: what was being changed when it began, and what is registered, or being, now.
  for (const std::vector<SuperBoostRegistration>* list : {&at_start.possible, &now.confirmed, &now.possible}) {
    for (const SuperBoostRegistration& registration : *list) {
      if (!SuperBoostRegistrationCovers(registration, scheme, host, path_and_query, main_frame)) continue;
      for (const SuperBoostCss& css : registration.css) {
        if (!state.applied.contains(css.url)) state.uncertain.insert(css.url);
      }
    }
  }
  return state;
}

SuperBoostTabPlan PlanSuperBoostTab(const std::vector<const SuperBoostEntry*>& boosts, const SuperBoostTabState& state, const std::string& theme_css) {
  SuperBoostTabPlan plan;
  std::set<std::string> wanted;
  for (const SuperBoostEntry* entry : boosts) {
    for (const SuperBoostCss& css : entry->css) wanted.insert(css.url);
  }
  // Removals first: what the document has that it is not to have, and what may be on it that it is not to have.
  std::set<std::string> removed;
  for (const std::set<std::string>* held : {&state.applied, &state.uncertain}) {
    for (const std::string& key : *held) {
      if (wanted.contains(key) || !removed.insert(key).second) continue;
      SuperBoostCssOp op;
      op.key = key;
      op.remove = true;
      plan.ops.push_back(std::move(op));
    }
  }
  for (const SuperBoostEntry* entry : boosts) {
    for (const SuperBoostCss& css : entry->css) {
      if (state.applied.contains(css.url)) continue;
      if (state.uncertain.contains(css.url)) {
        SuperBoostCssOp removal;
        removal.key = css.url;
        removal.remove = true;
        plan.ops.push_back(std::move(removal));
      }
      SuperBoostCssOp op;
      op.key = css.url;
      op.css = css.css;
      plan.ops.push_back(std::move(op));
    }
  }
  const bool has_theme = state.theme || state.theme_uncertain;
  const bool replace = has_theme && (boosts.empty() || state.theme_uncertain || state.theme_css != theme_css);
  if (replace) {
    SuperBoostCssOp op;
    op.key = kSuperBoostThemeKey;
    op.css = state.theme_css;
    op.remove = true;
    op.theme = true;
    plan.ops.push_back(std::move(op));
  }
  if (!boosts.empty() && (!has_theme || replace)) {
    SuperBoostCssOp op;
    op.key = kSuperBoostThemeKey;
    op.css = theme_css;
    op.theme = true;
    plan.ops.push_back(std::move(op));
  }
  return plan;
}

void SuperBoostApplyOp(const SuperBoostCssOp& op, SuperBoostOpResult result, SuperBoostTabState* state) {
  const bool done = result == SuperBoostOpResult::kDone;
  if (op.theme) {
    if (!done) {
      state->theme = false;
      state->theme_css.clear();
      state->theme_uncertain = true;
    } else if (op.remove) {
      state->theme = false;
      state->theme_css.clear();
      state->theme_uncertain = false;
    } else {
      state->theme = true;
      state->theme_css = op.css;
      state->theme_uncertain = false;
    }
    return;
  }
  if (!done) {
    state->applied.erase(op.key);
    state->uncertain.insert(op.key);
  } else if (op.remove) {
    state->applied.erase(op.key);
    state->uncertain.erase(op.key);
  } else {
    state->applied.insert(op.key);
    state->uncertain.erase(op.key);
  }
}

bool SuperBoostOpStillWanted(const SuperBoostCssOp& op, const std::vector<const SuperBoostEntry*>& boosts, const std::string& theme_css) {
  if (op.remove) return true;
  if (op.theme) return !boosts.empty() && op.css == theme_css;
  for (const SuperBoostEntry* entry : boosts) {
    for (const SuperBoostCss& css : entry->css) {
      if (css.url == op.key) return true;
    }
  }
  return false;
}

}  // namespace crescent
