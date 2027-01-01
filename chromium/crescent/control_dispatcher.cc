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
#include "base/task/sequenced_task_runner.h"
#include "base/time/default_tick_clock.h"
#include "crescent/change_origin.h"
#include "crescent/config_service.h"
#include "native/core/control/command_classes.h"
#include "url/gurl.h"
#include "url/url_constants.h"

namespace crescent {

namespace {

// How often a window with a dialog of its own is looked at again.
constexpr base::TimeDelta kBusyRetry = base::Milliseconds(200);
// How long a list or `log`, which anybody may read, waits to learn whether the caller also holds tabs.read.
constexpr base::TimeDelta kReadGrantsWait = base::Seconds(5);
// How often the page sessions that ran out are looked for, while there is one.
constexpr base::TimeDelta kSessionSweep = base::Minutes(1);
constexpr std::string_view kBlankPage = "about:blank";
// How long the next `theme look` waits after one ended.
constexpr base::TimeDelta kLookRest = base::Milliseconds(250);
// How many looks may be at the host at once: the one somebody waits for, and one that was given up and is still stuck; or two that are stuck.
constexpr size_t kMostLooks = 2;

// Whether the reply to this verb holds more for a caller with tabs.read.
bool ShowsMoreWithGrant(const std::string& verb) {
  // For pins.add and folders.new that is also a feed's name for a folder, which tells them what --folder and --parent find.
  return verb == "tabs.list" || verb == "pins.list" || verb == "folders.list" || verb == "log" || verb == "tabs.open" || verb == "pins.add" ||
         verb == "folders.new" || (control::IsPageVerb(verb) && verb != "close" && verb != "tab.close");
}

// The words of a verb whose address Chromium must read, for the refusal; empty for one that takes none to load.
std::string_view LoadsAddress(const control::Request& request) {
  if (request.verb == "tabs.open") return "tabs open";
  if (request.verb == "pins.add") return "pins add";
  if (request.verb != "open" && request.verb != "tab.new") return std::string_view();
  const control::Json* url = request.args.is_object() ? request.args.Get("url") : nullptr;
  if (!url || url->as_string() == kBlankPage) return std::string_view();
  return request.verb == "open" ? "open" : "tab new";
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

// What was planned for a session of the person's Profile finds a throwaway one of its name now.
control::Error NotTheSession() {
  return control::MakeError(control::ErrorCode::kTabGone, "The session of that name is another one now. Nothing was done.");
}

}  // namespace

ControlDispatcher::Pending::Pending() = default;
ControlDispatcher::Pending::Pending(Pending&&) = default;
ControlDispatcher::Pending& ControlDispatcher::Pending::operator=(Pending&&) = default;
ControlDispatcher::Pending::~Pending() = default;

ControlDispatcher::Words::Words() = default;
ControlDispatcher::Words::Words(Words&&) = default;
ControlDispatcher::Words::~Words() = default;

ControlDispatcher::Navigating::Navigating() = default;
ControlDispatcher::Navigating::Navigating(Navigating&&) = default;
ControlDispatcher::Navigating::~Navigating() = default;

ControlDispatcher::Reading::Reading() = default;
ControlDispatcher::Reading::Reading(Reading&&) = default;
ControlDispatcher::Reading::~Reading() = default;

std::optional<control::Error> ControlHost::RunRefusal(const std::string&, const std::string&) { return std::nullopt; }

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
  grants_changed_ = grants_->Subscribe(base::BindRepeating(&ControlDispatcher::GrantsChanged, weak_.GetWeakPtr()));
}

ControlDispatcher::~ControlDispatcher() {
  if (look_stop_) look_stop_->data.Set();
}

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

