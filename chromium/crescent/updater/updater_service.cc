// Copyright 2026 Crescent Authors. MIT License.
// The in-app updater's browser service (updater_service.h).
#include "crescent/updater/updater_service.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/auto_reset.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/process/process_handle.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/lifetime/application_lifetime_desktop.h"
#include "chrome/browser/lifetime/switch_utils.h"
#include "components/prefs/pref_service.h"
#include "crescent/updater/updater_endpoints.h"
#include "crescent/updater/updater_install.h"
#include "crescent/updater/updater_prefs.h"
#include "native/core/update/offer.h"
#include "native/core/update/sha256.h"
#include "native/core/update/version.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "third_party/boringssl/src/include/openssl/curve25519.h"

namespace crescent::updater {

namespace {

constexpr char kPointerSwitch[] = "crescent-update-pointer-url";
constexpr char kTestSwitch[] = "crescent-update-test";
constexpr char kTestKeySwitch[] = "crescent-update-test-key";

#if BUILDFLAG(IS_WIN)
constexpr char kPlatform[] = "windows";
constexpr char kInstallerFile[] = "Crescent-Browser.exe";
// A helper of the last run may still be ending when this one starts: what it left behind is removed a little later.
constexpr base::TimeDelta kCleanupDelay = base::Seconds(30);
#else
constexpr char kPlatform[] = "macos";
constexpr char kInstallerFile[] = "Crescent-Browser.dmg";
constexpr base::TimeDelta kCleanupDelay;
#endif

constexpr size_t kMaxJsonBytes = 64 * 1024;
constexpr base::TimeDelta kRequestTimeout = base::Seconds(30);
constexpr base::TimeDelta kDownloadTimeout = base::Minutes(30);
// How long after the start the folder next to the app is looked at for an update that waits for this browser: its helper notices a new browser within a
// fraction of a second. No check asks the network before that.
constexpr base::TimeDelta kPendingLookDelay = base::Seconds(2);

constexpr net::NetworkTrafficAnnotationTag kTrafficAnnotation = net::DefineNetworkTrafficAnnotation("crescent_updater", R"(
    semantics {
      sender: "Crescent Browser updater"
      description:
        "Looks for a newer Crescent Browser release and downloads it. It reads the release pointer on the website, the signed update "
        "manifest of that release on GitHub, and then the installer the manifest names."
      trigger:
        "A short while after the browser starts, every 8 hours, and when the person chooses Check for Updates in Settings > About. A check "
        "that finds a newer release downloads its installer at once, unless the person hid that version from the sidebar; the update row "
        "in the sidebar starts a download that failed again."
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
      last_reviewed: "2026-12-20"
    }
    policy {
      cookies_allowed: NO
      setting:
        "Only the release build updates itself. There is no setting to turn the check off yet."
      policy_exception_justification: "Not implemented."
    })");

// The same request to a local test server (a test copy's --crescent-update-pointer-url): its own annotation, which the request policy lets reach
// loopback only. The release identity never makes a request with it.
constexpr net::NetworkTrafficAnnotationTag kTestTrafficAnnotation = net::DefineNetworkTrafficAnnotation("crescent_updater_test", R"(
    semantics {
      sender: "Crescent Browser updater, test copies"
      description:
        "A test copy of the browser, started with --crescent-update-test, asks a local test server for a release pointer, a manifest and an installer."
      trigger: "The same moments as the updater's ordinary requests, in a test copy only."
      data: "A plain GET request for a file on the local machine."
      destination: LOCAL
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
      setting: "Only a test copy started with --crescent-update-test sends it."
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
    const std::optional<size_t> read = file.ReadAtCurrentPos(base::span<uint8_t>(buffer));
    if (!read || *read == 0) break;
    hash.Update(buffer.data(), *read);
    facts.size += static_cast<int64_t>(*read);
  }
  facts.sha256 = update::Hex(hash.Finish());
  return facts;
}

// Work that waits for a tool or the disk: it may block, may wait for a child process, and need not finish when the browser quits.
constexpr base::TaskTraits kBlockingTraits = {base::MayBlock(), base::WithBaseSyncPrimitives(), base::TaskPriority::USER_VISIBLE,
                                              base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN};
constexpr base::TaskTraits kCleanupTraits = {base::MayBlock(), base::TaskPriority::BEST_EFFORT, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN};

void DeleteFolder(base::FilePath dir) {
  if (!dir.empty()) base::DeletePathRecursively(dir);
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

UpdaterService::UpdaterService(const base::FilePath& /*user_data_dir*/, TestSwitches test)
    : identity_(Identity::kTestCopy), test_(std::move(test)), updater_(update::Options{.enabled = false}, 0) {
  const RunningApp app = DescribeRunningApp();
  running_bundle_ = app.bundle;
  running_bundle_id_ = app.bundle_id;
  running_version_ = app.version;
  running_update_build_ = app.update_build;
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
  relaunch_runner_ = base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::BLOCK_SHUTDOWN});
  updater_ = update::Updater(OptionsFor(identity_, test_), base::Time::Now().ToTimeT());
  if (auto* prefs = g_browser_process->local_state()) updater_.SetDismissedVersion(prefs->GetString(kDismissedVersionPref));
  if (!UpdatesRun(identity_, test_)) return;
  // A staging folder an earlier run left next to the app is stale unless a swap or another browser still holds it (the folder's pid files).
  base::ThreadPool::PostDelayedTask(FROM_HERE, kCleanupTraits, base::BindOnce([](base::FilePath bundle) { RemoveStaleStaging(bundle); }, running_bundle_),
                                    kCleanupDelay);
  // A quit that is called off (a "Leave site?" answered Stay) takes the relaunch request back.
  pending_timer_.Start(FROM_HERE, kPendingLookDelay, base::BindOnce(&UpdaterService::LookForPendingUpdate, base::Unretained(this)));
  closing_subscription_ = chrome::AddClosingAllBrowsersCallback(base::BindRepeating(&UpdaterService::OnClosingAllBrowsers, base::Unretained(this)));
  ScheduleNextCheck();
}

UpdaterService::~UpdaterService() {
  cancel_->store(true);  // a staging in flight ends its tool and unmounts the image
}

update::Context UpdaterService::ContextNow(const std::string& arch) const {
  update::Context context;
  context.expect = {"Crescent Browser", "stable", kPlatform, arch};
  context.now = base::Time::Now().ToTimeT();
  context.installed_build = InstalledBuild();
  return context;
}

int64_t UpdaterService::InstalledBuild() const {
  // The build the signed Info.plist names comes first; Local State remembers the build of an update this app installed, for a build without one.
  if (running_update_build_ > 0) return running_update_build_;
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
  if (notifying_) {
    change_pending_ = true;
    return;
  }
  base::AutoReset<bool> notifying(&notifying_, true);
  do {
    change_pending_ = false;
    for (Observer& observer : observers_) observer.OnUpdaterChanged();
  } while (change_pending_);
}

// The next check is one timer set for its time (the first one a minute after launch, the others a day after a check finished), on the wall clock so
// that a computer that slept is checked when it wakes.
void UpdaterService::ScheduleNextCheck(base::TimeDelta at_least) {
  if (updater_.phase() == update::Phase::kDisabled) return;
  const base::Time when = std::max(base::Time::FromTimeT(updater_.next_check_at()), base::Time::Now() + at_least);
  check_timer_.Start(FROM_HERE, when, this, &UpdaterService::Tick);
}

void UpdaterService::Tick() {
  if (updater_.Tick(base::Time::Now().ToTimeT()) == update::Effect::kCheck) {
    BeginCheck();
  } else {
    ScheduleNextCheck(base::Minutes(1));  // not due: a download or a staged update is in hand. Look again in a minute.
  }
}

void UpdaterService::CheckNow() {
  if (updater_.CheckNow(base::Time::Now().ToTimeT()) == update::Effect::kCheck) BeginCheck();
}

void UpdaterService::BeginCheck() {
  updater_.CheckStarted();
  Changed();
  if (!pending_looked_) {  // (asked for in the first seconds: OnPendingUpdate goes on)
    check_waits_ = true;
    return;
  }
  Fetch(pointer_url_, kMaxJsonBytes, base::BindOnce(&UpdaterService::OnPointer, weak_factory_.GetWeakPtr()));
}

// The app was quit for an update and opened again before the swap: the update is still there, checked and ready, and its helper waits for this browser now.
void UpdaterService::LookForPendingUpdate() {
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, kBlockingTraits,
                                               base::BindOnce(&FindPendingUpdate, running_bundle_, running_bundle_id_, running_version_),
                                               base::BindOnce(&UpdaterService::OnPendingUpdate, weak_factory_.GetWeakPtr()));
}

