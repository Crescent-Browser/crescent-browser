// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/command_actions.h"

#include <algorithm>
#include <utility>

#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "build/build_config.h"
#include "crescent/command_file_entries.h"
#include "crescent/program_files.h"
#include <native/core/config/command_registry.h>
#include <native/core/config/program_rules.h>

#if BUILDFLAG(IS_MAC)
#include "crescent/command_path_mac.h"
#endif

#if BUILDFLAG(IS_POSIX)
#include <unistd.h>
#endif

namespace crescent {

namespace {

std::u16string ToUtf16(const std::string& text) {
  return base::UTF8ToUTF16(text);
}

// What a run is filled with (0.6), from the window as it is now, what was typed, and the row chosen in a provider's list.
config::RunTexts TextsOf(const std::u16string& typed, const CommandWindowFacts& facts, const std::optional<config::ProviderChoice>& row) {
  config::RunTexts texts;
  // Set only when something was typed: an empty one would fill {query} with nothing, and a chain step that needs text would start its program with an empty argument. A
  // provider's row came from a query that may be empty (min_chars 0), and that is a value.
  if (!typed.empty() || row) texts.query = base::UTF16ToUTF8(typed);
  if (row) {
    texts.value = row->value;
    texts.label = row->label;
  }
  const GURL page = CommandPageURL(facts.page);
  if (page.is_valid()) {
    texts.url = CommandPageAddress(page);
    texts.host = page.host();
  }
  texts.title = facts.title;
  if (!facts.space.empty()) texts.space = facts.space;
  base::Time::Exploded now;
  base::Time::Now().LocalExplode(&now);
  texts.date = base::StringPrintf("%04d-%02d-%02d", now.year, now.month, now.day_of_month);
  texts.time = base::StringPrintf("%02d%02d%02d", now.hour, now.minute, now.second);
  return texts;
}

// "scripts/standup-notes exited with 1", or for a program that was not started "did not run, it is not executable (chmod +x): scripts/standup-notes". A notice has one
// line, so the reason comes before the program's name, and long paths are shortened.
std::string ProgramReason(const std::string& label, const ScriptResult& result) {
  const std::string why = config::WithShortFolder(result.FailureText(ScriptKind::kCommand));
  const std::string named = config::ShortenedPath(label);
  return result.started ? base::StrCat({named, " ", why}) : base::StrCat({"did not run, ", why, ": ", named});
}

// `notify` as it applies to the entry: only a run and a chain have one; any other entry says when it could not open.
config::CommandNotify NotifyOf(const config::CommandEntry& entry) {
  const bool has_notify = entry.kind == config::CommandKind::kRun || entry.kind == config::CommandKind::kSteps;
  return has_notify ? entry.notify : config::CommandNotify::kFailure;
}

// Whether asking the system to open `real` would start something: by its name, its mode, or on macOS what the system says it is. `real` has every link followed.
bool StartsAProgram(const base::FilePath& real, bool folder) {
  bool executable = false;
#if BUILDFLAG(IS_POSIX)
  int mode = 0;
  if (!folder && base::GetPosixFilePermissions(real, &mode)) {
    executable = (mode & (base::FILE_PERMISSION_EXECUTE_BY_USER | base::FILE_PERMISSION_EXECUTE_BY_GROUP | base::FILE_PERMISSION_EXECUTE_BY_OTHERS)) != 0;
  }
#endif
  bool program = config::OpensAsProgram(real.BaseName().AsUTF8Unsafe(), folder, executable);
#if BUILDFLAG(IS_MAC)
  program = program || MacOpenStartsAProgram(real);
#endif
  return program;
}

// Why a path that would start a program must not, whatever the switch says: what CheckProgram holds a `run` to (crescent/script_runner.cc), without the rules about
// executing a file. `real` is the file that is opened, and `written` leads to it: the path as the entry writes it, with links on the way or not, or, when `alias`, the
// Finder alias that points at it. `pointed` is set to whether it leads there by a link or an alias.
std::string OpenedProgramRefusal(const base::FilePath& written, const base::FilePath& real, bool alias, const base::FilePath& config_folder,
                                 const std::string& file, bool* pointed) {
#if BUILDFLAG(IS_POSIX)
  const uint32_t user = geteuid();
  if (config_folder.empty()) return "the file that declares this program is not known";
  if (std::string refusal = config::DeclaringFileRefusal(file, GatherFileFactsWithFolders(config_folder.AppendASCII(file)), user); !refusal.empty()) return refusal;
  config::OpenedPath opened;
  opened.real = HookPathText(real);
  opened.file = GatherFileFactsWithFolders(real);
  // Each part of the written way is looked at (lstat): a difference in case or a "." from the real path is not a link.
  const config::WrittenPath way = config::WalkWrittenPath(
      HookPathText(written), [](const std::string& part) { return base::IsLink(base::FilePath(part)); },
      [](const std::string& part) { return HookPathText(base::MakeAbsoluteFilePath(base::FilePath(part))); });
  opened.written = way.path;
  *pointed = way.link || alias;
  // Whoever can write a folder on the way can point the link or the alias at another of the person's files.
  if (way.link || alias) {
    const base::FilePath named(way.path);
    AddFolderChain(named.DirName(), &opened.written_folders);
    opened.file.link = alias || base::IsLink(named);
  }
  return config::OpenedProgramSkipReason(opened, user);
#else
  return config::kProgramsPlatformMessage;
#endif
}

// A location file is checked as a file, and the system then opens what it names. Why `real` is not opened for that, or empty when it is none or names only a web page
// or a mail address. Only macOS follows one that holds an address.
std::string LocationRefusal(const base::FilePath& real) {
  const std::string name = real.BaseName().AsUTF8Unsafe();
  if (config::IsFileLocation(name)) return config::kFileLocationRefusal;
#if BUILDFLAG(IS_MAC)
  if (config::IsAddressLocation(name) || MacIsLocationFile(real)) return config::LocationAddressRefusal(MacLocationAddress(real));
#endif
  return std::string();
}

// The end of a program a chain did not wait for.
void DetachedDone(std::shared_ptr<CommandActionsHost> host, std::string title, config::CommandNotify notify, std::string label, ScriptResult result) {
  if (result.ok()) return;
  const std::string reason = ProgramReason(label, result);
  LOG(WARNING) << "Crescent commands: " << title << ": " << reason;
  if (notify != config::CommandNotify::kNever && host->Facts().alive) host->ShowNotice(ToUtf16(CommandFailedText(title, reason)));
}

}  // namespace

std::string CommandStoppedText(const std::string& title, size_t step, const std::string& reason) {
  return base::StrCat({title, " stopped at step ", base::NumberToString(step), ": ", reason});
}

std::string CommandFailedText(const std::string& title, const std::string& reason) {
  return base::StrCat({title, ": ", reason});
}

std::string CommandNotOfferedText(const std::string& title) {
  return base::StrCat({title, " is not offered in a private window"});
}

std::string AppProgramRefusal(const base::FilePath& app, const base::FilePath& program) {
#if BUILDFLAG(IS_POSIX)
  const auto refusal = [&app](std::string_view part, const base::FilePath& written) {
    const base::FilePath real = base::MakeAbsoluteFilePath(written);
    config::HookFileFacts facts;
    if (!real.empty()) facts = GatherFileFactsWithFolders(real);
    // As the bundle's path has no link, one on this path is inside the bundle.
    facts.link = config::WalkWrittenPath(
                     HookPathText(written), [](const std::string& path) { return base::IsLink(base::FilePath(path)); },
                     [](const std::string& path) { return HookPathText(base::MakeAbsoluteFilePath(base::FilePath(path))); })
                     .link;
    return config::AppPartSkipReason(part, HookPathText(app), HookPathText(real), facts, geteuid());
  };
  // What names the program decides as much as the program. macOS reads the second list instead of the first where there is one.
  const base::FilePath contents = app.Append("Contents");
  if (std::string why = refusal("Info.plist", contents.Append("Info.plist")); !why.empty()) return why;
  if (const base::FilePath own = contents.Append("Info-macos.plist"); base::PathExists(own) || base::IsLink(own)) {
    if (std::string why = refusal("Info-macos.plist", own); !why.empty()) return why;
  }
  if (program.empty()) return "its program is not a file inside it";
  return refusal("program", program);
#else
  return config::kProgramsPlatformMessage;
#endif
}

CommandPathFacts LookAtCommandPath(const base::FilePath& path, const base::FilePath& config_folder, const std::string& file) {
  CommandPathFacts facts;
  facts.real = base::MakeAbsoluteFilePath(path);  // every link followed; empty when there is nothing there
  base::File::Info info;
  if (facts.real.empty() || !base::GetFileInfo(facts.real, &info)) return facts;
  facts.exists = true;
#if BUILDFLAG(IS_WIN)
  facts.unfollowed_link = base::IsLink(path);  // MakeAbsoluteFilePath follows none here
#endif
  facts.folder = info.is_directory;
  facts.program = StartsAProgram(facts.real, facts.folder);
  if (!facts.program) return facts;
  facts.skipped = OpenedProgramRefusal(path, facts.real, /*alias=*/false, config_folder, file, &facts.pointed);
  // What follows reads the file to see what it points at, so only a file that passed is looked into.
  if (!facts.skipped.empty() || facts.folder) return facts;
#if BUILDFLAG(IS_MAC)
  // An alias hides what the system would open. A program it points at is checked as a link's target is, and is then what is opened: what was looked at.
  if (MacIsAliasFile(facts.real)) {
    const base::FilePath hop = MacAliasHop(facts.real);
    const base::FilePath target = hop.empty() ? base::FilePath() : base::MakeAbsoluteFilePath(hop);
    base::File::Info pointed;
    if (target.empty() || !base::GetFileInfo(target, &pointed)) {
      facts.skipped = "it is an alias whose target cannot be found";
      return facts;
    }
    // Followed once: an alias of an alias could sit in a folder anyone can write, and point the chain at another of the person's programs.
    if (MacIsAliasFile(target)) {
      facts.skipped = config::kAliasOfAliasRefusal;
      return facts;
    }
    if (!StartsAProgram(target, pointed.is_directory)) return facts;  // a document or a folder: the alias itself is opened
    facts.skipped = OpenedProgramRefusal(facts.real, target, /*alias=*/true, config_folder, file, &facts.pointed);
    // The way from the alias to the program is held to a written path's rule: a link on it, in a folder others can write, could be pointed elsewhere.
    if (facts.skipped.empty()) {
      bool through_link = false;
      facts.skipped = OpenedProgramRefusal(hop, target, /*alias=*/false, config_folder, file, &through_link);
    }
    facts.real = target;
    facts.folder = pointed.is_directory;
    if (!facts.skipped.empty() || facts.folder) return facts;
  }
#endif
  facts.skipped = LocationRefusal(facts.real);
  return facts;
}

std::vector<CommandPathFacts> LookAtCommandPaths(const std::vector<CommandPathAsked>& paths, const base::FilePath& config_folder) {
  std::vector<CommandPathFacts> facts;
  facts.reserve(paths.size());
  for (const CommandPathAsked& asked : paths) facts.push_back(LookAtCommandPath(asked.path, config_folder, asked.file));
  return facts;
}

std::string CommandPathRefusal(const base::FilePath& path, const CommandPathFacts& facts, bool private_window, const std::string& programs_refusal) {
  // A notice has one line: the reason comes first, and long paths are shortened.
  const std::string shown = config::ShortenedPath(path.AsUTF8Unsafe());
  if (!facts.exists) return shown + " is not there";
  if (!facts.program) return std::string();
  std::string why;
  if (private_window) {
    why = "a private window does not open a program";
  } else if (!programs_refusal.empty()) {
    why = programs_refusal == config::kProgramsSwitchMessage ? std::string("turn on Run my programs") : programs_refusal;
  } else if (!facts.skipped.empty()) {
    const std::string real = facts.real.AsUTF8Unsafe();
    LOG(WARNING) << "Crescent commands: not opened: " << path.AsUTF8Unsafe() << ": "
                 << (facts.pointed ? config::PointedAtReason(facts.skipped, real) : facts.skipped);  // whole, for the log
    why = config::WithShortFolder(facts.skipped);
    if (facts.pointed) why = config::PointedAtReason(why, config::ShortenedPath(real));
  } else {
    return std::string();
  }
  return base::StrCat({"not opened, ", why, ": ", shown});
}

CommandActions& CommandActions::Get() {
  static base::NoDestructor<CommandActions> instance;
  return *instance;
}

CommandActions::CommandActions() = default;
CommandActions::~CommandActions() = default;

CommandActions::Step CommandActions::StepOfEntry(const config::CommandEntry& entry) {
  Step step;
  step.file = config::CommandFileOf(entry);
  switch (entry.kind) {
    case config::CommandKind::kUrl:
      step.kind = Step::Kind::kOpen;
      step.open.url = entry.url;
      step.open.uses_query = entry.uses_query;
      step.open.uses_page = entry.uses_page;
      step.sites = entry.sites;
      break;
    case config::CommandKind::kOpen:
      step.kind = Step::Kind::kOpen;
      step.open = entry.open;
      step.sites = entry.sites;
      break;
    case config::CommandKind::kRun:
      step.kind = Step::Kind::kRun;
      step.id = entry.id;
      step.argv = entry.argv;
      step.secrets = entry.secrets;
      step.timeout_s = entry.timeout_s;
      step.sites = entry.sites;
      break;
    case config::CommandKind::kSteps:
      break;  // a chain is never a step: the caller does not pass one
    case config::CommandKind::kProvider:
      break;  // never a step: Run passes its Return action as an entry of its own kind, and a step that names a provider is refused
  }
  return step;
}

bool CommandActions::ResolveSteps(const config::CommandEntry& entry, const std::vector<config::CommandEntry>& entries, std::vector<Step>* steps, std::string* problem) {
  if (entry.kind != config::CommandKind::kSteps) {
    steps->push_back(StepOfEntry(entry));
    return true;
  }
  size_t number = 0;
  for (const config::CommandStep& written : entry.steps) {
    ++number;
    Step step;
    step.file = config::CommandFileOf(entry);  // unless the step names another entry (StepOfEntry)
    switch (written.kind) {
      case config::StepKind::kCommand: {
        if (config::FindCommand(written.command)) {
          step.kind = Step::Kind::kCommand;
          step.command = written.command;
          break;
        }
        // Not a command of the registry: an entry, looked up now. The file can have changed since the chain was read, so it can be gone, or be a chain.
        const auto named = std::find_if(entries.begin(), entries.end(), [&written](const config::CommandEntry& candidate) { return candidate.id == written.command; });
        if (named != entries.end() && named->kind == config::CommandKind::kProvider) {
          *problem = base::StrCat({"step ", base::NumberToString(number), " names ", written.command, ", which is a provider; a step cannot run a provider"});
          return false;
        }
        if (named == entries.end() || named->kind == config::CommandKind::kSteps) {
          *problem = base::StrCat({"step ", base::NumberToString(number), " names ", written.command, ", which is not a command"});
          return false;
        }
        step = StepOfEntry(*named);
        break;
      }
      case config::StepKind::kOpen:
        step.kind = Step::Kind::kOpen;
        step.open = written.open;
        break;
      case config::StepKind::kRun:
        step.kind = Step::Kind::kRun;
        step.id = entry.id;
        step.argv = written.argv;
        step.secrets = entry.secrets;
        step.wait = written.wait;
        break;
      case config::StepKind::kWait:
        step.kind = Step::Kind::kWait;
        step.wait_ms = written.wait_ms;
        break;
      case config::StepKind::kMode:
        step.kind = Step::Kind::kMode;
        step.mode = written.mode;
        break;
    }
    step.optional = written.optional;
    steps->push_back(std::move(step));
  }
  return true;
}

bool CommandActions::Busy(uint64_t window, std::string* title) const {
  for (const auto& pair : jobs_) {
    if (!pair.second.chain || pair.second.host->WindowId() != window) continue;
    *title = pair.second.entry.title;
    return true;
  }
  return false;
}

std::string CommandActions::Run(std::shared_ptr<CommandActionsHost> host, CommandRunRequest request, base::OnceCallback<void(CommandRunOutcome)> done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A provider runs from a row of its list only, and what runs is its Return action, as an entry of that kind: the rules below are then asked about exactly that.
  config::CommandEntry acted = config::ProviderReturnEntry(request.entry);
  const config::CommandEntry& entry = acted;
  const CommandWindowFacts facts = host->Facts();
  if (!facts.alive) return "the window is closed";
  const auto refuse = [&host](std::string why) {
    host->ShowNotice(ToUtf16(why));
    return why;
  };
  const std::vector<config::CommandEntry>& entries = host->Entries();
  if (request.entry.kind == config::CommandKind::kProvider) {
    // A Return that only opens the row's address (kOpenAddress) has nothing to run here: the bar opens it.
    if (!request.row || entry.kind == config::CommandKind::kProvider) return refuse(CommandFailedText(entry.title, "a provider runs only from a row of its list"));
    request.text = ToUtf16(request.row->query);
  } else {
    request.row.reset();
  }
  // 0.7: a private or guest window does not hand the page's address, host or title to a program. Refused here, so that nothing of a chain has run before its program step.
  if (facts.private_window && config::CommandGivesPageTextToProgram(entry, entries)) return refuse(CommandNotOfferedText(entry.title));
  // The `sites` of a chain and of a program, against the tab as it is now, whatever asked: a row found on another page, a key, a step. A chain's are looked at once, here
  // (its own steps may leave the site); a `url` or `open` entry's when it opens.
  if (entry.kind == config::CommandKind::kSteps || entry.kind == config::CommandKind::kRun) {
    if (!CommandSiteAllows(entry.sites, CommandPageURL(facts.page))) return refuse(CommandFailedText(entry.title, kCommandNotOnItsSites));
  }
  if (entry.uses_query && request.text.empty() && !request.row) return refuse(CommandFailedText(entry.title, "it needs text after its alias"));
  if (entry.kind == config::CommandKind::kSteps) {
    std::string running_title;
    if (Busy(host->WindowId(), &running_title)) return refuse(running_title + " is still running");
  }
  if (config::CommandRunsProgram(entry, entries)) {
    const std::string why = host->ProgramsRefusal();
    if (!why.empty()) return refuse(CommandFailedText(entry.title, why));
  }
  const std::string place = config::CommandPlaceProblem(entry, entries, host->Places());
  if (!place.empty()) return refuse(CommandFailedText(entry.title, place));

  Job job;
  std::string problem;
  if (!ResolveSteps(entry, entries, &job.steps, &problem)) return refuse(CommandFailedText(entry.title, problem));
  job.id = ++last_job_;
  job.host = std::move(host);
  job.entry = std::move(acted);
  job.text = std::move(request.text);
  job.row = std::move(request.row);
  job.destination = request.destination;
  job.chain = job.entry.kind == config::CommandKind::kSteps;
  job.started = base::TimeTicks::Now();
  job.done = std::move(done);
  const uint64_t id = job.id;
  const bool chain = job.chain;
  // A chain's `open` paths, each with its step's number: all are looked at before the first step, so a chain that would be refused at one does nothing at all.
  std::vector<size_t> numbers;
  std::vector<base::FilePath> paths;
  std::vector<CommandPathAsked> asked;
  if (chain) {
    for (size_t i = 0; i < job.steps.size(); ++i) {
      const Step& step = job.steps[i];
      if (step.kind != Step::Kind::kOpen || step.open.path.empty()) continue;
      const config::FilledPath path = config::FillOpenPath(step.open.path, job.host->Places());
      if (!path.ok) continue;  // the step says why
      numbers.push_back(i + 1);
      paths.push_back(base::FilePath::FromUTF8Unsafe(path.path));
      asked.push_back({paths.back(), step.file});
    }
  }
  const std::shared_ptr<CommandActionsHost> window = job.host;
  jobs_.emplace(id, std::move(job));
  if (chain) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&CommandActions::Deadline, weak_.GetWeakPtr(), id), kCommandChainLimit);
  }
  if (paths.empty()) {
    Next(id);
  } else {
    window->LookAtPaths(std::move(asked), base::BindOnce(&CommandActions::PathsLooked, weak_.GetWeakPtr(), id, std::move(numbers), std::move(paths)));
  }
  return std::string();
}

