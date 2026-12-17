// Copyright 2026 Crescent Authors. MIT License.
// The Mac side's rules of a Crescent Cloud plan that ends (plan_end_policy.h) and the engine that runs them (plan_end_engine.h), against a played account service, two computers that take the
// library from each other, lost answers, and restarts after any durable write.
// The block between the markers also builds outside Chromium (tools/check-policy-smokes.sh).
#include <stdio.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "crescent/plan_end_engine.h"
#include "crescent/plan_end_policy.h"
#include "native/core/sync/json.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

// BEGIN plan-end-smoke
namespace pe = crescent::plan_end;
using crescent::sync::Json;

constexpr char kVault[] = "vaultvaultvaultvault12";
constexpr char kAccount[] = "account1";
constexpr int64_t kGiB = int64_t{1} << 30;
constexpr int64_t kSecond = 1000, kMinute = 60 * kSecond, kHour = 60 * kMinute;

// ---- The rules ----

void PlanEndRules() {
  pe::Here here;
  here.cloud_computer = true;
  here.open_vault = kVault;
  Check(pe::ReportVault(here, "").send && pe::ReportVault(here, "").vault == kVault, "a computer on Crescent Cloud reports the library");
  here.open_vault.clear();
  Check(!pe::ReportVault(here, "").send, "a library not known yet is not reported as none");
  Check(pe::ReportVault(here, kVault).vault == kVault, "the library kept from before is reported while its pairing is not open");
  here.cloud_computer = false;
  Check(pe::ReportVault(here, kVault).send && pe::ReportVault(here, kVault).vault.empty(), "a computer that left it reports none");
  here.move.kept = true;
  here.move.direction = "home";
  Check(pe::ReportVault(here, kVault).vault == kVault, "a move home kept here still reports the library: a report without it would stop the move");
  Check(!pe::ReportVault(here, "").send, "and says nothing when it cannot name it");

  Check(pe::SpaceNeed(10 * kGiB, 0) == 10 * kGiB + kGiB + kGiB, "the library, a tenth of it and 1 GiB");
  Check(pe::SpaceNeed(10 * kGiB, 5) == 12 * kGiB && pe::SpaceNeed(-1, 7 * kGiB) == 7 * kGiB && pe::SpaceNeed(-1, 0) == -1, "else the status's figure, else unknown");
  Check(pe::Short(5, 4) && !pe::Short(5, 5) && !pe::Short(-1, 0) && !pe::Short(5, -1), "only a known shortfall stops a move");

  using A = pe::After;
  const auto judged = [](const char* direction, const char* state, const char* problem, const char* ours) { return pe::Judge(direction, state, problem, ours).after; };
  Check(judged("home", "done", "", "") == A::kDone, "done");
  Check(judged("home", "cancelled", "", "") == A::kHold && pe::Judge("home", "cancelled", "", "").code == "cancelled", "the person's cancel is theirs to undo");
  Check(judged("home", "cancelled", "", "stopping") == A::kFollow && judged("home", "cancelled", "", "later") == A::kFollow, "a cancel made here is not the person's");
  Check(judged("home", "cancelled", "refused", "") == A::kRetry, "a move the service closed starts again");
  Check(judged("home", "cancelled", "disk", "") == A::kDisk && judged("home", "failed", "disk", "stopping") == A::kDisk, "out of space is told as that");
  Check(judged("home", "failed", "notTarget", "") == A::kFollow, "another computer was chosen: read and follow");
  Check(judged("home", "failed", "unavailable", "") == A::kHold && judged("upload", "failed", "unavailable", "") == A::kHourly, "unavailable: Try again at home, hourly for an upload");
  Check(judged("home", "failed", "notMember", "") == A::kHold && judged("upload", "failed", "notFounder", "") == A::kHold &&
            judged("home", "cancelled", "notMember", "stopping") == A::kHold,
        "a computer that cannot prove itself does not try by itself");
  for (const char* code : {"planEnded", "otherMove", "storageFull", "something new", ""}) {
    Check(judged("upload", "failed", code, "") == A::kRetry, std::string("tried again: ") + code);
  }
  Check(pe::RefusalWaits("hubMove") && pe::RefusalWaits("account") && pe::RefusalWaits("hubNotRunning") && !pe::RefusalWaits("STORAGE"), "which refusals only wait");
  Check(pe::RetryDelayMs(1) == kSecond && pe::RetryDelayMs(2) == 2 * kSecond && pe::RetryDelayMs(9) == 256 * kSecond && pe::RetryDelayMs(10) == 5 * kMinute &&
            pe::RetryDelayMs(1000) == 5 * kMinute,
        "1 s doubling to 5 minutes");

  Check(pe::CodeFor(200, "") == "" && pe::CodeFor(0, "") == "offline" && pe::CodeFor(409, "claim_changed") == "changed", "codes");
  Check(pe::CodeFor(403, "computer_session_required") == "signInAgain" && pe::CodeFor(401, "") == "signInAgain" && pe::CodeFor(429, "rate_limited") == "rateLimited", "codes of the session");
  Check(pe::CodeFor(404, "not_found") == "unavailable" && pe::CodeFor(404, "no_subscription") == "noSubscription" && pe::CodeFor(502, "billing_unavailable") == "billing", "codes of billing");
  Check(pe::OldService(404, "not_found") && !pe::OldService(404, "no_subscription") && !pe::OldService(404, "") && !pe::OldService(500, "not_found"), "what an old service says");

  const auto cancel = [](int http, const char* error, bool open, const char* hub, bool cloud, bool moved) { return pe::JudgeCancel(http, error, open, hub, "me", cloud, moved); };
  Check(cancel(200, "", false, "", false, true).code.empty() && !cancel(200, "", false, "", false, true).keep_wish, "cancelled");
  Check(cancel(409, "move_first", false, "other", true, true).code == "moveFirst" && !cancel(409, "move_first", false, "other", true, true).keep_wish, "another computer holds it: say so");
  Check(cancel(409, "move_first", true, "", false, true).keep_wish && cancel(409, "move_first", false, "me", false, true).keep_wish && cancel(409, "move_first", false, "", true, false).keep_wish,
        "a move still open, or a library still on Crescent Cloud: go on");
  Check(cancel(409, "move_first", false, "", false, false).code == "moveFirst", "nothing here to move");
  Check(cancel(0, "", false, "", false, true).keep_wish && !cancel(0, "", false, "", false, false).keep_wish, "no answer: asked again only after a move");
  for (const char* error : {"billing_unavailable", "plan_end_unavailable", "change_in_progress"}) {
    Check(cancel(503, error, false, "", false, true).code == "movedNotCancelled" && cancel(503, error, false, "", false, false).code == "billing", std::string("billing after a move: ") + error);
  }
  Check(cancel(429, "rate_limited", false, "", false, true).code == "movedNotCancelled", "rate limited after a move");
  Check(cancel(409, "not_syncing", false, "", false, false).code == "notSyncing" && cancel(409, "unknown_computer", false, "", false, true).report_again, "the other refusals");

  const auto commands = pe::ParseQa("claim\n retarget abc \r\nlater\nretry\ncancelplan\nresume\nread\nbogus\n");
  Check(commands.size() == 7 && commands[1].kind == pe::QaCommand::Kind::kRetarget && commands[1].computer == "abc" && commands[6].kind == pe::QaCommand::Kind::kRead, "the QA file");

  pe::Status status;
  status.block = true;
  status.action = "move";
  status.this_computer = "me";
  status.moving = pe::Moving{"me", "to-personal", true, false, false, ""};
  status.computers = {{"me", "Desk", "macos", 0, true, true}, {"other", "Lap", "macos", 0, false, false}};
  pe::Here mine;
  mine.cloud_computer = true;
  pe::View view = pe::ViewOf(&status, mine, true);
  Check(view.known && view.from_disk && view.block && !view.resolved && view.moving_here && view.moving_name == "Desk", "a block from disk blocks");
  Check(view.choices.size() == 1 && view.choices[0].id == "me", "only the computers that may be chosen");
  pe::Status booked = status;
  booked.moving->pending = true;
  view = pe::ViewOf(&booked, mine, false);
  Check(!view.moving && !view.moving_here && view.moving_name.empty(), "a move that is only booked is not under way");
  booked.moving->conflict = "generation";
  Check(pe::ViewOf(&booked, mine, false).moving.has_value(), "one that waits for help is told");
  mine.cloud_computer = false;
  mine.hosts_hub = true;
  view = pe::ViewOf(&status, mine, true);
  Check(!view.block && view.resolved, "a library that is here does not leave this computer blocked");
  mine.move.kept = true;
  mine.move.direction = "home";
  Check(pe::ViewOf(&status, mine, false).block, "not before the move is done with");
  Check(!pe::ViewOf(nullptr, mine, false).known && !pe::ViewOf(nullptr, mine, false).block, "no status, nothing");

  // Whom the block is for: a computer that syncs the library, is remembered to have, or is bringing it here.
  pe::Here other;
  view = pe::ViewOf(&status, other, false);
  Check(view.known && !view.block && !view.of_library && !view.resolved, "a computer that never synced the library is not blocked");
  view = pe::ViewOf(&status, other, false, kVault);
  Check(view.block && view.of_library && !view.cloud_computer, "one that is remembered to have is");
  other.cloud_computer = true;
  view = pe::ViewOf(&status, other, false);
  Check(view.block && view.of_library && view.cloud_computer, "and one that does now");
  pe::Status deleted = status;
  deleted.phase = "deleted";
  deleted.action = "start-hub";
  view = pe::ViewOf(&deleted, other, false, kVault);
  Check(view.known && !view.block && view.of_library && view.action == "start-hub", "a deleted library blocks nobody: there is no way past the panel for it yet");
  other.cloud_computer = false;
  other.move.kept = true;
  other.move.direction = "upload";
  Check(!pe::ViewOf(&status, other, false).block, "an upload kept here is no reason");
  other.move.direction = "home";
  Check(pe::ViewOf(&status, other, false).block, "a move home is");
  pe::Status hosted = status;
  hosted.hosted = true;
  other.hosts_hub = true;
  view = pe::ViewOf(&hosted, other, false);
  Check(view.hosted && view.hosts_hub && !view.unreachable, "what the screens are told of this computer");

  const auto shows = pe::ParseQa("show moving\r\n show off \nshow \nshow\n");
  Check(shows.size() == 2 && shows[0].kind == pe::QaCommand::Kind::kShow && shows[0].shown == "moving" && shows[1].shown == "off", "the QA file draws a case");
}

