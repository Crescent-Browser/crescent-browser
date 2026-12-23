// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/blocking_pack_service.h"

#include <array>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/strings/strcat.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "chrome/browser/browser_process.h"
#include "components/prefs/pref_service.h"
#include "crescent/blocking_pack.h"
#include "crescent/blocking_pack_endpoints.h"
#include "crescent/content_blocking_prefs.h"
#include "native/core/update/sha256.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom.h"
#include "third_party/boringssl/src/include/openssl/curve25519.h"

namespace crescent {
namespace {

constexpr base::TimeDelta kFirstCheck = base::Minutes(1);
constexpr base::TimeDelta kRequestTimeout = base::Seconds(30);
constexpr base::TimeDelta kDownloadTimeout = base::Minutes(15);
constexpr base::TaskTraits kDiskTraits = {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN};
constexpr char kDownloadFile[] = "download.part";

constexpr net::NetworkTrafficAnnotationTag kTrafficAnnotation = net::DefineNetworkTrafficAnnotation("crescent_blocking_pack", R"(
    semantics {
      sender: "Crescent Browser ad blocking"
      description:
        "Keeps the filter lists and scripts that block ads and trackers up to date. It reads a small signed description of the current blocking "
        "pack and downloads the pack when there is a newer one."
      trigger: "A minute after the browser starts and every 4 to 6 hours, while blocking of ads and trackers is on."
      data:
        "A plain GET request for a public file. No cookies, no account and no identifier are sent, and not which pack is installed; the operating "
        "system and browser version are in the usual User-Agent header."
      destination: OTHER
      destination_other:
        "github.com, which answers with a redirect to release-assets.githubusercontent.com."
      internal {
        contacts {
          owners: "//crescent/blocking_pack_service.cc"
        }
      }
      user_data {
        type: NONE
      }
      last_reviewed: "2026-12-23"
    }
    policy {
      cookies_allowed: NO
      setting: "Settings > Privacy > Block Ads & Trackers: with it off nothing is asked for."
      policy_exception_justification: "Not implemented."
    })");

constexpr net::NetworkTrafficAnnotationTag kTestTrafficAnnotation = net::DefineNetworkTrafficAnnotation("crescent_blocking_pack_test", R"(
    semantics {
      sender: "Crescent Browser ad blocking, test copies"
      description: "A test copy of the browser asks a local test server for a blocking pack and its description."
      trigger: "The same moments as the ordinary requests, in a test copy started with --crescent-blocking-pack-url only."
      data: "A plain GET request for a file on the local machine."
      destination: LOCAL
      internal {
        contacts {
          owners: "//crescent/blocking_pack_service.cc"
        }
      }
      user_data {
        type: NONE
      }
      last_reviewed: "2026-12-23"
    }
    policy {
      cookies_allowed: NO
      setting: "Only a test copy started with --crescent-blocking-pack-url sends it."
      policy_exception_justification: "Not implemented."
    })");

std::unique_ptr<BlockingPackService>& Instance() {
  static base::NoDestructor<std::unique_ptr<BlockingPackService>> instance;
  return *instance;
}

bool VerifyEd25519(std::string_view message, const std::array<uint8_t, 64>& signature, const std::array<uint8_t, 32>& public_key) {
  return ED25519_verify(reinterpret_cast<const uint8_t*>(message.data()), message.size(), signature.data(), public_key.data()) == 1;
}

// --------------------------------------------------------------------------------------------------------------------------------- on the disk thread

std::string InstalledVersion(const base::FilePath& directory) {
  const std::optional<InstalledBlockingPack> pack = ReadBlockingPackState(directory);
  return pack ? pack->version.GetString() : std::string();
}

bool IsTheFileDescribed(const base::FilePath& path, const blocking_pack::Manifest& manifest) {
  base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (!file.IsValid() || file.GetLength() != manifest.size) return false;
  update::Sha256 hash;
  std::array<uint8_t, 1 << 16> buffer;
  for (;;) {
    const std::optional<size_t> read = file.ReadAtCurrentPos(base::span<uint8_t>(buffer));
    if (!read) return false;
    if (*read == 0) break;
    hash.Update(buffer.data(), *read);
  }
  return update::Hex(hash.Finish()) == manifest.sha256;
}

void DeletePacksExcept(const base::FilePath& directory, const base::FilePath& keep) {
  base::FileEnumerator files(directory, /*recursive=*/false, base::FileEnumerator::FILES, FILE_PATH_LITERAL("*.crx"));
  for (base::FilePath file = files.Next(); !file.empty(); file = files.Next()) {
    if (file != keep) base::DeleteFile(file);
  }
}

// The checked file takes its place first and the state file names it last, so a stop in between leaves the pack that was there.
bool UsePack(const base::FilePath& directory, const base::FilePath& download, const blocking_pack::Manifest& manifest) {
  if (!IsTheFileDescribed(download, manifest)) {
    base::DeleteFile(download);
    return false;
  }
  const std::string name = base::StrCat({"pack-", manifest.version, ".crx"});
  const base::FilePath crx = directory.AppendASCII(name);
  if (!base::ReplaceFile(download, crx, nullptr)) return false;
  const std::string state = base::StrCat({R"({"version": ")", manifest.version, R"(", "file": ")", name, "\"}\n"});
  if (!base::ImportantFileWriter::WriteFileAtomically(directory.AppendASCII(kBlockingPackStateFile), state)) return false;
  DeletePacksExcept(directory, crx);
  return true;
}

bool DropPack(const base::FilePath& directory) {
  if (!base::DeleteFile(directory.AppendASCII(kBlockingPackStateFile))) return false;
  DeletePacksExcept(directory, base::FilePath());
  return true;
}

}  // namespace

