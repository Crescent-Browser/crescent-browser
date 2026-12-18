// Copyright 2026 Crescent Authors. MIT License.
// The updater's policy (updater_policy.h): who updates, what the downloaded app must be, and the commands that look at it. Plain C++: CMake runs it
// on every platform (native/core/update/CMakeLists.txt) and the Chromium build lists it as updater_smoke. The endpoints are in request_policy_smoke.cc.
#include <iostream>
#include <string>

#include "crescent/updater/updater_policy.h"
#include "native/core/update/test/check.h"

using namespace crescent::updater;
using namespace crescent::update::test;

namespace {

void Identities() {
  CHECK(IdentityOf("com.crescentbrowser.macos") == Identity::kRelease);
  for (const char* id : {"com.crescentbrowser.macos.dev", "com.crescentbrowser.macos.qa", "com.crescentbrowser.macos.qa.run7", "com.crescentbrowser.ios",
                         "com.crescentbrowser.macos.", "COM.CRESCENTBROWSER.MACOS", ""}) {
    CHECK(IdentityOf(id) == Identity::kTestCopy);
  }
  TestSwitches off;
  TestSwitches on;
  on.enabled = true;
  // The release updates itself and never reads a test switch; a test copy runs the updater only when asked, and then honors them.
  CHECK(UpdatesRun(Identity::kRelease, off) && UpdatesRun(Identity::kRelease, on));
  CHECK(!UpdatesRun(Identity::kTestCopy, off) && UpdatesRun(Identity::kTestCopy, on));
  CHECK(!HonorsTestSwitches(Identity::kRelease, off) && !HonorsTestSwitches(Identity::kRelease, on));
  CHECK(!HonorsTestSwitches(Identity::kTestCopy, off) && HonorsTestSwitches(Identity::kTestCopy, on));
}

void Expectations() {
  const Expectation release = ExpectationFor(Identity::kRelease, "ignored.because.the.release.is.the.release", "0.1.2");
  CHECK_EQ(release.bundle_id, std::string("com.crescentbrowser.macos"));
  CHECK_EQ(release.team_id, std::string("RKS6P2346W"));
  CHECK_EQ(release.version, std::string("0.1.2"));
  const Expectation test = ExpectationFor(Identity::kTestCopy, "com.crescentbrowser.macos.dev", "0.1.2");
  CHECK_EQ(test.bundle_id, std::string("com.crescentbrowser.macos.dev"));
  CHECK(test.team_id.empty());

  const auto requirement = CodesignRequirement(release);
  CHECK(requirement.has_value());
  if (requirement) {
    CHECK(requirement->find("identifier \"com.crescentbrowser.macos\"") != std::string::npos);
    CHECK(requirement->find("certificate leaf[subject.OU] = \"RKS6P2346W\"") != std::string::npos);
    CHECK(requirement->find("anchor apple generic") != std::string::npos);
    CHECK(requirement->front() == '=');
  }
  CHECK(!CodesignRequirement(test));  // a test copy is checked by the plain verification only
  Expectation bad = release;
  for (const char* id : {"com.x\" or anchor apple", "com.x\\", "", "com.x y", "COM.X", "com..x", ".com.x"}) {
    bad.bundle_id = id;
    CHECK(!CodesignRequirement(bad));
  }
  bad = release;
  for (const char* team : {"RKS6P2346", "RKS6P2346WW", "RKS6P2346\"", "rks6p2346 ", ""}) {
    bad.team_id = team;
    CHECK(!CodesignRequirement(bad));
  }

  CHECK(!CheckApp({"com.crescentbrowser.macos", "0.1.2"}, release));
  CHECK(CheckApp({"com.crescentbrowser.macos.dev", "0.1.2"}, release).has_value());
  CHECK(CheckApp({"com.crescentbrowser.macos", "0.1.1"}, release).has_value());
  CHECK(CheckApp({"com.crescentbrowser.macos", "0.1.20"}, release).has_value());
  CHECK(CheckApp({"", ""}, release).has_value());
}

void Paths() {
  CHECK(IsInstalledAppPath("/Applications/Crescent Browser.app"));
  CHECK(IsInstalledAppPath("/Applications/Apps/Crescent Browser.app"));
  CHECK(!IsInstalledAppPath("/Applications/Crescent Browser 2.app"));
  CHECK(!IsInstalledAppPath("/Volumes/Crescent Browser 0.1.1/Crescent Browser.app"));
  CHECK(!IsInstalledAppPath("/private/var/folders/xx/AppTranslocation/ABC/d/Crescent Browser.app"));
  CHECK(!IsInstalledAppPath("Crescent Browser.app"));
  CHECK(!IsInstalledAppPath(""));
  CHECK(!IsInstalledAppPath("/Applications/Crescent Dev.app"));  // the release only updates a bundle with its own name
  CHECK(!IsInstalledAppPath("/Applications/XCrescent Browser.app"));
  CHECK(IsInstalledAppPath("/tmp/t/Apps/Crescent Dev.app", Identity::kTestCopy));
  CHECK(IsInstalledAppPath("/Users/someone/Applications/Crescent QA/Crescent QA.app", Identity::kTestCopy));
  CHECK(!IsInstalledAppPath("/Applications/Crescent Browser.app", Identity::kTestCopy));  // a test copy is never named like the release
  CHECK(!IsInstalledAppPath("/Volumes/x/Crescent Dev.app", Identity::kTestCopy));
  CHECK(!IsInstalledAppPath("Crescent Dev.app", Identity::kTestCopy));
  CHECK_EQ(RelaunchSwitchesText({{"user-data-dir", "/tmp/a b"}, {"restore-last-session", ""}, {"use-mock-keychain", ""}, {"bad", "x\ny"}}),
           std::string("--user-data-dir=/tmp/a b\n--use-mock-keychain\n"));  // the helper's own switch and a line break are left out
  CHECK_EQ(RelaunchSwitchesText({}), std::string());
  CHECK(IsStagingFolderName(".CrescentUpdate-a1B2c3"));
  CHECK(!IsStagingFolderName(".CrescentUpdate-"));  // a prefix alone is no folder of ours
  CHECK(!IsStagingFolderName("CrescentUpdate-0.1.2"));
  CHECK(!IsStagingFolderName(".CrescentUpdat"));
  Expectation release = ExpectationFor(Identity::kRelease, "com.crescentbrowser.macos", "0.1.2");
  CHECK(SwapRequirement(release) && SwapRequirement(release)->substr(0, 1) == "=");
  Expectation broken = release;
  broken.team_id = "bad";
  CHECK(!SwapRequirement(broken));
  CHECK_EQ(*SwapRequirement(ExpectationFor(Identity::kTestCopy, "com.crescentbrowser.macos.dev", "0.1.2")), std::string("plain"));
  const auto args = SwapArguments("/tmp/x/swap_app.sh", 123, "/Applications/Crescent Browser.app", "/Applications/.CrescentUpdate-a1B2c3/Crescent Browser.app",
                                  "/Applications/.CrescentUpdate-a1B2c3/previous.app", "/tmp/x/swap.log", "plain");
  CHECK_EQ(args.size(), size_t{9});
  CHECK_EQ(args[0], std::string("/bin/sh"));
  CHECK_EQ(args[2], std::string("123"));
  CHECK_EQ(args[3], std::string("/Applications/Crescent Browser.app"));  // one argument, spaces and all: no shell reads it as text
  CHECK_EQ(args[7], std::string("normal"));
  CHECK_EQ(args[8], std::string("plain"));
}

}  // namespace

int main() {
  Identities();
  Expectations();
  Paths();
  return Finish("updater_smoke");
}