// ---- action x block x the move kept here x what this computer is ----

pe::Status AskedFor(const std::string& action, bool block) {
  pe::Status s;
  s.action = action;
  s.block = block;
  s.this_computer = "me";
  return s;
}
pe::MoveHere Kept(const std::string& kind) {
  pe::MoveHere m;
  if (kind == "none") return m;
  m.kept = true;
  m.can_cancel = true;
  if (kind == "other") return m;  // a move of another account: nothing of it is said
  m.id = "1";
  m.direction = kind == "upload" ? "upload" : "home";
  m.state = kind == "disk" ? "starting" : "copying";
  if (kind == "disk") m.problem = "disk";
  return m;
}
pe::Here Computer(const std::string& kind) {
  pe::Here here;
  here.name = "Mac";
  here.hub_running = true;
  if (kind == "cloud" || kind == "closed" || kind == "hubmove") here.cloud_computer = true;
  if (kind == "cloud" || kind == "hubmove") here.open_vault = kVault;
  if (kind == "hub" || kind == "hubstopped") here.hosts_hub = true;
  if (kind == "hubstopped") here.hub_running = false;
  if (kind == "hubmove") here.hub_move = true;
  return here;
}
std::string Code(const pe::Step& step) {
  if (step.what == pe::Do::kWait) return step.why;
  return std::string(pe::DoName(step.what));
}

void PlanEndTable() {
  const std::vector<std::string> computers = {"cloud", "closed", "hub", "hubstopped", "none", "hubmove"};
  struct Row {
    const char* action;
    bool block;
    const char* wish;
    const char* move;
    std::vector<std::string> expected;  // in the order of `computers`
  };
  const std::vector<std::string> kept = {"kept", "kept", "kept", "kept", "kept", "hubMove"};
  const std::vector<std::string> later = {"later", "later", "later", "later", "later", "later"};
  const std::vector<std::string> nothing = {"nothing", "nothing", "nothing", "nothing", "nothing", "nothing"};
  const std::vector<std::string> short_of = {"reportShort", "reportShort", "reportShort", "reportShort", "reportShort", "hubMove"};
  std::vector<Row> rows = {
      {"move", true, "", "none", {"startHome", "notReady", "resolved", "resolved", "notCloud", "hubMove"}},
      {"move", true, "", "home", kept},
      {"move", true, "", "disk", short_of},
      {"move", true, "", "upload", kept},
      {"move", true, "", "other", kept},
      {"upload", false, "", "none", {"notHub", "notHub", "startUpload", "notReady", "notHub", "hubMove"}},
      {"upload", false, "", "home", kept},
      {"upload", false, "", "disk", kept},
      {"upload", false, "", "upload", kept},
      {"none", false, "cancel", "none", {"moveForCancel", "notReady", "cancelPlan", "cancelPlan", "notCloud", "hubMove"}},
      {"none", false, "cancel", "home", kept},
      {"none", false, "cancel", "disk", kept},
  };
  for (const char* move : {"none", "home", "disk", "upload", "other"}) {
    rows.push_back({"move", false, "", move, later});
    rows.push_back({"none", false, "", move, nothing});
    rows.push_back({"start-hub", true, "", move, nothing});   // shown, never acted on
    rows.push_back({"something-new", true, "", move, nothing});
  }
  for (const Row& row : rows) {
    for (size_t i = 0; i < computers.size(); ++i) {
      const pe::Status status = AskedFor(row.action, row.block);
      pe::Here here = Computer(computers[i]);
      here.move = Kept(row.move);
      pe::Memory memory;
      memory.wish = row.wish;
      const std::string got = Code(pe::Next(&status, here, memory));
      Check(got == row.expected[i], std::string("table ") + row.action + (row.block ? " blocked" : "") + (row.wish[0] ? " wish" : "") + " move=" + row.move + " computer=" + computers[i] + " got " + got);
    }
  }
  // Signed out, in another account: the engine has no account and no record of one (PlanEndAccounts). Without an answer read in this run nothing is started.
  for (const std::string& computer : computers) {
    pe::Here here = Computer(computer);
    Check(pe::Next(nullptr, here, {}).what == pe::Do::kNothing, "no fresh answer, nothing started: " + computer);
  }
  // A move the service asks to close, whatever else it says.
  for (const std::string& computer : computers) {
    for (const char* action : {"move", "upload", "none"}) {
      pe::Status status = AskedFor(action, true);
      status.moving = pe::Moving{"me", "to-personal", true, false, true, ""};
      pe::Here here = Computer(computer);
      here.move = Kept("home");
      Check(pe::Next(&status, here, {}).what == pe::Do::kCancelMove, std::string("stopping is cancelled: ") + action + " " + computer);
      here.move.can_cancel = false;
      Check(Code(pe::Next(&status, here, {})) == "stopping", "a move that can no longer be cancelled is waited for");
      here.move = Kept("none");
      Check(Code(pe::Next(&status, here, {})) == "stopping", "nothing is started on a move that is closing");
      status.moving->computer = "another";
      here.move = Kept("home");
      Check(pe::Next(&status, here, {}).what != pe::Do::kCancelMove, "another computer's move closing is not this one's");
    }
  }
  // What the person's cancel holds back.
  pe::Memory held;
  held.hold = {"cancelled", "home", 1};
  const pe::Status move = AskedFor("move", true), upload = AskedFor("upload", false);
  Check(Code(pe::Next(&move, Computer("cloud"), held)) == "held", "a held move home waits for the person");
  Check(pe::Next(&upload, Computer("hub"), held).what == pe::Do::kStartUpload, "and holds no upload");
  held.hold.direction = "upload";
  Check(Code(pe::Next(&upload, Computer("hub"), held)) == "held" && pe::Next(&move, Computer("cloud"), held).what == pe::Do::kStartHome, "and the other way round");
  pe::Status finishing = AskedFor("none", false);
  finishing.moving = pe::Moving{"another", "to-personal", true, false, false, ""};
  pe::Memory wish;
  wish.wish = "cancel";
  Check(Code(pe::Next(&finishing, Computer("hub"), wish)) == "finishing", "the plan is cancelled once no move is open");
}

// ---- The played services ----

struct Reply {
  int http = 200;
  Json body = Json::MakeObject();
};
Reply Refuse(int http, const std::string& error) {
  Reply r;
  r.http = http;
  r.body.Set("error", error);
  return r;
}

// The account service, as far as these rules meet it: coverage, one choice with its version, one open move, the computers, the disk report.
struct Service {
  struct Row {
    std::string name, vault;
  };
  struct Booking {
    std::string installation, direction;
    bool automatic = false, stopping = false;
  };
  std::string hosting = "cloud", owner;
  bool armed = false, paid = true, renews = true;
  int64_t revision = 1, renewing_since = 1, sequence = 100;
  int64_t version = 0, chosen_at = 0, choice_revision = 0;
  std::string choice;
  std::string disk_installation;
  int64_t need = 0, free_disk = 0;
  bool later = false;
  std::optional<Booking> booking;
  std::map<std::string, Row> rows;                     // by installation
  std::map<std::string, int64_t> passed;               // the version a passing disk check gave each computer
  std::map<std::string, int> writes;                   // by path

  static std::string Id(const std::string& installation) { return "c-" + installation; }
  bool Hosted() const { return hosting == "cloud"; }
  bool Renewing() const { return paid && renews; }
  std::string Phase() const {
    if (Hosted()) return paid ? (renews ? "none" : "planned") : "ended";
    if (armed) return Renewing() ? "returning" : "moved";
    return "none";
  }
  bool Ending() const { return Phase() == "planned" || Phase() == "ended"; }
  bool Chosen() const { return !choice.empty() && choice_revision >= renewing_since && Ending(); }
  bool Syncs(const std::string& installation) const {
    const auto row = rows.find(installation);
    return Hosted() && row != rows.end() && row->second.vault == kVault;
  }
  void Choose(const std::string& installation) {
    choice = installation;
    chosen_at = ++sequence;
    choice_revision = revision;
    ++version;
  }
  void Web(const std::string& installation) {  // the account page's cancel
    renews = false;
    if (!installation.empty()) Choose(installation);
  }
  void Lapse() {
    paid = false;
    renews = false;
  }
  void Keep() {
    if (!paid) return;
    renews = true;
    renewing_since = ++revision;
    if (booking && booking->direction == "to-personal" && booking->automatic) booking->stopping = true;
  }
  void Resubscribe() {
    paid = true;
    renews = true;
    renewing_since = ++revision;
  }

