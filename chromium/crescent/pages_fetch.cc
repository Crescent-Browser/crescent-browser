// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/pages_fetch.h"

#include <algorithm>
#include <optional>
#include <string_view>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "net/base/ip_address.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/base/proxy_chain.h"
#include "net/http/http_request_headers.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "net/url_request/redirect_info.h"
#include "net/url_request/referrer_policy.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/cpp/url_loader_completion_status.h"
#include "services/network/public/mojom/client_security_state.mojom.h"
#include "services/network/public/mojom/fetch_api.mojom.h"
#include "services/network/public/mojom/ip_address_space.mojom.h"
#include "services/network/public/mojom/url_loader_factory.mojom.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "url/gurl.h"
#include "url/origin.h"
#include <native/core/config/pages_feed.h>
#include <native/core/config/pages_map.h>
#include <native/core/config/pages_net.h>
#include <native/core/config/secrets.h>

namespace crescent {

namespace {

// The bytes of answers that are kept for a minute, in all.
constexpr size_t kMaxKeptBytes = 8u * 1024 * 1024;

constexpr net::NetworkTrafficAnnotationTag kPagesTrafficAnnotation = net::DefineNetworkTrafficAnnotation("crescent_page_section", R"(
      semantics {
        sender: "Crescent Browser, your own pages"
        description:
          "Downloads a feed or a calendar that a page the user wrote (pages/ "
          "in the config folder) names, to show it on that page. The address may be a secret the "
          "user saved in Settings."
        trigger:
          "The page is open and the user has allowed it, in the page, to load "
          "from the hosts it names. Then again at the page's refresh time."
        data: "None. Cookies, credentials and a referrer are not sent."
        destination: OTHER
        destination_other: "The hosts the page names and the user allowed."
      }
      policy {
        cookies_allowed: NO
        setting: "Stop loading, in the page, or close the page."
        policy_exception_justification: "Not implemented."
      })");

constexpr char kSecretAddress[] = "secret:";

constexpr char kLocalRefusal[] = "it is on this computer or a local network, which is not fetched";

PageAnswer Failed(std::string problem) {
  PageAnswer answer;
  answer.problem = std::move(problem);
  return answer;
}

bool IsSecretAddress(const std::string& address) { return address.starts_with(kSecretAddress); }

// An answer from a place that is not one to fetch from. What the network service calls local it has already refused; a proxy's address is not the site's.
bool FromSpecialAddress(const network::mojom::URLResponseHead& head) {
  if (head.proxy_chain.IsValid() && !head.proxy_chain.is_direct()) return false;
  const net::IPAddress& address = head.remote_endpoint.address();
  if (!address.IsValid()) return false;
  return config::IsRefusedPeer(address.bytes().span());
}

}  // namespace

PageAnswer::PageAnswer() = default;
PageAnswer::PageAnswer(const PageAnswer&) = default;
PageAnswer& PageAnswer::operator=(const PageAnswer&) = default;
PageAnswer::PageAnswer(PageAnswer&&) = default;
PageAnswer& PageAnswer::operator=(PageAnswer&&) = default;
PageAnswer::~PageAnswer() = default;

PagesFetch::Ask::Ask() = default;
PagesFetch::Ask::Ask(Ask&&) = default;
PagesFetch::Ask& PagesFetch::Ask::operator=(Ask&&) = default;
PagesFetch::Ask::~Ask() = default;
PagesFetch::Load::Load() = default;
PagesFetch::Load::~Load() = default;
PagesFetch::Kept::Kept() = default;
PagesFetch::Kept::Kept(const Kept&) = default;
PagesFetch::Kept& PagesFetch::Kept::operator=(const Kept&) = default;
PagesFetch::Kept::~Kept() = default;

PagesFetch::PagesFetch(scoped_refptr<network::SharedURLLoaderFactory> factory, SecretSource secrets) : factory_(std::move(factory)), secrets_(std::move(secrets)) {}
PagesFetch::~PagesFetch() = default;

// static
std::string PagesFetch::SecretAddress(const std::string& name) { return kSecretAddress + name; }

uint64_t PagesFetch::Fetch(const std::string& address, Wanted wanted, Done done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const uint64_t ask = ++last_ask_;
  asks_[ask] = address;
  // The rule of an address, before anything is asked of the network.
  if (!IsSecretAddress(address) && (!config::PageFetchHost(address) || !GURL(address).SchemeIs("https"))) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&PagesFetch::Deliver, weak_.GetWeakPtr(), ask, std::move(done), Failed("only an https address with a host name is fetched")));
    return ask;
  }
  Forget();
  if (const auto kept = kept_.find(address); kept != kept_.end()) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PagesFetch::Deliver, weak_.GetWeakPtr(), ask, std::move(done), kept->second.answer));
    return ask;
  }
  std::unique_ptr<Load>& load = loads_[address];
  if (!load) {
    load = std::make_unique<Load>();
    load->id = ++last_load_;
    queue_.push_back(address);
  }
  Ask waiting;
  waiting.id = ask;
  waiting.wanted = std::move(wanted);
  waiting.done = std::move(done);
  load->waiting.push_back(std::move(waiting));
  Next();
  return ask;
}