void CommandActions::PathsLooked(uint64_t id, std::vector<size_t> numbers, std::vector<base::FilePath> paths, std::vector<CommandPathFacts> facts) {
  // On a task of its own, as every answer a chain waits for is.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&CommandActions::PathsChecked, weak_.GetWeakPtr(), id, std::move(numbers), std::move(paths), std::move(facts)));
}

void CommandActions::PathsChecked(uint64_t id, std::vector<size_t> numbers, std::vector<base::FilePath> paths, std::vector<CommandPathFacts> facts) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Job* job = Find(id);
  if (!job) return;
  const CommandWindowFacts window = job->host->Facts();
  if (window.alive) {
    const std::string programs = job->host->ProgramsRefusal();
    for (size_t i = 0; i < facts.size() && i < paths.size() && i < numbers.size(); ++i) {
      if (!facts[i].exists) continue;  // not a program yet; an earlier step's program may make it, and its own step looks again
      std::string why = CommandPathRefusal(paths[i], facts[i], window.private_window, programs);
      if (why.empty()) continue;
      Finish(id, {false, numbers[i], std::move(why)}, /*refused=*/true);
      return;
    }
  }
  Next(id);
}

CommandActions::Job* CommandActions::Find(uint64_t id) {
  const auto found = jobs_.find(id);
  return found == jobs_.end() ? nullptr : &found->second;
}

