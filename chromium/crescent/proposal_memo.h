// Copyright 2026 Crescent Authors. MIT License.
// What a layout proposed for a size, kept until the layout is invalidated. Chromium's layout manager caches the proposal for the host's own size and
// the preferred size with no bounds, and calculates every other query again: the vertical tab strip's flex layout asks the strip and its pinned area
// for their size about fifteen to forty times in one layout pass, at 0.3 to 0.6 ms each with 600 tabs. A memo answers the repeats. It is cleared where
// the layout manager clears its own caches (LayoutManagerBase::OnLayoutChanged), so it is as fresh as they are. Pure; tested in sidebar_policy_smoke
// (PROPOSAL_MEMO_PASS).
#pragma once

#include <climits>
#include <cstddef>
#include <utility>
#include <vector>

namespace crescent {

// The two bounds of a query, `kUnboundedProposal` for one that is not bounded.
inline constexpr int kUnboundedProposal = INT_MIN;
struct ProposalKey {
  int width = kUnboundedProposal;
  int height = kUnboundedProposal;
  friend bool operator==(const ProposalKey&, const ProposalKey&) = default;
};

// `Bounds`: views::SizeBounds (width() and height() with is_bounded() and value()).
template <typename Bounds>
ProposalKey ProposalKeyOf(const Bounds& bounds) {
  return {bounds.width().is_bounded() ? bounds.width().value() : kUnboundedProposal,
          bounds.height().is_bounded() ? bounds.height().value() : kUnboundedProposal};
}

template <typename Value>
class ProposalMemo {
 public:
  static constexpr size_t kCapacity = 8;

  // The proposal for `key`: the one kept, else `calculate()`, which is kept unless the memo was cleared meanwhile (a layout that invalidates itself
  // while it calculates has no answer to keep).
  template <typename Calculate>
  Value GetOrCalculate(const ProposalKey& key, Calculate&& calculate) {
    for (const Entry& entry : entries_) {
      if (entry.key == key) return entry.value;
    }
    const size_t generation = generation_;
    Value value = calculate();
    if (generation == generation_) {
      if (entries_.size() >= kCapacity) entries_.erase(entries_.begin());
      entries_.push_back({key, value});
    }
    return value;
  }

  void Clear() {
    entries_.clear();
    ++generation_;
  }
  size_t size() const { return entries_.size(); }

 private:
  struct Entry {
    ProposalKey key;
    Value value;
  };
  std::vector<Entry> entries_;
  size_t generation_ = 0;
};

}  // namespace crescent
