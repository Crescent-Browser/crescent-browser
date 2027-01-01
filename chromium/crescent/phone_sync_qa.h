// Copyright 2026 Crescent Authors. MIT License.
// What phone sync's QA switches record. None is set in normal use.
//
//   --crescent-phone-sync-qa=<file>          The trace: one JSON line for each thing that happens, with the event's name, counts and the service's codes, and nothing
//                                            else (IsQaTraceField): no Recovery Kit, no pairing code, no device's id, name or check number, and no address, title or name of a tab or of this computer (only how many tabs, and whether they are shared).
//   --crescent-phone-sync-qa-secrets=<file>  The Recovery Kit and the pairing codes, for the test that plays the phone: {"event":"kit","code":…} and
//                                            {"event":"pairing-url","url":…}, in a file only its owner can read. Only on a Mac or Windows, never in an official (release) build, and
//                                            only with --use-mock-keychain (sync_qa_run.h).
//
// On Windows a switch's value names no file (sync_qa_run.h: SyncQaFile): the files are in "Crescent Sync QA" inside the data folder, which is one this browser marked for test runs while it was empty
// (sync_qa_folder.h): hub-trace.jsonl, hub-secrets.jsonl, hub-edits.json, hub-state.json, and the joined computer's join-code.txt, client-trace.jsonl and client-edits.json.
//
// Two more make the browser the Hub of a test with two browsers (tools/windows-sync-qa.mjs), together with the trace switch. Such a Hub listens on 127.0.0.1 only, and works only in a data folder with a
// test run's mark (sync_qa_folder.h):
//   --crescent-phone-sync-qa-edits=<file>    A JSON list the test writes, read once and deleted: {"op":"turn-on"}, {"op":"confirm-kit"}, {"op":"pair"} (a code as made for a device of the same account,
//                                            written to the secrets file: the question window opens for the device that uses it, whose Allow button --crescent-join-prompt-qa=allow then presses), {"op":"new-profile"},
//                                            {"op":"answer","profile","remove":true|false} (a held removal), and changes made as if by the person, in the first Profile
//                                            unless "profile" names one (phone_sync_apply.h: QaEditAction): {"op":"create"|"rename"|"remove"|"move"|"order","type","id","parent","name"|"url","title","order"}.
//                                            {"op":"move-space","id","profile","to"} moves a Space to another Profile as its menu does (phone_sync_apply.h: QaMoveSpace); the joined computer takes it too.
//   --crescent-phone-sync-qa-state=<file>    What the browser has, who has joined and what waits for an answer, rewritten when it changes: {"nodes":[…],"devices":[{"name","platform"}],
//                                            "held":[{"profile","removed"}]}. No open tabs.
// The joined computer's edits file (mac_sync.cc: ProcessQaEdits) takes the same changes and answers, {"op":"choose","choice":"merge"|"keep"} and {"op":"own-state"}; before the choice is answered
// a change is made in the Profile the question is about.
#ifndef CRESCENT_PHONE_SYNC_QA_H_
#define CRESCENT_PHONE_SYNC_QA_H_

#include <initializer_list>
#include <optional>
#include <string_view>

namespace crescent::phone_sync {

// Whether a field of an event may be written to the trace. Anything not listed here is left out, whatever the caller passes.
constexpr bool IsQaTraceField(std::string_view key) {
  for (const char* field : {"event", "port", "state", "advertising", "bonjourError", "error", "ops", "skipped", "actions", "made", "refused", "reached", "reason", "beforeDelete", "recordChanged", "replaced", "tabs", "sharing", "unpinned", "forgot", "deleted", "unnamed", "ended", "undeclared", "why", "space", "standIn", "hasSyncId", "removedOnPurpose", "folder", "step", "count", "how", "type", "unreadable", "hubSpaces", "hubFolders", "hubPins", "hubTrashed", "hubDuplicateSpaces", "hubMoved", "lines", "maySignOut", "notices"}) {
    if (key == field) {
      return true;
    }
  }
  return false;
}

// Whether a node of the collector's snapshot may be written to the joined computer's trace with its address, title and name (mac_sync.cc, QaState). An open tab (a row of Today) is
// never one: what a person has open is not something a test trace holds; only how many there are, and whether they are shared, is traced.
constexpr bool IsQaTracedNode(std::string_view type) {
  return type != "tab";
}

// The "sharing" of the joined computer's "state" event: whether this computer shares its open tabs, as the person's setting says (ShareStore, once its file has been read). Until then there is no
// answer to give, and the field is left out of the event: a fresh collector snapshot says "off" for every snapshot (its `open_tabs` is only set where a send or a look sets it), which is not the setting.
constexpr std::optional<bool> QaSharing(bool setting_loaded, bool shares_open_tabs) {
  return setting_loaded ? std::optional<bool>(shares_open_tabs) : std::nullopt;
}

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_QA_H_