void CommandActions::Next(uint64_t id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Job* job = Find(id);
  if (!job) return;
  const size_t at = job->index + 1;
  if (!job->host->Facts().alive) {
    Finish(id, {false, at, "the window was closed"});
    return;
  }
  if (job->chain && base::TimeTicks::Now() - job->started >= kCommandChainLimit) {
    Finish(id, {false, at, "it ran past 120 seconds"});
    return;
  }
  if (job->index >= job->steps.size()) {
    Finish(id, {true, 0, std::string()});
    return;
  }
  const Step step = job->steps[job->index];
  if (step.kind == Step::Kind::kWait) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&CommandActions::StepDone, weak_.GetWeakPtr(), id, std::string()),
                                                                    base::Milliseconds(step.wait_ms));
    return;
  }
  std::string reason;
  switch (step.kind) {
    case Step::Kind::kCommand:
      reason = job->host->RunCommand(step.command);
      if (!reason.empty()) reason = base::StrCat({step.command, " ", reason});
      break;
    case Step::Kind::kMode:
      reason = job->host->SwitchMode(step.mode);
      break;
    case Step::Kind::kOpen:
      reason = DoOpen(*job, step);
      break;
    case Step::Kind::kRun:
      reason = DoProgram(*job, step);
      break;
    case Step::Kind::kWait:
      break;  // handled above
  }
  if (reason.empty() && job->awaiting) return;  // StepResult goes on
  StepDone(id, std::move(reason));
}