  runs_.Called(pending.call.connection, control::RunOf(pending.call.line.request.value_or(control::Request()), pending.call.pid));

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
  if (std::optional<control::Error> refused = UseSessions(pending)) {
    answer.error = std::move(*refused);
    return Finish(std::move(pending), std::move(answer));
  }
  // Chromium's own reading of the address, before a window is looked for: a port it cannot hold, or more text once written out than an address may have, is the
  // caller's mistake and not a window that is missing.
  if (const std::string_view words = LoadsAddress(request); !words.empty()) {
    const control::Json* url = request.args.Get("url");  // a string: CheckRequest saw to it
    const GURL address(url ? url->as_string() : std::string());
    if (!address.is_valid() || !address.SchemeIsHTTPOrHTTPS() || address.spec().size() > url::kMaxURLChars) {
      answer.error = control::BadAddress(words);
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
  // While any window shows a split pane's picker, what changes anything is refused before anyone is asked. Run and ShowNext look again.
  if (std::optional<control::Error> busy = PickerBusy(request)) {
    answer.error = std::move(*busy);
    return Finish(std::move(pending), std::move(answer));
  }
  // What a page verb needs is what its tab shows now.
  if (control::IsPageVerb(request.verb)) {
    pending.of_session = request.session;
    control::BrowsingFacts facts;
    if (std::optional<control::Error> nowhere = Place(request, pending.profile_dir, &pending.place, &facts)) {
      answer.error = std::move(*nowhere);
      return Finish(std::move(pending), std::move(answer));
    }
    control::PagePlan plan = PlanPage(pending, facts);
    if (plan.error) {
      answer.error = std::move(*plan.error);
      return Finish(std::move(pending), std::move(answer));
    }
    pending.asked_about = plan.target;
  }
  if (request.verb == "record.start") {
    std::string live;
    if (std::optional<control::Error> nowhere = PlaceFilm(pending, &live)) {
      answer.error = std::move(*nowhere);
      return Finish(std::move(pending), std::move(answer));
    }
  }
  // A request that would ask the person, a read as much as a write (a list with its addresses), is busy too: the question is a dialog of the window, and it
  // takes the focus from the picker. What the stored grants already allow still answers. ShowNext looks again, for grants not read yet.
  if (!GrantedToAll(pending.capability) && grants_->loaded() && !grants_->gate().Holds(AskFor(pending))) {
    if (std::optional<control::Error> busy = AskBusy(request)) {
      answer.error = std::move(*busy);
      return Finish(std::move(pending), std::move(answer));
    }
  }
  const bool granted_to_all = GrantedToAll(pending.capability);
  // A list shows addresses, or a feed's name for a folder, to a caller who holds tabs.read, so what is stored is read first. Nothing is asked for that.
  // A throwaway session shows its caller all of itself, whatever is stored.
  if (granted_to_all && (grants_->loaded() || !ShowsMoreWithGrant(request.verb) || control::IsIsolatedPlace(pending.place))) return Run(std::move(pending));
  Await(std::move(pending));
}

void ControlDispatcher::Await(Pending pending) {
  const bool granted_to_all = GrantedToAll(pending.capability);
  const uint64_t ticket = ++last_ticket_;
  pending.waited = true;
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
  const control::Ask ask = AskFor(pending);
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
  pending.prompted = true;
  const control::Request request = *pending.call.line.request;
  Words words;
  words.of_session = pending.of_session;
  words.request = request;
  words.asked_about = pending.asked_about;
  words.words = pending.words;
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
  words.facts.tab_title = pending.title;
  words.facts.session = !pending.session.empty();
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
    // A picker may have opened while this one waited, for the grants or in the queue: the prompt would be a modal over it, and the focus it takes would discard
    // the picker's pane. Whatever the request is, read or write, it is not asked.
    if (words != asks_.end()) {
      if (std::optional<control::Error> busy = AskBusy(words->second.request)) {
        RefuseAsk(ticket, std::move(*busy));
        continue;
      }
    }
    // A tab is handed over by who looks at it: while a private or Guest window is on screen nothing is asked, and the call says why.
    if (words != asks_.end() && words->second.request.verb == "tab.adopt" && control::PrivateWindowOpen(host_->Windows())) {
      RefuseAsk(ticket, control::PrivateWindowError());
      continue;
    }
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

std::optional<control::Error> ControlDispatcher::PickerBusy(const control::Request& request) {
  const control::Verb* verb = control::FindVerb(request.verb);
  if (!verb || verb->kind != control::VerbKind::kWrite || !host_->SplitPickerShowing()) return std::nullopt;
  return control::SplitPickerBusy(WordsOf(request));
}

std::optional<control::Error> ControlDispatcher::AskBusy(const control::Request& request) {
  if (!host_->SplitPickerShowing()) return std::nullopt;
  return control::SplitPickerBusy(WordsOf(request));
}

std::string ControlDispatcher::WordsOf(const control::Request& request) {
  const control::Json* id = request.verb == "commands.run" ? request.args.Get("id") : nullptr;
  if (id && id->is_string()) return id->as_string();
  const control::Verb* verb = control::FindVerb(request.verb);
  return verb ? std::string(verb->words) : request.verb;
}

void ControlDispatcher::RefuseAsk(uint64_t ticket, control::Error error) {
  grants_->gate().Withdraw(ticket);
  asks_.erase(ticket);
  const auto held = waiting_.find(ticket);
  if (held == waiting_.end()) return;  // a client that would not wait has had its answer
  Pending pending = std::move(held->second);
  waiting_.erase(held);
  control::Reply answer;
  answer.id = pending.call.line.id;
  answer.error = std::move(error);
  Finish(std::move(pending), std::move(answer));
}

void ControlDispatcher::PrivateWindowAdded() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::vector<uint64_t> adopts;
  for (const auto& [ticket, words] : asks_) {
    if (words.request.verb == "tab.adopt") adopts.push_back(ticket);
  }
  if (adopts.empty()) return;
  for (const uint64_t ticket : adopts) RefuseAsk(ticket, control::PrivateWindowError());
  // The one on screen, if it was one of these, is taken down here, and the next question put.
  ShowNext();
}

void ControlDispatcher::Answered(uint64_t ticket, control::PromptChoice choice, control::SiteAccess access) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (ticket != showing_) return;
  showing_ = 0;
  // An allow about what has changed is not recorded, so what is refused for it spends nothing.
  if (choice != control::PromptChoice::kNotNow) {
    std::optional<control::Error> stale = Stale(ticket);
    // The look may have ended the session, which refused the ask.
    if (!asks_.contains(ticket)) return ShowNext();
    if (stale) {
      grants_->gate().Withdraw(ticket);
      asks_.erase(ticket);
      if (const auto held = waiting_.find(ticket); held != waiting_.end()) {
        Pending pending = std::move(held->second);
        waiting_.erase(held);
        pending.asked = stale->code;
        control::Reply answer;
        answer.id = pending.call.line.id;
        answer.error = std::move(*stale);
        Finish(std::move(pending), std::move(answer));
      }
      return ShowNext();
    }
  }
  // What is allowed for a page session belongs to the run that asked, also when nothing of it runs next (reading only, for an ask to control; a caller that did not
  // wait): there is a Stop for it while the session goes on.
  const control::GrantGate::Waiting* const front = grants_->gate().Front();
  const auto asked = asks_.find(ticket);
  if (choice == control::PromptChoice::kOnce && front && front->ticket == ticket && !front->ask.session.empty() && asked != asks_.end()) {
    runs_.Used(front->ask.session, control::RunOf(asked->second.request, asked->second.facts.pid));
  }
  // The dialog is the browser's own, so this is the person.
  const std::vector<control::GrantGate::Settled> settled = grants_->Answer({command::ActorType::kUser, "prompt"}, ticket, choice, NowMs(), access);
  Settle(choice, settled);
  ShowNext();
}

std::optional<control::Error> ControlDispatcher::Stale(uint64_t ticket) {
  const auto found = asks_.find(ticket);
  if (found == asks_.end()) return std::nullopt;
  // Copies: looking may end sessions, and their asks with them.
  const control::Request request = found->second.request;
  const std::string profile_dir = found->second.profile_dir;
  const std::string name = found->second.of_session;
  const control::PageTarget asked = found->second.asked_about;
  const std::vector<control::SessionWord> words = found->second.words;
  if (control::IsPageVerb(request.verb)) {
    std::string place;
    control::BrowsingFacts facts;
    if (std::optional<control::Error> nowhere = Place(request, profile_dir, &place, &facts)) return nowhere;
    if (control::IsIsolatedPlace(place)) return NotTheSession();  // nobody is asked about one
    return control::CheckAsked(asked, control::PlanPageVerb(request, place, facts, pages_, *host_));
  }
  if (words.empty()) return std::nullopt;
  Look(profile_dir);
  return control::CheckSessionTabs(words, profile_dir, name, pages_);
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
      const std::optional<control::Capability> capability = control::ParseCapability(pending.capability);
      // A site's "once" for a caller that showed its session's secret is the session's.
      const bool for_session = choice == control::PromptChoice::kOnce && !pending.session.empty() && capability && !capability->site.empty();
      pending.asked = for_session ? std::string("allowed_session") : std::string(allowed);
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
  runs_.ConnectionClosed(connection);
  std::erase_if(loading_, [&connection](const auto& item) { return item.second.call.connection == connection; });
  // A page that is loading goes on: what was done is logged, and nobody is left to read the reply.
  std::vector<Navigating> left;
  for (auto at = navigating_.begin(); at != navigating_.end();) {
    if (at->second.pending.call.connection != connection) {
      ++at;
      continue;
    }
    left.push_back(std::move(at->second));
    at = navigating_.erase(at);
  }
  for (Navigating& one : left) Finish(std::move(one.pending), std::move(one.reply));
  // A read changes nothing: with nobody to tell, it is over.
  CancelReads([&connection](const Reading& reading) { return reading.pending.call.connection == connection; },
              control::MakeError(control::ErrorCode::kConnectionLost, "The caller went away before the page was read."));
  if (look_ && look_->call.connection == connection) {
    EndLook(control::MakeError(control::ErrorCode::kConnectionLost, "The caller went away before the theme was drawn."));
  }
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
  std::map<uint64_t, Navigating> loads;
  loads.swap(navigating_);
  for (auto& [ticket, one] : loads) Finish(std::move(one.pending), std::move(one.reply));
  CancelReads([](const Reading&) { return true; }, control::MakeError(control::ErrorCode::kConnectionLost, "The channel closed before the page was read."));
  EndLook(control::MakeError(control::ErrorCode::kConnectionLost, "The channel closed before the theme was drawn."));
  pages_.EndAll();  // CloseAll() has ended what they were allowed
  host_->StopScriptFilm();
  runs_.Clear();
  ShowSessions();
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
  // Just before the host acts: a picker may have opened since the request was looked at, while it waited for the grants or for the person.
  if (std::optional<control::Error> busy = PickerBusy(request)) {
    control::Reply refused;
    refused.id = pending.call.line.id;
    refused.error = std::move(*busy);
    return Finish(std::move(pending), std::move(refused));
  }
  if (control::IsPageVerb(request.verb)) return RunPage(std::move(pending));
  if (control::IsRecordVerb(request.verb)) return RunRecord(std::move(pending));
  const control::Verb* verb = control::FindVerb(request.verb);
  control::Reply answer;
  answer.id = pending.call.line.id;
  // What an action acts on is read first, as the person's: a pin change of theirs that is still to be carried to the other windows is not the script's.
  std::optional<control::BrowsingFacts> facts;
  if (control::IsAction(request.verb) && pending.words.empty()) {
    facts = host_->Browsing(pending.profile_dir, /*settle_pins=*/true);
  } else if (control::IsAction(request.verb)) {
    facts = Look(pending.profile_dir);
    // The words still stand for the tabs they did when the call was looked at.
    if (std::optional<control::Error> gone = control::CheckSessionTabs(pending.words, pending.profile_dir, pending.of_session, pages_)) {
      answer.error = std::move(*gone);
      return Finish(std::move(pending), std::move(answer));
    }
  }
  // What a script changes is tagged as a script's (change_origin.h), so that what tells the person's gestures apart sees it.
  std::optional<ScopedChangeOrigin> origin;
  if (verb->kind == control::VerbKind::kWrite) origin.emplace(ChangeActor::kScript, "cli");

  if (facts) {
    const bool sessions = pages_.size() > 0;
    answer = control::RunAction(request, ListContextFor(pending), pending.window, *facts, *host_, &pending.acted, control::HeldWords(pending.words));
    // With no session too: what is over now is applied now, and not to a session that holds the tab by the time the rest is.
    EndSessions(control::NoteCloses(pages_, pending.acted));
    if (sessions) ShowSessions();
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
    // The core refuses these before anyone is asked, and this does not trust that it was asked: no script closes a tab by running a command.
    if (control::NotForScriptsToRun(id)) {
      answer.error = control::NotForScripts(id);
    } else if (std::optional<control::Error> refused = host_->RunRefusal(pending.window, id)) {
      answer.error = std::move(*refused);
    } else if (std::optional<control::Error> failed = control::RunError(host_->RunCommand(pending.window, id), id)) {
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
  } else if (request.verb == "mode.list" || request.verb == "mode.set") {
    answer = AnswerModes(request);
  } else if (request.verb == "theme.check" || request.verb == "theme.render") {
    // The pass the browser runs for a reload or a theme change, for files the person named in local/themed.toml: the capability is config.reload's. The arguments are the
    // verb's own (a template), and a Replace is not one.
    std::string only;
    const control::Json* named = request.args.is_object() ? request.args.Get("template") : nullptr;
    if (named && named->is_string()) only = named->as_string();
    const bool check = request.verb == "theme.check";  // before `pending` is moved: `request` is part of it
    host_->RenderThemes(check, only, base::BindOnce(&ControlDispatcher::ThemeRendered, weak_.GetWeakPtr(), std::move(pending)));
    return;
  } else if (request.verb == "theme.look") {
    return StartLook(std::move(pending));
  } else if (request.verb == "mods.list") {
    std::string folder;
    if (const std::optional<std::vector<control::ModFacts>> mods = host_->ModStates(pending.profile_dir, &folder)) {
      answer.ok = true;
      answer.data = control::ModsListData(folder, *mods);
    } else {
      answer.error = control::MakeError(control::ErrorCode::kNotFound, "This Profile runs no mods.");
    }
  } else if (request.verb == "mods.add" || request.verb == "mods.update") {
    const bool update = request.verb == "mods.update";
    const std::string named = request.args.Get(update ? "id" : "source")->as_string();
    host_->AddMod(update ? std::string() : named, update ? named : std::string(), base::BindOnce(&ControlDispatcher::ModAddDone, weak_.GetWeakPtr(), std::move(pending)));
    return;
  } else {
    answer.error = control::NotBuiltYet(*verb);
  }
  Finish(std::move(pending), std::move(answer));
}

std::optional<control::Error> ControlDispatcher::PlaceFilm(Pending& pending, std::string* live) {
  const control::Request& request = *pending.call.line.request;
  control::BrowsingFacts facts;
  if (std::optional<control::Error> nowhere = Place(request, pending.profile_dir, &pending.place, &facts)) return nowhere;
  const control::PageSession* const session = pages_.Find(pending.place, request.session);
  const control::SessionTab* const tab = session ? session->Active() : nullptr;
  *live = tab ? tab->live : std::string();
  pending.of_session = session ? session->name : std::string();
  pending.about = session ? session->holder() : std::string();
  if (!control::IsIsolatedPlace(pending.place)) return std::nullopt;
  // The pages of a throwaway session are the script's own. Never the person's instead, when it has none to show.
  if (!tab) return control::RecordError("no_window", {});
  pending.capability = "page.isolated";
  return std::nullopt;
}

void ControlDispatcher::RunRecord(Pending pending) {
  control::RecordAsk ask = control::ReadRecordAsk(*pending.call.line.request);
  control::Reply answer;
  answer.id = pending.call.line.id;
  if (ask.what == control::RecordAsk::What::kStart) {
    const std::string allowed = pending.capability;
    std::string live;
    std::optional<control::Error> nowhere = PlaceFilm(pending, &live);
    // The session may have changed while the call waited: what was allowed for one's own pages is not for the person's.
    if (!nowhere && allowed == "page.isolated" && !control::IsIsolatedPlace(pending.place)) nowhere = NotTheSession();
    if (nowhere) {
      answer.error = std::move(*nowhere);
      return Finish(std::move(pending), std::move(answer));
    }
    ask.profile_dir = pending.place;
    ask.live = live;
  }
  // A caller that leaves changes nothing: the film goes on, and a video that is being made is kept.
  if (ask.what == control::RecordAsk::What::kStart && !host_->ScriptFilms()) {
    film_run_ = control::RunOf(*pending.call.line.request, pending.call.pid);
    film_session_ = pending.about;
  }
  host_->Record(std::move(ask), base::BindOnce(&ControlDispatcher::RecordDone, weak_.GetWeakPtr(), std::move(pending)));
}

void ControlDispatcher::RecordDone(Pending pending, std::optional<control::Error> error, control::Json data) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  control::Reply answer;
  answer.id = pending.call.line.id;
  if (error) {
    answer.error = std::move(*error);
  } else {
    answer.ok = true;
    answer.data = std::move(data);
  }
  Finish(std::move(pending), std::move(answer));
}

void ControlHost::Record(control::RecordAsk, base::OnceCallback<void(std::optional<control::Error>, control::Json)> done) {
  std::move(done).Run(control::RecordError("unsupported", {}), control::Json());
}

bool ControlHost::StopScriptFilm() { return false; }

bool ControlHost::ScriptFilms() { return false; }

control::Reply ControlDispatcher::AnswerModes(const control::Request& request) {
  control::Reply answer;
  answer.id = request.id;
  if (!config_) {
    answer.error = control::MakeError(control::ErrorCode::kInternal, "This Crescent has no config service to read the modes with.");
    return answer;
  }
  const std::string before = config_->active_mode_id();
  if (request.verb == "mode.set") {
    const std::string mode = request.args.Get("mode")->as_string();
    switch (config_->SwitchMode(mode)) {
      case ConfigService::ModeSwitch::kSwitched:
        break;
      case ConfigService::ModeSwitch::kSafeMode:
        answer.error = control::MakeError(control::ErrorCode::kNotFound, "Crescent is in safe mode, where no mode is read.");
        return answer;
      case ConfigService::ModeSwitch::kDoesNotRead:
        answer.error = control::MakeError(control::ErrorCode::kMalformedValue, config::ModeFileName(mode) + " does not read. `crescent config check` says why.");
        return answer;
      case ConfigService::ModeSwitch::kMissing:
        answer.error = control::MakeError(control::ErrorCode::kNotFound, "There is no mode " + mode + ". `crescent mode list` lists them.");
        return answer;
    }
  }
  answer.ok = true;
  answer.data = control::ModesData(config_->modes(), config_->active_mode_id(), config_->safe_mode_on());
  if (request.verb == "mode.set") answer.data.Set("changed", config_->active_mode_id() != before);
  return answer;
}

void ControlDispatcher::ModAddDone(Pending pending, std::string error, control::ModAdded added) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  control::Reply answer;
  answer.id = pending.call.line.id;
  if (error.empty()) {
    answer.ok = true;
    answer.data = control::ModsAddData(added);
  } else {
    answer.error = control::MakeError(control::ErrorCode::kNotFound, error);
  }
  Finish(std::move(pending), std::move(answer));
}

