// Copyright 2026 Crescent Authors. MIT License.
// The `crescent` program: reads the environment and the command line, finds the app it lives in, and hands over to Run (cli.h).
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "native/core/cli/cli.h"
#include "native/core/fs/fs.h"

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <unistd.h>
#endif

namespace {

// This program's own path as the system gives it, not resolved: Run resolves it through the file system layer, so that a failure is reported.
std::string ExecutablePath(const char* argv0) {
  std::string path;
#if defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string buffer(size, '\0');
  if (_NSGetExecutablePath(buffer.data(), &size) == 0) path = buffer.c_str();
#elif defined(__linux__)
  path = "/proc/self/exe";
#endif
  if (path.empty() && argv0 && std::string(argv0).find('/') != std::string::npos) path = argv0;
  return path;
}

}  // namespace

int main(int argc, char** argv) {
  crescent::cli::Environment env;
#if defined(_WIN32)
  env.os = crescent::config::Os::kWindows;
#elif defined(__APPLE__)
  env.os = crescent::config::Os::kMac;
#else
  env.os = crescent::config::Os::kLinux;
#endif
  // CRESCENT_SAFE_MODE is not read here, on purpose: safe mode is the browser's (it does not read the config folder for that run), and this program is the tool for
  // fixing the folder, so it always reads it. `crescent config check` says what is wrong, safe mode or not.
  // A variable that is set to nothing is still set: a request for an empty folder is refused, not skipped (config/loader.h).
  for (const char* name : {"HOME", "USERPROFILE", "XDG_CONFIG_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "CRESCENT_CONFIG_DIR", "APPDATA", "CRESCENT_USER_DATA_DIR",
                           "CRESCENT_CONTROL_ENDPOINT", "CRESCENT_CAUSE", "CRESCENT_SESSION_KEY", "TMPDIR"}) {
    if (const char* value = std::getenv(name)) env.vars[name] = value;
  }
#if defined(__APPLE__)
  // The control channel's run folder: the user's own temporary folder, whatever TMPDIR says, as the browser asks for it too.
  if (const size_t length = confstr(_CS_DARWIN_USER_TEMP_DIR, nullptr, 0); length > 1) {
    std::string temp(length, '\0');
    if (confstr(_CS_DARWIN_USER_TEMP_DIR, temp.data(), temp.size()) == length) env.darwin_temp_dir = temp.c_str();
  }
#endif
  env.executable = ExecutablePath(argc > 0 ? argv[0] : nullptr);
  crescent::cli::Context context{env, std::cout, std::cerr};
  std::vector<std::string> args;
  for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
  return crescent::cli::Run(args, crescent::cli::DefaultCommands(), context);
}
