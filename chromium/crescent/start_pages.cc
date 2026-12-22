// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/start_pages.h"

#include <utility>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/task/thread_pool.h"
#include "build/build_config.h"
#include "crescent/start_page_urls.h"
#include "third_party/icu/source/i18n/unicode/basictz.h"
#include "third_party/icu/source/i18n/unicode/timezone.h"
#include "third_party/icu/source/i18n/unicode/tzrule.h"
#include "third_party/icu/source/i18n/unicode/tztrans.h"

#if !BUILDFLAG(IS_WIN)
#include <native/core/fs/fs.h>
#endif

namespace crescent {

namespace {

std::unique_ptr<icu::TimeZone> ZoneNamed(const std::string& name) {
  return std::unique_ptr<icu::TimeZone>(name.empty() ? icu::TimeZone::createDefault() : icu::TimeZone::createTimeZone(icu::UnicodeString::fromUTF8(name)));
}

}  // namespace

bool IcuKnowsZone(const std::string& name) {
  const std::unique_ptr<icu::TimeZone> zone = ZoneNamed(name);
  return *zone != icu::TimeZone::getUnknown();
}

config::ZoneRules IcuZoneRules(const std::string& name, int64_t now) {
  config::ZoneRules rules;
  const std::unique_ptr<icu::TimeZone> zone = ZoneNamed(name);
  UErrorCode status = U_ZERO_ERROR;
  int32_t raw = 0;
  int32_t dst = 0;
  zone->getOffset(static_cast<UDate>(now) * 1000.0, false, raw, dst, status);
  if (U_FAILURE(status)) return rules;
  rules.offset = (raw + dst) / 1000;
  // Every zone createDefault and createTimeZone make is a BasicTimeZone (there is no RTTI to ask with).
  const auto* basic = static_cast<const icu::BasicTimeZone*>(zone.get());
  const int64_t end = config::ScheduleHorizonEnd(now);
  UDate from = static_cast<UDate>(now) * 1000.0;
  icu::TimeZoneTransition next;
  while (rules.changes.size() < config::kMaxZoneChanges && basic->getNextTransition(from, false, next)) {
    const int64_t at = static_cast<int64_t>(next.getTime() / 1000.0);
    if (at > end || at <= now) break;
    rules.changes.push_back({at, (next.getTo()->getRawOffset() + next.getTo()->getDSTSavings()) / 1000});
    from = next.getTime();
  }
  return rules;
}

struct StartPages::File {
  enum class State { kRead, kMissing, kError } state = State::kError;
  std::string text;
  std::string error;
  config::PagesSchedule parsed;            // for kRead
  std::unique_ptr<icu::TimeZone> zone;     // the named zone of `parsed`
};

// static
std::unique_ptr<StartPages::File> StartPages::ReadFile(base::FilePath config_folder) {
  auto file = std::make_unique<File>();
  if (config_folder.empty()) {  // safe mode, or no folder could be chosen
    file->state = File::State::kMissing;
    return file;
  }
#if !BUILDFLAG(IS_WIN)
  // The rule of `config check`: the config folder may be a link, pages.toml may not, and a second name for it is not read either.
  fs::OpenResult opened = fs::OpenResult::kOk;
  int error = 0;
  const fs::Folder folder = fs::Folder::Open(config_folder.value(), &opened, &error, /*follow_link=*/true);
  if (opened != fs::OpenResult::kOk) {
    file->error = "the config folder cannot be read";  // an unmounted volume, say: the last good schedule stays
    return file;
  }
  fs::Ownership owner;
  switch (folder.ReadOwnFile(config::kPagesFileName, config::kMaxPagesFileBytes, &file->text, &error, &owner)) {
    case fs::ReadOutcome::kOk: file->state = File::State::kRead; break;
    case fs::ReadOutcome::kAbsent: file->state = File::State::kMissing; break;
    case fs::ReadOutcome::kTooLarge: file->error = "it is larger than 64 KiB"; break;
    case fs::ReadOutcome::kNotRegular: file->error = "it is not a file of its own (a link is not followed)"; break;
    case fs::ReadOutcome::kFailed: file->error = "it cannot be read"; break;
  }
#else
  // Pages are not read on Windows yet, so no page is named there; a mod's page is not either.
  file->state = File::State::kMissing;
#endif
  if (file->state != File::State::kRead) return file;
  // Parsed here, off the UI thread.
  file->parsed = config::ReadPagesFile(file->text);
  if (file->parsed.ok && file->parsed.tz != config::kLocalZone) {
    if (IcuKnowsZone(file->parsed.tz)) {
      file->zone = ZoneNamed(file->parsed.tz);
    } else {
      file->parsed.warnings.push_back("tz names a zone this computer does not know; the computer's own is used");
      file->parsed.tz = config::kLocalZone;
    }
  }
  return file;
}

StartPages::StartPages(std::unique_ptr<StartPagesHost> host, std::string secret)
    : host_(std::move(host)),
      secret_(std::move(secret)),
      files_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN})) {
  deadline_.Start(FROM_HERE, kReadyDeadline, base::BindOnce(&StartPages::Expire, base::Unretained(this)));  // the timer goes with this
}

StartPages::~StartPages() = default;

base::WeakPtr<StartPages> StartPages::AsWeakPtr() { return weak_.GetWeakPtr(); }