void ControlDispatcher::StartLook(Pending pending) {
  if (look_ || looks_out_ >= kMostLooks) {
    control::Reply answer;
    answer.id = pending.call.line.id;
    answer.error = control::MakeError(control::ErrorCode::kBusy, look_ ? "Another look at a theme is being drawn. Ask again when it is done."
                                                                      : "Crescent still waits for the files of themes that were asked for before. Ask again later.");
    return Finish(std::move(pending), std::move(answer));
  }
  // A caller that leaves is heard of (ConnectionClosed).
  if (pending.call.hold) pending.call.hold.Run(std::string());
  look_ = std::move(pending);
  const base::TimeDelta rested = base::TimeTicks::Now() - look_ended_;
  if (look_ended_.is_null() || rested >= kLookRest) return BeginLook();
  look_rest_.Start(FROM_HERE, kLookRest - rested, base::BindOnce(&ControlDispatcher::BeginLook, weak_.GetWeakPtr()));
}

void ControlDispatcher::BeginLook() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!look_) return;
  const uint64_t number = ++look_number_;
  ++looks_out_;
  look_stop_ = base::MakeRefCounted<ControlHost::LookStop>();
  look_timer_.Start(FROM_HERE, look_limit_,
                    base::BindOnce(&ControlDispatcher::EndLook, weak_.GetWeakPtr(),
                                   control::MakeError(control::ErrorCode::kTimeout, "The theme was not drawn in time.")));
  const std::string id = look_->call.line.request->args.Get("theme")->as_string();
  host_->LookAtTheme(id, look_stop_, base::BindOnce(&ControlDispatcher::LookDone, weak_.GetWeakPtr(), number));
}

