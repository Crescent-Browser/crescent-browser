// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/site_icon_fetch.h"

#include <algorithm>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/time/time.h"
#include "crescent/import_icon_policy.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "net/url_request/redirect_info.h"
#include "services/data_decoder/public/cpp/decode_image.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/client_security_state.mojom.h"
#include "services/network/public/mojom/fetch_api.mojom.h"
#include "services/network/public/mojom/ip_address_space.mojom.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "ui/gfx/geometry/size.h"
#include "url/gurl.h"

namespace crescent {
namespace {

constexpr size_t kAtOnce = 16;
constexpr size_t kMaxBytes = 256 * 1024;
constexpr int kSide = 32;
constexpr base::TimeDelta kOneSite = base::Seconds(6);
constexpr base::TimeDelta kAllSites = base::Seconds(20);

constexpr net::NetworkTrafficAnnotationTag kSiteIconTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("crescent_imported_site_icon", R"(
      semantics {
        sender: "Crescent Browser Import"
        description:
          "Asks a site for its icon (/favicon.ico), for a page the user just "
          "imported from another browser that kept no icon for it, so the "
          "page shows its icon in the sidebar before it is opened."
        trigger: "The user imports tabs from another browser."
        data: "None. Cookies, credentials and a referrer are not sent."
        destination: OTHER
        destination_other: "The sites of the imported pages."
      }
      policy {
        cookies_allowed: NO
        setting: "Import without open tabs and pinned pages."
        policy_exception_justification: "Not implemented."
      })");

}  // namespace

SiteIconFetch::SiteIconFetch(scoped_refptr<network::SharedURLLoaderFactory> factory, const std::set<std::string>& addresses, Done done)
    : factory_(std::move(factory)), waiting_(addresses.begin(), addresses.end()), done_(std::move(done)) {
  if (waiting_.size() > kMaxImportedSiteIcons) waiting_.resize(kMaxImportedSiteIcons);
  std::ranges::reverse(waiting_);  // (taken from the back)
}

SiteIconFetch::~SiteIconFetch() = default;

void SiteIconFetch::Start() {
  deadline_.Start(FROM_HERE, kAllSites, base::BindOnce(&SiteIconFetch::Finish, base::Unretained(this)));
  Next();
}

void SiteIconFetch::Next() {
  while (running_.size() < kAtOnce && !waiting_.empty()) {
    const std::string address = std::move(waiting_.back());
    waiting_.pop_back();
    auto request = std::make_unique<network::ResourceRequest>();
    request->url = GURL(address);
    request->credentials_mode = network::mojom::CredentialsMode::kOmit;
    // Asked as a public site would ask: a name that leads to this computer or the local network is refused by the network service once it knows the address.
    request->trusted_params.emplace();
    request->trusted_params->client_security_state = network::mojom::ClientSecurityState::New();
    request->trusted_params->client_security_state->ip_address_space = network::mojom::IPAddressSpace::kPublic;
    request->trusted_params->client_security_state->local_network_access_request_policy = network::mojom::LocalNetworkAccessRequestPolicy::kBlock;
    auto loader = network::SimpleURLLoader::Create(std::move(request), kSiteIconTrafficAnnotation);
    loader->SetTimeoutDuration(kOneSite);
    loader->SetOnRedirectCallback(base::BindRepeating(
        [](base::WeakPtr<SiteIconFetch> self, const std::string& address, const GURL& from, const net::RedirectInfo& redirect, const network::mojom::URLResponseHead& head,
           std::vector<std::string>* removed_headers) {
          if (self) self->Redirected(address, redirect.new_url);
        },
        weak_.GetWeakPtr(), address));
    auto* started = loader.get();
    running_[address] = std::move(loader);
    started->DownloadToString(factory_.get(), base::BindOnce(&SiteIconFetch::Loaded, weak_.GetWeakPtr(), address), kMaxBytes);
  }
  if (running_.empty()) Finish();
}

void SiteIconFetch::Redirected(const std::string& address, const GURL& to) {
  if (!MayFollowIconRedirect(to)) Over(address);  // (its loader goes: the redirect is not followed)
}

void SiteIconFetch::Loaded(const std::string& address, std::optional<std::string> body) {
  if (!body || body->empty()) {
    Over(address);
    return;
  }
  data_decoder::DecodeImage(&decoder_, base::as_byte_span(*body), data_decoder::mojom::ImageCodec::kDefault, /*shrink_to_fit=*/true,
                            /*max_size_in_bytes=*/kSide * kSide * 4 * 16, gfx::Size(kSide, kSide),
                            base::BindOnce(&SiteIconFetch::Decoded, weak_.GetWeakPtr(), address));
}

void SiteIconFetch::Decoded(const std::string& address, const SkBitmap& bitmap) {
  if (!bitmap.isNull() && bitmap.width() > 0 && bitmap.height() > 0 && bitmap.width() <= 128 && bitmap.height() <= 128) found_[address] = bitmap;
  Over(address);
}

void SiteIconFetch::Over(const std::string& address) {
  running_.erase(address);
  Next();
}

void SiteIconFetch::Finish() {
  deadline_.Stop();
  weak_.InvalidateWeakPtrs();
  running_.clear();
  waiting_.clear();
  if (done_) std::move(done_).Run(std::move(found_));  // (may delete this)
}

}  // namespace crescent
