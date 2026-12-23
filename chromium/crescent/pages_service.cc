// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/pages_service.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/task/thread_pool.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "url/gurl.h"
#include "third_party/icu/source/common/unicode/stringpiece.h"
#include "third_party/icu/source/common/unicode/unistr.h"
#include "third_party/icu/source/i18n/unicode/gregocal.h"
#include "third_party/icu/source/i18n/unicode/timezone.h"
#include <native/core/config/history_match.h>
#include <native/core/config/pages_calendar.h>
#include <native/core/config/pages_feed.h>

namespace crescent {

namespace {

// How often an open page is looked at: whether a script is due, and whether "Run my programs" changed.
constexpr base::TimeDelta kTick = base::Seconds(5);

// What a mod may send for one section, looked at before anything is made of it.
constexpr int kMaxModDataDepth = 6;
constexpr size_t kMaxModDataValues = 4000;

std::string RanKey(const std::string& key, const config::PageSection& section) { return key + "/" + ScriptOf(section); }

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

bool IsFetched(const config::PageSection& section) {
  return !FetchSource(section).empty();
}

// What the fetcher is asked for.
std::string AddressOf(const config::PageSection& section) { return section.ics_secret.empty() ? section.address : PagesFetch::SecretAddress(section.ics_secret); }

// The instant at which the wall clock of a zone reads `time`: the zone by its IANA name or, as Outlook writes it, its Windows name; empty is the computer's own.
std::optional<int64_t> ZoneInstant(std::string_view name, const config::CivilTime& time) {
  std::unique_ptr<icu::TimeZone> zone;
  if (name.empty()) {
    zone.reset(icu::TimeZone::createDefault());
  } else {
    const icu::UnicodeString id = icu::UnicodeString::fromUTF8(icu::StringPiece(name.data(), static_cast<int32_t>(name.size())));
    zone.reset(icu::TimeZone::createTimeZone(id));
    if (*zone == icu::TimeZone::getUnknown()) {
      UErrorCode status = U_ZERO_ERROR;
      icu::UnicodeString iana;
      icu::TimeZone::getIDForWindowsID(id, nullptr, iana, status);
      if (U_FAILURE(status) || iana.isEmpty()) return std::nullopt;
      zone.reset(icu::TimeZone::createTimeZone(iana));
      if (*zone == icu::TimeZone::getUnknown()) return std::nullopt;
    }
  }
  UErrorCode status = U_ZERO_ERROR;
  icu::GregorianCalendar calendar(*zone, status);
  if (U_FAILURE(status)) return std::nullopt;
  calendar.clear();
  calendar.set(static_cast<int32_t>(time.date.year), time.date.month - 1, time.date.day, time.hour, time.minute, time.second);
  const UDate milliseconds = calendar.getTime(status);
  if (U_FAILURE(status)) return std::nullopt;
  return static_cast<int64_t>(milliseconds / 1000);
}

std::string DayText(int64_t days) {
  const config::CivilDate date = config::CivilFromDays(days);
  const auto two = [](int number) { return (number < 10 ? "0" : "") + std::to_string(number); };
  return std::to_string(date.year) + "-" + two(date.month) + "-" + two(date.day);
}

ParsedSection ParseFeed(const config::PageSection& section, const PageAnswer& answer, int64_t now) {
  ParsedSection parsed;
  // An `unwatched` section looks for its entries among all the newest: it shows `show` of those not in the history.
  const int64_t limit = section.kind == config::SectionKind::kUnwatched ? config::kMaxFeedShow : section.show;
  const config::Feed feed = config::ReadFeed(answer.body->as_string(), answer.address, static_cast<size_t>(limit), now);
  if (feed.web_page) {
    parsed.discovered = config::FindFeedLink(answer.body->as_string(), answer.address);
    if (parsed.discovered.empty()) parsed.error = "it is a web page that names no feed. Give the feed's own address";
    return parsed;
  }
  if (!feed.ok) {
    parsed.error = "what it sent " + feed.problem;
    return parsed;
  }
  FetchedList list;
  list.loaded = now;
  for (const config::FeedEntry& entry : feed.entries) {
    FetchedItem item;
    item.title = entry.title;
    item.url = entry.url;
    item.when = entry.published;
    list.items.push_back(std::move(item));
  }
  parsed.list = std::move(list);
  return parsed;
}

ParsedSection ParseCalendar(const config::PageSection& section, const PageAnswer& answer, int64_t now, config::CivilDate today) {
  ParsedSection parsed;
  const config::Calendar calendar = config::ReadCalendar(answer.body->as_string(), today, static_cast<int>(section.days), &ZoneInstant, answer.secret_addresses);
  if (!calendar.ok) {
    parsed.error = "what it sent " + calendar.problem;
    return parsed;
  }
  FetchedList list;
  list.loaded = now;
  for (const config::CalendarEvent& event : calendar.events) {
    FetchedItem item;
    item.title = event.title;
    item.detail = event.place;
    if (event.all_day) {
      const int64_t first = config::DaysFromCivil(event.first_day.year, event.first_day.month, event.first_day.day);
      const int64_t end = config::DaysFromCivil(event.end_day.year, event.end_day.month, event.end_day.day);
      item.day = DayText(first);
      if (end - first > 1) item.last_day = DayText(end - 1);
    } else {
      item.when = event.start;
      item.end = event.end;
    }
    list.items.push_back(std::move(item));
  }
  std::vector<std::string> notes;
  if (calendar.more != 0) notes.push_back(std::to_string(calendar.more) + " more not shown");
  if (calendar.not_read != 0) notes.push_back(std::to_string(calendar.not_read) + " not shown: how they repeat, or their time zone, is not read");
  if (!calendar.problem.empty()) notes.push_back(calendar.problem);
  for (const std::string& note : notes) list.note += (list.note.empty() ? "" : "; ") + note;
  parsed.list = std::move(list);
  return parsed;
}

// On a sequence of its own: it reads up to 2 MiB.
ParsedSection ParseAnswer(config::PageSection section, PageAnswer answer, int64_t now, config::CivilDate today) {
  return section.kind == config::SectionKind::kCalendar ? ParseCalendar(section, answer, now, today) : ParseFeed(section, answer, now);
}

}  // namespace

// What the worker sequence is given of one section, and what it gives back.
struct ComparedSection {
  ComparedSection();
  ComparedSection(const ComparedSection&);
  ComparedSection& operator=(const ComparedSection&);
  ComparedSection(ComparedSection&&);
  ComparedSection& operator=(ComparedSection&&);
  ~ComparedSection();
  std::string key;
  uint64_t comparison = 0;
  int64_t show = 0;
  std::vector<FetchedItem> items;  // the feed's in, the unopened out
  size_t elsewhere = 0;
};
ComparedSection::ComparedSection() = default;
ComparedSection::ComparedSection(const ComparedSection&) = default;
ComparedSection& ComparedSection::operator=(const ComparedSection&) = default;
ComparedSection::ComparedSection(ComparedSection&&) = default;
ComparedSection& ComparedSection::operator=(ComparedSection&&) = default;
ComparedSection::~ComparedSection() = default;

namespace {

// On a worker sequence: up to 20000 addresses of each site are made into keys.
std::vector<ComparedSection> CompareHistory(std::vector<std::string> sites, std::vector<HistoryVisit> visits, std::vector<ComparedSection> sections) {
  std::set<std::string> seen;
  for (const HistoryVisit& visit : visits) {
    if (std::optional<std::string> watched = config::WatchKey(visit.url)) seen.insert(std::move(*watched));
  }
  for (ComparedSection& section : sections) {
    std::vector<FetchedItem> unopened;
    for (FetchedItem& item : section.items) {
      if (static_cast<int64_t>(unopened.size()) >= section.show) break;
      // As history writes it. An entry with no address cannot have been opened.
      const GURL address(item.url);
      const std::string url = address.is_valid() ? address.spec() : std::string();
      const bool looked_up = config::IsOnHistorySites(url, sites);
      const std::optional<std::string> watched = config::WatchKey(url);
      if (looked_up && watched && seen.contains(*watched)) continue;
      if (!url.empty() && !looked_up) ++section.elsewhere;
      unopened.push_back(std::move(item));
    }
    section.items = std::move(unopened);
  }
  return sections;
}

}  // namespace

PagesService::HistoryQuery::HistoryQuery() = default;
PagesService::HistoryQuery::~HistoryQuery() = default;
PagesService::Runtime::Runtime() = default;
PagesService::Runtime::~Runtime() = default;

PagesService::PagesService(std::unique_ptr<PagesHost> host)
    : host_(std::move(host)),
      files_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN})),
      snapshot_(base::MakeRefCounted<base::RefCountedData<PagesSnapshot>>()) {
  host_->WatchAllowed(base::BindRepeating(&PagesService::ConsentChanged, weak_.GetWeakPtr()));
  host_->WatchSecrets(base::BindRepeating(&PagesService::SecretChanged, weak_.GetWeakPtr()));
  if (HistorySource* history = host_->History()) deletions_ = history->OnDeleted(base::BindRepeating(&PagesService::HistoryDeleted, weak_.GetWeakPtr()));
}