void ControlDispatcher::LookDone(uint64_t number, std::optional<control::Error> error, control::ThemeLook look) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  --looks_out_;
  if (!look_ || !look_stop_ || number != look_number_) return;  // one that was given up: its caller has had an answer, and who waits now waits for another
  look_ended_ = base::TimeTicks::Now();
  look_stop_.reset();
  look_timer_.Stop();
  Pending pending = std::move(*look_);
  look_.reset();
  control::Reply answer;
  answer.id = pending.call.line.id;
  if (!error) error = control::LookRefused(look);
  if (error) {
    answer.error = std::move(*error);
  } else {
    answer.ok = true;
    answer.data = control::ThemeLookData(look);
  }
  Finish(std::move(pending), std::move(answer));
}

void ControlDispatcher::EndLook(control::Error error) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  look_rest_.Stop();
  look_timer_.Stop();
  if (look_stop_) {
    look_stop_->data.Set();
    look_stop_.reset();
    look_ended_ = base::TimeTicks::Now();
  }
  if (!look_) return;
  Pending pending = std::move(*look_);
  look_.reset();
  control::Reply answer;
  answer.id = pending.call.line.id;
  answer.error = std::move(error);
  Finish(std::move(pending), std::move(answer));
}

void ControlHost::LookAtTheme(const std::string&, scoped_refptr<LookStop>, base::OnceCallback<void(std::optional<control::Error>, control::ThemeLook)> done) {
  std::move(done).Run(control::MakeError(control::ErrorCode::kInternal, "This Crescent cannot draw a theme."), control::ThemeLook());
}

