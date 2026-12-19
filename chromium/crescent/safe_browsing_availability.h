// Copyright 2026 Crescent Authors. MIT License.
// Where Safe Browsing's threat lists come from in this build, and what that
// allows:
// - Crescent's proxy (packages/safe-browsing): list updates and hash lookups
//   (Chromium's v4 protocol) go to Crescent's server, which answers from
//   Google Cloud Web Risk. The browser sends no Google key, and Google never
//   sees the person's address. Standard protection only: pages and download
//   addresses are checked against the malware, phishing and unwanted-software
//   lists. Nothing else goes to Google: no download or password checks, no
//   reports, no Enhanced protection, which all need Google's own services.
// - A Google API key given at run time (the GOOGLE_API_KEY environment
//   variable, for development): Chromium's own Safe Browsing, unchanged.
//   Crescent builds carry no key (tools/chromium-args.gn).
// - Neither: Safe Browsing is reported as off everywhere instead of showing
//   protection that is not there. The stored choice is left untouched.
#pragma once

#include <string>
#include <string_view>

#include "base/command_line.h"
#include "base/no_destructor.h"
#include "google_apis/google_api_keys.h"
#include "url/gurl.h"

namespace crescent {

inline constexpr char kProductionSafeBrowsingProxy[] =
    "https://safebrowsing.crescentbrowser.com/v4";
inline constexpr char kDevelopmentSafeBrowsingProxy[] =
    "https://safebrowsing-dev.crescentbrowser.com/v4";
#if defined(OFFICIAL_BUILD)
inline constexpr bool kOfficialBuild = true;
#else
inline constexpr bool kOfficialBuild = false;
#endif
// The proxy a build uses unless told otherwise. Releases are official builds
// and use production; every other build uses dev, so development never counts
// towards production's lookups (each proxy keeps its own count and budget).
constexpr const char* DefaultSafeBrowsingProxy(bool official_build) {
  return official_build ? kProductionSafeBrowsingProxy
                        : kDevelopmentSafeBrowsingProxy;
}
// --crescent-safe-browsing-proxy=<prefix> chooses another: either one above,
// one on this computer for tests (http://localhost:<port>/v4 or 127.0.0.1), or
// "off" for none. Anything else also means none.
inline constexpr char kSafeBrowsingProxySwitch[] =
    "crescent-safe-browsing-proxy";

// A valid proxy prefix, or empty.
inline std::string ParseSafeBrowsingProxy(std::string_view text) {
  const GURL url{std::string(text)};
  if (!url.is_valid() || url.has_username() || url.has_password() ||
      url.has_query() || url.has_ref() || url.path() != "/v4") {
    return {};
  }
  if (url.host() == "localhost" || url.host() == "127.0.0.1") {
    return url.SchemeIs("http") || url.SchemeIs("https") ? url.spec()
                                                          : std::string();
  }
  return url.spec() == kProductionSafeBrowsingProxy ||
                 url.spec() == kDevelopmentSafeBrowsingProxy
             ? url.spec()
             : std::string();
}

// The proxy prefix a command line chooses (see the switch above).
inline std::string SafeBrowsingProxyFor(const base::CommandLine& command_line) {
  if (command_line.HasSwitch(kSafeBrowsingProxySwitch)) {
    return ParseSafeBrowsingProxy(
        command_line.GetSwitchValueASCII(kSafeBrowsingProxySwitch));
  }
  return DefaultSafeBrowsingProxy(kOfficialBuild);
}

// The prefix Safe Browsing's v4 requests go to, or empty for Google's own.
// Read once per process.
inline const std::string& SafeBrowsingProxyPrefix() {
  static const base::NoDestructor<std::string> prefix(
      SafeBrowsingProxyFor(*base::CommandLine::ForCurrentProcess()));
  return *prefix;
}

inline bool SafeBrowsingProxyConfigured() {
  return !SafeBrowsingProxyPrefix().empty();
}

// Whether Safe Browsing can protect anyone in this build.
inline bool SafeBrowsingAvailable() {
  return SafeBrowsingProxyConfigured() || google_apis::HasAPIKeyConfigured();
}

// Chromium's Safe Browsing services that talk to Google itself with Google's
// key: download and password checks, reports, the phishing classifier's
// requests, Enhanced protection. Never alongside the proxy.
inline bool GoogleSafeBrowsingServicesAvailable() {
  return !SafeBrowsingProxyConfigured() && google_apis::HasAPIKeyConfigured();
}

}  // namespace crescent