void StartPages::Reload() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (reading_) {
    read_again_ = true;
    return;
  }
  reading_ = true;
  files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&StartPages::ReadFile, host_->ConfigFolder()), base::BindOnce(&StartPages::Read, weak_.GetWeakPtr()));
}

void StartPages::Read(std::unique_ptr<File> file) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  reading_ = false;
  if (file->state == File::State::kError) {
    error_ = file->error;
  } else if (file->state == File::State::kMissing) {
    schedule_ = config::ReadPagesFile(std::string_view());
    zone_.reset();
    error_.clear();
  } else if (!file->parsed.ok) {
    error_ = file->parsed.error + (file->parsed.error_line ? " (line " + std::to_string(file->parsed.error_line) + ")" : "");
  } else {
    schedule_ = std::move(file->parsed);
    zone_ = std::move(file);
    error_.clear();
  }
  read_ = true;
  if (read_again_) {
    read_again_ = false;
    Reload();
  }
  if (ScheduleNamesPages(schedule_)) host_->WhenPagesLoaded(base::BindOnce(&StartPages::Poke, weak_.GetWeakPtr()));
  Poke();
}

void StartPages::Poke() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Look();
  Settle();
  Publish();
  changed_.Notify();
}

SlotFacts StartPages::Facts() {
  SlotFacts facts;
  if (ScheduleNamesPages(schedule_)) facts.pages = host_->Pages();
  facts.mods = host_->Mods();
  facts.mod_reasons = host_->ModReasons();
  return facts;
}

void StartPages::Look() {
  const SlotFacts facts = Facts();
  mods_ = facts.mods;
  unavailable_ = UnavailableNames(schedule_, facts);
}

void StartPages::Settle() {
  if (ready_ || !read_) return;
  if (!expired_) {
    if (ScheduleNamesPages(schedule_) && !host_->PagesLoaded()) return;
    if (ScheduleNamesMods(schedule_) && !host_->ModsSettled()) return;
  }
  ready_ = true;
  deadline_.Stop();
  // Posted: this may be inside a mod's or a page's own news.
  if (waiting_.empty()) return;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(
      [](base::WeakPtr<StartPages> pages) {
        if (pages) pages->host_->FillWaitingTabs();
      },
      weak_.GetWeakPtr()));
}

void StartPages::Expire() {
  expired_ = true;
  Poke();
}

GURL StartPages::Answer(bool launching) {
  if (schedule_.entries.empty() && schedule_.default_page.empty()) return GURL();
  const int64_t now = host_->Now();
  // The computer's own zone is made anew, which follows a change of it.
  const std::unique_ptr<icu::TimeZone> local = zone_ && zone_->zone ? nullptr : ZoneNamed(std::string());
  const icu::TimeZone& zone = local ? *local : *zone_->zone;
  UErrorCode status = U_ZERO_ERROR;
  int32_t raw = 0;
  int32_t dst = 0;
  zone.getOffset(static_cast<UDate>(now) * 1000.0, false, raw, dst, status);
  if (U_FAILURE(status)) return GURL();
  const std::string address = NewTabAddress(schedule_, mods_, unavailable_, now, (raw + dst) / 1000,
                                            launching ? config::ScheduleEvent::kLaunch : config::ScheduleEvent::kNewTab, host_->SafeMode());
  return address.empty() ? GURL() : GURL(MarkedAddress(address, secret_));
}

GURL StartPages::UrlFor(bool launching) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!filling_.is_empty()) return filling_;
  if (ready_) return Answer(launching);
  // The empty page now; it is filled when the files are read. Never waited for.
  waiting_[++waits_] = launching;
  return GURL(WaitingAddress(kStartPageBlankURL, secret_, waits_));
}

std::optional<GURL> StartPages::TakeFill(const GURL& address) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!ready_) return std::nullopt;
  const std::optional<int> number = WaitingNumber(address.spec(), secret_);
  if (!number) return std::nullopt;
  const auto found = waiting_.find(*number);
  if (found == waiting_.end()) return std::nullopt;
  const bool launching = found->second;
  waiting_.erase(found);
  return Answer(launching);
}

void StartPages::FillWith(const GURL& address, base::FunctionRef<void()> load) {
  filling_ = address;
  load();
  filling_ = GURL();
}

PagesSettings StartPages::Settings() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  SlotFacts facts = Facts();
  facts.pages = host_->Pages();  // every page, named by the schedule or not
  SlotInputs inputs;
  inputs.now = host_->Now();
  const std::string zone = schedule_.tz == config::kLocalZone ? std::string() : schedule_.tz;
  inputs.zone = [zone](int64_t now) { return IcuZoneRules(zone, now); };
  inputs.safe_mode = host_->SafeMode();
  return BuildPagesSettings(schedule_, error_, facts, inputs);
}

base::CallbackListSubscription StartPages::Subscribe(base::RepeatingClosure changed) { return changed_.Add(std::move(changed)); }

void StartPages::Publish() {
  if (!read_) return;
  config::PagesScheduleStatus status;
  status.error = error_;
  status.warnings = schedule_.warnings;
  if (ready_) status.problems = SlotProblems(schedule_, Facts());
  host_->Publish(std::move(status));
}

}  // namespace crescent