void UpdaterService::OnPendingUpdate(std::optional<PendingUpdate> pending) {
  pending_looked_ = true;
  const bool check = std::exchange(check_waits_, false);
  if (pending) {
    staged_app_ = pending->staged_app;
    updater_.Adopt(pending->version);
    return Changed();
  }
  if (check) Fetch(pointer_url_, kMaxJsonBytes, base::BindOnce(&UpdaterService::OnPointer, weak_factory_.GetWeakPtr()));
}

// A test copy started for an updater test may talk to its loopback server; the release identity never does.
bool UpdaterService::UsesTestEndpoints(const GURL& url) const { return HonorsTestSwitches(identity_, test_) && IsUpdaterTestEndpoint(url); }

void UpdaterService::Fetch(const GURL& url, size_t max_bytes, base::OnceCallback<void(Fetched)> done) {
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = "GET";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_BYPASS_CACHE | net::LOAD_DISABLE_CACHE;  // a stale release pointer would hide a release
  const bool test_server = UsesTestEndpoints(url);
  loader_ = network::SimpleURLLoader::Create(std::move(request), test_server ? kTestTrafficAnnotation : kTrafficAnnotation);
  loader_->SetTimeoutDuration(kRequestTimeout);
  auto* raw = loader_.get();
  raw->DownloadToString(
      g_browser_process->shared_url_loader_factory().get(),
      base::BindOnce(
          [](base::WeakPtr<UpdaterService> self, base::OnceCallback<void(Fetched)> done, std::optional<std::string> body) {
            if (!self) return;
            Fetched fetched;
            if (self->loader_) {
              fetched.net_error = self->loader_->NetError();
              if (const auto* info = self->loader_->ResponseInfo(); info && info->headers) fetched.http_status = info->headers->response_code();
              // A redirect may only lead to the updater's own hosts (the network policy blocks the others as well).
              const GURL final_url = self->loader_->GetFinalURL();
              const bool allowed = IsUpdaterEndpoint(final_url) || self->UsesTestEndpoints(final_url);
              if (body && !allowed) {
                fetched.redirect_refused = true;
                body.reset();
              }
            }
            fetched.body = std::move(body);
            if (fetched.http_status != 200) fetched.body.reset();
            self->loader_.reset();
            std::move(done).Run(std::move(fetched));
          },
          weak_factory_.GetWeakPtr(), std::move(done)),
      max_bytes);
}

