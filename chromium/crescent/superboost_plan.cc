// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_plan.h"

#include <algorithm>
#include <cstdint>
#include <utility>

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

// The entry of a boost whose files did not read cleanly: the last good one with a status that says why, or none loaded.
SuperBoostEntry Unclean(const SuperBoostFiles& files, const SuperBoostEntry* before, const std::string& reason) {
  if (before && before->file.ok) {
    SuperBoostEntry kept = *before;
    kept.status.state = SuperBoostState::kKept;
    kept.status.message = "Using the last version that read cleanly: " + reason + ".";
    return kept;
  }
  SuperBoostEntry entry;
  entry.file.id = files.id;
  entry.file.name = files.id;
  entry.status.id = files.id;
  entry.status.name = files.id;
  entry.status.state = SuperBoostState::kNotLoaded;
  entry.status.message = "Not loaded: " + reason + ".";
  entry.has_script = files.has_script;
  return entry;
}

}  // namespace

SuperBoostEntry MakeSuperBoostEntry(const SuperBoostFiles& files, config::Os os, config::BoostSuffixCheck is_public_suffix, const SuperBoostEntry* before) {
  if (!files.problem.empty()) return Unclean(files, before, files.problem);

  std::optional<std::string_view> toml;
  if (files.toml) toml = std::string_view(*files.toml);
  config::BoostFile file = config::ReadBoostFile(files.id, toml, os, is_public_suffix);
  if (!file.ok) return Unclean(files, before, "boost.toml: " + file.error);

  // Each stylesheet must read as UTF-8 text of a size that is allowed. One that does not is a stylesheet that stopped reading cleanly, not an empty one.
  config::BoostCssCheck style_check;
  if (files.style) {
    style_check = config::CheckBoostCss(*files.style);
    if (!style_check.problem.empty()) return Unclean(files, before, "style.css is " + style_check.problem);
  }
  if (files.zap) {
    const config::BoostCssCheck zap_check = config::CheckBoostCss(*files.zap);
    if (!zap_check.problem.empty()) return Unclean(files, before, "zap.css is " + zap_check.problem);
  }

  SuperBoostEntry entry;
  entry.file = std::move(file);
  entry.has_script = files.has_script;
  // Variables first (the CSS may use them), then the person's CSS, then Zap's rules, which hide things and so come last.
  AddCss(&entry, "vars", config::BoostVarsCss(entry.file));
  if (files.style) AddCss(&entry, "style", *files.style);
  if (files.zap) AddCss(&entry, "zap", *files.zap);

  entry.status.id = files.id;
  entry.status.name = entry.file.name;
  entry.status.warnings = entry.file.warnings;
  // CSS that loads something is code, which applies here because the file is on this computer; the person is told where from.
  const std::string loads = config::BoostLoadsText(style_check);
  const bool has_pages = !config::BoostMatchPatterns(entry.file).empty();
  const bool has_css = std::ranges::any_of(entry.css, [](const SuperBoostCss& css) { return css.part != "vars"; });
  if (!entry.file.enabled) {
    entry.status.state = SuperBoostState::kOff;
    entry.status.message = "Switched off in boost.toml.";
  } else if (!has_pages) {
    entry.status.state = SuperBoostState::kNoPage;
    entry.status.message = "It is for no page" + (entry.file.warnings.empty() ? std::string() : ": " + entry.file.warnings.front()) + ".";
  } else if (!has_css) {
    entry.status.state = SuperBoostState::kNoPage;
    entry.status.message = "It has no CSS to apply.";
  } else {
    entry.status.state = SuperBoostState::kOn;
    entry.status.message = loads.empty() ? std::string() : "Its CSS " + loads + ".";
    entry.applies = true;
  }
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
  };
  put(snapshot.folder_error);
  for (const SuperBoostStatus& status : snapshot.statuses) put_status(status);
  put("boosts");
  for (const SuperBoostEntry& entry : snapshot.boosts) {
    const config::BoostFile& file = entry.file;
    put_status(entry.status);
    put(entry.applies ? "applies" : "no");
    put(entry.has_script ? "script" : "no-script");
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
    for (const SuperBoostCss& css : entry.css) put(css.url);
  }
  return key;
}

bool SuperBoostIsRegistered(const config::BoostFile& file) { return file.paths.empty() && file.exclude.empty(); }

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
  std::vector<const SuperBoostEntry*> boosts;
  for (const SuperBoostEntry& entry : snapshot.boosts) {
    if (entry.applies && config::BoostMatchesPage(entry.file, scheme, host, path_and_query)) boosts.push_back(&entry);
  }
  return boosts;
}

std::vector<const SuperBoostCss*> SuperBoostCssForPage(const std::vector<const SuperBoostEntry*>& boosts) {
  std::vector<const SuperBoostCss*> css;
  for (const SuperBoostEntry* entry : boosts) {
    for (const SuperBoostCss& one : entry->css) css.push_back(&one);
  }
  return css;
}

SuperBoostTabState SuperBoostTabStateAtCommit(const SuperBoostSnapshot& at_start, const std::set<std::string>& registered_at_start, const SuperBoostSnapshot& now,
                                              const std::set<std::string>& registered_now, std::string_view scheme, std::string_view host,
                                              std::string_view path_and_query) {
  SuperBoostTabState state;
  // What Chromium put on the document: the registered CSS that was registered when the navigation began and was then for the page.
  for (const SuperBoostEntry* entry : SuperBoostsForPage(at_start, scheme, host, path_and_query)) {
    if (!SuperBoostIsRegistered(entry->file)) continue;
    for (const SuperBoostCss& css : entry->css) {
      if (registered_at_start.contains(css.url)) state.applied.insert(css.url);
    }
  }
  // What may or may not be on it: registered since.
  for (const SuperBoostEntry* entry : SuperBoostsForPage(now, scheme, host, path_and_query)) {
    if (!SuperBoostIsRegistered(entry->file)) continue;
    for (const SuperBoostCss& css : entry->css) {
      if (registered_now.contains(css.url) && !registered_at_start.contains(css.url)) state.uncertain.insert(css.url);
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
  for (const std::set<std::string>* held : {&state.applied, &state.uncertain}) {
    for (const std::string& key : *held) {
      if (wanted.contains(key)) continue;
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
  if (boosts.empty()) {
    plan.theme_remove = state.theme;
  } else if (!state.theme || state.theme_css != theme_css) {
    plan.theme_remove = state.theme;
    plan.theme_add = true;
    plan.theme_css = theme_css;
  }
  return plan;
}

void ApplySuperBoostTabPlan(const std::vector<const SuperBoostEntry*>& boosts, const SuperBoostTabPlan& plan, SuperBoostTabState* state) {
  state->applied.clear();
  state->uncertain.clear();
  for (const SuperBoostEntry* entry : boosts) {
    for (const SuperBoostCss& css : entry->css) state->applied.insert(css.url);
  }
  if (plan.theme_add) {
    state->theme = true;
    state->theme_css = plan.theme_css;
  } else if (plan.theme_remove) {
    state->theme = false;
    state->theme_css.clear();
  }
}

}  // namespace crescent