PagesService::~PagesService() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  for (const auto& [key, runtime] : runtimes_) {
    if (runtime->running && runtime->run != 0) host_->CancelScript(runtime->run);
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
  PruneAgreements();
  CancelUnwanted();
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
  // A page that comes into view again shows what was opened since.
  CompareShown(page);
}

void PagesService::HideViewer(const std::string& page) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = viewers_.find(page);
  if (found == viewers_.end()) return;
  if (--found->second > 0) return;
  viewers_.erase(found);
  if (viewers_.empty()) timer_.Stop();
  CancelUnwanted();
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
  std::vector<uint64_t> asks;
  for (const auto& [key, runtime] : runtimes_) {
    if (!key.starts_with(prefix) || !runtime->running) continue;
    if (runtime->run != 0) runs.push_back(runtime->run);
    if (runtime->ask != 0) asks.push_back(runtime->ask);
    if (IsFetched(runtime->definition)) {
      Unloaded(*runtime);  // queued, on the way or being read: none of it is taken
    } else {
      runtime->running = false;
      runtime->run = 0;
    }
    runtime->token = ++last_token_;  // its answer is not taken
  }
  for (const uint64_t run : runs) host_->CancelScript(run);
  for (const uint64_t ask : asks) fetch_->Cancel(ask);
}

