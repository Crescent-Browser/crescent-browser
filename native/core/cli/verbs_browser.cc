// Copyright 2026 Crescent Authors. MIT License.
// The commands that talk about the running browser: `status`, `instances` and `commands run`. With --json each prints one line in agent-browser's shape,
// {"success":true,"data":…} or {"success":false,"error":"…","code":"…"}; the commands of step 1 keep their own shape (cli/README.md).
#include <array>
#include <cstdio>
#include <ostream>
#include <random>

#include "native/core/cli/commands.h"
#include "native/core/cli/control_client.h"
#include "native/core/fs/fs.h"

#include <unistd.h>

namespace crescent::cli {

namespace {

namespace fs = crescent::fs;
using control::ErrorCode;
using control::Json;

void PrintLine(const Json& value, Context& context) {
  std::string out;
  if (!control::WriteJson(value, &out)) out = "{\"success\":false,\"error\":\"The result holds text that is not UTF-8.\",\"code\":\"internal\"}";
  context.out << fs::EscapeJsonFormatChars(out) << "\n";
}

int Succeed(Json data, Context& context) {
  Json envelope = Json::MakeObject();
  envelope.Set("success", true);
  envelope.Set("data", std::move(data));
  PrintLine(envelope, context);
  return kExitOk;
}

Json InstancesJson(const std::vector<control::Instance>& instances) {
  Json list = Json::MakeArray();
  for (const control::Instance& instance : instances) {
    Json item = Json::MakeObject();
    item.Set("pid", static_cast<int64_t>(instance.pid));
    item.Set("userDataDir", instance.user_data_dir);
    item.Set("bundleId", instance.bundle_id);
    item.Set("channel", instance.channel);
    list.Push(std::move(item));
  }
  return list;
}

std::string InstanceLine(const control::Instance& instance) {
  return "  " + std::to_string(instance.pid) + "  " + (instance.channel.empty() ? std::string("-") : fs::ShownName(instance.channel)) + "  " +
         fs::ShownName(instance.user_data_dir) + "\n";
}

// The refusal of a command: the envelope with --json, else a sentence on the error output. `running`, when given, is what `instances` finds.
int Fail(const std::string& route, const control::Error& error, const control::Instances* running, const Invocation& invocation, Context& context) {
  if (invocation.Flag("json")) {
    Json envelope = Json::MakeObject();
    envelope.Set("success", false);
    envelope.Set("error", error.message);
    envelope.Set("code", error.code);
    const Json fields = control::ErrorJson(error);
    for (const char* key : {"grant", "prompt", "site", "candidates"}) {
      if (const Json* value = fields.Get(key)) envelope.Set(key, *value);
    }
    if (running) envelope.Set("instances", InstancesJson(running->alive));
    PrintLine(envelope, context);
  } else {
    context.err << "crescent " << route << ": " << fs::ShownName(error.message) << " (" << fs::ShownName(error.code) << ")\n";
    if (running) {
      if (!running->error.empty()) context.err << fs::ShownName(running->error) << "\n";
      context.err << (running->alive.empty() ? "No running Crescent was found.\n" : "Running:\n");
      for (const control::Instance& instance : running->alive) context.err << InstanceLine(instance);
    }
  }
  return control::ExitCodeForName(error.code);
}

control::Instances FindInstances(const Context& context) {
  return control::ListInstances(RunDirFor(context.env), static_cast<unsigned long>(geteuid()));
}

// One id for this run of the tool, or the one a wrapper gives to group several runs.
std::optional<std::string> Cause(const Environment& env) {
  const std::string given = env.Var("CRESCENT_CAUSE").value_or(std::string());
  if (!given.empty()) {
    if (given.size() > 64) return std::nullopt;
    for (const char c : given) {
      const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == ':' || c == '-' || c == '_';
      if (!plain) return std::nullopt;
    }
    return given;
  }
  std::random_device random;
  std::array<char, 16> text{};
  std::snprintf(text.data(), text.size(), "r-%08x", static_cast<unsigned>(random()));
  return std::string(text.data());
}

}  // namespace

namespace {

// What every verb's command shares: the cause and --profile are checked, the browser is found and asked, and a refusal is said. Fills `browser` and `call`;
// returns the exit code when there is no answer to print.
std::optional<int> Ask(const std::string& route, control::Request& request, const Invocation& invocation, Context& context, Browser& browser, CallResult& call) {
  const std::optional<std::string> cause = Cause(context.env);
  if (!cause) {
    return Fail(route, control::MakeError(ErrorCode::kBadArgs, "CRESCENT_CAUSE must be at most 64 letters, digits, dots, colons, hyphens or underscores."), nullptr,
                invocation, context);
  }
  const std::optional<std::string> profile = invocation.Option("profile");
  if (profile && profile->empty()) {
    return Fail(route, control::MakeError(ErrorCode::kBadArgs, "--profile needs a Profile's name or directory."), nullptr, invocation, context);
  }
  browser = FindBrowser(invocation.Option("user-data-dir"), context.env);

  request.id = "1";
  request.profile = profile;
  request.cause = *cause;

  call.error = browser.error;
  if (browser.endpoint) {
    bool said = false;
    call = CallBrowser(*browser.endpoint, request, context.control_timeouts, [&context, &said](const control::Event& event) {
      if (event.event != "prompt_shown" || said) return;
      said = true;
      context.err << "Waiting for you to allow this in Crescent…\n";
    }, context.control_peer);
  }
  if (!call.error) return std::nullopt;
  if (call.error->code != control::ErrorCodeName(ErrorCode::kNotRunning)) return Fail(route, *call.error, nullptr, invocation, context);
  const control::Instances running = FindInstances(context);
  return Fail(route, *call.error, &running, invocation, context);
}

}  // namespace

int RunCommandsRun(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "commands.run";
  request.args = Json::MakeObject();
  request.args.Set("id", invocation.positionals.front());
  if (const std::optional<std::string> window = invocation.Option("window")) request.args.Set("window", *window);

  Browser browser;
  CallResult call;
  if (const std::optional<int> failed = Ask("commands run", request, invocation, context, browser, call)) return *failed;

  if (invocation.Flag("json")) return Succeed(std::move(call.data), context);
  const auto said = [&call](const char* key) {
    const Json* value = call.data.is_object() ? call.data.Get(key) : nullptr;
    return value && value->is_string() ? fs::ShownName(value->as_string()) : std::string("?");
  };
  context.out << "Ran " << said("id") << " in window " << said("window") << " (Profile " << said("profile") << ").\n";
  return kExitOk;
}

int RunStatus(const Invocation& invocation, Context& context) {
  control::Request request;
  request.verb = "status";
  Browser browser;
  CallResult call;
  if (const std::optional<int> failed = Ask("status", request, invocation, context, browser, call)) return *failed;

  if (invocation.Flag("json")) {
    Json data = Json::MakeObject();
    data.Set("pid", static_cast<int64_t>(browser.endpoint->pid));
    if (!browser.user_data_dir.empty()) data.Set("userDataDir", fs::DisplayName(browser.user_data_dir));
    // Named one by one: the hello also holds the connection id, which is never printed.
    const Json hello = control::HelloDataJson(call.hello);
    for (const char* key : {"browser", "protocol", "profiles"}) {
      if (const Json* value = hello.Get(key)) data.Set(key, *value);
    }
    data.Set("status", std::move(call.data));
    return Succeed(std::move(data), context);
  }
  context.out << "Crescent " << fs::ShownName(call.hello.browser) << " is running (process " << browser.endpoint->pid << ")\n";
  if (!browser.user_data_dir.empty()) context.out << "  data folder: " << fs::ShownName(browser.user_data_dir) << "\n";
  context.out << "  protocol: " << call.hello.protocol.min << " to " << call.hello.protocol.max << "\n";
  for (const control::Profile& one : call.hello.profiles) {
    context.out << "  Profile: " << fs::ShownName(one.name) << " (" << fs::ShownName(one.dir) << (one.active ? ", active" : "") << ")\n";
  }
  return kExitOk;
}

int RunInstances(const Invocation& invocation, Context& context) {
  const control::Instances running = FindInstances(context);
  if (!running.error.empty()) {
    return Fail("instances", control::MakeError(ErrorCode::kConnectFailed, running.error), nullptr, invocation, context);
  }
  if (invocation.Flag("json")) {
    Json data = Json::MakeObject();
    data.Set("instances", InstancesJson(running.alive));
    if (!running.skipped.empty()) {
      Json skipped = Json::MakeArray();
      for (const control::Skipped& one : running.skipped) {
        Json item = Json::MakeObject();
        item.Set("path", fs::DisplayName(one.path));
        item.Set("reason", one.why);
        skipped.Push(std::move(item));
      }
      data.Set("skipped", std::move(skipped));
    }
    return Succeed(std::move(data), context);
  }
  if (running.alive.empty()) context.out << "No running Crescent.\n";
  for (const control::Instance& instance : running.alive) context.out << InstanceLine(instance);
  for (const control::Skipped& one : running.skipped) context.err << "Not believed: " << fs::ShownName(one.path) << ": " << fs::ShownName(one.why) << "\n";
  return kExitOk;
}

}  // namespace crescent::cli
