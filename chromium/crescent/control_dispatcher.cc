// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_dispatcher.h"

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/i18n/case_conversion.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/time/default_tick_clock.h"
#include "crescent/change_origin.h"
#include "crescent/config_service.h"
#include "url/gurl.h"
#include "url/url_constants.h"

namespace crescent {

namespace {

// How often a window with a dialog of its own is looked at again.
constexpr base::TimeDelta kBusyRetry = base::Milliseconds(200);
// How long a list or `log`, which anybody may read, waits to learn whether the caller also holds tabs.read.
constexpr base::TimeDelta kReadGrantsWait = base::Seconds(5);

// Whether the reply to this verb holds more for a caller with tabs.read.
bool ShowsMoreWithGrant(const std::string& verb) {
  // For pins.add and folders.new that is also a feed's name for a folder, which tells them what --folder and --parent find.
  return verb == "tabs.list" || verb == "pins.list" || verb == "folders.list" || verb == "log" || verb == "tabs.open" || verb == "pins.add" ||
         verb == "folders.new";
}

bool GrantedToAll(const std::string& capability) {
  const control::CapabilityInfo* info = control::FindCapability(capability);
  return info && info->fallback == control::CapabilityDefault::kGranted;
}

// Folds a name for the comparison without case.
std::string Fold(const std::string& text) { return base::UTF16ToUTF8(base::i18n::FoldCase(base::UTF8ToUTF16(text))); }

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

ControlDispatcher::Words::Words() = default;
ControlDispatcher::Words::Words(Words&&) = default;
ControlDispatcher::Words::~Words() = default;

ControlDispatcher::ControlDispatcher(ControlHost* host,
                                     ControlGrants* grants,
                                     base::WeakPtr<ConfigService> config,
                                     Log log,
                                     const base::TickClock* clock,
                                     base::TimeDelta hold)
    : host_(host),
      grants_(grants),
      config_(std::move(config)),
      log_(std::move(log)),
      clock_(clock ? clock : base::DefaultTickClock::GetInstance()),
      hold_(hold) {
  grants_->SetSettledCallback(base::BindRepeating(&ControlDispatcher::Released, weak_.GetWeakPtr()));
}

ControlDispatcher::~ControlDispatcher() = default;

int64_t ControlDispatcher::NowMs() const { return (clock_->NowTicks() - base::TimeTicks()).InMilliseconds(); }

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
  if (std::optional<control::Error> refused = control::CheckRequest(request, profiles, &pending.profile_dir, &pending.capability)) {
    answer.error = std::move(*refused);
    return Finish(std::move(pending), std::move(answer));
  }
  // Chromium's own reading of the address, before a window is looked for: a port it cannot hold, or more text once written out than an address may have, is the
  // caller's mistake and not a window that is missing.
  if (request.verb == "tabs.open" || request.verb == "pins.add") {
    const control::Json* url = request.args.Get("url");  // a string: CheckRequest saw to it
    const GURL address(url ? url->as_string() : std::string());
    if (!address.is_valid() || !address.SchemeIsHTTPOrHTTPS() || address.spec().size() > url::kMaxURLChars) {
      answer.error = control::BadAddress(request.verb == "tabs.open" ? "tabs open" : "pins add");
      return Finish(std::move(pending), std::move(answer));
    }
    if (request.verb == "pins.add") {
      // As a pin saves it: without a user name and password.
      GURL::Replacements without_user;
      without_user.ClearUsername();
      without_user.ClearPassword();
      if (address.ReplaceComponents(without_user).spec().size() > control::kMaxPinAddressBytes) {
        answer.error = control::LongPinAddress();
        return Finish(std::move(pending), std::move(answer));
      }
    }
  }
  // The window before the grant: nobody is asked to allow what has nowhere to run.
  if (std::optional<control::WindowChoice> choice = control::ChooseRequestWindow(request, pending.profile_dir, host_->Windows())) {
    if (choice->error) {
      answer.error = std::move(*choice->error);
      return Finish(std::move(pending), std::move(answer));
    }
    pending.window = std::move(choice->id);
    pending.profile_dir = std::move(choice->profile_dir);
  }
  const bool granted_to_all = GrantedToAll(pending.capability);
  // A list shows addresses, or a feed's name for a folder, to a caller who holds tabs.read, so what is stored is read first. Nothing is asked for that.
  if (granted_to_all && (grants_->loaded() || !ShowsMoreWithGrant(request.verb))) return Run(std::move(pending));
  const uint64_t ticket = ++last_ticket_;
  if (!grants_->loaded()) {
    pending.load_timer = std::make_unique<base::OneShotTimer>();
    pending.load_timer->Start(FROM_HERE, granted_to_all ? std::min(hold_, kReadGrantsWait) : hold_,
                              base::BindOnce(&ControlDispatcher::NotRead, weak_.GetWeakPtr(), ticket));
  }
  loading_.emplace(ticket, std::move(pending));
  grants_->WhenLoaded(base::BindOnce(&ControlDispatcher::Authorize, weak_.GetWeakPtr(), ticket));
}

void ControlDispatcher::Authorize(uint64_t ticket) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = loading_.find(ticket);
  if (found == loading_.end()) return;  // its connection closed, or its time ran out
  Pending pending = std::move(found->second);
  loading_.erase(found);
  pending.load_timer.reset();
  // Every caller of this channel is the person's own scripts: a chat's secret is not verified yet.
  const control::Ask ask{"script:cli", pending.call.connection, pending.capability, pending.profile_dir};
  switch (grants_->gate().Enter(ticket, ask, NowMs())) {
    case control::GrantGate::Entry::kAllowed:
      return Run(std::move(pending));
    case control::GrantGate::Entry::kResting:
      return Refuse(std::move(pending), control::GrantRefusal::kResting);
    case control::GrantGate::Entry::kFull:
      return Refuse(std::move(pending), control::GrantRefusal::kFull);
    case control::GrantGate::Entry::kNever: {
      control::Reply answer;
      answer.id = pending.call.line.id;
      answer.error = control::MakeError(control::ErrorCode::kNeverAllowed, "No grant gives this.");
      return Finish(std::move(pending), std::move(answer));
    }
    case control::GrantGate::Entry::kHeld:
      break;
  }
  const control::Request request = *pending.call.line.request;
  Words words;
  words.profile_dir = pending.profile_dir;
  words.window = pending.window;
  words.facts.capability = pending.capability;
  words.facts.client = pending.call.client;
  words.facts.exe = pending.call.exe;
  words.facts.pid = pending.call.pid;
  words.facts.chat = pending.call.chat;
  words.facts.starter = pending.call.starter;
  words.facts.starter_pid = pending.call.starter_pid;
  words.facts.profile = ProfileName(pending.profile_dir);
  if (request.verb == "commands.run") {
    words.facts.command = request.args.Get("id")->as_string();
    // The window is worth naming when it is not the only one.
    const std::vector<control::WindowFacts> windows = host_->Windows();
    if (std::ranges::count_if(windows, [](const control::WindowFacts& window) { return window.normal && !window.private_or_guest; }) > 1) {
      words.facts.window = pending.window;
    }
  }
  words.timer = std::make_unique<base::OneShotTimer>();
  words.timer->Start(FROM_HERE, hold_, base::BindOnce(&ControlDispatcher::TimedOut, weak_.GetWeakPtr(), ticket));
  asks_.emplace(ticket, std::move(words));
  waiting_.emplace(ticket, std::move(pending));
  ShowNext();

