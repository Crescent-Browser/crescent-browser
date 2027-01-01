// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/blocking_pack_service.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include "base/command_line.h"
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
#include "chrome/common/chrome_switches.h"
#include "components/prefs/pref_service.h"
#include "components/version_info/version_info.h"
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
// A computer that has just started or woken often has no network yet, and one that was in a hotel's sign-in page had none that counts. After these it is every few hours again.
constexpr std::array<base::TimeDelta, 3> kAgainAfter = {base::Minutes(2), base::Minutes(10), base::Minutes(30)};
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
      trigger: "A minute after the browser starts and every 4 to 6 hours, while blocking of ads and trackers is on; after a failure up to three times within an "
        "hour."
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

// The digest of a file, or nothing.
std::string DigestOf(const base::FilePath& path) {
  base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (!file.IsValid() || file.GetLength() > blocking_pack::kMaxPackBytes) return std::string();
  update::Sha256 hash;
  std::array<uint8_t, 1 << 16> buffer;
  for (;;) {
    const std::optional<size_t> read = file.ReadAtCurrentPos(base::span<uint8_t>(buffer));
    if (!read) return std::string();
    if (*read == 0) break;
    hash.Update(buffer.data(), *read);
  }
  return update::Hex(hash.Finish());
}

struct OnDisk {
  BlockingPackState state;
  bool file_here = false;  // whole: a file that was cut short is fetched again
};
OnDisk LookOnDisk(const base::FilePath& directory) {
  OnDisk found{ReadBlockingPackState(directory)};
  found.file_here = found.state.record.has_pack() && DigestOf(directory.AppendASCII(found.state.record.file)) == found.state.record.sha256;
  return found;
}

BlockingPackWritten WriteRecordFile(const base::FilePath& directory, const blocking_pack::Record& record) {
  const bool done = base::CreateDirectory(directory) && base::ImportantFileWriter::WriteFileAtomically(directory.AppendASCII(kBlockingPackStateFile), blocking_pack::WriteRecord(record));
  return done ? BlockingPackWritten::kYes : BlockingPackWritten::kNotNow;
}

// Files no Profile can be told to install any more. The one before the current one stays until the next change: a Profile may be installing it at this moment.
void DeletePacksExcept(const base::FilePath& directory, const std::string& current, const std::string& before) {
  base::FileEnumerator files(directory, /*recursive=*/false, base::FileEnumerator::FILES, FILE_PATH_LITERAL("*.crx"));
  for (base::FilePath file = files.Next(); !file.empty(); file = files.Next()) {
    const std::string name = file.BaseName().AsUTF8Unsafe();
    if (name != current && name != before) base::DeleteFile(file);
  }
}

// The file is checked as Chromium will check it, takes a name of its own next to the one in use, and becomes the pack by the one write of the record: a stop before that leaves
// everything as it was, a stop after it leaves everything done, the sequence included.
BlockingPackWritten UsePack(const base::FilePath& directory, const base::FilePath& download, const blocking_pack::Manifest& manifest, const std::string& before) {
  const blocking_pack::Record record = blocking_pack::RecordFor(manifest);
  const base::FilePath crx = directory.AppendASCII(record.file);
  const bool good = base::GetFileSize(download) == manifest.pack->size && DigestOf(download) == manifest.pack->sha256 && IsUsableBlockingPack(download, manifest.pack->version);
  if (!good || !base::ReplaceFile(download, crx, nullptr)) {
    base::DeleteFile(download);
    return good ? BlockingPackWritten::kNotNow : BlockingPackWritten::kNotTheOne;
  }
  const BlockingPackWritten written = WriteRecordFile(directory, record);
  if (written == BlockingPackWritten::kYes) DeletePacksExcept(directory, record.file, before);
  return written;
}

}  // namespace