  std::string Action(const std::string& installation) const {
    if (booking && booking->installation == installation) return booking->direction == "to-personal" ? "move" : "upload";
    if (Ending() && Chosen() && choice == installation && Syncs(installation) && !booking) return "move";
    if (Phase() == "returning" && owner == installation && !booking) return "upload";
    return "none";
  }
  bool LaterHolds(const std::string& installation) const {
    return Phase() == "planned" && later && free_disk < need && disk_installation == installation && choice == installation && !(booking && booking->installation == installation);
  }
  Json Status(const std::string& installation) const {
    Json s = Json::MakeObject();
    s.Set("phase", Phase());
    s.Set("hosted", Hosted());
    s.Set("choiceVersion", version);
    s.Set("deleteAt", Json());
    Json target;
    if (Chosen()) {
      target = Json::MakeObject();
      target.Set("id", Id(choice));
      target.Set("name", "Some Mac");
      target.Set("chosenAt", chosen_at);
    }
    s.Set("target", target);
    Json moving;
    if (booking) {
      moving = Json::MakeObject();
      moving.Set("computer", rows.count(booking->installation) ? Json(Id(booking->installation)) : Json());
      moving.Set("direction", booking->direction);
      moving.Set("stopping", booking->stopping);
    }
    s.Set("moving", moving);
    Json problem;
    if (Ending() && !disk_installation.empty() && free_disk < need && disk_installation == choice) {
      problem = Json::MakeObject();
      problem.Set("needBytes", need);
      problem.Set("freeBytes", free_disk);
      problem.Set("later", later);
    }
    s.Set("problem", problem);
    Json computers = Json::MakeArray();
    for (const auto& [one, row] : rows) {
      Json c = Json::MakeObject();
      c.Set("id", Id(one));
      c.Set("name", row.name);
      c.Set("syncsWithCloud", Syncs(one));
      c.Set("eligible", Syncs(one));
      computers.Push(std::move(c));
    }
    s.Set("computers", computers);
    s.Set("thisComputer", rows.count(installation) ? Json(Id(installation)) : Json());
    const std::string action = Action(installation);
    s.Set("action", action);
    s.Set("block", Phase() == "ended" || (action == "move" && !LaterHolds(installation)));
    s.Set("canClaim", Ending() && Syncs(installation) && choice != installation);
    return s;
  }
  Reply With(Reply r, const std::string& installation) const {
    r.body.Set("planEnd", Status(installation));
    return r;
  }

  void Retargeted(const std::string& installation, bool same) {
    Choose(installation);
    if (!same) disk_installation.clear(), later = false;
    if (booking && booking->direction == "to-personal" && booking->installation != installation) booking->stopping = true;
  }

  Reply Handle(const std::string& installation, const std::string& method, const std::string& path, const Json& body) {
    const auto text = [&body](const char* key) {
      const Json* v = body.Get(key);
      return v && v->is_string() ? v->as_string() : std::string();
    };
    const auto number = [&body](const char* key) {
      const Json* v = body.Get(key);
      return v && v->is_int() ? v->as_int() : int64_t{-1};
    };
    if (method != "GET") ++writes[path];
    if (path == "/api/computers/this" && method == "PUT") {
      rows[installation] = {text("name"), text("vault")};
      if (booking && booking->installation == installation && booking->direction == "to-personal" && booking->automatic && !(Hosted() && text("vault") == kVault)) booking->stopping = true;
      Reply r;
      r.body.Set("id", Id(installation));
      return r;
    }
    if (path == "/api/plan-end" && method == "GET") {
      Reply r;
      r.body = Status(installation);
      return r;
    }
    const bool known = rows.count(installation) != 0;
    if (path == "/api/plan-end/claim" || path == "/api/plan-end/retarget") {
      if (!known) return With(Refuse(409, "unknown_computer"), installation);
      if (!Ending()) return With(Refuse(409, "nothing_to_move"), installation);
      std::string target = installation;
      if (path == "/api/plan-end/retarget") {
        target.clear();
        for (const auto& [one, row] : rows) {
          if (Id(one) == text("computer") && Syncs(one)) target = one;
        }
        if (target.empty()) return With(Refuse(409, "invalid_target"), installation);
      } else if (!Syncs(installation)) {
        return With(Refuse(409, "not_syncing"), installation);
      }
      if (number("choiceVersion") != version) return With(Refuse(409, "claim_changed"), installation);
      Retargeted(target, target == installation && choice == installation);
      Reply r;
      r.body = Status(installation);
      return r;
    }
    if (path == "/api/plan-end/space") {
      if (!known) return With(Refuse(409, "unknown_computer"), installation);
      const bool mover = booking && booking->installation == installation && booking->direction == "to-personal";
      Reply ok;
      if (!Ending()) {
        ok.body = Status(installation);
        return mover ? ok : With(Refuse(409, "nothing_to_move"), installation);
      }
      if (!(Chosen() && choice == installation) && !mover) return With(Refuse(409, "not_target"), installation);
      const Json* wants_later = body.Get("later");
      const bool is_later = wants_later && wants_later->is_bool() && wants_later->as_bool();
      const bool short_of = number("freeBytes") < number("needBytes");
      if (short_of && is_later && Phase() != "planned") return With(Refuse(409, "later_unavailable"), installation);
      if (number("choiceVersion") != version) return With(Refuse(409, "claim_changed"), installation);
      disk_installation = installation;
      need = number("needBytes");
      free_disk = number("freeBytes");
      later = short_of && is_later;
      ++version;
      if (!short_of) passed[installation] = version;
      ok.body = Status(installation);
      return ok;
    }
    if (path == "/api/plan-end/cancel") {
      if (!known) return With(Refuse(409, "unknown_computer"), installation);
      if (booking || (!Hosted() && owner != installation)) {
        Reply r = Refuse(409, "move_first");
        Json hub;
        if (!Hosted() && !owner.empty()) {
          hub = Json::MakeObject();
          hub.Set("id", Id(owner));
          hub.Set("name", "Some Mac");
        }
        r.body.Set("hub", hub);
        return With(r, installation);
      }
      if (Hosted() && !Syncs(installation)) return With(Refuse(409, "not_syncing"), installation);
      if (!paid) return Refuse(404, "no_subscription");
      renews = false;
      Choose(installation);
      if (!Hosted()) armed = true;
      return With(Reply(), installation);
    }
    if (path == "/api/plan-end/resume") {
      if (!paid) return Refuse(409, "subscription_ended");
      if (renews) return Refuse(409, "not_resumable");
      Keep();
      return With(Reply(), installation);
    }
    return Refuse(404, "not_found");
  }

  // ---- The hosted move routes, as the driver uses them ----
  std::string Book(const std::string& installation, const std::string& direction, int64_t choice_version) {
    if (booking) return booking->installation == installation && booking->direction == direction ? std::string() : "otherMove";
    if (direction == "to-personal") {
      if (!Hosted()) return "notTarget";
      if (choice_version > 0 && (!Ending() || !Chosen() || choice != installation || choice_version != version)) return "notTarget";
      if (!Syncs(installation)) return "notMember";
    } else if (Hosted() || owner != installation || !Renewing()) {
      return "planEnded";
    }
    booking = Booking{installation, direction, direction == "to-personal" && Ending(), false};
    return std::string();
  }
  void Publish(const std::string& installation) {
    if (booking->direction == "to-personal") {
      hosting = "personal";
      owner = installation;
      armed = !Renewing();
    } else {
      hosting = "cloud";
      owner.clear();
      armed = false;
    }
    booking.reset();
    disk_installation.clear();
    later = false;
  }
  void Close(const std::string& installation) {
    if (booking && booking->installation == installation) booking.reset();
  }
};

struct World;

// One computer: the engine's host, with HostedMove played (a record that survives a restart, a driver that goes on a step at a time).
struct Machine : pe::Host {
  World* world = nullptr;
  std::string installation;
  // What survives a restart.
  std::string records;
  struct Move {
    bool present = false, settled = false;
    std::string direction, state, problem;
    int stamp = 0, progress = 0;
    int64_t choice_version = 0, need = 0, free_disk = -1;
  } move;
  bool signed_in = true;
  std::string account_id = kAccount;
  int session = 1;
  bool cloud = true, hub = false, hub_running = true, hub_move = false, plan_inactive = false, online = true;
  int64_t library = 4 * kGiB, free_disk = 100 * kGiB;
  int copy_steps = 3;  // how long a move copies
  std::string name = "Desk";
  // Of this run.
  std::unique_ptr<pe::Engine> engine;
  int epoch = 0;
  bool crashed = false;
  bool cancel_asked = false;  // HostedMove keeps a cancel in memory until the driver has it
  int64_t wake_at = -1;
  int writes_until_crash = -1;
  bool dies_on_cancel = false;  // the driver writes a cancel down and the browser stops before anything else does
  // What the checks look at.
  int durable_writes = 0;
  int started_home = 0, started_upload = 0;
  int64_t person_cancelled_choice = 0;  // the choice behind the move the person cancelled, 0 for none
  bool person_asked = false;            // the person pressed cancel, and the driver has not acted on it yet
  int64_t seen_chosen_at = 0;           // the choice in the last status this computer was given
  std::vector<std::string> sent, trace;
  std::function<std::optional<std::pair<int, std::string>>(const std::string&)> answer_instead;

