// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mods_add.h"

#include <signal.h>

#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/unguessable_token.h"
#include "build/build_config.h"
#include "crescent/code_trust.h"
#include <native/core/config/code_quarantine.h>
#include <native/core/config/mods_page.h>

namespace crescent {

ModFetchOptions::ModFetchOptions() = default;
ModFetchOptions::ModFetchOptions(const ModFetchOptions&) = default;
ModFetchOptions& ModFetchOptions::operator=(const ModFetchOptions&) = default;
ModFetchOptions::~ModFetchOptions() = default;
ModAddRequest::ModAddRequest() = default;
ModAddRequest::ModAddRequest(const ModAddRequest&) = default;
ModAddRequest& ModAddRequest::operator=(const ModAddRequest&) = default;
ModAddRequest::~ModAddRequest() = default;
ModAddResult::ModAddResult() = default;
ModAddResult::ModAddResult(const ModAddResult&) = default;
ModAddResult& ModAddResult::operator=(const ModAddResult&) = default;
ModAddResult::~ModAddResult() = default;

namespace {

// The process groups of the gits that run.
struct Fetches {
  Fetches();
  ~Fetches();
  base::Lock lock;
  std::set<pid_t> running;
  bool closing = false;
};
Fetches::Fetches() = default;
Fetches::~Fetches() = default;
Fetches& AllFetches() {
  static base::NoDestructor<Fetches> fetches;
  return *fetches;
}

base::FilePath SystemGit() {
#if BUILDFLAG(IS_MAC)
  // Not /usr/bin/git: without the developer tools that one asks to install them.
  constexpr std::array<std::string_view, 2> kPaths = {"/Library/Developer/CommandLineTools/usr/bin/git", "/Applications/Xcode.app/Contents/Developer/usr/bin/git"};
#else
  constexpr std::array<std::string_view, 2> kPaths = {"/usr/bin/git", "/usr/local/bin/git"};
#endif
  for (std::string_view path : kPaths) {
    const base::FilePath git{std::string(path)};
    if (base::PathExists(git)) return git;
  }
  return base::FilePath();
}

bool TooBig(const base::FilePath& folder, const ModFetchOptions& options) {
  uint64_t bytes = 0;
  size_t entries = 0;
  base::FileEnumerator walk(folder, /*recursive=*/true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES | base::FileEnumerator::SHOW_SYM_LINKS);
  for (base::FilePath path = walk.Next(); !path.empty(); path = walk.Next()) {
    ++entries;
    bytes += static_cast<uint64_t>(std::max<int64_t>(0, walk.GetInfo().GetSize()));
    if (entries > options.max_entries || bytes > options.max_bytes) return true;
  }
  return false;
}

// The last line git said, for the person.
std::string LastLine(const base::FilePath& file) {
  std::string text;
  base::ReadFileToStringWithMaxSize(file, &text, 64 * 1024);
  const std::vector<std::string> lines = base::SplitString(text, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
  if (lines.empty()) return std::string();
  return lines.back().substr(0, 300);
}

// Runs git with `arguments` and nothing of the person's: `home` is its empty home. `watched` is what may not grow past the limits: the whole scratch folder, so what git
// says (written to files in `home`) counts too.
bool RunGit(const std::vector<std::string>& arguments, const base::FilePath& home, const base::FilePath& watched, base::TimeTicks deadline, const ModFetchOptions& options,
            std::string* out, std::string* why) {
  const base::FilePath git = options.git.empty() ? SystemGit() : options.git;
  if (git.empty()) {
    *why = "git was not found on this computer.";
    return false;
  }
  const base::FilePath out_path = home.Append("out");
  const base::FilePath errors_path = home.Append("errors");
  base::File out_file(out_path, base::File::FLAG_CREATE_ALWAYS | base::File::FLAG_WRITE);
  base::File errors_file(errors_path, base::File::FLAG_CREATE_ALWAYS | base::File::FLAG_WRITE);
  if (!out_file.IsValid() || !errors_file.IsValid()) {
    *why = "A temporary file could not be written.";
    return false;
  }
  std::vector<std::string> argv = {git.value()};
  argv.insert(argv.end(), arguments.begin(), arguments.end());
  base::LaunchOptions launch;
  launch.clear_environment = true;
  launch.environment["HOME"] = home.value();
  launch.environment["XDG_CONFIG_HOME"] = home.value();
  launch.environment["PATH"] = "/usr/bin:/bin";
  launch.environment["GIT_CONFIG_NOSYSTEM"] = "1";
  launch.environment["GIT_CONFIG_GLOBAL"] = "/dev/null";
  launch.environment["GIT_TERMINAL_PROMPT"] = "0";
  launch.environment["GIT_ALLOW_PROTOCOL"] = options.allowed_protocol;
  launch.current_directory = home;
  launch.new_process_group = true;
  launch.fds_to_remap = {{out_file.GetPlatformFile(), 1}, {errors_file.GetPlatformFile(), 2}};
#if BUILDFLAG(IS_MAC)
  launch.disclaim_responsibility = true;  // it gets none of the browser's privacy grants
#endif
  base::Process process;
  Fetches& fetches = AllFetches();
  {
    base::AutoLock lock(fetches.lock);
    if (fetches.closing) {
      *why = "The browser is closing.";
      return false;
    }
    process = base::LaunchProcess(argv, launch);
    if (process.IsValid()) fetches.running.insert(process.Pid());
  }
  if (!process.IsValid()) {
    *why = "git could not be started.";
    return false;
  }
  const pid_t group = process.Pid();
  std::string stopped;
  int exit_code = -1;
  while (!process.WaitForExitWithTimeout(base::Milliseconds(100), &exit_code)) {
    if (base::TimeTicks::Now() >= deadline) {
      stopped = "It took too long to fetch.";
    } else if (TooBig(watched, options)) {
      stopped = "It is too large to fetch.";
    }
    if (!stopped.empty()) {
      killpg(group, SIGKILL);
      process.WaitForExitWithTimeout(base::Seconds(5), &exit_code);
      break;
    }
  }
  {
    base::AutoLock lock(fetches.lock);
    fetches.running.erase(group);
  }
  // What was written after the last look counts too.
  if (stopped.empty() && TooBig(watched, options)) stopped = "It is too large to fetch.";
  if (!stopped.empty()) {
    *why = stopped;
    return false;
  }
  if (exit_code != 0) {
    const std::string said = LastLine(errors_path);
    // What git says when the answer is a redirection that it was told not to follow.
    *why = said.find("returned error: 30") != std::string::npos ? std::string("That address redirects to another one. Use the new address.")
                                                                 : "git could not fetch it" + (said.empty() ? std::string(".") : ": " + said);
    return false;
  }
  base::ReadFileToStringWithMaxSize(out_path, out, 4096);
  return true;
}

// Clones `url` into `scratch`/repo, without its .git folder. `scratch` is new and empty.
bool Clone(const std::string& url, config::FetchFolder& scratch, const ModFetchOptions& options, base::FilePath* repository, std::string* commit, std::string* why) {
  const base::FilePath work = base::FilePath::FromUTF8Unsafe(scratch.path());
  const base::FilePath home = work.Append("home");
  *repository = work.Append("repo");
  if (!scratch.MakeChild("home")) {
    *why = "A temporary folder could not be made.";
    return false;
  }
  const base::TimeTicks deadline = base::TimeTicks::Now() + options.time_limit;
  const std::vector<std::string> clone = {
      "-c", "core.hooksPath=/dev/null",
      "-c", "core.fsmonitor=false",
      "-c", "core.askPass=",
      "-c", "credential.helper=",
      "-c", "protocol.allow=never",
      "-c", "protocol." + options.allowed_protocol + ".allow=always",
      "-c", "http.followRedirects=false",  // the address that is approved is the one that was fetched
      "-c", "http.lowSpeedLimit=1000",
      "-c", "http.lowSpeedTime=20",
      "clone", "--depth=1", "--single-branch", "--no-tags", "--no-recurse-submodules", "--template=", "--", url, repository->value()};
  std::string out;
  if (!RunGit(clone, home, work, deadline, options, &out, why)) return false;
  if (!RunGit({"-C", repository->value(), "rev-parse", "HEAD"}, home, work, deadline, options, &out, why)) return false;
  *commit = std::string(base::TrimWhitespaceASCII(out, base::TRIM_ALL));
  if (!scratch.RemoveIn("repo", ".git")) {
    *why = "The .git folder could not be removed.";
    return false;
  }
  return true;
}

// Where `mods update` fetches from: where the approved version came from, else where the newest one that waits did.
std::optional<config::CodeOrigin> OriginOf(CodeTrust& trust, const std::string& id, std::string* why) {
  const TrustLookup approved = trust.store().Get(config::CodeKind::kMod, id);
  if (approved.kind == TrustLookup::Kind::kError) {
    *why = "The approvals could not be read: " + approved.error;
    return std::nullopt;
  }
  const auto fetchable = [](const config::CodeOrigin& origin) { return origin.from == config::OriginFrom::kGit || origin.from == config::OriginFrom::kFolder; };
  if (approved.kind == TrustLookup::Kind::kPresent && fetchable(approved.record.origin)) return approved.record.origin;
  const std::string item = config::QuarantineItemName(config::CodeKind::kMod, id);
  for (const config::QuarantinedVersion& version : trust.Waiting().versions) {  // the newest first
    if (version.item == item && version.origin && fetchable(*version.origin)) return version.origin;
  }
  *why = "No folder or address is known for this mod. Use `crescent mods add` with its folder or its address.";
  return std::nullopt;
}

}  // namespace

ModAddResult AddModToQuarantine(const ModAddRequest& request, scoped_refptr<const os_crypt_async::Encryptor> encryptor, const ModFetchOptions& options) {
  ModAddResult result;
  if (request.data_folder.empty() || request.config_folder.empty()) {
    result.error = "There is no config folder.";
    return result;
  }
  CodeTrust trust(request.data_folder, request.config_folder, std::move(encryptor));
  std::string source = request.source;
  if (!request.update_id.empty()) {
    const std::optional<config::CodeOrigin> before = OriginOf(trust, request.update_id, &result.error);
    if (!before) return result;
    source = before->from == config::OriginFrom::kGit ? before->url : before->folder;
  }
  result.from = source;
  const bool git = source.find("://") != std::string::npos;
  if (options.allowed_protocol == "https") {
    config::ModSourceKind kind = config::ModSourceKind::kFolder;
    result.error = config::CheckModSource(source, &kind);
    if (!result.error.empty()) return result;
  }
  config::CodeOrigin origin;
  base::FilePath folder = base::FilePath::FromUTF8Unsafe(source);
  config::FetchFolder scratch;  // removed when this returns
  if (git) {
    origin.from = config::OriginFrom::kGit;
    origin.url = source;
    if (!scratch.Make(request.data_folder.AsUTF8Unsafe(), base::UnguessableToken::Create().ToString(), &result.error) ||
        !Clone(source, scratch, options, &folder, &origin.commit, &result.error)) {
      return result;
    }
  } else {
    origin.from = config::OriginFrom::kFolder;
    origin.folder = source;
  }
  result.id = config::ModIdOfFolder(folder.AsUTF8Unsafe(), &result.error);
  if (!result.id.empty() && !request.update_id.empty() && result.id != request.update_id) {
    result.error = "What is there now is another mod (" + result.id + "), so nothing was taken.";
    result.id.clear();
  }
  config::QuarantinePut put;
  if (!result.id.empty()) put = trust.PutFetched(config::CodeKind::kMod, result.id, folder.AsUTF8Unsafe(), std::move(origin), base::Time::Now());
  if (result.id.empty()) return result;
  if (!put.ok) {
    result.error = put.problems.empty() ? std::string("It could not be put aside for review.") : put.problems.front();
    return result;
  }
  result.name = put.name.empty() ? result.id : put.name;
  result.hash = put.hash;
  result.already_waiting = put.already_there;
  if (trust.StateOf(config::CodeKind::kMod, result.id) == CodeTrust::State::kApproved) {
    const TrustLookup approved = trust.store().Get(config::CodeKind::kMod, result.id);
    if (approved.kind == TrustLookup::Kind::kPresent && approved.record.hash == put.hash) {
      result.error = "That version is approved already, and it is the one in mods/.";
      return result;
    }
  }
  result.ok = true;
  return result;
}

void KillModFetches() {
  Fetches& fetches = AllFetches();
  base::AutoLock lock(fetches.lock);
  fetches.closing = true;
  for (const pid_t group : fetches.running) killpg(group, SIGKILL);
}

}  // namespace crescent
