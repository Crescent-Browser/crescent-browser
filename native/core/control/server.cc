// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/server.h"

#include <algorithm>
#include <array>
#include <exception>

#include "native/core/config/code_item.h"
#include "native/core/config/command_registry.h"
#include "native/core/config/mods_page.h"
#include "native/core/config/theme_files.h"
#include "native/core/control/actions.h"
#include "native/core/control/capabilities.h"
#include "native/core/control/command_classes.h"
#include "native/core/control/listing.h"
#include "native/core/control/page_verbs.h"
#include "native/core/control/record.h"
#include "native/core/fs/fs.h"

namespace crescent::control {

namespace {

// Process ids remembered with a wrong token: far more than a person's programs that could get one wrong.
constexpr size_t kMaxThrottledPids = 64;

struct Arrives {
  std::string_view verb;
  std::string_view pr;
};
// The verbs of the table that have no handler yet, and the PR of the design's plan (section 6) that brings each. ctest fails when a verb is neither answered nor
// here (`instances` is the tool's own and has its own words below).
constexpr auto kArrives = std::to_array<Arrives>({
    {"get.styles", "4.8"},
});

constexpr auto kAnswered = std::to_array<std::string_view>({"status", "log", "config.reload", "theme.check", "theme.render", "theme.look", "mode.list", "mode.set", "mods.list", "mods.add", "mods.update", "commands.list", "commands.run", "tabs.list",
                                                            "spaces.list", "pins.list", "folders.list", "tabs.open", "tabs.close",
                                                            "tabs.archive", "tabs.mute", "spaces.new", "spaces.switch", "tabs.move", "pins.add",
                                                            "pin", "pins.move", "folders.new", "folders.move", "open", "back", "forward",
                                                            "reload", "close", "tab.list", "tab.new", "tab.select", "tab.close",
                                                            "tab.adopt", "snapshot", "wait", "get.text", "get.html", "get.value",
                                                            "get.attr", "get.title", "get.url", "get.count", "get.box", "is.visible",
                                                            "is.enabled", "is.checked", "click", "dblclick", "fill", "type",
                                                            "press", "hover", "focus", "select", "check", "uncheck", "scroll",
                                                            "scrollintoview", "find.role", "find.text", "find.label", "find.placeholder",
                                                            "find.testid", "eval", "screenshot", "record.start", "record.pause", "record.resume", "record.mark", "record.stop",
                                                            "record.cancel", "record.restart", "record.status", "record.list", "record.finish"});

std::string Words(const Verb& verb) { return std::string(verb.words); }

}  // namespace

// ---- Lines ----

void LineBuffer::Append(std::string_view bytes) {
  if (!too_long_) held_.append(bytes);
}

LineBuffer::Take LineBuffer::Next(std::string* line) {
  if (too_long_) return Take::kTooLong;
  const size_t end = held_.find('\n', searched_);
  if (end == std::string::npos) {
    searched_ = held_.size();
    if (held_.size() <= limit_) return Take::kNone;
  } else if (end <= limit_) {
    line->assign(held_, 0, end);
    held_.erase(0, end + 1);
    searched_ = 0;
    return Take::kLine;
  }
  too_long_ = true;
  std::string().swap(held_);
  return Take::kTooLong;
}

// ---- Wrong tokens ----

TokenThrottle::TokenThrottle() = default;
TokenThrottle::~TokenThrottle() = default;

bool TokenThrottle::Wrong(int64_t pid, int64_t now_ms) {
  if (wrong_.size() >= kMaxThrottledPids && !wrong_.contains(pid)) wrong_.erase(wrong_.begin());
  if (++wrong_[pid] < kWrongTokenLimit) return false;
  wrong_.erase(pid);
  closed_until_ms_ = now_ms + kWrongTokenClosedMs;
  return true;
}

void TokenThrottle::Right(int64_t pid) { wrong_.erase(pid); }

int64_t TokenThrottle::ClosedFor(int64_t now_ms) const { return now_ms < closed_until_ms_ ? closed_until_ms_ - now_ms : 0; }

// ---- The hello and a request ----

HelloVerdict ReadHello(std::string_view line, std::string_view token) {
  HelloVerdict verdict;
  Parsed<Hello> hello = ParseHello(line);
  if (!hello) {
    verdict.error = MakeError(hello.code, "The hello cannot be read: " + hello.why + ".");
    return verdict;
  }
  if (!TokenMatches(token, hello.value->token)) {
    verdict.kind = HelloVerdict::Kind::kWrongToken;
    return verdict;
  }
  verdict.kind = HelloVerdict::Kind::kAccept;
  verdict.hello = std::move(*hello.value);
  return verdict;
}

RequestLine ReadRequest(std::string_view line) {
  RequestLine out;
  Parsed<Request> parsed = ParseRequest(line);
  if (parsed) {
    out.id = parsed.value->id;
    out.request = std::move(parsed.value);
    return out;
  }
  out.error = MakeError(parsed.code, "The request cannot be read: " + parsed.why + ".");
  // A refusal carries the request's id whenever the line has one that can be read, whatever else is wrong with it.
  const std::string text(line);
  if (text.size() <= kMaxRequestLine && crescent::sync::ValidUtf8(text)) {
    try {
      crescent::sync::ParseOptions options;
      options.strict_keys = false;
      const Json value = crescent::sync::ParseJson(text, options);
      const Json* id = value.is_object() ? value.Get("id") : nullptr;
      if (id && id->is_string() && id->as_string().size() <= 64) out.id = id->as_string();
    } catch (const std::exception&) {
      out.id.clear();
    }
  }
  return out;
}

std::string ReplyLine(const Reply& reply, std::string* error_code) {
  error_code->clear();
  std::string line;
  ErrorCode why = ErrorCode::kInternal;
  if (Serialize(reply, &line, &why)) {
    if (!reply.ok) *error_code = reply.error.code;
    return line;
  }
  Reply refusal;
  refusal.id = reply.id;
  refusal.error = why == ErrorCode::kTooLarge ? MakeError(ErrorCode::kTooLarge, "The answer is over 32 MiB. Ask for less at a time.")
                                              : MakeError(ErrorCode::kInternal, "Crescent could not write the answer.");
  *error_code = refusal.error.code;
  if (!Serialize(refusal, &line)) line.clear();
  return line;
}

// ---- The target Profile ----

ProfileChoice ChooseProfile(const std::optional<std::string>& wanted, std::span<const ProfileFacts> profiles) {
  ProfileChoice choice;
  if (!wanted) {
    for (const ProfileFacts& profile : profiles) {
      if (profile.active && profile.loaded) {
        choice.dir = profile.dir;
        break;
      }
    }
    return choice;
  }
  const ProfileFacts* found = nullptr;
  for (const ProfileFacts& profile : profiles) {
    if (profile.dir == *wanted) found = &profile;
  }
  if (!found) {
    Json named = Json::MakeArray();
    for (const ProfileFacts& profile : profiles) {
      if (profile.name != *wanted) continue;
      found = &profile;
      Json item = Json::MakeObject();
      item.Set("dir", profile.dir);
      item.Set("name", profile.name);
      named.Push(std::move(item));
    }
    if (named.items().size() > 1) {
      choice.error = MakeError(ErrorCode::kAmbiguous, "More than one Profile has that name. Give --profile its directory.");
      choice.error->candidates = std::move(named);
      return choice;
    }
  }
  if (!found) {
    choice.error = MakeError(ErrorCode::kNotFound, "No Profile has that name or directory. `crescent status` lists them.");
  } else if (!found->loaded) {
    choice.error = MakeError(ErrorCode::kProfileNotOpen, "That Profile is not open. Open a window of it in Crescent, then run this again.");
  } else {
    choice.dir = found->dir;
  }
  return choice;
}

std::string FrontProfile(std::span<const WindowFacts> by_activation) {
  for (const WindowFacts& window : by_activation) {
    if (window.normal && !window.private_or_guest) return window.profile_dir;
  }
  return std::string();
}

bool PrivateWindowOpen(std::span<const WindowFacts> windows) {
  return std::ranges::any_of(windows, [](const WindowFacts& window) { return window.private_or_guest && !window.throwaway && !window.minimized; });
}

// ---- The window of `commands run` ----

WindowChoice ChooseWindow(const std::optional<std::string>& wanted, bool profile_named, const std::string& profile_dir,
                          std::span<const WindowFacts> by_activation) {
  WindowChoice choice;
  const WindowFacts* found = nullptr;
  for (const WindowFacts& window : by_activation) {
    const bool takes = wanted ? window.id == *wanted
                              : window.normal && !window.private_or_guest && !profile_dir.empty() && window.profile_dir == profile_dir;
    if (takes) {
      found = &window;
      break;
    }
  }
  if (!found) {
    choice.error = MakeError(ErrorCode::kNoWindow, wanted ? "No window has that number." : "There is no window to run it in. Open one in Crescent.");
  } else if (found->private_or_guest) {
    choice.error = MakeError(ErrorCode::kPrivateWindow, "A script does not act in a private or Guest window.");
  } else if (!found->normal) {
    choice.error = MakeError(ErrorCode::kNoWindow, "That window is not a browser window.");
  } else if (wanted && profile_named && found->profile_dir != profile_dir) {
    choice.error = MakeError(ErrorCode::kNotFound, "That window is not of the Profile named by --profile.");
  } else {
    choice.id = found->id;
    choice.profile_dir = found->profile_dir;
  }
  return choice;
}

std::optional<Error> RunError(RunOutcome outcome, std::string_view id) {
  switch (outcome) {
    case RunOutcome::kRan:
      return std::nullopt;
    case RunOutcome::kNoWindow:
      return MakeError(ErrorCode::kNoWindow, "The window closed before the command could run.");
    case RunOutcome::kNotRunnable:
      return MakeError(ErrorCode::kCommandNotRunnable, "This Crescent cannot run " + std::string(id) + " from a script.");
    case RunOutcome::kDisabled:
      return MakeError(ErrorCode::kCommandDisabled, std::string(id) + " is not available in that window now.");
    case RunOutcome::kBusy:
      return SplitPickerBusy(id);
  }
  return std::nullopt;
}

Error SplitPickerBusy(std::string_view what) {
  return MakeError(ErrorCode::kBusy, "A split view's page picker is open in one of the windows. Finish or close it, then run " + std::string(what) + " again.");
}

Error RunAmbiguous(std::string_view command, std::span<const RunChoice> choices) {
  std::string ids;
  Json named = Json::MakeArray();
  for (const RunChoice& choice : choices) {
    if (!ids.empty()) ids += ", ";
    ids += choice.id;
    Json item = Json::MakeObject();
    item.Set("id", choice.id);
    item.Set("name", choice.name);
    named.Push(std::move(item));
  }
  Error error = MakeError(ErrorCode::kAmbiguous, "More than one is for this page (" + ids + "), so " + std::string(command) + " cannot tell which.");
  error.candidates = std::move(named);
  return error;
}

Error RunBlocked(std::string_view command, std::string_view why) {
  return MakeError(ErrorCode::kCommandDisabled, std::string(command) + " cannot do it: " + std::string(why));
}

const WindowFacts* ChoosePromptWindow(const std::string& wanted, const std::string& profile_dir, std::span<const WindowFacts> by_activation) {
  const WindowFacts* best = nullptr;
  int best_rank = 0;
  for (const WindowFacts& window : by_activation) {
    if (!window.normal || window.private_or_guest) continue;
    if (!wanted.empty()) {
      if (window.id == wanted) return &window;
      continue;
    }
    const int rank = 1 + (window.profile_dir == profile_dir ? 4 : 0) + (window.minimized ? 0 : 2) + (window.busy ? 0 : 1);
    if (rank > best_rank) {
      best = &window;
      best_rank = rank;
    }
  }
  return best;
}

std::optional<int64_t> ParentInProcessStat(std::string_view stat) {
  // "<pid> (<name>) <state> <parent> …"
  const size_t name_end = stat.rfind(')');
  if (name_end == std::string_view::npos || name_end + 4 > stat.size() || stat[name_end + 1] != ' ' || stat[name_end + 3] != ' ') return std::nullopt;
  int64_t parent = 0;
  size_t at = name_end + 4;
  for (; at < stat.size() && stat[at] >= '0' && stat[at] <= '9' && parent < 1000000000; ++at) parent = parent * 10 + (stat[at] - '0');
  if (at == name_end + 4 || at >= stat.size() || stat[at] != ' ') return std::nullopt;
  return parent;
}

std::optional<Error> CheckModArgs(const Request& request) {
  if (request.verb == "mods.add") {
    config::ModSourceKind kind = config::ModSourceKind::kFolder;
    if (const std::string why = config::CheckModSource(request.args.Get("source")->as_string(), &kind); !why.empty()) return MakeError(ErrorCode::kBadArgs, why);
  }
  if (request.verb == "mods.update") {
    if (const std::string why = config::CheckCodeItemId(config::CodeKind::kMod, request.args.Get("id")->as_string()); !why.empty()) return MakeError(ErrorCode::kBadArgs, why + ".");
  }
  return std::nullopt;
}

Json ModsListData(const std::string& folder, std::span<const ModFacts> mods) {
  Json list = Json::MakeArray();
  for (const ModFacts& mod : mods) {
    Json item = Json::MakeObject();
    item.Set("id", crescent::fs::DisplayName(mod.id));
    item.Set("state", mod.state);
    item.Set("on", mod.on);
    item.Set("running", mod.running);
    list.Push(std::move(item));
  }
  Json out = Json::MakeObject();
  out.Set("folder", crescent::fs::DisplayName(folder));
  out.Set("mods", std::move(list));
  return out;
}

Json ModsAddData(const ModAdded& added) {
  Json out = Json::MakeObject();
  out.Set("id", crescent::fs::DisplayName(added.id));
  out.Set("name", crescent::fs::DisplayName(added.name));
  out.Set("hash", added.hash);
  out.Set("alreadyWaiting", added.already_waiting);
  out.Set("from", crescent::fs::DisplayName(added.from));
  out.Set("review", std::string(kModsReviewSentence));
  return out;
}

Json CommandRunData(std::string_view id, std::string_view window, std::string_view profile_dir) {
  Json out = Json::MakeObject();
  out.Set("id", std::string(id));
  out.Set("window", std::string(window));
  out.Set("profile", std::string(profile_dir));
  return out;
}

// ---- Grants and verbs ----

Error GrantError(const Verb& verb, std::string_view capability, GrantRefusal why) {
  std::string_view prompt = "blocked";
  std::string_view said;
  switch (why) {
    case GrantRefusal::kShown:
      prompt = "shown";
      said = "Crescent is asking you now. Answer there, then send it again.";
      break;
    case GrantRefusal::kQueued:
      prompt = "queued";
      said = "the question waits behind another one, or behind a dialog that is open in Crescent. It is asked while the connection stays, at most a minute.";
      break;
    case GrantRefusal::kTimedOut:
      prompt = "timed_out";
      said = "nobody answered Crescent's prompt in time. Run it again and answer in Crescent.";
      break;
    case GrantRefusal::kNotRead:
      prompt = "timed_out";
      said = "Crescent could not read in time what you have allowed: macOS may be asking you for your keychain password. Run it again.";
      break;
    case GrantRefusal::kDenied:
      prompt = "denied";
      said = "you chose Not now.";
      break;
    case GrantRefusal::kStopped:
      prompt = "denied";
      said = "you pressed Stop. Nothing was done.";
      break;
    case GrantRefusal::kChanged:
      said = "what has to be allowed changed after it was asked for. Nothing was done: run it again.";
      break;
    case GrantRefusal::kResting:
      prompt = "denied";
      said = "you chose Not now less than ten minutes ago, so Crescent does not ask again yet. Settings > Advanced > Scripts can allow it.";
      break;
    case GrantRefusal::kFull:
      said = "Crescent already has a prompt open and three more waiting.";
      break;
    case GrantRefusal::kNoWindow:
      said = "Crescent has no normal window to ask you in. Open a window, then run it again.";
      break;
  }
  // A site's grant has a code of its own, which names the site.
  const std::optional<Capability> parsed = ParseCapability(capability);
  const bool site = parsed && !parsed->site.empty();
  // A tab to hand over has a grant of its own, named by a number that means nothing to the person, and Settings cannot give it.
  const bool tab = parsed && !parsed->tab.empty();
  if (tab && why == GrantRefusal::kResting) said = "you chose Not now less than ten minutes ago, so Crescent does not ask again yet.";
  Error error = MakeError(site ? ErrorCode::kSiteNotAllowed : ErrorCode::kGrantRequired,
                          "\"" + Words(verb) + "\" needs " + (tab ? std::string("your permission to use that tab") : "the grant " + std::string(capability)) + ": " +
                              std::string(said));
  if (site) error.site = parsed->site;
  error.grant = std::string(capability);
  error.prompt = std::string(prompt);
  return error;
}

std::optional<std::string_view> ArrivesInPr(std::string_view verb) {
  for (const Arrives& arrives : kArrives) {
    if (arrives.verb == verb) return arrives.pr;
  }
  return std::nullopt;
}

bool BrowserAnswers(std::string_view verb) {
  for (const std::string_view answered : kAnswered) {
    if (answered == verb) return true;
  }
  return false;
}

Error NotBuiltYet(const Verb& verb) {
  if (verb.name == "instances") {
    return MakeError(ErrorCode::kUnsupported, "The crescent tool lists the running browsers itself: run `crescent instances`.");
  }
  const std::string cannot = "This Crescent cannot do \"" + Words(verb) + "\" yet";
  const std::optional<std::string_view> pr = ArrivesInPr(verb.name);
  return MakeError(ErrorCode::kUnsupported, pr ? cannot + ": it arrives in PR " + std::string(*pr) + " of the plan." : cannot + ".");
}

std::optional<Error> CheckRequest(const Request& request, std::span<const ProfileFacts> profiles, std::string* profile_dir, std::string* capability) {
  profile_dir->clear();
  capability->clear();
  if (std::optional<Error> error = CheckArgs(request.verb, request.args)) return error;
  const Verb* verb = FindVerb(request.verb);
  if (!verb) return MakeError(ErrorCode::kUnknownVerb, "No such verb.");
  ProfileChoice choice = ChooseProfile(request.profile, profiles);
  if (choice.error) return choice.error;
  *profile_dir = std::move(choice.dir);
  // Nobody is asked to allow what cannot be done.
  if (!BrowserAnswers(verb->name)) return NotBuiltYet(*verb);
  // Nor before what is asked for makes sense.
  if (std::optional<Error> error = CheckListArgs(request)) return error;
  if (std::optional<Error> error = CheckActionArgs(request)) return error;
  if (std::optional<Error> error = CheckPageArgs(request)) return error;
  if (std::optional<Error> error = CheckRecordArgs(request)) return error;
  if (std::optional<Error> error = CheckModArgs(request)) return error;
  if (std::optional<Error> error = CheckLookArgs(request)) return error;
  if (std::optional<Error> error = CheckModeArgs(request)) return error;
  if (verb->name != "commands.run") {
    // A list asked for with its addresses needs the grant to read them, and is asked like anything that needs one.
    *capability = AsksForAddresses(request) ? "tabs.read" : verb->capability;
    return std::nullopt;
  }
  // The command decides what `commands run` needs.
  const std::string& id = request.args.Get("id")->as_string();
  const std::optional<CommandClass> command_class = ClassOf(id);
  if (!command_class) return MakeError(ErrorCode::kUnknownCommand, "No command has that id. `crescent commands list` lists them.");
  const std::optional<std::string_view> needed = CapabilityForCommand(id);
  if (!needed) return MakeError(ErrorCode::kNeverAllowed, "No script may run " + id + ".");
  // Closing is the script's own tabs' business (tab close, tabs close), never a command's: the browser's handlers would take a tab out of a split view, or a
  // whole group or window, with nobody asked. Split views are the person's: a command that makes or changes one opens pickers and drops panes the script
  // cannot see.
  if (NotForScriptsToRun(id)) return NotForScripts(id);
  *capability = *needed;
  return std::nullopt;
}

Error NotForScripts(std::string_view id) {
  if (ChangesSplits(id)) return MakeError(ErrorCode::kNotForScripts, "This command works on split views. Scripts do not run it.");
  return MakeError(ErrorCode::kNotForScripts, "This command closes tabs. Scripts close tabs with tab close or tabs close.");
}

std::string_view VerdictFor(std::string_view error_code) {
  if (error_code.empty()) return "ok";
  if (error_code == ErrorCodeName(ErrorCode::kGrantRequired) || error_code == ErrorCodeName(ErrorCode::kSiteNotAllowed) ||
      error_code == ErrorCodeName(ErrorCode::kNeverAllowed) || error_code == ErrorCodeName(ErrorCode::kNotForScripts)) {
    return "denied";
  }
  return "error";
}

// ---- What the verbs answer ----

std::optional<Error> CheckModeArgs(const Request& request) {
  if (request.verb != "mode.set") return std::nullopt;
  const std::string& mode = request.args.Get("mode")->as_string();
  if (mode == config::kModeOff || config::IsModeId(mode)) return std::nullopt;
  return MakeError(ErrorCode::kBadArgs, "A mode is named by its file in modes/, without .toml: lowercase letters, digits and hyphens. The word off turns modes off.");
}

Json ModesData(std::span<const config::Mode> modes, const std::string& selected, bool safe_mode) {
  Json list = Json::MakeArray();
  bool read = false;
  for (const config::Mode& mode : modes) {
    const bool on = mode.id == selected;
    read = read || on;
    Json item = Json::MakeObject();
    item.Set("id", mode.id);
    item.Set("title", crescent::fs::DisplayName(mode.title));
    item.Set("on", on);
    list.Push(std::move(item));
  }
  Json out = Json::MakeObject();
  out.Set("modes", std::move(list));
  if (!selected.empty()) out.Set(read ? "active" : "notRead", selected);
  out.Set("safeMode", safe_mode);
  return out;
}

Json CommandsListData() {
  Json commands = Json::MakeArray();
  for (const config::CommandInfo& command : config::Commands()) {
    const std::optional<CommandClass> command_class = ClassOf(command.id);
    Json item = Json::MakeObject();
    item.Set("id", std::string(command.id));
    item.Set("name", std::string(command.description));
    item.Set("class", command_class == CommandClass::kSafe ? "safe" : command_class == CommandClass::kAsk ? "ask" : "never");
    item.Set("forScripts", command_class && *command_class != CommandClass::kNever && !NotForScriptsToRun(command.id));
    commands.Push(std::move(item));
  }
  Json out = Json::MakeObject();
  out.Set("commands", std::move(commands));
  return out;
}

Json ReloadData(const std::string& folder, const std::string& folder_error, bool folder_exists, std::span<const config::FileStatus> files, const config::StatusLine& summary) {
  Json list = Json::MakeArray();
  for (const config::FileStatus& file : files) {
    Json item = Json::MakeObject();
    item.Set("name", crescent::fs::DisplayName(file.name));
    item.Set("state", std::string(config::FileStateName(file.state)));
    item.Set("symlink", file.symlink);
    std::string problem;
    if (file.state == config::FileState::kError) {
      problem = "line " + std::to_string(file.error.line) + ", column " + std::to_string(file.error.column) + ": " + file.error.message;
    } else if (!file.defaults_error.empty()) {
      problem = "Crescent's own default could not be read: " + file.defaults_error;
    }
    if (!problem.empty()) item.Set("problem", crescent::fs::DisplayName(problem));
    Json warnings = Json::MakeArray();
    for (const std::string& warning : file.warnings) warnings.Push(crescent::fs::DisplayName(warning));
    item.Set("warnings", std::move(warnings));
    if (file.more_warnings) item.Set("moreWarnings", static_cast<int64_t>(file.more_warnings));
    list.Push(std::move(item));
  }
  // A folder that is not there is not one with no files in it.
  const std::string none = !folder_error.empty() ? folder_error : folder_exists ? std::string() : "There is no config folder " + folder + ", or Crescent cannot open it. No file of yours was read.";
  Json out = Json::MakeObject();
  out.Set("folder", crescent::fs::DisplayName(folder));
  out.Set("folderExists", folder_error.empty() && folder_exists);
  out.Set("ok", none.empty() && (summary.kind == config::StatusLine::Kind::kAllLoaded || summary.kind == config::StatusLine::Kind::kNoFiles));
  out.Set("summary", crescent::fs::DisplayName(none.empty() ? summary.text : none));
  out.Set("files", std::move(list));
  return out;
}

Json ThemedData(const config::ThemedStatus& status) {
  const auto shown = [](const std::string& text) { return crescent::fs::DisplayName(text); };
  Json templates = Json::MakeArray();
  for (const config::ThemedTemplateStatus& item : status.templates) {
    Json one = Json::MakeObject();
    one.Set("name", shown(item.name));
    one.Set("output", shown(item.output));
    one.Set("source", item.source);
    one.Set("ok", item.ok);
    one.Set("state", std::string(config::ThemedStateName(item.state)));
    if (item.reason != config::ThemedReason::kNone) one.Set("reason", std::string(config::ThemedReasonCode(item.reason)));
    if (!item.error.empty()) one.Set("error", shown(item.error));
    if (item.line > 0) one.Set("line", static_cast<int64_t>(item.line));
    if (item.column > 0) one.Set("column", static_cast<int64_t>(item.column));
    if (!item.path.empty()) one.Set("path", shown(item.path));
    templates.Push(std::move(one));
  }
  Json targets = Json::MakeArray();
  for (const config::ThemedTargetStatus& item : status.targets) {
    Json one = Json::MakeObject();
    one.Set("name", shown(item.name));
    one.Set("template", shown(item.template_name));
    one.Set("path", shown(item.path));
    if (!item.resolved.empty()) one.Set("resolved", shown(item.resolved));
    one.Set("state", std::string(config::ThemedStateName(item.state)));
    if (item.reason != config::ThemedReason::kNone) one.Set("reason", std::string(config::ThemedReasonCode(item.reason)));
    if (!item.message.empty()) one.Set("message", shown(item.message));
    if (!item.seen.empty()) one.Set("asking", item.asking);
    targets.Push(std::move(one));
  }
  Json warnings = Json::MakeArray();
  for (const std::string& warning : status.warnings) warnings.Push(shown(warning));
  Json out = Json::MakeObject();
  out.Set("ok", !config::ThemedHasProblem(status));
  out.Set("checked", status.checked);
  out.Set("follow", status.follow);
  out.Set("filesWritten", static_cast<int64_t>(status.files_written));
  out.Set("templates", std::move(templates));
  out.Set("targets", std::move(targets));
  out.Set("warnings", std::move(warnings));
  if (status.more_warnings) out.Set("moreWarnings", static_cast<int64_t>(status.more_warnings));
  if (!status.targets_error.empty()) out.Set("targetsError", shown(status.targets_error));
  if (status.record_failed) out.Set("recordFailed", true);
  if (status.hook_paused) out.Set("hookPaused", true);
  return out;
}

ThemeLook::ThemeLook() = default;
ThemeLook::ThemeLook(const ThemeLook&) = default;
ThemeLook::ThemeLook(ThemeLook&&) = default;
ThemeLook& ThemeLook::operator=(const ThemeLook&) = default;
ThemeLook& ThemeLook::operator=(ThemeLook&&) = default;
ThemeLook::~ThemeLook() = default;

std::optional<Error> CheckLookArgs(const Request& request) {
  if (request.verb != "theme.look" || config::IsThemeId(request.args.Get("theme")->as_string())) return std::nullopt;
  return MakeError(ErrorCode::kBadArgs, "A theme is named by its folder in themes/: lowercase letters, digits and hyphens.");
}

std::optional<Error> LookRefused(const ThemeLook& look) {
  if (look.pictures.empty() || look.checks.empty()) return MakeError(ErrorCode::kInternal, "The theme could not be drawn.");
  for (const ThemeLookPicture& picture : look.pictures) {
    if (picture.bytes > kMaxThemeLookPictureBytes) return MakeError(ErrorCode::kTooLarge, "The " + picture.mode + " drawing of the theme is larger than 2 MiB.");
    if (picture.bytes == 0 || picture.png.size() != (picture.bytes + 2) / 3 * 4) {
      return MakeError(ErrorCode::kInternal, "The " + picture.mode + " drawing of the theme could not be made into a picture.");
    }
  }
  return std::nullopt;
}

std::string ContrastText(double ratio) {
  // The largest there is, 21, is black on white. The addition takes back what a number like 1.08 loses as a double.
  const int64_t hundredths = ratio > 0 ? static_cast<int64_t>(std::min(ratio, 100.0) * 100 + 1e-6) : 0;
  std::string text = std::to_string(hundredths / 100) + "." + std::to_string(hundredths / 10 % 10);
  if (hundredths % 10) text += std::to_string(hundredths % 10);
  return text;
}

std::optional<int64_t> ContrastHundredths(std::string_view text) {
  const size_t dot = text.find('.');
  if (dot == std::string_view::npos || dot < 1 || dot > 3 || text.size() - dot < 2 || text.size() - dot > 3) return std::nullopt;
  int64_t value = 0;
  for (const char c : text) {
    if (c == '.') continue;
    if (c < '0' || c > '9') return std::nullopt;
    value = value * 10 + (c - '0');
  }
  // A second dot was passed over: then there are fewer digits than places.
  if (text.find('.', dot + 1) != std::string_view::npos) return std::nullopt;
  return text.size() - dot == 2 ? value * 10 : value;
}

Json ThemeLookData(const ThemeLook& look) {
  Json pictures = Json::MakeArray();
  for (const ThemeLookPicture& picture : look.pictures) {
    Json one = Json::MakeObject();
    one.Set("mode", picture.mode);
    one.Set("width", static_cast<int64_t>(picture.width));
    one.Set("height", static_cast<int64_t>(picture.height));
    one.Set("png", picture.png);
    pictures.Push(std::move(one));
  }
  bool passed = true;
  Json checks = Json::MakeArray();
  for (const ThemeLookCheck& check : look.checks) {
    const std::string ratio = ContrastText(check.ratio), needed = ContrastText(check.needed);
    const bool enough = ContrastHundredths(ratio) >= ContrastHundredths(needed);
    passed = passed && enough;
    Json one = Json::MakeObject();
    one.Set("mode", check.mode);
    one.Set("name", check.name);
    one.Set("ratio", ratio);
    one.Set("needed", needed);
    one.Set("passed", enough);
    checks.Push(std::move(one));
  }
  Json warnings = Json::MakeArray();
  for (const std::string& warning : look.warnings) warnings.Push(crescent::fs::DisplayName(warning));
  Json out = Json::MakeObject();
  out.Set("id", look.id);
  out.Set("name", crescent::fs::DisplayName(look.name));
  out.Set("passed", passed);
  out.Set("pictures", std::move(pictures));
  out.Set("checks", std::move(checks));
  out.Set("warnings", std::move(warnings));
  if (look.more_warnings) out.Set("moreWarnings", static_cast<int64_t>(look.more_warnings));
  return out;
}

Json StatusData(const std::string& browser, std::span<const ProfileFacts> profiles) {
  Json protocol = Json::MakeObject();
  protocol.Set("min", kClientVersions.min);
  protocol.Set("max", kClientVersions.max);
  Json list = Json::MakeArray();
  for (const ProfileFacts& profile : profiles) {
    Json item = Json::MakeObject();
    item.Set("dir", profile.dir);
    item.Set("name", profile.name);
    item.Set("active", profile.active);
    item.Set("loaded", profile.loaded);
    list.Push(std::move(item));
  }
  Json out = Json::MakeObject();
  out.Set("browser", browser);
  out.Set("protocol", std::move(protocol));
  out.Set("profiles", std::move(list));
  return out;
}

std::string ChannelFor(std::string_view bundle_id) {
  constexpr std::string_view kQa = "com.crescentbrowser.macos.qa";
  if (bundle_id == "com.crescentbrowser.macos") return "release";
  if (bundle_id == "com.crescentbrowser.macos.dev") return "dev";
  if (bundle_id == kQa || (bundle_id.starts_with(kQa) && bundle_id.substr(kQa.size()).starts_with("."))) return "qa";
  return std::string();
}

}  // namespace crescent::control