  pe::Account account() override { return signed_in ? pe::Account{account_id, std::to_string(session)} : pe::Account{}; }
  bool StillSignedIn(const std::string& id) override { return signed_in && id == account_id; }
  pe::Here here(const std::string& id) override {
    pe::Here h;
    h.hub_move = hub_move;
    h.cloud_computer = cloud && id == kAccount;
    h.open_vault = h.cloud_computer ? kVault : "";
    h.hosts_hub = hub && id == kAccount;
    h.hub_running = hub_running;
    h.plan_inactive = plan_inactive;
    h.name = name;
    if (move.present) {
      h.move.kept = !move.settled;
      h.move.id = std::to_string(move.stamp) + ":" + move.direction;
      h.move.direction = move.direction;
      h.move.state = move.state;
      h.move.problem = move.problem;
      h.move.can_cancel = !move.settled && (move.state == "starting" || move.state == "copying");
      h.move.need_bytes = move.need;
      h.move.free_bytes = move.free_disk;
    }
    return h;
  }
  void Send(const std::string& method, const std::string& path, const std::string& body, std::function<void(int, std::string)> done) override;
  void Measure(std::function<void(int64_t, int64_t)> done) override;
  void Start(const std::string& direction, int64_t choice_version, std::function<void(std::string)> done);
  void StartHome(int64_t choice_version, std::function<void(std::string)> done) override { Start("home", choice_version, std::move(done)); }
  void StartUpload(std::function<void(std::string)> done) override { Start("upload", 0, std::move(done)); }
  void CancelMove() override {
    if (crashed || !move.present || move.settled) return;
    cancel_asked = true;
    if (dies_on_cancel) {
      dies_on_cancel = false;
      crashed = true;  // nothing the engine does from here on is kept
      Drive();         // what the move's own record says after the restart
    }
  }
  void RetryMove() override {
    if (!crashed && move.problem == "disk" && !move.settled && move.state == "starting") move.problem.clear();
  }
  std::string Load() override { return records; }
  void Save(const std::string& text) override {
    if (crashed) return;
    records = text;
    Wrote();
  }
  int64_t Now() override;
  void Wake(int64_t delay_ms) override;
  void ViewChanged() override {}
  void Trace(const std::string& line) override { trace.push_back(line); }

  void Wrote() {
    ++durable_writes;
    if (writes_until_crash >= 0 && writes_until_crash-- == 0) crashed = true;
  }
  void Changed() {  // HostedMove's subscribers
    if (!crashed && engine) engine->Touched();
  }
  void Launch() {
    ++epoch;
    crashed = false;
    cancel_asked = false;
    person_asked = false;
    wake_at = -1;
    engine = std::make_unique<pe::Engine>(this);
    engine->Start();
  }
  int Sent(const std::string& what) const { return static_cast<int>(std::count(sent.begin(), sent.end(), what)); }
  bool Traced(const std::string& part) const {
    return std::any_of(trace.begin(), trace.end(), [&part](const std::string& line) { return line.find(part) != std::string::npos; });
  }
  void Drive();  // one step of the move's driver
  void Saw(const Json& status) {
    const Json* target = status.Get("target");
    const Json* chosen = target && target->is_object() ? target->Get("chosenAt") : nullptr;
    seen_chosen_at = chosen ? chosen->as_int() : 0;
    // A status that no longer asks for the move lets go of what the person's cancel held.
    const Json* action = status.Get("action");
    if (action && action->as_string() != "move") person_cancelled_choice = 0;
  }
};

struct World {
  Service service;
  int64_t now = 1000;
  std::multimap<int64_t, std::function<void()>> events;
  std::vector<std::unique_ptr<Machine>> machines;
  uint32_t random = 1;
  int lose_request = 0, lose_answer = 0, never_answer = 0, crash = 0;  // per cent
  int stamps = 0;
  std::vector<std::string> broken;

  explicit World(int count = 1) {
    for (int i = 0; i < count; ++i) {
      auto m = std::make_unique<Machine>();
      m->world = this;
      m->installation = std::string(1, static_cast<char>('a' + i));
      service.rows[m->installation] = {"Desk", kVault};
      machines.push_back(std::move(m));
    }
  }
  Machine& a() { return *machines[0]; }
  Machine& b() { return *machines[1]; }
  uint32_t Random(uint32_t below) {
    random = random * 1664525u + 1013904223u;
    return (random >> 8) % below;
  }
  bool Chance(int per_cent) { return static_cast<int>(Random(100)) < per_cent; }
  void After(int64_t delay, std::function<void()> event) { events.emplace(now + delay, std::move(event)); }
  void Broken(const std::string& what) {
    if (broken.size() < 20) broken.push_back(what);
  }
  void Launch() {
    for (auto& m : machines) m->Launch();
  }
  // Goes on until `until`, event by event.
  void Run(int64_t until) {
    int here = 0;
    for (;;) {
      int64_t next = events.empty() ? until + 1 : events.begin()->first;
      Machine* woken = nullptr;
      for (auto& m : machines) {
        if (m->wake_at >= 0 && m->wake_at < next) next = m->wake_at, woken = m.get();
      }
      if (next > until) break;
      here = next == now ? here + 1 : 0;
      if (here > 2000) {
        Broken("spins");
        break;
      }
      now = std::max(now, next);
      if (woken) {
        woken->wake_at = -1;
        woken->engine->Tick();
      } else {
        auto event = std::move(events.begin()->second);
        events.erase(events.begin());
        event();
      }
      for (auto& m : machines) {
        if (crash > 0 && !m->crashed && m->durable_writes > 0 && Chance(crash) && Chance(10)) m->crashed = true;
        if (m->crashed) m->Launch();
      }
    }
    now = until;
  }
  void Go(int64_t duration) { Run(now + duration); }
  // The drivers step once a second while they have something to do.
  void Drivers() {
    for (auto& m : machines) {
      if (!m->crashed) m->Drive();
      if (m->crashed) m->Launch();
    }
    After(kSecond, [this] { Drivers(); });
  }
};

int64_t Machine::Now() { return world->now; }
void Machine::Wake(int64_t delay_ms) {
  if (!crashed) wake_at = world->now + delay_ms;
}
void Machine::Send(const std::string& method, const std::string& path, const std::string& body, std::function<void(int, std::string)> done) {
  if (crashed) return;
  sent.push_back(method + " " + path);
  const int run = epoch;
  world->After(50 + world->Random(200), [this, run, method, path, body, done = std::move(done)] {
    const bool lost = !online || world->Chance(world->lose_request);
    Reply reply;
    if (!lost) reply = world->service.Handle(installation, method, path, body.empty() ? Json::MakeObject() : crescent::sync::ParseJson(body));
    if (run != epoch) return;  // restarted meanwhile: the answer is for nobody
    if (world->Chance(world->never_answer)) return;
    const bool deaf = lost || world->Chance(world->lose_answer);
    std::string text = deaf ? std::string() : crescent::sync::CanonicalJson(reply.body);
    int http = deaf ? 0 : reply.http;
    if (!deaf && answer_instead) {
      if (auto other = answer_instead(method + " " + path)) http = other->first, text = other->second;
    }
    if (!deaf && reply.body.Get("phase")) Saw(reply.body);
    if (!deaf && reply.body.Get("planEnd")) Saw(*reply.body.Get("planEnd"));
    done(http, text);
  });
}
void Machine::Measure(std::function<void(int64_t, int64_t)> done) {
  if (crashed) return;
  const int run = epoch;
  world->After(20, [this, run, done = std::move(done)] {
    if (run == epoch) done(cloud ? library : -1, free_disk);
  });
}
void Machine::Start(const std::string& direction, int64_t choice_version, std::function<void(std::string)> done) {
  if (crashed) return;
  if (move.present && !move.settled) world->Broken("a second move started while one is kept");
  if (direction == "home") {
    ++started_home;
    if (choice_version > 0 && world->service.passed[installation] != choice_version) world->Broken("a move home started without a passing disk check");
    if (choice_version > 0 && person_cancelled_choice && person_cancelled_choice == world->service.chosen_at) world->Broken("a move the person cancelled started again by itself");
  } else {
    ++started_upload;
  }
  std::string refused = !signed_in ? "account" : hub_move ? "hubMove" : direction == "home" && !cloud ? "notCloud" : direction == "upload" && !hub ? "notHub" : "";
  if (refused.empty()) {
    move = {true, false, direction, "starting", "", ++world->stamps, 0, choice_version, 0, -1};
    cancel_asked = false;
    person_asked = false;
    Wrote();
    Changed();
  }
  const int run = epoch;
  world->After(100, [this, run, refused, done = std::move(done)] {
    if (run == epoch) done(refused);
  });
}
void Machine::Drive() {
  if (!move.present || move.settled || !online || !signed_in) return;
  Service& s = world->service;
  const std::string direction = move.direction == "home" ? "to-personal" : "to-cloud";
  const auto end = [this, &s](const std::string& state, const std::string& problem) {
    s.Close(installation);
    move.state = state;
    move.problem = problem;
    move.settled = true;
  };
  const bool mine = s.booking && s.booking->installation == installation;
  if (cancel_asked) {
    if (person_asked && move.choice_version > 0 && seen_chosen_at == s.chosen_at) person_cancelled_choice = s.chosen_at;
    end("cancelled", "");
  } else if (move.state == "starting") {
    const int64_t need = pe::SpaceNeed(library, 0);
    if (move.direction == "home" && free_disk < need) {
      if (move.problem == "disk" && move.need == need && move.free_disk == free_disk) return;
      move.problem = "disk";
      move.need = need;
      move.free_disk = free_disk;
    } else {
      const std::string refused = s.Book(installation, direction, move.choice_version);
      if (!refused.empty()) {
        end("failed", refused);
      } else {
        move.state = "copying";
        move.problem.clear();
      }
    }
  } else if (!mine) {
    end("cancelled", "refused");
  } else if (s.booking->stopping) {
    end("cancelled", "refused");
  } else if (move.direction == "home" && free_disk < library) {
    end("cancelled", "disk");
  } else if (++move.progress >= copy_steps) {
    s.Publish(installation);
    move.state = "done";
    move.settled = true;
    if (move.direction == "home") cloud = false, hub = true;
    else hub = false, cloud = true;
  } else {
    return;  // copying
  }
  Wrote();
  Changed();
}

