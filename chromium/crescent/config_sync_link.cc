// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/config_sync_link.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/values.h"
#include "crescent/device_names_policy.h"
#include <native/core/config/loader.h>

namespace crescent {

namespace {

bool InForce(sync::ConfigLinkState state) {
  return state == sync::ConfigLinkState::kSame || state == sync::ConfigLinkState::kSameNewVault;
}

bool RefusedAsAnotherVault(const std::string& answer) {
  const std::optional<base::DictValue> refused = base::JSONReader::ReadDict(answer, base::JSON_PARSE_RFC);
  const std::string* error = refused ? refused->FindString("error") : nullptr;
  return error && *error == "WRONG_VAULT";
}

bool AnswerOk(const std::string& answer) {
  const std::optional<base::DictValue> reply = base::JSONReader::ReadDict(answer, base::JSON_PARSE_RFC);
  return reply && reply->FindBool("ok").value_or(false);
}

sync::DevSeen SeenOf(const sync::DevRecords& records, const std::string& device, const std::optional<sync::DevRead>& row) {
  sync::DevSeen seen;
  seen.queued = records.queued.count(device) > 0;
  if (row) {
    seen.present = true;
    seen.scope = row->scope;
    seen.value = row->value;
  }
  return seen;
}

}  // namespace

ConfigSyncLink::ConfigSyncLink(Options options) : options_(std::move(options)) {}

ConfigSyncLink::~ConfigSyncLink() = default;

std::string ConfigSyncLink::RecordName(std::string_view typed) {
  // Before any trimming. An address whose "@" sits past the 64 bytes a name may hold would otherwise publish the text in front of it.
  if (typed.find('@') != std::string_view::npos) return "Computer";
  std::string name = phone_sync::SanitizeDeviceName(typed);
  if (name.size() > sync::kMaxDevNameBytes) {
    // At a code point: a byte that continues one (10xxxxxx) is never where the name is cut.
    size_t cut = sync::kMaxDevNameBytes;
    while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0) == 0x80) --cut;
    name.resize(cut);
    while (!name.empty() && name.back() == ' ') name.pop_back();
  }
  return config::StatusDeviceName(name);
}

base::CallbackListSubscription ConfigSyncLink::Subscribe(base::RepeatingClosure callback) { return subscribers_.Add(std::move(callback)); }

void ConfigSyncLink::Start() {
  if (started_) return;
  started_ = true;
  Look();
}

void ConfigSyncLink::Look() {
  if (!started_) return;
  // A switch, the link, the party, or a Move that has finished. A wait built up while the Hub did not answer starts again.
  retry_wait_ = base::TimeDelta();
  Wake();
}

void ConfigSyncLink::Wake() {
  if (!started_) return;
  if (Blocked()) {
    Cancel();
    return;
  }
  if (busy_) {
    if (base::TimeTicks::Now() - asked_at_ < kPassTimeout) {
      again_ = true;  // looked at once the pass under way is over: it may have read the old switch
      return;
    }
    // The answer never came. The late one is not heard.
    ++run_;
    busy_ = false;
  }
  Begin();
}

void ConfigSyncLink::Cancel() {
  ++run_;
  busy_ = false;
  again_ = false;
  flushed_ = false;
  awaiting_.reset();
  watchdog_.Stop();
  timer_.Stop();
  SetDevices({});
}

bool ConfigSyncLink::Blocked() const { return options_.move_blocked && options_.move_blocked.Run(); }

bool ConfigSyncLink::PlaceOpen() const {
  const ThemeSyncHost::Place place = options_.place.Run();
  return place.available && !place.held;
}

bool ConfigSyncLink::StillInForce() const {
  return sync::SameParty(bound_, options_.party.Run()) && InForce(sync::JudgeConfigLink(options_.read_link.Run(), bound_));
}

bool ConfigSyncLink::GoOn(bool retry_when_held) {
  if (Blocked()) {
    SetDevices({});
    End(false);
    return false;
  }
  if (!PlaceOpen()) {
    SetDevices({});
    End(retry_when_held);
    return false;
  }
  if (!StillInForce()) {
    SetDevices({});
    End(false);
    return false;
  }
  return true;
}

void ConfigSyncLink::Arm() {
  asked_at_ = base::TimeTicks::Now();
  watchdog_.Start(FROM_HERE, kPassTimeout, base::BindOnce(&ConfigSyncLink::Retire, weak_.GetWeakPtr(), run_));
}

void ConfigSyncLink::Retire(int run) {
  if (run != run_ || !busy_) return;
  ++run_;
  End(true);
}

void ConfigSyncLink::AskRecords() {
  Arm();
  options_.call.Run("configRecords", sync::PinToVault("{}", status_.vault), base::BindOnce(&ConfigSyncLink::OnRecords, weak_.GetWeakPtr(), run_));
}

void ConfigSyncLink::Begin() {
  timer_.Stop();
  watchdog_.Stop();
  flushed_ = false;
  if (Blocked()) {
    SetDevices({});
    return;
  }
  // A link that is not stored judges nothing (the theme host adopts one at its first pass, and the browser tells of the change). The record is not this computer's to write before that.
  if (options_.read_link.Run().kind != sync::ConfigOwnerRead::Kind::kPresent) {
    SetDevices({});
    retry_wait_ = base::TimeDelta();
    awaiting_.reset();
    return;
  }
  if (!PlaceOpen()) {
    SetDevices({});
    busy_ = true;  // (End takes the pass as over)
    End(true);
    return;
  }
  busy_ = true;
  ++run_;
  asked_ = options_.party.Run();
  Arm();
  options_.call.Run("status", "{}", base::BindOnce(&ConfigSyncLink::OnStatus, weak_.GetWeakPtr(), run_));
}

