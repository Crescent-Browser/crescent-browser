// Copyright 2026 Crescent Authors. MIT License.
// commands.jsonc as command-bar entries: see command_file_entries.h.
#include "crescent/command_file_entries.h"

#include <algorithm>
#include <utility>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/task/thread_pool.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "build/build_config.h"
#include "crescent/script_runner.h"
#include <native/core/config/places.h>
#include <native/core/config/program_rules.h>
#include <native/core/config/program_status.h>

namespace crescent {

namespace {

constexpr config::Os ThisOs() {
#if BUILDFLAG(IS_MAC)
  return config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
  return config::Os::kWindows;
#else
  return config::Os::kLinux;
#endif
}

struct DeclaredProgram {
  config::ScriptKind kind = config::ScriptKind::kCommand;
  std::string id;
  std::string program;  // argv[0] as written
  std::string file;     // the file the entry is in (config::CommandFileOf)
};

// The programs the entries declare, each once: a `run` entry, and each `run` step of a chain under the chain's id. A step that names a `run` entry runs that entry's program,
// which is declared with the entry. A provider declares its own program as a provider's, and what its Return runs as a command's.
std::vector<DeclaredProgram> DeclaredProgramsOf(const std::vector<config::CommandEntry>& entries) {
  std::vector<DeclaredProgram> found;
  const auto add = [&found](const config::CommandEntry& entry, const std::vector<std::string>& argv, config::ScriptKind kind = config::ScriptKind::kCommand) {
    if (argv.empty()) return;
    const std::string& id = entry.id;
    const bool known = std::ranges::any_of(found, [&](const DeclaredProgram& have) { return have.kind == kind && have.id == id && have.program == argv.front(); });
    if (!known) found.push_back({kind, id, argv.front(), config::CommandFileOf(entry)});
  };
  for (const config::CommandEntry& written : entries) {
    if (written.kind == config::CommandKind::kProvider) add(written, written.provider.argv, config::ScriptKind::kProvider);
    const config::CommandEntry entry = config::ProviderReturnEntry(written);
    if (entry.kind == config::CommandKind::kRun) add(entry, entry.argv);
    if (entry.kind != config::CommandKind::kSteps) continue;
    for (const config::CommandStep& step : entry.steps) {
      if (step.kind == config::StepKind::kRun) add(entry, step.argv);
    }
  }
  return found;
}

// A program to look at: its full path (empty for one whose place did not resolve, which already says why) and the file that declares it.
struct ProgramAsked {
  std::string path;
  base::FilePath declared_in;
};

// Looks at the disk for each program: why it would not start, or empty. A pool thread.
std::vector<std::string> LookAtPrograms(base::FilePath config_folder, std::vector<ProgramAsked> programs) {
  std::vector<std::string> skipped;
  skipped.reserve(programs.size());
  for (const ProgramAsked& program : programs) skipped.push_back(program.path.empty() ? std::string() : CheckProgram(config_folder, program.declared_in, program.path).skipped);
  return skipped;
}

// Tells the service the programs of commands.jsonc and local/commands.jsonc under their own two kinds, so that the programs of another file (live-folders.toml's) stay listed. Both kinds are told
// each time, so that a kind whose last program has gone is cleared.
void TellDeclared(ConfigService& service, std::vector<config::ProgramEntry> programs) {
  for (const config::ScriptKind kind : {config::ScriptKind::kCommand, config::ScriptKind::kProvider}) {
    std::vector<config::ProgramEntry> of_kind;
    for (const config::ProgramEntry& entry : programs) {
      if (entry.kind == config::ScriptKindName(kind)) of_kind.push_back(entry);
    }
    service.SetDeclaredProgramsOfKind(config::ScriptKindName(kind), std::move(of_kind));
  }
}

}  // namespace

std::optional<std::string> NormalizeCommandSite(std::string_view text) { return NormalizeRouteSite(base::UTF8ToUTF16(text)); }

config::SiteNormalizer CommandSiteNormalizer() { return &NormalizeCommandSite; }

// static
CommandFileEntries& CommandFileEntries::Get() {
  static base::NoDestructor<CommandFileEntries> instance;
  return *instance;
}

CommandFileEntries::CommandFileEntries() = default;
CommandFileEntries::~CommandFileEntries() = default;

void CommandFileEntries::Attach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_ == service) return;
  if (service_) service_->RemoveObserver(this);
  service_ = service;
  if (!service) return;
  service->AddObserver(this);
  if (const config::CommandsResolved* resolved = service->commands_resolved()) {
    if (Apply(*resolved)) subscribers_.Notify();
  }
  DeclarePrograms();
}

void CommandFileEntries::Detach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service || service_ != service) return;
  service_->RemoveObserver(this);
  service_ = nullptr;
}

void CommandFileEntries::ResetForTesting() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_) service_->RemoveObserver(this);
  service_ = nullptr;
  entries_.clear();
  warnings_.clear();
  more_warnings_ = 0;
  logged_.clear();
  ++declare_generation_;
  subscribers_.Notify();
}