// ---- What the engine does ----

// The person presses cancel on the move under way on `m`.
void PersonCancels(World& w, Machine& m) {
  (void)w;
  if (!m.move.present || m.move.settled) return;
  m.cancel_asked = true;
  m.person_asked = true;
}

void Settle(World& w) {
  w.Drivers();
  w.Launch();
  w.Go(10 * kSecond);
}

std::string Said(pe::Engine& engine, World& w, std::function<void(pe::Engine&, pe::Engine::Done)> choose) {
  auto said = std::make_shared<std::string>("unanswered");
  choose(engine, [said](std::string code) { *said = code; });
  w.Go(10 * kSecond);
  return *said;
}
std::string Claim(World& w, Machine& m) {
  return Said(*m.engine, w, [](pe::Engine& e, pe::Engine::Done d) { e.Claim(d); });
}
std::string TryAgain(World& w, Machine& m) {
  return Said(*m.engine, w, [](pe::Engine& e, pe::Engine::Done d) { e.SpaceCheck(false, d); });
}
std::string Later(World& w, Machine& m) {
  return Said(*m.engine, w, [](pe::Engine& e, pe::Engine::Done d) { e.SpaceCheck(true, d); });
}
std::string CancelPlan(World& w, Machine& m) {
  return Said(*m.engine, w, [](pe::Engine& e, pe::Engine::Done d) { e.CancelPlan(d); });
}
std::string ResumePlan(World& w, Machine& m) {
  return Said(*m.engine, w, [](pe::Engine& e, pe::Engine::Done d) { e.ResumePlan(d); });
}

void Sound(const World& w, const std::string& where) { Check(w.broken.empty(), where + (w.broken.empty() ? "" : ": " + w.broken.front())); }

void PlanEndMoves() {
  {  // The plan ends: the chosen computer checks its disk, says what it found and takes the library.
    World w;
    Settle(w);
    Check(w.a().started_home == 0 && w.service.rows["a"].vault == kVault && w.a().engine->view().phase == "none", "nothing while the plan runs");
    Check(w.a().sent.size() >= 2 && w.a().sent[0] == "PUT /api/computers/this" && w.a().sent[1] == "GET /api/plan-end", "a launch says who this is, then reads the status");
    w.service.Web("a");
    w.a().engine->Read();
    w.Go(kMinute);
    Check(w.a().started_home == 1 && w.a().Sent("POST /api/plan-end/space") == 1 && w.a().hub && w.service.hosting == "personal", "planned: the library came here once");
    Check(!w.a().engine->view().block && w.service.rows["a"].vault.empty(), "and this computer says it no longer syncs with Crescent Cloud");
    Sound(w, "a plain move home");
  }
  {  // Another computer is chosen: this one stays out of it.
    World w(2);
    Settle(w);
    w.service.Web("b");
    w.a().online = true;
    w.Go(kHour);
    Check(w.a().started_home == 0 && w.b().started_home == 1 && w.service.owner == "b", "only the chosen computer moves it");
    Sound(w, "two computers");
  }
  {  // Short of space: told, nothing started; space freed: Try again.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(kMinute);
    Check(w.a().started_home == 0 && w.a().Sent("POST /api/plan-end/space") == 1 && w.service.free_disk == kGiB && w.a().engine->view().block, "short: reported, not started, blocked");
    Check(w.a().engine->view().need_bytes == pe::SpaceNeed(4 * kGiB, 0) && w.a().engine->view().free_bytes == kGiB, "the figures are there for the screens");
    Check(Later(w, w.a()) == "laterUnavailable", "no Later once the plan has ended");
    Check(TryAgain(w, w.a()) == "disk" && w.a().started_home == 0, "still short");
    w.a().free_disk = 100 * kGiB;
    Check(TryAgain(w, w.a()) == "" && w.a().started_home == 1, "freed: Try again moves it");
    w.Go(kMinute);
    Sound(w, "short of space");
  }
  {  // Short, looked at again by itself every quarter of an hour, not all the time.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(kHour);
    Check(w.a().Sent("POST /api/plan-end/space") >= 3 && w.a().Sent("POST /api/plan-end/space") <= 6 && w.a().started_home == 0, "a short disk is not hammered");
    w.a().free_disk = 100 * kGiB;
    w.Go(kHour);
    Check(w.a().started_home == 1 && w.a().hub, "and moves by itself once there is room");
    Sound(w, "short, then not");
  }
  {  // Later, while the plan is still paid.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Web("a");
    w.a().engine->Read();
    w.Go(kMinute);
    Check(Later(w, w.a()) == "" && !w.a().engine->view().block, "Later: not blocked");
    w.a().free_disk = 100 * kGiB;
    w.Go(kHour);
    Check(w.a().started_home == 0 && !w.a().engine->view().block, "and not started, even with room");
    w.service.Lapse();
    w.Go(kHour);
    Check(w.a().started_home == 1 && w.a().hub, "once the plan ends it moves");
    Sound(w, "later");
  }
  {  // The person cancels the move: it stays cancelled until they ask again.
    World w;
    Settle(w);
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(1500);
    Check(w.a().move.present && !w.a().move.settled, "under way");
    PersonCancels(w, w.a());
    w.Go(2 * kHour);
    Check(w.a().started_home == 1 && w.a().engine->view().held == "cancelled" && w.a().engine->view().block, "held, and still blocked");
    w.a().Launch();
    w.Go(kHour);
    Check(w.a().started_home == 1 && w.a().engine->view().held == "cancelled", "held across a restart");
    w.a().person_cancelled_choice = 0;
    Check(TryAgain(w, w.a()) == "", "Try again");
    w.Go(kMinute);
    Check(w.a().started_home == 2 && w.a().hub, "and it moves");
    Sound(w, "the person's cancel");
  }
  {  // A new choice of this computer lets a held move go on.
    World w;
    Settle(w);
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(1500);
    PersonCancels(w, w.a());
    w.Go(kMinute);
    w.service.Choose("a");  // picked again on the account page
    w.Go(kHour);
    Check(w.a().started_home == 2 && w.a().hub, "a new choice moves it");
    Sound(w, "chosen again");
  }
  {  // Another computer takes over while this one is moving: this one closes its move and the other does it.
    World w(2);
    Settle(w);
    w.a().copy_steps = 60;  // a minute of copying, in which the second is chosen
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(1500);
    Check(w.a().move.present, "under way on the first");
    std::string said = Claim(w, w.b());
    if (said == "changed") said = Claim(w, w.b());  // the first computer's disk report moved the version on
    Check(said == "", "the second claims: " + said);
    w.Go(kHour);
    Check(w.service.owner == "b" && w.b().started_home == 1 && w.a().started_home == 1 && w.a().move.state == "cancelled", "the second has it");
    Check(w.a().engine->view().held.empty(), "nothing is held on the first: it was not the person's cancel");
    Sound(w, "a claim during a move");
  }
  {  // The service closes a move it gave up waiting for: it starts again by itself.
    World w;
    Settle(w);
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(1500);
    w.service.booking.reset();
    w.Go(kHour);
    Check(w.a().started_home == 2 && w.a().hub, "started again");
    Sound(w, "abandoned");
  }
  {  // Keep while moving: the move closes and nothing is moved.
    World w;
    Settle(w);
    w.service.Web("a");
    w.a().engine->Read();
    w.Go(1500);
    Check(w.a().move.present && !w.a().move.settled, "moving");
    w.service.Keep();
    w.Go(kHour);
    Check(w.service.hosting == "cloud" && w.a().move.state == "cancelled" && !w.a().engine->view().block && w.a().started_home == 1, "kept on Crescent Cloud");
    Sound(w, "Keep during a move");
  }
  {  // Disk runs out during the download: the move ends, the shortfall is told, and it is not started again at once.
    World w;
    Settle(w);
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(1500);
    w.a().free_disk = kGiB;
    w.Go(kMinute);
    Check(w.a().move.problem == "disk" && w.a().move.state == "cancelled", "ran out");
    Check(w.service.free_disk == kGiB && !w.service.later, "the shortfall is told");
    Check(w.a().started_home == 1, "not started again while short");
    w.a().free_disk = 100 * kGiB;
    w.Go(kHour);
    Check(w.a().hub && w.a().started_home == 2, "moved once there is room");
    Sound(w, "out of space under way");
  }
  {  // A move between two computers is under way here: nothing starts until it is over.
    World w;
    Settle(w);
    w.a().hub_move = true;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(kHour);
    Check(w.a().started_home == 0, "waits for the other move");
    w.a().hub_move = false;
    w.Go(kMinute);
    Check(w.a().started_home == 1, "then starts");
    Sound(w, "a move of the Hub");
  }
  {  // The plan runs again: the library goes back by itself, retrying as long as the status asks.
    World w;
    Settle(w);
    w.service.Web("a");
    w.a().engine->Read();
    w.Go(kMinute);
    Check(w.a().hub && w.service.Phase() == "moved", "home");
    w.service.Resubscribe();
    w.a().hub_running = false;
    w.a().engine->Read();
    w.Go(kHour);
    Check(w.a().started_upload == 0 && !w.a().engine->view().block, "waits for the Hub, blocking nothing");
    w.a().hub_running = true;
    w.Go(kHour);
    Check(w.a().started_upload == 1 && w.a().cloud && w.service.Phase() == "none", "uploaded");
    w.Go(kHour);
    Check(w.a().started_upload == 1 && w.service.rows["a"].vault == kVault, "once, and it says it syncs again");
    Sound(w, "upload");
  }
}

