// Copyright 2026 Crescent Authors. MIT License.
// The rules of the theme templates' targets: see themed.h.
#include "native/core/config/themed.h"

#include <algorithm>
#include <string>
#include <utility>

#include "native/core/config/theme_template.h"

namespace crescent::config {

ThemedTargetSpec::ThemedTargetSpec() = default;
ThemedTargetSpec::ThemedTargetSpec(const ThemedTargetSpec&) = default;
ThemedTargetSpec::ThemedTargetSpec(ThemedTargetSpec&&) = default;
ThemedTargetSpec& ThemedTargetSpec::operator=(const ThemedTargetSpec&) = default;
ThemedTargetSpec& ThemedTargetSpec::operator=(ThemedTargetSpec&&) = default;
ThemedTargetSpec::~ThemedTargetSpec() = default;

ThemedConfig::ThemedConfig() = default;
ThemedConfig::ThemedConfig(const ThemedConfig&) = default;
ThemedConfig::ThemedConfig(ThemedConfig&&) = default;
ThemedConfig& ThemedConfig::operator=(const ThemedConfig&) = default;
ThemedConfig& ThemedConfig::operator=(ThemedConfig&&) = default;
ThemedConfig::~ThemedConfig() = default;

ThemedFolders::ThemedFolders() = default;
ThemedFolders::ThemedFolders(const ThemedFolders&) = default;
ThemedFolders::ThemedFolders(ThemedFolders&&) = default;
ThemedFolders& ThemedFolders::operator=(const ThemedFolders&) = default;
ThemedFolders& ThemedFolders::operator=(ThemedFolders&&) = default;
ThemedFolders::~ThemedFolders() = default;

ThemedPathJudgement::ThemedPathJudgement() = default;
ThemedPathJudgement::ThemedPathJudgement(const ThemedPathJudgement&) = default;
ThemedPathJudgement::ThemedPathJudgement(ThemedPathJudgement&&) = default;
ThemedPathJudgement& ThemedPathJudgement::operator=(const ThemedPathJudgement&) = default;
ThemedPathJudgement& ThemedPathJudgement::operator=(ThemedPathJudgement&&) = default;
ThemedPathJudgement::~ThemedPathJudgement() = default;

ThemedTargetFacts::ThemedTargetFacts() = default;
ThemedTargetFacts::ThemedTargetFacts(const ThemedTargetFacts&) = default;
ThemedTargetFacts::ThemedTargetFacts(ThemedTargetFacts&&) = default;
ThemedTargetFacts& ThemedTargetFacts::operator=(const ThemedTargetFacts&) = default;
ThemedTargetFacts& ThemedTargetFacts::operator=(ThemedTargetFacts&&) = default;
ThemedTargetFacts::~ThemedTargetFacts() = default;

ThemedDecision::ThemedDecision() = default;
ThemedDecision::ThemedDecision(const ThemedDecision&) = default;
ThemedDecision::ThemedDecision(ThemedDecision&&) = default;
ThemedDecision& ThemedDecision::operator=(const ThemedDecision&) = default;
ThemedDecision& ThemedDecision::operator=(ThemedDecision&&) = default;
ThemedDecision::~ThemedDecision() = default;

const char* ThemedFollowName(ThemedFollow follow) { return follow == ThemedFollow::kSpace ? "space" : "profile"; }

namespace {

struct Warnings {
  std::vector<std::string>* list;
  size_t* more;
  void Add(std::string text) {
    if (list->size() < kMaxThemedWarnings) {
      list->push_back(std::move(text));
    } else {
      ++*more;
    }
  }
};

bool HasNul(std::string_view text) { return text.find('\0') != std::string_view::npos; }

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

// Separators as `/`, none repeated or at the end, and (where the volume does not tell case apart) ASCII letters lower. Only for comparing.
std::string Normalize(Os os, std::string_view path) {
  std::string out;
  out.reserve(path.size());
  for (const char raw : path) {
    char c = raw;
    if (os == Os::kWindows && c == '\\') c = '/';
    if (c == '/' && !out.empty() && out.back() == '/') continue;
    out.push_back(os == Os::kLinux ? c : Lower(c));
  }
  while (out.size() > 1 && out.back() == '/') out.pop_back();
  return out;
}

}  // namespace

ThemedConfig ReadThemedConfig(const Value& root) {
  ThemedConfig config;
  Warnings warn{&config.warnings, &config.more_warnings};
  Warnings err{&config.errors, &config.more_errors};
  if (!root.IsTable()) {
    err.Add("local/themed.toml must be a table");
    return config;
  }
  for (size_t i = 0; i < root.size(); ++i) {
    if (root.key(i) != "themed" && root.key(i) != "target") warn.Add("unknown key \"" + root.key(i) + "\"; local/themed.toml has [themed] and [target.<name>]");
  }
  if (const Value* themed = root.Find("themed")) {
    if (!themed->IsTable()) {
      err.Add("themed must be a table");
    } else {
      for (size_t i = 0; i < themed->size(); ++i) {
        const std::string& key = themed->key(i);
        const Value& value = themed->item(i);
        if (key != "follow") {
          warn.Add("themed." + key + ": unknown key; use follow");
        } else if (!value.IsString() || (value.string_value() != "profile" && value.string_value() != "space")) {
          err.Add("themed.follow: must be \"profile\" or \"space\"");
        } else {
          config.follow = value.string_value() == "space" ? ThemedFollow::kSpace : ThemedFollow::kProfile;
        }
      }
    }
  }
  const Value* targets = root.Find("target");
  if (targets == nullptr) return config;
  if (!targets->IsTable()) {
    err.Add("target must be a table of [target.<name>]");
    return config;
  }
  size_t counted = 0;
  for (size_t i = 0; i < targets->size(); ++i) {
    const std::string& name = targets->key(i);
    const std::string label = "target." + name;
    const Value& value = targets->item(i);
    if (!IsPlaceName(name)) {
      err.Add(label + ": \"" + name + "\" is not a name; use lowercase letters, digits, - and _, starting with a letter or digit, at most " + std::to_string(kMaxPlaceNameBytes) +
               " bytes");
      continue;
    }
    if (!value.IsTable()) {
      err.Add(label + ": must be a table with template and path");
      continue;
    }
    ThemedTargetSpec spec;
    spec.name = name;
    bool has_template = false;
    bool has_path = false;
    bool good = true;
    for (size_t k = 0; k < value.size(); ++k) {
      const std::string& key = value.key(k);
      const Value& item = value.item(k);
      if (key == "template") {
        has_template = true;
        if (!item.IsString() || !ThemeTemplateOutputName(item.string_value() + std::string(kThemeTemplateSuffix)).has_value() ||
            item.string_value().find('/') != std::string::npos || item.string_value().find('\\') != std::string::npos) {
          err.Add(label + ".template: must be the name of a template's output, such as \"obsidian.css\" (the template is themed/obsidian.css.tpl)");
          good = false;
        } else {
          spec.template_name = item.string_value();
        }
      } else if (key == "path") {
        has_path = true;
        if (!item.IsString() || item.string_value().empty()) {
          err.Add(label + ".path: must be text: an absolute path, or one that starts with ~/");
          good = false;
        } else if (HasNul(item.string_value())) {
          err.Add(label + ".path: a path cannot hold a NUL byte");
          good = false;
        } else {
          spec.path = item.string_value();
        }
      } else {
        warn.Add(label + "." + key + ": unknown key; use template and path");
      }
    }
    if (!has_template) {
      err.Add(label + ": has no template");
      good = false;
    }
    if (!has_path) {
      err.Add(label + ": has no path");
      good = false;
    }
    if (!good) continue;
    if (counted >= kMaxThemedTargets) {
      err.Add(label + ": local/themed.toml has more than " + std::to_string(kMaxThemedTargets) + " targets; this one is not used");
      continue;
    }
    ++counted;
    config.targets.push_back(std::move(spec));
  }
  if (!config.errors.empty()) config.targets.clear();
  return config;
}

bool ThemedPathInside(Os os, std::string_view path, std::string_view folder) {
  const std::string p = Normalize(os, path);
  const std::string f = Normalize(os, folder);
  if (f.empty()) return false;
  if (p == f) return true;
  if (f == "/") return p.starts_with("/");
  return p.size() > f.size() && p.starts_with(f) && p[f.size()] == '/';
}

bool ThemedSamePath(Os os, std::string_view a, std::string_view b) { return Normalize(os, a) == Normalize(os, b); }

ThemedPathJudgement JudgeThemedPath(std::string_view absolute, const ThemedFolders& folders) {
  ThemedPathJudgement out;
  out.reason = ThemedReason::kRefusedPath;
  if (!IsAbsolutePath(folders.os, absolute)) {
    out.message = "the path must be absolute, or start with ~/";
    return out;
  }
  if (!folders.app_bundle.empty() && ThemedPathInside(folders.os, absolute, folders.app_bundle)) {
    out.message = "that is inside the Crescent app; Crescent never writes there";
    return out;
  }
  if (!folders.data_folder.empty() && ThemedPathInside(folders.os, absolute, folders.data_folder)) {
    out.message = "that is inside the browser's data folder; Crescent never writes there";
    return out;
  }
  if (!folders.config_folder.empty() && ThemedPathInside(folders.os, absolute, folders.config_folder)) {
    const std::string written = Normalize(folders.os, folders.config_folder) + "/" + kThemeTemplatesFolderName + "/" + kThemedOutFolderName;
    if (!ThemedPathInside(folders.os, absolute, written) || ThemedSamePath(folders.os, absolute, written)) {
      out.message = "that is inside the config folder; only themed/out/ is written there, and Crescent does that by itself";
      return out;
    }
  }
  out.ok = true;
  out.reason = ThemedReason::kNone;
  out.path = std::string(absolute);
  return out;
}

ThemedPathJudgement JudgeThemedTargetPath(std::string_view text, const PlaceInputs& inputs, const ThemedFolders& folders) {
  ThemedPathJudgement out;
  out.reason = ThemedReason::kRefusedPath;
  if (inputs.os == Os::kWindows) {
    // No target is written on Windows in this version: the rules for a person's file there (links, junctions, who owns it, replacing an open file) are not built.
    out.reason = ThemedReason::kNotOnThisSystem;
    out.message = ThemedReasonMessage(ThemedReason::kNotOnThisSystem);
    return out;
  }
  const ResolvedPlace place = ResolvePlace(text, inputs, PlaceUse::kPath);
  if (place.inert) {
    out.reason = ThemedReason::kNoPlace;
    out.message = place.message.empty() ? std::string(ThemedReasonMessage(ThemedReason::kNoPlace)) : place.message;
    return out;
  }
  if (!place.ok) {
    switch (place.reason) {
      case PlaceReason::kDotDot: out.message = "the path may not contain .."; break;
      case PlaceReason::kEmpty: out.message = "the path is empty"; break;
      case PlaceReason::kNone:
      case PlaceReason::kUnknownName:
      case PlaceReason::kNotAbsolute: out.message = "the path must be absolute, or start with ~/"; break;
    }
    return out;
  }
  return JudgeThemedPath(place.path, folders);
}

ThemedDecision DecideThemedTarget(const ThemedTargetFacts& facts, bool replace) {
  ThemedDecision decision;
  if (!facts.parent_is_folder) {
    decision.action = ThemedAction::kRefuse;
    decision.reason = ThemedReason::kNoParent;
    return decision;
  }
  if (!facts.exists) {
    decision.action = ThemedAction::kWrite;
    return decision;
  }
  if (!facts.plain_file) {
    decision.action = ThemedAction::kRefuse;
    decision.reason = ThemedReason::kTargetLink;
    return decision;
  }
  if (!facts.safe) {
    decision.action = ThemedAction::kRefuse;
    decision.reason = ThemedReason::kTargetUnsafe;
    return decision;
  }
  const bool known = facts.readable && !facts.current_hash.empty();
  const bool holds_output = known && facts.current_hash == facts.output_hash;
  const bool ours = known && !facts.recorded_hash.empty() && facts.current_hash == facts.recorded_hash;
  if (ours) {
    decision.action = holds_output ? ThemedAction::kUnchanged : ThemedAction::kWrite;
    return decision;
  }
  if (replace) {
    if (holds_output) {
      decision.action = ThemedAction::kUnchanged;
      decision.adopt = true;
    } else {
      decision.action = ThemedAction::kWrite;
    }
    return decision;
  }
  decision.action = ThemedAction::kLeave;
  decision.reason = ThemedReason::kTargetChanged;
  decision.ask = !(known && !facts.left_hash.empty() && facts.current_hash == facts.left_hash);
  return decision;
}

void ThemedHookGuard::NoteAsk(int64_t now_ms) {
  // The hook's doing when it is running, or ended not long ago. A hook that does not say it ended is taken to have ended when it had run as long as it may.
  bool echo = false;
  if (has_run_ && now_ms >= started_ms_) {
    const int64_t end = running_ ? std::min(now_ms, started_ms_ + kThemedHookRunMaxMs) : ended_ms_;
    echo = now_ms - end <= kThemedHookEchoMs;
  }
  if (!echo) {
    // Something that did not follow the hook: the person, an editor, a theme change. It starts the count again, and a paused hook may run.
    paused_ = false;
    echoes_ = 0;
    follows_ = false;
    any_ask_ = true;
    return;
  }
  // An ask that follows the hook; it stays "following" only if every ask of the pass did.
  if (!any_ask_) follows_ = true;
  any_ask_ = true;
}

bool ThemedHookGuard::PassEnded(int64_t, bool wrote) {
  const bool echo = any_ask_ && follows_;
  any_ask_ = false;
  follows_ = false;
  if (!wrote || paused_) return false;
  if (echo) {
    ++echoes_;
    if (echoes_ > kThemedHookEchoLimit) {
      paused_ = true;
      return false;
    }
  } else {
    echoes_ = 0;
  }
  return true;
}

void ThemedHookGuard::HookStarted(int64_t now_ms) {
  has_run_ = true;
  running_ = true;
  started_ms_ = now_ms;
}

void ThemedHookGuard::HookEnded(int64_t now_ms) {
  running_ = false;
  ended_ms_ = now_ms;
}

std::vector<std::string> ThemedHookPaths(const ThemedStatus& status) {
  std::vector<std::string> paths;
  for (const ThemedTemplateStatus& item : status.templates) {
    if (item.state == ThemedState::kWritten && !item.path.empty() && paths.size() < kMaxThemedHookPaths) paths.push_back(item.path);
  }
  for (const ThemedTargetStatus& item : status.targets) {
    if (item.state == ThemedState::kWritten && !item.resolved.empty() && paths.size() < kMaxThemedHookPaths) paths.push_back(item.resolved);
  }
  return paths;
}

}  // namespace crescent::config
