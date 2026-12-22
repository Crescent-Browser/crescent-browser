// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/mods_state.h"

#include <algorithm>
#include <cstdint>

#include "native/core/config/migrations.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/mod_permissions.h"

namespace crescent::config {

namespace {

// Standard base64 with padding, as base::Base64Decode reads it. Nullopt-like: returns false for anything else.
bool DecodeBase64(std::string_view text, std::string* out) {
  if (text.empty() || text.size() % 4 != 0) return false;
  const auto value = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  out->clear();
  for (size_t i = 0; i < text.size(); i += 4) {
    const bool last = i + 4 == text.size();
    int quad[4];
    int padding = 0;
    for (size_t k = 0; k < 4; ++k) {
      const char c = text[i + k];
      if (c == '=') {
        if (!last || k < 2) return false;
        ++padding;
        quad[k] = 0;
      } else {
        if (padding > 0) return false;  // a digit after the padding
        quad[k] = value(c);
        if (quad[k] < 0) return false;
      }
    }
    const uint32_t group = (static_cast<uint32_t>(quad[0]) << 18) | (static_cast<uint32_t>(quad[1]) << 12) | (static_cast<uint32_t>(quad[2]) << 6) | static_cast<uint32_t>(quad[3]);
    out->push_back(static_cast<char>((group >> 16) & 0xFF));
    if (padding < 2) out->push_back(static_cast<char>((group >> 8) & 0xFF));
    if (padding < 1) out->push_back(static_cast<char>(group & 0xFF));
  }
  return true;
}

bool IsHash(std::string_view text) {
  if (text.size() != 64) return false;
  return std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

ModDecision Unreadable(const ModRecord* before, const ModRead& read, const ModEnvironment& environment) {
  // Nothing is known of what is in the folder: the record is not touched and a mod that runs goes on running. A failure to look is no reason to change anything.
  ModDecision decision;
  if (before != nullptr) decision.record = *before;
  decision.keep_record = before != nullptr;
  decision.state = ModState::kCannotLoad;
  decision.status = "Could not be read just now, so nothing was changed" + (read.reason.empty() ? std::string() : ": " + read.reason);
  decision.want_loaded = environment.running && decision.record.on && !environment.safe_mode;
  return decision;
}

}  // namespace

std::string ExtensionIdFromKey(std::string_view key) {
  std::string bytes;
  if (!DecodeBase64(key, &bytes)) return std::string();
  const std::string hex = Sha256Hex(bytes);
  std::string id;
  for (size_t i = 0; i < 32 && i < hex.size(); ++i) {
    const char c = hex[i];
    const int digit = c >= 'a' ? c - 'a' + 10 : c - '0';
    id.push_back(static_cast<char>('a' + digit));
  }
  return id;
}

std::string ModExtensionId(std::string_view mod_id) { return ExtensionIdFromKey(ModExtensionKey(mod_id)); }

bool IsStagedModExtension(const std::vector<std::string>& below_staging_root, std::string_view extension_id, std::string_view public_key) {
  if (below_staging_root.size() != 2) return false;
  const std::string& mod_id = below_staging_root[0];
  if (!IsModId(mod_id) || IsReservedModId(mod_id)) return false;
  if (!IsHash(below_staging_root[1])) return false;
  const std::string expected_key = ModExtensionKey(mod_id);
  if (public_key != expected_key) return false;
  const std::string expected_id = ExtensionIdFromKey(expected_key);
  return !expected_id.empty() && extension_id == expected_id;
}

namespace {

std::string Folded(const std::string& part) {
  std::string out = part;
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

}  // namespace

bool IsStagingPath(const std::vector<std::string>& components) {
  const std::string name = Folded(kStagedModsFolderName);
  return std::any_of(components.begin(), components.end(), [&](const std::string& part) { return Folded(part) == name; });
}

std::string_view ModStateName(ModState state) {
  switch (state) {
    case ModState::kOff: return "off";
    case ModState::kOn: return "on";
    case ModState::kChanged: return "changed";
    case ModState::kCannotLoad: return "cannot_load";
    case ModState::kNeedsNewer: return "needs_newer";
    case ModState::kHeldBack: return "held_back";
  }
  return "off";
}

ModDecision DecideMod(const ModRecord* before, const ModRead& read, const ModEnvironment& environment) {
  ModDecision decision;
  const ModRecord record = before != nullptr ? *before : ModRecord();
  decision.record = record;
  decision.keep_record = before != nullptr;

  if (read.kind == ModReadKind::kGone) {
    decision.keep_record = false;
    decision.record = ModRecord();
    decision.state = ModState::kOff;
    decision.status = "Removed from the mods folder";
    decision.unload = true;
    decision.uninstall = true;
    decision.remove_staged = true;
    return decision;
  }
  if (!environment.regular_profile) {
    decision.state = ModState::kOff;
    decision.status = "Mods do not run in private or Guest windows";
    decision.unload = true;
    return decision;
  }
  if (read.kind == ModReadKind::kUnreadable) return Unreadable(before, read, environment);

  if (read.kind == ModReadKind::kNeedsNewer || read.kind == ModReadKind::kInvalid) {
    // What the folder holds now is not something that can run, so what ran is turned off. What was approved is kept: when the folder is right again, the person is asked.
    decision.state = read.kind == ModReadKind::kNeedsNewer ? ModState::kNeedsNewer : ModState::kCannotLoad;
    decision.status = read.kind == ModReadKind::kNeedsNewer ? kModNeedsNewerStatus : "Can't be loaded: " + read.reason;
    decision.unload = true;
    if (record.on) {
      decision.record = DecideTurnOff(&decision.record);
      decision.turned_off = true;
    }
    decision.keep_record = !decision.record.Empty();
    return decision;
  }

  // A valid mod.
  if (record.on && record.approved == read.hash) {
    if (!read.staged_ok) {
      decision.state = ModState::kCannotLoad;
      decision.status = "Can't be loaded: its copy could not be made" + (read.stage_error.empty() ? std::string() : ": " + read.stage_error);
      decision.unload = true;
    } else if (environment.safe_mode) {
      decision.state = ModState::kHeldBack;
      decision.status = kModHeldBackStatus;
      decision.unload = true;
    } else {
      decision.state = ModState::kOn;
      decision.status = kModOnStatus;
      decision.want_loaded = true;
    }
    decision.record.changed.clear();
    return decision;
  }
  if (record.on) {
    // On, and the folder is not what the person turned on: nothing but the person's click lets other code run.
    decision.record = DecideTurnOff(&decision.record);
    decision.record.changed = read.hash;
    decision.state = ModState::kChanged;
    decision.status = kModChangedStatus;
    decision.unload = true;
    decision.turned_off = true;
    return decision;
  }
  decision.unload = true;
  if (!record.approved.empty() && record.approved != read.hash) {
    decision.record.changed = read.hash;
    decision.state = ModState::kChanged;
    decision.status = kModChangedStatus;
  } else {
    decision.record.changed.clear();
    decision.state = ModState::kOff;
    decision.status = kModOffStatus;
  }
  decision.keep_record = !decision.record.Empty();
  return decision;
}

ModHolds::ModHolds() = default;
ModHolds::~ModHolds() = default;
void ModHolds::Approving(const std::string& id) { approving_.insert(id); }
void ModHolds::Ended(const std::string& id, bool record_left) {
  approving_.erase(id);
  if (record_left) {
    unsettled_.insert(id);
  } else {
    unsettled_.erase(id);
  }
}
void ModHolds::Recovered(const std::vector<std::string>& stuck, bool whole) {
  if (whole) unsettled_.clear();
  unsettled_.insert(stuck.begin(), stuck.end());
}
bool ModHolds::Held(const std::string& id) const { return approving_.contains(id) || unsettled_.contains(id); }
std::vector<std::string> ModHolds::All() const {
  std::set<std::string> all = approving_;
  all.insert(unsettled_.begin(), unsettled_.end());
  return std::vector<std::string>(all.begin(), all.end());
}

TurnOnDecision DecideTurnOn(const ModRecord* before, const ModRead& read, std::string_view shown_hash, const ModEnvironment& environment) {
  TurnOnDecision decision;
  if (!environment.regular_profile) {
    decision.refusal = "Mods do not run in private or Guest windows.";
    return decision;
  }
  if (read.kind != ModReadKind::kValid) {
    decision.refusal = read.kind == ModReadKind::kNeedsNewer ? "This mod needs a newer Crescent." : "This mod can't be loaded" + (read.reason.empty() ? std::string(".") : ": " + read.reason + ".");
    return decision;
  }
  if (shown_hash.empty() || shown_hash != read.hash) {
    decision.refusal = "The mod changed after it was shown to you, so it was not turned on. Look at it again.";
    return decision;
  }
  if (!read.staged_ok) {
    decision.refusal = "The mod's copy could not be made" + (read.stage_error.empty() ? std::string(".") : ": " + read.stage_error + ".");
    return decision;
  }
  decision.ok = true;
  decision.record = before != nullptr ? *before : ModRecord();
  decision.record.on = true;
  decision.record.approved = read.hash;
  decision.record.grant = read.permissions_hash;
  decision.record.asked = read.asks;
  decision.record.changed.clear();
  // Each turn-on starts with nothing of the history allowed: it is asked for again when first needed.
  decision.record.granted.clear();
  decision.record.granted_for.clear();
  return decision;
}

ModRecord DecideTurnOff(const ModRecord* before) {
  ModRecord record = before != nullptr ? *before : ModRecord();
  record.on = false;
  record.granted.clear();
  record.granted_for.clear();
  return record;
}

std::vector<std::string> GrantedHistory(const ModRecord* record, std::string_view content_hash) {
  if (record == nullptr || !record->on || content_hash.empty() || record->approved != content_hash || record->granted_for != content_hash) return {};
  return record->granted;
}

std::optional<ModRecord> DecideGrant(const ModRecord* record, std::string_view shown_hash, const std::vector<std::string>& permissions) {
  if (record == nullptr || !record->on || shown_hash.empty() || record->approved != shown_hash) return std::nullopt;
  ModRecord next = *record;
  next.granted = GrantedHistory(record, shown_hash);
  next.granted_for = std::string(shown_hash);
  for (const std::string& name : permissions) {
    const CrescentPermission* permission = FindCrescentPermission(name);
    if (permission == nullptr || !permission->needs_sites) continue;
    if (std::find(next.granted.begin(), next.granted.end(), name) == next.granted.end()) next.granted.push_back(name);
  }
  return next;
}

OutsideDecision DecideOutside(const ModRecord* record, OutsideEvent event, bool from_approved_copy, bool safe_mode) {
  OutsideDecision decision;
  const bool on = record != nullptr && record->on;
  switch (event) {
    case OutsideEvent::kDisabled:
    case OutsideEvent::kUninstalled:
      // The person turned it off (or removed it) in the extensions page. Their choice is kept; nothing turns it on again.
      decision.record_off = on;
      break;
    case OutsideEvent::kEnabled:
    case OutsideEvent::kLoaded:
    case OutsideEvent::kReloaded:
      // Running without the person's click in Crescent's window, or from a copy that is not the one they turned on: turned off again. Otherwise it runs from the staged
      // copy, which may have been written to since: it is read back.
      if (!on || safe_mode || !from_approved_copy) {
        decision.disable_again = true;
      } else {
        decision.verify = true;
      }
      break;
  }
  return decision;
}

}  // namespace crescent::config