// static
void BlockingPackService::Start(const std::string& app_version) {
  if (BlockingPackId().empty() || Instance()) return;
  Instance().reset(new BlockingPackService(app_version));
}

// static
void BlockingPackService::Stop() { Instance().reset(); }

BlockingPackService::BlockingPackService(const std::string& app_version) : app_version_(app_version), manifest_url_(kBlockingPackManifestUrl) {
  std::string key_id = kBlockingPackKey.key_id;
  std::string key_text = kBlockingPackKey.public_key;
  if (const GURL test_url(BlockingPackTestValue(kBlockingPackTestUrlSwitch)); updater::IsUpdaterTestEndpoint(test_url)) {
    const std::string key = BlockingPackTestValue(kBlockingPackTestKeySwitch);
    const size_t colon = key.find(':');
    if (colon != std::string::npos) {
      key_id = key.substr(0, colon);
      key_text = key.substr(colon + 1);
      manifest_url_ = test_url;
      test_server_ = true;
    }
  }
  update::PinnedKey key;
  if (key_id.empty() || !update::DecodeBase64(key_text, &key.public_key)) return;
  key.key_id = key_id;
  key.active = true;
  keys_.push_back(std::move(key));
  ScheduleNext(test_server_ ? base::Seconds(1) : kFirstCheck);
}

BlockingPackService::~BlockingPackService() = default;

void BlockingPackService::ScheduleNext(base::TimeDelta delay) { timer_.Start(FROM_HERE, base::Time::Now() + delay, this, &BlockingPackService::Check); }

void BlockingPackService::Finish(const char* outcome) {
  VLOG(1) << "Crescent: the blocking pack's check: " << outcome;
  loader_.reset();
  ScheduleNext(test_server_ ? base::Seconds(5) : base::RandTimeDelta(base::Hours(4), base::Hours(6)));
}

bool BlockingPackService::MayUse(const GURL& url) const { return test_server_ ? updater::IsUpdaterTestEndpoint(url) : IsBlockingPackEndpoint(url); }

std::unique_ptr<network::SimpleURLLoader> BlockingPackService::NewLoader(const GURL& url) const {
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = "GET";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_BYPASS_CACHE | net::LOAD_DISABLE_CACHE;  // no conditional headers either: they would say which one is here
  return network::SimpleURLLoader::Create(std::move(request), test_server_ ? kTestTrafficAnnotation : kTrafficAnnotation);
}

void BlockingPackService::Check() {
  if (!AdsAndTrackersBlocked(g_browser_process->local_state())) return Finish("ad blocking is off");
  loader_ = NewLoader(manifest_url_);
  loader_->SetTimeoutDuration(kRequestTimeout);
  loader_->DownloadToString(g_browser_process->shared_url_loader_factory().get(), base::BindOnce(&BlockingPackService::OnManifest, weak_factory_.GetWeakPtr()),
                            blocking_pack::kMaxEnvelopeBytes);
}

