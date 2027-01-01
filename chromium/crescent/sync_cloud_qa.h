// Copyright 2026 Crescent Authors. MIT License.
// The sync service a browser talks to for an accounts service: the deployed pair of cloud_endpoints.h, and, for a test run on Windows, a server on this computer
// (tools/windows-cloud-sync-qa.mjs). Included by browser code only.
#ifndef CRESCENT_SYNC_CLOUD_QA_H_
#define CRESCENT_SYNC_CLOUD_QA_H_

#include <optional>
#include <string>

#include "build/build_config.h"
#include "crescent/cloud_endpoints.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_WIN) && !defined(OFFICIAL_BUILD)
#include "base/command_line.h"
#include "crescent/sync_qa_run.h"
#endif

namespace crescent::cloud {

inline std::optional<std::string> SyncServiceOrigin(const GURL& accounts_origin) {
#if BUILDFLAG(IS_WIN) && !defined(OFFICIAL_BUILD)
  // --crescent-sync-origin-qa=http://127.0.0.1:<port>: only in a test run (sync_qa_run.h), and only beside an accounts service that is on this computer too, so that no
  // deployed account is ever sent to a sync service of somebody's choosing.
  constexpr char kSwitch[] = "crescent-sync-origin-qa";
  if (IsLoopbackHost(accounts_origin.host()) && SyncQaRun(kSwitch)) {
    const GURL test(base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(kSwitch));
    if (IsTestSyncEndpoint(test) && test.SchemeIs("http") && test == test.DeprecatedGetOriginAsURL()) return test.spec();
    return std::nullopt;
  }
#endif
  const auto deployed = HostedSyncOrigin(accounts_origin);
  if (!deployed) return std::nullopt;
  return std::string(*deployed);
}

}  // namespace crescent::cloud

#endif  // CRESCENT_SYNC_CLOUD_QA_H_
