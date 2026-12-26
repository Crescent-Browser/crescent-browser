// Copyright 2026 Crescent Authors. MIT License.
// plan_end_engine.h. Every decision is plan_end_policy.h's; this file is the order things are done in, the answers read and what is written down between them.
//
// What is written down (Host::Save), one record for each account: the last answer as it came, the library's id on Crescent Cloud, the wish to cancel, why a move by itself waits for the
// person, and the move whose end is still to be acted on. All of it can be lost: the answer is read again, a choice is made again, and at worst a move the person had cancelled is started once more.
#include "crescent/plan_end_engine.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "native/core/sync/json.h"

namespace crescent::plan_end {
namespace {

using crescent::sync::Json;

const Json& At(const Json& object, const char* key) {
  static const Json none;
  const Json* value = object.is_object() ? object.Get(key) : nullptr;
  return value ? *value : none;
}
std::string Str(const Json& object, const char* key) {
  const Json& value = At(object, key);
  return value.is_string() ? value.as_string() : std::string();
}
int64_t Int(const Json& object, const char* key) {
  const Json& value = At(object, key);
  return value.is_int() ? value.as_int() : 0;
}
bool True(const Json& object, const char* key) {
  const Json& value = At(object, key);
  return value.is_bool() && value.as_bool();
}
// `text` as an object, null for anything else. Keys a later service adds are read past.
Json ObjectOf(const std::string& text) {
  try {
    crescent::sync::ParseOptions options;
    options.strict_keys = false;
    Json value = crescent::sync::ParseJson(text, options);
    if (value.is_object()) return value;
  } catch (const crescent::sync::ProtocolError&) {
  }
  return Json();
}
std::string Text(const Json& value) {
  try {
    return crescent::sync::CanonicalJson(value);
  } catch (const crescent::sync::ProtocolError&) {
    return std::string();
  }
}
Json Object(std::initializer_list<std::pair<const char*, Json>> members) {
  Json object = Json::MakeObject();
  for (const auto& [key, value] : members) object.Set(key, value);
  return object;
}
bool NullOrString(const Json& value) { return value.is_null() || value.is_string(); }

// The kind of computer this is, as the service lists it to the person who chooses one (plan_end_text.h: KindText).
#if defined(_WIN32)
constexpr char kPlatform[] = "windows";
#else
constexpr char kPlatform[] = "macos";
#endif

std::optional<Status> StatusOf(const Json& o) {
  const Json& version = At(o, "choiceVersion");
  const Json& moving = At(o, "moving");
  // What is acted on has to be whole.
  if (!At(o, "phase").is_string() || !At(o, "action").is_string() || !At(o, "block").is_bool() || !version.is_int() || version.as_int() < 0 || !NullOrString(At(o, "thisComputer")) ||
      !(moving.is_null() || (moving.is_object() && At(moving, "direction").is_string() && At(moving, "stopping").is_bool() && NullOrString(At(moving, "computer"))))) {
    return std::nullopt;
  }
  Status s;
  s.phase = Str(o, "phase");
  s.reason = Str(o, "reason");
  s.hosted = True(o, "hosted");
  s.ends_at = Int(o, "endsAt");
  s.delete_at = Int(o, "deleteAt");
  s.choice_version = version.as_int();
  if (const Json& t = At(o, "target"); t.is_object()) {
    s.target = Target{Str(t, "id"), Str(t, "name"), Str(t, "platform"), Str(t, "chosenBy"), Int(t, "chosenAt"), True(t, "signedIn")};
  }
  if (moving.is_object()) {
    s.moving = Moving{Str(moving, "computer"), Str(moving, "direction"), True(moving, "automatic"), True(moving, "pending"), True(moving, "stopping"), Str(moving, "conflict")};
  }
  if (const Json& m = At(o, "movedTo"); m.is_object()) s.moved_to = MovedTo{Str(m, "id"), Str(m, "name"), Int(m, "at")};
  if (const Json& h = At(o, "hub"); h.is_object()) s.hub = HubComputer{Str(h, "id"), Str(h, "name")};
  if (const Json& z = At(o, "size"); z.is_object()) s.size = Size{Int(z, "bytes"), Int(z, "needBytes"), Int(z, "at")};
  if (const Json& p = At(o, "problem"); p.is_object()) {
    const Json& c = At(p, "computer");
    s.problem = Problem{Str(p, "reason"), Str(c, "id"), Str(c, "name"), Str(c, "platform"), Int(p, "needBytes"), Int(p, "freeBytes"), Int(p, "at"), True(p, "later")};
  }
  if (const Json& list = At(o, "computers"); list.is_array()) {
    for (const Json& c : list.items()) {
      if (Str(c, "id").empty()) continue;
      s.computers.push_back({Str(c, "id"), Str(c, "name"), Str(c, "platform"), Int(c, "lastSeenAt"), True(c, "syncsWithCloud"), True(c, "eligible")});
    }
  }
  s.suggested = Str(o, "suggested");
  s.retirement_conflict = Str(o, "retirementConflict");
  s.this_computer = Str(o, "thisComputer");
  s.action = Str(o, "action");
  s.block = True(o, "block");
  s.can_claim = True(o, "canClaim");
  s.computer_session_required = True(o, "computerSessionRequired");
  return s;
}

// Ids, codes and numbers: never a computer's name.
Json StatusTrace(const Status& s, const char* from) {
  Json computers = Json::MakeArray();
  for (const Computer& c : s.computers) computers.Push(Object({{"id", c.id}, {"eligible", c.eligible}, {"syncsWithCloud", c.syncs_with_cloud}}));
  return Object({{"event", "status"},
                 {"from", from},
                 {"phase", s.phase},
                 {"action", s.action},
                 {"block", s.block},
                 {"choiceVersion", s.choice_version},
                 {"thisComputer", s.this_computer},
                 {"target", s.target ? s.target->id : std::string()},
                 {"mover", s.moving ? s.moving->computer : std::string()},
                 {"direction", s.moving ? s.moving->direction : std::string()},
                 {"stopping", s.moving && s.moving->stopping},
                 {"canClaim", s.can_claim},
                 {"needBytes", s.problem ? s.problem->need_bytes : int64_t{0}},
                 {"freeBytes", s.problem ? s.problem->free_bytes : int64_t{0}},
                 {"later", s.problem && s.problem->later},
                 {"computers", computers}});
}

// ---- What is written down ----
using Records = std::vector<std::pair<std::string, Memory>>;

Records ReadRecords(const std::string& text) {
  Records records;
  const Json all = ObjectOf(text);
  const Json& list = At(all, "accounts");
  if (!list.is_array()) return records;
  for (const Json& one : list.items()) {
    const std::string id = Str(one, "id");
    if (id.empty()) continue;
    Memory m;
    m.status = Str(one, "status");
    m.vault = Str(one, "vault");
    m.wish = Str(one, "wish");
    m.hold = {Str(At(one, "hold"), "code"), Str(At(one, "hold"), "direction"), Int(At(one, "hold"), "chosenAt")};
    m.watching = Str(one, "watching");
    m.our_cancel = Str(one, "ourCancel");
    records.emplace_back(id, std::move(m));
  }
  return records;
}
std::string WriteRecords(const Records& records) {
  Json list = Json::MakeArray();
  for (const auto& [id, m] : records) {
    Json one = Object({{"id", id}});
    if (!m.status.empty()) one.Set("status", m.status);
    if (!m.vault.empty()) one.Set("vault", m.vault);
    if (!m.wish.empty()) one.Set("wish", m.wish);
    if (!m.hold.direction.empty()) one.Set("hold", Object({{"code", m.hold.code}, {"direction", m.hold.direction}, {"chosenAt", m.hold.chosen_at}}));
    if (!m.watching.empty()) one.Set("watching", m.watching);
    if (!m.our_cancel.empty()) one.Set("ourCancel", m.our_cancel);
    list.Push(std::move(one));
  }
  return Text(Object({{"accounts", list}}));
}

constexpr int64_t kReportAgainMs = 5 * 60 * 1000;  // a computer the service dropped is told again, at most this often

}  // namespace

std::optional<Status> ParseStatus(const std::string& text) { return StatusOf(ObjectOf(text)); }

// ---- What happens to the engine ----
Engine::Engine(Host* host) : host_(host) {}
Engine::~Engine() = default;
void Engine::Start() {
  started_ = true;
  read_due_ = true;
  Again();
}
void Engine::Tick() { Pump(); }
void Engine::Touched() {
  if (!started_) return;
  // A move that has just changed is noted at once, while its record still says how it ended.
  if (!account_.id.empty()) NoteMove(host_->here(account_.id).move);
  Again();
}
void Engine::Focused() {
  if (!started_ || (last_read_ && host_->Now() - *last_read_ < kFocusMs)) return;
  read_due_ = true;
  Again();
}
void Engine::Read() {
  if (!started_) return;
  read_due_ = true;
  read_not_before_ = 0;
  Again();
}
void Engine::Again() {
  pump_due_ = true;
  if (!pumping_) host_->Wake(0);
}

void Engine::Pump() {
  if (!started_ || pumping_) return;
  pumping_ = true;
  pump_due_ = false;
  if (busy_ && host_->Now() >= busy_until_) {
    ++generation_;  // its answer, should it still come, is for nobody
    Abandon("offline");
  }
  Follow(host_->account());
  std::optional<Step> step;
  if (!account_.id.empty()) {
    const Here here = host_->here(account_.id);
    Observe(here);
    if (!busy_) step = Act(here);
  }
  Publish();
  pumping_ = false;
  Schedule(step);
}

void Engine::Follow(const Account& account) {
  if (account.id == account_.id && account.session == account_.session) return;
  ++generation_;  // what is under way was for another session
  Done under_way = std::move(done_);
  done_ = nullptr;
  std::optional<Choice> waiting = std::move(choice_);
  choice_.reset();
  busy_ = false;
  const bool another = account.id != account_.id;
  account_ = account;
  sign_in_again_ = false;
  reported_.clear();
  report_not_before_ = 0;
  report_failures_ = 0;
  read_due_ = true;
  read_not_before_ = 0;
  read_failures_ = 0;
  if (another) {
    memory_ = Memory();
    status_.reset();
    from_disk_ = false;
    error_.clear();
    need_bytes_ = 0, free_bytes_ = -1;
    home_.Reset(), upload_.Reset(), cancel_.Reset();
    reported_short_.clear();
    cancel_asked_.clear();
    short_due_.reset();
    plan_inactive_ = false;
    traced_ = Step();
    Load();
    if (!memory_.status.empty()) {
      if (auto kept = ParseStatus(memory_.status)) {
        status_ = std::move(kept);
        from_disk_ = true;
        host_->Trace(Text(StatusTrace(*status_, "disk")));
      }
    }
  }
  if (under_way) under_way("signedOut");
  if (waiting && waiting->done) waiting->done("signedOut");
}

void Engine::Observe(const Here& here) {
  // The library's id is kept for the times its pairing is not open: a move home, a launch.
  if (here.cloud_computer && !here.open_vault.empty() && here.open_vault != memory_.vault) {
    memory_.vault = here.open_vault;
    Save();
  }
  NoteMove(here.move);
  if (here.plan_inactive && !plan_inactive_) {
    read_due_ = true;
    read_not_before_ = 0;
  }
  plan_inactive_ = here.plan_inactive;
}

void Engine::NoteMove(const MoveHere& move) {
  if (!move.id.empty() && !Over(move.state)) {
    if (memory_.watching != move.id) {
      memory_.watching = move.id;
      Save();
    }
    return;
  }
  if (memory_.watching.empty()) return;
  if (move.id == memory_.watching) Ended(move);  // (else its record went before its end was seen: nothing is known of how it ended)
  memory_.watching.clear();
  memory_.our_cancel.clear();
  Save();
  read_due_ = true;
  read_not_before_ = 0;
}

void Engine::Ended(const MoveHere& move) {
  const Outcome outcome = Judge(move.direction, move.state, move.problem, memory_.our_cancel);
  Backoff& wait = move.direction == "upload" ? upload_ : home_;
  const int64_t now = host_->Now();
  switch (outcome.after) {
    case After::kDone:
      home_.Reset(), upload_.Reset();
      memory_.hold = Hold();
      break;
    case After::kFollow:
    case After::kRetry:
      wait.Failed(now);
      break;
    case After::kHourly:
      wait.For(now, kHourlyMs);
      break;
    case After::kHold:
      // -1: no status is known yet, and the first one says which choice this was about.
      memory_.hold = {outcome.code, move.direction, !status_ ? -1 : status_->target ? status_->target->chosen_at : 0};
      break;
    case After::kDisk:
      wait.For(now, kDiskMs);
      if (move.direction == "home") short_due_ = {move.need_bytes, move.free_bytes};
      break;
  }
  // The wish to cancel goes with a move home that did not bring the library here.
  if (move.direction == "home" && outcome.after != After::kDone && !memory_.wish.empty()) {
    memory_.wish.clear();
    error_ = outcome.code.empty() ? "cancelled" : outcome.code;
  }
  host_->Trace(Text(Object({{"event", "moveEnded"}, {"direction", move.direction}, {"state", move.state}, {"code", outcome.code}})));
}

// One thing at a time: the person's choice, what this computer says of itself, the status, and then what the status asks for.
std::optional<Step> Engine::Act(const Here& here) {
  const int64_t now = host_->Now();
  if (choice_) {
    RunChoice(here);
    return std::nullopt;
  }
  if (std::string key; ReportDue(here, now, &key)) {
    Report(here, key);
    return std::nullopt;
  }
  if (!read_due_ && now >= next_poll_) read_due_ = true;
  if (read_due_ && now >= read_not_before_) {
    ReadStatus();
    return std::nullopt;
  }
  if (short_due_ && Fresh() && !read_due_) {
    if (TargetHere() || MovingHere(*status_)) {
      SayShort();
      return std::nullopt;
    }
    short_due_.reset();
  }
  const Step step = Next(Fresh() ? &*status_ : nullptr, here, memory_);
  if (!(step == traced_)) {
    traced_ = step;
    host_->Trace(Text(Object({{"event", "step"}, {"do", std::string(DoName(step.what))}, {"why", step.why}})));
  }
  switch (step.what) {
    case Do::kNothing:
    case Do::kWait:
      break;
    case Do::kCancelMove:
      if (cancel_asked_ != here.move.id) {
        cancel_asked_ = here.move.id;
        memory_.our_cancel = "stopping";
        Save();  // before it is asked: a restart must not take its end for the person's cancel
        host_->CancelMove();
      }
      break;
    case Do::kStartHome:
      if (home_.Ready(now)) CheckAndStart();
      break;
    case Do::kMoveForCancel:
      if (home_.Ready(now)) MoveForCancel();
      break;
    case Do::kStartUpload:
      if (upload_.Ready(now)) StartUpload();
      break;
    case Do::kReportShort:
      if (reported_short_ != here.move.id) {
        reported_short_ = here.move.id;
        short_due_ = {here.move.need_bytes, here.move.free_bytes};
        Again();
      }
      break;
    case Do::kCancelPlan:
      if (cancel_.Ready(now)) SendCancel(/*moved_first=*/true);
      break;
  }
  return step;
}

void Engine::Schedule(const std::optional<Step>& step) {
  if (account_.id.empty()) return;  // a sign-in says so itself (Touched)
  const int64_t now = host_->Now();
  int64_t at = now + kPollMs;
  const auto by = [&at, now](int64_t time) { at = std::min(at, std::max(time, now)); };
  if (pump_due_) by(now);
  if (busy_) {
    by(busy_until_);
  } else {
    by(read_due_ ? read_not_before_ : next_poll_);
    if (report_failures_) by(report_not_before_);
    if (step) {
      switch (step->what) {
        case Do::kWait:
          if (step->why != "later" && step->why != "held" && step->why != "kept") by(now + kReadyMs);
          break;
        case Do::kStartHome:
        case Do::kMoveForCancel:
          by(home_.until);
          break;
        case Do::kStartUpload:
          by(upload_.until);
          break;
        case Do::kCancelPlan:
          by(cancel_.until);
          break;
        case Do::kNothing:
        case Do::kCancelMove:
        case Do::kReportShort:
          break;
      }
    }
  }
  host_->Wake(at - now);
}

void Engine::Publish() {
  View view;
  if (!account_.id.empty()) {
    view = ViewOf(status_ ? &*status_ : nullptr, host_->here(account_.id), from_disk_, memory_.vault);
    view.signed_in = true;
    view.unreachable = from_disk_ && read_failures_ > 1;  // (the first read of a launch may go out before the Profile's session is read)
    view.sign_in_again = sign_in_again_;
    view.wish = memory_.wish;
    view.busy = done_ != nullptr || choice_.has_value();
    view.error = error_;
    view.held = memory_.hold.code;
    view.need_bytes = need_bytes_;
    view.free_bytes = free_bytes_;
  }
  if (view == view_) return;
  view_ = std::move(view);
  host_->ViewChanged();
}

// ---- One request, or one start, at a time ----
void Engine::Begin(int64_t limit_ms) {
  busy_ = true;
  busy_until_ = host_->Now() + limit_ms;
}
void Engine::End() {
  busy_ = false;
  Again();
}
void Engine::Abandon(const std::string& code) {
  busy_ = false;
  if (done_) Finish(code);
}
void Engine::Finish(const std::string& code) {
  Done done = std::move(done_);
  done_ = nullptr;
  error_ = code == "moving" ? std::string() : code;
  End();
  if (done) done(code);
}

void Engine::Request(const std::string& method, const std::string& path, const std::string& body, std::function<void(const Answer&)> then) {
  host_->Trace(Text(Object({{"event", "send"}, {"method", method}, {"path", path}})));
  const uint64_t generation = generation_;
  host_->Send(method, path, body, [this, generation, path, then = std::move(then)](int http, std::string text) {
    if (generation != generation_) return;  // for another session or account
    const Json got = ObjectOf(text);
    Answer answer;
    answer.http = http;
    answer.error = Str(got, "error");
    answer.code = CodeFor(http, answer.error);
    answer.hub = Str(At(got, "hub"), "id");
    answer.retry_after_ms = std::clamp<int64_t>(Int(got, "retryAfter"), 0, 24 * 3600) * 1000;
    host_->Trace(Text(Object({{"event", "answer"}, {"path", path}, {"status", http}, {"code", answer.code}})));
    // The status the answer carries: the body itself, or its planEnd.
    const bool wrapped = At(got, "planEnd").is_object();
    const Json& plan = wrapped ? At(got, "planEnd") : got;
    if (http > 0) {
      if (auto status = StatusOf(plan)) {
        answer.carried = true;
        Apply(*status, wrapped ? Text(plan) : text);
      }
    }
    then(answer);
  });
}

void Engine::Apply(const Status& status, const std::string& raw) {
  sign_in_again_ = status.computer_session_required;
  if (status.computer_session_required) return;  // a phone's answer: never acted on, and the last one for this computer stays
  // What was held or waited out for a request the service no longer makes, or for an earlier choice of computer, is let go.
  if (!memory_.hold.direction.empty()) {
    const std::string wanted = memory_.hold.direction == "home" ? "move" : "upload";
    const int64_t chosen = status.target ? status.target->chosen_at : 0;
    if (status.action != wanted) {
      memory_.hold = Hold();
    } else if (memory_.hold.chosen_at < 0) {
      memory_.hold.chosen_at = chosen;
    } else if (wanted == "move" && chosen != memory_.hold.chosen_at) {
      memory_.hold = Hold();
    }
  }
  if (status_ && status_->action == "move" && status.action != "move") home_.Reset();
  if (status_ && status_->action == "upload" && status.action != "upload") upload_.Reset();
  // A computer chosen again looks at once, whatever was being waited out for the choice before.
  if (status_ && status.target && (!status_->target || status_->target->chosen_at != status.target->chosen_at)) home_.Reset();
  status_ = status;
  from_disk_ = false;
  memory_.status = raw;
  if (status.this_computer.empty() && !reported_.empty() && host_->Now() - reported_at_ >= kReportAgainMs) reported_.clear();
  Save();
  host_->Trace(Text(StatusTrace(status, "service")));
}

// ---- What this computer says of itself ----
bool Engine::ReportDue(const Here& here, int64_t now, std::string* key) const {
  const VaultReport report = ReportVault(here, memory_.vault);
  if (!report.send || here.name.empty() || sign_in_again_ || now < report_not_before_) return false;
  *key = here.name + "\n" + report.vault;
  return *key != reported_;
}

void Engine::Report(const Here& here, const std::string& key) {
  Begin(kRequestMs);
  const std::string name = here.name;
  const std::string vault = ReportVault(here, memory_.vault).vault;
  const uint64_t generation = generation_;
  auto put = [this, name, vault, key, generation](int64_t library_bytes) {
    if (generation != generation_) return;
    Json body = Object({{"name", name}, {"platform", kPlatform}, {"vault", vault.empty() ? Json() : Json(vault)}});
    if (!vault.empty() && library_bytes >= 0) body.Set("vaultBytes", library_bytes);
    Request("PUT", "/api/computers/this", Text(body), [this, key](const Answer& answer) {
      const int64_t now = host_->Now();
      if (answer.http == 200) {
        reported_ = key;
        reported_at_ = now;
        report_failures_ = 0;
        report_not_before_ = 0;
        read_due_ = true;
        read_not_before_ = 0;
      } else if (answer.http == 0 || answer.http >= 500 || answer.http == 429) {
        ++report_failures_;
        report_not_before_ = now + (answer.retry_after_ms > 0 ? answer.retry_after_ms : RetryDelayMs(report_failures_));
      } else {
        if (answer.code == "signInAgain") sign_in_again_ = true;
        reported_ = key;  // said again only when something changes
      }
      End();
    });
  };
  if (vault.empty()) {
    put(-1);
  } else {
    host_->Measure([put](int64_t library_bytes, int64_t) { put(library_bytes); });
  }
}

void Engine::ReadStatus() {
  Begin(kRequestMs);
  read_due_ = false;
  last_read_ = host_->Now();
  Request("GET", "/api/plan-end", "", [this](const Answer& answer) {
    const int64_t now = host_->Now();
    if (answer.http == 200 && answer.carried) {
      read_failures_ = 0;
      const bool blocked = status_ && ViewOf(&*status_, host_->here(account_.id), from_disk_, memory_.vault).block;
      next_poll_ = now + (blocked ? kBlockedPollMs : kPollMs);
    } else if (OldService(answer.http, answer.error)) {
      // No plan ends where the service does not know how: the answer kept here goes too.
      status_.reset();
      from_disk_ = false;
      sign_in_again_ = false;
      memory_.status.clear();
      memory_.hold = Hold();
      Save();
      read_failures_ = 0;
      next_poll_ = now + kPollMs;
    } else {
      // Nothing answered, or an answer that cannot be read: what is known stays as it is.
      ++read_failures_;
      read_due_ = true;
      read_not_before_ = now + (answer.retry_after_ms > 0 ? answer.retry_after_ms : RetryDelayMs(read_failures_));
    }
    End();
  });
}

// ---- The moves ----
// The move home the status asks for. Nothing starts before the disk has been looked at and the service told what was found, short or not.
void Engine::CheckAndStart() {
  Begin(kRequestMs);
  const uint64_t generation = generation_;
  host_->Measure([this, generation](int64_t library_bytes, int64_t free_bytes) {
    if (generation != generation_) return;
    const int64_t need = SpaceNeed(library_bytes, StatusNeed());
    need_bytes_ = std::max<int64_t>(need, 0);
    free_bytes_ = free_bytes;
    if (need < 0 || free_bytes < 0) {  // nothing to tell, and running out stops the move safely
      StartHome(status_->choice_version);
      return;
    }
    const bool short_of = Short(need, free_bytes);
    PostSpace(need, free_bytes, /*later=*/false, [this, short_of](const Answer& answer) {
      const int64_t now = host_->Now();
      if (answer.http != 200 || !answer.carried) {
        home_.Failed(now);
        End();
        return;
      }
      if (short_of) {
        home_.For(now, kDiskMs);
        End();
        return;
      }
      // The answer may say otherwise by now.
      if (Next(&*status_, host_->here(account_.id), memory_).what != Do::kStartHome) {
        home_.For(now, RetryDelayMs(1));
        End();
        return;
      }
      StartHome(status_->choice_version);
    });
  });
}

// `choice_version` 0: a move the person asked for, not one the status asks for.
void Engine::StartHome(int64_t choice_version) {
  Begin(kStartMs);
  host_->Trace(Text(Object({{"event", "start"}, {"direction", "home"}, {"choiceVersion", choice_version}})));
  const uint64_t generation = generation_;
  host_->StartHome(choice_version, [this, generation](std::string code) {
    if (generation != generation_) return;
    Started(&home_, code);
  });
}

void Engine::StartUpload() {
  Begin(kStartMs);
  host_->Trace(Text(Object({{"event", "start"}, {"direction", "upload"}})));
  const uint64_t generation = generation_;
  host_->StartUpload([this, generation](std::string code) {
    if (generation != generation_) return;
    Started(&upload_, code);
  });
}

void Engine::Started(Backoff* wait, const std::string& code) {
  const int64_t now = host_->Now();
  host_->Trace(Text(Object({{"event", "started"}, {"code", code}})));
  if (code.empty()) {
    wait->until = std::max(wait->until, now + RetryDelayMs(1));  // never a second start in the same breath
  } else if (RefusalWaits(code)) {
    wait->For(now, kReadyMs);
  } else {
    wait->Failed(now);
  }
  read_due_ = true;
  read_not_before_ = 0;
  End();
}

void Engine::MoveForCancel() {
  Begin(kRequestMs);
  const uint64_t generation = generation_;
  host_->Measure([this, generation](int64_t library_bytes, int64_t free_bytes) {
    if (generation != generation_) return;
    const int64_t need = SpaceNeed(library_bytes, StatusNeed());
    need_bytes_ = std::max<int64_t>(need, 0);
    free_bytes_ = free_bytes;
    if (Short(need, free_bytes)) {
      memory_.wish.clear();
      Save();
      error_ = "disk";
      End();
      return;
    }
    StartHome(0);
  });
}

bool Engine::TargetHere() const { return Fresh() && status_->target && !status_->this_computer.empty() && status_->target->id == status_->this_computer; }

// The disk ran out under a move: the service hears what is short, so that every device can say it.
void Engine::SayShort() {
  const auto [need, free_bytes] = *short_due_;
  short_due_.reset();
  Begin(kRequestMs);
  if (need > 0 && Short(need, free_bytes)) {
    PostSpace(need, free_bytes, /*later=*/false, [this](const Answer&) { End(); });
    return;
  }
  const uint64_t generation = generation_;
  host_->Measure([this, generation](int64_t library_bytes, int64_t measured_free) {
    if (generation != generation_) return;
    const int64_t measured_need = SpaceNeed(library_bytes, StatusNeed());
    if (measured_need < 0 || !Short(measured_need, measured_free)) {
      End();
      return;
    }
    PostSpace(measured_need, measured_free, /*later=*/false, [this](const Answer&) { End(); });
  });
}

void Engine::PostSpace(int64_t need_bytes, int64_t free_bytes, bool later, std::function<void(const Answer&)> then) {
  need_bytes_ = need_bytes;
  free_bytes_ = free_bytes;
  Json body = Object({{"choiceVersion", status_->choice_version}, {"needBytes", need_bytes}, {"freeBytes", free_bytes}});
  if (later) body.Set("later", true);
  host_->Trace(Text(Object({{"event", "space"}, {"needBytes", need_bytes}, {"freeBytes", free_bytes}, {"later", later}})));
  Request("POST", "/api/plan-end/space", Text(body), [this, then = std::move(then)](const Answer& answer) {
    read_due_ = true;
    read_not_before_ = 0;
    then(answer);
  });
}

// ---- Cancelling the plan ----
void Engine::SendCancel(bool moved_first) {
  Begin(kRequestMs);
  Request("POST", "/api/plan-end/cancel", "{}", [this, moved_first](const Answer& answer) {
    read_due_ = true;
    read_not_before_ = 0;
    const int64_t now = host_->Now();
    const Here here = host_->here(account_.id);
    const CancelVerdict verdict = JudgeCancel(answer.http, answer.error, status_ && status_->moving.has_value(), answer.hub, status_ ? status_->this_computer : std::string(),
                                              here.cloud_computer, moved_first);
    if (verdict.report_again) reported_.clear();
    if (verdict.keep_wish) {
      memory_.wish = "cancel";
      cancel_.Failed(now);
      if (answer.retry_after_ms > 0) cancel_.For(now, answer.retry_after_ms);
    } else {
      memory_.wish.clear();
      cancel_.Reset();
    }
    Save();
    error_ = verdict.code;
    if (done_) {
      Finish(verdict.keep_wish && verdict.code.empty() ? std::string("moving") : verdict.code);
    } else {
      End();
    }
  });
}

// ---- The person's choices ----
void Engine::Claim(Done done) { Choose({Choice::Kind::kClaim, {}, std::move(done)}); }
void Engine::Retarget(std::string computer, Done done) { Choose({Choice::Kind::kRetarget, std::move(computer), std::move(done)}); }
void Engine::SpaceCheck(bool later, Done done) { Choose({later ? Choice::Kind::kLater : Choice::Kind::kSpace, {}, std::move(done)}); }
void Engine::CancelPlan(Done done) { Choose({Choice::Kind::kCancelPlan, {}, std::move(done)}); }
void Engine::ResumePlan(Done done) { Choose({Choice::Kind::kResume, {}, std::move(done)}); }

void Engine::Choose(Choice choice) {
  if (!choice.done) choice.done = [](std::string) {};
  if (started_) Follow(host_->account());
  if (account_.id.empty()) {
    choice.done("signedOut");
    return;
  }
  if (choice_ || done_) {
    choice.done("busy");
    return;
  }
  error_.clear();
  choice_ = std::move(choice);
  Again();
  Publish();
}

void Engine::Release() {
  memory_.hold = Hold();
  home_.Reset(), upload_.Reset(), cancel_.Reset();
  reported_short_.clear();
  Save();
}

void Engine::RunChoice(const Here& here) {
  Choice choice = std::move(*choice_);
  choice_.reset();
  done_ = std::move(choice.done);
  Begin(kRequestMs);
  switch (choice.kind) {
    case Choice::Kind::kClaim:
    case Choice::Kind::kRetarget: {
      if (!status_) {
        read_due_ = true;
        read_not_before_ = 0;
        Finish("offline");
        return;
      }
      // The newest version read: the service takes the choice only if nobody else has chosen since.
      Json body = Object({{"choiceVersion", status_->choice_version}});
      const bool retarget = choice.kind == Choice::Kind::kRetarget;
      if (retarget) body.Set("computer", choice.computer);
      Request("POST", retarget ? "/api/plan-end/retarget" : "/api/plan-end/claim", Text(body), [this](const Answer& answer) {
        read_due_ = true;
        read_not_before_ = 0;
        if (answer.code == "unknownComputer") reported_.clear();
        if (answer.code == "signInAgain") sign_in_again_ = true;
        if (answer.code.empty()) Release();
        Finish(answer.code);
      });
      return;
    }
    case Choice::Kind::kSpace:
    case Choice::Kind::kLater:
      SpaceChoice(choice.kind == Choice::Kind::kLater, here);
      return;
    case Choice::Kind::kCancelPlan:
      CancelChoice(here);
      return;
    case Choice::Kind::kResume:
      Request("POST", "/api/plan-end/resume", "{}", [this](const Answer& answer) {
        read_due_ = true;
        read_not_before_ = 0;
        if (answer.code == "unknownComputer") reported_.clear();
        if (answer.code == "signInAgain") sign_in_again_ = true;
        if (answer.code.empty()) {
          memory_.wish.clear();
          Release();
        }
        Finish(answer.code);
      });
      return;
  }
}

// Try again and Later: the disk is looked at again and the service told.
void Engine::SpaceChoice(bool later, const Here& here) {
  if (!later) {
    Release();
    short_due_.reset();
    if (here.move.kept) host_->RetryMove();
  }
  if (!Fresh()) {
    read_due_ = true;
    read_not_before_ = 0;
    Finish(later ? "offline" : "");
    return;
  }
  const uint64_t generation = generation_;
  host_->Measure([this, later, generation](int64_t library_bytes, int64_t measured_free) {
    if (generation != generation_) return;
    int64_t need = SpaceNeed(library_bytes, StatusNeed());
    int64_t free_bytes = measured_free;
    // A move kept here that waits for room says itself how much.
    const Here now_here = host_->here(account_.id);
    if (now_here.move.kept && now_here.move.direction == "home" && now_here.move.problem == "disk" && now_here.move.need_bytes > 0 && !Short(need, free_bytes)) {
      need = now_here.move.need_bytes;
      free_bytes = now_here.move.free_bytes;
    }
    if (need < 0 || free_bytes < 0) {
      Finish(later ? "failed" : "");
      return;
    }
    need_bytes_ = need;
    free_bytes_ = free_bytes;
    const bool short_of = Short(need, free_bytes);
    if (!TargetHere() && !MovingHere(*status_)) {  // the service takes a check from the chosen computer only
      Finish(later ? "notTarget" : short_of ? "disk" : "");
      return;
    }
    PostSpace(need, free_bytes, later, [this, later, short_of](const Answer& answer) {
      std::string code = answer.code;
      if (code.empty() && short_of) {
        home_.For(host_->Now(), kDiskMs);
        const Here after = host_->here(account_.id);
        if (!later) {
          code = "disk";
        } else if (after.move.kept && after.move.direction == "home" && after.move.can_cancel) {
          // Later: the move that waits for room is closed, and Crescent Cloud goes on until the plan ends.
          memory_.our_cancel = "later";
          Save();
          host_->CancelMove();
        }
      }
      Finish(code);
    });
  });
}

// "Cancel the plan from this computer": the library comes home first, and that wish is written down so that a restart goes on with it.
void Engine::CancelChoice(const Here& here) {
  if (memory_.wish == "cancel") {
    Finish("moving");
    return;
  }
  Release();
  if (here.hosts_hub || !here.cloud_computer) {  // it is here already, or cannot come here: the service says which
    SendCancel(/*moved_first=*/false);
    return;
  }
  const uint64_t generation = generation_;
  host_->Measure([this, generation](int64_t library_bytes, int64_t free_bytes) {
    if (generation != generation_) return;
    const int64_t need = SpaceNeed(library_bytes, StatusNeed());
    need_bytes_ = std::max<int64_t>(need, 0);
    free_bytes_ = free_bytes;
    if (Short(need, free_bytes)) {
      Finish("disk");
      return;
    }
    memory_.wish = "cancel";
    Save();
    Finish("moving");
  });
}

// ---- The records ----
void Engine::Load() {
  Records records = ReadRecords(host_->Load());
  const size_t before = records.size();
  std::erase_if(records, [this](const auto& one) { return one.first != account_.id && !host_->StillSignedIn(one.first); });
  if (records.size() != before) host_->Save(WriteRecords(records));
  for (const auto& [id, memory] : records) {
    if (id == account_.id) memory_ = memory;
  }
}

void Engine::Save() {
  if (account_.id.empty()) return;
  Records records = ReadRecords(host_->Load());
  auto one = std::find_if(records.begin(), records.end(), [this](const auto& record) { return record.first == account_.id; });
  if (one == records.end()) {
    records.emplace_back(account_.id, memory_);
  } else {
    one->second = memory_;
  }
  host_->Save(WriteRecords(records));
}

}  // namespace crescent::plan_end
