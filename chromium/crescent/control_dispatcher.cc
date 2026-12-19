// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_dispatcher.h"

#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/strings/stringprintf.h"
#include "crescent/change_origin.h"
#include "crescent/config_service.h"

namespace crescent {

namespace {

// "2026-12-13T09:20:14.118Z"
std::string LogTime() {
  base::Time::Exploded now;
  base::Time::Now().UTCExplode(&now);
  return base::StringPrintf("%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", now.year, now.month, now.day_of_month, now.hour, now.minute, now.second, now.millisecond);
}

}  // namespace

ControlDispatcher::Pending::Pending() = default;
ControlDispatcher::Pending::Pending(Pending&&) = default;
ControlDispatcher::Pending::~Pending() = default;

ControlDispatcher::ControlDispatcher(ControlHost* host, base::WeakPtr<ConfigService> config, Log log)
    : host_(host), config_(std::move(config)), log_(std::move(log)) {}

ControlDispatcher::~ControlDispatcher() = default;

void ControlDispatcher::Hello(base::OnceCallback<void(control::HelloData)> reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  control::HelloData data;
  data.browser = version_;
  data.protocol = control::kClientVersions;
  for (const control::ProfileFacts& profile : host_->Profiles()) data.profiles.push_back({profile.dir, profile.name, profile.active});
  std::move(reply).Run(std::move(data));
}

void ControlDispatcher::Dispatch(ControlCall call, base::OnceCallback<void(std::string)> reply) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Pending pending;
  pending.call = std::move(call);
  pending.started = base::TimeTicks::Now();
  pending.reply = std::move(reply);

  control::Reply answer;
  answer.id = pending.call.line.id;
  if (!pending.call.line.request) {
    answer.error = pending.call.line.error;
    return Finish(std::move(pending), std::move(answer));
  }
  const control::Request& request = *pending.call.line.request;
  const std::vector<control::ProfileFacts> profiles = host_->Profiles();
  if (std::optional<control::Error> refused = control::CheckRequest(request, profiles, &pending.profile_dir)) {
    answer.error = std::move(*refused);
    return Finish(std::move(pending), std::move(answer));
  }
  const control::Verb* verb = control::FindVerb(request.verb);
  // What a script changes is tagged as a script's (change_origin.h), so that what tells the person's gestures apart sees it.
  std::optional<ScopedChangeOrigin> origin;
  if (verb->kind == control::VerbKind::kWrite) origin.emplace(ChangeActor::kScript, "cli");

  if (request.verb == "status") {
    answer.ok = true;
    answer.data = control::StatusData(version_, profiles);
  } else if (request.verb == "commands.list") {
    answer.ok = true;
    answer.data = control::CommandsListData();
  } else if (request.verb == "config.reload" && config_) {
    config_->ReloadAllThen(base::BindOnce(&ControlDispatcher::Reloaded, weak_.GetWeakPtr(), std::move(pending)));
    return;
  } else if (request.verb == "config.reload") {
    answer.error = control::MakeError(control::ErrorCode::kInternal, "This Crescent has no config service to read the folder with.");
  } else {
    answer.error = control::NotBuiltYet(*verb);
  }
  Finish(std::move(pending), std::move(answer));
}

void ControlDispatcher::Reloaded(Pending pending) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  control::Reply answer;
  answer.id = pending.call.line.id;
  if (config_) {
    answer.ok = true;
    answer.data = control::ReloadData(config_->config_folder().AsUTF8Unsafe(), config_->folder_error(), config_->statuses(), config_->status_line());
  } else {
    answer.error = control::MakeError(control::ErrorCode::kInternal, "Crescent is quitting.");
  }
  Finish(std::move(pending), std::move(answer));
}

void ControlDispatcher::Finish(Pending pending, control::Reply answer) {
  std::string code;
  std::string line = control::ReplyLine(answer, &code);

  control::LogContext context;
  context.at = LogTime();
  context.actor = "script:cli";
  context.client = pending.call.client;
  context.pid = pending.call.pid;
  context.exe = pending.call.exe;
  context.chat = pending.call.chat;
  context.profile = pending.profile_dir;
  context.verdict = std::string(control::VerdictFor(code));
  context.code = code;
  context.ms = (base::TimeTicks::Now() - pending.started).InMilliseconds();
  // The reply goes once the line is in the log. A line that was no request is logged as the verb "unknown".
  log_.Run(std::move(context), pending.call.line.request.value_or(control::Request()), base::BindOnce(std::move(pending.reply), std::move(line)));
}

}  // namespace crescent