void PlanEndCancel() {
  {  // Cancel from this computer: the library comes home, then the plan is cancelled.
    World w;
    Settle(w);
    Check(CancelPlan(w, w.a()) == "moving", "the library comes first");
    w.Go(kMinute);
    Check(w.a().hub && !w.service.renews && w.a().Sent("POST /api/plan-end/cancel") == 1 && w.a().engine->view().wish.empty() && w.a().engine->view().error.empty(), "moved, then cancelled");
    Sound(w, "cancel from here");
  }
  {  // On the Hub: cancelled at once.
    World w;
    w.service.hosting = "personal";
    w.service.owner = "a";
    w.a().cloud = false, w.a().hub = true;
    w.service.rows["a"].vault.clear();
    Settle(w);
    Check(CancelPlan(w, w.a()) == "" && !w.service.renews && w.a().started_home == 0, "the Hub cancels directly");
    Sound(w, "cancel on the Hub");
  }
  {  // A restart between the wish and the end goes on with it.
    World w;
    Settle(w);
    std::string said;
    w.a().engine->CancelPlan([&said](std::string code) { said = code; });
    w.Go(500);
    Check(said == "moving" && w.a().engine->view().wish == "cancel" && w.a().move.present, "wished and shown while it moves");
    w.a().Launch();
    w.Go(kMinute);
    Check(w.a().hub && !w.service.renews, "cancelled after the restart");
    Sound(w, "cancel across a restart");
  }
  {  // The person cancels the move: the wish goes with it.
    World w;
    Settle(w);
    w.a().engine->CancelPlan(nullptr);
    w.Go(500);
    Check(w.a().move.present && !w.a().move.settled, "moving for the wish");
    PersonCancels(w, w.a());
    w.Go(kHour);
    Check(w.service.renews && w.a().engine->view().wish.empty() && w.a().started_home <= 1 && w.a().Sent("POST /api/plan-end/cancel") == 0, "nothing cancelled, nothing moved again");
    Sound(w, "cancel of the move");
  }
  {  // No room: nothing is started and no wish is kept.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    Check(CancelPlan(w, w.a()) == "disk" && w.a().engine->view().wish.empty() && w.a().started_home == 0, "no room, no wish");
  }
  {  // Billing does not answer after the move: said as "moved but not cancelled".
    World w;
    Settle(w);
    w.a().answer_instead = [](const std::string& what) -> std::optional<std::pair<int, std::string>> {
      if (what != "POST /api/plan-end/cancel") return std::nullopt;
      return std::pair<int, std::string>{502, "{\"error\":\"billing_unavailable\"}"};
    };
    CancelPlan(w, w.a());
    w.Go(kHour);
    Check(w.a().hub && w.a().engine->view().error == "movedNotCancelled" && w.a().engine->view().wish.empty(), "moved but not cancelled");
    Check(w.a().Sent("POST /api/plan-end/cancel") == 1, "and not asked again by itself");
  }
  {  // The cancel's answer is lost: asked again, cancelled once in effect.
    World w;
    Settle(w);
    int lost = 1;
    w.a().answer_instead = [&lost](const std::string& what) -> std::optional<std::pair<int, std::string>> {
      if (what != "POST /api/plan-end/cancel" || lost-- <= 0) return std::nullopt;
      return std::pair<int, std::string>{0, ""};
    };
    CancelPlan(w, w.a());
    w.Go(kHour);
    Check(w.a().Sent("POST /api/plan-end/cancel") == 2 && !w.service.renews && w.a().engine->view().wish.empty(), "asked again after no answer");
  }
  {  // Another computer holds the library: the person is told.
    World w(2);
    w.service.hosting = "personal";
    w.service.owner = "b";
    w.a().cloud = false;
    w.service.rows["a"].vault.clear();
    Settle(w);
    Check(CancelPlan(w, w.a()) == "moveFirst" && w.service.renews, "move it from the other computer first");
  }
  {  // Keep.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Web("a");
    w.a().engine->Read();
    w.Go(kMinute);
    Check(ResumePlan(w, w.a()) == "" && w.service.renews && !w.a().engine->view().block, "kept");
    Check(ResumePlan(w, w.a()) == "notResumable", "and kept again says so");
  }
}

void PlanEndChoices() {
  World w(2);
  Settle(w);
  w.service.Lapse();
  w.service.Choose("a");
  w.a().free_disk = w.b().free_disk = kGiB;
  w.a().engine->Read();
  w.Go(kMinute);
  w.b().engine->Read();
  w.Go(kMinute);
  std::string first = "unanswered", second = "unanswered";
  w.b().engine->Claim([&first](std::string code) { first = code; });
  w.b().engine->Claim([&second](std::string code) { second = code; });
  w.Go(kMinute);
  Check(first == "" && second == "busy" && w.service.writes["/api/plan-end/claim"] == 1, "a double click claims once");
  w.service.Choose("a");  // someone else chooses meanwhile: this computer has an old version
  w.b().online = true;
  Check(Claim(w, w.b()) == "changed" && w.b().engine->view().target && w.b().engine->view().target->id == "c-a", "the newer choice stands and is shown");
  std::string again = Claim(w, w.b());
  if (again == "changed") again = Claim(w, w.b());  // (the first computer heard that it is chosen, and its disk report moved the version on)
  Check(again == "", "and the next try has its version");
  Check(Said(*w.b().engine, w, [](pe::Engine& e, pe::Engine::Done d) { e.Retarget("c-a", d); }) == "" && w.service.choice == "a", "choose another computer");
  Check(Said(*w.b().engine, w, [](pe::Engine& e, pe::Engine::Done d) { e.Retarget("c-nobody", d); }) == "invalidTarget", "one that cannot be chosen");
  w.b().online = false;
  Check(Claim(w, w.b()) == "offline", "offline is said");
  Sound(w, "choices");
}

