// Copyright 2026 Crescent Authors. MIT License.
// The last resort for imported pages whose icon the source browser did not keep: the site's own /favicon.ico, asked for while the import shows "Adding page icons", so the
// sidebar opens with icons before any of its tabs has loaded. Bounded in sites, in requests at once and in time; nothing about the person goes with it (no cookies, no
// credentials, no referrer), and only a public site's https address is asked: not one that a redirect or the network's DNS turns into this computer or the local network. The picture is decoded in the data decoder's sandbox.
#ifndef CRESCENT_SITE_ICON_FETCH_H_
#define CRESCENT_SITE_ICON_FETCH_H_

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "services/data_decoder/public/cpp/data_decoder.h"
#include "third_party/skia/include/core/SkBitmap.h"

class GURL;

namespace network {
class SharedURLLoaderFactory;
class SimpleURLLoader;
}  // namespace network

namespace crescent {

class SiteIconFetch {
 public:
  // The icons that came, by the address they came from.
  using Done = base::OnceCallback<void(std::map<std::string, SkBitmap>)>;

  // `addresses` are SiteIconAddress answers (import_icon_policy.h); at most kMaxImportedSiteIcons are asked.
  SiteIconFetch(scoped_refptr<network::SharedURLLoaderFactory> factory, const std::set<std::string>& addresses, Done done);
  SiteIconFetch(const SiteIconFetch&) = delete;
  SiteIconFetch& operator=(const SiteIconFetch&) = delete;
  ~SiteIconFetch();

  // `done` runs once, when every site answered or the time is over; not when this goes first.
  void Start();

 private:
  void Next();
  void Redirected(const std::string& address, const GURL& to);
  void Loaded(const std::string& address, std::optional<std::string> body);
  void Decoded(const std::string& address, const SkBitmap& bitmap);
  void Over(const std::string& address);
  void Finish();

  scoped_refptr<network::SharedURLLoaderFactory> factory_;
  std::vector<std::string> waiting_;
  std::map<std::string, std::unique_ptr<network::SimpleURLLoader>> running_;
  std::map<std::string, SkBitmap> found_;
  data_decoder::DataDecoder decoder_;
  base::OneShotTimer deadline_;
  Done done_;
  base::WeakPtrFactory<SiteIconFetch> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_SITE_ICON_FETCH_H_