void PagesFetch::Cancel(uint64_t ask) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = asks_.find(ask);
  if (found == asks_.end()) return;
  const std::string address = found->second;
  asks_.erase(found);
  kept_.erase(address);
  const auto load = loads_.find(address);
  if (load == loads_.end()) return;
  std::erase_if(load->second->waiting, [ask](const Ask& waiting) { return waiting.id == ask; });
  if (!load->second->waiting.empty()) return;
  if (load->second->started) --running_;
  loads_.erase(load);
  std::erase(queue_, address);
  Next();
}

void PagesFetch::Next() {
  while (running_ < kPagesFetchAtOnce && !queue_.empty()) {
    const std::string address = std::move(queue_.front());
    queue_.pop_front();
    const auto found = loads_.find(address);
    if (found == loads_.end()) continue;
    if (!StillWanted(*found->second)) {
      loads_.erase(found);
      continue;
    }
    ++running_;
    found->second->started = true;
    Start(address, *found->second);
  }
}

bool PagesFetch::StillWanted(Load& load) {
  std::erase_if(load.waiting, [this](Ask& ask) {
    if (ask.wanted.Run()) return false;
    PageAnswer answer;
    answer.refused = true;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PagesFetch::Deliver, weak_.GetWeakPtr(), ask.id, std::move(ask.done), std::move(answer)));
    return true;
  });
  return !load.waiting.empty();
}

void PagesFetch::Start(const std::string& address, Load& load) {
  if (!IsSecretAddress(address)) {
    Request(address, load, GURL(address));
    return;
  }
  const uint64_t id = load.id;
  if (!secrets_) {
    SecretAnswer none;
    none.problem = config::kSecretsPlatformMessage;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PagesFetch::Filled, weak_.GetWeakPtr(), address, id, std::move(none)));
    return;
  }
  // The answer is taken on a task of its own: a source that answers at once cannot end this load inside the call that started it.
  secrets_.Run(std::vector<std::string>{address.substr(std::string_view(kSecretAddress).size())},
               base::BindPostTaskToCurrentDefault(base::BindOnce(&PagesFetch::Filled, weak_.GetWeakPtr(), address, id)));
}

void PagesFetch::Filled(const std::string& address, uint64_t id, SecretAnswer secret) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = loads_.find(address);
  if (found == loads_.end() || found->second->id != id) return;  // cancelled meanwhile, and perhaps asked again
  // The person may have closed the page or taken the consent back while the value was read.
  if (!StillWanted(*found->second)) {
    --running_;
    loads_.erase(found);
    Next();
    return;
  }
  // After everyone was asked, so that nothing runs between this and the request. A secret was changed since the value was read: it is read again. A request that is on its
  // way keeps the value it was made with.
  if (secret.generation != SecretsGeneration()) {
    Start(address, *found->second);
    return;
  }
  if (!secret.problem.empty() || secret.values.size() != 1) {
    Finish(address, Failed(secret.problem.empty() ? std::string(config::kSecretsUnreadableMessage) : secret.problem));
    return;
  }
  const GURL url(secret.values.front().second);
  if (!config::PageFetchHost(secret.values.front().second) || !url.SchemeIs("https")) {
    Finish(address, Failed("the secret holds no https address with a host name, which is all that is fetched"));
    return;
  }
  found->second->secret_addresses = {secret.values.front().second, url.spec()};
  Request(address, *found->second, url);
}

void PagesFetch::Request(const std::string& address, Load& load, const GURL& url) {
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->referrer_policy = net::ReferrerPolicy::NO_REFERRER;
  request->load_flags = net::LOAD_DISABLE_CACHE | net::LOAD_DO_NOT_SAVE_COOKIES;
  request->headers.SetHeader(net::HttpRequestHeaders::kUserAgent, kPagesUserAgent);
  request->headers.SetHeader(net::HttpRequestHeaders::kAcceptLanguage, kPagesAcceptLanguage);
  // Asked as a public site would ask: a name that leads to this computer or the local network is refused by the network service once it knows the address.
  request->trusted_params.emplace();
  request->trusted_params->client_security_state = network::mojom::ClientSecurityState::New();
  request->trusted_params->client_security_state->ip_address_space = network::mojom::IPAddressSpace::kPublic;
  request->trusted_params->client_security_state->local_network_access_request_policy = network::mojom::LocalNetworkAccessRequestPolicy::kBlock;
  load.loader = network::SimpleURLLoader::Create(std::move(request), kPagesTrafficAnnotation);
  load.loader->SetURLLoaderFactoryOptions(network::mojom::kURLLoadOptionBlockLocalRequest);
  load.loader->SetTimeoutDuration(kPagesFetchTimeout);
  load.loader->SetOnRedirectCallback(base::BindRepeating(&PagesFetch::Redirected, weak_.GetWeakPtr(), address));
  load.loader->DownloadToString(factory_.get(), base::BindOnce(&PagesFetch::Loaded, weak_.GetWeakPtr(), address), config::kMaxFetchBytes);
}