void PagesService::Unloaded(Runtime& runtime) {
  runtime.running = false;
  runtime.ask = 0;
  runtime.discovered.clear();
  // Not at once: a tab switched back and forth must not ask a site over and over.
  runtime.ran = runtime.ran - base::Seconds(runtime.definition.refresh_seconds) + kPagesFetchAgain;
}

bool PagesService::Consented(const std::string& page, const Runtime& runtime) const {
  const std::set<std::string> allowed = host_->AllowedHosts(page);
  if (!allowed.contains(FetchSource(runtime.definition))) return false;
  if (runtime.discovered.empty()) return true;
  const std::optional<std::string> host = config::PageFetchHost(runtime.discovered);
  return host && allowed.contains(*host);
}

// static
bool PagesService::Wanted(base::WeakPtr<PagesService> service, const std::string& key, uint64_t token) {
  if (!service) return false;
  const auto found = service->runtimes_.find(key);
  if (found == service->runtimes_.end() || found->second->token != token) return false;
  const std::string page = key.substr(0, key.find('/'));
  const auto leaving = service->leaving_.find(page);
  if (!service->viewers_.contains(page) && (leaving == service->leaving_.end() || !leaving->second.IsRunning())) return false;
  const LoadedPage* loaded = service->snapshot_->data.Find(page);
  return loaded && !service->Unread(*loaded) && service->Consented(page, *found->second);
}

void PagesService::ConsentChanged() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::vector<std::string> gone;
  for (const auto& [key, runtime] : runtimes_) {
    if (IsFetched(runtime->definition) && !Consented(key.substr(0, key.find('/')), *runtime)) gone.push_back(key);
  }
  for (const std::string& key : gone) {
    const Runtime& runtime = *runtimes_.at(key);
    const std::string address = AddressOf(runtime.definition);
    const std::string discovered = runtime.discovered;
    Drop(key);
    // Nothing of it is kept, also an answer that came and was not yet let go of.
    if (fetch_) {
      fetch_->DropKept(address);
      fetch_->DropKept(discovered);
    }
  }
  Changed();
}

