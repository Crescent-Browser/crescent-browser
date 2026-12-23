// Copyright 2026 Crescent Authors. MIT License.
// What the sections of your own pages fetch (v0.2 step 7, row 22; docs/plans/v0.2/themes-boosts-mods.md, B4 "Data sources, network and privacy"). One per Profile, over
// that Profile's network, so its proxy settings apply. The rules of every request:
//   * https only, to a host that is a name (crescent/request_policy.h lists the annotation);
//   * no cookies, credentials or referrer, one fixed User-Agent and Accept-Language, nothing read from or written to the cache;
//   * at most 2 MiB, at most 3 redirects, each https, 20 seconds in all;
//   * never this computer, a local network or another special address. The network service refuses a local address when it connects, for the address the name
//     resolved to, on the first request and on every redirect; what it calls public and is not a place to fetch from is refused from the answer. Behind a proxy the
//     proxy resolves the name, and only the name is checked (PageFetchHost: no local name, no address).
//   * just before every request, a redirect included, each ask says whether it is still wanted: the page is open and its consent stands. An ask that is not is answered
//     as refused, and a request nothing wants is not made.
//   * at most 4 at once, and one address at most once a minute: a second ask within it is given the answer of the first. That answer is let go of after the minute.
//   * an address that is a secret ({secret:NAME}) is known here by its name only. Its value is asked for right before the request, held to the rule of every address, and
//     kept with
//     the answer for its minute, only so that a body that repeats it can be told (PageAnswer::secret_addresses). It is in no message, nor is its host, and a redirect is
//     followed only on the same site (the same scheme, host and port): another host would learn an address that is a key.
// Nothing fetched is written to disk. UI thread.
#ifndef CRESCENT_PAGES_FETCH_H_
#define CRESCENT_PAGES_FETCH_H_

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/secret_source.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"

namespace net {
struct RedirectInfo;
}  // namespace net

namespace network {
class SimpleURLLoader;
namespace mojom {
class URLResponseHead;
}  // namespace mojom
}  // namespace network

class GURL;

namespace crescent {

inline constexpr char kPagesUserAgent[] = "CrescentPages/1.0";
// The same for everyone: the person's languages are not told.
inline constexpr char kPagesAcceptLanguage[] = "en";
inline constexpr int kPagesFetchAtOnce = 4;
inline constexpr int kPagesFetchRedirects = 3;
inline constexpr base::TimeDelta kPagesFetchTimeout = base::Seconds(20);
inline constexpr base::TimeDelta kPagesFetchAgain = base::Minutes(1);

struct PageAnswer {
  PageAnswer();
  PageAnswer(const PageAnswer&);
  PageAnswer& operator=(const PageAnswer&);
  PageAnswer(PageAnswer&&);
  PageAnswer& operator=(PageAnswer&&);
  ~PageAnswer();
  bool ok = false;
  bool refused = false;  // not wanted any more when its request was due: nothing was sent for it
  scoped_refptr<base::RefCountedString> body;  // when ok; shared, so that many asks of one address cost its bytes once
  std::string address;  // where the body came from, after redirects; empty for an address that is a secret
  std::vector<std::string> secret_addresses;  // for one that is: every form it was asked in. What the body says of them is not for the page (config::ReadCalendar)
  std::string problem;  // when not ok: what happened, with no address in it
};

class PagesFetch {
 public:
  using Done = base::OnceCallback<void(PageAnswer)>;
  // Asked just before a request is made for this ask. It may not call back into the fetcher.
  using Wanted = base::RepeatingCallback<bool()>;

  // `secrets` may be null: an address that is a secret is then not loaded.
  PagesFetch(scoped_refptr<network::SharedURLLoaderFactory> factory, SecretSource secrets);
  PagesFetch(const PagesFetch&) = delete;
  PagesFetch& operator=(const PagesFetch&) = delete;
  ~PagesFetch();

  // `done` runs later, never inside this call. The number is for Cancel.
  // `address` is an https address, or SecretAddress(name).
  uint64_t Fetch(const std::string& address, Wanted wanted, Done done);
  // What stands for the address that the secret `name` holds. It is no address, so it never meets a real one.
  static std::string SecretAddress(const std::string& name);
  // The callback of this ask will not run. A request nothing else waits for is ended, and what was kept of its address is forgotten.
  void Cancel(uint64_t ask);
  // Forgets what was kept of this address.
  void DropKept(const std::string& address);
  size_t kept_for_testing() const { return kept_.size(); }

 private:
  struct Ask {
    Ask();
    Ask(Ask&&);
    Ask& operator=(Ask&&);
    ~Ask();
    uint64_t id = 0;
    Wanted wanted;
    Done done;
  };
  struct Load {
    Load();
    Load(const Load&) = delete;
    Load& operator=(const Load&) = delete;
    ~Load();
    std::vector<Ask> waiting;
    uint64_t id = 0;
    bool started = false;  // it has its turn: it is one of the four
    std::unique_ptr<network::SimpleURLLoader> loader;  // null while it waits its turn, or for the value of its secret
    int redirects = 0;
    std::vector<std::string> secret_addresses;  // PageAnswer::secret_addresses, as far as it has come
  };
  struct Kept {
    Kept();
    Kept(const Kept&);
    Kept& operator=(const Kept&);
    ~Kept();
    base::TimeTicks at;
    PageAnswer answer;
  };

  void Next();
  void Start(const std::string& address, Load& load);
  // The value of the secret that `address` stands for has come, for the load `id`.
  void Filled(const std::string& address, uint64_t id, SecretAnswer secret);
  void Request(const std::string& address, Load& load, const GURL& url);
  // Answers the asks of `load` that are no longer wanted; false when none is left.
  bool StillWanted(Load& load);
  void Redirected(const std::string& address, const GURL& from, const net::RedirectInfo& redirect, const network::mojom::URLResponseHead& head,
                  std::vector<std::string>* removed_headers);
  void Loaded(const std::string& address, std::optional<std::string> body);
  // By value: ending a load destroys its callbacks, which hold the address they were given.
  void Finish(std::string address, PageAnswer answer);
  void Deliver(uint64_t ask, Done done, PageAnswer answer);
  void Forget();

  scoped_refptr<network::SharedURLLoaderFactory> factory_;
  SecretSource secrets_;
  std::map<std::string, std::unique_ptr<Load>> loads_;
  std::deque<std::string> queue_;
  std::map<std::string, Kept> kept_;
  base::OneShotTimer expiry_;  // lets go of the oldest kept answer when its minute is over
  std::map<uint64_t, std::string> asks_;  // the asks still to be answered, and their address
  int running_ = 0;
  uint64_t last_ask_ = 0;
  uint64_t last_load_ = 0;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<PagesFetch> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_PAGES_FETCH_H_
