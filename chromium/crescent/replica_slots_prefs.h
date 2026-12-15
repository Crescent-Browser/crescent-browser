// Copyright 2026 Crescent Authors. MIT License.
// Local State glue for replica_slots.h: reads and writes the pairings per account. UI thread only. See replica_slots.h for the layout and the rules.
#ifndef CRESCENT_REPLICA_SLOTS_PREFS_H_
#define CRESCENT_REPLICA_SLOTS_PREFS_H_

#include <string>

#include "base/time/time.h"
#include "components/prefs/pref_service.h"
#include "crescent/replica_slots.h"
#include "crescent/workspace_prefs.h"

namespace crescent::cloud {

inline LegacyReplica ReadLegacy(const PrefService* local) {
  return {local->GetString(kAccountReplicaPref), local->GetString(kAccountReplicaOwnerPref), local->GetString(kAccountReplicaJoinedPref)};
}
inline void ClearLegacy(PrefService* local) {
  local->ClearPref(kAccountReplicaPref);
  local->ClearPref(kAccountReplicaOwnerPref);
  local->ClearPref(kAccountReplicaJoinedPref);
}
inline SlotRef AccountSlot(const PrefService* local, std::string_view account_id, std::string_view evidence_a, std::string_view evidence_b = {}) {
  return FindAccountSlot(local->GetDict(kAccountReplicasPref), ReadLegacy(local), account_id, evidence_a, evidence_b);
}
// The slot as it is saved now, written whole (the slots are kept in one dictionary so that a write is one change).
inline void SaveSlot(PrefService* local, const ReplicaSlot& slot) {
  if (slot.key.empty()) return;
  local->SetDict(kAccountReplicasPref, WriteSlot(local->GetDict(kAccountReplicasPref).Clone(), slot));
}
inline void DropSavedSlot(PrefService* local, std::string_view key) {
  local->SetDict(kAccountReplicasPref, DropSlot(local->GetDict(kAccountReplicasPref).Clone(), key));
}
// The legacy pairing moves into its owner's slot: the slot is written first, then the three older prefs go, so a crash between the two leaves both saying the same thing
// (the next answer finishes the move).
inline void AdoptLegacy(PrefService* local, const ReplicaSlot& legacy_as_slot) {
  if (legacy_as_slot.key.empty()) return;
  SaveSlot(local, legacy_as_slot);
  ClearLegacy(local);
}
inline double NowSeconds() { return base::Time::Now().InSecondsFSinceUnixEpoch(); }

}  // namespace crescent::cloud

#endif  // CRESCENT_REPLICA_SLOTS_PREFS_H_