// What a fetch that gave no body comes to: a server that answered with an error status is that, not "offline"; a request the browser's own network
// policy blocked is that.
update::CheckResult UpdaterService::Failure(const Fetched& fetched) const {
  update::CheckResult failed;
  failed.kind = update::CheckResult::Kind::kFailed;
  if (fetched.redirect_refused) {
    failed.error = update::ErrorKind::kNoUpdateInfo;
    failed.detail = "the server sent the request somewhere this browser does not accept";
  } else if (fetched.http_status != 0 && fetched.http_status != 200) {
    failed.error = update::ErrorKind::kServerAnswered;
    failed.detail = base::NumberToString(fetched.http_status);
  } else if (fetched.net_error == net::ERR_BLOCKED_BY_CLIENT) {
    failed.error = update::ErrorKind::kNoUpdateInfo;
    failed.detail = "blocked by this browser's network rules";
  } else {
    failed.error = update::ErrorKind::kOffline;
  }
  return failed;
}

void UpdaterService::FinishCheck(const update::CheckResult& result) {
  const update::Effect effect = updater_.CheckFinished(base::Time::Now().ToTimeT(), result);
  ScheduleNextCheck();
  // An update that was found is downloaded and staged right away, without a click (the core says when: not for a version the person hid). Started
  // before the change is told, so the row goes straight to "Downloading".
  if (effect == update::Effect::kDownload) StartDownload();
  Changed();
}

