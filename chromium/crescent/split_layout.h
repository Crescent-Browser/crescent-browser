// Copyright 2026 Crescent Authors. MIT License.
// Split views of up to four pages in a row (port plan backlog item 6; the
// Crest study's Split View row): each page's share of the row, divider drags
// that change only the two neighbours, a page added or removed, and the pixel
// lengths that fill the row. Pure; tested in sidebar_policy_smoke. The view is
// Chromium's MultiContentsView (patch 0006), which uses these when a split has
// more than two pages; two keep Chromium's own ratio.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <vector>

namespace crescent {

inline constexpr int kMaxSplitPanes = 4;
// No page narrower than this share of the row while dragging a divider.
inline constexpr double kMinPaneFraction = 0.1;

// `n` equal shares.
inline std::vector<double> EvenFractions(int n) {
  return n > 0 ? std::vector<double>(static_cast<size_t>(n), 1.0 / n) : std::vector<double>();
}

// Shares that sum to 1 and are all positive; anything else (a different
// count, a zero or negative share) starts over evenly.
inline std::vector<double> SeedFractions(const std::vector<double>& saved, int n) {
  if (n <= 0 || saved.size() != static_cast<size_t>(n)) return EvenFractions(n);
  double total = 0;
  for (double f : saved) {
    if (!(f > 0) || !std::isfinite(f)) return EvenFractions(n);
    total += f;
  }
  std::vector<double> result = saved;
  for (double& f : result) f /= total;
  return result;
}

// The divider after page `divider` moved by `delta` (a share of the row):
// only that page and the next change, and neither goes below `min_fraction`.
inline std::vector<double> ResizeDivider(std::vector<double> fractions, int divider, double delta,
                                         double min_fraction = kMinPaneFraction) {
  if (divider < 0 || static_cast<size_t>(divider) + 1 >= fractions.size()) return fractions;
  double& before = fractions[static_cast<size_t>(divider)];
  double& after = fractions[static_cast<size_t>(divider) + 1];
  const double pair = before + after;
  const double floor = std::min(min_fraction, pair / 2);
  const double moved = std::clamp(before + delta, floor, pair - floor);
  after = pair - moved;
  before = moved;
  return fractions;
}

// A page inserted at `index` takes 1/(n+1) of the row; the others keep their
// proportions in the rest, so a lopsided pair stays lopsided.
inline std::vector<double> InsertPane(const std::vector<double>& fractions, int index) {
  const size_t n = fractions.size();
  const double share = 1.0 / static_cast<double>(n + 1);
  std::vector<double> result;
  result.reserve(n + 1);
  for (double f : SeedFractions(fractions, static_cast<int>(n))) result.push_back(f * (1 - share));
  const size_t at = std::min(static_cast<size_t>(std::max(index, 0)), n);
  result.insert(result.begin() + static_cast<std::ptrdiff_t>(at), share);
  return result;
}

// Page `index` removed: the others share the row in their proportions.
inline std::vector<double> RemovePane(const std::vector<double>& fractions, int index) {
  if (index < 0 || static_cast<size_t>(index) >= fractions.size()) return fractions;
  std::vector<double> result = fractions;
  result.erase(result.begin() + index);
  return SeedFractions(result, static_cast<int>(result.size()));
}

// Pixel lengths of the pages along a row of `total` pixels with `divider`
// pixels between each pair. Each page gets at least `min_length` when the
// row allows it (the first at least `first_min`, the page bar under the window
// buttons needing more); the rounding remainder goes to the widest page, so
// the lengths and dividers always add up to `total`. In a row too tight for
// that, the first page still takes up to `first_need` beyond its even share
// while the others keep `rest_min` (both given together), and then the last page
// up to `last_need` from those between.
inline std::vector<int> PaneLengths(const std::vector<double>& fractions, int total, int divider, int min_length,
                                    int first_min = 0, int rest_min = 0, int first_need = 0, int last_need = 0) {
  const int n = static_cast<int>(fractions.size());
  if (n == 0) return {};
  const int available = std::max(0, total - divider * (n - 1));
  const std::vector<double> shares = SeedFractions(fractions, n);
  const int floor = std::min(min_length, available / n);
  std::vector<int> lengths(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    lengths[static_cast<size_t>(i)] = std::max(floor, static_cast<int>(std::floor(shares[static_cast<size_t>(i)] * available)));
  // Too much after flooring: take the excess from the widest pages first.
  int excess = std::accumulate(lengths.begin(), lengths.end(), 0) - available;
  while (excess > 0) {
    auto widest = std::max_element(lengths.begin(), lengths.end());
    const int take = std::min(excess, *widest - floor);
    if (take <= 0) break;
    *widest -= take;
    excess -= take;
  }
  // Too little (rounding down): the widest page takes the rest.
  if (excess < 0) *std::max_element(lengths.begin(), lengths.end()) -= excess;
  // The first page takes what it still lacks from the widest others, as far as
  // they stay at `keep`.
  auto first_takes = [&lengths](int target, int keep) {
    for (int lack = target - lengths[0]; lack > 0;) {
      auto widest = std::max_element(lengths.begin() + 1, lengths.end());
      if (widest == lengths.end()) break;
      const int take = std::min(lack, *widest - keep);
      if (take <= 0) break;
      *widest -= take;
      lengths[0] += take;
      lack -= take;
    }
  };
  first_takes(std::min(first_min, available / n), floor);
  // What it needs, as far as the others keep their floor.
  first_takes(std::min(first_need, available - (n - 1) * floor), floor);
  if (rest_min > 0) {
    const int keep = std::min(floor, rest_min);
    first_takes(std::min(first_need, available - (n - 1) * keep), keep);
    for (int lack = n > 2 ? last_need - lengths.back() : 0; lack > 0;) {
      auto widest = std::max_element(lengths.begin() + 1, lengths.end() - 1);
      const int take = std::min(lack, *widest - keep);
      if (take <= 0) break;
      *widest -= take;
      lengths.back() += take;
      lack -= take;
    }
  }
  return lengths;
}

// Moving a page one place within its split (the tab menu's Move Left / Right, or Up / Down in a
// stacked split): possible while there is a neighbour that way.
inline bool CanMoveInSplit(size_t position, size_t size, bool later) {
  return size > 1 && position < size && (later ? position + 1 < size : position > 0);
}
// In a right-to-left window a side-by-side split is mirrored (the first page is the rightmost), so what is later
// there is to the left.
inline const char16_t* MoveInSplitLabel(bool later, bool stacked, bool rtl = false) {
  if (stacked) return later ? u"Move Down in Split View" : u"Move Up in Split View";
  const bool right = later != rtl;
  return right ? u"Move Right in Split View" : u"Move Left in Split View";
}

}  // namespace crescent