const config::CommandEntry* CommandFileEntries::Find(std::string_view id) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto it = std::ranges::find_if(entries_, [id](const config::CommandEntry& entry) { return entry.id == id; });
  return it == entries_.end() ? nullptr : &*it;
}

base::CallbackListSubscription CommandFileEntries::Subscribe(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return subscribers_.Add(std::move(callback));
}

base::CallbackListSubscription CommandFileEntries::SubscribeFiles(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return file_subscribers_.Add(std::move(callback));
}

void CommandFileEntries::LogRefusedOnce(const std::string& id, const std::string& problem) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::string key = id + "\n" + problem;
  if (std::ranges::find(logged_, key) != logged_.end()) return;
  logged_.push_back(key);
  const config::CommandEntry* const entry = Find(id);
  LOG(WARNING) << "Crescent config: " << (entry ? config::CommandFileOf(*entry) : config::kCommandsFileName) << ": the entry " << id << " did nothing: " << problem;
}

void CommandFileEntries::OnConfigFileChanged(const std::string& file, const config::Value&, const config::FileStatus&) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (file == config::kPathsFileName || file == config::kCommandsFileName) file_subscribers_.Notify();
  // local/paths.toml decides where a `{path:name}` program is, so a change of it changes what the programs resolve to.
  if (file == config::kPathsFileName && service_) DeclarePrograms();
  if (file != config::kCommandsFileName || !service_) return;
  // The service resolved the file once, with local/commands.jsonc over it, on its own sequence, before it told anyone; a change of either comes here. A file that does not parse keeps its last good entries (the service's value is
  // that); an edit that changes nothing tells nobody.
  if (const config::CommandsResolved* resolved = service_->commands_resolved()) {
    if (Apply(*resolved)) {
      subscribers_.Notify();
      DeclarePrograms();
    }
  }
}

void CommandFileEntries::DeclarePrograms() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service_) return;
  const uint64_t generation = ++declare_generation_;
  const std::vector<DeclaredProgram> declared = DeclaredProgramsOf(entries_);
  if (declared.empty()) {
    TellDeclared(*service_, {});
    return;
  }
  const base::FilePath folder = service_->config_folder();
  config::PlaceInputs inputs;
  inputs.os = ThisOs();
  inputs.config_folder = folder.AsUTF8Unsafe();
  inputs.home = CommandHomeFolder();
  if (const config::Value* merged = service_->merged(config::kPathsFileName)) inputs.paths = config::ResolvePaths(*merged, ThisOs()).paths;
  std::vector<config::ProgramEntry> programs;
  std::vector<ProgramAsked> asked;
  for (const DeclaredProgram& item : declared) {
    config::ProgramEntry entry;
    entry.kind = config::ScriptKindName(item.kind);
    entry.id = item.id;
    entry.file = item.file;
    entry.program = item.program;
    const config::ResolvedPlace place = config::ResolvePlace(item.program, inputs, config::PlaceUse::kProgram);
    if (place.ok) entry.resolved = place.path;
    else entry.skipped = place.message.empty() ? std::string("the place it names is not on this computer") : place.message;
    // The disk is asked about the resolved path, which is what a run starts: argv[0] as written may name a place that only this list of places knows.
    asked.push_back({entry.resolved, folder.AppendASCII(item.file)});
    programs.push_back(std::move(entry));
  }
  // The platform and the switch first, as the runner looks at them first: the disk is not looked at when they already say no.
  const std::string refusal = config::ProgramStartRefusal(ThisOs(), ScriptRunner::Get().allowed());
  if (!refusal.empty() || !base::ThreadPoolInstance::Get()) {
    for (config::ProgramEntry& entry : programs) {
      if (entry.skipped.empty()) entry.skipped = refusal;
    }
    TellDeclared(*service_, std::move(programs));
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT}, base::BindOnce(&LookAtPrograms, folder, std::move(asked)),
      base::BindOnce(
          [](base::WeakPtr<CommandFileEntries> self, uint64_t generation, std::vector<config::ProgramEntry> programs, std::vector<std::string> skipped) {
            if (!self) return;
            for (size_t i = 0; i < programs.size() && i < skipped.size(); ++i) {
              if (programs[i].skipped.empty()) programs[i].skipped = skipped[i];
            }
            self->Declared(generation, std::move(programs));
          },
          weak_.GetWeakPtr(), generation, std::move(programs)));
}

void CommandFileEntries::Declared(uint64_t generation, std::vector<config::ProgramEntry> programs) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (generation != declare_generation_ || !service_) return;  // a newer list is on its way, or the service has gone
  TellDeclared(*service_, std::move(programs));
}

bool CommandFileEntries::Apply(const config::CommandsResolved& resolved) {
  const bool changed = resolved.entries != entries_ || resolved.warnings != warnings_ || resolved.more_warnings != more_warnings_;
  if (changed) logged_.clear();  // a changed file may make an entry that did nothing work, or fail differently: say so again
  entries_ = resolved.entries;
  warnings_ = resolved.warnings;
  more_warnings_ = resolved.more_warnings;
  return changed;
}

}  // namespace crescent