void CommandActions::StepDone(uint64_t id, std::string reason) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Job* job = Find(id);
  if (!job || job->index >= job->steps.size()) return;
  const Step& step = job->steps[job->index];
  if (!reason.empty()) {
    if (!step.optional) {
      Finish(id, {false, job->index + 1, std::move(reason)});
      return;
    }
    LOG(WARNING) << "Crescent commands: " << job->entry.title << ": optional step " << (job->index + 1) << " did not work: " << reason;
  }
  // The tab a command made is for the open that follows it; a wait between the two keeps it (the host looks at the tab again).
  if (step.kind != Step::Kind::kWait) job->after_command = step.kind == Step::Kind::kCommand && reason.empty();
  ++job->index;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&CommandActions::Next, weak_.GetWeakPtr(), id));
}

std::string CommandActions::DoProgram(Job& job, const Step& step) {
  const CommandWindowFacts facts = job.host->Facts();
  // A step that names a `run` entry is held to that entry's sites, against the tab as it is when the step runs.
  if (std::string not_here = CommandPageProblem(/*uses_page=*/false, step.sites, CommandPageURL(facts.page)); !not_here.empty()) return not_here;
  const config::FilledRun filled = config::FillRunArguments(step.argv, TextsOf(job.text, facts, job.row), job.host->Places());
  if (!filled.ok) return filled.problem;
  ScriptRequest request;
  request.kind = ScriptKind::kCommand;
  request.id = step.id.empty() ? job.entry.id : step.id;
  request.declared_in = job.host->DeclaredIn(step.file);
  request.argv = filled.argv;
  request.secrets = step.secrets;
  request.timeout = step.timeout_s > 0 ? base::Seconds(step.timeout_s) : base::TimeDelta();
  const std::string label = step.argv.empty() ? std::string() : step.argv.front();
  if (!step.wait) {
    job.host->RunProgram(std::move(request), base::BindOnce(&DetachedDone, job.host, job.entry.title, NotifyOf(job.entry), label));
    return std::string();
  }
  job.awaiting = true;
  job.running = job.host->RunProgram(std::move(request), base::BindOnce(&CommandActions::ProgramEnded, weak_.GetWeakPtr(), job.id, label));
  return std::string();
}