// static
void BlockingPackService::Start(const std::string& app_version) {
  if (BlockingPackId().empty() || Instance()) return;
  std::string version = app_version;
#if !defined(OFFICIAL_BUILD)
  if (version.empty()) version = version_info::GetVersionNumber();
#endif
  Instance().reset(new BlockingPackService(version));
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
  // Automated tests start the browser with this, and must not get the real pack. A test of the pack names a server of its own.
  if (!test_server_ && base::CommandLine::ForCurrentProcess()->HasSwitch(::switches::kDisableBackgroundNetworking)) return;
  update::PinnedKey key;
  if (key_id.empty() || !update::DecodeBase64(key_text, &key.public_key)) return;
  key.key_id = key_id;
  key.active = true;
  keys_.push_back(std::move(key));
  switch_.Init(g_browser_process->local_state());
  switch_.Add(kBlockAdsAndTrackersPref, base::BindRepeating(&BlockingPackService::SwitchChanged, base::Unretained(this)));
  ScheduleNext(test_server_ ? base::Seconds(1) : kFirstCheck);
}

BlockingPackService::~BlockingPackService() = default;

void BlockingPackService::ScheduleNext(base::TimeDelta delay) { timer_.Start(FROM_HERE, base::Time::Now() + delay, this, &BlockingPackService::Check); }

void BlockingPackService::Finish(const char* outcome) {
  VLOG(1) << "Crescent: the blocking pack's check: " << outcome;
  loader_.reset();
  unreached_ = 0;
  ScheduleNext(test_server_ ? base::Seconds(5) : base::RandTimeDelta(base::Hours(4), base::Hours(6)));
}

void BlockingPackService::FinishUnreached(const char* outcome) {
  if (unreached_ >= kAgainAfter.size()) return Finish(outcome);
  VLOG(1) << "Crescent: the blocking pack's check: " << outcome << "; again soon";
  loader_.reset();
  ScheduleNext(test_server_ ? base::Seconds(2) : kAgainAfter[unreached_]);
  ++unreached_;
}

// The person switched ad blocking off: nothing more is asked for, and what is on its way is dropped. On: the next check does not wait for hours.
void BlockingPackService::SwitchChanged() {
  fetching_.InvalidateWeakPtrs();
  loader_.reset();
  unreached_ = 0;
  if (!writing_) ScheduleNext(test_server_ ? base::Seconds(1) : base::Seconds(10));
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
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, kDiskTraits, base::BindOnce(&LookOnDisk, BlockingPackDirectory()),
                                               base::BindOnce(
                                                   [](base::WeakPtr<BlockingPackService> self, OnDisk found) {
                                                     if (!self) return;
                                                     if (found.state.read == BlockingPackState::Read::kNotNow) return self->FinishUnreached("the record cannot be read");
                                                     // Two copies of the sequence: a damaged file does not open the door to an older pack.
                                                     found.state.record.sequence = std::max(found.state.record.sequence, g_browser_process->local_state()->GetInt64(kBlockingPackSequencePref));
                                                     self->Fetch(std::move(found.state.record), found.file_here);
                                                   },
                                                   fetching_.GetWeakPtr()));
}

void BlockingPackService::Fetch(blocking_pack::Record record, bool file_here) {
  loader_ = NewLoader(manifest_url_);
  loader_->SetTimeoutDuration(kRequestTimeout);
  loader_->DownloadToString(g_browser_process->shared_url_loader_factory().get(),
                            base::BindOnce(&BlockingPackService::OnManifest, fetching_.GetWeakPtr(), std::move(record), file_here), blocking_pack::kMaxEnvelopeBytes);
}

