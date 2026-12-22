// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/history_match.h"

#include <algorithm>

namespace crescent::config {

namespace {

struct Address {
  bool https = false;
  std::string host;
  std::string port;  // empty for the scheme's own
  std::string path;  // "/" at least
  std::string query;
  std::string fragment;
  bool has_query = false;
  bool has_fragment = false;
};

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string Lowered(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), Lower);
  return out;
}

std::optional<Address> Parse(std::string_view url) {
  for (const char c : url) {
    const auto byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte == 0x7f) return std::nullopt;
  }
  const size_t colon = url.find("://");
  if (colon == std::string_view::npos) return std::nullopt;
  const std::string scheme = Lowered(url.substr(0, colon));
  if (scheme != "http" && scheme != "https") return std::nullopt;
  Address out;
  out.https = scheme == "https";
  std::string_view rest = url.substr(colon + 3);
  const size_t end = rest.find_first_of("/?#");
  std::string_view authority = rest.substr(0, end);
  rest = end == std::string_view::npos ? std::string_view() : rest.substr(end);
  // A user name or password, an address in brackets and a backslash are doubt.
  if (authority.find_first_of("@[]\\") != std::string_view::npos) return std::nullopt;
  if (const size_t port = authority.find(':'); port != std::string_view::npos) {
    const std::string_view digits = authority.substr(port + 1);
    if (!std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) return std::nullopt;
    if (digits != (out.https ? "443" : "80")) out.port = std::string(digits);
    authority = authority.substr(0, port);
  }
  out.host = Lowered(authority);
  while (!out.host.empty() && out.host.back() == '.') out.host.pop_back();
  if (out.host.empty()) return std::nullopt;
  if (const size_t hash = rest.find('#'); hash != std::string_view::npos) {
    out.has_fragment = true;
    out.fragment = std::string(rest.substr(hash + 1));
    rest = rest.substr(0, hash);
  }
  if (const size_t mark = rest.find('?'); mark != std::string_view::npos) {
    out.has_query = true;
    out.query = std::string(rest.substr(mark + 1));
    rest = rest.substr(0, mark);
  }
  out.path = rest.empty() ? "/" : std::string(rest);
  return out;
}

bool IsVideoId(std::string_view id) {
  return id.size() == 11 && std::ranges::all_of(id, [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; });
}

// `text` with every %XX that stands for an unreserved character (RFC 3986, 2.3) written as that character. Other escapes stay.
std::string Unreserved(std::string_view text) {
  const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : Lower(c) >= 'a' && Lower(c) <= 'f' ? Lower(c) - 'a' + 10 : -1; };
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '%' && i + 2 < text.size() && digit(text[i + 1]) >= 0 && digit(text[i + 2]) >= 0) {
      const char c = static_cast<char>(digit(text[i + 1]) * 16 + digit(text[i + 2]));
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') {
        out += c;
        i += 2;
        continue;
      }
    }
    out += text[i];
  }
  return out;
}

// The id of the video an address of YouTube names, or none.
std::optional<std::string> VideoId(const std::string& site, const Address& address) {
  if (!address.port.empty()) return std::nullopt;
  const std::string_view path = address.path;
  if (site == "youtu.be") {
    const std::string_view id = path.substr(1);
    return IsVideoId(id) ? std::optional<std::string>(id) : std::nullopt;
  }
  if (site != "youtube.com") return std::nullopt;
  for (const std::string_view prefix : {"/shorts/", "/live/"}) {
    if (path.starts_with(prefix)) {
      const std::string_view id = path.substr(prefix.size());
      return IsVideoId(id) ? std::optional<std::string>(id) : std::nullopt;
    }
  }
  if (path != "/watch") return std::nullopt;
  std::optional<std::string> video;
  std::string_view query = address.query;
  while (!query.empty()) {
    const size_t amp = query.find('&');
    const std::string pair = Unreserved(query.substr(0, amp));
    query = amp == std::string_view::npos ? std::string_view() : query.substr(amp + 1);
    if (!pair.starts_with("v=")) continue;
    if (video) return std::nullopt;  // two names: which one plays is not said
    video = pair.substr(2);
  }
  return video && IsVideoId(*video) ? video : std::nullopt;
}

}  // namespace

std::string HistorySite(std::string_view host) {
  std::string site = Lowered(host);
  while (!site.empty() && site.back() == '.') site.pop_back();
  // "www.com" is a site, not "com".
  if (site.starts_with("www.") && site.find('.', 4) != std::string::npos) site.erase(0, 4);
  if (site == "m.youtube.com") site = "youtube.com";
  return site;
}

std::optional<std::string> WebHost(std::string_view url) {
  const std::optional<Address> address = Parse(url);
  return address ? std::optional<std::string>(address->host) : std::nullopt;
}

std::optional<std::string> WatchKey(std::string_view url) {
  const std::optional<Address> address = Parse(url);
  if (!address) return std::nullopt;
  const std::string site = HistorySite(address->host);
  if (const std::optional<std::string> video = VideoId(site, *address)) return "yt:" + *video;
  std::string key = site + (address->port.empty() ? "" : ":" + address->port) + address->path;
  if (address->has_query) key += "?" + address->query;
  if (address->has_fragment && (address->fragment.starts_with("/") || address->fragment.starts_with("!"))) key += "#" + address->fragment;
  return key;
}

std::vector<std::string> HistorySitesFor(std::string_view feed_host) {
  const std::string site = HistorySite(feed_host);
  if (site.empty()) return {};
  if (site == "youtube.com" || site == "youtu.be") return {"youtu.be", "youtube.com"};
  return {site};
}

std::vector<std::string> UnwatchedHistoryHosts(const PageFile& file) {
  std::vector<std::string> hosts;
  for (const PageSection& section : file.sections) {
    if (section.kind != SectionKind::kUnwatched) continue;
    for (std::string& site : HistorySitesFor(section.host)) hosts.push_back(std::move(site));
  }
  std::ranges::sort(hosts);
  const auto repeated = std::ranges::unique(hosts);
  hosts.erase(repeated.begin(), repeated.end());
  return hosts;
}

bool HistoryAgreementStands(const std::vector<std::string>& agreed, const std::vector<std::string>& current) { return !current.empty() && agreed == current; }

bool IsOnHistorySites(std::string_view url, const std::vector<std::string>& sites) {
  const std::optional<std::string> host = WebHost(url);
  return host && std::ranges::find(sites, HistorySite(*host)) != sites.end();
}

bool IsHostOrUnder(std::string_view host, std::string_view site) {
  if (site.empty()) return false;
  if (host == site) return true;
  return host.size() > site.size() && host.ends_with(site) && host[host.size() - site.size() - 1] == '.';
}

bool IsModHistoryAddress(std::string_view url, const std::vector<std::string>& history_hosts) {
  if (url.size() > kMaxModHistoryUrlBytes) return false;
  const std::optional<std::string> host = WebHost(url);
  return host && std::ranges::any_of(history_hosts, [&](const std::string& site) { return IsHostOrUnder(*host, site); });
}

}  // namespace crescent::config