void ControlHost::AddMod(const std::string&, const std::string&, base::OnceCallback<void(std::string, control::ModAdded)> done) {
  std::move(done).Run("This Crescent cannot add mods.", control::ModAdded());
}

std::optional<std::vector<control::ModFacts>> ControlHost::ModStates(const std::string&, std::string*) { return std::nullopt; }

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
  control::Ask read = AskFor(pending);
  read.capability = "tabs.read";
  context.may_read = grants_->gate().Holds(read);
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
    answer.data = control::ReloadData(config_->config_folder().AsUTF8Unsafe(), config_->folder_error(), config_->folder_exists(), config_->statuses(),
                                      config_->status_line());
  } else {
    answer.error = control::MakeError(control::ErrorCode::kInternal, "Crescent is quitting.");
  }
  Finish(std::move(pending), std::move(answer));
}

void ControlDispatcher::ThemeRendered(Pending pending, std::optional<config::ThemedStatus> status) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  control::Reply answer;
  answer.id = pending.call.line.id;
  if (status) {
    answer.ok = true;
    answer.data = control::ThemedData(*status);
  } else {
    answer.error = control::MakeError(control::ErrorCode::kInternal, "This Crescent has no theme templates running yet: it has no window to take a look from.");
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
  // By its name too: a call may have been refused before its place was looked for, or because the session had ended.
  const std::optional<control::Request>& asked = pending.call.line.request;
  const std::string name = asked && control::IsPageVerb(asked->verb) ? asked->session : pending.of_session;
  context.throwaway = control::IsIsolatedPlace(pending.place) || (!name.empty() && pages_.IsThrowaway(pending.profile_dir, name));
  context.tab = pending.acted.tab;
  context.session = pending.of_session;
  context.ids = pending.acted.ids;
  context.page_address = pending.acted.page_address;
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

control::Ask ControlDispatcher::AskFor(const Pending& pending) const {
  // Every caller of this channel is the person's own scripts: a chat's secret is not verified yet.
  return control::Ask{"script:cli", pending.call.connection, pending.capability, pending.profile_dir, pending.session, pending.about};
}

control::PageReads ControlDispatcher::ReadsFor(const Pending& pending) const {
  control::Ask ask = AskFor(pending);
  control::PageReads reads;
  if (control::IsIsolatedPlace(pending.place)) {
    // Its pages are the script's own.
    reads.tabs = true;
    reads.site = [](const std::string&) { return true; };
    return reads;
  }
  ask.capability = "tabs.read";
  reads.tabs = grants_->gate().Use(ask, NowMs());
  // A site's grant that shows something is in use: its idle time starts again.
  reads.site = [gate = &grants_->gate(), ask, now = NowMs()](const std::string& site) mutable {
    ask.capability = "page.read:" + site;
    return gate->Use(ask, now);
  };
  return reads;
}

control::BrowsingFacts ControlDispatcher::Look(const std::string& profile_dir) {
  control::BrowsingFacts facts = host_->Browsing(profile_dir, /*settle_pins=*/true);
  // Across every Profile, and whichever window is in front: a Guest window can be raised without being activated.
  facts.private_window_open = control::PrivateWindowOpen(host_->Windows());
  EndSessions(control::SweepSessions(pages_, profile_dir, facts, *host_, NowMs()));
  ShowSessions();
  return facts;
}

std::optional<control::Error> ControlDispatcher::Place(const control::Request& request,
                                                       const std::string& profile_dir,
                                                       std::string* place,
                                                       control::BrowsingFacts* facts) {
  control::PagePlace now = control::ChoosePlace(request, profile_dir, pages_);
  if (now.error) return std::move(now.error);
  *facts = Look(now.dir);
  // The look ends the sessions that ran out or have no tab left, and this may have been one.
  control::PagePlace after = control::ChoosePlace(request, profile_dir, pages_);
  if (after.error) return std::move(after.error);
  if (after.dir != now.dir) *facts = Look(after.dir);
  *place = std::move(after.dir);
  return std::nullopt;
}

control::PagePlan ControlDispatcher::PlanPage(Pending& pending, const control::BrowsingFacts& facts) {
  control::PagePlan plan = control::PlanPageVerb(*pending.call.line.request, pending.place, facts, pages_, *host_);
  pending.capability = plan.capability;
  pending.session = plan.holder;
  pending.about = plan.about;
  pending.title = plan.title;
  pending.acted.tab = plan.tab;
  // An act names its site in the log only once it was allowed (StartRead).
  if (!control::IsActVerb(pending.call.line.request->verb)) pending.acted.page_address = plan.address;
  return plan;
}

void ControlDispatcher::RunPage(Pending pending) {
  const control::Request& request = *pending.call.line.request;
  // What the person was asked for, when they were.
  const control::Ask allowed = AskFor(pending);
  const bool adopt = request.verb == "tab.adopt";
  control::Reply answer;
  answer.id = pending.call.line.id;
  control::BrowsingFacts facts;
  std::optional<control::Error> nowhere = Place(request, pending.profile_dir, &pending.place, &facts);
  // A call that waited was for the person's own Profile: a throwaway session never waits.
  if (!nowhere && (pending.prompted || pending.waited) && control::IsIsolatedPlace(pending.place)) nowhere = NotTheSession();
  if (nowhere) {
    if (adopt) grants_->gate().Spend(allowed);
    answer.error = std::move(*nowhere);
    return Finish(std::move(pending), std::move(answer));
  }
  control::PagePlan plan = PlanPage(pending, facts);
  // The person answered about one tab of one session: nothing is done to another.
  if (pending.prompted) plan.error = control::CheckAsked(pending.asked_about, plan);
  // And one that only waited for the stored grants acts on the session and tab it was sent for.
  else if (pending.waited) plan.error = control::CheckWaited(pending.asked_about, plan);
  if (plan.error) {
    if (adopt) grants_->gate().Spend(allowed);
    answer.error = std::move(*plan.error);
    return Finish(std::move(pending), std::move(answer));
  }
  // What it needs now is still allowed: the tab may show another site, and a grant may have ended.
  if (!GrantedToAll(pending.capability) && !grants_->gate().Use(AskFor(pending), NowMs())) {
    if (adopt) grants_->gate().Spend(allowed);
    if (pending.prompted) return Refuse(std::move(pending), control::GrantRefusal::kChanged);
    pending.asked_about = plan.target;
    return Await(std::move(pending));
  }

  std::optional<ScopedChangeOrigin> origin;
  if (control::FindVerb(request.verb)->kind == control::VerbKind::kWrite) origin.emplace(ChangeActor::kScript, "cli");
  control::PageResult result =
      control::RunPageVerb(request, plan, pending.place, facts, pages_, *host_, *host_, ReadsFor(pending), NowMs(), &pending.acted);
  // A tab is handed over once for each time the person allows it.
  if (adopt) grants_->gate().Spend(allowed);
  // The session is this run's when the call showed its secret, or started it.
  if (const control::PageSession* const used = pages_.Find(pending.place, request.session); used && (pending.about.empty() || pending.session == used->holder())) {
    runs_.Used(used->holder(), control::RunOf(request, pending.call.pid));
  }
  EndSessions(result.ended);
  ShowSessions();
  if (result.read && result.reply.ok) return StartRead(std::move(pending), std::move(result.reply), std::move(*result.read));
  if (!result.reply.ok || !result.navigate) return Finish(std::move(pending), std::move(result.reply));

  const uint64_t ticket = ++last_ticket_;
  Navigating loading;
  loading.pending = std::move(pending);
  loading.reply = std::move(result.reply);
  loading.live = result.navigate->live;
  if (const control::PageSession* const holder = pages_.HolderOf(loading.live)) loading.serial = holder->serial;
  navigating_.emplace(ticket, std::move(loading));
  host_->Navigate(std::move(*result.navigate), base::BindPostTaskToCurrentDefault(base::BindOnce(&ControlDispatcher::Navigated, weak_.GetWeakPtr(), ticket)));
}

void ControlDispatcher::Navigated(uint64_t ticket, control::NavigationResult result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = navigating_.find(ticket);
  if (found == navigating_.end()) return;  // its connection closed
  Navigating loaded = std::move(found->second);
  navigating_.erase(found);
  // The page was asked to go somewhere: what a snapshot held of the one it was on ends here, whatever the browser says of its documents.
  pages_.DropRefs(loaded.live);
  const std::optional<control::PageTabFacts> now = host_->PageTab(loaded.pending.place, loaded.live);
  // What the page did is the session's to hear only while the tab is there and still its own.
  const control::PageSession* const holder = pages_.HolderOf(loaded.live);
  if (!now && !host_->TabAway(loaded.pending.place, loaded.live)) {
    result.outcome = control::NavigationOutcome::kGone;
  } else if (!holder || holder->serial != loaded.serial) {
    result.outcome = control::NavigationOutcome::kReleased;
  }
  // The log says where the tab is when no page came with the result; the reply describes only the page that did.
  if (now) loaded.pending.acted.page_address = now->url;
  control::Reply answer = control::FinishNavigation(std::move(loaded.reply), result, ReadsFor(loaded.pending), &loaded.pending.acted);
  Finish(std::move(loaded.pending), std::move(answer));
}

void ControlDispatcher::StartRead(Pending pending, control::Reply reply, control::ReadJob job) {
  const uint64_t ticket = ++last_ticket_;
  base::WeakPtr<ControlDispatcher> weak = weak_.GetWeakPtr();
  // A client that leaves while its page is read has given up: its connection is watched until the reply, and its close cancels the read (ConnectionClosed).
  if (pending.call.hold) pending.call.hold.Run(std::string());
  // The log keeps the site that was allowed as the call began, not where the page goes while it is read.
  if (!job.site.empty()) pending.acted.page_address = job.site;
  // Whether the session still holds the tab with the document the read began in: asked before each step of the read.
  if (!job.live.empty()) {
    job.document_holds = [weak, live = job.live, session = job.session, document = job.document] {
      const ControlDispatcher* const self = weak.get();
      return self && self->HoldsDocument(live, session, document);
    };
  }
  // An act asks before each input whether what allowed it is still held.
  if (control::IsActVerb(job.verb)) {
    job.allowed = [weak, ask = AskFor(pending)] {
      ControlDispatcher* const self = weak.get();
      return self && (GrantedToAll(ask.capability) || self->grants_->gate().Use(ask, self->NowMs()));
    };
  }
  Reading reading;
  reading.pending = std::move(pending);
  reading.reply = std::move(reply);
  reading.job = job;
  Reading& held = reading_.emplace(ticket, std::move(reading)).first->second;
  // The reader says nothing during Start, so the entry is there when it does.
  held.reader = control::PageReader::Start(*host_, *host_, std::move(job), [weak, ticket](control::ReadOutcome outcome) {
    if (ControlDispatcher* const self = weak.get()) self->Read(ticket, std::move(outcome));
  });
}

void ControlDispatcher::Read(uint64_t ticket, control::ReadOutcome outcome) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = reading_.find(ticket);
  if (found == reading_.end()) return;  // stopped, or its connection closed
  Reading done = std::move(found->second);
  reading_.erase(found);
  const std::optional<control::PageTabFacts> now = done.job.live.empty() ? std::nullopt : host_->PageTab(done.pending.place, done.job.live);
  // The log keeps the site that was allowed (set when the read began), whatever address the tab has now.
  control::Reply answer = control::FinishRead(std::move(done.reply), std::move(outcome), done.job, pages_, now ? &now->site : nullptr);
  Finish(std::move(done.pending), std::move(answer));
}

