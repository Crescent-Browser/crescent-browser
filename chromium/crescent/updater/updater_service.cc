// Copyright 2026 Crescent Authors. MIT License.
// The in-app updater's browser service (updater_service.h). Not yet compiled: written against the pinned Chromium's headers and to be built
// and fixed in phase 2 of docs/plans/in-app-updater.md.
#include "crescent/updater/updater_service.h"

#include <array>
#include <utility>

#include "base/apple/foundation_util.h"
#include "base/base64.h"
#include "base/command_line.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "crescent/updater/updater_endpoints.h"
#include "crescent/updater/updater_install_mac.h"
#include "crescent/updater/updater_prefs.h"
#include "native/core/update/offer.h"
#include "native/core/update/sha256.h"
#include "native/core/update/version.h"
#include "net/base/net_errors.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "third_party/boringssl/src/include/openssl/curve25519.h"

namespace crescent::updater {

namespace {

constexpr char kPointerSwitch[] = "crescent-update-pointer-url";
constexpr char kTestSwitch[] = "crescent-update-test";
constexpr char kTestKeySwitch[] = "crescent-update-test-key";

constexpr size_t kMaxJsonBytes = 64 * 1024;
constexpr base::TimeDelta kRequestTimeout = base::Seconds(30);
constexpr base::TimeDelta kDownloadTimeout = base::Minutes(30);
constexpr base::TimeDelta kTickPeriod = base::Seconds(30);

constexpr net::NetworkTrafficAnnotationTag kTrafficAnnotation = net::DefineNetworkTrafficAnnotation("crescent_updater", R"(
    semantics {
      sender: "Crescent Browser updater"
      description:
        "Looks for a newer Crescent Browser release and, when the person asks for it, downloads it. It reads the release pointer on the "
        "website, the signed update manifest of that release on GitHub, and then the installer the manifest names."
      trigger:
        "A short while after the browser starts, once every 24 hours, when the person chooses Check for Updates in Settings > About, and when "
        "they click the update row in the sidebar to download an update."
      data:
        "A plain GET request for a public file. No cookies, no account, no identifier of the installation or of the person is sent; the "
        "operating system and browser version are in the usual User-Agent header."
      destination: OTHER
      destination_other:
        "crescentbrowser.com (the release pointer) and github.com, which answers installer and manifest requests with a redirect to "
        "release-assets.githubusercontent.com."
      internal {
        contacts {
          owners: "//crescent/updater/updater_service.cc"
        }
      }
      user_data {
        type: NONE
      }
      last_reviewed: "2026-12-16"
    }
    policy {
      cookies_allowed: NO
      setting:
        "Only the release build updates itself. There is no setting to turn the check off yet."
      policy_exception_justification: "Not implemented."
    })");

std::unique_ptr<UpdaterService>& Instance() {
  static base::NoDestructor<std::unique_ptr<UpdaterService>> instance;
  return *instance;
}

// Ed25519 (RFC 8032) on BoringSSL: the manifest's signature check.
bool VerifyEd25519(std::string_view message, const std::array<uint8_t, 64>& signature, const std::array<uint8_t, 32>& public_key) {
  return ED25519_verify(reinterpret_cast<const uint8_t*>(message.data()), message.size(), signature.data(), public_key.data()) == 1;
}

TestSwitches ReadTestSwitches() {
  TestSwitches test;
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  test.enabled = command_line->HasSwitch(kTestSwitch);
  test.pointer_url = command_line->GetSwitchValueASCII(kPointerSwitch);
  const std::string key = command_line->GetSwitchValueASCII(kTestKeySwitch);
  const size_t colon = key.find(':');
  if (colon != std::string::npos) {
    test.key_id = key.substr(0, colon);
    test.key_b64 = key.substr(colon + 1);
  }
  return test;
}

update::Options OptionsFor(Identity identity, const TestSwitches& test) {
  update::Options options;
  options.enabled = UpdatesRun(identity, test);
  if (test.enabled && identity != Identity::kRelease) options.first_check_delay = 1;  // a test does not wait a minute
  return options;
}

// SHA-256 and size of a file, off the UI thread.
update::FileFacts DescribeFile(const base::FilePath& path) {
  update::FileFacts facts;
  base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (!file.IsValid()) return facts;
  update::Sha256 hash;
  std::array<uint8_t, 1 << 16> buffer;
  for (;;) {
    const int read = file.ReadAtCurrentPos(reinterpret_cast<char*>(buffer.data()), buffer.size());
    if (read <= 0) break;
    hash.Update(buffer.data(), static_cast<size_t>(read));
    facts.size += read;
  }
  facts.sha256 = update::Hex(hash.Finish());
  return facts;
}

}  // namespace

// static
void UpdaterService::Start(const base::FilePath& user_data_dir) {
  auto& instance = Instance();
  if (instance) return;
  instance.reset(new UpdaterService(user_data_dir, ReadTestSwitches()));
}

// static
void UpdaterService::Stop() { Instance().reset(); }

// static
UpdaterService* UpdaterService::Get() { return Instance().get(); }

UpdaterService::UpdaterService(const base::FilePath& user_data_dir, TestSwitches test)
    : identity_(Identity::kTestCopy), test_(std::move(test)), updater_(update::Options{.enabled = false}, 0) {
  const RunningApp app = DescribeRunningApp();
  running_bundle_ = app.bundle;
  running_bundle_id_ = app.bundle_id;
  running_version_ = app.version;
  architecture_ = app.architecture;
  os_version_ = app.os_version;
  identity_ = IdentityOf(running_bundle_id_);
  keys_ = update::BuiltInKeys();
  pointer_url_ = GURL(update::kPointerUrl);
  if (HonorsTestSwitches(identity_, test_)) {
    // A test copy may point the updater at a local server and add a throwaway signer. The release identity never reads either.
    if (!test_.pointer_url.empty()) pointer_url_ = GURL(test_.pointer_url);
    update::PinnedKey key;
    if (!test_.key_id.empty() && update::DecodeBase64(test_.key_b64, &key.public_key)) {
      key.key_id = test_.key_id;
      key.active = true;
      keys_.push_back(std::move(key));
    }
  }
  updater_ = update::Updater(OptionsFor(identity_, test_), base::Time::Now().ToTimeT());
  if (auto* prefs = g_browser_process->local_state()) updater_.SetDismissedVersion(prefs->GetString(kDismissedVersionPref));
  if (!UpdatesRun(identity_, test_)) return;
  // A staging folder an earlier run left next to the app is stale: this run staged nothing yet.
  base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT},
                             base::BindOnce(&RemoveStaleStaging, running_bundle_));
  timer_.Start(FROM_HERE, kTickPeriod, this, &UpdaterService::Tick);
}