  const auto held = waiting_.find(ticket);
  if (held == waiting_.end()) return;  // there was no window to ask in
  if (!request.wait) {
    Pending unwilling = std::move(held->second);
    waiting_.erase(held);
    // The ask stays, while the connection does and no longer than a waiting one.
    return Refuse(std::move(unwilling), showing_ == ticket ? control::GrantRefusal::kShown : control::GrantRefusal::kQueued);
  }
  control::Event event;
  event.id = request.id;
  event.event = "prompt_shown";
  event.data = control::Json::MakeObject();
  event.data.Set("grant", held->second.capability);
  std::string line;
  if (held->second.call.hold && control::Serialize(event, &line)) held->second.call.hold.Run(std::move(line));
}

void ControlDispatcher::NotRead(uint64_t ticket) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = loading_.find(ticket);
  if (found == loading_.end()) return;
  Pending pending = std::move(found->second);
  loading_.erase(found);
  // What anybody may read is answered, without what a stored grant would have added.
  if (GrantedToAll(pending.capability)) return Run(std::move(pending));
  Refuse(std::move(pending), control::GrantRefusal::kNotRead);
}

std::string ControlDispatcher::ProfileName(const std::string& dir) {
  for (const control::ProfileFacts& profile : host_->Profiles()) {
    if (profile.dir == dir && !profile.name.empty()) return profile.name;
  }
  return dir;
}

