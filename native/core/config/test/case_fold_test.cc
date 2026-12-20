// Copyright 2026 Crescent Authors. MIT License.
// The case folding table (case_fold.cc) against the data it is made from: every code point folds as the C and S rows of CaseFolding.txt say, and every other one
// stays. The argument is that file (unicode/CaseFolding.txt).
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

#include "native/core/config/case_fold.h"

using crescent::config::SimpleCaseFold;

int main(int argc, char** argv) {
  std::ifstream file(argc > 1 ? argv[1] : "", std::ios::binary);
  std::map<uint32_t, uint32_t> folds;
  std::string line;
  while (std::getline(file, line)) {
    std::istringstream row(line.substr(0, line.find('#')));
    std::string code, status, mapping;
    if (!std::getline(row, code, ';') || !std::getline(row, status, ';') || !std::getline(row, mapping, ';')) continue;
    if (status != " C" && status != " S") continue;
    folds[static_cast<uint32_t>(std::stoul(code, nullptr, 16))] = static_cast<uint32_t>(std::stoul(mapping, nullptr, 16));
  }
  int failures = 0;
  // A wrong path or a cut file would otherwise compare very little.
  if (folds.size() < 1400) {
    std::fprintf(stderr, "FAIL only %zu rows read\n", folds.size());
    ++failures;
  }
  for (uint32_t code = 0; code <= 0x10FFFF; ++code) {
    const auto found = folds.find(code);
    const uint32_t want = found == folds.end() ? code : found->second;
    const uint32_t got = SimpleCaseFold(code);
    if (got != want && ++failures < 20) std::fprintf(stderr, "FAIL U+%04X: got U+%04X, want U+%04X\n", code, got, want);
  }
  std::printf("case fold: %zu rows, %d failures\n", folds.size(), failures);
  return failures == 0 ? 0 : 1;
}