UpdaterService::~UpdaterService() = default;

update::Context UpdaterService::ContextNow() const {
  update::Context context;
  context.expect = {"Crescent Browser", "stable", "macos", architecture_};
  context.now = base::Time::Now().ToTimeT();
  context.installed_build = InstalledBuild();
  return context;
}

int64_t UpdaterService::InstalledBuild() const {
  auto* prefs = g_browser_process->local_state();
  if (prefs && prefs->GetString(kInstalledBuildVersionPref) == running_version_) return prefs->GetInt64(kInstalledBuildPref);
  return 0;
}

std::string UpdaterService::Salt() {
  auto* prefs = g_browser_process->local_state();
  std::string salt = prefs->GetString(kSaltPref);
  if (salt.empty()) {
    salt = base::HexEncode(base::RandBytesAsVector(16));
    prefs->SetString(kSaltPref, salt);
  }
  return salt;
}

void UpdaterService::Changed() {
  for (Observer& observer : observers_) observer.OnUpdaterChanged();
}

void UpdaterService::Tick() {
  if (updater_.Tick(base::Time::Now().ToTimeT()) == update::Effect::kCheck) BeginCheck();
}

void UpdaterService::CheckNow() {
  if (updater_.CheckNow(base::Time::Now().ToTimeT()) == update::Effect::kCheck) BeginCheck();
}

void UpdaterService::BeginCheck() {
  updater_.CheckStarted();
  Changed();
  Fetch(pointer_url_, kMaxJsonBytes, base::BindOnce(&UpdaterService::OnPointer, weak_factory_.GetWeakPtr()));
}

void UpdaterService::Fetch(const GURL& url, size_t max_bytes, base::OnceCallback<void(std::optional<std::string>)> done) {
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = "GET";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_BYPASS_CACHE | net::LOAD_DISABLE_CACHE;  // a stale release pointer would hide a release
  loader_ = network::SimpleURLLoader::Create(std::move(request), kTrafficAnnotation);
  loader_->SetTimeoutDuration(kRequestTimeout);
  auto* raw = loader_.get();
  raw->DownloadToString(g_browser_process->shared_url_loader_factory().get(),
                        base::BindOnce(
                            [](base::WeakPtr<UpdaterService> self, base::OnceCallback<void(std::optional<std::string>)> done, std::optional<std::string> body) {
                              if (!self) return;
                              // A redirect may only lead to the updater's own hosts (the network policy blocks the others as well).
                              const GURL final_url = self->loader_ ? self->loader_->GetFinalURL() : GURL();
                              const auto* info = self->loader_ ? self->loader_->ResponseInfo() : nullptr;
                              const bool ok = body && info && info->headers && info->headers->response_code() == 200 &&
                                              (HonorsTestSwitches(self->identity_, self->test_) || IsUpdaterEndpoint(final_url));
                              self->loader_.reset();
                              std::move(done).Run(ok ? std::move(body) : std::nullopt);
                            },
                            weak_factory_.GetWeakPtr(), std::move(done)),
                        max_bytes);
}

