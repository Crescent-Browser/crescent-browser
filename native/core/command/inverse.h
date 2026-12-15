// Copyright 2026 Crescent Authors. MIT License.
// How to take a command back: the ops that put every node and record it changed the way it was. For an executor whose state has the spec's shape (the sync
// core's State, and any prefs mapping that mirrors it), worked out from the state before and the state after, so it includes what the reducer did on its own
// (a split that lost a pane dissolves and its other pane leaves it).
#pragma once

#include <string>
#include <vector>

#include "native/core/command/command.h"
#include "native/core/sync/model.h"

namespace crescent::command {

struct Inverse {
  bool undoable = true;               // false when the command purged a node: its id is a tombstone for good
  std::vector<Json> ops;              // in the order to apply them; empty when nothing changed
  std::vector<std::string> touched;   // every node id and "collection/key" the command changed, each once
};

// Created nodes are trashed (a person can still find them in the Trash); a node whose place changed is moved back, and its meta, content or layout set to
// what they were; a collection record is put back as it was, or deleted if it did not exist. Containers are restored before what goes into them, and layouts
// last, so a split rescued from the Trash is whole again.
Inverse InverseBetween(const crescent::sync::State& before, const crescent::sync::State& after);

}  // namespace crescent::command