void BlockingPackService::OnManifest(blocking_pack::Record record, bool file_here, std::optional<std::string> body) {
  if (!body || !MayUse(loader_->GetFinalURL())) return FinishUnreached("no description");
  const blocking_pack::Device device{BlockingPackId(), app_version_, record.sequence};
  blocking_pack::Verdict verdict = blocking_pack::Verify(*body, keys_, device, &VerifyEd25519);
  if (!verdict.manifest) {
    LOG(WARNING) << "Crescent: the blocking pack's description was refused: " << blocking_pack::ReasonCode(verdict.result);
    return Finish("refused");
  }
  const blocking_pack::Step step = blocking_pack::NextStep(*verdict.manifest, record, file_here);
  switch (step) {
    case blocking_pack::Step::kKeep:
      NotifyBlockingPackChanged();  // nothing did, but a Profile whose installation failed (a full disk) tries again
      return Finish("up to date");
    case blocking_pack::Step::kRefuse:
      LOG(WARNING) << "Crescent: the blocking pack's description was refused: other contents under a version that is in use.";
      return Finish("refused");
    case blocking_pack::Step::kDownload:
      return Download(std::move(*verdict.manifest), std::move(record));
    case blocking_pack::Step::kNote:
    case blocking_pack::Step::kDrop: {
      blocking_pack::Record next = blocking_pack::RecordFor(*verdict.manifest);
      next.file = verdict.manifest->pack ? record.file : std::string();  // the same pack keeps its file
      writing_ = true;
      base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, kDiskTraits, base::BindOnce(&WriteRecordFile, BlockingPackDirectory(), std::move(next)),
                                                   base::BindOnce(&BlockingPackService::OnWritten, weak_factory_.GetWeakPtr(), verdict.manifest->sequence));
      return;
    }
  }
}

void BlockingPackService::Download(blocking_pack::Manifest manifest, blocking_pack::Record before) {
  GURL url(manifest.pack->url);
  if (test_server_) url = manifest_url_.Resolve(url.ExtractFileName());  // a manifest's own address is https, a local test server's is not
  if (test_server_ ? !MayUse(url) : !IsBlockingPackAddress(url)) return Finish("the pack is somewhere this browser does not fetch from");
  // The folder first: the loader writes into it, and only the disk thread may make it.
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kDiskTraits, base::BindOnce([](const base::FilePath& directory) { return base::CreateDirectory(directory); }, BlockingPackDirectory()),
      base::BindOnce(
          [](base::WeakPtr<BlockingPackService> self, blocking_pack::Manifest manifest, blocking_pack::Record before, GURL url, bool made) {
            if (!self) return;
            if (!made) return self->FinishUnreached("no folder for the pack");
            self->loader_ = self->NewLoader(url);
            self->loader_->SetTimeoutDuration(kDownloadTimeout);
            auto* loader = self->loader_.get();
            const int64_t size = manifest.pack->size;
            loader->DownloadToFile(g_browser_process->shared_url_loader_factory().get(),
                                   base::BindOnce(&BlockingPackService::OnDownloaded, self, std::move(manifest), std::move(before)),
                                   BlockingPackDirectory().AppendASCII(kDownloadFile), size);
          },
          fetching_.GetWeakPtr(), std::move(manifest), std::move(before), url));
}

void BlockingPackService::OnDownloaded(blocking_pack::Manifest manifest, blocking_pack::Record before, base::FilePath file) {
  if (file.empty() || loader_->NetError() != net::OK || !MayUse(loader_->GetFinalURL())) return FinishUnreached("the pack could not be downloaded");
  writing_ = true;
  const int64_t sequence = manifest.sequence;
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, kDiskTraits,
                                               base::BindOnce(&UsePack, BlockingPackDirectory(), std::move(file), std::move(manifest), before.file),
                                               base::BindOnce(&BlockingPackService::OnWritten, weak_factory_.GetWeakPtr(), sequence));
}

void BlockingPackService::OnWritten(int64_t sequence, BlockingPackWritten written) {
  writing_ = false;
  if (written != BlockingPackWritten::kYes) {
    LOG(WARNING) << "Crescent: the blocking pack was not changed; what was in use stays.";
    return written == BlockingPackWritten::kNotNow ? FinishUnreached("the disk would not") : Finish("not the file described");
  }
  g_browser_process->local_state()->SetInt64(kBlockingPackSequencePref, sequence);
  NotifyBlockingPackChanged();  // always: what a Profile has may differ from what a damaged file said it had
  Finish("written");
}

}  // namespace crescent