void UpdaterService::FinishCheck(const update::CheckResult& result) {
  updater_.CheckFinished(base::Time::Now().ToTimeT(), result);
  Changed();
}

void UpdaterService::OnPointer(std::optional<std::string> body) {
  update::CheckResult failed;
  failed.kind = update::CheckResult::Kind::kFailed;
  if (!body) {
    failed.error = update::ErrorKind::kOffline;
    return FinishCheck(failed);
  }
  const auto pointer = update::ParsePointer(*body);
  if (!pointer) {
    failed.error = update::ErrorKind::kNoUpdateInfo;
    failed.detail = "the release pointer is not one this browser accepts";
    return FinishCheck(failed);
  }
  // A release that is not newer than this app needs no manifest: nothing is fetched for it.
  const auto installed = update::ParseVersion(running_version_);
  const auto offered = update::ParseVersion(pointer->version);
  if (installed && offered && *offered <= *installed && InstalledBuild() == 0) return FinishCheck(update::CheckResult());
  const auto installer = update::FindInstallerName(*pointer, "macos", architecture_);
  if (!installer) {
    failed.error = update::ErrorKind::kNoUpdateInfo;
    failed.detail = "no installer for this Mac in the latest release";
    return FinishCheck(failed);
  }
  GURL manifest_url(update::ManifestUrl(*pointer, *installer));
  if (HonorsTestSwitches(identity_, test_) && !test_.pointer_url.empty()) {
    // A test server serves the manifest next to its pointer.
    manifest_url = pointer_url_.Resolve(*installer + ".update.json");
  }
  Fetch(manifest_url, kMaxJsonBytes,
        base::BindOnce(&UpdaterService::OnManifest, weak_factory_.GetWeakPtr(), *pointer, *installer));
}

void UpdaterService::OnManifest(update::Pointer pointer, std::string installer, std::optional<std::string> body) {
  update::CheckResult result;
  result.kind = update::CheckResult::Kind::kFailed;
  if (!body) {
    result.error = update::ErrorKind::kOffline;
    return FinishCheck(result);
  }
  const update::Verdict verdict = update::Verify(*body, keys_, ContextNow(), nullptr, &VerifyEd25519);
  if (verdict.result == update::Result::kRollback) return FinishCheck(update::CheckResult());  // this app's build is this release or a later one
  if (verdict.result != update::Result::kAccept) {
    result.error = update::ErrorKind::kManifestRejected;
    result.detail = update::ReasonCode(verdict.result);
    return FinishCheck(result);
  }
  const update::Manifest& manifest = *verdict.manifest;
  const bool test_copy = HonorsTestSwitches(identity_, test_);
  if (manifest.version != pointer.version || (!test_copy && !update::IsReleaseAssetUrl(manifest.url, pointer.tag))) {
    result.error = update::ErrorKind::kManifestRejected;
    result.detail = "the manifest is not the one of the release the pointer names";
    return FinishCheck(result);
  }
  const auto installed = update::ParseVersion(running_version_);
  update::Installed self;
  if (installed) self.version = *installed;
  self.build = InstalledBuild();
  const update::Offer offer = update::Decide(manifest, self, os_version_, Salt());
  if (offer != update::Offer::kOffer) return FinishCheck(update::CheckResult());  // newer-not, too old a system, or not in the rollout yet: nothing to offer
  offered_ = manifest;
  offered_tag_ = pointer.tag;
  update::CheckResult found;
  found.kind = update::CheckResult::Kind::kOffer;
  found.version = manifest.version;
  FinishCheck(found);
}

void UpdaterService::StartDownload() {
  if (updater_.StartDownload() != update::Effect::kDownload || !offered_) return;
  Changed();
  BeginDownload();
}

