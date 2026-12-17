// Copyright 2026 Crescent Authors. MIT License.
// The C interface of the sync core (see crescent_sync.h) over the C++ implementation in this directory. No exception crosses this boundary: a crypto
// or storage failure is a status, anything the protocol decides is in the result JSON, and a bug the core catches is CRESCENT_ERR_INTERNAL.
// C++ standard library only.
#include "native/core/sync/crescent_sync.h"

#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <new>
#include <string>

#include "native/core/sync/bytes.h"
#include "native/core/sync/core.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/json.h"
#include "native/core/sync/model.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/transport.h"

struct crescent_core {
  std::unique_ptr<crescent::sync::DeviceCore> impl;
};
struct crescent_hub {
  std::unique_ptr<crescent::sync::Crypto> crypto;
  std::unique_ptr<crescent::sync::PersistentHub> impl;
};

namespace {
using crescent::sync::Json;
using crescent::sync::ProtocolError;

crescent_status SetText(crescent_buffer* out, const std::string& text) {
  if (!out) return CRESCENT_OK;
  out->data = static_cast<uint8_t*>(std::malloc(text.size() + 1));
  if (!out->data) { out->size = 0; return CRESCENT_ERR_OUT_OF_MEMORY; }
  std::memcpy(out->data, text.data(), text.size());
  out->data[text.size()] = 0;
  out->size = text.size();
  return CRESCENT_OK;
}
void Clear(crescent_buffer* out) { if (out) { out->data = nullptr; out->size = 0; } }

Json ErrorJson(const std::string& code, const std::string& message) {
  Json r = Json::MakeObject();
  r.Set("ok", false); r.Set("error", code); r.Set("message", message);
  return r;
}

// Runs fn, writes its JSON to `out`. Host failures (crypto, storage) are statuses; everything else is the protocol's answer.
template <typename F>
crescent_status Run(crescent_buffer* out, F&& fn) {
  Clear(out);
  try {
    // a result wraps protocol objects (a state at the depth limit, one level down in `state`): the wrapper has room, the protocol's limits are unchanged
    return SetText(out, crescent::sync::CanonicalJson(fn(), 72));
  } catch (const ProtocolError& e) {
    if (e.code() == "CRYPTO") return CRESCENT_ERR_CRYPTO;
    if (e.code() == "STORAGE") return CRESCENT_ERR_STORAGE;
    return SetText(out, crescent::sync::CanonicalJson(ErrorJson(e.code(), e.what())));
  } catch (const std::bad_alloc&) {
    return CRESCENT_ERR_OUT_OF_MEMORY;
  } catch (const std::exception&) {
    return CRESCENT_ERR_INTERNAL;
  }
}

Json Parse(const char* text) {
  if (!text) throw ProtocolError("BAD_REQUEST", "null JSON argument");
  return crescent::sync::ParseJson(text);
}
const char* Str(const char* s) { return s ? s : ""; }

}  // namespace