// Told from inside whatever changed the grants, which may be in the middle of its own work: the acts are looked at from a task.
void ControlDispatcher::GrantsChanged() {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ControlDispatcher::CheckActs, weak_.GetWeakPtr()));
}

void ControlDispatcher::CheckActs() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A reader that ends takes itself out of reading_.
  std::vector<std::shared_ptr<control::PageReader>> readers;
  for (const auto& [ticket, reading] : reading_) {
    if (reading.reader) readers.push_back(reading.reader);
  }
  for (const std::shared_ptr<control::PageReader>& reader : readers) reader->CheckAllowed();
}

bool ControlDispatcher::HoldsDocument(const std::string& live, uint64_t session, uint64_t document) const {
  return pages_.Holds(live, session, document);
}

void ControlDispatcher::CancelReads(const std::function<bool(const Reading&)>& which, const control::Error& error) {
  std::vector<Reading> stopped;
  for (auto at = reading_.begin(); at != reading_.end();) {
    if (!which(at->second)) {
      ++at;
      continue;
    }
    stopped.push_back(std::move(at->second));
    at = reading_.erase(at);
  }
  for (Reading& one : stopped) {
    if (one.reader) one.reader->Cancel();
    control::Reply answer;
    answer.id = one.pending.call.line.id;
    answer.error = error;
    Finish(std::move(one.pending), std::move(answer));
  }
}