void UpdaterService::OnPointer(Fetched fetched) {
  if (!fetched.body) return FinishCheck(Failure(fetched));
  update::CheckResult failed;
  failed.kind = update::CheckResult::Kind::kFailed;
  const auto pointer = update::ParsePointer(*fetched.body);
  if (!pointer) {
    failed.error = update::ErrorKind::kNoUpdateInfo;
    failed.detail = "the release pointer is not one this browser accepts";
    return FinishCheck(failed);
  }
  // The running release needs no manifest: the pointer's own release is this app (or older), and nothing is fetched for it.
  const auto installed = update::ParseVersion(running_version_);
  const auto offered = update::ParseVersion(pointer->version);
  if (installed && offered && *offered <= *installed) return FinishCheck(update::CheckResult());
  const auto installer = update::FindInstallerName(*pointer, kPlatform, architecture_);
  const auto arch = installer ? update::InstallerArch(*installer) : std::nullopt;
  if (!installer || !arch) {
    failed.error = update::ErrorKind::kNoUpdateInfo;
    failed.detail = "no installer for this computer in the latest release";
    return FinishCheck(failed);
  }
  offered_arch_ = *arch;  // "universal" when the pointer offered only the universal installer: the manifest then names that arch
  GURL manifest_url(update::ManifestUrl(*pointer, *installer));
  if (HonorsTestSwitches(identity_, test_) && !test_.pointer_url.empty()) {
    // A test server serves the manifest next to its pointer.
    manifest_url = pointer_url_.Resolve(*installer + ".update.json");
  }
  Fetch(manifest_url, kMaxJsonBytes, base::BindOnce(&UpdaterService::OnManifest, weak_factory_.GetWeakPtr(), *pointer, *installer));
}

void UpdaterService::OnManifest(update::Pointer pointer, std::string installer, Fetched fetched) {
  if (!fetched.body) return FinishCheck(Failure(fetched));
  update::CheckResult result;
  result.kind = update::CheckResult::Kind::kFailed;
  const auto running = update::ParseVersion(running_version_);
  update::Installed self;
  if (running) self.version = *running;
  self.build = InstalledBuild();
  // "Is it newer" first, then "is it in date": an old release's manifest that has expired is no news and no error.
  const update::Evaluation evaluation =
      update::Evaluate(*fetched.body, keys_, ContextNow(offered_arch_), self, os_version_, Salt(), &VerifyEd25519);
  if (evaluation.kind == update::Evaluation::Kind::kNotOffered) return FinishCheck(update::CheckResult());
  if (evaluation.kind == update::Evaluation::Kind::kRefused) {
    switch (evaluation.verdict.result) {
      case update::Result::kRollback: return FinishCheck(update::CheckResult());  // this app's build is this release or a later one
      case update::Result::kExpired:
      case update::Result::kNotYetValid:
        result.error = update::ErrorKind::kClock;
        break;
      default:
        result.error = update::ErrorKind::kManifestRejected;
        break;
    }
    result.detail = update::ReasonCode(evaluation.verdict.result);
    return FinishCheck(result);
  }
  const update::Manifest& manifest = *evaluation.verdict.manifest;
  const bool test_copy = HonorsTestSwitches(identity_, test_);
  if (manifest.version != pointer.version || (!test_copy && !update::IsReleaseAssetUrl(manifest.url, pointer.tag))) {
    result.error = update::ErrorKind::kManifestRejected;
    result.detail = "the manifest is not the one of the release the pointer names";
    return FinishCheck(result);
  }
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

void UpdaterService::DiscardDownload() {
  base::ThreadPool::PostTask(FROM_HERE, kCleanupTraits, base::BindOnce(&DeleteFolder, download_dir_));
  download_dir_.clear();
}

// A private folder of this user's temporary files, made off the UI thread: the installer is not visible to other users while it is only partly checked.
void UpdaterService::BeginDownload() {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kCleanupTraits,
      base::BindOnce([]() {
        base::FilePath dir;
        if (!base::CreateNewTempDirectory(FILE_PATH_LITERAL("CrescentUpdate"), &dir)) return base::FilePath();
#if BUILDFLAG(IS_POSIX)
        base::SetPosixFilePermissions(dir, 0700);
#endif
        base::WriteFile(dir.AppendASCII(kDownloadOwnerFile), base::NumberToString(base::GetCurrentProcId()));
        return dir;
      }),
      base::BindOnce(&UpdaterService::OnDownloadFolder, weak_factory_.GetWeakPtr()));
}