void ControlDispatcher::ShowNext() {
  retry_.Stop();
  const control::GrantGate::Waiting* front = grants_->gate().Front();
  if (showing_ && (!front || front->ticket != showing_)) {
    showing_ = 0;
    host_->ClosePrompt();
  }
  while (!showing_) {
    front = grants_->gate().Front();
    if (!front) return;
    const uint64_t ticket = front->ticket;
    const std::optional<control::Capability> capability = control::ParseCapability(front->ask.capability);
    const auto words = asks_.find(ticket);
    if (capability && words != asks_.end()) {
      switch (host_->ShowPrompt(words->second.profile_dir, words->second.window, control::DescribePrompt(words->second.facts),
                                control::PromptChoices(*capability),
                                base::BindPostTaskToCurrentDefault(base::BindOnce(&ControlDispatcher::Answered, weak_.GetWeakPtr(), ticket)))) {
        case PromptShown::kShown:
          showing_ = ticket;
          return;
        case PromptShown::kBusy:
          // The ask keeps waiting, under its own time.
          retry_.Start(FROM_HERE, kBusyRetry, base::BindOnce(&ControlDispatcher::ShowNext, weak_.GetWeakPtr()));
          return;
        case PromptShown::kNoWindow:
          break;
      }
    }
    // Nowhere to ask: no window is opened for it.
    grants_->gate().Withdraw(ticket);
    asks_.erase(ticket);
    const auto held = waiting_.find(ticket);
    if (held == waiting_.end()) continue;
    Pending pending = std::move(held->second);
    waiting_.erase(held);
    Refuse(std::move(pending), control::GrantRefusal::kNoWindow);
  }
}

void ControlDispatcher::Answered(uint64_t ticket, control::PromptChoice choice) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (ticket != showing_) return;
  showing_ = 0;
  // The dialog is the browser's own, so this is the person.
  const std::vector<control::GrantGate::Settled> settled = grants_->Answer({command::ActorType::kUser, "prompt"}, ticket, choice, NowMs());
  Settle(choice, settled);
  ShowNext();
}

void ControlDispatcher::Released(std::vector<control::GrantGate::Settled> settled) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Settle(control::PromptChoice::kAlways, settled);
  ShowNext();
}

void ControlDispatcher::Settle(control::PromptChoice choice, const std::vector<control::GrantGate::Settled>& settled) {
  const std::string_view allowed = choice == control::PromptChoice::kOnce        ? "allowed_once"
                                   : choice == control::PromptChoice::kUntilQuit ? "allowed_until_quit"
                                                                                 : "allowed_always";
  // All are taken out before any runs: a command may do anything.
  std::vector<std::pair<Pending, bool>> decided;
  for (const control::GrantGate::Settled& one : settled) {
    asks_.erase(one.ticket);
    const auto held = waiting_.find(one.ticket);
    if (held == waiting_.end()) continue;
    decided.emplace_back(std::move(held->second), one.allowed);
    waiting_.erase(held);
  }
  for (auto& [pending, ran] : decided) {
    if (ran) {
      pending.asked = std::string(allowed);
      Run(std::move(pending));
    } else {
      Refuse(std::move(pending), control::GrantRefusal::kDenied);
    }
  }
}

void ControlDispatcher::TimedOut(uint64_t ticket) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!asks_.erase(ticket)) return;
  grants_->gate().Withdraw(ticket);
  // A client that would not wait has had its answer already.
  if (const auto held = waiting_.find(ticket); held != waiting_.end()) {
    Pending pending = std::move(held->second);
    waiting_.erase(held);
    Refuse(std::move(pending), control::GrantRefusal::kTimedOut);
  }
  ShowNext();
}

void ControlDispatcher::ConnectionClosed(const std::string& connection) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::erase_if(loading_, [&connection](const auto& item) { return item.second.call.connection == connection; });
  for (const uint64_t ticket : grants_->gate().CloseConnection(connection)) {
    asks_.erase(ticket);
    const auto held = waiting_.find(ticket);
    if (held == waiting_.end()) continue;
    Pending pending = std::move(held->second);
    waiting_.erase(held);
    Abandon(std::move(pending));
  }
  ShowNext();
}

void ControlDispatcher::DropAll() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  loading_.clear();
  asks_.clear();
  grants_->CloseAll();
  std::map<uint64_t, Pending> held;
  held.swap(waiting_);
  for (auto& [ticket, pending] : held) Abandon(std::move(pending));
  ShowNext();
}

void ControlDispatcher::Abandon(Pending pending) {
  pending.asked = "closed";
  control::Reply answer;
  answer.id = pending.call.line.id;
  answer.error = control::GrantError(*control::FindVerb(pending.call.line.request->verb), pending.capability, control::GrantRefusal::kShown);
  Finish(std::move(pending), std::move(answer));  // for the log: nobody is left to read the reply
}