void UpdaterService::BeginDownload() {
  base::FilePath dir;
  // A private folder of this user's temporary files: the installer is not visible to other users while it is only partly checked.
  if (!base::CreateNewTempDirectory("CrescentUpdate", &dir)) {
    updater_.Failed(update::ErrorKind::kDownloadFailed, "no folder for the download");
    return Changed();
  }
  ::chmod(dir.value().c_str(), 0700);
  download_dir_ = dir;
  auto request = std::make_unique<network::ResourceRequest>();
  GURL url(offered_->url);
  if (HonorsTestSwitches(identity_, test_) && !test_.pointer_url.empty()) {
    // A test server serves the installer next to its pointer: a manifest's own URL must be https, a local test server's is not.
    url = pointer_url_.Resolve(url.ExtractFileName());
  }
  request->url = url;
  request->method = "GET";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  loader_ = network::SimpleURLLoader::Create(std::move(request), kTrafficAnnotation);
  loader_->SetTimeoutDuration(kDownloadTimeout);
  const int64_t total = offered_->size;
  loader_->SetOnDownloadProgressCallback(base::BindRepeating(
      [](base::WeakPtr<UpdaterService> self, int64_t total, uint64_t received) {
        if (!self) return;
        self->updater_.DownloadProgress(static_cast<int64_t>(received), total);
        self->Changed();
      },
      weak_factory_.GetWeakPtr(), total));
  // One byte more than the manifest's size: the cap stops a download that is larger, and the size check then names it.
  loader_->DownloadToFile(g_browser_process->shared_url_loader_factory().get(),
                          base::BindOnce(&UpdaterService::OnDownloaded, weak_factory_.GetWeakPtr()),
                          dir.Append("Crescent-Browser.dmg"), static_cast<int64_t>(total + 1));
}

void UpdaterService::OnDownloaded(base::FilePath file) {
  const bool ok = !file.empty() && loader_ && loader_->NetError() == net::OK;
  loader_.reset();
  if (!ok) {
    updater_.Failed(update::ErrorKind::kDownloadFailed, "");
    base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock()}, base::BindOnce([](base::FilePath dir) { base::DeletePathRecursively(dir); }, download_dir_));
    return Changed();
  }
  updater_.DownloadDone();
  Changed();
  const update::Manifest manifest = *offered_;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](base::FilePath file, update::Manifest manifest) {
            // The size and SHA-256 first, before anything opens the file (docs/releases.md, Verification step 6).
            return update::CheckFile(manifest, DescribeFile(file));
          },
          file, manifest),
      base::BindOnce(&UpdaterService::OnDownloadChecked, weak_factory_.GetWeakPtr(), file));
}

void UpdaterService::OnDownloadChecked(base::FilePath file, update::Result result) {
  if (result != update::Result::kAccept) {
    updater_.Failed(update::ErrorKind::kVerifyFailed, update::ReasonCode(result));
    base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock()}, base::BindOnce([](base::FilePath dir) { base::DeletePathRecursively(dir); }, download_dir_));
    return Changed();
  }
  const Expectation expectation = ExpectationFor(identity_, running_bundle_id_, offered_->version);
  const bool in_place = CanReplaceInPlace(running_bundle_);
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&StageInstaller, file, expectation, running_bundle_, in_place),
      base::BindOnce(&UpdaterService::OnStaged, weak_factory_.GetWeakPtr()));
}

void UpdaterService::OnStaged(StageResult result) {
  switch (result.outcome) {
    case StageResult::Outcome::kStaged:
      staged_app_ = result.staged_app;
      // The installer is no longer needed: the verified app is next to the running one.
      base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock()}, base::BindOnce([](base::FilePath dir) { base::DeletePathRecursively(dir); }, download_dir_));
      updater_.Staged();
      break;
    case StageResult::Outcome::kOpenInstaller:
      staged_dmg_ = result.dmg;
      updater_.StagedForManualInstall();
      break;
    case StageResult::Outcome::kFailed:
      updater_.Failed(result.error, result.detail);
      base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock()}, base::BindOnce([](base::FilePath dir) { base::DeletePathRecursively(dir); }, download_dir_));
      break;
  }
  Changed();
}

void UpdaterService::RestartToUpdate() {
  if (updater_.Restart() != update::Effect::kRestart) return;
  if (updater_.manual_install()) {
    OpenInstaller(staged_dmg_);
    return;
  }
  if (!offered_ || !StartSwap(running_bundle_, staged_app_)) {
    updater_.RestartFailed("the swap could not be started");
    return Changed();
  }
  // The new version's build number is remembered for the app that starts: it knows only its version.
  auto* prefs = g_browser_process->local_state();
  prefs->SetString(kInstalledBuildVersionPref, offered_->version);
  prefs->SetInt64(kInstalledBuildPref, offered_->build);
  // The same flag Chromium's own restart sets: the windows and tabs come back in the new version.
  prefs->SetBoolean(prefs::kRestartLastSessionOnShutdown, true);
  prefs->CommitPendingWrite();
  chrome::AttemptExit();
}

void UpdaterService::Dismiss() {
  updater_.Dismiss();
  if (auto* prefs = g_browser_process->local_state()) prefs->SetString(kDismissedVersionPref, updater_.dismissed_version());
  Changed();
}

}  // namespace crescent::updater
