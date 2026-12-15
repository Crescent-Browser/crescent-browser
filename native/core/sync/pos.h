// Copyright 2026 Crescent Authors. MIT License.
// Sibling order keys (SPEC 5). Pure string arithmetic; packages/protocol/src/pos.mjs is the reference.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "native/core/sync/json.h"

namespace crescent::sync {

constexpr size_t kMaxKey = 24;
constexpr size_t kMaxReindexOps = 256;
extern const char kPosAlphabet[];  // 0-9a-z

// A string strictly between a and b (b == nullptr: no upper bound; a may be empty). Neither ends in '0'. Unbounded.
std::string Midpoint(const std::string& a, const std::string* b);
// Midpoint limited to kMaxKey characters; throws ProtocolError("POS_EXHAUSTED").
std::string KeyBetween(const std::string* before, const std::string* after);
// The whole position for a new sibling between two neighbours (nullptr at an end). `suffix` is 4-8 characters of kPosAlphabet.
// Neighbours that share a key leave no room: POS_EXHAUSTED.
std::string PosBetween(const std::string* before, const std::string* after, const std::string& suffix);
// `count` strictly increasing, evenly spaced keys of one length with room to append, none ending in '0'.
std::vector<std::string> Spread(size_t count);
// The node.move ops that give ALL of `ids` (siblings in their current order) fresh evenly spaced positions under `parent`, computed once and cut into
// commands of at most kMaxReindexOps ops (apply them in order): an array of op arrays.
Json ReindexCommands(const std::vector<std::string>& ids, const std::string& parent);

std::string KeyOf(const std::string& pos);
bool ValidPos(const std::string& pos);

}  // namespace crescent::sync
