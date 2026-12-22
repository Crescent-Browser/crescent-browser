// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/pages_service.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/task/thread_pool.h"

namespace crescent {

namespace {

// How often an open page is looked at: whether a script is due, and whether "Run my programs" changed.
constexpr base::TimeDelta kTick = base::Seconds(5);

// What a mod may send for one section, looked at before anything is made of it.
constexpr int kMaxModDataDepth = 6;
constexpr size_t kMaxModDataValues = 4000;

std::string RanKey(const std::string& key, const config::PageSection& section) { return key + "/" + section.run; }

// Counts `value` and what is in it against the limits; false as soon as one is passed.
bool Fits(const base::Value& value, int depth, size_t* values, size_t* bytes) {
  if (++*values > kMaxModDataValues) return false;
  if (value.is_string()) *bytes += value.GetString().size();
  if (value.is_blob()) return false;
  if (*bytes > config::kMaxSectionDataBytes) return false;
  if (!value.is_dict() && !value.is_list()) return true;
  if (depth >= kMaxModDataDepth) return false;
  if (value.is_list()) {
    for (const base::Value& child : value.GetList()) {
      if (!Fits(child, depth + 1, values, bytes)) return false;
    }
    return true;
  }
  for (const auto [name, child] : value.GetDict()) {
    *bytes += name.size();
    if (!Fits(child, depth + 1, values, bytes)) return false;
  }
  return true;
}

bool IsSmallEnough(const base::DictValue& data) {
  size_t values = 0;
  size_t bytes = 0;
  for (const auto [name, child] : data) {
    bytes += name.size();
    if (bytes > config::kMaxSectionDataBytes || !Fits(child, 1, &values, &bytes)) return false;
  }
  return true;
}

std::string Key(std::string_view page, std::string_view section) { return std::string(page) + "/" + std::string(section); }

}  // namespace

PagesService::Runtime::Runtime() = default;
PagesService::Runtime::~Runtime() = default;

PagesService::PagesService(std::unique_ptr<PagesHost> host)
    : host_(std::move(host)),
      files_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN})),
      snapshot_(base::MakeRefCounted<base::RefCountedData<PagesSnapshot>>()) {}

PagesService::~PagesService() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  for (const auto& [key, runtime] : runtimes_) {
    if (runtime->running) host_->CancelScript(runtime->run);
  }
}

void PagesService::Reload() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (reading_) {
    read_again_ = true;
    return;
  }
  reading_ = true;
  // Before the first read there is nothing to keep.
  files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadPages, host_->ConfigFolder(), loaded_ ? snapshot_ : nullptr),
                                     base::BindOnce(&PagesService::Read, weak_.GetWeakPtr()));
}

void PagesService::Read(SharedPagesSnapshot snapshot) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  reading_ = false;
  const bool differs = !loaded_ || snapshot != snapshot_;  // the reader gives the same one back when nothing differs
  snapshot_ = std::move(snapshot);
  loaded_ = true;
  // A section that changed or went takes what was held for it, and its run.
  std::vector<std::string> gone;
  for (const auto& [key, runtime] : runtimes_) {
    const LoadedPage* page = snapshot_->data.Find(std::string_view(key).substr(0, key.find('/')));
    const config::PageSection* section = page ? page->file.Find(runtime->definition.id) : nullptr;
    if (!section || !(*section == runtime->definition)) gone.push_back(key);
  }
  for (const std::string& key : gone) Drop(key);
  for (const LoadedPage& page : snapshot_->data.pages) {
    if (Unread(page)) StopRuns(page.id);
  }
  if (read_again_) {
    read_again_ = false;
    Reload();
  }
  std::vector<base::OnceClosure> waiting = std::exchange(waiting_, {});
  for (base::OnceClosure& done : waiting) std::move(done).Run();
  Tick();
  if (differs) Changed();
}

bool PagesService::Unread(const LoadedPage& page) const { return !page.problem.empty() || !snapshot_->data.folder_error.empty(); }

void PagesService::WhenLoaded(base::OnceClosure done) {
  if (loaded_) {
    std::move(done).Run();
    return;
  }
  waiting_.push_back(std::move(done));
}

base::CallbackListSubscription PagesService::Subscribe(base::RepeatingClosure changed) { return changed_.Add(std::move(changed)); }

base::CallbackListSubscription PagesService::OnPageShown(PageShownCallback callback) { return shown_.Add(std::move(callback)); }

void PagesService::Changed() { changed_.Notify(); }

void PagesService::AddViewer(const std::string& page) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  leaving_.erase(page);
  ++viewers_[page];
  if (!timer_.IsRunning()) timer_.Start(FROM_HERE, kTick, this, &PagesService::Tick);
  Tick();
}

