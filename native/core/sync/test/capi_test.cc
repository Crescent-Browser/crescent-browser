// Copyright 2026 Crescent Authors. MIT License.
// The C interface only: no C++ type of the core is used here, so this is what Swift and Chromium see.
#include <cstdio>
#include <cstring>
#include <string>

#include "native/core/sync/crescent_sync.h"
#include "native/core/sync/store.h"
#include "native/core/sync/providers/openssl_crypto.h"

namespace {
int g_failures = 0, g_checks = 0;
void Check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_failures; std::fprintf(stderr, "FAIL %s\n", what.c_str()); } }
std::string Take(crescent_buffer* b) { std::string s = b->data ? std::string(reinterpret_cast<const char*>(b->data), b->size) : std::string(); crescent_buffer_free(b); return s; }
bool Has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }
}  // namespace

int main() {
  crescent::sync::providers::OpenSslCrypto provider;
  crescent::sync::MemoryStore store, hub_store;
  crescent_core* core = nullptr;
  Check(crescent_core_open(provider.table(), store.table(), &core) == CRESCENT_OK && core, "open a core");
  crescent_hub* hub = nullptr;
  Check(crescent_hub_open(provider.table(), hub_store.table(), &hub) == CRESCENT_OK && hub, "open a Hub");

  {  // a snapshot's file: seal, then open with the capture's fields; a changed byte is not that file
    const std::string page = "<!doctype html><title>Saved</title><p>A page.</p>";
    const char* vault = "AAAAAAAAAAAAAAAAAAAAAA";
    crescent_buffer sealed = {nullptr, 0}, info = {nullptr, 0}, opened = {nullptr, 0};
    Check(crescent_file_seal(provider.table(), vault, reinterpret_cast<const uint8_t*>(page.data()), page.size(), &sealed, &info) == CRESCENT_OK && sealed.data, "seal a file");
    const std::string fields = Take(&info);
    Check(Has(fields, "\"ok\":true") && Has(fields, "\"hash\":") && Has(fields, "\"key\":") && Has(fields, "\"bytes\":" + std::to_string(sealed.size)), "its capture fields: " + fields);
    const std::string capture = fields.substr(0, fields.size() - 1).replace(fields.find("\"ok\":true"), 9, "\"capturedAt\":1800000000000,\"mode\":\"page\"") + "}";
    Check(crescent_file_open(provider.table(), vault, capture.c_str(), sealed.data, sealed.size, &opened, &info) == CRESCENT_OK && Has(Take(&info), "\"ok\":true"), "open it: " + capture);
    Check(Take(&opened) == page, "to the same page");
    sealed.data[sealed.size - 1] ^= 1;
    Check(crescent_file_open(provider.table(), vault, capture.c_str(), sealed.data, sealed.size, &opened, &info) == CRESCENT_OK && Has(Take(&info), "BLOB_MISMATCH") && !opened.data, "a changed byte is not that file");
    Check(crescent_file_open(provider.table(), vault, "{}", sealed.data, sealed.size, &opened, &info) == CRESCENT_OK && Has(Take(&info), "BAD_REQUEST"), "an object that is not a capture");
    crescent_buffer_free(&sealed);
    Check(crescent_file_seal(provider.table(), "not a vault", reinterpret_cast<const uint8_t*>(page.data()), page.size(), &sealed, &info) == CRESCENT_OK && Has(Take(&info), "BAD_REQUEST") && !sealed.data, "a vault id that is not one");
    Check(crescent_file_seal(provider.table(), vault, nullptr, 0, nullptr, &info) == CRESCENT_ERR_INVALID_ARGUMENT, "no buffer for the sealed bytes");
  }

  uint64_t handle = 0;
  uint8_t pub[65];
  Check(provider.table()->p256_generate(provider.table()->user, &handle, pub) == 0, "generate a device key");
  crescent_buffer out = {nullptr, 0};
  Check(crescent_core_set_device_key(core, handle, pub, &out) == CRESCENT_OK && Has(Take(&out), "\"ok\":true"), "set the device key");

  Check(crescent_core_status(core, &out) == CRESCENT_OK && Has(Take(&out), "\"role\":\"none\""), "a new device has no role");
  Check(crescent_core_create_vault(core, &out) == CRESCENT_OK, "create a vault");
  const std::string created = Take(&out);
  Check(Has(created, "\"record\":{") && Has(created, "vault.create"), "the founding record comes back");
  // journal it on the Hub: the record is the object after "record":
  const size_t at = created.find("\"record\":");
  const size_t end = created.rfind(",\"vault\":");  // canonical order: ok, record, vault (the record has its own vault member inside)
  const std::string record = created.substr(at + 9, end - at - 9);
  const std::string args = "[" + record + "]";
  const crescent_status hub_status = crescent_hub_call(hub, "createVault", args.c_str(), 1000, &out);
  const std::string hub_answer = Take(&out);
  Check(hub_status == CRESCENT_OK && Has(hub_answer, "\"ok\":true"), "the Hub takes the founding record: status " + std::to_string(hub_status) + " " + hub_answer.substr(0, 200) + " | args " + args.substr(0, 120));
  Check(crescent_hub_call(hub, "append", "[]", 1000, &out) == CRESCENT_OK && Has(Take(&out), "BAD_REQUEST"), "a missing argument is an answer, not a crash");
  Check(crescent_hub_call(hub, "pull", "[\"x\",0,10]", 1000, &out) == CRESCENT_OK && Has(Take(&out), "UNAUTHORIZED"), "an unknown device is refused");

  Check(crescent_core_command(core, "{\"actor\":{\"type\":\"user\"},\"ops\":[{\"op\":\"node.create\",\"id\":\"prof\",\"type\":\"profile\",\"parent\":\"root\",\"pos\":\"i\",\"meta\":{\"name\":\"P\"}}]}", &out) == CRESCENT_OK, "a command");
  Check(Has(Take(&out), "\"deviceSeq\":1"), "it gets deviceSeq 1");
  Check(crescent_core_state_hash(core, 1, &out) == CRESCENT_OK && Has(Take(&out), "\"hash\":\""), "a state hash");
  Check(crescent_core_node(core, "prof", &out) == CRESCENT_OK && Has(Take(&out), "\"type\":\"profile\""), "the node is in the view");
  Check(crescent_core_command(core, "not json", &out) == CRESCENT_OK && Has(Take(&out), "\"ok\":false"), "malformed JSON is an answer");

  int version = 0;
  Check(crescent_protocol_negotiate(2, 2, 2, 5, &version, &out) == CRESCENT_OK && version == 2, "negotiation");
  crescent_buffer_free(&out);
  Check(crescent_protocol_negotiate(3, 4, 2, 2, &version, &out) == CRESCENT_OK && version == 0 && Has(Take(&out), "update-hub"), "a failed negotiation names the side to update");
  Check(crescent_canonical_json("{\"b\":1,\"a\":[true,null]}", &out) == CRESCENT_OK && Has(Take(&out), "{\\\"a\\\":[true,null],\\\"b\\\":1}"), "canonical JSON");
  Check(crescent_pos_between("i.abcd", nullptr, "wxyz", &out) == CRESCENT_OK && Has(Take(&out), "\"pos\":\"r.wxyz\""), "position between");
  Check(crescent_pos_between("i.abcd", "i.bbbb", "wxyz", &out) == CRESCENT_OK && Has(Take(&out), "POS_EXHAUSTED"), "exhausted positions are an answer");
  Check(crescent_reduce_scenario(provider.table(), "{\"commands\":[{\"seq\":1,\"device\":\"d\",\"baseSeq\":0,\"command\":{\"v\":2,\"id\":\"c\",\"actor\":{\"type\":\"user\"},\"cause\":\"c\",\"ops\":[{\"op\":\"node.create\",\"id\":\"p\",\"type\":\"profile\",\"parent\":\"root\",\"pos\":\"i\",\"meta\":{\"name\":\"P\"}}]}}]}", &out) == CRESCENT_OK && Has(Take(&out), "\"stateHash\":\""), "a reducer scenario");

  // a scenario from a caller with fields missing or of the wrong type is an answer, never a crash
  for (const char* bad : {"{}", "[]", "{\"commands\":{}}", "{\"commands\":[{}]}", "{\"commands\":[{\"seq\":1}]}", "{\"commands\":[{\"seq\":\"1\",\"device\":\"d\",\"baseSeq\":0,\"command\":{}}]}",
                          "{\"initial\":{\"state\":{}},\"commands\":[]}", "{\"initial\":{\"upTo\":1},\"commands\":[]}"}) {
    const crescent_status st = crescent_reduce_scenario(provider.table(), bad, &out);
    Check(st == CRESCENT_OK && Has(Take(&out), "\"ok\":false"), std::string("a malformed scenario is refused: ") + bad);
  }
  // a value nested as deep as the protocol allows, shown through the C interface (its wrapper is one level deeper than the state)
  {
    std::string value = "1";
    for (int i = 0; i < 60; ++i) value = "[" + value + "]";
    const std::string deep = "{\"actor\":{\"type\":\"user\"},\"ops\":[{\"op\":\"collection.put\",\"collection\":\"history\",\"key\":\"deep\",\"value\":" + value + "}]}";
    Check(crescent_core_command(core, deep.c_str(), &out) == CRESCENT_OK && Has(Take(&out), "\"ok\":true"), "a value 60 levels deep is accepted");
    Check(crescent_core_view_json(core, &out) == CRESCENT_OK && Has(Take(&out), "\"ok\":true"), "and the view that contains it comes back");
  }

  // storage failing during a call is a status, and nothing changes
  store.FailAfter(1);
  Check(crescent_core_command(core, "{\"actor\":{\"type\":\"user\"},\"ops\":[{\"op\":\"node.create\",\"id\":\"q\",\"type\":\"profile\",\"parent\":\"root\",\"pos\":\"j\",\"meta\":{\"name\":\"Q\"}}]}", &out) == CRESCENT_ERR_STORAGE, "a failing store is CRESCENT_ERR_STORAGE");
  store.FailAfter(-1);
  Check(crescent_core_node(core, "q", &out) == CRESCENT_OK && Has(Take(&out), "NODE_MISSING"), "and the command did not happen");

  Check(crescent_core_status(nullptr, &out) == CRESCENT_ERR_INVALID_ARGUMENT, "a null core is refused");
  crescent_hub_close(hub);
  crescent_core_close(core);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
