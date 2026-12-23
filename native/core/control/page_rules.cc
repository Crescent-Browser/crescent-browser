// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/page_rules.h"

#include <algorithm>
#include <array>
#include <optional>

#include "native/core/control/capabilities.h"

namespace crescent::control {

namespace {

// Alphabetical: what the read verbs and the verbs that act send, and no other. Every one is called from page_reader.cc or page_act.cc, and the test
// in control_test.cc and read_test.cc spells the list out again.
constexpr auto kPageCdpMethods = std::to_array<std::string_view>({
    "Accessibility.getFullAXTree",       // snapshot
    "DOM.focus",                         // the acts: the keyboard is put in a field
    "DOM.getNodeForLocation",            // the acts: what the browser's own hit test finds under a point, closed shadow roots and frames included
    "DOM.resolveNode",                   // a ref, or an element found by a selector, as an object of the isolated world
    "DOM.scrollIntoViewIfNeeded",        // the acts: an element is brought on screen
    "Input.dispatchKeyEvent",            // press and type
    "Input.dispatchMouseEvent",          // click, dblclick, hover, check and the wheel
    "Input.insertText",                  // fill
    "Page.captureScreenshot",            // screenshot
    "Page.createIsolatedWorld",          // where the fixed functions run
    "Page.getLayoutMetrics",             // screenshot --full: how large the page is
    "Runtime.callFunctionOn",            // the fixed functions of page_read.cc and page_act.cc
    "Runtime.evaluate",                  // eval, in a throwaway session alone: page_devtools_client.cc refuses it for a page of any other context
    "Runtime.releaseObjectGroup",        // lets go of the objects a read made
});

// An origin as NormalizeSite writes it, taken apart.
struct Origin {
  std::string scheme;
  std::string host;  // without the dot a fully written name may end with
  int port = 0;
};

std::optional<Origin> OriginOf(std::string_view address) {
  const std::optional<std::string> site = NormalizeSite(address);
  if (!site) return std::nullopt;
  const size_t scheme_end = site->find("://");
  Origin origin;
  origin.scheme = site->substr(0, scheme_end);
  std::string_view rest = std::string_view(*site).substr(scheme_end + 3);
  // The port is what follows the last ":" outside an IPv6 literal's brackets.
  const size_t colon = rest.rfind(':');
  const size_t bracket = rest.rfind(']');
  origin.port = origin.scheme == "http" ? 80 : 443;
  if (colon != std::string_view::npos && (bracket == std::string_view::npos || colon > bracket)) {
    origin.port = 0;
    for (const char c : rest.substr(colon + 1)) origin.port = origin.port * 10 + (c - '0');
    rest = rest.substr(0, colon);
  }
  while (rest.ends_with('.')) rest.remove_suffix(1);
  origin.host = std::string(rest);
  return origin;
}

// Whether the host names this computer, or an address of a network only its neighbours reach: where a Hub of this computer answers.
bool IsNearbyHost(std::string_view host) {
  if (host == "localhost" || host.ends_with(".localhost") || host.ends_with(".local") || host.starts_with("[")) return true;
  // A numeric IPv4 address of the ranges RFC 1918, RFC 6598, loopback and link-local.
  std::array<int, 4> part{};
  size_t at = 0;
  for (size_t i = 0; i < part.size(); ++i) {
    size_t digits = 0;
    while (at < host.size() && host[at] >= '0' && host[at] <= '9' && digits < 3) {
      part[i] = part[i] * 10 + (host[at] - '0');
      ++at;
      ++digits;
    }
    if (digits == 0 || part[i] > 255) return false;
    if (i + 1 < part.size()) {
      if (at >= host.size() || host[at] != '.') return false;
      ++at;
    }
  }
  if (at != host.size()) return false;
  const int a = part[0];
  const int b = part[1];
  return a == 0 || a == 10 || a == 127 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) || (a == 169 && b == 254) || (a == 100 && b >= 64 && b < 128);
}

}  // namespace

std::span<const std::string_view> PageCdpMethods() { return kPageCdpMethods; }

bool IsAllowedPageCdpMethod(std::string_view method) {
  const std::span<const std::string_view> allowed = PageCdpMethods();
  return std::find(allowed.begin(), allowed.end(), method) != allowed.end();
}

bool MayAttachToPage(std::string_view address, bool webui, const PageRefusals& refused) {
  if (webui) return false;
  const std::optional<Origin> origin = OriginOf(address);
  if (!origin) return false;
  for (const std::string& text : refused.origins) {
    const std::optional<Origin> other = OriginOf(text);
    // By host alone: the service's pages are refused over either scheme and on any port.
    if (other && other->host == origin->host) return false;
  }
  return !(refused.hub_port > 0 && origin->port == refused.hub_port && IsNearbyHost(origin->host));
}

}  // namespace crescent::control