void PagesService::SecretChanged(const std::string& name) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::vector<std::string> gone;
  for (const auto& [key, runtime] : runtimes_) {
    const config::PageSection& section = runtime->definition;
    if (!section.ics_secret.empty() && (name.empty() || section.ics_secret == name)) {
      gone.push_back(key);
      if (fetch_) fetch_->DropKept(AddressOf(section));
    } else if (!section.secrets.empty() && (name.empty() || std::ranges::contains(section.secrets, name))) {
      ran_.erase(RanKey(key, section));  // its script is due: what it last showed stays until it answers
    }
  }
  for (const std::string& key : gone) Drop(key);
  Tick();
  Changed();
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
  const uint64_t ask = found->second->ask;
  runtimes_.erase(found);
  CancelUnwanted();
  if (running && run != 0) host_->CancelScript(run);
  if (ask != 0) fetch_->Cancel(ask);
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
    const std::set<std::string> allowed = FetchHosts(page->file).empty() ? std::set<std::string>() : host_->AllowedHosts(name);
    for (const config::PageSection& section : page->file.sections) {
      if (IsFetched(section)) {
        const std::string key = Key(name, section.id);
        if (!allowed.contains(FetchSource(section))) {
          // Taken back, perhaps in another Profile's page: nothing of it is kept.
          if (runtimes_.contains(key)) {
            Drop(key);
            changed = true;
          }
          continue;
        }
        Runtime& runtime = RuntimeFor(name, section);
        // Loaded, and nothing worked out of it yet: after the agreement, or after history was deleted.
        if (section.kind == config::SectionKind::kUnwatched && !runtime.state.unopened.has_value() && runtime.comparison == 0) Compare(key, runtime);
        if (runtime.running || (!runtime.ran.is_null() && now - runtime.ran < base::Seconds(section.refresh_seconds))) continue;
        runtime.ran = now;
        Load(key, runtime);
        continue;
      }
      if (ScriptOf(section).empty()) continue;
      Runtime& runtime = RuntimeFor(name, section);
      if (runtime.state.waiting != refusal) {
        runtime.state.waiting = refusal;
        changed = true;
      }
      if (!refusal.empty() || runtime.running) continue;
      const std::string key = Key(name, section.id);
      const int64_t every = section.kind == config::SectionKind::kScript ? section.every_seconds : section.refresh_seconds;
      const auto last = ran_.find(RanKey(key, section));
      if (last != ran_.end() && now - last->second < base::Seconds(every)) continue;
      ran_[RanKey(key, section)] = now;
      RunSection(name, section, runtime);
    }
  }
  if (changed) Changed();
}

void PagesService::RunSection(const std::string& page, const config::PageSection& section, Runtime& runtime) {
  ScriptRequest request;
  request.kind = ScriptKind::kPage;
  request.id = Key(page, section.id);
  request.declared_in = host_->ConfigFolder().AppendASCII(config::kPagesFolderName).AppendASCII(page).AppendASCII(config::kPageFileName);
  request.argv = {"scripts/" + ScriptOf(section)};
  request.secrets = section.secrets;
  runtime.running = true;
  const std::string key = request.id;
  runtime.run = host_->RunScript(std::move(request), base::BindOnce(&PagesService::Ran, weak_.GetWeakPtr(), key, runtime.token));
}

void PagesService::Load(const std::string& key, Runtime& runtime) {
  if (!fetch_) {
    scoped_refptr<network::SharedURLLoaderFactory> factory = host_->LoaderFactory();
    if (!factory) return;
    fetch_ = std::make_unique<PagesFetch>(std::move(factory), host_->Secrets());
  }
  runtime.running = true;
  const std::string address = runtime.discovered.empty() ? AddressOf(runtime.definition) : runtime.discovered;
  runtime.ask = fetch_->Fetch(address, base::BindRepeating(&PagesService::Wanted, weak_.GetWeakPtr(), key, runtime.token),
                              base::BindOnce(&PagesService::Loaded, weak_.GetWeakPtr(), key, runtime.token));
}

void PagesService::Loaded(const std::string& key, uint64_t token, PageAnswer answer) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = runtimes_.find(key);
  if (found == runtimes_.end() || found->second->token != token) return;
  Runtime& runtime = *found->second;
  runtime.ask = 0;
  if (answer.refused) {
    Unloaded(runtime);
    return;
  }
  if (!Consented(key.substr(0, key.find('/')), runtime)) {
    Drop(key);
    Changed();
    return;
  }
  if (!answer.ok) {
    runtime.running = false;
    runtime.discovered.clear();  // the next try reads the section's own address again
    runtime.state.error = answer.problem;
    Changed();
    return;
  }
  const size_t bytes = answer.body->as_string().size();
  if (parsing_bytes_ + bytes > kMaxParsingBytes) {
    // Enough is waiting to be read: this one is asked again at the next look, from what the fetcher kept.
    runtime.running = false;
    runtime.discovered.clear();
    runtime.ran = base::TimeTicks();
    return;
  }
  parsing_bytes_ += bytes;
  base::Time::Exploded exploded;
  base::Time::Now().LocalExplode(&exploded);
  const config::CivilDate today = {exploded.year, exploded.month, exploded.day_of_month};
  files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ParseAnswer, runtime.definition, std::move(answer), static_cast<int64_t>(base::Time::Now().InSecondsFSinceUnixEpoch()), today),
                                     base::BindOnce(&PagesService::Parsed, weak_.GetWeakPtr(), key, token, bytes));
}

