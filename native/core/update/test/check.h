// Copyright 2026 Crescent Authors. MIT License.
// A minimal check macro for the updater core's tests: counts checks, prints each failure, and exits 1 at the end of main if any failed.
#pragma once

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace crescent::update::test {

inline int& Checks() { static int n = 0; return n; }
inline int& Failures() { static int n = 0; return n; }

#define CHECK(cond)                                                                \
  do {                                                                             \
    ++::crescent::update::test::Checks();                                          \
    if (!(cond)) {                                                                 \
      ++::crescent::update::test::Failures();                                      \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
    }                                                                              \
  } while (0)

#define CHECK_EQ(a, b)                                                             \
  do {                                                                             \
    ++::crescent::update::test::Checks();                                          \
    const auto va = (a);                                                           \
    const auto vb = (b);                                                           \
    if (!(va == vb)) {                                                             \
      ++::crescent::update::test::Failures();                                      \
      std::fprintf(stderr, "FAIL %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b);  \
    }                                                                              \
  } while (0)

inline std::string ReadFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

inline int Finish(const char* name) {
  // No printf with a char* for %s: Chromium builds flag that (-Wunsafe-buffer-usage-in-libc-call).
  const std::string line = std::string(name) + ": " + std::to_string(Checks()) + " checks, " + std::to_string(Failures()) + " failed\n";
  std::fputs(line.c_str(), stdout);
  return Failures() == 0 && Checks() > 0 ? 0 : 1;
}

}  // namespace crescent::update::test