void PlanEndKeeping() {
  {  // What is kept says it was blocked, with the network away at launch; nothing is started on it.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(kMinute);
    w.a().online = false;
    w.a().free_disk = 100 * kGiB;
    w.a().Launch();
    w.Go(kHour);
    Check(w.a().engine->view().block && w.a().engine->view().from_disk && w.a().started_home == 0, "blocked from disk, not acted on");
    Check(w.a().engine->view().unreachable, "and said to be unreachable");
    w.a().online = true;
    w.Go(kHour);
    Check(!w.a().engine->view().from_disk && !w.a().engine->view().unreachable && w.a().hub, "then read and done");
    Sound(w, "offline at launch");
  }
  {  // A computer that never synced the library is not blocked; one that did still is at a launch that cannot open its store or reach the service.
    World w(2);
    w.b().cloud = false;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Lapse();
    w.a().engine->Read();
    w.b().engine->Read();
    w.Go(kMinute);
    Check(w.a().engine->view().block && w.a().engine->view().of_library, "the computer that syncs it is blocked");
    Check(w.b().engine->view().known && !w.b().engine->view().block && !w.b().engine->view().of_library, "the one that never did is not");
    w.a().cloud = false;
    w.a().online = false;
    w.a().Launch();
    w.Go(kMinute);
    Check(w.a().engine->view().block && w.a().engine->view().of_library && !w.a().engine->view().cloud_computer, "remembered to have synced it");
    w.b().online = false;
    w.b().Launch();
    w.Go(kMinute);
    Check(w.b().engine->view().from_disk && !w.b().engine->view().block, "and nothing is remembered for the other");
  }
  {  // Two computers are blocked; one takes the library, and the other hears of it within about a minute, not at the next quarter of an hour.
    World w(2);
    Settle(w);
    w.service.Lapse();
    w.a().engine->Read();
    w.b().engine->Read();
    w.Go(kMinute);
    Check(w.a().engine->view().block && w.b().engine->view().block, "both are blocked while nobody is chosen");
    w.service.Choose("a");
    w.Go(3 * kMinute);
    Check(w.a().hub && !w.a().engine->view().block, "the chosen one read that by itself and took the library");
    Check(!w.b().engine->view().block && w.b().engine->view().phase == "moved", "and the other is free again");
    const int reads = w.b().Sent("GET /api/plan-end");
    w.Go(10 * kMinute);
    Check(w.b().Sent("GET /api/plan-end") == reads, "which then reads as seldom as before");
    Sound(w, "blocked computers read often");
  }
  {  // The move is done and the service cannot be asked: the old answer does not keep this computer blocked.
    World w;
    Settle(w);
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(1500);
    w.a().answer_instead = [](const std::string& what) -> std::optional<std::pair<int, std::string>> {
      if (what != "GET /api/plan-end") return std::nullopt;
      return std::pair<int, std::string>{0, ""};
    };
    w.Go(kMinute);
    Check(w.a().hub && w.a().engine->view().resolved && !w.a().engine->view().block, "not blocked on an old answer");
    w.a().Launch();
    w.Go(kMinute);
    Check(w.a().engine->view().from_disk && !w.a().engine->view().block, "nor after a restart");
  }
  {  // Answers that cannot be read change nothing; a phone's status is never acted on.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(kMinute);
    for (const std::string& body : {std::string("<html>"), std::string("{}"), std::string("{\"phase\":\"none\",\"action\":\"none\",\"block\":\"no\",\"choiceVersion\":1}")}) {
      w.a().answer_instead = [body](const std::string& what) -> std::optional<std::pair<int, std::string>> {
        if (what != "GET /api/plan-end") return std::nullopt;
        return std::pair<int, std::string>{200, body};
      };
      w.a().engine->Read();
      w.Go(kMinute);
      Check(w.a().engine->view().block && w.a().engine->view().action == "move", "unreadable: nothing changes: " + body);
    }
    w.a().free_disk = 100 * kGiB;
    const int before = w.a().started_home;
    w.a().answer_instead = [&w](const std::string& what) -> std::optional<std::pair<int, std::string>> {
      if (what != "GET /api/plan-end") return std::nullopt;
      Json phone = w.service.Status("nobody");
      phone.Set("computerSessionRequired", true);
      phone.Set("block", false);
      return std::pair<int, std::string>{200, crescent::sync::CanonicalJson(phone)};
    };
    w.a().engine->Read();
    w.Go(5 * kMinute);
    Check(w.a().engine->view().sign_in_again && w.a().engine->view().block && w.a().started_home == before, "sign in again, and the last answer for this computer stays");
  }
  {  // A service that knows no plan ends.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(kMinute);
    Check(w.a().engine->view().block, "blocked");
    w.a().answer_instead = [](const std::string&) -> std::optional<std::pair<int, std::string>> { return std::pair<int, std::string>{404, "{\"error\":\"not_found\"}"}; };
    w.a().engine->Read();
    w.Go(kHour);
    Check(!w.a().engine->view().block && !w.a().engine->view().known, "as if no plan ends");
    Check(w.a().Sent("PUT /api/computers/this") <= 2, "and not told again and again");
    w.a().Launch();
    w.Go(kMinute);
    Check(!w.a().engine->view().block, "nor after a restart");
  }
  {  // When the status is read.
    World w;
    Settle(w);
    const int at_start = w.a().Sent("GET /api/plan-end");
    w.a().engine->Focused();
    w.Go(5 * kSecond);
    Check(w.a().Sent("GET /api/plan-end") == at_start, "focus within a minute of a read reads nothing");
    w.Go(kMinute);
    w.a().engine->Focused();
    w.Go(5 * kSecond);
    w.a().engine->Focused();
    w.Go(5 * kSecond);
    Check(w.a().Sent("GET /api/plan-end") == at_start + 1, "focus reads, at most once a minute");
    w.Go(16 * kMinute);
    Check(w.a().Sent("GET /api/plan-end") == at_start + 2, "and every quarter of an hour");
    w.a().plan_inactive = true;
    w.a().engine->Touched();
    w.Go(5 * kSecond);
    Check(w.a().Sent("GET /api/plan-end") == at_start + 3, "and at once when the sync service says the plan is not active");
    w.a().engine->Touched();
    w.Go(5 * kSecond);
    Check(w.a().Sent("GET /api/plan-end") == at_start + 3, "once");
  }
  {  // What this computer says of itself.
    World w;
    Settle(w);
    Check(w.a().Sent("PUT /api/computers/this") == 1, "once at launch");
    w.Go(kHour);
    Check(w.a().Sent("PUT /api/computers/this") == 1, "not again for nothing");
    w.a().name = "Study";
    w.a().engine->Touched();
    w.Go(kMinute);
    Check(w.a().Sent("PUT /api/computers/this") == 2 && w.service.rows["a"].name == "Study", "a new name");
    w.a().cloud = false;
    w.a().engine->Touched();
    w.Go(kMinute);
    Check(w.a().Sent("PUT /api/computers/this") == 3 && w.service.rows["a"].vault.empty(), "no longer syncing");
    ++w.a().session;
    w.a().engine->Touched();
    w.Go(kMinute);
    Check(w.a().Sent("PUT /api/computers/this") == 4, "a new sign-in");
  }
  {  // A move home under way keeps the library in every report, also after a restart while its pairing is closed.
    World w;
    Settle(w);
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(1500);
    Check(w.a().move.present && !w.a().move.settled, "moving");
    w.a().cloud = false;  // the pairing is set aside while the role is taken up
    w.a().name = "Renamed";
    w.a().engine->Touched();
    w.Go(300);
    Check(w.service.rows["a"].vault == kVault, "the library is still named");
  }
  {  // The service forgot this computer (too many, an ended session): it says who it is again, not at once.
    World w;
    Settle(w);
    w.service.rows.erase("a");
    w.Go(kHour);
    Check(w.service.rows.count("a") == 1 && w.a().Sent("PUT /api/computers/this") == 2, "told again");
  }
  {  // A request that is never answered does not stop the rest.
    World w;
    w.never_answer = 100;
    Settle(w);
    w.Go(kMinute);
    w.never_answer = 0;
    w.Go(10 * kMinute);
    Check(w.a().engine->view().known && !w.a().engine->view().from_disk, "given up and asked again");
  }
}

void PlanEndAccounts() {
  {  // Signed out: nothing is shown, and what was kept for the account is dropped.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(kMinute);
    Check(w.a().engine->view().block && w.a().records.find(kAccount) != std::string::npos, "blocked and kept");
    w.a().signed_in = false;
    w.a().engine->Touched();
    w.Go(kMinute);
    Check(!w.a().engine->view().signed_in && !w.a().engine->view().block && w.a().records.find(kAccount) == std::string::npos, "signed out");
    Check(Claim(w, w.a()) == "signedOut", "nothing can be chosen");
  }
  {  // Signed out, or into another account, while an answer is on its way: it is for nobody.
    World w;
    Settle(w);
    w.service.Lapse();
    w.service.Choose("a");
    std::string said = "unanswered";
    w.a().engine->Claim([&said](std::string code) { said = code; });
    w.Go(20);
    w.a().signed_in = false;
    w.a().engine->Touched();
    w.Go(kMinute);
    Check(said == "signedOut" && !w.a().engine->view().known && w.a().started_home == 0, "the answer is dropped");
    w.a().signed_in = true;
    w.a().account_id = "account2";
    w.a().cloud = false;
    w.a().answer_instead = [](const std::string& what) -> std::optional<std::pair<int, std::string>> {
      if (what != "GET /api/plan-end") return std::nullopt;
      return std::pair<int, std::string>{0, ""};
    };
    w.a().engine->Touched();
    w.Go(kMinute);
    Check(w.a().engine->view().signed_in && !w.a().engine->view().known && !w.a().engine->view().block, "another account starts with nothing");
  }
}