extern "C" {

void crescent_buffer_free(crescent_buffer* buffer) {
  if (!buffer) return;
  std::free(buffer->data);
  buffer->data = nullptr;
  buffer->size = 0;
}
int crescent_sync_abi_version(void) { return CRESCENT_SYNC_ABI_VERSION; }

crescent_status crescent_protocol_negotiate(int client_min, int client_max, int hub_min, int hub_max, int* version, crescent_buffer* out) {
  Clear(out);
  try {
    if (client_min > client_max || hub_min > hub_max) return CRESCENT_ERR_INVALID_ARGUMENT;
    const Json r = crescent::sync::Negotiate(client_min, client_max, hub_min, hub_max);
    if (version) *version = r.Get("ok")->as_bool() ? static_cast<int>(r.Get("version")->as_int()) : 0;
    return SetText(out, crescent::sync::CanonicalJson(r));
  } catch (const std::exception&) {
    return CRESCENT_ERR_INTERNAL;
  }
}

// ---- the device core ----
crescent_status crescent_core_open(const crescent_crypto* crypto, const crescent_store* store, crescent_core** out) {
  if (!out) return CRESCENT_ERR_INVALID_ARGUMENT;
  *out = nullptr;
  if (!crypto || !store) return CRESCENT_ERR_INVALID_ARGUMENT;
  try {
    std::unique_ptr<crescent_core> core(new crescent_core);
    core->impl = std::make_unique<crescent::sync::DeviceCore>(crypto, store);
    *out = core.release();
    return CRESCENT_OK;
  } catch (const ProtocolError& e) {
    return e.code() == "STORAGE" ? CRESCENT_ERR_STORAGE : e.code() == "CRYPTO" ? CRESCENT_ERR_CRYPTO : CRESCENT_ERR_INVALID_ARGUMENT;
  } catch (const std::bad_alloc&) {
    return CRESCENT_ERR_OUT_OF_MEMORY;
  } catch (const std::exception&) {
    return CRESCENT_ERR_INTERNAL;
  }
}
void crescent_core_close(crescent_core* core) { delete core; }

#define CORE_CALL(core, out, expr) \
  do { if (!(core) || !(core)->impl) return CRESCENT_ERR_INVALID_ARGUMENT; return Run(out, [&]() -> Json { return (expr); }); } while (0)

crescent_status crescent_core_set_device_key(crescent_core* core, uint64_t key_handle, const uint8_t public_key[65], crescent_buffer* out) {
  if (!public_key) return CRESCENT_ERR_INVALID_ARGUMENT;
  CORE_CALL(core, out, core->impl->SetDeviceKey(key_handle, crescent::sync::Bytes(public_key, public_key + 65)));
}
crescent_status crescent_core_status(crescent_core* core, crescent_buffer* out) { CORE_CALL(core, out, core->impl->Status()); }
crescent_status crescent_core_command(crescent_core* core, const char* command_json, crescent_buffer* out) { CORE_CALL(core, out, core->impl->Command(Parse(command_json))); }
crescent_status crescent_core_outbox_next(crescent_core* core, int max, crescent_buffer* out) { CORE_CALL(core, out, core->impl->OutboxNext(max < 1 ? 1 : max)); }
crescent_status crescent_core_outbox_result(crescent_core* core, const char* command_id, const char* receipt_json, crescent_buffer* out) {
  CORE_CALL(core, out, core->impl->OutboxResult(Str(command_id), Parse(receipt_json)));
}
crescent_status crescent_core_apply_journal(crescent_core* core, const char* entries_json, crescent_buffer* out) { CORE_CALL(core, out, core->impl->ApplyJournal(Parse(entries_json))); }
crescent_status crescent_core_bootstrap(crescent_core* core, const char* bootstrap_json, crescent_buffer* out) { CORE_CALL(core, out, core->impl->Bootstrap(Parse(bootstrap_json))); }
crescent_status crescent_core_snapshot(crescent_core* core, crescent_buffer* out) { CORE_CALL(core, out, core->impl->Snapshot()); }
crescent_status crescent_core_export_backup(crescent_core* core, crescent_buffer* out) { CORE_CALL(core, out, core->impl->ExportBackup()); }
crescent_status crescent_core_view_json(crescent_core* core, crescent_buffer* out) { CORE_CALL(core, out, core->impl->ViewJson()); }
crescent_status crescent_core_node(crescent_core* core, const char* id, crescent_buffer* out) { CORE_CALL(core, out, core->impl->NodeJson(Str(id))); }
crescent_status crescent_core_children(crescent_core* core, const char* parent, crescent_buffer* out) { CORE_CALL(core, out, core->impl->ChildrenJson(Str(parent))); }
crescent_status crescent_core_state_hash(crescent_core* core, int view, crescent_buffer* out) { CORE_CALL(core, out, core->impl->StateHash(view != 0)); }
crescent_status crescent_core_reindex_commands(crescent_core* core, const char* parent, crescent_buffer* out) { CORE_CALL(core, out, core->impl->ReindexCommands(Str(parent))); }

crescent_status crescent_pos_between(const char* before, const char* after, const char* suffix, crescent_buffer* out) {
  return Run(out, [&]() -> Json {
    const std::string b = Str(before), a = Str(after);
    Json r = Json::MakeObject();
    try {
      r.Set("pos", crescent::sync::PosBetween(before ? &b : nullptr, after ? &a : nullptr, Str(suffix)));
      r.Set("ok", true);
    } catch (const ProtocolError& e) {
      if (e.code() != "POS_EXHAUSTED") throw;
      r = ErrorJson("POS_EXHAUSTED", e.what());
    }
    return r;
  });
}

crescent_status crescent_core_create_vault(crescent_core* core, crescent_buffer* out) { CORE_CALL(core, out, core->impl->CreateVault()); }
crescent_status crescent_core_create_recovery_kit(crescent_core* core, crescent_buffer* out) { CORE_CALL(core, out, core->impl->CreateRecoveryKit()); }
crescent_status crescent_pairing_begin(crescent_core* core, const char* options_json, crescent_buffer* out) { CORE_CALL(core, out, core->impl->PairingBegin(Parse(options_json))); }
crescent_status crescent_pairing_request(crescent_core* core, const char* request_json, int64_t now_ms, crescent_buffer* out) { CORE_CALL(core, out, core->impl->PairingRequest(Parse(request_json), now_ms)); }
crescent_status crescent_pairing_status(crescent_core* core, const char* pairing_id, crescent_buffer* out) { CORE_CALL(core, out, core->impl->PairingStatus(Str(pairing_id))); }
crescent_status crescent_pairing_decide(crescent_core* core, const char* pairing_id, int approve, int64_t now_ms, crescent_buffer* out) { CORE_CALL(core, out, core->impl->PairingDecide(Str(pairing_id), approve != 0, now_ms)); }
crescent_status crescent_pairing_publish(crescent_core* core, const char* pairing_id, crescent_buffer* out) { CORE_CALL(core, out, core->impl->PairingPublish(Str(pairing_id))); }
crescent_status crescent_pairing_publish_journaled(crescent_core* core, crescent_buffer* out) { CORE_CALL(core, out, core->impl->PairingPublishJournaled()); }
crescent_status crescent_core_accept_hosting_move(crescent_core* core, const char* receipts_json, const char* membership_json, crescent_buffer* out) {
  CORE_CALL(core, out, core->impl->AcceptHostingMove(Parse(receipts_json), Parse(membership_json).items()));
}
crescent_status crescent_core_pending_membership(crescent_core* core, crescent_buffer* out) { CORE_CALL(core, out, core->impl->PendingMembership()); }
crescent_status crescent_core_confirm_kit_saved(crescent_core* core, crescent_buffer* out) { CORE_CALL(core, out, core->impl->ConfirmKitSaved()); }
crescent_status crescent_core_cancel_membership(crescent_core* core, crescent_buffer* out) { CORE_CALL(core, out, core->impl->CancelMembership()); }
crescent_status crescent_core_revoke_device(crescent_core* core, const char* device_id, crescent_buffer* out) { CORE_CALL(core, out, core->impl->RevokeDevice(Str(device_id))); }
crescent_status crescent_pairing_make_request(crescent_core* core, const char* qr_text, const char* device_name, const char* platform, crescent_buffer* out) {
  CORE_CALL(core, out, core->impl->PairingMakeRequest(Str(qr_text), Str(device_name), Str(platform)));
}
crescent_status crescent_pairing_accept(crescent_core* core, const char* response_json, crescent_buffer* out) { CORE_CALL(core, out, core->impl->PairingAccept(Parse(response_json))); }
crescent_status crescent_core_accept_hosted_membership(crescent_core* core, const char* enrollment_json, crescent_buffer* out) { CORE_CALL(core, out, core->impl->AcceptHostedMembership(Parse(enrollment_json))); }
crescent_status crescent_core_restore_with_kit(crescent_core* core, const char* kit, const char* backup_json, crescent_buffer* out) {
  CORE_CALL(core, out, core->impl->RestoreWithKit(Str(kit), Parse(backup_json)));
}

// ---- the Hub ----
crescent_status crescent_hub_open(const crescent_crypto* crypto, const crescent_store* store, crescent_hub** out) {
  if (!out) return CRESCENT_ERR_INVALID_ARGUMENT;
  *out = nullptr;
  if (!crypto || !store) return CRESCENT_ERR_INVALID_ARGUMENT;
  try {
    std::unique_ptr<crescent_hub> hub(new crescent_hub);
    hub->crypto = std::make_unique<crescent::sync::Crypto>(crypto);
    hub->impl = std::make_unique<crescent::sync::PersistentHub>(hub->crypto.get(), store);
    *out = hub.release();
    return CRESCENT_OK;
  } catch (const ProtocolError& e) {
    return e.code() == "STORAGE" ? CRESCENT_ERR_STORAGE : e.code() == "CRYPTO" ? CRESCENT_ERR_CRYPTO : CRESCENT_ERR_INVALID_ARGUMENT;
  } catch (const std::bad_alloc&) {
    return CRESCENT_ERR_OUT_OF_MEMORY;
  } catch (const std::exception&) {
    return CRESCENT_ERR_INTERNAL;
  }
}
void crescent_hub_close(crescent_hub* hub) { delete hub; }
crescent_status crescent_hub_call(crescent_hub* hub, const char* call, const char* args_json, int64_t now_ms, crescent_buffer* out) {
  if (!hub || !hub->impl || !call) return CRESCENT_ERR_INVALID_ARGUMENT;
  return Run(out, [&]() -> Json { return hub->impl->Call(call, Parse(args_json ? args_json : "[]"), now_ms); });
}

// ---- a snapshot's file ----
crescent_status crescent_file_seal(const crescent_crypto* crypto, const char* vault, const uint8_t* file, size_t file_len, crescent_buffer* sealed, crescent_buffer* out) {
  Clear(sealed);
  if (!crypto || !vault || (!file && file_len) || !sealed) { Clear(out); return CRESCENT_ERR_INVALID_ARGUMENT; }
  crescent::sync::Bytes bytes;
  crescent_status status = Run(out, [&]() -> Json {
    const crescent::sync::Crypto c(crypto);
    crescent::sync::SealedFile s = crescent::sync::SealFile(c, vault, file_len ? crescent::sync::Bytes(file, file + file_len) : crescent::sync::Bytes());
    Json r = Json::MakeObject();
    r.Set("ok", true); r.Set("hash", s.hash); r.Set("bytes", s.bytes); r.Set("key", s.key);
    bytes = std::move(s.sealed);
    return r;
  });
  if (status == CRESCENT_OK && !bytes.empty()) {
    status = SetText(sealed, std::string(bytes.begin(), bytes.end()));
    if (status != CRESCENT_OK) crescent_buffer_free(out);
  }
  return status;
}

crescent_status crescent_file_open(const crescent_crypto* crypto, const char* vault, const char* capture_json, const uint8_t* sealed, size_t sealed_len,
                                   crescent_buffer* file, crescent_buffer* out) {
  Clear(file);
  if (!crypto || !vault || !capture_json || (!sealed && sealed_len) || !file) { Clear(out); return CRESCENT_ERR_INVALID_ARGUMENT; }
  crescent::sync::Bytes opened;
  bool ok = false;
  crescent_status status = Run(out, [&]() -> Json {
    const crescent::sync::Crypto c(crypto);
    opened = crescent::sync::OpenFile(c, vault, Parse(capture_json), sealed_len ? crescent::sync::Bytes(sealed, sealed + sealed_len) : crescent::sync::Bytes());
    ok = true;
    Json r = Json::MakeObject();
    r.Set("ok", true);
    return r;
  });
  if (status == CRESCENT_OK && ok) {
    status = SetText(file, std::string(opened.begin(), opened.end()));
    if (status != CRESCENT_OK) crescent_buffer_free(out);
  }
  return status;
}

// ---- conformance utilities ----
crescent_status crescent_canonical_json(const char* json, crescent_buffer* out) {
  return Run(out, [&]() -> Json {
    Json r = Json::MakeObject();
    r.Set("ok", true);
    r.Set("canonical", crescent::sync::CanonicalJson(Parse(json)));
    return r;
  });
}

crescent_status crescent_reduce_scenario(const crescent_crypto* crypto, const char* scenario_json, crescent_buffer* out) {
  if (!crypto) return CRESCENT_ERR_INVALID_ARGUMENT;
  return Run(out, [&]() -> Json {
    const crescent::sync::Crypto c(crypto);
    crescent::sync::ParseOptions options;
    options.strict_keys = false;
    options.max_depth = 128;
    const Json scenario = crescent::sync::ParseJson(Str(scenario_json), options);
    // the scenario comes from a caller: every field read below is checked first
    auto field = [](const Json& o, const char* key) -> const Json& {
      const Json* v = o.is_object() ? o.Get(key) : nullptr;
      if (!v) throw ProtocolError("BAD_REQUEST", std::string("scenario field missing: ") + key);
      return *v;
    };
    crescent::sync::State state;
    if (!scenario.is_object()) throw ProtocolError("BAD_REQUEST", "scenario is not an object");
    if (const Json* initial = scenario.Get("initial")) {
      if (!initial->is_null()) {
        const Json& up_to = field(*initial, "upTo");
        if (!up_to.is_int()) throw ProtocolError("BAD_REQUEST", "initial.upTo");
        state = crescent::sync::LoadState(field(*initial, "state"), up_to.as_int());
      }
    }
    const Json& commands = field(scenario, "commands");
    if (!commands.is_array()) throw ProtocolError("BAD_REQUEST", "commands is not an array");
    for (const Json& cmd : commands.items()) {
      const Json& seq = field(cmd, "seq");
      const Json& device = field(cmd, "device");
      const Json& base_seq = field(cmd, "baseSeq");
      const Json& command = field(cmd, "command");
      if (!seq.is_int() || !device.is_string() || !base_seq.is_int()) throw ProtocolError("BAD_REQUEST", "a scenario entry has a field of the wrong type");
      crescent::sync::ApplyContext ctx;
      ctx.seq = seq.as_int(); ctx.device = device.as_string(); ctx.base_seq = base_seq.as_int();
      if (const Json* reader = cmd.is_object() ? cmd.Get("minReaderVersion") : nullptr) {  // optional: the entry's minReaderVersion (captures count at 3)
        if (!reader->is_int()) throw ProtocolError("BAD_REQUEST", "minReaderVersion");
        ctx.min_reader_version = reader->as_int();
      }
      crescent::sync::ApplyCommand(&state, command, ctx);
    }
    Json r = Json::MakeObject();
    const Json serialized = crescent::sync::SerializeState(state);
    r.Set("ok", true);
    r.Set("stateHash", crescent::sync::Hex(c.Sha256(crescent::sync::ToBytes(crescent::sync::CanonicalJson(serialized)))));
    r.Set("state", serialized);
    Json conflicts = Json::MakeArray();
    for (const auto& k : state.conflicts) {
      Json o = Json::MakeObject();
      o.Set("seq", k.seq); o.Set("command", k.command); o.Set("op", k.op); o.Set("code", k.code);
      for (const auto& e : k.extra) o.Set(e.first, e.second);
      conflicts.Push(std::move(o));
    }
    r.Set("conflicts", std::move(conflicts));
    return r;
  });
}

}  // extern "C"
