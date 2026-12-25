// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/replica.h"

#include "native/core/sync/envelope.h"

#include <algorithm>
#include <cstdint>
#include <string>

namespace crescent::sync {

void Replica::LoadSnapshot(const Json& state, int64_t up_to, int64_t min_reader_version) {
  confirmed_ = LoadState(state, up_to);
  cursor_ = up_to;
  reader_floor_ = min_reader_version;
}

bool Replica::Local(const Json& command) {
  const std::string id = command.Get("id")->as_string();
  if (!local_ids_.insert(id).second) return false;
  pending_.push_back({command, cursor_});
  return true;
}

void Replica::Remote(const Json& entries, const Opener& open, const MemberFn& on_member, const ChangeFn& on_change, const CommandFn& on_command) {
  blocked_.reset();  // a resubmitted entry is validated again: the block clears only if it now succeeds
  auto confirm = [&](const std::string& device, const std::string& id) {
    if (device != device_) return;
    local_ids_.insert(id);
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
      if (it->command.Get("id")->as_string() == id) { pending_.erase(it); break; }
    }
  };
  for (const Json& e : entries.items()) {
    const Json* seq_field = e.is_object() ? e.Get("seq") : nullptr;
    if (!seq_field || !seq_field->is_int()) { blocked_ = Blocked{cursor_ + 1, "BAD_ENTRY"}; break; }  // no sequence number to read: stop, cursor unchanged
    const int64_t seq = seq_field->as_int();
    if (seq <= cursor_) continue;
    if (blocked_) break;
    if (seq != cursor_ + 1) throw ProtocolError("BAD_REQUEST", "gap: " + std::to_string(cursor_) + " -> " + std::to_string(seq));
    const Json* kind = e.Get("kind");
    const bool is_member = kind && kind->is_string() && kind->as_string() == "member";
    const bool is_op = kind && kind->is_string() && kind->as_string() == "op";
    // the entry must have the shape of a journal entry before any field of it is read; otherwise stop here, cursor below it
    const bool shaped = e.Get("command") ? allow_opened_ : (is_op && e.Get("envelope") && e.Get("envelope")->is_object()) || (is_member && e.Get("record") && e.Get("record")->is_object());
    if (!shaped) { blocked_ = Blocked{seq, "BAD_ENTRY"}; break; }
    if (is_member) {
      if (!on_member && !allow_opened_) throw ProtocolError("BAD_REQUEST", "a membership entry needs an onMember handler: a journal stream must not skip installing records");
      try { if (on_member) on_member(*e.Get("record"), seq); }
      catch (const ProtocolError& err) { blocked_ = Blocked{seq, err.code()}; break; }
      cursor_ = seq;  // only after the record was installed: a failure leaves it to be retried
      continue;
    }
    Json command;
    std::string device;
    int64_t base_seq = 0, min_reader = 2;
    if (const Json* c = e.Get("command")) {
      if (!allow_opened_) throw ProtocolError("BAD_REQUEST", "an opened command in a journal entry is not accepted: it skips authentication");
      command = *c;
      device = e.Get("device") ? e.Get("device")->as_string() : std::string();
      base_seq = e.Get("baseSeq") ? e.Get("baseSeq")->as_int() : 0;
      if (e.Get("minReaderVersion")) min_reader = e.Get("minReaderVersion")->as_int();
    } else {
      const Json& envelope = *e.Get("envelope");
      try { CheckEnvelope(envelope); }  // the shape of the header first: nothing below reads a field that is not there
      catch (const ProtocolError& err) { blocked_ = Blocked{seq, err.code() == "TOO_LARGE" || err.code() == "VERSION_UNSUPPORTED" ? err.code() : std::string("BAD_ENVELOPE")}; break; }
      device = envelope.Get("device")->as_string();
      base_seq = envelope.Get("baseSeq")->as_int();
      min_reader = envelope.Get("minReaderVersion")->as_int();
      try { command = open(envelope); }
      catch (const ProtocolError& err) {
        if (err.code() == "INVALID_COMMAND") {
          Json stub = Json::MakeObject();
          stub.Set("id", envelope.Get("commandId")->as_string());
          ApplyContext context;
          context.seq = seq; context.device = device; context.base_seq = base_seq;
          ApplyCommand(&confirmed_, stub, context);  // notes INVALID_COMMAND and uses the seq
          cursor_ = seq;
          reader_floor_ = std::max(reader_floor_, min_reader);  // consumed entries count toward the floor, blocked ones do not
          confirm(device, envelope.Get("commandId")->as_string());
          continue;
        }
        if (err.code() == "UPDATE_REQUIRED" || err.code() == "BAD_CIPHERTEXT" || err.code() == "BAD_SIGNATURE" || err.code() == "BAD_ENVELOPE") { blocked_ = Blocked{seq, err.code()}; break; }
        throw;
      }
    }
    ApplyContext context;
    context.seq = seq; context.device = device; context.base_seq = base_seq; context.min_reader_version = min_reader;
    ApplyObserver observer;
    if (on_change) observer.changed = [&](const State& state, const ApplyObserver::Change& change) { on_change(seq, state, change); };
    if (on_command) on_command(confirmed_, command, context, false);
    ApplyCommand(&confirmed_, command, context, on_change ? &observer : nullptr);
    if (on_command) on_command(confirmed_, command, context, true);
    cursor_ = seq;
    reader_floor_ = std::max(reader_floor_, min_reader);
    confirm(device, command.Get("id")->as_string());
  }
}

State Replica::View() const {
  State view = confirmed_;
  for (const Pending& p : pending_) {
    ApplyContext context;
    context.seq = cursor_ + 1; context.device = device_; context.base_seq = p.base_seq; context.track = false;
    context.min_reader_version = RequiredReaderVersion(p.command);  // what it will be sealed with
    ApplyCommand(&view, p.command, context);
  }
  return view;
}

}  // namespace crescent::sync