void ControlDispatcher::Run(Pending pending) {
  const control::Request& request = *pending.call.line.request;
  const control::Verb* verb = control::FindVerb(request.verb);
  control::Reply answer;
  answer.id = pending.call.line.id;
  // What an action acts on is read first, as the person's: a pin change of theirs that is still to be carried to the other windows is not the script's.
  std::optional<control::BrowsingFacts> facts;
  if (control::IsAction(request.verb)) facts = host_->Browsing(pending.profile_dir, /*settle_pins=*/true);
  // What a script changes is tagged as a script's (change_origin.h), so that what tells the person's gestures apart sees it.
  std::optional<ScopedChangeOrigin> origin;
  if (verb->kind == control::VerbKind::kWrite) origin.emplace(ChangeActor::kScript, "cli");

  if (facts) {
    answer = control::RunAction(request, ListContextFor(pending), pending.window, *facts, *host_, &pending.acted);
  } else if (request.verb == "status") {
    answer.ok = true;
    answer.data = control::StatusData(version_, host_->Profiles());
  } else if (request.verb == "tabs.list" || request.verb == "spaces.list" || request.verb == "pins.list" || request.verb == "folders.list") {
    const bool pins = request.verb == "tabs.list" || request.verb == "pins.list";
    answer = control::AnswerList(request, ListContextFor(pending), host_->Browsing(pending.profile_dir, pins));
  } else if (request.verb == "log" && read_log_) {
    read_log_.Run(base::BindOnce(&ControlDispatcher::LogRead, weak_.GetWeakPtr(), std::move(pending)));
    return;
  } else if (request.verb == "commands.list") {
    answer.ok = true;
    answer.data = control::CommandsListData();
  } else if (request.verb == "commands.run") {
    const std::string id = request.args.Get("id")->as_string();
    if (std::optional<control::Error> failed = control::RunError(host_->RunCommand(pending.window, id), id)) {
      answer.error = std::move(*failed);
    } else {
      answer.ok = true;
      answer.data = control::CommandRunData(id, pending.window, pending.profile_dir);
    }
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

void ControlDispatcher::Refuse(Pending pending, control::GrantRefusal why) {
  control::Reply answer;
  answer.id = pending.call.line.id;
  answer.error = control::GrantError(*control::FindVerb(pending.call.line.request->verb), pending.capability, why);
  pending.not_loaded = why == control::GrantRefusal::kNotRead;
  if (why == control::GrantRefusal::kShown || why == control::GrantRefusal::kQueued || why == control::GrantRefusal::kTimedOut ||
      why == control::GrantRefusal::kDenied) {
    pending.asked = answer.error.prompt;
  }
  Finish(std::move(pending), std::move(answer));
}

control::ListContext ControlDispatcher::ListContextFor(const Pending& pending) const {
  control::ListContext context;
  context.profile_dir = pending.profile_dir;
  // Held, never asked for here: without it the addresses and titles are left out.
  context.may_read = grants_->gate().Holds({"script:cli", pending.call.connection, "tabs.read", pending.profile_dir});
  context.now_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  context.limit = reply_limit_;
  context.fold = &Fold;
  return context;
}

void ControlDispatcher::LogRead(Pending pending, std::vector<std::string> lines) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const control::Reply answer = control::AnswerLog(*pending.call.line.request, ListContextFor(pending), lines);
  Finish(std::move(pending), answer);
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
  context.from = pending.call.starter;
  context.from_pid = pending.call.starter_pid;
  context.chat = pending.call.chat;
  context.profile = pending.profile_dir;
  context.tab = pending.acted.tab;
  context.ids = pending.acted.ids;
  if (pending.not_loaded) {
    context.verdict = control::kNotLoadedVerdict;
    context.code = code;
  } else if (pending.asked.empty()) {
    context.verdict = std::string(control::VerdictFor(code));
    context.code = code;
  } else {
    // The request waited on a prompt: the code says how that ended, or what failed after an allow.
    context.verdict = "asked";
    context.code = code.empty() || code == control::ErrorCodeName(control::ErrorCode::kGrantRequired) ? pending.asked : code;
  }
  context.ms = (base::TimeTicks::Now() - pending.started).InMilliseconds();
  // The reply goes once the line is in the log. A line that was no request is logged as the verb "unknown".
  log_.Run(std::move(context), pending.call.line.request.value_or(control::Request()), base::BindOnce(std::move(pending.reply), std::move(line)));
}

}  // namespace crescent