void CommandActions::ProgramEnded(uint64_t id, std::string label, ScriptResult result) {
  const std::string output = config::LastOutputLines(result.out);
  if (!output.empty()) VLOG(1) << "Crescent commands: " << id << " printed: " << output;
  StepEnded(id, result.ok() ? std::string() : ProgramReason(label, result));
}

void CommandActions::StepEnded(uint64_t id, std::string reason) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&CommandActions::StepResult, weak_.GetWeakPtr(), id, std::move(reason)));
}

void CommandActions::StepResult(uint64_t id, std::string reason) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Job* job = Find(id);
  if (!job || !job->awaiting) return;
  job->awaiting = false;
  job->running = 0;
  StepDone(id, std::move(reason));
}

std::string CommandActions::DoOpen(Job& job, const Step& step) {
  const CommandWindowFacts facts = job.host->Facts();
  CommandOpenRequest request;
  request.in = step.open.in;
  request.in_set = step.open.in_set;
  request.space = step.open.space;
  request.destination = job.chain ? CommandBarDestination::kDefault : job.destination;
  request.after_command = job.after_command;
  // The entry's `sites` and the web page its address needs, looked at now, against the tab as it is now, the way the bar does.
  const bool needs_page = step.open.path.empty() && step.open.uses_page;
  if (std::string not_here = CommandPageProblem(needs_page, step.sites, CommandPageURL(facts.page)); !not_here.empty()) return not_here;
  if (!step.open.path.empty()) {
    const config::FilledPath path = config::FillOpenPath(step.open.path, job.host->Places());
    if (!path.ok) return path.problem;
    request.path = path.path;
    request.file = step.file;
    return OpenAndWait(job, request);
  }
  std::string problem;
  request.url = FillOpenSpecURL(step.open, job.text, facts.page, base::UTF8ToUTF16(facts.title), &problem, job.row ? &*job.row : nullptr);
  if (!request.url.is_valid()) return problem;
  return OpenAndWait(job, request);
}