// What must not happen around a restart, a late answer or a change under way.
void PlanEndGuards() {
  {  // The answer kept on disk is shown, never acted on: an upload asked for before a restart waits for a fresh read.
    World w;
    Settle(w);
    w.service.Web("a");
    w.a().engine->Read();
    w.Go(kMinute);
    w.service.Resubscribe();
    w.a().hub_running = false;
    w.a().engine->Read();
    w.Go(kMinute);
    w.a().online = false;
    w.a().hub_running = true;
    w.a().Launch();
    w.Go(kHour);
    Check(w.a().engine->view().action == "upload" && w.a().engine->view().from_disk && w.a().started_upload == 0, "nothing is started on the answer kept on disk");
    w.a().online = true;
    w.Go(kHour);
    Check(w.a().started_upload == 1, "and it is once the status is read");
  }
  {  // What changed while the disk check was being reported is looked at again before the move starts.
    World w;
    Settle(w);
    w.a().answer_instead = [&w](const std::string& what) -> std::optional<std::pair<int, std::string>> {
      if (what == "POST /api/plan-end/space") w.a().hub_move = true;
      return std::nullopt;
    };
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(kMinute);
    Check(w.a().Sent("POST /api/plan-end/space") == 1 && w.a().started_home == 0, "a move of the Hub that began meanwhile is not run over");
  }
  {  // A read on its way when another account takes over is for nobody.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(20);
    int replies = 0;
    w.a().answer_instead = [&replies](const std::string& what) -> std::optional<std::pair<int, std::string>> {
      if (what != "GET /api/plan-end" || replies++ == 0) return std::nullopt;
      return std::pair<int, std::string>{0, ""};
    };
    w.a().account_id = "account2";
    w.a().cloud = false;
    w.a().engine->Touched();
    w.Go(kMinute);
    Check(replies >= 2 && !w.a().engine->view().known && !w.a().engine->view().block, "the answer to the account before is not this one's");
  }
  {  // The browser stops as the service's stop closes the move: it was not the person's cancel, so it starts again while it is asked for.
    World w;
    Settle(w);
    w.a().copy_steps = 60;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(1500);
    Check(w.a().move.present && !w.a().move.settled && w.service.booking, "moving");
    w.a().dies_on_cancel = true;
    w.service.booking->stopping = true;
    w.a().engine->Read();
    w.Go(kHour);
    Check(w.a().epoch == 2 && w.a().engine->view().held.empty() && w.a().started_home == 2 && w.a().hub, "started again after the restart");
    Sound(w, "a stop and a crash");
  }
  {  // The browser stops as the person's cancel closes the move: found at the next launch, and held.
    World w;
    Settle(w);
    w.a().copy_steps = 60;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(1500);
    PersonCancels(w, w.a());
    w.a().crashed = true;
    w.a().Drive();
    w.a().Launch();
    w.Go(kHour);
    Check(w.a().started_home == 1 && w.a().engine->view().held == "cancelled", "a cancel that ended as the browser stopped is still the person's");
  }
  {  // Later, with a move already waiting for room: it is closed, Crescent Cloud goes on, and the end of the plan moves it, also across a crash.
    for (const bool crash : {false, true}) {
      World w;
      w.a().free_disk = kGiB;
      w.a().move = {true, false, "home", "starting", "disk", 1, 0, 0, pe::SpaceNeed(4 * kGiB, 0), kGiB};
      Settle(w);
      w.service.Web("a");
      w.a().engine->Read();
      w.Go(kMinute);
      w.a().dies_on_cancel = crash;
      w.a().engine->SpaceCheck(/*later=*/true, nullptr);
      w.Go(kMinute);
      Check(w.a().move.state == "cancelled" && w.a().engine->view().held.empty() && !w.a().engine->view().block, crash ? "Later closes the move (with a crash)" : "Later closes the move");
      w.a().free_disk = 100 * kGiB;
      w.service.Lapse();
      w.Go(kHour);
      Check(w.a().started_home == 1 && w.a().hub, crash ? "and the end of the plan moves it (with a crash)" : "and the end of the plan moves it");
    }
  }
  {  // A held upload is let go when the status stops asking, so that the library goes up the next time a plan runs again.
    World w;
    Settle(w);
    w.service.Web("a");
    w.a().engine->Read();
    w.Go(kMinute);
    w.a().copy_steps = 60;
    w.service.Resubscribe();
    w.a().engine->Read();
    w.Go(1500);
    PersonCancels(w, w.a());
    w.Go(kMinute);
    Check(w.a().started_upload == 1 && w.a().engine->view().held == "cancelled", "the upload is held");
    w.service.Web("");  // cancelled again: nothing to upload
    w.a().engine->Read();
    w.Go(kMinute);
    w.service.Resubscribe();
    w.a().engine->Read();
    w.Go(5 * kMinute);
    Check(w.a().started_upload == 2 && w.a().cloud, "and goes up the next time");
  }
  {  // Chosen again while short of room: looked at at the next read, not a quarter of an hour later.
    World w;
    Settle(w);
    w.a().free_disk = kGiB;
    w.service.Lapse();
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(kMinute);
    w.a().free_disk = 100 * kGiB;
    w.service.Choose("a");
    w.a().engine->Read();
    w.Go(kMinute);
    Check(w.a().started_home == 1, "a new choice is looked at at once");
  }
}

// The run cut at any durable write: the move still happens, once.
void PlanEndRestarts() {
  for (int scenario = 0; scenario < 3; ++scenario) {
    for (int cut = 0; cut < 40; ++cut) {
      World w;
      w.a().writes_until_crash = cut;
      if (scenario == 2) {
        Settle(w);
        w.a().engine->CancelPlan(nullptr);
      } else {
        w.service.Lapse();
        w.service.Choose("a");
        if (scenario == 1) w.a().free_disk = kGiB;
        Settle(w);
      }
      w.Go(2 * kMinute);
      w.a().writes_until_crash = -1;
      w.a().free_disk = 100 * kGiB;
      // A wish cut before it was written down is pressed again.
      if (scenario == 2 && w.service.renews && !w.a().hub) w.a().engine->CancelPlan(nullptr);
      w.Go(2 * kHour);
      const std::string where = "restart at write " + std::to_string(cut) + " of scenario " + std::to_string(scenario);
      Sound(w, where);
      Check(w.a().hub && w.service.hosting == "personal", where + ": the library came home");
      Check(scenario != 2 || !w.service.renews || w.a().engine->view().error.size() > 0, where + ": the plan is cancelled, or the screens say why not");
      Check(w.a().engine->view().wish.empty() && !w.a().engine->view().block, where + ": nothing left over");
    }
  }
}

// Two computers, a service that changes its mind, people pressing things, lost answers and restarts; then quiet, and whatever the service still asks for must get done.
void PlanEndSimulation() {
  int moves_home = 0, uploads = 0, stuck = 0, unsound = 0;
  std::string first;
  for (uint32_t seed = 1; seed <= 300; ++seed) {
    World w(2);
    w.random = seed * 2654435761u + 7;
    w.lose_request = 8;
    w.lose_answer = 8;
    w.never_answer = 2;
    w.crash = 3;
    w.Drivers();
    w.Launch();
    w.Go(10 * kSecond);
    for (int step = 0; step < 40; ++step) {
      Machine& m = w.Chance(50) ? w.a() : w.b();
      Service& s = w.service;
      switch (w.Random(18)) {
        case 0: s.Web(w.Chance(70) ? m.installation : std::string()); break;
        case 1: s.Lapse(); break;
        case 2: s.Keep(); break;
        case 3: s.Resubscribe(); break;
        case 4:
          if (s.Ending() && s.Syncs(m.installation)) s.Retargeted(m.installation, false);
          break;
        case 5: m.engine->Claim(nullptr); break;
        case 6: m.engine->Retarget(Service::Id(w.Chance(50) ? "a" : "b"), nullptr); break;
        case 7: PersonCancels(w, m); break;
        case 8: m.person_cancelled_choice = 0, m.engine->SpaceCheck(false, nullptr); break;
        case 9: m.engine->SpaceCheck(true, nullptr); break;
        case 10: m.person_cancelled_choice = 0, m.engine->CancelPlan(nullptr); break;
        case 11: m.engine->ResumePlan(nullptr); break;
        case 12: m.free_disk = w.Chance(50) ? kGiB : 100 * kGiB; break;
        case 13: m.online = !m.online; break;
        case 14: m.Launch(); break;
        case 15: m.engine->Focused(); break;
        case 16:
          if (s.booking && w.Chance(30)) s.booking.reset();
          break;
        case 17: m.hub_running = !m.hub_running; break;
      }
      w.Go(w.Chance(70) ? w.Random(3000) : w.Random(20 * 60) * kSecond);
    }
    // Quiet: the network is there, nothing crashes, there is room, and a person presses Try again where a move waits for them.
    w.lose_request = w.lose_answer = w.never_answer = w.crash = 0;
    for (auto& m : w.machines) {
      m->online = true;
      m->hub_running = true;
      m->free_disk = 100 * kGiB;
    }
    w.Go(3 * kHour);
    for (auto& m : w.machines) {
      if (m->engine->view().held.empty()) continue;
      m->person_cancelled_choice = 0;
      m->engine->SpaceCheck(false, nullptr);
    }
    w.Go(3 * kHour);
    for (auto& m : w.machines) {
      const std::string action = w.service.Action(m->installation);
      const bool blocked = w.service.Status(m->installation).Get("block")->as_bool();
      // (A plan that is still paid, short of disk when Later was chosen, waits for the plan to end.)
      if ((action == "move" && blocked) || action == "upload" || (m->move.present && !m->move.settled)) {
        ++stuck;
        if (first.empty()) first = "seed " + std::to_string(seed) + " computer " + m->installation + " left with " + action + " " + m->move.state + " " + m->move.problem + " held=" + m->engine->view().held;
      }
      moves_home += m->started_home;
      uploads += m->started_upload;
    }
    if (!w.broken.empty()) {
      ++unsound;
      if (first.empty()) first = "seed " + std::to_string(seed) + ": " + w.broken.front();
    }
  }
  Check(unsound == 0, "no run started a second move, or one without its disk check, or one the person had cancelled: " + std::to_string(unsound) + " did; " + first);
  Check(stuck == 0, "no run left a move unstarted that the service asks for: " + std::to_string(stuck) + " did; " + first);
  Check(moves_home > 100 && uploads > 20, "the runs moved libraries both ways: " + std::to_string(moves_home) + " home, " + std::to_string(uploads) + " up");
}
// END plan-end-smoke
}  // namespace

int main() {
  PlanEndRules();
  PlanEndTable();
  PlanEndMoves();
  PlanEndCancel();
  PlanEndChoices();
  PlanEndKeeping();
  PlanEndAccounts();
  PlanEndGuards();
  PlanEndRestarts();
  PlanEndSimulation();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
