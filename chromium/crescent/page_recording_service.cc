// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recording_service.h"

#include <utility>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/no_destructor.h"
#include "crescent/record_page.h"

namespace crescent {
namespace {

// What is a week old goes also when nobody records again. Not while the browser starts.
constexpr base::TimeDelta kFirstTidy = base::Minutes(3);

base::DictValue NoRecording() { return base::DictValue().Set("error", "no_recording"); }

std::unique_ptr<PageRecordingService>& OfBrowser() {
  static base::NoDestructor<std::unique_ptr<PageRecordingService>> service;
  return *service;
}

}  // namespace

PageRecordingService::PageRecordingService(base::FilePath folder) : recorder_(std::move(folder)) {
  recorder_.SetChanged(base::BindRepeating(&PageRecordingService::Changed, weak_.GetWeakPtr()));
  tidy_.Start(FROM_HERE, kFirstTidy, base::BindOnce([](PageRecorder* recorder) { recorder->List(std::string(), base::DoNothing()); }, &recorder_));
}

PageRecordingService::~PageRecordingService() = default;

PageRecordingService* PageRecordingService::Get() { return OfBrowser().get(); }

void PageRecordingService::StartForBrowser(const base::FilePath& user_data_dir) {
  if (!OfBrowser() && !user_data_dir.empty()) OfBrowser() = std::make_unique<PageRecordingService>(user_data_dir.AppendASCII("Page Recordings"));
  StartRecordPageForBrowser();
}

void PageRecordingService::StopForBrowser() {
  StopRecordPageForBrowser();
  OfBrowser().reset();
}

std::string PageRecordingService::NameOf(Owner who) { return who == Owner::kScript ? "script" : "person"; }

void PageRecordingService::Start(Owner who, RecordingOptions options, Reply reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (running()) return std::move(reply).Run(base::DictValue().Set("error", "already_recording"));
  options.by = NameOf(who);
  recorder_.Start(std::move(options), std::move(reply));
}

base::DictValue PageRecordingService::Pause(Owner who) { return MayTouch(who) ? recorder_.Pause() : NoRecording(); }

base::DictValue PageRecordingService::Resume(Owner who) { return MayTouch(who) ? recorder_.Resume() : NoRecording(); }

base::DictValue PageRecordingService::Mark(Owner who, const std::string& name) { return MayTouch(who) ? recorder_.Mark(name) : NoRecording(); }

void PageRecordingService::Cancel(Owner who, Reply reply) {
  if (!MayTouch(who)) return std::move(reply).Run(NoRecording());
  recorder_.Cancel(std::move(reply));
}

void PageRecordingService::Restart(Owner who, Reply reply) {
  if (!MayTouch(who)) return std::move(reply).Run(NoRecording());
  recorder_.Restart(std::move(reply));
}

base::DictValue PageRecordingService::Status(Owner who) const { return MayTouch(who) ? recorder_.Status() : base::DictValue().Set("state", "idle"); }

void PageRecordingService::List(Owner who, Reply reply) { recorder_.List(who == Owner::kPerson ? std::string() : NameOf(who), std::move(reply)); }

void PageRecordingService::Finish(Owner who, const std::string& id, Video video, Reply reply) {
  recorder_.Finish(who == Owner::kPerson ? std::string() : NameOf(who), id, video.edit, std::move(video.look), std::move(reply));
}

void PageRecordingService::Stop(Owner who, std::optional<Video> video, Reply reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!MayTouch(who)) return std::move(reply).Run(NoRecording());
  recorder_.Stop(base::BindOnce(&PageRecordingService::Stopped, weak_.GetWeakPtr(), std::move(video), std::move(reply)));
}

void PageRecordingService::Stopped(std::optional<Video> video, Reply reply, base::DictValue receipt) {
  if (!video || !receipt.FindBool("verified").value_or(false)) return std::move(reply).Run(std::move(receipt));
  MakeVideo(std::move(*video), std::move(receipt), std::move(reply));
}

void PageRecordingService::MakeVideo(Video video, base::DictValue receipt, Reply reply) {
  if (!recorder_.Status().Find("finishing")) return MakeNow(std::move(video), std::move(reply), std::move(receipt));
  waiting_.push_back(base::BindOnce(&PageRecordingService::MakeNow, weak_.GetWeakPtr(), std::move(video), std::move(reply), std::move(receipt)));
}

void PageRecordingService::Listen(bool pages, bool microphone) {
  if (recorder_.by() == NameOf(Owner::kPerson)) recorder_.Listen(pages, microphone);
}

double PageRecordingService::made(const std::string& id) const {
  if (recorder_.finishing() != id) return 0;  // another one's is made first
  const base::DictValue status = recorder_.Status();
  const base::DictValue* const finishing = status.FindDict("finishing");
  return finishing ? finishing->FindDouble("part").value_or(0) : 0;
}

void PageRecordingService::MakeNow(Video video, Reply reply, base::DictValue receipt) {
  const std::string id = *receipt.FindString("id");
  recorder_.Finish(std::string(), id, video.edit, std::move(video.look), base::BindOnce(&PageRecordingService::VideoMade, weak_.GetWeakPtr(), std::move(reply), std::move(receipt)));
}

void PageRecordingService::VideoMade(Reply reply, base::DictValue receipt, base::DictValue answer) {
  if (base::DictValue* made = answer.FindDict("finished")) {
    receipt.Set("finished", std::move(*made));
  } else {
    receipt.Set("videoError", answer.Find("error") ? answer.Find("error")->Clone() : base::Value("finish_failed"));
    if (const base::Value* problem = answer.Find("problem")) receipt.Set("problem", problem->Clone());
  }
  std::move(reply).Run(std::move(receipt));
}

std::optional<PageRecordingService::Running> PageRecordingService::running() const {
  const base::DictValue status = recorder_.Status();
  const std::string state = *status.FindString("state");
  if (state == "idle") return std::nullopt;
  return Running{recorder_.by() == NameOf(Owner::kScript) ? Owner::kScript : Owner::kPerson, state == "starting", state == "paused", state == "finishing", base::Milliseconds(status.FindDouble("durationMs").value_or(0))};
}

base::CallbackListSubscription PageRecordingService::AddChanged(base::RepeatingClosure changed) { return changed_.Add(std::move(changed)); }

void PageRecordingService::Changed() {
  if (!waiting_.empty() && !recorder_.Status().Find("finishing")) {
    base::OnceClosure next = std::move(waiting_.front());
    waiting_.erase(waiting_.begin());
    std::move(next).Run();
  }
  changed_.Notify();
}

}  // namespace crescent