void PagesService::Parsed(const std::string& key, uint64_t token, size_t bytes, ParsedSection parsed) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  parsing_bytes_ -= bytes;  // whether or not the answer is still wanted
  const auto found = runtimes_.find(key);
  if (found == runtimes_.end() || found->second->token != token) return;
  Runtime& runtime = *found->second;
  runtime.running = false;
  const std::string page = key.substr(0, key.find('/'));
  if (!Consented(page, runtime)) {
    Drop(key);
    Changed();
    return;
  }
  if (!parsed.discovered.empty()) {
    // Followed once, and only to a host the person agreed to. Of another, nothing is kept and nothing is asked.
    const std::optional<std::string> host = config::PageFetchHost(parsed.discovered);
    if (runtime.discovered.empty() && host && host_->AllowedHosts(page).contains(*host)) {
      runtime.discovered = parsed.discovered;
      Load(key, runtime);
      return;
    }
    if (!runtime.discovered.empty()) {
      parsed.error = "it is a web page, not a feed. Give the feed's own address";
    } else if (host) {
      parsed.error = "it is a web page whose feed is on " + *host + ", which you have not allowed. To load it, put that feed's own address in page.toml";
    } else {
      parsed.error = "it is a web page whose feed is at an address that is not fetched";
    }
    runtime.discovered.clear();
  }
  if (parsed.list.has_value()) {
    runtime.state.fetched = std::move(parsed.list);
    runtime.state.error.clear();
    if (runtime.definition.kind == config::SectionKind::kUnwatched) Compare(key, runtime);
  } else {
    runtime.state.error = parsed.error;
  }
  Changed();
}

bool PagesService::Allow(const std::string& page_id, const std::set<std::string>& hosts) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const LoadedPage* page = snapshot_->data.Find(page_id);
  if (!page || hosts.empty() || FetchHosts(page->file) != hosts) return false;
  host_->SetAllowedHosts(page_id, hosts);
  Tick();
  return true;
}

void PagesService::Revoke(const std::string& page_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  host_->SetAllowedHosts(page_id, {});  // every Profile's service hears of it (ConsentChanged)
}

bool PagesService::HistoryStands(const std::string& page_id) const {
  const LoadedPage* page = snapshot_->data.Find(page_id);
  return page && !Unread(*page) && config::HistoryAgreementStands(host_->AllowedHistory(page_id), config::UnwatchedHistoryHosts(page->file));
}

void PagesService::PruneAgreements() {
  const PagesSnapshot& pages = snapshot_->data;
  // Only a listing that succeeded says that a page is gone.
  const auto removed = [&pages](const std::string& id) { return pages.listed && !std::ranges::contains(pages.names, id); };
  for (const std::string& page_id : host_->AllowedPages()) {
    if (removed(page_id)) host_->SetAllowedHosts(page_id, {});
  }
  for (const std::string& page_id : host_->AllowedHistoryPages()) {
    const LoadedPage* page = pages.Find(page_id);
    if (removed(page_id) || (page && !Unread(*page) && !config::HistoryAgreementStands(host_->AllowedHistory(page_id), config::UnwatchedHistoryHosts(page->file)))) {
      host_->SetAllowedHistory(page_id, {});
    }
  }
}

bool PagesService::AllowHistory(const std::string& page_id, const std::vector<std::string>& hosts) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const LoadedPage* page = snapshot_->data.Find(page_id);
  if (!page || Unread(*page) || hosts.empty() || config::UnwatchedHistoryHosts(page->file) != hosts) return false;
  host_->SetAllowedHistory(page_id, hosts);
  CompareShown(page_id);
  Changed();
  return true;
}