void UpdaterService::OnDownloadFolder(base::FilePath dir) {
  if (dir.empty()) {
    updater_.Failed(update::ErrorKind::kDownloadFailed, "no folder for the download");
    return Changed();
  }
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
  const bool test_server = UsesTestEndpoints(url);
  loader_ = network::SimpleURLLoader::Create(std::move(request), test_server ? kTestTrafficAnnotation : kTrafficAnnotation);
  loader_->SetTimeoutDuration(kDownloadTimeout);
  const int64_t total = offered_->size;
  loader_->SetOnDownloadProgressCallback(base::BindRepeating(
      [](base::WeakPtr<UpdaterService> self, int64_t total, uint64_t received) {
        if (!self) return;
        self->updater_.DownloadProgress(static_cast<int64_t>(received), total);
        self->Changed();
      },
      weak_factory_.GetWeakPtr(), total));
  // One byte more than the manifest's size: a body that is larger than the cap fails (and is reported as a size mismatch), one that is exactly one
  // byte over is saved and the size check names it.
  loader_->DownloadToFile(g_browser_process->shared_url_loader_factory().get(),
                          base::BindOnce(&UpdaterService::OnDownloaded, weak_factory_.GetWeakPtr()),
                          dir.AppendASCII(kInstallerFile), total + 1);
}

void UpdaterService::OnDownloaded(base::FilePath file) {
  const int net_error = loader_ ? loader_->NetError() : net::ERR_FAILED;
  const GURL final_url = loader_ ? loader_->GetFinalURL() : GURL();
  loader_.reset();
  const bool allowed = IsUpdaterEndpoint(final_url) || UsesTestEndpoints(final_url);
  if (file.empty() || net_error != net::OK || !allowed) {
    if (net_error == net::ERR_INSUFFICIENT_RESOURCES) {
      updater_.Failed(update::ErrorKind::kVerifyFailed, update::ReasonCode(update::Result::kSizeMismatch));  // more bytes than the manifest says
    } else {
      updater_.Failed(update::ErrorKind::kDownloadFailed, "");
    }
    DiscardDownload();
    return Changed();
  }
  updater_.DownloadDone();
  Changed();
  const update::Manifest manifest = *offered_;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kBlockingTraits,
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
    DiscardDownload();
    return Changed();
  }
  const Expectation expectation = ExpectationFor(identity_, running_bundle_id_, offered_->version);
  // Mounting, the signature checks, the copy and Gatekeeper's assessment all wait for tools: off the UI thread, and given up on if the browser quits.
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kBlockingTraits, base::BindOnce(&StageInstaller, file, expectation, running_bundle_, cancel_),
      base::BindOnce(&UpdaterService::OnStaged, weak_factory_.GetWeakPtr()));
}