std::string CommandActions::OpenAndWait(Job& job, const CommandOpenRequest& request) {
  job.awaiting = true;
  job.host->Open(request, base::BindOnce(&CommandActions::StepEnded, weak_.GetWeakPtr(), job.id));
  return std::string();
}

void CommandActions::Deadline(uint64_t id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Job* job = Find(id);
  if (!job) return;
  const uint64_t program = job->running;
  const size_t at = job->index + 1;
  std::shared_ptr<CommandActionsHost> host = job->host;
  Finish(id, {false, at, "it ran past 120 seconds"});
  if (program) host->CancelProgram(program);
}

void CommandActions::Finish(uint64_t id, CommandRunOutcome outcome, bool refused) {
  const auto found = jobs_.find(id);
  if (found == jobs_.end()) return;
  Job job = std::move(found->second);
  jobs_.erase(found);
  const config::CommandNotify notify = NotifyOf(job.entry);
  // A window that has gone, or is closing, is told nothing.
  const bool tell = job.host->Facts().alive;
  if (!outcome.ok) {
    const std::string text = job.chain ? CommandStoppedText(job.entry.title, outcome.step, outcome.reason) : CommandFailedText(job.entry.title, outcome.reason);
    LOG(WARNING) << "Crescent commands: " << text;
    if (tell && (refused || notify != config::CommandNotify::kNever)) job.host->ShowNotice(ToUtf16(text));
  } else if (tell && notify == config::CommandNotify::kAlways) {
    job.host->ShowNotice(ToUtf16(CommandFailedText(job.entry.title, "done")));
  }
  if (job.done) std::move(job.done).Run(outcome);
}

void CommandActions::CancelAll() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::map<uint64_t, Job> jobs = std::move(jobs_);
  jobs_.clear();
  weak_.InvalidateWeakPtrs();
  for (auto& pair : jobs) {
    if (pair.second.running) pair.second.host->CancelProgram(pair.second.running);
  }
}

}  // namespace crescent