void PagesService::RevokeHistory(const std::string& page_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  host_->SetAllowedHistory(page_id, {});
  const std::string prefix = page_id + "/";
  for (auto& [key, runtime] : runtimes_) {
    if (key.starts_with(prefix)) DropComparison(*runtime);
  }
  CancelUnwanted();
  Changed();
}

void PagesService::DropComparison(Runtime& runtime) {
  runtime.comparison = 0;
  runtime.state.unopened.reset();
  runtime.state.elsewhere = 0;
}

void PagesService::HistoryDeleted() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // What was worked out from what is gone now goes first, shown or not.
  for (auto& [key, runtime] : runtimes_) DropComparison(*runtime);
  queries_.clear();
  CompareShown(std::string());
  Changed();
}

void PagesService::CompareShown(const std::string& page_id) {
  for (const auto& [key, runtime] : runtimes_) {
    const std::string page = key.substr(0, key.find('/'));
    if ((!page_id.empty() && page != page_id) || !viewers_.contains(page)) continue;
    Compare(key, *runtime);
  }
}

bool PagesService::HistoryWanted(const std::string& page) const { return viewers_.contains(page) && HistoryStands(page); }

void PagesService::Compare(const std::string& key, Runtime& runtime) {
  if (runtime.definition.kind != config::SectionKind::kUnwatched || !runtime.state.fetched.has_value()) return;
  if (!host_->History() || !HistoryWanted(key.substr(0, key.find('/')))) return;
  runtime.comparison = ++last_token_;
  const std::vector<std::string> sites = config::HistorySitesFor(runtime.definition.host);
  std::unique_ptr<HistoryQuery>& query = queries_[sites];
  if (query) {
    query->waiting.insert(key);
    return;
  }
  query = std::make_unique<HistoryQuery>();
  query->id = ++last_token_;
  query->left = sites;
  query->waiting.insert(key);
  AskHistory(sites);
}

void PagesService::CancelUnwanted() {
  for (auto query = queries_.begin(); query != queries_.end();) {
    std::erase_if(query->second->waiting, [this](const std::string& key) {
      const auto found = runtimes_.find(key);
      if (found == runtimes_.end() || found->second->comparison == 0) return true;
      if (HistoryWanted(key.substr(0, key.find('/')))) return false;
      found->second->comparison = 0;
      return true;
    });
    // The tracker goes with the query, and with it what is queued in the history.
    query = query->second->waiting.empty() ? queries_.erase(query) : std::next(query);
  }
}

void PagesService::AskHistory(const std::vector<std::string>& sites) {
  CancelUnwanted();
  const auto found = queries_.find(sites);
  if (found == queries_.end()) return;
  HistoryQuery& query = *found->second;
  if (!query.left.empty()) {
    const std::string site = query.left.back();
    query.left.pop_back();
    host_->History()->Query(site, base::Time(), config::kMaxUnwatchedHistory, &query.tracker,
                            base::BindOnce(&PagesService::Heard, weak_.GetWeakPtr(), found->first, query.id, site));
    return;
  }
  std::vector<ComparedSection> sections;
  for (const std::string& key : query.waiting) {
    const Runtime& runtime = *runtimes_.at(key);
    ComparedSection section;
    section.key = key;
    section.comparison = runtime.comparison;
    section.show = runtime.definition.show;
    section.items = runtime.state.fetched->items;
    sections.push_back(std::move(section));
  }
  files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&CompareHistory, found->first, std::move(query.visits), std::move(sections)),
                                     base::BindOnce(&PagesService::Compared, weak_.GetWeakPtr()));
  queries_.erase(found);
}

void PagesService::Heard(const std::vector<std::string>& sites, uint64_t query, const std::string& site, std::vector<HistoryVisit> visits) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = queries_.find(sites);
  if (found == queries_.end() || found->second->id != query) return;
  // The history answers for the names under a site too: of those, nothing is kept.
  for (HistoryVisit& visit : visits) {
    if (config::IsOnHistorySites(visit.url, {site})) found->second->visits.push_back(std::move(visit));
  }
  AskHistory(sites);
}