void ConfigSyncLink::OnStatus(int run, std::string answer) {
  if (run != run_ || !busy_) return;
  sync::DevStatus status;
  if (!sync::ReadDevStatus(answer, &status)) {
    SetDevices({});
    End(true);
    return;
  }
  // The account open now, with the vault that answered. It has to be the party that was open when the question was asked, and the party open now: an answer from one vault
  // paired with another account's open pairing is not a party.
  const sync::ConfigParty now = options_.party.Run();
  const sync::ConfigParty answered{now.account, status.vault};
  if (!sync::SameParty(answered, asked_) || !sync::SameParty(answered, now)) {
    SetDevices({});
    End(true);
    return;
  }
  bound_ = answered;
  device_ = status.device;
  status_ = std::move(status);
  if (!GoOn(true)) return;
  AskRecords();
}

void ConfigSyncLink::OnRecords(int run, std::string answer) {
  if (run != run_ || !busy_) return;
  sync::DevRecords records;
  if (!sync::ReadDevRecords(answer, &records)) {
    // WRONG_VAULT (the vault was replaced), NOT_READY, or no answer: nothing is shown of it.
    SetDevices({});
    End(true);
    return;
  }
  if (!GoOn(true)) return;
  SetDevices(sync::ActiveDevRecords(records, status_.members));
  // A command of this computer's own for the key is already waiting. It is sent, pinned to this vault, and a second one is not stacked behind it.
  if (records.queued.count(status_.device)) {
    if (flushed_) {
      End(true);
      return;
    }
    if (!GoOn(true)) return;
    flushed_ = true;
    Arm();
    options_.call.Run("flush", sync::PinToVault("{}", status_.vault), base::BindOnce(&ConfigSyncLink::OnFlushed, weak_.GetWeakPtr(), run_));
    return;
  }
  std::optional<sync::DevRead> in_vault;
  if (const auto found = records.by_device.find(status_.device); found != records.by_device.end()) in_vault = found->second;
  // The switches are read now, after every answer: a switch that changed while this pass waited is the one this record says.
  const std::optional<sync::DevRecord> wanted = sync::WantedDevRecord(options_.identity.Run(), options_.switches.Run(), in_vault);
  // An acknowledged write that the vault does not show is not sent again a second later. The wait doubles, up to ten minutes.
  if (awaiting_ && wanted && *wanted == *awaiting_) {
    awaiting_.reset();
    End(true);
    return;
  }
  awaiting_.reset();
  if (!wanted) {
    End(false);
    return;
  }
  if (!sync::DevWriteFits(records, status_.device, *wanted)) {
    End(true);
    return;
  }
  std::string arguments;
  if (!sync::DevGuardedPut(status_.device, *wanted, SeenOf(records, status_.device, in_vault), &arguments)) {
    End(false);
    return;
  }
  // Once more, immediately before the write: a hold or a Move that started while the row was read sends nothing.
  if (!GoOn(true)) return;
  Arm();
  options_.call.Run("command", sync::PinToVault(arguments, status_.vault), base::BindOnce(&ConfigSyncLink::OnCommand, weak_.GetWeakPtr(), run_, *wanted));
}

void ConfigSyncLink::OnFlushed(int run, std::string answer) {
  if (run != run_ || !busy_) return;
  if (RefusedAsAnotherVault(answer)) {
    SetDevices({});
    End(true);
    return;
  }
  // The Hub answered the flush (or nothing was waiting). The wait built up while it was down starts again, and the records are read now.
  if (AnswerOk(answer)) retry_wait_ = base::TimeDelta();
  if (!GoOn(true)) return;
  AskRecords();
}

void ConfigSyncLink::OnCommand(int run, sync::DevRecord wanted, std::string answer) {
  if (run != run_ || !busy_) return;
  const std::optional<base::DictValue> reply = base::JSONReader::ReadDict(answer, base::JSON_PARSE_RFC);
  const bool ok = reply && reply->FindBool("ok").value_or(false);
  if (!ok) {
    End(true);
    return;
  }
  // Read it back once, soon. The wait is not cleared here: a pass that finds the row clears it, and one that does not find it doubles the wait.
  awaiting_ = std::move(wanted);
  again_ = false;
  busy_ = false;
  watchdog_.Stop();
  timer_.Stop();
  timer_.Start(FROM_HERE, kLookAfterWrite, base::BindOnce(&ConfigSyncLink::Wake, weak_.GetWeakPtr()));
}

void ConfigSyncLink::End(bool retry) {
  busy_ = false;
  const bool again = again_;
  again_ = false;
  watchdog_.Stop();
  timer_.Stop();
  if (again && !Blocked()) {
    // A switch or the link changed while the pass ran: it is looked at anew, now.
    Begin();
    return;
  }
  again_ = false;
  if (retry && !Blocked()) {
    retry_wait_ = retry_wait_.is_zero() ? kFirstRetry : std::min(retry_wait_ * 2, kLongestRetry);
    timer_.Start(FROM_HERE, retry_wait_, base::BindOnce(&ConfigSyncLink::Wake, weak_.GetWeakPtr()));
    return;
  }
  if (!retry) retry_wait_ = base::TimeDelta();
  if (!Blocked() && !options_.switches.Run().empty()) timer_.Start(FROM_HERE, kLookEvery, base::BindOnce(&ConfigSyncLink::Wake, weak_.GetWeakPtr()));
}

void ConfigSyncLink::SetDevices(std::map<std::string, sync::DevRecord> devices) {
  if (devices == devices_) return;
  devices_ = std::move(devices);
  subscribers_.Notify();
}

}  // namespace crescent
