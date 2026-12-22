// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/mod_api_refusals.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace crescent::config {

ModRefusalLog::ModRefusalLog() = default;
ModRefusalLog::~ModRefusalLog() = default;

void ModRefusalLog::Record(std::string_view mod_id, std::string_view method, const ModApiVerdict& verdict, int64_t now_ms) {
  if (verdict.allowed) return;
  Store(mod_id, method, ModApiRefusalCode(verdict.refusal), verdict.permission, now_ms);
}

void ModRefusalLog::Store(std::string_view mod_id, std::string_view method, std::string_view code, std::string_view permission, int64_t now_ms) {
  if (mod_id.empty()) return;
  auto found = by_mod_.find(mod_id);
  if (found == by_mod_.end()) {
    if (by_mod_.size() >= kModRefusalMods) return;
    found = by_mod_.emplace(std::string(mod_id), std::vector<ModRefusalRecord>()).first;
  }
  std::vector<ModRefusalRecord>& records = found->second;
  if (records.size() >= kModRefusalsPerMod) records.erase(records.begin());
  ModRefusalRecord record;
  record.method = std::string(method);
  record.code = std::string(code);
  record.permission = std::string(permission);
  record.time_ms = now_ms;
  records.push_back(std::move(record));
  if (changed_) changed_();
}

ModRefusalParts ModApiRefusalParts(std::string_view message) {
  ModRefusalParts parts;
  size_t at = 0;
  while (at < message.size() && ((message[at] >= 'A' && message[at] <= 'Z') || message[at] == '_')) ++at;
  if (at == 0 || at >= message.size()) return parts;
  size_t after = at;
  std::string permission;
  if (message[at] == '(') {
    const size_t close = message.find(')', at);
    if (close == std::string_view::npos || close == at + 1) return parts;
    for (size_t i = at + 1; i < close; ++i) {
      if (!((message[i] >= 'a' && message[i] <= 'z') || message[i] == '.')) return parts;
    }
    permission = std::string(message.substr(at + 1, close - at - 1));
    after = close + 1;
  }
  if (message.substr(after, 2) != ": ") return parts;
  parts.code = std::string(message.substr(0, at));
  parts.permission = std::move(permission);
  return parts;
}

void ModRefusalLog::RecordFailure(std::string_view mod_id, std::string_view method, std::string_view message, int64_t now_ms) {
  const ModRefusalParts parts = ModApiRefusalParts(message);
  if (parts.code.empty() || mod_id.empty()) return;
  Store(mod_id, method, parts.code, parts.permission, now_ms);
}

std::vector<ModRefusalRecord> ModRefusalLog::Recent(std::string_view mod_id) const {
  const auto found = by_mod_.find(mod_id);
  return found == by_mod_.end() ? std::vector<ModRefusalRecord>() : found->second;
}

void ModRefusalLog::Forget(std::string_view mod_id) {
  const auto found = by_mod_.find(mod_id);
  if (found != by_mod_.end()) by_mod_.erase(found);
}

ModActionLimit::ModActionLimit() = default;
ModActionLimit::~ModActionLimit() = default;

void ModActionLimit::Prune(int64_t now_ms) {
  for (auto at = by_mod_.begin(); at != by_mod_.end();) {
    std::vector<int64_t>& times = at->second;
    times.erase(times.begin(), std::ranges::find_if(times, [now_ms](int64_t then) { return now_ms - then < kModActionWindowMs; }));
    at = times.empty() ? by_mod_.erase(at) : std::next(at);
  }
}

bool ModActionLimit::Allows(std::string_view mod_id, int64_t now_ms) {
  if (mod_id.empty()) return false;
  Prune(now_ms);
  const auto found = by_mod_.find(mod_id);
  return found == by_mod_.end() ? by_mod_.size() < kModRefusalMods : found->second.size() < kModActionsPerWindow;
}

void ModActionLimit::Count(std::string_view mod_id, int64_t now_ms) {
  if (!Allows(mod_id, now_ms)) return;
  by_mod_[std::string(mod_id)].push_back(now_ms);
}

}  // namespace crescent::config
