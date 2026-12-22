// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/mods_page.h"

#include <algorithm>

#include "native/core/config/history_match.h"
#include "native/core/config/mod_permissions.h"

namespace crescent::config {
namespace {

std::string AskKey(const CodeAsk& ask) {
  return std::to_string(static_cast<int>(ask.kind)) + "\x1f" + (ask.text.empty() ? ask.name : ask.text) + (ask.later ? "\x1flater" : "");
}

// "a", "a and b", "a, b and c". Every site: the person is told all of them.
std::string Sites(const std::vector<std::string>& hosts) {
  std::string out;
  for (size_t i = 0; i < hosts.size(); ++i) out += (i == 0 ? "" : i + 1 == hosts.size() ? " and " : ", ") + WholeCodeText(hosts[i]);
  return out;
}

std::string KindsOf(const std::vector<ModKind>& kinds) {
  std::string out;
  for (const ModKind kind : kinds) out += (out.empty() ? "" : ", ") + std::string(ModKindName(kind));
  return out;
}

}  // namespace

ModPageRow BuildModPageRow(const ModPageFacts& facts) {
  ModPageRow row;
  row.id = facts.id;
  const std::string name = facts.name.empty() ? facts.id : facts.name;
  // Every text that comes from the mod, its folder's name or a file goes through PrintableCodeText: one line, escaped, and bounded.
  row.title = PrintableCodeText(name) + (facts.version.empty() ? std::string() : " " + PrintableCodeText(facts.version));
  row.detail = PrintableCodeText(facts.id);
  if (const std::string kinds = KindsOf(facts.kinds); !kinds.empty()) row.detail += " · " + kinds;
  if (facts.on && facts.reads_history) row.detail += " · may read your history of its sites until you turn it off";
  row.state = PrintableCodeText(facts.status);
  row.problem = PrintableCodeText(facts.reason);
  row.switch_on = facts.on;
  row.review = facts.state == ModState::kChanged && !facts.held && !facts.hash.empty();
  if (facts.on) {
    row.switch_enabled = true;
  } else {
    // A changed mod goes through Review, which says what is new; its switch does nothing.
    row.switch_enabled = !facts.held && !facts.hash.empty() && facts.state != ModState::kChanged && facts.state != ModState::kNeedsNewer;
  }
  if (facts.held) row.problem = "A copy of this mod is being approved.";
  return row;
}

std::vector<std::string> ModAskKeys(const CodeItem& item) {
  std::vector<std::string> keys;
  for (const CodeAsk& ask : DescribeCodeItem(nullptr, item).asks) keys.push_back(AskKey(ask));
  return keys;
}

std::vector<std::string> ModHistorySentences(const std::vector<std::string>& permissions, const std::vector<std::string>& hosts) {
  std::vector<std::string> out;
  if (hosts.empty()) return out;
  for (const CrescentPermission& permission : kCrescentPermissions) {
    if (!permission.needs_sites || std::find(permissions.begin(), permissions.end(), permission.name) == permissions.end()) continue;
    std::string text(permission.sentence);
    if (const size_t at = text.find("%s"); at != std::string::npos) text.replace(at, 2, Sites(hosts));
    out.push_back(std::move(text));
  }
  return out;
}

ModHistoryAsk BuildHistoryAsk(std::string_view name, const std::vector<std::string>& optional, const std::vector<std::string>& hosts) {
  ModHistoryAsk ask;
  const std::vector<std::string> sentences = ModHistorySentences(optional, hosts);
  if (sentences.empty()) return ask;
  for (const CrescentPermission& permission : kCrescentPermissions) {
    if (permission.needs_sites && std::find(optional.begin(), optional.end(), permission.name) != optional.end()) ask.permissions.emplace_back(permission.name);
  }
  // The title stays short, whatever the mod's name and however many sites: all of that is in the body, which scrolls.
  ask.title = "Let this mod see your history?";
  ask.lines.push_back("“" + WholeCodeText(name) + "” wants to see your history on:");
  for (const std::string& host : hosts) ask.lines.push_back("  " + WholeCodeText(host));
  ask.lines.push_back("It asks to:");
  for (const std::string& sentence : sentences) ask.lines.push_back("  " + sentence);
  ask.lines.push_back("That covers the addresses under " + std::string(hosts.size() == 1 ? "that site" : "those sites") + " too, up to " + std::to_string(kModHistoryDays) + " days back.");
  ask.lines.push_back("It gets this from this computer only. Crescent does not send it anywhere, but a mod is a program: Crescent cannot promise what a mod does with what it reads.");
  ask.lines.push_back("Turning the mod off takes this back. What it already read stays with it.");
  return ask;
}

bool HoldsMoreThan(const std::vector<std::string>& now, const std::vector<std::string>& shown) {
  return std::any_of(now.begin(), now.end(), [&](const std::string& one) { return std::find(shown.begin(), shown.end(), one) == shown.end(); });
}

ModTurnOnView BuildTurnOnView(const ModReading& reading, const ModRecord* record, const std::vector<std::string>& stored) {
  ModTurnOnView view;
  view.stored = stored;
  if (!reading.ok || !reading.item || !reading.manifest || reading.hash.empty()) {
    view.error = reading.needs_newer ? "This mod needs a newer Crescent." : "This mod can't be loaded.";
    if (!reading.needs_newer) {
      const auto first = std::find_if(reading.problems.begin(), reading.problems.end(), [](const ModProblem& problem) { return !problem.warning; });
      if (first != reading.problems.end()) view.error = "This mod can't be loaded: " + PrintableCodeText(first->message) + ".";
    }
    return view;
  }
  const ModManifest& manifest = *reading.manifest;
  const CodePrompt prompt = DescribeCodeItem(nullptr, *reading.item);
  view.ok = true;
  view.hash = reading.hash;
  const std::string name = WholeCodeText(manifest.name.empty() ? manifest.id : manifest.name);
  view.title = "Turn on “" + name + "”?";
  view.kind_line = WholeCodeText(manifest.id) + " · in your mods folder · " + (manifest.version.empty() ? std::string() : "version " + WholeCodeText(manifest.version) + " · ") + prompt.size_text;
  const bool before = record != nullptr && !record->approved.empty();
  if (before && record->approved != reading.hash) {
    view.replaces_line = "This replaces what you turned on before under the same id (" + WholeCodeText(manifest.id) + "). It gets that mod's stored data.";
  }
  // Nothing is marked new on a record that kept no list: everything would be, and that says nothing.
  const bool mark = before && !record->asked.empty();
  bool optional_hosts = false;
  for (const CodeAsk& ask : prompt.asks) {
    optional_hosts = optional_hosts || (ask.later && ask.kind == CodeAskKind::kHost);
    const bool is_new = mark && std::find(record->asked.begin(), record->asked.end(), AskKey(ask)) == record->asked.end();
    const std::string line = (is_new ? "New: " : "") + WholeCodeText(ask.text.empty() ? ask.name : ask.text);
    if (!ask.later) {
      view.can.push_back(line);
    } else if (ask.kind == CodeAskKind::kCrescent || ask.kind == CodeAskKind::kHistory) {
      // The history ones are asked for when first needed (below); the others are never given.
      const CrescentPermission* permission = ask.kind == CodeAskKind::kCrescent ? FindCrescentPermission(ask.name) : nullptr;
      if (permission == nullptr || !permission->needs_sites) view.not_given.push_back(line);
    } else if (std::find(stored.begin(), stored.end(), ask.name) != stored.end()) {
      view.can.push_back(kModAllowedBefore + line);
    } else {
      view.later.push_back(line);
    }
  }
  view.history = ModHistorySentences(manifest.crescent_optional_permissions, manifest.history_hosts);
  // A site granted earlier under an optional pattern is stored as itself, not as the pattern, so it is shown as it is stored.
  if (optional_hosts) {
    for (const std::string& one : stored) {
      if (one.find("://") == std::string::npos && !one.starts_with("<")) continue;
      const bool asked = std::any_of(prompt.asks.begin(), prompt.asks.end(), [&](const CodeAsk& ask) { return ask.kind == CodeAskKind::kHost && ask.name == one; });
      if (!asked) view.can.push_back(kModAllowedBefore + WholeCodeText(one));
    }
  }
  return view;
}

std::string CheckGitUrl(std::string_view url) {
  constexpr std::string_view kScheme = "https://";
  if (url.size() > kMaxModSourceBytes) return "The address is too long.";
  if (!url.starts_with(kScheme)) return "Only an https address can be cloned.";
  for (const char c : url) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte >= 0x7f || c == '\\') return "The address holds a space, a control character or a character that is not plain ASCII.";
    if (c == '?' || c == '#') return "The address may not have a query or a fragment.";
  }
  const std::string_view rest = url.substr(kScheme.size());
  const std::string_view host = rest.substr(0, rest.find('/'));
  if (host.empty() || host.front() == '-' || host.front() == '.' || host.front() == ':') return "The address names no computer.";
  if (host.find('@') != std::string_view::npos) return "The address may not hold a user name or a password.";
  if (host.size() == rest.size() || rest.size() == host.size() + 1) return "The address names no repository.";
  return std::string();
}

std::string CheckModSource(std::string_view source, ModSourceKind* kind) {
  if (source.empty()) return "No folder or address was given.";
  if (source.find('\0') != std::string_view::npos || source.size() > kMaxModSourceBytes) return "The folder or address cannot be used.";
  if (source.find("://") != std::string_view::npos) {
    const std::string why = CheckGitUrl(source);
    if (why.empty()) *kind = ModSourceKind::kGit;
    return why;
  }
  if (source.front() != '/') return "Give a folder by its full path, or an https address.";
  *kind = ModSourceKind::kFolder;
  return std::string();
}

}  // namespace crescent::config
