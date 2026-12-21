// Copyright 2026 Crescent Authors. MIT License.
// The file layer as the tool and the browser have it: linked from crescent_fs_core alone, with no fault hook. A hook installed here must never be called.
#include <cstdio>
#include <string>

#include "native/core/fs/fs.h"

int main() {
  using namespace crescent::fs;
  int failures = 0;
  int calls = 0;
  if (FaultsAvailable()) {
    std::fprintf(stderr, "FAIL the library the tool links has the fault hook\n");
    ++failures;
  }
  const FaultHook hook = [&](const std::string&, const std::string&) {
    ++calls;
    return 5;  // EIO
  };
  {
    const ScopedFaults faults(&hook);
    std::string text;
    int error = 0;
    const ReadOutcome outcome = ReadRegularFile("/", 10, &text, &error);
    (void)outcome;
    KindOf("/");
  }
  if (calls != 0) {
    std::fprintf(stderr, "FAIL a hook was called %d times\n", calls);
    ++failures;
  }
  std::printf("fs without faults: %d failures\n", failures);
  return failures == 0 ? 0 : 1;
}