void PagesService::Compared(std::vector<ComparedSection> sections) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  bool changed = false;
  for (ComparedSection& section : sections) {
    const auto found = runtimes_.find(section.key);
    // Taken back, closed, deleted, loaded again or gone meanwhile.
    if (found == runtimes_.end() || found->second->comparison != section.comparison || !HistoryWanted(section.key.substr(0, section.key.find('/')))) continue;
    found->second->comparison = 0;
    found->second->state.unopened = std::move(section.items);
    found->second->state.elsewhere = section.elsewhere;
    changed = true;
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
  const std::string script = "scripts/" + ScriptOf(runtime.definition);
  if (!result.skipped.empty()) {
    state.error = script + " did not run: " + result.skipped;
  } else if (!result.ok()) {
    state.error = script + " " + result.FailureText(ScriptKind::kPage);
  } else if (config::SectionData data = config::ReadSectionData(result.out); !data.ok) {
    state.error = script + ": " + data.problem;
  } else if (!config::LayoutFitsSection(runtime.definition.kind, data.layout)) {
    state.error = script + ": this section cannot show that layout";
  } else {
    state.data = std::move(data);
    state.error.clear();
  }
  Changed();
}

SectionState PagesService::StateOf(const std::string& page, const config::PageSection& section) const {
  const auto found = runtimes_.find(Key(page, section.id));
  SectionState state = found == runtimes_.end() ? SectionState() : found->second->state;
  if (!ScriptOf(section).empty()) {
    state.waiting = host_->ProgramsRefusal();
    // Asked and stopped before it answered, and not due yet: said, not shown as loading.
    const bool running = found != runtimes_.end() && found->second->running;
    if (!running && !state.data.has_value() && state.error.empty() && ran_.contains(RanKey(Key(page, section.id), section))) {
      state.error = "scripts/" + ScriptOf(section) + " was run a short time ago; it runs again when its time has passed";
    }
  }
  if (const std::string mod = ModOf(section); !mod.empty()) state.mod_on = mods_on_.contains(mod);
  if (IsFetched(section)) state.allowed = host_->AllowedHosts(page).contains(FetchSource(section));
  if (section.kind == config::SectionKind::kUnwatched) {
    state.history_allowed = HistoryStands(page);
    if (!state.history_allowed) state.unopened.reset();
  }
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
  base::DictValue view = PageView(*page, snapshot_->data.folder_error, [&](const config::PageSection& section) { return StateOf(name, section); });
  if (const std::set<std::string> hosts = FetchHosts(page->file); !hosts.empty()) {
    const std::set<std::string> allowed = host_->AllowedHosts(name);
    base::ListValue list;
    for (const std::string& host : hosts) list.Append(host);
    view.Set("consent", base::DictValue().Set("hosts", std::move(list)).Set("allowed", std::ranges::includes(allowed, hosts)));
  }
  if (const std::vector<std::string> hosts = config::UnwatchedHistoryHosts(page->file); !hosts.empty()) {
    base::ListValue list;
    for (const std::string& host : hosts) list.Append(host);
    view.Set("history", base::DictValue().Set("hosts", std::move(list)).Set("allowed", HistoryStands(name)));
  }
  return view;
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
    if (const std::string mod = ModOf(runtime->definition); !mod.empty() && !kept.contains(mod)) gone.push_back(key);
  }
  for (const std::string& key : gone) Drop(key);
}

base::ListValue PagesService::ModPages(const std::string& mod_id) const {
  base::ListValue pages;
  for (const LoadedPage& page : snapshot_->data.pages) {
    base::ListValue sections;
    for (const config::PageSection& section : page.file.sections) {
      if (ModOf(section) == mod_id) sections.Append(base::DictValue().Set("id", section.id));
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
  if (!section || mod_id.empty() || ModOf(*section) != mod_id) return "NOT_AVAILABLE: this mod has no section of that name on that page";
  if (!IsSmallEnough(data)) return "BAD_ARGUMENTS: the data is larger than a section takes";
  const std::optional<std::string> json = base::WriteJson(data);
  if (!json.has_value()) return "BAD_ARGUMENTS: the data is not JSON";
  config::SectionData read = config::ReadSectionData(*json);
  if (!read.ok) return "BAD_ARGUMENTS: " + read.problem;
  if (!config::LayoutFitsSection(section->kind, read.layout)) return "BAD_ARGUMENTS: this section cannot show that layout";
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
    if (const std::string mod = ModOf(section); !mod.empty() && mods_on_.contains(mod)) mods.insert(mod);
  }
  if (!mods.empty()) shown_.Notify(page_id, mods);
}

}  // namespace crescent