void UpdaterService::OnStaged(StageResult result) {
  switch (result.outcome) {
    case StageResult::Outcome::kStaged: {
      staged_app_ = result.staged_app;
      // The installer is no longer needed: the verified app is next to the running one.
      DiscardDownload();
      // The new version's build number is remembered for the app that starts, for a build that does not carry its own (CrescentUpdateBuild).
      if (auto* prefs = g_browser_process->local_state()) {
        prefs->SetString(kInstalledBuildVersionPref, offered_->version);
        prefs->SetInt64(kInstalledBuildPref, offered_->build);
      }
      // The swap helper starts now and waits for this process to exit, however it exits: a plain quit swaps too.
      const auto requirement = SwapRequirement(ExpectationFor(identity_, running_bundle_id_, offered_->version));
      if (!requirement) {
        updater_.Failed(update::ErrorKind::kInstallFailed, "no codesign requirement for the update");
        base::ThreadPool::PostTask(FROM_HERE, kCleanupTraits, base::BindOnce(&DeleteFolder, staged_app_.DirName()));
        return Changed();
      }
      base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, kBlockingTraits, base::BindOnce(&StartSwapHelper, running_bundle_, staged_app_, *requirement),
          base::BindOnce(&UpdaterService::OnHelperStarted, weak_factory_.GetWeakPtr()));
      return;
    }
    case StageResult::Outcome::kOpenInstaller:
      staged_dmg_ = result.dmg;
      updater_.StagedForManualInstall();
      break;
    case StageResult::Outcome::kFailed:
      updater_.Failed(result.error, result.detail);
      DiscardDownload();
      break;
  }
  Changed();
}

void UpdaterService::OnHelperStarted(bool started) {
  if (started) {
    updater_.Staged();
  } else {
    updater_.Failed(update::ErrorKind::kInstallFailed, "the update helper could not start");
    base::ThreadPool::PostTask(FROM_HERE, kCleanupTraits, base::BindOnce(&DeleteFolder, staged_app_.DirName()));
  }
  Changed();
}

void UpdaterService::RestartToUpdate() {
  if (updater_.Restart() != update::Effect::kRestart) return;
  if (updater_.manual_install()) {
    OpenInstaller(staged_dmg_);
    return;
  }
  if (staged_app_.empty() || relaunch_requested_) return;
  // The new app starts with this one's switches, filtered as Chromium filters its own restarts.
  base::CommandLine::SwitchMap switch_map = base::CommandLine::ForCurrentProcess()->GetSwitches();
  switches::RemoveSwitchesForAutostart(&switch_map);
  std::vector<std::pair<std::string, std::string>> switch_list;
#if BUILDFLAG(IS_WIN)
  for (const auto& [name, value] : switch_map) switch_list.emplace_back(name, base::WideToUTF8(value));
#else
  switch_list.assign(switch_map.begin(), switch_map.end());
#endif
  relaunch_runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&RequestRelaunch, staged_app_, RelaunchSwitchesText(switch_list)),
                                               base::BindOnce(&UpdaterService::OnRelaunchRequested, weak_factory_.GetWeakPtr()));
}

void UpdaterService::OnRelaunchRequested(bool requested) {
  if (!requested) {
    updater_.RestartFailed("the restart could not be requested");
    return Changed();
  }
  // The helper opens the new app once, after the swap (with --restore-last-session): nothing is set in Local State, so a quit that does not
  // happen leaves nothing behind but the request file, which is taken back when the quit is called off or does not happen within two minutes.
  relaunch_requested_ = true;
  relaunch_timer_.Start(FROM_HERE, base::Minutes(2), base::BindOnce(&UpdaterService::OnRelaunchTimeout, base::Unretained(this)));
  if (auto* prefs = g_browser_process->local_state()) prefs->CommitPendingWrite();
  chrome::AttemptExit();
}

void UpdaterService::OnClosingAllBrowsers(bool closing) {
  quit_in_progress_ = closing;
  if (!closing) WithdrawRelaunch();
}

// The quit did not finish within two minutes: take the request back, unless the quit is still going (a "Leave site?" prompt is waiting for an answer;
// if it is then called off, OnClosingAllBrowsers(false) takes the request back).
void UpdaterService::OnRelaunchTimeout() {
  if (!quit_in_progress_) WithdrawRelaunch();
}

void UpdaterService::WithdrawRelaunch() {
  if (!relaunch_requested_) return;
  relaunch_requested_ = false;
  relaunch_timer_.Stop();
  relaunch_runner_->PostTask(FROM_HERE, base::BindOnce(&CancelRelaunch, staged_app_));
}

void UpdaterService::Dismiss() {
  updater_.Dismiss();
  if (auto* prefs = g_browser_process->local_state()) prefs->SetString(kDismissedVersionPref, updater_.dismissed_version());
  Changed();
}

}  // namespace crescent::updater
