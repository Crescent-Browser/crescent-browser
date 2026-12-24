// Copyright 2026 Crescent Authors. MIT License.
// The tool's end of the control channel (docs/plans/v0.2/cli-and-agents.md, section 2): which browser a call is for, and one hello and one request over its Unix
// socket. The rules about folders, files and targets are native/core/control/run_dir.h; the wire format is protocol.h. It never starts a browser.
//
// Sockets are used here directly; every file is looked at and read through native/core/fs.
#pragma once

#include <functional>
#include <optional>
#include <string>

#include "native/core/cli/cli.h"
#include "native/core/control/protocol.h"
#include "native/core/control/run_dir.h"

namespace crescent::cli {

// The version the tool gives in its hello.
inline constexpr char kClientVersion[] = "0.2.0";

// What an app's Info.plist names: CrProductDirName, the folder under Application Support where the app keeps its data, and CFBundleIdentifier.
struct BundleNames {
  std::string product_dir;
  std::string bundle_id;
};
// From an Info.plist (XML or binary); each is empty when it says nothing, and both when it cannot be parsed or on a system without property lists. The browser
// reads CrProductDirName the same way (chrome/common/chrome_paths_mac.mm: the outer app's Info.plist). Without the key the browser uses "Chromium"; the tool
// then has no default folder.
BundleNames ReadBundleNames(const std::string& info_plist);
// The same for the app the running program is inside (<app>/Contents/MacOS/<program>, links resolved); empty when it is in no app.
BundleNames NamesOfBundle(const Environment& env);

// <app>/Contents/MacOS/crescent for a browser's executable inside an app, else empty.
std::string ToolBesideExecutable(const std::string& executable);

// The run folder of this environment: where `instances` looks. A browser named by its data folder or endpoint file is found wherever its endpoint says.
std::string RunDirFor(const Environment& env);

struct Browser {
  std::optional<control::Endpoint> endpoint;  // set when a browser was found
  // else why not: not_running (nothing there, or an app whose data folder is not to be used), connect_failed (a file that is not safe) or bad_args (a value
  // that cannot be used)
  std::optional<control::Error> error;
  std::string user_data_dir;                  // empty when the target was an endpoint file, or nothing was chosen
};
// Which browser is meant, and its data folder, by the rules of control::ChooseTarget and this environment. Nothing is looked at but the app this program is in. `user_data_dir` is
// --user-data-dir.
control::Target ChooseBrowserTarget(const std::optional<std::string>& user_data_dir, const Environment& env);
// The same, and whether it runs and answers.
Browser FindBrowser(const std::optional<std::string>& user_data_dir, const Environment& env);

struct CallResult {
  std::optional<control::Error> error;  // the channel's, or the browser's own refusal
  control::HelloData hello;             // set once the hello was answered
  control::Json data;                   // the reply's data
};
// Connects, checks who is listening, says hello, sends one request and reads the reply, giving up at the limits of protocol.h and `timeouts`. `on_event` sees
// each progress line that comes before the reply. The request's version is set from what the two sides have in common. `peer_of` replaces the system's answer
// about who is listening, for tests; empty asks the system.
CallResult CallBrowser(const control::Endpoint& endpoint, control::Request request, const ControlTimeouts& timeouts,
                       const std::function<void(const control::Event&)>& on_event, const PeerReader& peer_of = {});

}  // namespace crescent::cli
