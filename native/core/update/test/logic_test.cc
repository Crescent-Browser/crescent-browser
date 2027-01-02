// Copyright 2026 Crescent Authors. MIT License.
// The updater core without a crypto provider: SHA-256, versions, the release pointer, the offer rules, and the state machine.
#include <optional>
#include <string>

#include "native/core/update/offer.h"
#include "native/core/update/pointer.h"
#include "native/core/update/sha256.h"
#include "native/core/update/updater.h"
#include "native/core/update/version.h"
#include "native/core/update/test/check.h"

using namespace crescent::update;
using namespace crescent::update::test;

namespace {

void TestSha256() {
  CHECK_EQ(Hex(Sha256Of("")), std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
  CHECK_EQ(Hex(Sha256Of("abc")), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  CHECK_EQ(Hex(Sha256Of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
           std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
  // One million 'a', in uneven pieces: the buffer's edges.
  Sha256 hash;
  std::string piece(997, 'a');
  size_t left = 1000000;
  while (left > 0) {
    const size_t n = left < piece.size() ? left : piece.size();
    hash.Update(piece.data(), n);
    left -= n;
  }
  CHECK_EQ(Hex(hash.Finish()), std::string("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
  // The padding edges: 55, 56, 63, 64 and 65 bytes.
  CHECK_EQ(Hex(Sha256Of(std::string(55, 'a'))), std::string("9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"));
  CHECK_EQ(Hex(Sha256Of(std::string(56, 'a'))), std::string("b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"));
  CHECK_EQ(Hex(Sha256Of(std::string(64, 'a'))), std::string("ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"));
}

void TestVersions() {
  CHECK(ParseVersion("0.1.1").has_value());
  CHECK(ParseVersion("12345.0.99999").has_value());
  CHECK(!ParseVersion("1.2"));
  CHECK(!ParseVersion("1.2.3.4"));
  CHECK(!ParseVersion("01.2.3"));
  CHECK(!ParseVersion("1.2.123456"));
  CHECK(!ParseVersion("1..3"));
  CHECK(!ParseVersion("1.2.3 "));
  CHECK(!ParseVersion("v1.2.3"));
  CHECK(!ParseVersion(""));
  CHECK(*ParseVersion("0.1.2") > *ParseVersion("0.1.1"));
  CHECK(*ParseVersion("0.10.0") > *ParseVersion("0.9.9"));
  CHECK(*ParseVersion("1.0.0") > *ParseVersion("0.99999.99999"));
  CHECK(ParseSystemVersion("15").has_value());
  CHECK(ParseSystemVersion("15.4").has_value());
  CHECK(ParseSystemVersion("26.1.2").has_value());
  CHECK(!ParseSystemVersion("26.1.2.3"));
  CHECK(!ParseSystemVersion("1000"));
  CHECK(*ParseSystemVersion("15") == *ParseSystemVersion("15.0.0"));
  CHECK(*ParseSystemVersion("15.4") > *ParseSystemVersion("15.3.9"));
}

constexpr const char kRealPointer[] = R"({
  "schemaVersion": 1,
  "repository": "Crescent-Browser/crescent-browser",
  "release": {"tag": "desktop-v0.1.1", "url": "https://github.com/Crescent-Browser/crescent-browser/releases/tag/desktop-v0.1.1"},
  "downloads": [{"target": "macos-arm64", "name": "Crescent-Browser-v0.1.1-macos-arm64.dmg", "url": "https://x", "size": 180502747, "sha256": "f0"}]
})";

std::string PointerWith(const std::string& repository, const std::string& tag, const std::string& schema = "1") {
  return "{\"schemaVersion\":" + schema + ",\"repository\":\"" + repository + "\",\"release\":{\"tag\":\"" + tag +
         "\"},\"downloads\":[{\"target\":\"macos-arm64\",\"name\":\"n.dmg\"}]}";
}

void TestPointer() {
  const auto real = ParsePointer(kRealPointer);
  CHECK(real.has_value());
  if (real) {
    CHECK_EQ(real->tag, std::string("desktop-v0.1.1"));
    CHECK_EQ(real->version, std::string("0.1.1"));
    CHECK(FindInstallerName(*real, "macos", "arm64") == std::optional<std::string>("Crescent-Browser-v0.1.1-macos-arm64.dmg"));
    CHECK(!FindInstallerName(*real, "macos", "x64"));
    CHECK_EQ(ManifestUrl(*real, "Crescent-Browser-v0.1.1-macos-arm64.dmg"),
             std::string("https://github.com/Crescent-Browser/crescent-browser/releases/download/desktop-v0.1.1/Crescent-Browser-v0.1.1-macos-arm64.dmg.update.json"));
  }
  // The file the repository publishes today.
  CHECK(ParsePointer(ReadFile(std::string(CRESCENT_UPDATE_TEST_DIR) + "/releases.json")).has_value());
  const std::string repo = "Crescent-Browser/crescent-browser";
  CHECK(ParsePointer(PointerWith(repo, "desktop-v0.1.2")).has_value());
  CHECK(ParsePointer(PointerWith(repo, "desktop-v10.20.30")).has_value());
  CHECK(!ParsePointer(PointerWith("Crescent-Browser/other", "desktop-v0.1.2")));
  CHECK(!ParsePointer(PointerWith("crescent-browser/crescent-browser", "desktop-v0.1.2")));
  CHECK(!ParsePointer(PointerWith(repo, "ios-v1.0.0")));
  CHECK(!ParsePointer(PointerWith(repo, "browser-v0.1.0")));
  CHECK(!ParsePointer(PointerWith(repo, "desktop-v0.1")));
  CHECK(!ParsePointer(PointerWith(repo, "desktop-v0.1.2-beta")));
  CHECK(!ParsePointer(PointerWith(repo, "desktop-v01.1.2")));
  CHECK(!ParsePointer(PointerWith(repo, "desktop-v1.1.123456")));
  CHECK(!ParsePointer(PointerWith(repo, "Desktop-v1.1.2")));
  CHECK(!ParsePointer(PointerWith(repo, "desktop-v1.1.2/../x")));
  CHECK(!ParsePointer(PointerWith(repo, "desktop-v0.1.2", "2")));
  CHECK(!ParsePointer(PointerWith(repo, "desktop-v0.1.2", "\"1\"")));
  CHECK(!ParsePointer("[]"));
  CHECK(!ParsePointer(""));
  CHECK(!ParsePointer("{\"schemaVersion\":1}"));
  CHECK(!ParsePointer(PointerWith(repo, "desktop-v0.1.2") + " x"));
  CHECK(!ParsePointer("{\"schemaVersion\":1,\"schemaVersion\":1,\"repository\":\"" + repo + "\",\"release\":{\"tag\":\"desktop-v0.1.2\"},\"downloads\":[]}"));
  // A download whose file is not named for the tag is not looked up.
  auto odd = ParsePointer(PointerWith(repo, "desktop-v0.1.2"));
  CHECK(odd.has_value() && !FindInstallerName(*odd, "macos", "arm64"));
  const auto both = ParsePointer(R"({"schemaVersion":1,"repository":"Crescent-Browser/crescent-browser","release":{"tag":"desktop-v0.1.7"},"downloads":[
      {"target":"macos-arm64","name":"Crescent-Browser-v0.1.7-macos-arm64.dmg"},{"target":"windows-x64","name":"Crescent-Browser-v0.1.7-windows-x64.exe"}]})");
  CHECK(both.has_value());
  if (both) {
    CHECK(FindInstallerName(*both, "windows", "x64") == std::optional<std::string>("Crescent-Browser-v0.1.7-windows-x64.exe"));
    CHECK(FindInstallerName(*both, "macos", "arm64") == std::optional<std::string>("Crescent-Browser-v0.1.7-macos-arm64.dmg"));
    CHECK(!FindInstallerName(*both, "windows", "arm64"));
    CHECK(!FindInstallerName(*both, "macos", "x64"));
  }
  CHECK(IsReleaseAssetUrl("https://github.com/Crescent-Browser/crescent-browser/releases/download/desktop-v0.1.1/Crescent-Browser-v0.1.1-macos-arm64.dmg", "desktop-v0.1.1"));
  CHECK(!IsReleaseAssetUrl("https://github.com/Crescent-Browser/crescent-browser/releases/download/desktop-v0.1.1/Crescent-Browser-v0.1.1-macos-arm64.dmg", "desktop-v0.1.2"));
  CHECK(!IsReleaseAssetUrl("https://github.com/Other/crescent-browser/releases/download/desktop-v0.1.1/a.dmg", "desktop-v0.1.1"));
  CHECK(!IsReleaseAssetUrl("https://evil.example/Crescent-Browser/crescent-browser/releases/download/desktop-v0.1.1/a.dmg", "desktop-v0.1.1"));
  CHECK(!IsReleaseAssetUrl("https://github.com/Crescent-Browser/crescent-browser/releases/download/desktop-v0.1.1/a/b.dmg", "desktop-v0.1.1"));
}

Manifest SampleManifest() {
  Manifest m;
  m.version = "0.1.2";
  m.build = 3;
  m.minimum_system_version = "15.4";
  m.rollout_ten_thousandths = 10000;
  return m;
}

void TestOffer() {
  const Installed installed{*ParseVersion("0.1.1"), 0};
  Manifest m = SampleManifest();
  CHECK(Decide(m, installed, "26.1", "salt") == Offer::kOffer);
  CHECK(Decide(m, installed, "15.4", "salt") == Offer::kOffer);
  CHECK(Decide(m, installed, "15.3.9", "salt") == Offer::kSystemTooOld);
  CHECK(Decide(m, installed, "garbage", "salt") == Offer::kSystemTooOld);
  m.version = "0.1.1";
  CHECK(Decide(m, installed, "26.1", "salt") == Offer::kNotNewer);
  m.version = "0.1.0";
  CHECK(Decide(m, installed, "26.1", "salt") == Offer::kNotNewer);
  // The same version with a higher build counts only when the installed build is known.
  m.version = "0.1.1";
  m.build = 5;
  CHECK(Decide(m, Installed{*ParseVersion("0.1.1"), 2}, "26.1", "salt") == Offer::kOffer);
  CHECK(Decide(m, Installed{*ParseVersion("0.1.1"), 5}, "26.1", "salt") == Offer::kNotNewer);
  m = SampleManifest();
  m.rollout_ten_thousandths = 0;
  CHECK(Decide(m, installed, "26.1", "salt") == Offer::kOutsideRollout);

  // The bucket: SHA-256("salt" || "0.1.2"), first 8 bytes.
  const uint64_t bucket = RolloutBucket("salt", "0.1.2");
  CHECK_EQ(bucket, RolloutBucket("salt", "0.1.2"));
  CHECK(bucket != RolloutBucket("salt2", "0.1.2"));
  CHECK(bucket != RolloutBucket("salt", "0.1.3"));
  const auto digest = Sha256Of("salt0.1.2");
  uint64_t expected = 0;
  for (int i = 0; i < 8; ++i) expected = (expected << 8) | digest[static_cast<size_t>(i)];
  CHECK_EQ(bucket, expected);
  // The rule's edges in exact integers.
  CHECK(!InRollout(0, 0));
  CHECK(InRollout(0, 1));
  CHECK(InRollout(UINT64_MAX, 10000));
  CHECK(InRollout(9223372036854775807ull, 5001));        // just under 0.5 x 2^64
  CHECK(!InRollout(9223372036854775808ull, 5000));       // exactly 0.5 x 2^64 is not below 0.5
  CHECK(InRollout(9223372036854775807ull, 5000));
  // k = 1: the threshold is ceil(2^64 / 10000) = 1844674407370956.
  CHECK(InRollout(1844674407370955ull, 1));
  CHECK(!InRollout(1844674407370956ull, 1));
  // A hundred thousand salts fall into a 25 percent rollout about a quarter of the time.
  int in = 0;
  for (int i = 0; i < 100000; ++i) in += InRollout(RolloutBucket("salt-" + std::to_string(i), "0.1.2"), 2500) ? 1 : 0;
  CHECK(in > 24000 && in < 26000);
  // The same installation keeps its answer when the rollout widens.
  for (int i = 0; i < 1000; ++i) {
    const uint64_t b = RolloutBucket("s" + std::to_string(i), "0.2.0");
    if (InRollout(b, 2500)) CHECK(InRollout(b, 5000));
  }
}

CheckResult Offered(const char* version) {
  CheckResult r;
  r.kind = CheckResult::Kind::kOffer;
  r.version = version;
  return r;
}
CheckResult UpToDate() { return CheckResult(); }
CheckResult FailedCheck(ErrorKind kind, const char* detail = "") {
  CheckResult r;
  r.kind = CheckResult::Kind::kFailed;
  r.error = kind;
  r.detail = detail;
  return r;
}

void TestUrlsAndInstallers() {
  CHECK(ValidManifestUrl("https://github.com/Crescent-Browser/crescent-browser/releases/download/desktop-v0.1.1/a.dmg"));
  CHECK(ValidManifestUrl("https://release-assets.githubusercontent.com/x"));
  CHECK(!ValidManifestUrl("https://1.2.3.4/a.dmg"));        // an IPv4 host is no DNS name
  CHECK(!ValidManifestUrl("https://example.123/a.dmg"));
  CHECK(!ValidManifestUrl("https://127.0.0.1:8443/a.dmg"));
  CHECK(ValidManifestUrl("https://123.example.com/a.dmg"));  // a digit label that is not the last
  CHECK(!ValidManifestUrl("https://localhost/a.dmg"));
  CHECK(InstallerArch("Crescent-Browser-v0.1.1-macos-arm64.dmg") == std::optional<std::string>("arm64"));
  CHECK(InstallerArch("Crescent-Browser-v0.1.1-macos-x64.dmg") == std::optional<std::string>("x64"));
  CHECK(InstallerArch("Crescent-Browser-v0.1.1-macos-universal.dmg") == std::optional<std::string>("universal"));
  CHECK(!InstallerArch("Crescent-Browser-v0.1.1-linux-x64.tar.gz"));
  CHECK(!InstallerArch("macos-arm64.dmg.zip"));
  CHECK(InstallerArch("Crescent-Browser-v0.1.7-windows-x64.exe") == std::optional<std::string>("x64"));
  CHECK(!InstallerArch("Crescent-Browser-v0.1.7-windows-x64.dmg"));  // each platform's own kind of file
  CHECK(!InstallerArch("Crescent-Browser-v0.1.7-macos-x64.exe"));
}

void TestUpdater() {
  // A test copy: nothing runs, and it says why.
  {
    Options off;
    off.enabled = false;
    Updater u(off, 1000);
    CHECK(u.phase() == Phase::kDisabled);
    CHECK(u.Tick(1000000) == Effect::kNone);
    CHECK(u.CheckNow(1000) == Effect::kNone);
    CHECK(u.StartDownload() == Effect::kNone);
    CHECK_EQ(u.Message(), std::string("Updates are off for test copies"));
    CHECK(!u.RowVisible());
  }
  CHECK(IsReleaseBundleId("com.crescentbrowser.macos"));
  CHECK(!IsReleaseBundleId("com.crescentbrowser.macos.dev"));
  CHECK(!IsReleaseBundleId("com.crescentbrowser.macos.qa"));
  CHECK(!IsReleaseBundleId("com.crescentbrowser.macos.qa.run7"));
  CHECK(IsReleaseBundleId("CrescentBrowser.Crescent"));  // Windows
  CHECK(!IsReleaseBundleId("CrescentBrowser.Dev"));
  CHECK(!IsReleaseBundleId("com.crescentbrowser.ios"));
  CHECK(!IsReleaseBundleId(""));

  Options options;
  Updater u(options, 1000);
  CHECK(u.phase() == Phase::kIdle);
  CHECK(u.Tick(1059) == Effect::kNone);  // a short delay after launch
  CHECK(u.Tick(1060) == Effect::kCheck);
  CHECK(u.Restart() == Effect::kNone);
  CHECK(u.StartDownload() == Effect::kNone);
  u.CheckStarted();
  CHECK(u.phase() == Phase::kChecking);
  CHECK_EQ(u.Message(), std::string("Checking for updates\xE2\x80\xA6"));
  CHECK(u.CheckNow(1061) == Effect::kNone);  // one at a time
  CHECK(u.Tick(1000000) == Effect::kNone);
  u.CheckFinished(1070, UpToDate());
  CHECK(u.phase() == Phase::kUpToDate);
  CHECK_EQ(u.Message(), std::string("Crescent Browser is up to date"));
  CHECK(!u.RowVisible());
  CHECK_EQ(u.next_check_at(), int64_t{1070 + 8 * 3600});  // every 8 hours, as Arc checks
  CHECK(u.Tick(1070 + 8 * 3600 - 1) == Effect::kNone);
  CHECK(u.Tick(1070 + 8 * 3600) == Effect::kCheck);
  CHECK(u.CheckNow(2000) == Effect::kCheck);  // "Check now" any time

  // An update: row, download, progress, ready, restart. The check that finds it asks for the download at once.
  u.CheckStarted();
  CHECK(u.CheckFinished(100000, Offered("0.1.2")) == Effect::kDownload);
  CHECK(u.phase() == Phase::kAvailable);
  CHECK(u.RowVisible() && u.RowClickable());
  CHECK_EQ(u.RowText(), std::string("Update available \xC2\xB7 v0.1.2"));
  CHECK(u.Restart() == Effect::kNone);
  CHECK(u.StartDownload() == Effect::kDownload);
  CHECK(u.StartDownload() == Effect::kNone);
  CHECK(u.phase() == Phase::kDownloading);
  CHECK(!u.RowClickable());
  CHECK_EQ(u.RowText(), std::string("Downloading v0.1.2"));
  u.DownloadProgress(45, 100);
  CHECK_EQ(u.progress_percent(), 45);
  CHECK_EQ(u.RowText(), std::string("Downloading v0.1.2 (45%)"));
  CHECK_EQ(u.Message(), std::string("Downloading v0.1.2 (45%)"));
  u.DownloadProgress(500, 100);
  CHECK_EQ(u.progress_percent(), 100);
  CHECK(u.CheckNow(100001) == Effect::kNone);  // no new check while it downloads
  CHECK(u.Tick(100000000) == Effect::kNone);
  u.Dismiss();  // a download the person started cannot be dismissed
  CHECK(u.RowVisible());
  u.DownloadDone();
  CHECK(u.phase() == Phase::kPreparing);
  CHECK(u.RowVisible());
  u.Staged();
  CHECK(u.phase() == Phase::kReady);
  CHECK_EQ(u.RowText(), std::string("Restart to update to v0.1.2"));
  CHECK_EQ(u.Message(), std::string("Restart to update to v0.1.2"));
  CHECK(u.CheckNow(100002) == Effect::kNone);  // a staged update stays until it is installed
  CHECK(u.Restart() == Effect::kRestart);
  u.RestartFailed("the folder is read-only");
  CHECK(u.phase() == Phase::kReady);
  CHECK(u.Message().find("could not be installed") != std::string::npos);

  // An update an earlier run staged is ready at once; a check that was running is dropped, and a download in hand is not disturbed.
  Updater adopted(options, 0);
  adopted.CheckStarted();
  adopted.Adopt("0.1.2");
  CHECK(adopted.phase() == Phase::kReady && adopted.RowVisible() && adopted.RowClickable());
  CHECK_EQ(adopted.RowText(), std::string("Restart to update to v0.1.2"));
  CHECK(adopted.CheckFinished(10, Offered("0.1.3")) == Effect::kNone);
  CHECK(adopted.phase() == Phase::kReady);
  CHECK(adopted.Restart() == Effect::kRestart);
  Updater busy(options, 0);
  busy.CheckStarted();
  busy.CheckFinished(10, Offered("0.1.3"));
  CHECK(busy.StartDownload() == Effect::kDownload);
  busy.Adopt("0.1.2");
  CHECK(busy.phase() == Phase::kDownloading);
  Options off = options;
  off.enabled = false;
  Updater disabled(off, 0);
  disabled.Adopt("0.1.2");
  CHECK(disabled.phase() == Phase::kDisabled);

  // A check while an update is on offer keeps the row in view; a failed one changes nothing.
  Updater k(options, 0);
  k.CheckStarted();
  k.CheckFinished(10, Offered("0.1.2"));
  k.CheckStarted();
  CHECK(k.phase() == Phase::kChecking && k.RowVisible() && !k.RowClickable());
  CHECK_EQ(k.RowText(), std::string("Update available \xC2\xB7 v0.1.2"));
  CheckResult failed;
  failed.kind = CheckResult::Kind::kFailed;
  failed.error = ErrorKind::kOffline;
  k.CheckFinished(20, failed);
  CHECK(k.phase() == Phase::kAvailable && k.RowVisible() && k.error() == ErrorKind::kNone);
  k.CheckStarted();
  k.CheckFinished(30, UpToDate());  // withdrawn (a paused rollout, say): the row goes
  CHECK(k.phase() == Phase::kUpToDate && !k.RowVisible());
  Updater plain(options, 0);
  plain.CheckStarted();
  CHECK(!plain.RowVisible() && plain.RowText().empty());

  // Automatic download: only for an offer, never for a version the person hid, and not when the option is off. A re-check that keeps an offer
  // through a failure asks for nothing; one that finds the offer again (a download that failed before) asks again.
  Updater a(options, 0);
  a.CheckStarted();
  CHECK(a.CheckFinished(10, UpToDate()) == Effect::kNone);
  a.CheckStarted();
  CHECK(a.CheckFinished(20, FailedCheck(ErrorKind::kOffline)) == Effect::kNone);
  a.CheckStarted();
  CHECK(a.CheckFinished(30, Offered("0.1.2")) == Effect::kDownload);
  CHECK(a.phase() == Phase::kAvailable);  // the host starts it: StartDownload
  a.CheckStarted();
  CHECK(a.CheckFinished(40, FailedCheck(ErrorKind::kOffline)) == Effect::kNone);
  CHECK(a.phase() == Phase::kAvailable);
  CHECK(a.StartDownload() == Effect::kDownload);
  a.Failed(ErrorKind::kDownloadFailed, "");
  a.CheckStarted();
  CHECK(a.CheckFinished(50, Offered("0.1.2")) == Effect::kDownload);  // tried again at the next check
  CHECK(a.CheckFinished(60, Offered("0.1.2")) == Effect::kNone);       // no check running: ignored
  Updater hidden(options, 0);
  hidden.SetDismissedVersion("0.1.2");
  hidden.CheckStarted();
  CHECK(hidden.CheckFinished(10, Offered("0.1.2")) == Effect::kNone);
  hidden.CheckStarted();
  CHECK(hidden.CheckFinished(20, Offered("0.1.3")) == Effect::kDownload);  // a newer one is downloaded again
  Options by_click = options;
  by_click.download_automatically = false;
  Updater click(by_click, 0);
  click.CheckStarted();
  CHECK(click.CheckFinished(10, Offered("0.1.2")) == Effect::kNone);
  CHECK(click.RowVisible() && click.RowClickable());

  // Error sentences.
  CHECK_EQ(ErrorMessage(ErrorKind::kServerAnswered, "404"), std::string("Couldn't check for updates (the server answered 404)."));
  CHECK(ErrorMessage(ErrorKind::kClock, "").find("clock") != std::string::npos);
  CHECK(ErrorMessage(ErrorKind::kOffline, "").find("network") != std::string::npos);

  // Staged for the person to install by hand (the app's folder is not writable).
  Updater m(options, 0);
  m.CheckStarted();
  m.CheckFinished(10, Offered("0.1.2"));
  CHECK(m.StartDownload() == Effect::kDownload);
  m.DownloadDone();
  m.StagedForManualInstall();
  CHECK(m.phase() == Phase::kReady && m.manual_install());
  CHECK_EQ(m.RowText(), std::string("Open the installer for v0.1.2"));
  CHECK(m.Message().find("drag Crescent Browser to Applications") != std::string::npos);
  CHECK(m.Restart() == Effect::kRestart);

  // A failure after the offer: back to available, so a click tries again.
  Updater f(options, 0);
  f.CheckStarted();
  f.CheckFinished(10, Offered("0.1.2"));
  CHECK(f.StartDownload() == Effect::kDownload);
  f.Failed(ErrorKind::kVerifyFailed, "sha256-mismatch");
  CHECK(f.phase() == Phase::kAvailable);
  CHECK(f.RowVisible());
  CHECK(f.Message().find("sha256-mismatch") != std::string::npos);
  CHECK(f.StartDownload() == Effect::kDownload);
  CHECK(f.Message() == "Downloading v0.1.2");

  // Dismiss hides the row until a newer version.
  Updater d(options, 0);
  d.CheckStarted();
  d.CheckFinished(10, Offered("0.1.2"));
  d.Dismiss();
  CHECK(!d.RowVisible());
  CHECK(d.Message().find("v0.1.2 is available") != std::string::npos);  // About still says it
  d.CheckNow(20);
  d.CheckStarted();
  d.CheckFinished(30, Offered("0.1.2"));
  CHECK(!d.RowVisible());
  d.CheckNow(40);
  d.CheckStarted();
  d.CheckFinished(50, Offered("0.1.3"));
  CHECK(d.RowVisible());
  // The dismissal is kept across launches by the host.
  Updater again(options, 0);
  again.SetDismissedVersion("0.1.3");
  again.CheckStarted();
  again.CheckFinished(10, Offered("0.1.3"));
  CHECK(!again.RowVisible());

  // A failed check: the reason, a retry after an hour, never a row.
  Updater e(options, 0);
  e.CheckStarted();
  e.CheckFinished(500, FailedCheck(ErrorKind::kOffline));
  CHECK(e.phase() == Phase::kError);
  CHECK(!e.RowVisible());
  CHECK(e.Message().find("couldn't reach the network") != std::string::npos);
  CHECK_EQ(e.next_check_at(), int64_t{500 + 3600});
  CHECK(e.CheckNow(501) == Effect::kCheck);
  e.CheckStarted();
  e.CheckFinished(600, FailedCheck(ErrorKind::kManifestRejected, "bad-signature"));
  CHECK(e.Message().find("bad-signature") != std::string::npos);
  CHECK(e.StartDownload() == Effect::kNone);
  e.CheckStarted();
  e.CheckFinished(700, UpToDate());
  CHECK_EQ(e.Message(), std::string("Crescent Browser is up to date"));
  // A result that arrives when no check is running is ignored.
  e.CheckFinished(800, Offered("9.9.9"));
  CHECK(e.phase() == Phase::kUpToDate);
}

}  // namespace

int main() {
  TestSha256();
  TestVersions();
  TestPointer();
  TestOffer();
  TestUrlsAndInstallers();
  TestUpdater();
  return Finish("crescent_update_logic_test");
}