void PagesService::HideViewer(const std::string& page) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = viewers_.find(page);
  if (found == viewers_.end()) return;
  if (--found->second > 0) return;
  viewers_.erase(found);
  if (viewers_.empty()) timer_.Stop();
  // The timer is the service's own, so it goes with the service.
  leaving_[page].Start(FROM_HERE, kHiddenPageGrace, base::BindOnce(&PagesService::StopRuns, base::Unretained(this), page));
}

void PagesService::StopIfUnshown(const std::string& page) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (viewers_.contains(page)) return;
  leaving_.erase(page);
  StopRuns(page);
}

void PagesService::StopRuns(const std::string& page) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::string prefix = page + "/";
  std::vector<uint64_t> runs;
  for (const auto& [key, runtime] : runtimes_) {
    if (!key.starts_with(prefix) || !runtime->running) continue;
    runs.push_back(runtime->run);
    runtime->running = false;
    runtime->run = 0;
    runtime->token = ++last_token_;  // its answer is not taken
  }
  for (const uint64_t run : runs) host_->CancelScript(run);
}

PagesService::Runtime& PagesService::RuntimeFor(const std::string& page, const config::PageSection& section) {
  std::unique_ptr<Runtime>& runtime = runtimes_[Key(page, section.id)];
  if (!runtime) {
    runtime = std::make_unique<Runtime>();
    runtime->definition = section;
    runtime->token = ++last_token_;
  }
  return *runtime;
}

void PagesService::Drop(const std::string& key) {
  const auto found = runtimes_.find(key);
  if (found == runtimes_.end()) return;
  const bool running = found->second->running;
  const uint64_t run = found->second->run;
  runtimes_.erase(found);
  if (running) host_->CancelScript(run);
}

void PagesService::Tick() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!loaded_) return;
  const std::string refusal = host_->ProgramsRefusal();
  const base::TimeTicks now = base::TimeTicks::Now();
  bool changed = false;
  for (const auto& [name, count] : viewers_) {
    const LoadedPage* page = snapshot_->data.Find(name);
    if (!page || Unread(*page)) continue;
    for (const config::PageSection& section : page->file.sections) {
      if (section.kind != config::SectionKind::kScript) continue;
      Runtime& runtime = RuntimeFor(name, section);
      if (runtime.state.waiting != refusal) {
        runtime.state.waiting = refusal;
        changed = true;
      }
      if (!refusal.empty() || runtime.running) continue;
      const std::string key = Key(name, section.id);
      const auto last = ran_.find(RanKey(key, section));
      if (last != ran_.end() && now - last->second < base::Seconds(section.every_seconds)) continue;
      ScriptRequest request;
      request.kind = ScriptKind::kPage;
      request.id = key;
      request.declared_in = host_->ConfigFolder().AppendASCII(config::kPagesFolderName).AppendASCII(name).AppendASCII(config::kPageFileName);
      request.argv = {"scripts/" + section.run};
      ran_[RanKey(key, section)] = now;
      runtime.running = true;
      runtime.run = host_->RunScript(std::move(request), base::BindOnce(&PagesService::Ran, weak_.GetWeakPtr(), key, runtime.token));
    }
  }
  if (changed) Changed();
}

void PagesService::Ran(const std::string& key, uint64_t token, ScriptResult result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = runtimes_.find(key);
  if (found == runtimes_.end() || found->second->token != token) return;
  Runtime& runtime = *found->second;
  runtime.running = false;
  runtime.run = 0;
  SectionState& state = runtime.state;
  if (!result.skipped.empty()) {
    state.error = "scripts/" + runtime.definition.run + " did not run: " + result.skipped;
  } else if (!result.ok()) {
    state.error = "scripts/" + runtime.definition.run + " " + result.FailureText(ScriptKind::kPage);
  } else if (config::SectionData data = config::ReadSectionData(result.out); !data.ok) {
    state.error = "scripts/" + runtime.definition.run + ": " + data.problem;
  } else if (!config::LayoutFitsSection(config::SectionKind::kScript, data.layout)) {
    state.error = "scripts/" + runtime.definition.run + ": this section cannot show that layout";
  } else {
    state.data = std::move(data);
    state.error.clear();
  }
  Changed();
}

