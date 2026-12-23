// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_rules_hook.h"

namespace crescent {
namespace {
DownloadRulesHook* g_hook = nullptr;
}  // namespace

DownloadRulesHook* GetDownloadRulesHook() {
  return g_hook;
}

void SetDownloadRulesHook(DownloadRulesHook* hook) {
  g_hook = hook;
}

}  // namespace crescent
