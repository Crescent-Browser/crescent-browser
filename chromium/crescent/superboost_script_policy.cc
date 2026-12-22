// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_script_policy.h"

#include <algorithm>
#include <set>
#include <utility>

#include <native/core/config/mod_permissions.h>

#include "crescent/superboost_shim.h"

namespace crescent {

SuperBoostScriptGate::SuperBoostScriptGate() = default;
SuperBoostScriptGate::SuperBoostScriptGate(const SuperBoostScriptGate&) = default;
SuperBoostScriptGate& SuperBoostScriptGate::operator=(const SuperBoostScriptGate&) = default;
SuperBoostScriptGate::~SuperBoostScriptGate() = default;

SuperBoostScriptRun::SuperBoostScriptRun() = default;
SuperBoostScriptRun::SuperBoostScriptRun(const SuperBoostScriptRun&) = default;
SuperBoostScriptRun& SuperBoostScriptRun::operator=(const SuperBoostScriptRun&) = default;
SuperBoostScriptRun::SuperBoostScriptRun(SuperBoostScriptRun&&) = default;
SuperBoostScriptRun& SuperBoostScriptRun::operator=(SuperBoostScriptRun&&) = default;
SuperBoostScriptRun::~SuperBoostScriptRun() = default;

SuperBoostCommandRow::SuperBoostCommandRow() = default;
SuperBoostCommandRow::SuperBoostCommandRow(const SuperBoostCommandRow&) = default;
SuperBoostCommandRow& SuperBoostCommandRow::operator=(const SuperBoostCommandRow&) = default;
SuperBoostCommandRow::SuperBoostCommandRow(SuperBoostCommandRow&&) = default;
SuperBoostCommandRow& SuperBoostCommandRow::operator=(SuperBoostCommandRow&&) = default;
SuperBoostCommandRow::~SuperBoostCommandRow() = default;

namespace {

bool BoostRuns(const SuperBoostEntry& entry) { return entry.file.ok && entry.file.enabled && !config::BoostMatchPatterns(entry.file).empty(); }

bool Unread(const SuperBoostEntry& entry) { return entry.status.state == SuperBoostState::kKept || entry.status.state == SuperBoostState::kNotLoaded; }

// Whether one address can be for both: every boost takes https, so only the hosts are compared (a path never narrows this: it over-counts).
bool SitesMeet(const config::BoostFile& a, const config::BoostFile& b) {
  const auto covers = [](const config::BoostSite& wide, const config::BoostSite& narrow) {
    if (wide.host == narrow.host) return true;
    return wide.subdomains && narrow.host.size() > wide.host.size() && narrow.host.ends_with(wide.host) && narrow.host[narrow.host.size() - wide.host.size() - 1] == '.';
  };
  return std::ranges::any_of(a.sites, [&](const config::BoostSite& one) {
    return std::ranges::any_of(b.sites, [&](const config::BoostSite& other) { return covers(one, other) || covers(other, one); });
  });
}

bool Asks(const config::BoostFile& file, const config::KeyChord& chord) {
  return std::ranges::any_of(file.commands, [&chord](const config::BoostCommand& command) { return command.key == chord; });
}

}  // namespace

std::optional<SuperBoostScriptApproval> SuperBoostApprovalFor(const SuperBoostEntry& entry) {
  if (!entry.file.ok || !entry.has_script || !entry.script_problem.empty() || entry.script_hash.empty()) return std::nullopt;
  return SuperBoostScriptApproval{config::BoostScriptsKey(entry.file), entry.script_hash};
}

bool SuperBoostScriptSwitchOn(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate) {
  const auto found = gate.approvals.find(entry.file.id);
  if (found == gate.approvals.end()) return false;
  const std::optional<SuperBoostScriptApproval> now = SuperBoostApprovalFor(entry);
  return now && found->second == *now;
}

SuperBoostScriptState SuperBoostScriptStateOf(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate) {
  if (!entry.has_script) return SuperBoostScriptState::kNone;
  if (gate.unsupported) return SuperBoostScriptState::kUnsupported;
  if (gate.safe_mode) return SuperBoostScriptState::kSafeMode;
  if (!entry.script_problem.empty()) return SuperBoostScriptState::kProblem;
  if (Unread(entry)) return SuperBoostScriptState::kUnread;
  if (!BoostRuns(entry)) return SuperBoostScriptState::kBoostOff;
  if (!gate.approvals.contains(entry.file.id)) return SuperBoostScriptState::kOff;
  if (!SuperBoostScriptSwitchOn(entry, gate)) return SuperBoostScriptState::kChanged;
  return gate.crowded.contains(entry.file.id) ? SuperBoostScriptState::kTooMany : SuperBoostScriptState::kRun;
}

void SuperBoostFillGate(const SuperBoostSnapshot& snapshot, SuperBoostScriptGate* gate) {
  gate->crowded.clear();
  gate->key_notes.clear();
  // The first by id keep their worlds. Counting every one that meets this one, not only those that all meet in one address, leaves out more, never fewer.
  std::vector<const SuperBoostEntry*> apart;
  for (const SuperBoostEntry& entry : snapshot.boosts) {
    if (entry.file.world == config::BoostWorld::kMain || SuperBoostScriptStateOf(entry, *gate) != SuperBoostScriptState::kRun) continue;
    const auto meets = std::ranges::count_if(apart, [&entry](const SuperBoostEntry* other) { return SitesMeet(entry.file, other->file); });
    if (static_cast<size_t>(meets) >= kSuperBoostMaxWorlds) {
      gate->crowded.insert(entry.file.id);
    } else {
      apart.push_back(&entry);
    }
  }
  for (const SuperBoostEntry* entry : apart) {
    for (const SuperBoostEntry* other : apart) {
      if (entry == other || !SitesMeet(entry->file, other->file)) continue;
      const bool shared = std::ranges::any_of(entry->file.commands, [other](const config::BoostCommand& command) { return command.key && Asks(other->file, *command.key); });
      if (shared) gate->key_notes[entry->file.id] = " " + other->status.name + " asks for the same key: on a page of both, the key runs neither.";
    }
  }
}

bool SuperBoostApprovalOutdated(const SuperBoostEntry& entry, const SuperBoostScriptApproval& approval) {
  if (!entry.script_hash.empty() && entry.script_hash != approval.hash) return true;
  return !Unread(entry) && entry.file.ok && config::BoostScriptsKey(entry.file) != approval.key;
}

std::string SuperBoostWorldId(std::string_view boost_id, const SuperBoostScriptApproval& approval) {
  return std::string(boost_id) + "/" + config::Sha256Hex(approval.key + "|" + approval.hash).substr(0, 32);
}

std::string_view SuperBoostWorldBoost(std::string_view world_id) { return world_id.substr(0, world_id.find('/')); }

bool SuperBoostWorldIsOld(const SuperBoostSnapshot& snapshot, const SuperBoostScriptGate& gate, std::string_view world_id) {
  const SuperBoostEntry* entry = snapshot.Find(SuperBoostWorldBoost(world_id));
  if (!entry || SuperBoostScriptStateOf(*entry, gate) != SuperBoostScriptState::kRun) return false;
  return world_id != SuperBoostWorldId(entry->file.id, *SuperBoostApprovalFor(*entry));
}

std::string SuperBoostScriptStatusText(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate) {
  switch (SuperBoostScriptStateOf(entry, gate)) {
    case SuperBoostScriptState::kNone:
      return std::string();
    case SuperBoostScriptState::kUnsupported:
      return "Scripts do not run on Windows in this version.";
    case SuperBoostScriptState::kSafeMode:
      return "Scripts are off in safe mode.";
    case SuperBoostScriptState::kProblem:
      return "Its script is not run: script.js is " + entry.script_problem + ".";
    case SuperBoostScriptState::kUnread:
      return "Its script does not run until Crescent can read this boost's files as they are now.";
    case SuperBoostScriptState::kBoostOff:
      return "Its script does not run while the boost is off.";
    case SuperBoostScriptState::kOff:
      return "Scripts is off.";
    case SuperBoostScriptState::kChanged: {
      const auto found = gate.approvals.find(entry.file.id);
      const std::string reason = config::BoostScriptsOffReason(found->second.key, entry.file);
      return (reason.empty() ? std::string("Scripts is off again: script.js changed") : reason) + ".";
    }
    case SuperBoostScriptState::kTooMany: {
      std::string left;
      for (const std::string& id : gate.crowded) left += (left.empty() ? "" : ", ") + id;
      return "Its script is not run: more than " + std::to_string(kSuperBoostMaxWorlds) +
             " boosts with scripts are for the same pages, and the browser cannot keep more apart. Left out: " + left + ".";
    }
    case SuperBoostScriptState::kRun:
      break;
  }
  const auto note = gate.key_notes.find(entry.file.id);
  return "Its script is on." + (note == gate.key_notes.end() ? std::string() : note->second);
}

std::string SuperBoostScriptSeen(const SuperBoostEntry& entry) {
  const std::optional<SuperBoostScriptApproval> now = SuperBoostApprovalFor(entry);
  return now ? now->key + "|" + now->hash : std::string();
}

std::string SuperBoostScriptBlock(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate) {
  if (gate.unsupported) return "Scripts do not run on Windows in this version.";
  if (gate.safe_mode) return "Scripts are off in safe mode.";
  if (entry.status.state == SuperBoostState::kKept || entry.status.state == SuperBoostState::kNotLoaded)
    return "Fix the files first: Crescent cannot read this boost as it is now.";
  if (!entry.script_problem.empty()) return "script.js is " + entry.script_problem + ".";
  if (!SuperBoostApprovalFor(entry)) return "There is no script to run.";
  return std::string();
}

std::string SuperBoostScriptSummary(const config::BoostFile& file) {
  std::string sites;
  for (const config::BoostSite& site : file.sites) {
    if (!sites.empty()) sites += ", ";
    if (site.subdomains) sites += "*.";
    sites += site.host;
  }
  std::string text = "Runs inside pages on " + (sites.empty() ? std::string("no site") : sites) + " while you are signed in there.";
  if (file.all_frames) text += " Also in their frames.";
  if (file.world == config::BoostWorld::kMain) {
    text += " It runs in the page's own world, where the page can see and change it.";
    return text;
  }
  std::string may;
  for (const std::string& name : file.permissions) {
    if (const config::CrescentPermission* permission = config::FindCrescentPermission(name)) {
      if (!may.empty()) may += "; ";
      may += permission->sentence;
    }
  }
  if (!may.empty()) text += " It may also: " + may + ".";
  return text;
}

std::optional<SuperBoostScriptApproval> SuperBoostApprovalFromFiles(const std::string& id, const std::optional<std::string>& toml, const std::optional<std::string>& script,
                                                                    config::Os os, config::BoostSuffixCheck is_public_suffix) {
  if (!script) return std::nullopt;
  SuperBoostFiles files;
  files.id = id;
  files.toml = toml;
  files.script = script;
  return SuperBoostApprovalFor(MakeSuperBoostEntry(files, os, is_public_suffix, nullptr));
}

std::vector<SuperBoostScriptRun> PlanSuperBoostScripts(const SuperBoostSnapshot& snapshot, const SuperBoostScriptGate& gate) {
  std::vector<SuperBoostScriptRun> runs;
  SuperBoostScriptGate filled = gate;
  SuperBoostFillGate(snapshot, &filled);
  for (const SuperBoostEntry& entry : snapshot.boosts) {
    if (SuperBoostScriptStateOf(entry, filled) != SuperBoostScriptState::kRun) continue;
    std::optional<SuperBoostUserScript> script = PlanUserScript(entry.file);
    if (!script) continue;
    SuperBoostScriptRun run;
    run.boost_id = entry.file.id;
    if (!script->main_world) {
      run.shim = BuildSuperBoostShim(entry.file);
      script->world_id = SuperBoostWorldId(entry.file.id, *SuperBoostApprovalFor(entry));
    }
    run.script = std::move(*script);
    run.code = SuperBoostGuardedCode(entry.script);
    run.registered = SuperBoostIsRegistered(entry.file);
    runs.push_back(std::move(run));
  }
  return runs;
}

bool SuperBoostScriptRunsAt(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate, std::string_view scheme, std::string_view host,
                            std::string_view path_and_query, bool main_frame) {
  if (SuperBoostScriptStateOf(entry, gate) != SuperBoostScriptState::kRun) return false;
  if (!main_frame && !entry.file.all_frames) return false;
  return config::BoostMatchesPage(entry.file, scheme, host, path_and_query);
}

std::optional<std::vector<std::string>> SuperBoostPermissionsAt(const SuperBoostSnapshot& snapshot, const SuperBoostScriptGate& gate, std::string_view world_id,
                                                                std::string_view scheme, std::string_view host, std::string_view path_and_query, bool main_frame) {
  const SuperBoostEntry* entry = snapshot.Find(SuperBoostWorldBoost(world_id));
  if (!entry || entry->file.world == config::BoostWorld::kMain || !SuperBoostScriptRunsAt(*entry, gate, scheme, host, path_and_query, main_frame)) return std::nullopt;
  if (world_id != SuperBoostWorldId(entry->file.id, *SuperBoostApprovalFor(*entry))) return std::nullopt;
  return entry->file.permissions;
}

std::vector<SuperBoostCommandRow> SuperBoostCommandsAt(const SuperBoostSnapshot& snapshot, const SuperBoostScriptGate& gate, std::string_view scheme,
                                                       std::string_view host, std::string_view path_and_query) {
  std::vector<SuperBoostCommandRow> rows;
  for (const SuperBoostEntry& entry : snapshot.boosts) {
    if (entry.file.world == config::BoostWorld::kMain || !SuperBoostScriptRunsAt(entry, gate, scheme, host, path_and_query, /*main_frame=*/true)) continue;
    for (const config::BoostCommand& command : entry.file.commands) {
      SuperBoostCommandRow row;
      row.id = config::BoostCommandId(entry.file.id, command.name);
      row.boost_id = entry.file.id;
      row.world_id = SuperBoostWorldId(entry.file.id, *SuperBoostApprovalFor(entry));
      row.name = command.name;
      row.title = command.title;
      row.boost_name = entry.status.name;
      rows.push_back(std::move(row));
    }
  }
  return rows;
}

std::vector<SuperBoostDefaultKey> SuperBoostDefaultKeys(const SuperBoostSnapshot& snapshot) {
  std::vector<SuperBoostDefaultKey> keys;
  for (const SuperBoostEntry& entry : snapshot.boosts) {
    if (!BoostRuns(entry) || !entry.has_script || !entry.script_problem.empty() || entry.file.world == config::BoostWorld::kMain) continue;
    for (const config::BoostCommand& command : entry.file.commands) {
      if (!command.key) continue;
      auto found = std::ranges::find(keys, *command.key, &SuperBoostDefaultKey::chord);
      if (found == keys.end()) found = keys.insert(keys.end(), SuperBoostDefaultKey{{}, *command.key});
      found->command_ids.push_back(config::BoostCommandId(entry.file.id, command.name));
    }
  }
  return keys;
}

std::string SuperBoostPickCommand(std::string_view target, const std::vector<SuperBoostCommandRow>& rows) {
  std::string picked;
  while (!target.empty()) {
    const size_t space = target.find(' ');
    const std::string_view id = target.substr(0, space);
    target = space == std::string_view::npos ? std::string_view() : target.substr(space + 1);
    if (std::ranges::find(rows, id, &SuperBoostCommandRow::id) == rows.end()) continue;
    if (!picked.empty()) return std::string();
    picked = std::string(id);
  }
  return picked;
}

}  // namespace crescent