void BlockingPackService::OnManifest(std::optional<std::string> body) {
  if (!body || !MayUse(loader_->GetFinalURL())) return Finish("no description");
  const blocking_pack::Device device{BlockingPackId(), app_version_, g_browser_process->local_state()->GetInt64(kBlockingPackSequencePref)};
  blocking_pack::Verdict verdict = blocking_pack::Verify(*body, keys_, device, &VerifyEd25519);
  if (!verdict.manifest) {
    LOG(WARNING) << "Crescent: the blocking pack's description was refused: " << blocking_pack::ReasonCode(verdict.result);
    return Finish("refused");
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kDiskTraits, base::BindOnce(&InstalledVersion, BlockingPackDirectory()),
      base::BindOnce(&BlockingPackService::OnInstalledVersion, weak_factory_.GetWeakPtr(), std::move(*verdict.manifest)));
}

void BlockingPackService::OnInstalledVersion(blocking_pack::Manifest manifest, std::string installed) {
  switch (blocking_pack::NextStep(manifest, installed)) {
    case blocking_pack::Step::kKeep:
      Accepted(manifest.sequence);
      return Finish("up to date");
    case blocking_pack::Step::kDownload:
      return Download(std::move(manifest));
    case blocking_pack::Step::kDrop:
      base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, kDiskTraits, base::BindOnce(&DropPack, BlockingPackDirectory()),
                                                   base::BindOnce(&BlockingPackService::OnChanged, weak_factory_.GetWeakPtr(), manifest.sequence));
      return;
  }
}

void BlockingPackService::Download(blocking_pack::Manifest manifest) {
  GURL url(manifest.url);
  if (test_server_) url = manifest_url_.Resolve(url.ExtractFileName());  // a manifest's own address is https, a local test server's is not
  if (!MayUse(url)) return Finish("the pack is somewhere this browser does not fetch from");
  // The folder first: the loader writes into it, and only the disk thread may make it.
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kDiskTraits, base::BindOnce([](const base::FilePath& directory) { return base::CreateDirectory(directory); }, BlockingPackDirectory()),
      base::BindOnce(
          [](base::WeakPtr<BlockingPackService> self, blocking_pack::Manifest manifest, GURL url, bool made) {
            if (!self) return;
            if (!made) return self->Finish("no folder for the pack");
            self->loader_ = self->NewLoader(url);
            self->loader_->SetTimeoutDuration(kDownloadTimeout);
            auto* loader = self->loader_.get();
            const int64_t size = manifest.size;
            loader->DownloadToFile(g_browser_process->shared_url_loader_factory().get(),
                                   base::BindOnce(&BlockingPackService::OnDownloaded, self, std::move(manifest)), BlockingPackDirectory().AppendASCII(kDownloadFile), size);
          },
          weak_factory_.GetWeakPtr(), std::move(manifest), url));
}

void BlockingPackService::OnDownloaded(blocking_pack::Manifest manifest, base::FilePath file) {
  if (file.empty() || loader_->NetError() != net::OK || !MayUse(loader_->GetFinalURL())) return Finish("the pack could not be downloaded");
  const int64_t sequence = manifest.sequence;
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, kDiskTraits, base::BindOnce(&UsePack, BlockingPackDirectory(), std::move(file), std::move(manifest)),
                                               base::BindOnce(&BlockingPackService::OnChanged, weak_factory_.GetWeakPtr(), sequence));
}

void BlockingPackService::OnChanged(int64_t sequence, bool changed) {
  if (!changed) {
    LOG(WARNING) << "Crescent: the blocking pack could not be changed; what was in use stays.";
    return Finish("not changed");
  }
  Accepted(sequence);
  NotifyBlockingPackChanged();
  Finish("changed");
}

// Only once what the description asks for is done: a download that failed is tried again, and never refused as old.
void BlockingPackService::Accepted(int64_t sequence) { g_browser_process->local_state()->SetInt64(kBlockingPackSequencePref, sequence); }

}  // namespace crescent
