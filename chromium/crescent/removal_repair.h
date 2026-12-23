// Copyright 2026 Crescent Authors. MIT License.
// The repair of a deletion that something late arrived under (docs/plans/removals-without-questions.md, 7.4), for the hosts: what RepairRemovals (native/core/sync/publisher.h) asks of the Hub, made
// through the Hub's own calls. It is built with the sync core (exceptions on, standard library only) because the commands are written as the core writes them.
#ifndef CRESCENT_REMOVAL_REPAIR_H_
#define CRESCENT_REMOVAL_REPAIR_H_

#include <string>
#include <vector>

#include <native/core/sync/publisher.h>
#include <native/core/sync/removals.h>

namespace crescent::removals {

struct RepairOutcome {
  bool ran = false;                              // the confirmed tree was read
  std::vector<sync::RemovalWatch> watches;       // the watches that go on (all of them when nothing could be done)
  size_t commands = 0;                           // the commands the Hub took
  std::string error;                             // the first refusal, "" when none
};

// Reads the confirmed tree ("confirmedTree"), asks RepairRemovals what `watches` need, makes each command in order ("command"), and has the Hub deliver them ("sync"). A tree that cannot be read, or a command
// that is refused, leaves the watches as they were: the same repair is asked for again next time. Never throws.
RepairOutcome RepairWatches(const sync::HubCall& call, const std::vector<sync::RemovalWatch>& watches);

}  // namespace crescent::removals

#endif  // CRESCENT_REMOVAL_REPAIR_H_