void ControlDispatcher::NewDocument(const std::string& live) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  pages_.DropRefs(live);
}

std::optional<control::Error> ControlDispatcher::UseSessions(Pending& pending) {
  control::Request& request = *pending.call.line.request;
  if (request.verb != "pin" && request.verb != "pins.move" && !request.verb.starts_with("tabs.")) return std::nullopt;
  if (pages_.size()) Look(pending.profile_dir);
  bool opened = false;
  if (std::optional<control::Error> error = control::UseSessionTabs(request, pending.profile_dir, pages_, &opened, &pending.words)) return error;
  if (!pending.words.empty()) pending.of_session = request.session;
  // Pinning a tab the session opened itself needs no more than adding a pin does.
  if (opened) pending.capability = std::string(control::CapabilityToPinTab(true));
  return std::nullopt;
}

void ControlDispatcher::EndSessions(const std::vector<std::string>& holders) {
  std::vector<Pending> refused;
  bool asks_gone = false;
  for (const std::string& holder : holders) {
    runs_.SessionEnded(holder);
    // A film that began in it would go on with whatever page shows next, and that is the person's.
    if (!film_session_.empty() && film_session_ == holder) {
      host_->StopScriptFilm();
      film_session_.clear();
    }
    // What still waits for the stored grants would be planned again once they are read, and make the session anew.
    for (auto at = loading_.begin(); at != loading_.end();) {
      if (at->second.about != holder) {
        ++at;
        continue;
      }
      refused.push_back(std::move(at->second));
      at = loading_.erase(at);
    }
    for (const uint64_t ticket : grants_->gate().EndSession(holder)) {
      asks_gone |= asks_.erase(ticket) > 0;
      const auto held = waiting_.find(ticket);
      if (held == waiting_.end()) continue;
      refused.push_back(std::move(held->second));
      waiting_.erase(held);
    }
  }
  if (!holders.empty()) grants_->NotifyChanged();
  // The question on screen may be one that went, also one no client waits on: it is taken down, and the next one is put. In a task of its own, as this runs
  // inside the looks of an answer.
  if (asks_gone) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ControlDispatcher::ShowNext, weak_.GetWeakPtr()));
  }
  for (Pending& pending : refused) {
    control::Reply answer;
    answer.id = pending.call.line.id;
    answer.error = control::MakeError(control::ErrorCode::kTabGone, "The session this was asked for has ended. Nothing was done.");
    pending.asked = answer.error.code;
    Finish(std::move(pending), std::move(answer));
  }
}

void ControlDispatcher::ShowSessions() {
  host_->ShowSessions(pages_.Controlled(), pages_.size(), pages_.IsolatedPlaces());
  if (!pages_.size()) {
    sweep_.Stop();
  } else if (!sweep_.IsRunning()) {
    sweep_.Start(FROM_HERE, kSessionSweep, base::BindRepeating(&ControlDispatcher::SweepIdle, weak_.GetWeakPtr()));
  }
}