void PagesFetch::Redirected(const std::string& address, const GURL& from, const net::RedirectInfo& redirect, const network::mojom::URLResponseHead& head,
                            std::vector<std::string>*) {
  const auto found = loads_.find(address);
  if (found == loads_.end()) return;
  Load& load = *found->second;
  if (IsSecretAddress(address)) load.secret_addresses.push_back(redirect.new_url.spec());
  if (++load.redirects > kPagesFetchRedirects) {
    Finish(address, Failed("it redirects more than " + std::to_string(kPagesFetchRedirects) + " times"));
  } else if (FromSpecialAddress(head)) {
    Finish(address, Failed(kLocalRefusal));
  } else if (!redirect.new_url.SchemeIs("https") || !config::PageFetchHost(redirect.new_url.spec())) {
    Finish(address, Failed("it redirects to an address that is not https with a host name, which is not fetched"));
  } else if (IsSecretAddress(address) && !url::IsSameOriginWith(from, redirect.new_url)) {
    Finish(address, Failed("it redirects to another site, which is not followed for an address that is a secret"));
  } else if (!StillWanted(load)) {
    --running_;
    loads_.erase(found);  // the loader goes: the redirect is not followed
    Next();
  }
}

void PagesFetch::Loaded(const std::string& address, std::optional<std::string> body) {
  const auto found = loads_.find(address);
  if (found == loads_.end()) return;
  network::SimpleURLLoader& loader = *found->second->loader;
  const network::mojom::URLResponseHead* head = loader.ResponseInfo();
  const int error = loader.NetError();
  if (body && head && !FromSpecialAddress(*head)) {
    PageAnswer answer;
    answer.ok = true;
    answer.body = base::MakeRefCounted<base::RefCountedString>(std::move(*body));
    if (!IsSecretAddress(address)) answer.address = loader.GetFinalURL().spec();
    answer.secret_addresses = std::move(found->second->secret_addresses);
    Finish(address, std::move(answer));
    return;
  }
  const bool local = error == net::ERR_BLOCKED_BY_LOCAL_NETWORK_ACCESS_CHECKS || (loader.CompletionStatus() && loader.CompletionStatus()->cors_error_status.has_value()) ||
                     (head && FromSpecialAddress(*head));
  std::string problem;
  if (local) {
    problem = kLocalRefusal;
  } else if (error == net::ERR_INSUFFICIENT_RESOURCES) {
    problem = "it is larger than 2 MiB";
  } else if (error == net::ERR_TIMED_OUT) {
    problem = "it did not answer within 20 seconds";
  } else if (error == net::ERR_HTTP_RESPONSE_CODE_FAILURE && head && head->headers) {
    problem = "the site answered " + std::to_string(head->headers->response_code());
  } else {
    problem = "it could not be loaded (" + net::ErrorToShortString(error) + ")";
  }
  Finish(address, Failed(std::move(problem)));
}

void PagesFetch::Finish(std::string address, PageAnswer answer) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = loads_.find(address);
  if (found == loads_.end() || !found->second->started) return;
  std::vector<Ask> waiting = std::move(found->second->waiting);
  --running_;
  loads_.erase(found);  // the loader goes: a redirect that was refused is not followed
  Kept& kept = kept_[address];
  kept.at = base::TimeTicks::Now();
  kept.answer = answer;
  Forget();
  for (Ask& ask : waiting) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PagesFetch::Deliver, weak_.GetWeakPtr(), ask.id, std::move(ask.done), answer));
  }
  Next();
}

void PagesFetch::Deliver(uint64_t ask, Done done, PageAnswer answer) {
  if (asks_.erase(ask) == 0) return;
  std::move(done).Run(std::move(answer));
}

void PagesFetch::DropKept(const std::string& address) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  kept_.erase(address);
  Forget();
}

void PagesFetch::Forget() {
  const base::TimeTicks now = base::TimeTicks::Now();
  std::erase_if(kept_, [&](const auto& entry) { return now - entry.second.at >= kPagesFetchAgain; });
  size_t bytes = 0;
  for (const auto& [address, kept] : kept_) bytes += (kept.answer.body ? kept.answer.body->as_string().size() : 0);
  while (bytes > kMaxKeptBytes) {
    const auto oldest = std::ranges::min_element(kept_, {}, [](const auto& entry) { return entry.second.at; });
    bytes -= oldest->second.answer.body ? oldest->second.answer.body->as_string().size() : 0;
    kept_.erase(oldest);
  }
  // A minute after it came, an answer goes, whether or not anything else is ever asked.
  if (kept_.empty()) {
    expiry_.Stop();
    return;
  }
  const auto oldest = std::ranges::min_element(kept_, {}, [](const auto& entry) { return entry.second.at; });
  expiry_.Start(FROM_HERE, oldest->second.at + kPagesFetchAgain - now, base::BindOnce(&PagesFetch::Forget, base::Unretained(this)));
}

}  // namespace crescent