SectionState PagesService::StateOf(const std::string& page, const config::PageSection& section) const {
  const auto found = runtimes_.find(Key(page, section.id));
  SectionState state = found == runtimes_.end() ? SectionState() : found->second->state;
  if (section.kind == config::SectionKind::kScript) {
    state.waiting = host_->ProgramsRefusal();
    // Asked and stopped before it answered, and not due yet: said, not shown as loading.
    const bool running = found != runtimes_.end() && found->second->running;
    if (!running && !state.data.has_value() && state.error.empty() && ran_.contains(RanKey(Key(page, section.id), section))) {
      state.error = "scripts/" + section.run + " was run a short time ago; it runs again when its time has passed";
    }
  }
  if (section.kind == config::SectionKind::kMod) state.mod_on = mods_on_.contains(section.mod);
  return state;
}

base::DictValue PagesService::PageDict(const std::string& name) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!loaded_) return base::DictValue().Set("state", "loading").Set("title", "Loading");
  const LoadedPage* page = snapshot_->data.Find(name);
  if (!page) {
    std::string why = snapshot_->data.folder_error;
    if (why.empty()) why = config::IsPageId(name) ? "There is no page.toml in pages/" + name + "/ of your config folder." : std::string("That is not the name of a page.");
    return MissingPageView(name, why);
  }
  return PageView(*page, snapshot_->data.folder_error, [&](const config::PageSection& section) { return StateOf(name, section); });
}

scoped_refptr<base::RefCountedString> PagesService::HtmlFor(std::string_view page_id, std::string_view section_id) const {
  const LoadedPage* page = snapshot_->data.Find(page_id);
  const config::PageSection* section = page ? page->file.Find(section_id) : nullptr;
  if (!section || section->kind != config::SectionKind::kHtml) return nullptr;
  const auto html = page->html.find(section->file);
  return html == page->html.end() ? nullptr : html->second.bytes;
}

void PagesService::SetModsOn(std::set<std::string> mods) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (mods == mods_on_) return;
  mods_on_ = std::move(mods);
  DropModSections(mods_on_);
  Changed();
}

void PagesService::ForgetMod(const std::string& mod_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (mods_on_.erase(mod_id) == 0) return;
  DropModSections(mods_on_);
  Changed();
}

void PagesService::DropModSections(const std::set<std::string>& kept) {
  std::vector<std::string> gone;
  for (const auto& [key, runtime] : runtimes_) {
    if (runtime->definition.kind == config::SectionKind::kMod && !kept.contains(runtime->definition.mod)) gone.push_back(key);
  }
  for (const std::string& key : gone) Drop(key);
}

base::ListValue PagesService::ModPages(const std::string& mod_id) const {
  base::ListValue pages;
  for (const LoadedPage& page : snapshot_->data.pages) {
    base::ListValue sections;
    for (const config::PageSection& section : page.file.sections) {
      if (section.kind == config::SectionKind::kMod && section.mod == mod_id) sections.Append(base::DictValue().Set("id", section.id));
    }
    if (!sections.empty()) pages.Append(base::DictValue().Set("name", page.id).Set("title", page.file.title).Set("sections", std::move(sections)));
  }
  return pages;
}

std::string PagesService::SetModSection(const std::string& mod_id, const std::string& page_id, const std::string& section_id, const base::DictValue& data) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!loaded_) return "BUSY: your pages are still being read";
  const LoadedPage* page = snapshot_->data.Find(page_id);
  const config::PageSection* section = page ? page->file.Find(section_id) : nullptr;
  // One answer for no such page, no such section and another mod's section: a mod learns nothing of the pages that do not name it.
  if (!section || section->kind != config::SectionKind::kMod || section->mod != mod_id) return "NOT_AVAILABLE: this mod has no section of that name on that page";
  if (!IsSmallEnough(data)) return "BAD_ARGUMENTS: the data is larger than a section takes";
  const std::optional<std::string> json = base::WriteJson(data);
  if (!json.has_value()) return "BAD_ARGUMENTS: the data is not JSON";
  config::SectionData read = config::ReadSectionData(*json);
  if (!read.ok) return "BAD_ARGUMENTS: " + read.problem;
  Runtime& runtime = RuntimeFor(page_id, *section);
  runtime.state.data = std::move(read);
  // Not put off by the next one: what arrives before it fires goes with it.
  if (!mod_news_.IsRunning()) mod_news_.Start(FROM_HERE, kModNewsDelay, base::BindOnce(&PagesService::Changed, base::Unretained(this)));
  return std::string();
}

void PagesService::Shown(const std::string& page_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const LoadedPage* page = snapshot_->data.Find(page_id);
  if (!page) return;
  std::set<std::string> mods;
  for (const config::PageSection& section : page->file.sections) {
    if (section.kind == config::SectionKind::kMod && mods_on_.contains(section.mod)) mods.insert(section.mod);
  }
  if (!mods.empty()) shown_.Notify(page_id, mods);
}

}  // namespace crescent