void ControlDispatcher::SweepIdle() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  grants_->gate().Expire(NowMs());
  EndSessions(pages_.Expire(NowMs()));
  ShowSessions();
  ShowNext();
}

void ControlDispatcher::StopTab(const std::string& live, const std::string& site) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const control::PageSession* const session = pages_.HolderOf(live);
  if (!session) return;
  const std::string profile_dir = session->profile_dir;
  const std::string name = session->name;
  if (film_session_ == session->holder()) host_->StopScriptFilm();
  // Its tabs have no other session to go to, and nothing in them is the person's to keep: Stop on one ends it all.
  if (session->isolated()) return EndThrowaway(profile_dir);
  if (!site.empty()) {
    grants_->gate().EndSessionSite(session->holder(), site);
    grants_->NotifyChanged();
  }
  pages_.Remove(live, control::LetGo::kTakenBack);
  CancelSession(profile_dir, name);
  ShowSessions();
  ShowNext();
}

void ControlDispatcher::EndThrowaway(const std::string& place) {
  const control::PageSession* const session = pages_.InPlace(place);
  if (!session) return;
  const std::string name = session->name;
  const std::string ended = pages_.End(place, name);
  CancelSession(control::OwnerOf(place), name);
  EndSessions({ended});
  ShowSessions();
  ShowNext();
}

void ControlDispatcher::ThrowawayChanged(const std::string& place, bool open) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!pages_.InPlace(place)) return;
  if (!open) return EndThrowaway(place);
  Look(place);
  ShowNext();
}

bool ControlDispatcher::MayTakeOpened(const std::string& from) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return pages_.MayAddOpened(from);
}

bool ControlDispatcher::TakeOpened(const std::string& from, const std::string& live, const std::string& identity) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (pages_.AddOpened(from, live, identity) == 0) return false;
  ShowSessions();
  return true;
}

void ControlDispatcher::CancelSession(const std::string& profile_dir, const std::string& name) {
  const auto of_it = [&](const Pending& pending) { return pending.profile_dir == profile_dir && pending.of_session == name; };
  // All are taken out before any is answered.
  std::vector<Pending> refused;
  for (auto at = loading_.begin(); at != loading_.end();) {
    if (!of_it(at->second)) {
      ++at;
      continue;
    }
    refused.push_back(std::move(at->second));
    at = loading_.erase(at);
  }
  // By what was asked, so that the prompt of a client that would not wait goes too.
  for (auto at = asks_.begin(); at != asks_.end();) {
    if (at->second.profile_dir != profile_dir || at->second.of_session != name) {
      ++at;
      continue;
    }
    grants_->gate().Withdraw(at->first);
    if (const auto held = waiting_.find(at->first); held != waiting_.end()) {
      refused.push_back(std::move(held->second));
      waiting_.erase(held);
    }
    at = asks_.erase(at);
  }
  std::vector<Navigating> loads;
  for (auto at = navigating_.begin(); at != navigating_.end();) {
    if (!of_it(at->second.pending)) {
      ++at;
      continue;
    }
    loads.push_back(std::move(at->second));
    at = navigating_.erase(at);
  }
  for (Pending& pending : refused) Refuse(std::move(pending), control::GrantRefusal::kStopped);
  CancelReads([&](const Reading& reading) { return of_it(reading.pending); }, control::MakeError(control::ErrorCode::kTabGone, "The tab was taken from the script. Nothing more was read or done."));
  for (Navigating& one : loads) {
    control::NavigationResult stopped;
    stopped.outcome = control::NavigationOutcome::kStopped;
    control::Reply answer =
        control::FinishNavigation(std::move(one.reply), stopped, control::PageReads(), &one.pending.acted);
    Finish(std::move(one.pending), std::move(answer));
  }
}

void ControlDispatcher::StopSessions() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // Now, not when the connections have closed: an answer or a page's end that is on its way finds nothing to act for.
  std::map<uint64_t, Pending> loading;
  loading.swap(loading_);
  asks_.clear();
  // What was allowed once or for a session ends here, with what waits to be asked. "Until I quit" is the person's, for the launch.
  grants_->gate().StopAll();
  grants_->NotifyChanged();
  std::map<uint64_t, Pending> held;
  held.swap(waiting_);
  std::map<uint64_t, Navigating> loads;
  loads.swap(navigating_);
  for (auto& [ticket, pending] : loading) Abandon(std::move(pending));
  for (auto& [ticket, pending] : held) Abandon(std::move(pending));
  for (auto& [ticket, one] : loads) Finish(std::move(one.pending), std::move(one.reply));
  CancelReads([](const Reading&) { return true; }, control::MakeError(control::ErrorCode::kTabGone, "The scripts were stopped. Nothing more was read or done."));
  EndLook(control::MakeError(control::ErrorCode::kConnectionLost, "The scripts were stopped before the theme was drawn."));
  host_->StopScriptFilm();
  EndSessions(pages_.EndAll());
  ShowSessions();
  ShowNext();
}

ControlDispatcher::RunStopped::RunStopped() = default;
ControlDispatcher::RunStopped::RunStopped(RunStopped&&) = default;
ControlDispatcher::RunStopped::~RunStopped() = default;

ControlDispatcher::RunStopped ControlDispatcher::StopRun(const control::ScriptRun& run) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  RunStopped stopped;
  stopped.connections = runs_.ConnectionsOf(run);
  if (film_run_ == run) stopped.film = host_->StopScriptFilm();
  for (const std::string& holder : runs_.SessionsOf(run)) {
    const control::PageSession* const session = pages_.ByHolder(holder);
    if (!session) continue;
    ++stopped.sessions;
    const std::string place = session->profile_dir;
    const std::string name = session->name;
    // The session first: what CancelSession answers must find none to go on in.
    pages_.End(place, name);
    CancelSession(control::OwnerOf(place), name);
    EndSessions({holder});
  }
  for (const std::string& connection : stopped.connections) ConnectionClosed(connection);
  ShowSessions();
  ShowNext();
  return stopped;
}

}  // namespace crescent
